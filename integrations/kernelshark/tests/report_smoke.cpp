#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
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
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStatusBar>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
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

void writeExistingReport(const QString &path)
{
    QFile existing(path);
    require(existing.open(QIODevice::WriteOnly) && existing.write("original report") == 15,
            "could not create existing report fixture");
}

void checkExistingReport(const QString &path)
{
    QFile existing(path);
    require(existing.open(QIODevice::ReadOnly) && existing.readAll() == "original report",
            "the original report was changed");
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
    const auto saveMode = qEnvironmentVariable("FG_TEST_REPORT_SAVE");
    require(saveMode.isEmpty() || QStringList{QStringLiteral("new"), QStringLiteral("replace"), QStringLiteral("decline"),
                QStringLiteral("clear"), QStringLiteral("late"), QStringLiteral("trace")}.contains(saveMode),
            "unexpected FG_TEST_REPORT_SAVE mode");
    const auto destination = workspace.filePath(QStringLiteral("kept report #1.html"));
    const bool existingReport = saveMode == QStringLiteral("replace") || saveMode == QStringLiteral("decline");
    const bool saveReport = saveMode == QStringLiteral("new") || saveMode == QStringLiteral("replace") || saveMode == QStringLiteral("late");
    if (existingReport)
        writeExistingReport(destination);
    const auto helper = jobMode.isEmpty() ? QFileInfo(QFile::decodeName(argv[2])).absoluteFilePath() : jobFixture(workspace);
    qputenv("FUNCGRAPH_FGREPORT", helper.toLocal8Bit());
    QApplication app(argc, argv);
    BrowserReceiver browser;
    QDesktopServices::setUrlHandler(QStringLiteral("file"), &browser, "capture");
    const QString defaultInstance = rawInstance(QFile::decodeName(argv[4]));
    const QString selectedInstance = argc == 6 ? rawInstance(QFile::decodeName(argv[5])) : defaultInstance;
    const bool textInput = qEnvironmentVariableIntValue("FG_TEST_REPORT_TEXT") != 0;
    const auto sourceLabel = [textInput](const QString &instance) {
        return textInput ? QStringLiteral("Text recording") : bufferLabel(instance);
    };
    const QString trace = QFileInfo(QFile::decodeName(argv[3])).canonicalFilePath();
    require(!trace.isEmpty(), "trace fixture does not exist");
    const auto secondTrace = qEnvironmentVariable("FG_TEST_REPORT_SECOND_TRACE");
    require(secondTrace.isEmpty() || (QFileInfo(secondTrace).canonicalFilePath() == secondTrace && secondTrace != trace &&
            QFileInfo(secondTrace).fileName() == QFileInfo(trace).fileName()), "second trace must be a different file with the same base name");
    bool hasPid = false;
    const auto requestedPid = qEnvironmentVariableIntValue("FG_TEST_REPORT_PID", &hasPid);
    const bool pidInputMode = qEnvironmentVariableIntValue("FG_TEST_REPORT_PID_INPUT") != 0;
    const auto scopeMode = qEnvironmentVariable("FG_TEST_REPORT_SCOPE");
    const bool toolbarReflow = qEnvironmentVariableIntValue("FG_TEST_REPORT_TOOLBAR_REFLOW") != 0;
    require(!toolbarReflow || !scopeMode.isEmpty(), "Toolbar reflow test needs FG_TEST_REPORT_SCOPE");
    const auto scopeColor = qEnvironmentVariable("FG_TEST_REPORT_COLOR", "context");
    bool hasScopeCpu = false;
    const auto scopeCpu = qEnvironmentVariableIntValue("FG_TEST_REPORT_VIEW_CPU", &hasScopeCpu);
    bool hasScopeDepth = false;
    const auto scopeDepth = qEnvironmentVariableIntValue("FG_TEST_REPORT_VIEW_DEPTH", &hasScopeDepth);
    const auto focusMode = qEnvironmentVariable("FG_TEST_REPORT_CALL");
    const auto waitPhase = qEnvironmentVariable("FG_TEST_REPORT_WAIT");
    require((focusMode.isEmpty() && waitPhase.isEmpty()) || !scopeMode.isEmpty(), "selection handoff needs a Timeline scope");
    require(waitPhase.isEmpty() || (focusMode.isEmpty() && (waitPhase == QStringLiteral("off-cpu") ||
            waitPhase == QStringLiteral("runnable"))), "unexpected wait handoff test mode");
    const bool timelineOnly = qEnvironmentVariableIntValue("FG_TEST_REPORT_TIMELINE_ONLY") != 0;
    const bool expectGzip = qEnvironmentVariableIntValue("FG_TEST_REPORT_EXPECT_GZIP") != 0;
    const bool compactDialog = qEnvironmentVariableIntValue("FG_TEST_REPORT_COMPACT_DIALOG") != 0;
    const auto presetMode = qEnvironmentVariable("FG_TEST_REPORT_PRESET");
    require(presetMode.isEmpty() || QStringList{QStringLiteral("default"), QStringLiteral("named"),
                QStringLiteral("inherited"), QStringLiteral("none"), QStringLiteral("environment"),
                QStringLiteral("unavailable")}.contains(presetMode), "unexpected report preset test mode");
    if (!presetMode.isEmpty() && presetMode != QStringLiteral("unavailable")) {
        QFile config(workspace.filePath(QStringLiteral("presets.ini")));
        require(config.open(QIODevice::WriteOnly), "could not create report preset fixture");
        config.write("[fgreport]\npreset = alpha\n[default]\nno-btf = true\nraw-instance = not-in-recording\n"
                     "[preset alpha]\n[preset beta]\n");
        config.close();
        qputenv("FG_CONFIG", QFile::encodeName(config.fileName()));
        qunsetenv("FG_PRESET");
        qunsetenv("FUNCGRAPH_KERNELSHARK_NO_PRESET");
        if (presetMode == QStringLiteral("environment"))
            qputenv("FG_PRESET", "beta");
    }
    require(scopeMode.isEmpty() || (hasPid && !pidInputMode), "Timeline scope test needs FG_TEST_REPORT_PID");
    require(!pidInputMode || hasPid, "set FG_TEST_REPORT_PID to exercise exact PID entry");
    KsMainWindow window;
    window.registerPlugins(QFile::decodeName(argv[1]));
    window.show();
    QTimer::singleShot(60000, &window, [] { qFatal("timed out waiting for the report"); });
    QTimer::singleShot(0, &window, [&] {
        window.loadDataFile(trace);
        if (!secondTrace.isEmpty())
            window.appendDataFile(secondTrace);
        QAction *analyze = nullptr;
        QString openingRange;
        QString focusIdentity;
        QString waitIdentity;
        QMenu *reportMenu = nullptr;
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
            auto *color = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-color"));
            require(color, "Timeline color selector is missing");
            const auto label = scopeColor == QStringLiteral("cpu") ? QStringLiteral("CPU") :
                               scopeColor == QStringLiteral("function") ? QStringLiteral("Function") : QStringLiteral("Context");
            color->setCurrentText(label);
            require(color->currentText() == label, "could not set the native Timeline color");
            if (hasScopeCpu) {
                auto *cpu = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
                require(cpu && cpu->findData(scopeCpu) > 0, "selected display CPU is not available");
                cpu->setCurrentIndex(cpu->findData(scopeCpu));
            }
            if (hasScopeDepth) {
                auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
                require(depth && depth->findData(1) > 0, "one-level display is not available");
                depth->setCurrentIndex(depth->findData(1));
            }
#if defined(KS_HAS_EVENT_MENU_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
            if (!waitPhase.isEmpty()) {
                const ssize_t out = 0, resume = data->size() - 1;
                ssize_t wake = -1;
                for (ssize_t row = out + 1; row < resume; ++row) {
                    char *rawName = kshark_get_event_name(data->rows()[row]);
                    const auto name = QString::fromLocal8Bit(rawName);
                    std::free(rawName);
                    if (name.endsWith(QStringLiteral("sched_wakeup"))) {
                        wake = row;
                        break;
                    }
                }
                require(wake >= 0, "expected an actual wakeup in the wait fixture");
                const auto identity = [&](ssize_t row) {
                    const auto *entry = data->rows()[row];
                    return QStringLiteral("%1:%2").arg(entry->cpu).arg(entry->offset);
                };
                const ssize_t selected = waitPhase == QStringLiteral("runnable") ? wake : out;
                QMenu eventMenu;
                window.viewPtr()->prepareEventContextMenu(&eventMenu, size_t(selected));
                if (selected == out) {
                    auto *switchMenu = eventMenu.findChild<QMenu *>(QStringLiteral("funcgraph-event-switch-menu"));
                    if (switchMenu)
                        switchMenu->aboutToShow();
                }
                auto *inspect = eventMenu.findChild<QAction *>(selected == out ? QStringLiteral("funcgraph-inspect-switch-out") :
                                                                                QStringLiteral("funcgraph-inspect-wait"));
                require(inspect, "wait inspection action is missing");
                inspect->trigger();
                QElapsedTimer waiting;
                waiting.start();
                while (window.viewPtr()->selectedRow() != selected && waiting.elapsed() < 10000) {
                    QApplication::processEvents();
                    QThread::msleep(2);
                }
                require(window.viewPtr()->selectedRow() == selected, "wait phase inspection did not select its event");
                waitIdentity = QStringLiteral("%1,%2,%3,%4").arg(identity(out), identity(resume), identity(wake), waitPhase);
            }
            if (!focusMode.isEmpty()) {
                for (ssize_t row = data->size() - 1; row >= 0; --row) {
                    const auto *entry = data->rows()[row];
                    if (entry->stream_id != streamId || entry->pid != requestedPid)
                        continue;
                    char *rawName = kshark_get_event_name(entry);
                    const auto event = QString::fromLocal8Bit(rawName);
                    std::free(rawName);
                    if (!event.endsWith(QStringLiteral("funcgraph_entry")) && !event.endsWith(QStringLiteral("fgraph_retaddr_entry")))
                        continue;
                    QMenu eventMenu;
                    window.viewPtr()->prepareEventContextMenu(&eventMenu, size_t(row));
                    auto *inspect = eventMenu.findChild<QAction *>(QStringLiteral("funcgraph-inspect-event"));
                    require(inspect, "call inspection action is missing");
                    inspect->trigger();
                    focusIdentity = QStringLiteral("%1:%2").arg(entry->cpu).arg(entry->offset);
                    break;
                }
                require(!focusIdentity.isEmpty(), "fixture does not contain a call in the selected task");
            }
#endif
            if (toolbarReflow) {
                auto *toolbar = window.findChild<QToolBar *>(QStringLiteral("funcgraph-timeline-toolbar"));
                auto *reportButton = window.findChild<QToolButton *>(QStringLiteral("funcgraph-timeline-html-report-button"));
                auto *view = window.findChild<QToolButton *>(QStringLiteral("funcgraph-timeline-view"));
                auto *cpu = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
                auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
                auto *coverage = window.findChild<QToolButton *>(QStringLiteral("funcgraph-timeline-coverage-button"));
                require(toolbar && reportButton && view && view->menu() && cpu && find && coverage,
                        "missing Timeline toolbar controls");
                const auto fits = [toolbar](const QWidget *button) {
                    return button && button->isVisible() && button->visibleRegion().contains(button->rect()) &&
                           toolbar->rect().contains(QRect(button->mapTo(toolbar, QPoint()), button->size()));
                };
                const auto resize = [&](int width) {
                    window.resize(width, 850);
                    QApplication::processEvents();
                    QApplication::processEvents();
                };
                constexpr int wide = 1720;
                resize(wide);
                if (!fits(reportButton))
                    qWarning() << "Wide report toolbar" << toolbar->size() << toolbar->sizeHint() << "button"
                               << reportButton->isVisible() << reportButton->geometry() << reportButton->sizeHint()
                               << reportButton->visibleRegion();
                require(fits(reportButton), "wide Timeline report button is missing");
                resize(640);
                require(window.width() < wide && fits(task) && fits(cpu) && fits(view) && fits(coverage) &&
                        fits(toolbar->widgetForAction(find)) && !reportButton->isVisible() && analyze->isEnabled(),
                        "narrow Timeline did not reserve room for its core controls and keep report available");
                qInfo() << "PASS Timeline report toolbar reflow at" << window.width() << "logical pixels";
                resize(wide);
                require(fits(reportButton), "widening did not restore the directly accessible report button");
                resize(640);
                reportMenu = view->menu();
                reportMenu->popup(view->mapToGlobal(view->rect().bottomLeft()));
                require(reportMenu->isVisible() && reportMenu->actions().contains(analyze) && analyze->isEnabled(),
                        "View menu did not expose the indexed HTML report action");
                reportMenu->setActiveAction(analyze);
                if (const auto screenshot = qEnvironmentVariable("FG_TEST_REPORT_TOOLBAR_SCREENSHOT"); !screenshot.isEmpty()) {
                    QApplication::processEvents();
                    const auto bounds = window.frameGeometry().united(reportMenu->frameGeometry());
                    require(window.screen()->grabWindow(0, bounds.x(), bounds.y(), bounds.width(), bounds.height()).save(screenshot),
                            "could not save the narrow HTML report menu screenshot");
                }
            }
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
        if (presetMode == QStringLiteral("inherited"))
            window.setProperty("funcgraphTimelinePreset", QStringLiteral("beta"));
        const auto originalPreset = window.property("funcgraphTimelinePreset");
        QElapsedTimer openTimer;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            require(dialog, "report dialog is missing");
            auto *file = dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-file"));
            require(file, "trace selector is missing");
            if (!secondTrace.isEmpty()) {
                const int first = file->findData(trace), second = file->findData(secondTrace);
                require(first >= 0 && second >= 0 && first != second && file->itemText(first) != file->itemText(second),
                        "same-named files are not distinguishable");
                file->setCurrentIndex(second);
            }
            auto *buffer = dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-buffer"));
            require(buffer && buffer->currentText() == sourceLabel(scopeMode.isEmpty() ? defaultInstance : selectedInstance),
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
            if (!saveMode.isEmpty()) {
                auto *saveAs = dialog->findChild<QPushButton *>(QStringLiteral("funcgraph-report-save-as"));
                auto *clearDestination = dialog->findChild<QPushButton *>(QStringLiteral("funcgraph-report-clear-destination"));
                auto *field = dialog->findChild<QLineEdit *>(QStringLiteral("funcgraph-report-destination"));
                require(saveAs && clearDestination && field && field->text().isEmpty() && !clearDestination->isEnabled(),
                        "report did not offer a temporary preview by default");
                const bool protectTrace = saveMode == QStringLiteral("trace");
                QTimer::singleShot(0, dialog, [&, protectTrace] {
                    auto *picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                    require(picker && picker->objectName() == QStringLiteral("funcgraph-report-save-picker"), "save picker did not open");
                    picker->selectFile(protectTrace ? trace : destination);
                    if (existingReport || protectTrace) {
                        QTimer::singleShot(0, dialog, [&, protectTrace] {
                            auto *confirm = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                            require(confirm, "existing file did not receive confirmation");
                            if (protectTrace) {
                                require(confirm->text().contains(QStringLiteral("cannot replace an open trace")), "open trace was not protected");
                                confirm->button(QMessageBox::Ok)->click();
                            } else {
                                confirm->button(saveMode == QStringLiteral("decline") ? QMessageBox::No : QMessageBox::Yes)->click();
                            }
                        });
                    }
                    require(QMetaObject::invokeMethod(picker, "accept"), "could not select a save filename");
                });
                saveAs->click();
                if (saveMode == QStringLiteral("clear")) {
                    require(field->text() == destination && clearDestination->isEnabled(), "save filename is not shown");
                    clearDestination->click();
                }
                require(field->text() == (saveReport ? destination : QString()) && clearDestination->isEnabled() == saveReport,
                        "report destination choice did not update");
                require(!QFileInfo::exists(destination) || existingReport, "destination was created before generation");
                if (existingReport)
                    checkExistingReport(destination);
            }
            auto *preset = dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-preset"));
            require(preset && !preset->isEditable() && !preset->itemData(0).isValid() &&
                    preset->itemText(1) == QStringLiteral("No preset"), "preset choices are missing");
            if (!presetMode.isEmpty()) {
                const bool unavailable = presetMode == QStringLiteral("unavailable");
                const bool inherited = presetMode == QStringLiteral("inherited");
                require(preset->currentIndex() == (inherited ? 2 : 0), "initial report preset does not match the Timeline");
                if (presetMode == QStringLiteral("none"))
                    preset->setCurrentIndex(1);
                const auto expectedLabel = unavailable ? QStringLiteral("Configured default (list unavailable)") :
                    presetMode == QStringLiteral("environment") ? QStringLiteral("Default (beta)") : QStringLiteral("Default (alpha)");
                QElapsedTimer catalogTimer;
                catalogTimer.start();
                while (preset->itemText(0) != expectedLabel && catalogTimer.elapsed() < 5000) {
                    QApplication::processEvents();
                    QThread::msleep(2);
                }
                require(preset->itemText(0) == expectedLabel && generate->isEnabled(), "preset catalog did not resolve without blocking export");
                if (!unavailable) {
                    require(preset->count() == 4 && preset->findData(QStringLiteral("alpha")) > 0 &&
                            preset->findData(QStringLiteral("beta")) > 0, "named presets not loaded or duplicated");
                    if (presetMode == QStringLiteral("named"))
                        preset->setCurrentIndex(preset->findData(QStringLiteral("beta")));
                    require(preset->currentIndex() == (presetMode == QStringLiteral("none") ? 1 :
                            inherited || presetMode == QStringLiteral("named") ? preset->findData(QStringLiteral("beta")) : 0),
                            "catalog changed the user's current selection");
                }
                qInfo("PASS report preset: %s (%s)", qPrintable(presetMode), qPrintable(preset->currentText()));
            }
            if (compactDialog) {
                const auto screen = dialog->screen()->availableGeometry();
                const auto checkGeometry = [&] {
                    require(screen.contains(dialog->frameGeometry()), "report dialog does not fit the available screen");
                    require(screen.contains(QRect(generate->mapToGlobal(QPoint()), generate->size())),
                            "Generate Report is not reachable on the small screen");
                };
                checkGeometry();
                const auto selectedTrace = secondTrace.isEmpty() ? trace : secondTrace;
                require(file->currentText().startsWith(QFileInfo(selectedTrace).fileName()) &&
                        file->currentData().toString() == selectedTrace && file->toolTip() == selectedTrace &&
                        (secondTrace.isEmpty() || !file->currentText().contains(selectedTrace)),
                        "trace display lost the full path or still uses it as the file name");
                auto *toggle = dialog->findChild<QToolButton *>(QStringLiteral("funcgraph-report-advanced-toggle"));
                auto *body = dialog->findChild<QScrollArea *>(QStringLiteral("funcgraph-report-scroll"));
                auto *timeFilter = dialog->findChild<QLineEdit *>(QStringLiteral("funcgraph-report-time-filter"));
                require(toggle && body && timeFilter && !toggle->isChecked() && !timeFilter->isVisible(),
                        "optional fields should start collapsed");
                const auto collapsed = dialog->size();
                toggle->setFocus();
                QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
                QKeyEvent release(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
                QApplication::sendEvent(toggle, &press);
                QApplication::sendEvent(toggle, &release);
                QApplication::processEvents();
                checkGeometry();
                require(toggle->isChecked() && timeFilter->isVisible(), "keyboard did not reveal advanced options");
                const QPoint footer = generate->mapToGlobal(QPoint());
                body->verticalScrollBar()->setValue(body->verticalScrollBar()->maximum());
                require(footer == generate->mapToGlobal(QPoint()), "Generate Report moved when scrolling options");
                timeFilter->setText(QStringLiteral("0:"));
                toggle->click();
                QApplication::processEvents();
                checkGeometry();
                require(!timeFilter->isVisible() && timeFilter->text() == QStringLiteral("0:") &&
                        toggle->text().contains(QStringLiteral("modified")), "collapsing hid the presence of an active filter");
                qInfo() << "PASS compact report dialog:" << collapsed << "on screen" << screen.size();
            }
            auto *contents = dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-contents"));
            require(contents && !contents->currentData().toBool() && contents->findData(true) > 0,
                    "report contents did not offer a choice with Text enabled by default");
            if (timelineOnly)
                contents->setCurrentIndex(contents->findData(true));
            auto *opening = dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-opening-view"));
            auto *call = dialog->findChild<QCheckBox *>(QStringLiteral("funcgraph-report-selected-call"));
            require(focusMode.isEmpty() ? !call : (call && call->isChecked() && call->isEnabled()),
                    "call handoff does not match the inspected call");
            if (call && focusMode == QStringLiteral("off"))
                call->setChecked(false);
            auto *wait = dialog->findChild<QCheckBox *>(QStringLiteral("funcgraph-report-selected-wait"));
            require(waitPhase.isEmpty() ? !wait : (wait && wait->isChecked() && wait->isEnabled()),
                    "wait handoff does not match the inspected phase");
            if (wait) {
                auto *exportCpu = dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-export-cpu"));
                auto *hint = dialog->findChild<QWidget *>(QStringLiteral("funcgraph-report-wait-cpu-hint"));
                auto *all = dialog->findChild<QPushButton *>(QStringLiteral("funcgraph-report-wait-all-cpus"));
                require(exportCpu && hint && all && !hint->isVisible(), "wait export should open without a CPU warning");
                if (exportCpu->count() > 2) {
                    exportCpu->setCurrentIndex(exportCpu->findData(0));
                    require(hint->isVisible(), "CPU export filter did not warn about the migrating wait");
                    wait->setChecked(false);
                    require(!hint->isVisible(), "unchecked wait selection still warns about its CPU records");
                    wait->setChecked(true);
                    require(hint->isVisible(), "restoring the selected wait did not restore the warning");
                    all->click();
                    require(!hint->isVisible() && !exportCpu->currentData().isValid() && wait->isChecked(),
                            "Use All CPUs did not clear only the export CPU restriction");
                }
                const int taskIndex = tasks->currentIndex();
                tasks->setCurrentIndex(0);
                require(!wait->isEnabled(), "wait handoff remained enabled for another task scope");
                tasks->setCurrentIndex(taskIndex);
                require(wait->isChecked() && wait->isEnabled(), "restoring task lost the wait handoff");
            }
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
                    require(!call || !call->isEnabled(), "call handoff stayed enabled in a different buffer");
                    buffer->setCurrentIndex(original);
                    tasks->setCurrentIndex(tasks->findData(requestedPid));
                    opening->setCurrentIndex(useMarkers ? 1 : 0);
                    require(!call || call->isEnabled(), "call handoff did not reactivate in its original task");
                }
                generate->click();
                return;
            }
            require(!opening && !tasks->currentData().isValid(), "Tools report did not default to all tasks and time");
            auto *pidInput = dialog->findChild<QLineEdit *>(QStringLiteral("funcgraph-report-task-pid"));
            auto *pidError = dialog->findChild<QLabel *>(QStringLiteral("funcgraph-report-task-pid-error"));
            if (pidInputMode)
                require(pidInput && pidError && pidInput->isVisible() && pidError->isHidden(), "PID field or its validation message is missing");
            const int index = buffer->findText(sourceLabel(selectedInstance));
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
        if (reportMenu) {
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(reportMenu, &enter);
            require(!reportMenu->isVisible(), "choosing HTML report did not dismiss View");
        } else {
            analyze->trigger();
        }
        const auto *process = window.findChild<QProcess *>(QStringLiteral("funcgraph-report-job"));
        require(process, "report process did not start");
        const auto arguments = process->arguments();
        require(window.property("funcgraphTimelinePreset") == originalPreset, "report preset changed the native Timeline preset");
        if (!presetMode.isEmpty()) {
            const auto presets = arguments.filter(QRegularExpression(QStringLiteral("^--preset=")));
            const bool named = presetMode == QStringLiteral("named") || presetMode == QStringLiteral("inherited");
            require(presets == (named ? QStringList{QStringLiteral("--preset=beta")} : QStringList{}) &&
                    arguments.contains(QStringLiteral("--no-preset")) == (presetMode == QStringLiteral("none")),
                    "report passed the wrong preset option");
        }
        require(arguments.contains(secondTrace.isEmpty() ? trace : secondTrace), "report did not open the selected trace file");
        require(arguments.value(arguments.indexOf(QStringLiteral("--report-mode")) + 1) ==
                    (timelineOnly ? QStringLiteral("single") : QStringLiteral("single-windowed")) &&
                arguments.contains(timelineOnly ? QStringLiteral("--no-text-view") : QStringLiteral("--text-view")),
                "selected report contents were not passed through");
        const auto range = arguments.filter(QRegularExpression(QStringLiteral("^--initial-timeline-range=")));
        const auto color = arguments.filter(QRegularExpression(QStringLiteral("^--initial-timeline-color=")));
        require(color == (scopeMode.isEmpty() ? QStringList{} : QStringList{QStringLiteral("--initial-timeline-color=") + scopeColor}),
                "report did not inherit the native Timeline color");
        const auto displayCpu = arguments.filter(QRegularExpression(QStringLiteral("^--initial-timeline-cpu=")));
        require(displayCpu == (hasScopeCpu ? QStringList{QStringLiteral("--initial-timeline-cpu=%1").arg(scopeCpu)} : QStringList{}),
                "report did not inherit the native Timeline display CPU");
        const auto displayDepth = arguments.filter(QRegularExpression(QStringLiteral("^--initial-timeline-depth=")));
        require(displayDepth == (hasScopeDepth ? QStringList{QStringLiteral("--initial-timeline-depth=%1").arg(scopeDepth)} : QStringList{}),
                "report did not inherit the last visible recorded depth");
        if (hasScopeCpu)
            require(arguments.filter(QRegularExpression(QStringLiteral("^--cpu(?:=|$)"))).isEmpty(),
                    "Timeline display CPU was incorrectly used as an export filter");
        const bool expectFocus = !focusIdentity.isEmpty() && focusMode != QStringLiteral("off");
        const auto focus = arguments.filter(QRegularExpression(QStringLiteral("^--initial-raw-call=")));
        require(focus == (expectFocus ? QStringList{QStringLiteral("--initial-raw-call=") + focusIdentity} : QStringList{}),
                "report did not pass the inspected entry's exact raw identity");
        const auto waitFocus = arguments.filter(QRegularExpression(QStringLiteral("^--initial-raw-wait=")));
        require(waitFocus == (waitIdentity.isEmpty() ? QStringList{} : QStringList{QStringLiteral("--initial-raw-wait=") + waitIdentity}),
                "report did not pass the inspected wait's exact record identities and phase");
        require(openingRange.isEmpty() ? range.isEmpty() : range == QStringList{QStringLiteral("--initial-timeline-range=") + openingRange},
                "wrong report opening range argument");
        const auto timeFilters = arguments.filter(QRegularExpression(QStringLiteral("^--time-range=")));
        require(timeFilters == (compactDialog ? QStringList{QStringLiteral("--time-range=0:")} : QStringList{}),
                "opening view and explicit time filter were not kept separate");
#if defined(KS_HAS_FUNCGRAPH_BRIDGE) && defined(KS_HAS_TASK_TRACK_EXTENSION)
        if (!scopeMode.isEmpty())
            require(histogram->min == left && histogram->max == right && window.traceMarkers()->markerAPos() == markerA &&
                    window.traceMarkers()->markerBPos() == markerB, "report changed KernelShark viewport or markers");
#endif
        const auto instances = arguments.filter(QRegularExpression(QStringLiteral("^--raw-instance(?:=|$)")));
        require(instances == (textInput ? QStringList{} : QStringList{QStringLiteral("--raw-instance=") + selectedInstance}),
                "wrong raw-instance option");
        const auto pids = arguments.filter(QRegularExpression(QStringLiteral("^--pid(?:=|$)")));
        require(hasPid ? pids == QStringList{QStringLiteral("--pid=%1").arg(requestedPid)} : pids.isEmpty(), "wrong report PID option");
        const int outputFlag = arguments.indexOf(QStringLiteral("-o"));
        require(outputFlag >= 0, "report output option is missing");
        const auto staged = arguments.value(outputFlag + 1);
        const auto output = saveReport ? destination : staged;
        const auto reportDir = QFileInfo(staged).absolutePath();
        if (saveReport)
            require(staged != destination && QFileInfo(reportDir).absolutePath() == QFileInfo(destination).absolutePath(),
                    "report was not staged separately on the destination filesystem");
        if (saveMode == QStringLiteral("late"))
            writeExistingReport(destination);
        if (!jobMode.isEmpty() || saveMode == QStringLiteral("late")) {
            if (jobMode == QStringLiteral("fail") || saveMode == QStringLiteral("late")) {
                auto *poll = new QTimer(&window);
                QObject::connect(poll, &QTimer::timeout, &window, [&, poll, reportDir] {
                    auto *error = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                    if (!error)
                        return;
                    poll->stop();
                    require(saveMode == QStringLiteral("late") ? error->detailedText().startsWith(destination) :
                            error->detailedText().contains(QStringLiteral("fixture: report failed")), "report error lost its diagnostic");
                    require(!QFileInfo::exists(reportDir) && browser.opened.isEmpty(), "failure retained a partial report or opened it");
                    if (existingReport || saveMode == QStringLiteral("late"))
                        checkExistingReport(destination);
                    else if (saveReport)
                        require(!QFileInfo::exists(destination), "failure left a report at the destination");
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
                        if (existingReport)
                            checkExistingReport(destination);
                        else if (saveReport)
                            require(!QFileInfo::exists(destination), "cancel left a report at the destination");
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
        auto *errors = new QTimer(&window);
        QObject::connect(errors, &QTimer::timeout, &window, [] {
            if (auto *error = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                qFatal("Unexpected report error: %s\n%s", qPrintable(error->text()), qPrintable(error->detailedText()));
        });
        errors->start(10);
        QObject::connect(window.statusBar(), &QStatusBar::messageChanged, &window, [&, output, reportDir, expectFocus, focusIdentity, waitIdentity, errors](const QString &message) {
            if (message != QStringLiteral("FuncGraph report: ") + output)
                return;
            errors->stop();
            QFile html(output);
            require(html.open(QIODevice::ReadOnly) && html.peek(128).toLower().contains("<!doctype html>"),
                    "report was not rendered as HTML");
            require(browser.opened == QUrl::fromLocalFile(output), "successful report did not open in the browser");
            require(!QFileInfo::exists(saveReport ? reportDir : reportDir + QStringLiteral("/work")), "successful report retained scratch files");
            if (existingReport && !saveReport)
                checkExistingReport(destination);
            if (!saveMode.isEmpty())
                qInfo("PASS report destination: %s", qPrintable(saveMode));
            const auto document = html.readAll();
            if (!scopeMode.isEmpty() || timelineOnly)
                require(document.contains("data-default-view=\"timeline\""), "report did not open on Timeline");
            if (!scopeMode.isEmpty())
                require(document.contains(QByteArray("\"initial_color\":\"") + scopeColor.toUtf8() + '"'),
                        "report did not embed the native Timeline color");
            if (hasScopeCpu)
                require(document.contains(QByteArray("\"initial_cpu\":") + QByteArray::number(scopeCpu)),
                        "report did not embed the native Timeline display CPU");
            if (hasScopeDepth)
                require(document.contains(QByteArray("\"initial_depth\":") + QByteArray::number(scopeDepth)),
                        "report did not embed the last visible recorded depth");
            require(document.contains("id=\"fgTextChunks\"") == !timelineOnly, "report did not honor the Text choice");
            if (expectFocus) {
                const auto start = document.indexOf("\"initial_call\":");
                require(start >= 0 && !document.mid(start, 24).startsWith("\"initial_call\":-1"), "selected call did not resolve in the report");
                if (const auto copy = qEnvironmentVariable("FG_TEST_REPORT_COPY_HTML"); !copy.isEmpty())
                    require(QFile::copy(output, copy), "could not copy HTML for browser verification");
                qInfo() << "PASS selected report call:" << focusIdentity;
            }
            if (!waitIdentity.isEmpty()) {
                require(document.contains(QByteArray("\"initial_wait\":[0,\"") + waitPhase.toUtf8() + "\"]"),
                        "selected wait phase did not resolve in the report");
                if (const auto copy = qEnvironmentVariable("FG_TEST_REPORT_COPY_HTML"); !copy.isEmpty())
                    require(QFile::copy(output, copy), "could not copy wait HTML for browser verification");
                qInfo() << "PASS selected report wait:" << waitIdentity;
            }
            if (expectGzip)
                require(document.contains("type=\"application/x-funcgraph-gzip\" id=\"fgTextIndex\""),
                        "large report did not compress its embedded Text index");
            qInfo("PASS report: %s (%s)", qPrintable(trace), qPrintable(sourceLabel(selectedInstance)));
            window.close();
        });
    });
    const auto result = app.exec();
    QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
    return result;
}

#include "report_smoke.moc"
