#include <cstdlib>
#include <memory>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>

#include "KsMainWindow.hpp"
#include "libkshark-tepdata.h"
#include "preset.hpp"

#ifdef KS_HAS_FUNCGRAPH_BRIDGE
void installCallTree(KsMainWindow *window);
#ifdef KS_HAS_TASK_TRACK_EXTENSION
void installTimeline(KsMainWindow *window);
#endif
#endif

namespace {
const auto title = QStringLiteral("Analyze with FuncGraph");
const auto jobName = QStringLiteral("funcgraph-report-job");

struct TraceBuffer {
    int streamId;
    QString instance;
};

using TraceFiles = QMap<QString, QVector<TraceBuffer>>;

struct ReportRequest {
    QString input;
    QStringList wrapperOptions;
    QStringList reportOptions;
};

TraceFiles openTraceFiles()
{
    kshark_context *context = nullptr;
    TraceFiles files;
    if (!kshark_instance(&context))
        return files;

    for (int id : KsUtils::getStreamIdList(context)) {
        auto *stream = kshark_get_data_stream(context, id);
        if (!stream || !stream->file || !kshark_is_tep(stream) || !stream->tasks || !stream->tasks->count)
            continue;
        const QString path = QFileInfo(QFile::decodeName(stream->file)).canonicalFilePath();
        if (path.isEmpty())
            continue;
        if (kshark_tep_is_top_stream(stream))
            files[path].prepend({id, {}});
        else
            files[path].append({id, QString::fromLocal8Bit(stream->name)});
    }
    return files;
}

void populateFilters(int streamId, QComboBox *cpu, QComboBox *task)
{
    cpu->clear();
    cpu->addItem(QStringLiteral("All CPUs"));
    task->clear();
    task->addItem(QStringLiteral("All tasks"));

    kshark_context *context = nullptr;
    if (!kshark_instance(&context))
        return;

    auto *stream = kshark_get_data_stream(context, streamId);
    if (!stream)
        return;

    for (int index = 0; index < stream->n_cpus; ++index)
        cpu->addItem(QStringLiteral("CPU %1").arg(index), index);

    int *pids = nullptr;
    const auto count = kshark_get_task_pids(context, streamId, &pids);
    const std::unique_ptr<int, decltype(&std::free)> ownedPids(pids, &std::free);
    QMap<int, QString> tasks;
    for (ssize_t index = 0; pids && index < count; ++index) {
        const int pid = pids[index];
        const std::unique_ptr<char, decltype(&std::free)> name(kshark_comm_from_pid(streamId, pid), &std::free);
        tasks[pid] = name ? QString::fromLocal8Bit(name.get()) : QString();
    }
    for (auto it = tasks.cbegin(); it != tasks.cend(); ++it) {
        const QString label = it.value().isEmpty() ? QStringLiteral("PID %1").arg(it.key())
            : QStringLiteral("%1 (PID %2)").arg(it.value()).arg(it.key());
        task->addItem(label, it.key());
    }
}

ReportRequest chooseReport(KsMainWindow *window, const TraceFiles &files)
{
    QDialog dialog(window);
    dialog.setWindowTitle(title);
    auto *form = new QFormLayout(&dialog);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto *file = new QComboBox(&dialog);
    file->addItems(files.keys());
    file->setEnabled(files.size() > 1);
    form->addRow(QStringLiteral("Trace file:"), file);

    auto *buffer = new QComboBox(&dialog);
    buffer->setObjectName(QStringLiteral("funcgraph-report-buffer"));
    buffer->setToolTip(QStringLiteral("Analyze one non-empty buffer. Data from other buffers is not included."));
    form->addRow(QStringLiteral("Trace buffer:"), buffer);
    auto *cpu = new QComboBox(&dialog);
    auto *task = new QComboBox(&dialog);
    task->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    task->setMinimumContentsLength(24);
    form->addRow(QStringLiteral("CPU:"), cpu);
    form->addRow(QStringLiteral("Task:"), task);
    const auto refreshFilters = [buffer, cpu, task] {
        if (buffer->currentIndex() >= 0)
            populateFilters(buffer->currentData().toInt(), cpu, task);
    };
    const auto refreshBuffers = [&files, file, buffer, refreshFilters] {
        const QSignalBlocker blocker(buffer);
        buffer->clear();
        const auto &buffers = files.value(file->currentText());
        for (const auto &source : buffers)
            buffer->addItem(source.instance.isEmpty() ? QStringLiteral("Main buffer") : source.instance, source.streamId);
        buffer->setEnabled(buffers.size() > 1);
        refreshFilters();
    };
    QObject::connect(buffer, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshFilters);
    QObject::connect(file, &QComboBox::currentTextChanged, &dialog, refreshBuffers);
    refreshBuffers();

    auto *range = new QLineEdit(&dialog);
    range->setPlaceholderText(QStringLiteral("Entire trace; e.g. +2ms:+10ms"));
    range->setToolTip(QStringLiteral("Use timestamps in seconds or offsets relative to the first timestamp."));
    form->addRow(QStringLiteral("Time range:"), range);

    auto *graph = new QLineEdit(&dialog);
    graph->setPlaceholderText(QStringLiteral("All function roots; e.g. ^vfs_read$"));
    form->addRow(QStringLiteral("Function roots (regex):"), graph);

    auto *preset = new QLineEdit(&dialog);
    const auto selection = window->property(timelinePresetProperty);
    preset->setText(selection.toString());
    preset->setPlaceholderText(QStringLiteral("Use the configured default preset"));
    form->addRow(QStringLiteral("Preset name:"), preset);
    auto *noPreset = new QCheckBox(QStringLiteral("Do not select a preset"), &dialog);
    noPreset->setToolTip(QStringLiteral("Skip preset selection; configuration defaults still apply."));
    QObject::connect(noPreset, &QCheckBox::toggled, preset, &QLineEdit::setDisabled);
    noPreset->setChecked(selection.isValid() ? selection.toString().isEmpty() : qEnvironmentVariableIntValue(noStartupPreset));
    form->addRow(QString(), noPreset);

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
    form->addRow(QStringLiteral("Kernel image (vmlinux):"), imageRow);

    auto *note = new QLabel(QStringLiteral("Filters apply to the generated report. KernelShark’s current view and the trace file are unchanged."), &dialog);
    note->setWordWrap(true);
    form->addRow(note);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Generate Report"));
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    dialog.resize(580, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted)
        return {};

    ReportRequest request;
    request.input = file->currentText();
    const auto addOption = [](QStringList &options, const QString &key, const QString &value) {
        if (!value.isEmpty())
            options.append(key + QLatin1Char('=') + value);
    };
    if (noPreset->isChecked())
        request.wrapperOptions.append(QStringLiteral("--no-preset"));
    else
        addOption(request.wrapperOptions, QStringLiteral("--preset"), preset->text().trimmed());
    addOption(request.reportOptions, QStringLiteral("--raw-instance"),
              files.value(request.input).at(buffer->currentIndex()).instance);
    addOption(request.reportOptions, QStringLiteral("--cpu"), cpu->currentData().toString());
    addOption(request.reportOptions, QStringLiteral("--pid"), task->currentData().toString());
    addOption(request.reportOptions, QStringLiteral("--time-range"), range->text().trimmed());
    addOption(request.reportOptions, QStringLiteral("--graph"), graph->text().trimmed());
    addOption(request.reportOptions, QStringLiteral("--vmlinux"), vmlinux->text());
    return request;
}

void analyzeTrace(KsMainWindow *window)
{
    if (window->findChild<QProcess *>(jobName)) {
        window->statusBar()->showMessage(QStringLiteral("FuncGraph is already generating a report."), 5000);
        return;
    }

    const TraceFiles files = openTraceFiles();
    if (files.isEmpty()) {
        QMessageBox::information(window, title, QStringLiteral("Open a local trace-cmd file containing events first."));
        return;
    }

    const QString configured = qEnvironmentVariable("FUNCGRAPH_FGREPORT");
    const QString program = QStandardPaths::findExecutable(configured.isEmpty() ? QStringLiteral("fgreport") : configured);
    if (program.isEmpty()) {
        QMessageBox::warning(window, title, QStringLiteral("Install fgreport on PATH or set FUNCGRAPH_FGREPORT to its executable path."));
        return;
    }

    const ReportRequest request = chooseReport(window, files);
    if (request.input.isEmpty())
        return;

    auto directory = std::make_shared<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/funcgraph-kernelshark-XXXXXX"));
    if (!directory->isValid()) {
        QMessageBox::warning(window, title, directory->errorString());
        return;
    }

    const QString output = directory->filePath(QStringLiteral("report.html"));
    auto *process = new QProcess(window);
    auto log = std::make_shared<QByteArray>();
    process->setObjectName(jobName);
    process->setProcessChannelMode(QProcess::MergedChannels);
    const auto collect = [process, log] {
        log->append(process->readAllStandardOutput());
        if (log->size() > 8192)
            log->remove(0, log->size() - 8192);
    };
    QObject::connect(process, &QProcess::readyReadStandardOutput, window, collect);
    QObject::connect(process, &QProcess::errorOccurred, window, [window, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            const QString detail = process->errorString();
            process->deleteLater();
            window->statusBar()->clearMessage();
            QMessageBox::warning(window, title, detail);
        }
    });
    QObject::connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), window,
        [window, process, directory, output, log, collect](int code, QProcess::ExitStatus status) {
            collect();
            process->deleteLater();
            if (status == QProcess::NormalExit && code == 0 && QFileInfo(output).isFile()) {
                directory->setAutoRemove(false);
                window->statusBar()->showMessage(QStringLiteral("FuncGraph report: %1").arg(output), 15000);
            } else {
                window->statusBar()->clearMessage();
                QMessageBox error(QMessageBox::Warning, title, QStringLiteral("FuncGraph could not generate the report."),
                                  QMessageBox::Ok, window);
                error.setDetailedText(QString::fromLocal8Bit(*log));
                error.exec();
            }
        });
    window->statusBar()->showMessage(QStringLiteral("Generating FuncGraph report…"));
    QStringList arguments{QStringLiteral("--open"), QStringLiteral("--report-mode"), QStringLiteral("single-windowed"),
                          QStringLiteral("-o"), output};
    arguments << request.wrapperOptions << request.input;
    if (!request.reportOptions.isEmpty())
        arguments << QStringLiteral("--") << request.reportOptions;
    process->start(program, arguments);
}
}

extern "C" void *KSHARK_MENU_PLUGIN_INITIALIZER(void *gui)
{
    auto *window = static_cast<KsMainWindow *>(gui);
#ifdef KS_HAS_FUNCGRAPH_BRIDGE
    installCallTree(window);
#ifdef KS_HAS_TASK_TRACK_EXTENSION
    installTimeline(window);
#endif
#endif
    window->addPluginMenu(QStringLiteral("Tools/") + title, analyzeTrace);
    return nullptr;
}
