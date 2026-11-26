#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QStatusBar>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include "KsMainWindow.hpp"
#include "libkshark-tepdata.h"

class BrowserReceiver : public QObject {
    Q_OBJECT
public:
    QUrl opened;

public slots:
    void capture(const QUrl &url) { opened = url; }
};

namespace {
void require(bool condition, const char *message)
{
    if (!condition)
        qFatal("%s", message);
}

QString rawInstance(const QString &argument)
{
    return argument == QStringLiteral("-") ? QString() : argument;
}

QString bufferLabel(const QString &instance)
{
    return instance.isEmpty() ? QStringLiteral("Main buffer") : instance;
}

QString jobFixture(const QTemporaryDir &workspace)
{
    QFile script(workspace.filePath(QStringLiteral("job-fixture")));
    require(script.open(QIODevice::WriteOnly), "could not create report worker fixture");
    script.write(R"PY(#!/usr/bin/env python3
import os
from pathlib import Path
import subprocess
import sys
import time

if '-o' not in sys.argv:
    sys.exit(0)
output = Path(sys.argv[sys.argv.index('-o') + 1])
assert os.environ['FG_REPORT_PROGRESS'] == '1'
scratch = Path(os.environ['TMPDIR'])
(scratch / 'scratch-file').write_text('temporary')
output.write_text('partial HTML')
if os.environ['FG_TEST_REPORT_JOB'] == 'fail':
    print('fixture: report failed after writing partial HTML', file=sys.stderr)
    sys.exit(1)
worker = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'])
(scratch / 'worker-pid').write_text(str(worker.pid))
os.write(2, b'x' * 9000 + b'\nfuncgraph-pro')
time.sleep(0.35)
os.write(2, b'gress:read\n')
worker.wait()
)PY");
    script.close();
    require(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner),
            "could not make report worker fixture executable");
    return script.fileName();
}

bool runningTask(qint64 pid)
{
    QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!stat.open(QIODevice::ReadOnly))
        return false;
    const auto data = stat.readAll();
    const int state = data.lastIndexOf(')') + 2;
    return state >= 2 && state < data.size() && data.at(state) != 'Z' && data.at(state) != 'X';
}
}

int main(int argc, char **argv)
{
    require(argc == 5 || argc == 6,
            "usage: report-smoke PLUGIN FGREPORT TRACE DEFAULT-INSTANCE|- [SELECTED-INSTANCE|-]");
    QTemporaryDir workspace;
    require(workspace.isValid(), "could not create test workspace");
    qputenv("XDG_CACHE_HOME", workspace.path().toLocal8Bit());
    qputenv("XDG_CONFIG_HOME", workspace.path().toLocal8Bit());
    qputenv("TMPDIR", workspace.path().toLocal8Bit());
    const auto jobMode = qEnvironmentVariable("FG_TEST_REPORT_JOB");
    require(jobMode.isEmpty() || jobMode == QStringLiteral("cancel") || jobMode == QStringLiteral("fail"),
            "FG_TEST_REPORT_JOB must be cancel or fail");
    const auto helper = jobMode.isEmpty() ? QFileInfo(QFile::decodeName(argv[2])).absoluteFilePath() : jobFixture(workspace);
    qputenv("FUNCGRAPH_FGREPORT", helper.toLocal8Bit());
    QApplication app(argc, argv);
    BrowserReceiver browser;
    QDesktopServices::setUrlHandler(QStringLiteral("file"), &browser, "capture");
    const QString defaultInstance = rawInstance(QFile::decodeName(argv[4]));
    const QString selectedInstance = argc == 6 ? rawInstance(QFile::decodeName(argv[5])) : defaultInstance;
    const QString trace = QFileInfo(QFile::decodeName(argv[3])).canonicalFilePath();
    require(!trace.isEmpty(), "trace fixture does not exist");
    bool hasPid = false;
    const auto requestedPid = qEnvironmentVariableIntValue("FG_TEST_REPORT_PID", &hasPid);
    const bool pidInputMode = qEnvironmentVariableIntValue("FG_TEST_REPORT_PID_INPUT") != 0;
    const auto scopeMode = qEnvironmentVariable("FG_TEST_REPORT_SCOPE");
    require(scopeMode.isEmpty() || (hasPid && !pidInputMode), "Timeline scope test needs FG_TEST_REPORT_PID");
    require(!pidInputMode || hasPid, "set FG_TEST_REPORT_PID to exercise exact PID entry");
    KsMainWindow window;
    window.registerPlugins(QFile::decodeName(argv[1]));
    window.show();
    QTimer::singleShot(60000, &window, [] { qFatal("timed out waiting for the report"); });
    QTimer::singleShot(0, &window, [&] {
        window.loadDataFile(trace);
        QAction *analyze = nullptr;
        QString openingRange;
#if defined(KS_HAS_FUNCGRAPH_BRIDGE) && defined(KS_HAS_TASK_TRACK_EXTENSION)
        ssize_t markerA = -1, markerB = -1;
        int64_t left = 0, right = 0;
        const auto *histogram = window.graphPtr()->glPtr()->model()->histo();
        if (!scopeMode.isEmpty()) {
            const auto *data = window.traceDataStore();
            kshark_context *context = nullptr;
            require(kshark_instance(&context), "trace context unavailable");
            int streamId = -1;
            for (ssize_t row = 0; row < data->size(); ++row) {
                const auto *entry = data->rows()[row];
                auto *stream = kshark_get_data_stream(context, entry->stream_id);
                if (entry->pid != requestedPid || !stream || (selectedInstance.isEmpty() ? !kshark_tep_is_top_stream(stream)
                       : QFile::decodeName(stream->name) != selectedInstance))
                    continue;
                streamId = entry->stream_id;
                markerB = markerB < 0 ? row : markerB;
                markerA = row;
            }
            require(streamId >= 0 && markerA > markerB, "expected multiple records in the selected task");
            const bool useMarkers = scopeMode == QStringLiteral("markers");
            const auto first = data->rows()[markerB]->ts, last = data->rows()[markerA]->ts;
            if (useMarkers) {
                kshark_set_clock_offset(context, data->rows(), data->size(), streamId, 234567891);
                for (ssize_t row = 0; row < data->size(); ++row) {
                    const auto *entry = data->rows()[row];
                    if (entry->pid == requestedPid && entry->stream_id == streamId) {
                        if (entry->ts == first + 234567891)
                            markerB = row;
                        if (entry->ts == last + 234567891)
                            markerA = row;
                    }
                }
                window.markEntry(markerA, DualMarkerState::A);
                window.markEntry(markerB, DualMarkerState::B);
                openingRange = QStringLiteral("%1ns:%2ns").arg(first).arg(last);
            }
            QMenu taskMenu;
            window.graphPtr()->prepareTaskContextMenu(&taskMenu, streamId, requestedPid);
            analyze = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-html-report"));
            require(taskMenu.actions().size() == 1 && analyze, "Timeline report action is missing");
            taskMenu.actions().first()->trigger();
            auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
            require(task, "Timeline task selector is missing");
            QElapsedTimer timer;
            timer.start();
            const QVariantList choice{streamId, requestedPid};
            while ((!analyze->isEnabled() || task->currentData().toList() != choice) && timer.elapsed() < 10000) {
                QApplication::processEvents();
                QThread::msleep(2);
            }
            if (!analyze->isEnabled() || task->currentData().toList() != choice) {
                const auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-status"));
                qWarning() << "Task" << task->currentData() << "expected" << choice << "status" << status->text();
            }
            require(analyze->isEnabled() && task->currentData().toList() == choice, "Timeline task did not become ready");
            markerA = window.traceMarkers()->markerAPos();
            markerB = window.traceMarkers()->markerBPos();
            left = histogram->min;
            right = histogram->max;
            if (!useMarkers)
                openingRange = QStringLiteral("%1ns:%2ns").arg(left).arg(right);
        }
#else
        require(scopeMode.isEmpty(), "Timeline export requires the bundled KernelShark");
#endif
        for (auto *candidate : window.findChildren<QAction *>())
            if (scopeMode.isEmpty() && candidate->text() == QStringLiteral("Analyze with FuncGraph"))
                analyze = candidate;
        require(analyze, "report menu is missing");
        QElapsedTimer openTimer;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            require(dialog, "report dialog is missing");
            auto *buffer = dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-buffer"));
            require(buffer && buffer->currentText() == bufferLabel(scopeMode.isEmpty() ? defaultInstance : selectedInstance),
                    "incorrect default buffer");
            auto *tasks = dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-task"));
            if (!tasks) {
                for (auto *combo : dialog->findChildren<QComboBox *>()) {
                    if (combo->currentText() == QStringLiteral("All tasks")) {
                        tasks = combo;
                        break;
                    }
                }
            }
            require(tasks && tasks->count() > 1, "task filter missing");
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            auto *generate = buttons ? buttons->button(QDialogButtonBox::Ok) : nullptr;
            require(generate && generate->isEnabled(), "Generate Report button is missing or disabled");
            auto *opening = dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-opening-view"));
            if (!scopeMode.isEmpty()) {
                require(opening && tasks->currentData() == requestedPid && opening->currentIndex() == 0,
                        "Timeline scope did not preselect the task and viewport");
                auto *model = qobject_cast<QStandardItemModel *>(opening->model());
                const bool useMarkers = scopeMode == QStringLiteral("markers");
                require(model && model->item(1)->isEnabled() == useMarkers, "A/B choice did not reflect marker availability");
                if (useMarkers)
                    opening->setCurrentIndex(1);
                require(opening->currentData() == openingRange, "opening range did not match the viewport or raw markers");
                if (buffer->count() > 1) {
                    const int original = buffer->currentIndex();
                    buffer->setCurrentIndex((original + 1) % buffer->count());
                    require(!model->item(0)->isEnabled() && !model->item(1)->isEnabled() &&
                            opening->currentData() == QStringLiteral("fit") && !tasks->currentData().isValid(),
                            "changing buffers carried stale Timeline filters");
                    buffer->setCurrentIndex(original);
                    tasks->setCurrentIndex(tasks->findData(requestedPid));
                    opening->setCurrentIndex(useMarkers ? 1 : 0);
                }
                generate->click();
                return;
            }
            require(!opening && !tasks->currentData().isValid(), "Tools report did not default to all tasks and time");
            auto *pidInput = dialog->findChild<QLineEdit *>(QStringLiteral("funcgraph-report-task-pid"));
            auto *pidError = dialog->findChild<QLabel *>(QStringLiteral("funcgraph-report-task-pid-error"));
            if (pidInputMode)
                require(pidInput && pidError && pidInput->isVisible() && pidError->isHidden(), "PID field or its validation message is missing");
            const int index = buffer->findText(bufferLabel(selectedInstance));
            require(index >= 0, "requested buffer not listed");
            if (selectedInstance != defaultInstance) {
                require(buffer->isEnabled(), "buffer selector is disabled despite multiple buffers");
                tasks->setCurrentIndex(1);
                if (pidInputMode) {
                    pidInput->setText(QStringLiteral("2147483647"));
                    require(!generate->isEnabled(), "a PID absent in the original buffer allowed generation");
                }
            }
            buffer->setCurrentIndex(index);
            require(tasks->currentText() == QStringLiteral("All tasks") && !tasks->currentData().isValid(),
                    "changing buffers did not reset the old task filter");
            if (pidInputMode) {
                require(pidInput->text().isEmpty() && pidError->isHidden() && generate->isEnabled(),
                        "switching buffers retained stale PID validation");
                for (const auto &invalid : {QStringLiteral("worker"), QStringLiteral("-1"), QStringLiteral("2147483648")}) {
                    pidInput->setText(invalid);
                    require(!generate->isEnabled() && pidError->isVisible() && pidError->text().contains(QStringLiteral("integer")),
                            "invalid numeric PID accepted without feedback");
                }
                pidInput->setText(QStringLiteral("2147483647"));
                require(!generate->isEnabled() && pidError->text().contains(QStringLiteral("not in this trace buffer")),
                        "a nonexistent PID did not block generation with a buffer-specific message");
                pidInput->setFocus();
                QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(pidInput, &enter);
                require(dialog->isVisible(), "Enter submitted the report despite an invalid PID");
            }
            if (hasPid) {
                const auto openMs = openTimer.nsecsElapsed() / 1e6;
                QElapsedTimer popupTimer;
                popupTimer.start();
                tasks->showPopup();
                auto *list = tasks->view();
                require(list->isVisible(), "task picker did not open");
                QApplication::processEvents();
                const auto popupMs = popupTimer.nsecsElapsed() / 1e6;
                const auto row = tasks->findData(requestedPid);
                require(row > 0 && tasks->itemText(row).endsWith(QStringLiteral("PID %1)").arg(requestedPid)),
                        "filter is missing the named task for the requested PID");
                const auto item = tasks->model()->index(row, 0);
                QElapsedTimer scrollTimer;
                scrollTimer.start();
                QPoint pick;
                do {
                    list->scrollTo(item, QAbstractItemView::PositionAtCenter);
                    QApplication::processEvents();
                    pick = list->visualRect(item).center();
                } while (list->indexAt(pick) != item && scrollTimer.elapsed() < 2000);
                if (list->indexAt(pick) != item || !list->viewport()->rect().contains(pick))
                    qWarning() << "Task row" << row << "at" << list->visualRect(item) << "viewport" << list->viewport()->rect()
                               << "hit row" << list->indexAt(pick).row();
                require(list->indexAt(pick) == item && list->viewport()->rect().contains(pick), "could not scroll to a distant task");
                auto *viewport = list->viewport();
                const auto screenPoint = viewport->mapToGlobal(pick);
                QMouseEvent press(QEvent::MouseButtonPress, pick, screenPoint, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease, pick, screenPoint, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(viewport, &press);
                QApplication::sendEvent(viewport, &release);
                require(!list->isVisible() && tasks->currentData().toInt() == requestedPid,
                        "clicking a task did not select the requested PID");
                if (pidInputMode) {
                    require(pidInput->text().isEmpty() && pidError->isHidden() && generate->isEnabled(),
                            "mouse selection did not override an invalid PID field");
                    pidInput->insert(QStringLiteral(" %1 ").arg(requestedPid));
                    require(tasks->currentData() == requestedPid && pidError->isHidden() && generate->isEnabled(),
                            "typing an exact PID did not select that task");
                    pidInput->clear();
                    require(!tasks->currentData().isValid() && generate->isEnabled(), "clearing PID did not restore All tasks");
                    pidInput->insert(QString::number(requestedPid));
                    require(tasks->currentData() == requestedPid, "PID was not found again after clearing the field");
                    qInfo("PASS exact PID entry: %d selected in %d choices", requestedPid, tasks->count());
                } else {
                    qInfo("Report task picker: %d choices, dialog %.1f ms, popup %.1f ms", tasks->count(), openMs, popupMs);
                }
            }
            generate->click();
        });
        openTimer.start();
        analyze->trigger();
        const auto *process = window.findChild<QProcess *>(QStringLiteral("funcgraph-report-job"));
        require(process, "report process did not start");
        const auto arguments = process->arguments();
        const auto range = arguments.filter(QRegularExpression(QStringLiteral("^--initial-timeline-range=")));
        require(openingRange.isEmpty() ? range.isEmpty() : range == QStringList{QStringLiteral("--initial-timeline-range=") + openingRange},
                "wrong report opening range argument");
        require(arguments.filter(QRegularExpression(QStringLiteral("^--time-range="))).isEmpty(),
                "opening view was passed as a destructive time filter");
#if defined(KS_HAS_FUNCGRAPH_BRIDGE) && defined(KS_HAS_TASK_TRACK_EXTENSION)
        if (!scopeMode.isEmpty())
            require(histogram->min == left && histogram->max == right && window.traceMarkers()->markerAPos() == markerA &&
                    window.traceMarkers()->markerBPos() == markerB, "report changed KernelShark viewport or markers");
#endif
        const auto instances = arguments.filter(QRegularExpression(QStringLiteral("^--raw-instance(?:=|$)")));
        require(selectedInstance.isEmpty() ? instances.isEmpty() :
                instances == QStringList{QStringLiteral("--raw-instance=") + selectedInstance}, "wrong raw-instance option");
        const auto pids = arguments.filter(QRegularExpression(QStringLiteral("^--pid(?:=|$)")));
        require(hasPid ? pids == QStringList{QStringLiteral("--pid=%1").arg(requestedPid)} : pids.isEmpty(), "wrong report PID option");
        const int outputFlag = arguments.indexOf(QStringLiteral("-o"));
        require(outputFlag >= 0, "report output option is missing");
        const auto output = arguments.value(outputFlag + 1);
        if (!jobMode.isEmpty()) {
            const auto reportDir = QFileInfo(output).absolutePath();
            if (jobMode == QStringLiteral("fail")) {
                auto *poll = new QTimer(&window);
                QObject::connect(poll, &QTimer::timeout, &window, [&, poll, reportDir] {
                    auto *error = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                    if (!error)
                        return;
                    poll->stop();
                    require(error->detailedText().contains(QStringLiteral("fixture: report failed")), "report error lost its diagnostic");
                    require(!QFileInfo::exists(reportDir) && browser.opened.isEmpty(), "failure retained a partial report or opened it");
                    error->accept();
                    qInfo("PASS report failure: details shown, partial output discarded, browser not opened");
                    window.close();
                });
                poll->start(10);
                return;
            }

            const auto scratch = process->processEnvironment().value(QStringLiteral("TMPDIR"));
            auto *poll = new QTimer(&window);
            QObject::connect(poll, &QTimer::timeout, &window, [&, poll, process, analyze, scratch, reportDir] {
                auto *label = window.findChild<QLabel *>(QStringLiteral("funcgraph-report-progress"));
                auto *cancel = window.findChild<QPushButton *>(QStringLiteral("funcgraph-report-cancel"));
                if (!label || !cancel || label->text() != QStringLiteral("Reading trace…"))
                    return;
                poll->stop();
                require(label->isVisible() && cancel->isVisible() && cancel->isEnabled(), "report progress is not interactive");
                require(scratch.startsWith(reportDir + QLatin1Char('/')), "temporary files are not isolated in the report workspace");
                QFile workerFile(QDir(scratch).filePath(QStringLiteral("worker-pid")));
                require(workerFile.open(QIODevice::ReadOnly), "child worker did not start");
                const auto child = workerFile.readAll().toLongLong();
                const auto parent = process->processId();
                require(runningTask(parent) && runningTask(child), "report fixture processes were not running");
                analyze->trigger();
                require(window.findChildren<QProcess *>(QStringLiteral("funcgraph-report-job")).size() == 1,
                        "duplicate report action launched another worker");
                QObject::connect(window.statusBar(), &QStatusBar::messageChanged, &window,
                                 [&, reportDir, parent, child](const QString &message) {
                    if (message != QStringLiteral("FuncGraph report cancelled."))
                        return;
                    QTimer::singleShot(0, &window, [&, reportDir, parent, child] {
                        QElapsedTimer timeout;
                        timeout.start();
                        while (runningTask(child) && timeout.elapsed() < 2000)
                            QThread::msleep(2);
                        require(!runningTask(parent) && !runningTask(child), "cancel left a report process running");
                        require(!QFileInfo::exists(reportDir) && browser.opened.isEmpty(), "cancel retained or opened partial HTML");
                        require(!window.findChild<QPushButton *>(QStringLiteral("funcgraph-report-cancel")), "cancel left stale progress controls");
                        qInfo("PASS report cancel: split progress, duplicate guard, worker teardown, workspace cleanup");
                        window.close();
                    });
                });
                cancel->click();
            });
            poll->start(10);
            return;
        }
        QObject::connect(window.statusBar(), &QStatusBar::messageChanged, &window, [&, output](const QString &message) {
            if (message != QStringLiteral("FuncGraph report: ") + output)
                return;
            QFile html(output);
            require(html.open(QIODevice::ReadOnly) && html.peek(128).toLower().contains("<!doctype html>"),
                    "report was not rendered as HTML");
            require(browser.opened == QUrl::fromLocalFile(output), "successful report did not open in the browser");
            require(!QFileInfo::exists(QFileInfo(output).absolutePath() + QStringLiteral("/work")), "successful report retained scratch files");
            if (!scopeMode.isEmpty())
                require(html.readAll().contains("data-default-view=\"timeline\""), "scope report did not open on Timeline");
            qInfo("PASS report: %s (%s)", qPrintable(trace), qPrintable(bufferLabel(selectedInstance)));
            window.close();
        });
    });
    const auto result = app.exec();
    QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
    return result;
}

#include "report_smoke.moc"
