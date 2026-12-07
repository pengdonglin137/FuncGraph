#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>

#include <QAbstractListModel>
#include <QCache>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMap>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QProgressBar>
#include <QProxyStyle>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStandardItemModel>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "KsMainWindow.hpp"
#include "libkshark-tepdata.h"
#if __has_include("libkshark-text.h")
#include "libkshark-text.h"
#endif
#include "preset.hpp"
#include "process.hpp"
#include "report.hpp"

#ifdef KS_HAS_FUNCGRAPH_BRIDGE
void installCallTree(KsMainWindow *window);
#ifdef KS_HAS_TASK_TRACK_EXTENSION
void installTimeline(KsMainWindow *window);
#endif
#endif

namespace {
const auto title = QStringLiteral("Analyze with FuncGraph");
const auto jobName = QStringLiteral("funcgraph-report-job");

struct ReportDestination {
    QString path;
    bool replace = false;
};

class ReportJob : public ProcessGroup {
public:
    ReportJob(KsMainWindow *window, const ReportDestination &destination)
        : ProcessGroup(window), window(window), destination(destination),
          directory(destination.path.isEmpty() ? QDir::tempPath() + QStringLiteral("/funcgraph-kernelshark-XXXXXX")
              : QFileInfo(destination.path).absolutePath() + QStringLiteral("/.funcgraph-report-XXXXXX"))
    {
        setObjectName(jobName);
        setProcessChannelMode(QProcess::MergedChannels);
        connect(this, &QProcess::readyReadStandardOutput, this, &ReportJob::collect);
        connect(this, &QProcess::started, this, [this] {
            if (cancelled)
                stopProcess();
        });
        connect(this, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                finish(false, errorString());
        });
        connect(this, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int code, QProcess::ExitStatus status) {
            collect();
            finish(status == QProcess::NormalExit && code == 0 && QFileInfo(outputPath()).isFile(),
                   QString::fromLocal8Bit(log));
        });
    }

    ~ReportJob() override
    {
        disconnect(this, nullptr, this, nullptr);
        if (state() != QProcess::NotRunning) {
            stopProcess();
            waitForFinished(1000);
        }
        delete indicator;
    }

    QString prepare()
    {
        if (!directory.isValid())
            return directory.errorString();
        if (!QDir(directory.path()).mkdir(QStringLiteral("work")))
            return QStringLiteral("Could not create the temporary report workspace.");
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("TMPDIR"), directory.filePath(QStringLiteral("work")));
        env.insert(QStringLiteral("FG_REPORT_PROGRESS"), QStringLiteral("1"));
        setProcessEnvironment(env);
        return {};
    }

    QString outputPath() const { return directory.filePath(QStringLiteral("report.html")); }

    void showProgress()
    {
        QTimer::singleShot(150, this, [this] {
            if (state() == QProcess::NotRunning)
                return;
            indicator = new QWidget(window->statusBar());
            auto *layout = new QHBoxLayout(indicator);
            layout->setContentsMargins(4, 0, 4, 0);
            progressLabel = new QLabel(stage, indicator);
            progressLabel->setObjectName(QStringLiteral("funcgraph-report-progress"));
            auto *bar = new QProgressBar(indicator);
            bar->setRange(0, 0);
            bar->setTextVisible(false);
            bar->setAccessibleName(QStringLiteral("FuncGraph report progress"));
            bar->setFixedWidth(48);
            auto *cancel = new QPushButton(QStringLiteral("Cancel"), indicator);
            cancel->setObjectName(QStringLiteral("funcgraph-report-cancel"));
            cancel->setAccessibleName(QStringLiteral("Cancel FuncGraph report"));
            connect(cancel, &QPushButton::clicked, this, [this, cancel] {
                cancelled = true;
                cancel->setEnabled(false);
                setStage(QStringLiteral("Stopping FuncGraph report…"));
                if (state() == QProcess::Running)
                    stopProcess();
            });
            layout->addWidget(progressLabel);
            layout->addWidget(bar);
            layout->addWidget(cancel);
            window->statusBar()->addPermanentWidget(indicator);
            indicator->show();
        });
    }

private:
    void setStage(const QString &text)
    {
        stage = text;
        if (progressLabel)
            progressLabel->setText(stage);
    }

    void collect()
    {
        const auto chunk = readAllStandardOutput();
        log.append(chunk);
        if (log.size() > 8192)
            log.remove(0, log.size() - 8192);
        if (cancelled)
            return;
        const QByteArray prefix("funcgraph-progress:");
        for (int start = 0; start < chunk.size();) {
            const int end = chunk.indexOf('\n', start);
            const int length = (end < 0 ? chunk.size() : end) - start;
            progressLine.append(chunk.constData() + start, std::min(length, 65 - progressLine.size()));
            if (end < 0)
                break;
            if (progressLine.size() <= 64 && progressLine.startsWith(prefix)) {
                const auto step = progressLine.mid(prefix.size()).trimmed();
                if (step == "read")
                    setStage(QStringLiteral("Reading trace…"));
                else if (step == "parse")
                    setStage(QStringLiteral("Parsing events…"));
                else if (step == "timeline")
                    setStage(QStringLiteral("Building Timeline…"));
                else if (step == "render")
                    setStage(QStringLiteral("Writing HTML report…"));
            }
            progressLine.clear();
            start = end + 1;
        }
    }

    QString publishReport()
    {
        if (!destination.replace) {
            QFile staged(outputPath());
            return staged.rename(destination.path) ? QString() : staged.errorString();
        }
        const auto staged = QFile::encodeName(outputPath());
        const auto target = QFile::encodeName(destination.path);
        return std::rename(staged.constData(), target.constData()) == 0
            ? QString() : QString::fromLocal8Bit(std::strerror(errno));
    }

    void finish(bool success, const QString &detail)
    {
        delete indicator;
        const auto saveError = !cancelled && success && !destination.path.isEmpty() ? publishReport() : QString();
        if (cancelled) {
            directory.remove();
            window->statusBar()->showMessage(QStringLiteral("FuncGraph report cancelled."), 5000);
        } else if (success && saveError.isEmpty()) {
            const auto output = destination.path.isEmpty() ? outputPath() : destination.path;
            if (destination.path.isEmpty()) {
                QDir(directory.filePath(QStringLiteral("work"))).removeRecursively();
                directory.setAutoRemove(false);
            } else {
                directory.remove();
            }
            const bool opened = QDesktopServices::openUrl(QUrl::fromLocalFile(output));
            const auto message = opened ? QStringLiteral("FuncGraph report: %1")
                                        : QStringLiteral("Report saved at %1 (could not open browser)");
            window->statusBar()->showMessage(message.arg(output), 15000);
        } else {
            directory.remove();
            window->statusBar()->clearMessage();
            auto *error = new QMessageBox(QMessageBox::Warning, title,
                success ? QStringLiteral("FuncGraph could not save the report to the selected location.")
                        : QStringLiteral("FuncGraph could not generate the report."), QMessageBox::Ok, window);
            error->setAttribute(Qt::WA_DeleteOnClose);
            error->setDetailedText(success ? destination.path + QLatin1Char('\n') + saveError : detail);
            error->open();
        }
        deleteLater();
    }

    KsMainWindow *window;
    ReportDestination destination;
    QTemporaryDir directory;
    QPointer<QWidget> indicator;
    QPointer<QLabel> progressLabel;
    QByteArray log, progressLine;
    QString stage = QStringLiteral("Preparing FuncGraph report…");
    bool cancelled = false;
};

struct TraceBuffer {
    int streamId;
    QString instance;
    bool raw = true;
};

using TraceFiles = QMap<QString, QVector<TraceBuffer>>;

struct ReportRequest {
    QString input;
    QStringList wrapperOptions;
    QStringList reportOptions;
    ReportDestination destination;
    bool timelineOnly = false;
};

TraceFiles openTraceFiles()
{
    kshark_context *context = nullptr;
    TraceFiles files;
    if (!kshark_instance(&context))
        return files;

    for (int id : KsUtils::getStreamIdList(context)) {
        auto *stream = kshark_get_data_stream(context, id);
        if (!stream || !stream->file || !stream->tasks || !stream->tasks->count)
            continue;
        const QString path = QFileInfo(QFile::decodeName(stream->file)).canonicalFilePath();
        if (path.isEmpty())
            continue;
#ifdef KS_FTRACE_TEXT_FORMAT
        if (kshark_text_has_graph_columns(stream)) {
            files[path].append({id, {}, false});
            continue;
        }
#endif
        if (!kshark_is_tep(stream))
            continue;
        if (kshark_tep_is_top_stream(stream))
            files[path].prepend({id, {}});
        else
            files[path].append({id, QString::fromLocal8Bit(stream->name)});
    }
    return files;
}

class ReportTaskModel : public QAbstractListModel {
public:
    explicit ReportTaskModel(QObject *parent) : QAbstractListModel(parent) {}

    void setBuffer(kshark_context *context, int streamId)
    {
        int *ids = nullptr;
        const auto available = context ? kshark_get_task_pids(context, streamId, &ids) : 0;
        beginResetModel();
        stream = streamId;
        pids.reset(ids);
        count = ids && available > 0 ? int(available) : 0;
        if (count)
            std::sort(ids, ids + count);
        labels.clear();
        endResetModel();
    }

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : count + 1; }

    int rowForPid(int pid) const
    {
        if (!count)
            return -1;
        const auto *first = pids.get(), *end = first + count;
        const auto *found = std::lower_bound(first, end, pid);
        return found != end && *found == pid ? int(found - first) + 1 : -1;
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() > count)
            return {};
        if (index.row() == 0)
            return role == Qt::DisplayRole ? QVariant(QStringLiteral("All tasks")) : QVariant();
        const int pid = pids.get()[index.row() - 1];
        if (role == Qt::UserRole)
            return pid;
        if (role != Qt::DisplayRole && role != Qt::ToolTipRole)
            return {};
        if (const auto *cached = labels.object(pid))
            return *cached;
        const std::unique_ptr<char, decltype(&std::free)> name(kshark_comm_from_pid(stream, pid), &std::free);
        const auto comm = QString::fromLocal8Bit(name.get());
        const auto label = comm.isEmpty() ? QStringLiteral("PID %1").arg(pid)
                                          : QStringLiteral("%1 (PID %2)").arg(comm).arg(pid);
        labels.insert(pid, new QString(label));
        return label;
    }

private:
    std::unique_ptr<int, decltype(&std::free)> pids{nullptr, &std::free};
    mutable QCache<int, QString> labels{256};
    int stream = -1, count = 0;
};

class ReportTaskListStyle : public QProxyStyle {
public:
    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget, QStyleHintReturn *result) const override
    {
        if (hint == SH_ComboBox_Popup)
            return 0;
        return QProxyStyle::styleHint(hint, option, widget, result);
    }
};

void populateFilters(int streamId, QComboBox *cpu, QComboBox *task, ReportTaskModel *tasks)
{
    cpu->clear();
    cpu->addItem(QStringLiteral("All CPUs"));

    kshark_context *context = nullptr;
    if (kshark_instance(&context)) {
        if (const auto *stream = kshark_get_data_stream(context, streamId)) {
            for (int index = 0; index < stream->n_cpus; ++index)
                cpu->addItem(QStringLiteral("CPU %1").arg(index), index);
        }
    }
    tasks->setBuffer(context, streamId);
    task->setCurrentIndex(0);
}

QString inputRange(const std::optional<TimelineReportScope::Range> &range, int streamId)
{
    kshark_context *context = nullptr;
    if (!range || !kshark_instance(&context))
        return {};
    const auto *stream = kshark_get_data_stream(context, streamId);
    if (!stream)
        return {};
    int64_t offset = 0;
    if (stream->calib && stream->calib_array) {
        if (stream->calib != kshark_offset_calib || stream->calib_array_size != 1)
            return {};
        offset = stream->calib_array[0];
    }
    const auto subtract = [offset](int64_t timestamp) -> std::optional<int64_t> {
        if ((offset > 0 && timestamp < std::numeric_limits<int64_t>::min() + offset) ||
            (offset < 0 && timestamp > std::numeric_limits<int64_t>::max() + offset))
            return std::nullopt;
        return timestamp - offset;
    };
    const auto start = subtract(range->first), end = subtract(range->second);
    if (!start || !end || *end < 0 || *start > *end)
        return {};
    return QStringLiteral("%1ns:%2ns").arg(std::max<int64_t>(0, *start)).arg(*end);
}

void loadReportPresets(QDialog &dialog, QComboBox *picker, const QString &program)
{
    auto *query = new QProcess(dialog.parentWidget());
    const auto unavailable = [picker] {
        picker->setItemText(0, QStringLiteral("Configured default (list unavailable)"));
    };
    QObject::connect(query, &QProcess::started, query, [query] {
        query->write("{\"id\":0,\"op\":\"presets\"}\n");
        query->closeWriteChannel();
    });
    QObject::connect(query, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), &dialog,
                     [query, picker, unavailable](int code, QProcess::ExitStatus status) {
        const auto response = QJsonDocument::fromJson(query->readAllStandardOutput()).object();
        const auto names = response.value(QStringLiteral("presets"));
        if (code || status != QProcess::NormalExit || response.value(QStringLiteral("id")).toInt(-1) != 0 || !names.isArray()) {
            unavailable();
            return;
        }
        const QSignalBlocker blocker(picker);
        const auto available = names.toArray();
        const auto inherited = picker->itemData(2).toString();
        if (!inherited.isEmpty() && !available.contains(QJsonValue(inherited))) {
            if (picker->currentIndex() == 2)
                picker->setCurrentIndex(0);
            picker->removeItem(2);
        }
        for (const auto &item : available) {
            const auto name = item.toString();
            if (!name.isEmpty() && picker->findData(name) < 0)
                picker->addItem(name, name);
        }
        const auto defaultName = response.value(QStringLiteral("default")).toString();
        if (!defaultName.isEmpty())
            picker->setItemText(0, QStringLiteral("Default (%1)").arg(defaultName));
    });
    QObject::connect(query, &QProcess::errorOccurred, &dialog, [unavailable](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            unavailable();
    });
    QObject::connect(query, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), query, &QObject::deleteLater);
    QObject::connect(query, &QProcess::errorOccurred, query, [query](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            query->deleteLater();
    });
    QObject::connect(&dialog, &QDialog::finished, query, [query] { query->kill(); });
    QTimer::singleShot(3000, query, [query] { query->kill(); });
    query->start(program, {QStringLiteral("_kernelshark")});
}

ReportRequest chooseReport(KsMainWindow *window, const TraceFiles &files, const TimelineReportScope *scope, const QString &program)
{
    QDialog dialog(window);
    dialog.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&dialog);
    auto *scroll = new QScrollArea(&dialog);
    scroll->setObjectName(QStringLiteral("funcgraph-report-scroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *body = new QWidget;
    auto *form = new QFormLayout(body);
    form->setContentsMargins(0, 0, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    scroll->setWidget(body);
    layout->addWidget(scroll, 1);

    auto *file = new QComboBox(&dialog);
    file->setObjectName(QStringLiteral("funcgraph-report-file"));
    file->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    file->setMinimumContentsLength(16);
    QMap<QString, int> basenameCounts;
    for (auto source = files.cbegin(); source != files.cend(); ++source)
        ++basenameCounts[QFileInfo(source.key()).fileName()];
    for (auto source = files.cbegin(); source != files.cend(); ++source) {
        const QFileInfo info(source.key());
        const auto name = info.fileName();
        const auto label = basenameCounts.value(name) > 1
            ? QStringLiteral("%1 — %2").arg(name, file->fontMetrics().elidedText(info.absolutePath(), Qt::ElideMiddle, 240))
            : name;
        file->addItem(label, source.key());
        file->setItemData(file->count() - 1, source.key(), Qt::ToolTipRole);
    }
    if (scope) {
        const auto origin = std::find_if(files.cbegin(), files.cend(), [scope](const auto &buffers) {
            return std::any_of(buffers.cbegin(), buffers.cend(), [scope](const TraceBuffer &buffer) {
                return buffer.streamId == scope->stream;
            });
        });
        if (origin == files.cend()) {
            window->statusBar()->showMessage(QStringLiteral("The Timeline buffer is not available for HTML reports."), 5000);
            return {};
        }
        file->setCurrentIndex(file->findData(origin.key()));
    }
    file->setEnabled(files.size() > 1);
    form->addRow(QStringLiteral("Trace file:"), file);

    auto *buffer = new QComboBox(&dialog);
    buffer->setObjectName(QStringLiteral("funcgraph-report-buffer"));
    buffer->setToolTip(QStringLiteral("Analyze one non-empty buffer. Data from other buffers is not included."));
    form->addRow(QStringLiteral("Trace buffer:"), buffer);
    auto *cpu = new QComboBox(&dialog);
    cpu->setObjectName(QStringLiteral("funcgraph-report-export-cpu"));
    auto *task = new QComboBox(&dialog);
    task->setObjectName(QStringLiteral("funcgraph-report-task"));
    auto *listStyle = new ReportTaskListStyle;
    listStyle->setParent(task);
    task->setStyle(listStyle);
    task->setMaxVisibleItems(16);
    auto *tasks = new ReportTaskModel(&dialog);
    auto *taskList = new QListView(task);
    taskList->setUniformItemSizes(true);
    task->setView(taskList);
    task->setModel(tasks);
    task->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    task->setMinimumContentsLength(24);
    auto *taskPane = new QWidget(&dialog);
    auto *taskLayout = new QVBoxLayout(taskPane);
    taskLayout->setContentsMargins(0, 0, 0, 0);
    auto *taskRow = new QHBoxLayout;
    taskRow->addWidget(task, 1);
    auto *taskPid = new QLineEdit(taskPane);
    taskPid->setObjectName(QStringLiteral("funcgraph-report-task-pid"));
    taskPid->setAccessibleName(QStringLiteral("Find task by PID"));
    taskPid->setPlaceholderText(QStringLiteral("Find PID…"));
    taskPid->setToolTip(QStringLiteral("Enter an exact PID from this buffer, or select a task from the list."));
    taskPid->setClearButtonEnabled(true);
    taskPid->setMaximumWidth(taskPid->fontMetrics().horizontalAdvance(QLatin1Char('0')) * 11 + 36);
    taskRow->addWidget(taskPid);
    taskLayout->addLayout(taskRow);
    auto *pidError = new QLabel(taskPane);
    pidError->setObjectName(QStringLiteral("funcgraph-report-task-pid-error"));
    pidError->setTextFormat(Qt::PlainText);
    pidError->setWordWrap(true);
    pidError->hide();
    taskLayout->addWidget(pidError);
    cpu->setToolTip(QStringLiteral("Limit which call trees are exported. This is not the opening Timeline display filter."));
    form->addRow(QStringLiteral("Export CPU:"), cpu);
    auto *taskLabel = new QLabel(QStringLiteral("&Task:"), &dialog);
    taskLabel->setBuddy(task);
    form->addRow(taskLabel, taskPane);
    const auto refreshFilters = [buffer, cpu, task, tasks, taskPid] {
        if (buffer->currentIndex() >= 0) {
            populateFilters(buffer->currentData().toInt(), cpu, task, tasks);
            taskPid->clear();
        }
    };
    const auto refreshBuffers = [&files, file, buffer, refreshFilters] {
        const QSignalBlocker blocker(buffer);
        buffer->clear();
        const auto path = file->currentData().toString();
        file->setToolTip(path);
        const auto &buffers = files.value(path);
        for (const auto &source : buffers)
            buffer->addItem(!source.raw ? QStringLiteral("Text recording") : source.instance.isEmpty()
                            ? QStringLiteral("Main buffer") : source.instance, source.streamId);
        buffer->setEnabled(buffers.size() > 1);
        refreshFilters();
    };
    QObject::connect(buffer, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshFilters);
    QObject::connect(file, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshBuffers);

    QComboBox *openingView = nullptr;
    std::function<void()> refreshOpeningView;
    if (scope) {
        openingView = new QComboBox(&dialog);
        openingView->setObjectName(QStringLiteral("funcgraph-report-opening-view"));
        openingView->addItem(QStringLiteral("Current Timeline view"), inputRange(scope->view, scope->stream));
        openingView->addItem(QStringLiteral("Between markers A/B"), inputRange(scope->markers, scope->stream));
        openingView->addItem(QStringLiteral("Fit report"), QStringLiteral("fit"));
        auto *hint = new QLabel(&dialog);
        hint->setWordWrap(true);
        refreshOpeningView = [openingView, hint, buffer, task, scope] {
            const bool original = buffer->currentIndex() >= 0 && buffer->currentData().toInt() == scope->stream;
            auto *model = qobject_cast<QStandardItemModel *>(openingView->model());
            for (int row = 0; row < 2; ++row)
                model->item(row)->setEnabled(original && !openingView->itemData(row).toString().isEmpty());
            if (!model->item(openingView->currentIndex())->isEnabled())
                openingView->setCurrentIndex(2);
            if (!original)
                hint->setText(QStringLiteral("Timeline ranges apply to the original buffer only."));
            else if (openingView->itemData(0).toString().isEmpty())
                hint->setText(QStringLiteral("The current Timeline timestamps cannot be mapped to this trace file."));
            else if (!scope->markers)
                hint->setText(QStringLiteral("Set both A and B to use a marker range. The opening view does not discard events."));
            else
                hint->setText(QStringLiteral("The opening view does not discard events."));
            if (original && scope->cpu >= 0 && task->currentData() == scope->pid)
                hint->setText(hint->text() + QStringLiteral(" The report starts on CPU %1; choose All CPUs in Timeline Tools to clear it.").arg(scope->cpu));
            if (original && scope->depth >= 0 && task->currentData() == scope->pid)
                hint->setText(hint->text() + QStringLiteral(" The report opens through recorded depth %1; choose All levels in Timeline Tools to expand it.").arg(scope->depth));
        };
        QObject::connect(buffer, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshOpeningView);
        QObject::connect(task, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshOpeningView);
        QObject::connect(file, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshOpeningView);
        form->addRow(QStringLiteral("Open Timeline at:"), openingView);
        form->addRow(QString(), hint);
    }
    QCheckBox *selectedCall = nullptr;
    if (scope && (scope->call || scope->wait)) {
        selectedCall = new QCheckBox(scope->wait ? QStringLiteral("Open with selected wait phase") :
                                                  QStringLiteral("Open with selected call"), &dialog);
        selectedCall->setObjectName(scope->wait ? QStringLiteral("funcgraph-report-selected-wait") :
                                                  QStringLiteral("funcgraph-report-selected-call"));
        selectedCall->setChecked(true);
        selectedCall->setToolTip(QStringLiteral("Open the selected item's details if it is included in the report. The opening zoom is unchanged."));
        const auto refreshSelectedCall = [selectedCall, buffer, task, scope] {
            selectedCall->setEnabled(buffer->currentData() == scope->stream && task->currentData() == scope->pid);
        };
        QObject::connect(buffer, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshSelectedCall);
        QObject::connect(task, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshSelectedCall);
        QObject::connect(file, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshSelectedCall);
        form->addRow(QString(), selectedCall);
        if (scope->wait) {
            const auto &wait = *scope->wait;
            QStringList requiredCpus{QString::number(wait.out.cpu), QString::number(wait.resume.cpu)};
            if (wait.wake)
                requiredCpus.append(QString::number(wait.wake->cpu));
            requiredCpus.removeDuplicates();
            auto *cpuHint = new QWidget(&dialog);
            cpuHint->setObjectName(QStringLiteral("funcgraph-report-wait-cpu-hint"));
            auto *cpuHintLayout = new QHBoxLayout(cpuHint);
            cpuHintLayout->setContentsMargins(0, 0, 0, 0);
            auto *cpuHintText = new QLabel(requiredCpus.size() > 1
                ? QStringLiteral("This wait uses CPUs %1. A single-CPU export may omit it.").arg(requiredCpus.join(QStringLiteral(", ")))
                : QStringLiteral("This wait needs records from CPU %1.").arg(requiredCpus.front()), cpuHint);
            cpuHintText->setWordWrap(true);
            auto *allCpus = new QPushButton(QStringLiteral("Use All CPUs"), cpuHint);
            allCpus->setAutoDefault(false);
            allCpus->setObjectName(QStringLiteral("funcgraph-report-wait-all-cpus"));
            cpuHintLayout->addWidget(cpuHintText, 1);
            cpuHintLayout->addWidget(allCpus);
            form->addRow(QString(), cpuHint);
            const auto refreshCpuHint = [scope, selectedCall, buffer, task, cpu, cpuHint] {
                const auto exportCpu = cpu->currentData();
                const auto &wait = *scope->wait;
                const int id = exportCpu.toInt();
                cpuHint->setVisible(selectedCall->isChecked() && task->currentData() == scope->pid &&
                    buffer->currentData() == scope->stream && exportCpu.isValid() &&
                    (wait.out.cpu != id || wait.resume.cpu != id || (wait.wake && wait.wake->cpu != id)));
            };
            QObject::connect(allCpus, &QPushButton::clicked, &dialog, [cpu] {
                cpu->setCurrentIndex(0);
                cpu->setFocus(Qt::OtherFocusReason);
            });
            QObject::connect(cpu, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshCpuHint);
            QObject::connect(buffer, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshCpuHint);
            QObject::connect(task, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshCpuHint);
            QObject::connect(selectedCall, &QCheckBox::toggled, &dialog, refreshCpuHint);
            refreshCpuHint();
        }
    }
    auto *contents = new QComboBox(&dialog);
    contents->setObjectName(QStringLiteral("funcgraph-report-contents"));
    contents->addItem(QStringLiteral("Timeline + Text"), false);
    contents->addItem(QStringLiteral("Timeline only (smaller)"), true);
    auto *contentsHint = new QLabel(&dialog);
    contentsHint->setWordWrap(true);
    const auto refreshContents = [contents, contentsHint] {
        contentsHint->setText(contents->currentData().toBool()
            ? QStringLiteral("Keeps matching calls and scheduling data. Skips Text and, unless the preset requests them, resolved source snippets.")
            : QStringLiteral("Includes searchable trace lines. Large recordings take longer to generate and open."));
    };
    QObject::connect(contents, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshContents);
    refreshContents();
    form->addRow(QStringLiteral("Report contents:"), contents);
    form->addRow(QString(), contentsHint);
    auto *preset = new QComboBox(&dialog);
    preset->setObjectName(QStringLiteral("funcgraph-report-preset"));
    preset->setAccessibleName(QStringLiteral("Report preset"));
    preset->setToolTip(QStringLiteral("Use the configured default, choose a named preset, or skip preset selection. No preset still uses configuration defaults."));
    preset->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    preset->setMinimumContentsLength(18);
    preset->addItem(QStringLiteral("Configured default"));
    preset->addItem(QStringLiteral("No preset"), QStringLiteral(""));
    const auto selection = window->property(timelinePresetProperty);
    if (!selection.toString().isEmpty()) {
        preset->addItem(selection.toString(), selection);
        preset->setCurrentIndex(2);
    } else if (selection.isValid()
#ifndef KS_HAS_TRACE_DETAILS
               || qEnvironmentVariableIntValue(noStartupPreset)
#endif
    ) {
        preset->setCurrentIndex(1);
    }
    auto *presetLabel = new QLabel(QStringLiteral("&Preset:"), &dialog);
    presetLabel->setBuddy(preset);
    form->addRow(presetLabel, preset);

    ReportDestination destination;
    auto *destinationPath = new QLineEdit(&dialog);
    destinationPath->setObjectName(QStringLiteral("funcgraph-report-destination"));
    destinationPath->setAccessibleName(QStringLiteral("HTML report destination"));
    destinationPath->setReadOnly(true);
    destinationPath->setPlaceholderText(QStringLiteral("Temporary preview"));
    auto *saveAs = new QPushButton(QStringLiteral("Save as…"), &dialog);
    saveAs->setObjectName(QStringLiteral("funcgraph-report-save-as"));
    saveAs->setAutoDefault(false);
    auto *clearDestination = new QPushButton(QStringLiteral("Clear"), &dialog);
    clearDestination->setObjectName(QStringLiteral("funcgraph-report-clear-destination"));
    clearDestination->setAccessibleName(QStringLiteral("Use a temporary report instead"));
    clearDestination->setAutoDefault(false);
    const auto updateDestination = [destinationPath, clearDestination, &destination] {
        destinationPath->setText(destination.path);
        destinationPath->setToolTip(destination.path);
        destinationPath->setCursorPosition(0);
        clearDestination->setEnabled(!destination.path.isEmpty());
    };
    QObject::connect(saveAs, &QPushButton::clicked, &dialog, [&dialog, &files, file, &destination, updateDestination] {
        QFileDialog picker(&dialog, QStringLiteral("Save FuncGraph Report"));
        picker.setObjectName(QStringLiteral("funcgraph-report-save-picker"));
        picker.setAcceptMode(QFileDialog::AcceptSave);
        picker.setOption(QFileDialog::DontConfirmOverwrite);
        picker.setNameFilter(QStringLiteral("HTML reports (*.html *.htm)"));
        picker.setDefaultSuffix(QStringLiteral("html"));
        const QFileInfo trace(file->currentData().toString());
        picker.selectFile(destination.path.isEmpty()
            ? trace.dir().filePath(trace.completeBaseName() + QStringLiteral("-funcgraph.html")) : destination.path);
        if (picker.exec() != QDialog::Accepted)
            return;
        const QFileInfo target(picker.selectedFiles().value(0));
        if (files.contains(target.canonicalFilePath())) {
            QMessageBox::warning(&dialog, title, QStringLiteral("Choose a different file. A report cannot replace an open trace."));
            return;
        }
        const bool replace = target.exists() || target.isSymLink();
        if (replace && QMessageBox::question(&dialog, title, QStringLiteral("Replace the existing file?\n%1").arg(target.fileName()),
                                            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        destination = {target.absoluteFilePath(), replace};
        updateDestination();
    });
    QObject::connect(clearDestination, &QPushButton::clicked, &dialog, [&destination, updateDestination] {
        destination = {};
        updateDestination();
    });
    updateDestination();
    auto *destinationRow = new QHBoxLayout;
    destinationRow->addWidget(destinationPath, 1);
    destinationRow->addWidget(saveAs);
    destinationRow->addWidget(clearDestination);
    form->addRow(QStringLiteral("Output:"), destinationRow);

    auto *advancedToggle = new QToolButton(&dialog);
    advancedToggle->setObjectName(QStringLiteral("funcgraph-report-advanced-toggle"));
    advancedToggle->setText(QStringLiteral("Advanced options"));
    advancedToggle->setCheckable(true);
    advancedToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    advancedToggle->setArrowType(Qt::RightArrow);
    advancedToggle->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    form->addRow(advancedToggle);
    auto *advanced = new QWidget(&dialog);
    advanced->setObjectName(QStringLiteral("funcgraph-report-advanced"));
    auto *advancedForm = new QFormLayout(advanced);
    advancedForm->setContentsMargins(0, 0, 0, 0);
    advancedForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    advancedForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->addRow(advanced);
    advanced->hide();
    auto *range = new QLineEdit(advanced);
    range->setObjectName(QStringLiteral("funcgraph-report-time-filter"));
    range->setPlaceholderText(QStringLiteral("Entire trace; e.g. +2ms:+10ms"));
    range->setToolTip(QStringLiteral("Filters the exported calls, not the opening zoom. Use seconds or offsets from the first timestamp."));
    advancedForm->addRow(QStringLiteral("Time filter:"), range);

    auto *graph = new QLineEdit(advanced);
    graph->setPlaceholderText(QStringLiteral("All function roots; e.g. ^vfs_read$"));
    advancedForm->addRow(QStringLiteral("Function roots (regex):"), graph);

    auto *vmlinux = new QLineEdit(&dialog);
    vmlinux->setPlaceholderText(QStringLiteral("Optional; override the configured kernel image"));
    auto *browse = new QPushButton(QStringLiteral("Browse…"), &dialog);
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&dialog, vmlinux] {
        const QString image = QFileDialog::getOpenFileName(&dialog, QStringLiteral("Select vmlinux"), vmlinux->text());
        if (!image.isEmpty())
            vmlinux->setText(image);
    });
    auto *imageRow = new QHBoxLayout;
    imageRow->addWidget(vmlinux);
    imageRow->addWidget(browse);
    advancedForm->addRow(QStringLiteral("Kernel image (vmlinux):"), imageRow);

    const auto refreshAdvancedLabel = [advancedToggle, range, graph, vmlinux] {
        const bool configured = !range->text().trimmed().isEmpty() || !graph->text().trimmed().isEmpty() || !vmlinux->text().isEmpty();
        advancedToggle->setText(configured ? QStringLiteral("Advanced options (modified)") : QStringLiteral("Advanced options"));
    };
    for (auto *field : {range, graph, vmlinux})
        QObject::connect(field, &QLineEdit::textChanged, &dialog, refreshAdvancedLabel);

    auto *note = new QLabel(QStringLiteral("Filters apply to the generated report. KernelShark’s current view and the trace file are unchanged."), &dialog);
    note->setWordWrap(true);
    form->addRow(note);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto *generate = buttons->button(QDialogButtonBox::Ok);
    generate->setText(QStringLiteral("Generate Report"));
    const auto showPidError = [pidError, taskPid, generate](const QString &message) {
        pidError->setText(message);
        pidError->setVisible(!message.isEmpty());
        taskPid->setAccessibleDescription(message);
        generate->setEnabled(message.isEmpty());
    };
    QObject::connect(taskPid, &QLineEdit::textChanged, &dialog, [task, tasks, showPidError](const QString &input) {
        const auto text = input.trimmed();
        bool numeric = false;
        const int pid = text.toInt(&numeric);
        const int row = numeric && pid >= 0 ? tasks->rowForPid(pid) : -1;
        task->setCurrentIndex(row >= 0 ? row : 0);
        if (text.isEmpty() || row >= 0)
            showPidError({});
        else if (!numeric || pid < 0)
            showPidError(QStringLiteral("Enter a non-negative integer PID."));
        else
            showPidError(QStringLiteral("PID %1 is not in this trace buffer.").arg(pid));
    });
    QObject::connect(task, qOverload<int>(&QComboBox::activated), &dialog, [taskPid, showPidError] {
        const QSignalBlocker blocker(taskPid);
        taskPid->clear();
        showPidError({});
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&dialog, generate] {
        if (generate->isEnabled())
            dialog.accept();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    refreshBuffers();
    if (scope) {
        buffer->setCurrentIndex(buffer->findData(scope->stream));
        const int row = tasks->rowForPid(scope->pid);
        if (row < 0) {
            window->statusBar()->showMessage(QStringLiteral("The selected Timeline task is no longer in this buffer."), 5000);
            return {};
        }
        task->setCurrentIndex(row);
        openingView->setCurrentIndex(openingView->itemData(0).toString().isEmpty() ? 2 : 0);
        refreshOpeningView();
    }
    const auto fitDialog = [&dialog, window, form, layout, buttons, scroll] {
        const auto bounds = (dialog.isVisible() ? dialog.screen() : window->screen())->availableGeometry().adjusted(12, 12, -12, -12);
        const auto margins = layout->contentsMargins();
        const int width = std::min(dialog.isVisible() ? dialog.width() : 560, bounds.width());
        const int scrollbar = scroll->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, scroll);
        const int bodyWidth = std::max(1, width - margins.left() - margins.right() - scrollbar);
        const int bodyHeight = form->hasHeightForWidth() ? form->heightForWidth(bodyWidth) : form->sizeHint().height();
        const int height = std::min(bounds.height(), bodyHeight + margins.top() + margins.bottom() + layout->spacing() + buttons->sizeHint().height());
        dialog.resize(width, height);
        const auto preferred = dialog.isVisible() ? dialog.pos()
            : window->frameGeometry().center() - QPoint(dialog.width() / 2, dialog.height() / 2);
        dialog.move(std::max(bounds.left(), std::min(preferred.x(), bounds.right() + 1 - dialog.width())),
                    std::max(bounds.top(), std::min(preferred.y(), bounds.bottom() + 1 - dialog.height())));
    };
    QObject::connect(advancedToggle, &QToolButton::toggled, &dialog, [advanced, advancedToggle, fitDialog, scroll](bool expanded) {
        advanced->setVisible(expanded);
        advancedToggle->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        fitDialog();
        if (expanded)
            scroll->ensureWidgetVisible(advancedToggle);
    });
    fitDialog();
    loadReportPresets(dialog, preset, program);
    if (dialog.exec() != QDialog::Accepted)
        return {};

    ReportRequest request;
    request.input = file->currentData().toString();
    request.destination = destination;
    request.timelineOnly = contents->currentData().toBool();
    request.reportOptions.append(request.timelineOnly ? QStringLiteral("--no-text-view") : QStringLiteral("--text-view"));
    const auto addOption = [](QStringList &options, const QString &key, const QString &value) {
        if (!value.isEmpty())
            options.append(key + QLatin1Char('=') + value);
    };
    const auto reportPreset = preset->currentData();
    if (reportPreset.isValid()) {
        if (reportPreset.toString().isEmpty())
            request.wrapperOptions.append(QStringLiteral("--no-preset"));
        else
            addOption(request.wrapperOptions, QStringLiteral("--preset"), reportPreset.toString());
    }
    const auto source = files.value(request.input).at(buffer->currentIndex());
    if (source.raw)
        request.reportOptions.append(QStringLiteral("--raw-instance=") + source.instance);
    addOption(request.reportOptions, QStringLiteral("--cpu"), cpu->currentData().toString());
    addOption(request.reportOptions, QStringLiteral("--pid"), task->currentData().toString());
    if (openingView)
        addOption(request.reportOptions, QStringLiteral("--initial-timeline-range"), openingView->currentData().toString());
    if (scope)
        addOption(request.reportOptions, QStringLiteral("--initial-timeline-color"), scope->color);
    if (scope && scope->cpu >= 0 && buffer->currentData() == scope->stream && task->currentData() == scope->pid)
        addOption(request.reportOptions, QStringLiteral("--initial-timeline-cpu"), QString::number(scope->cpu));
    if (scope && scope->depth >= 0 && buffer->currentData() == scope->stream && task->currentData() == scope->pid)
        addOption(request.reportOptions, QStringLiteral("--initial-timeline-depth"), QString::number(scope->depth));
    if (source.raw && selectedCall && selectedCall->isEnabled() && selectedCall->isChecked()) {
        const auto identity = [](const auto &entry) { return QStringLiteral("%1:%2").arg(entry.cpu).arg(entry.offset); };
        if (scope->wait) {
            const auto &wait = *scope->wait;
            addOption(request.reportOptions, QStringLiteral("--initial-raw-wait"),
                QStringLiteral("%1,%2,%3,%4").arg(identity(wait.out), identity(wait.resume),
                    wait.wake ? identity(*wait.wake) : QStringLiteral("-"),
                    wait.runnable ? QStringLiteral("runnable") : QStringLiteral("off-cpu")));
        } else {
            addOption(request.reportOptions, QStringLiteral("--initial-raw-call"), identity(*scope->call));
        }
    }
    addOption(request.reportOptions, QStringLiteral("--time-range"), range->text().trimmed());
    addOption(request.reportOptions, QStringLiteral("--graph"), graph->text().trimmed());
    addOption(request.reportOptions, QStringLiteral("--vmlinux"), vmlinux->text());
    return request;
}

void analyzeTrace(KsMainWindow *window, const TimelineReportScope *scope)
{
    if (window->findChild<QProcess *>(jobName)) {
        window->statusBar()->showMessage(QStringLiteral("FuncGraph is already generating a report."), 5000);
        return;
    }

    const TraceFiles files = openTraceFiles();
    if (files.isEmpty()) {
        QMessageBox::information(window, title, QStringLiteral("Open a trace-cmd recording or an fgcapture function-graph text file first."));
        return;
    }

    const QString configured = qEnvironmentVariable("FUNCGRAPH_FGREPORT");
    const QString program = QStandardPaths::findExecutable(configured.isEmpty() ? QStringLiteral("fgreport") : configured);
    if (program.isEmpty()) {
        QMessageBox::warning(window, title, QStringLiteral("Install fgreport on PATH or set FUNCGRAPH_FGREPORT to its executable path."));
        return;
    }

    const ReportRequest request = chooseReport(window, files, scope, program);
    if (request.input.isEmpty())
        return;

    auto *process = new ReportJob(window, request.destination);
    const auto error = process->prepare();
    if (!error.isEmpty()) {
        delete process;
        QMessageBox::warning(window, title, error);
        return;
    }

    QStringList arguments{QStringLiteral("--report-mode"), request.timelineOnly ? QStringLiteral("single") : QStringLiteral("single-windowed"),
                          QStringLiteral("-o"), process->outputPath()};
    if (request.timelineOnly)
        arguments << QStringLiteral("--windowed-compression=none");
    arguments << request.wrapperOptions << request.input;
    if (!request.reportOptions.isEmpty())
        arguments << QStringLiteral("--") << request.reportOptions;
    process->start(program, arguments);
    process->showProgress();
}
}

void analyzeTimeline(KsMainWindow *window, const TimelineReportScope &scope)
{
    analyzeTrace(window, &scope);
}

#ifdef KS_FUNCGRAPH_ABI
extern "C" const char *kshark_funcgraph_abi_v1()
{
    return KS_FUNCGRAPH_ABI;
}
#endif

extern "C" void *KSHARK_MENU_PLUGIN_INITIALIZER(void *gui)
{
    auto *window = static_cast<KsMainWindow *>(gui);
#ifdef KS_HAS_FUNCGRAPH_BRIDGE
    installCallTree(window);
#ifdef KS_HAS_TASK_TRACK_EXTENSION
    installTimeline(window);
#endif
#endif
    window->addPluginMenu(QStringLiteral("Tools/") + title, [](KsMainWindow *window) { analyzeTrace(window, nullptr); });
    return nullptr;
}
