#include "KsMainWindow.hpp"
#include "libkshark-tepdata.h"
#include "libkshark-text.h"

#include <QAbstractProxyModel>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QElapsedTimer>
#include <QErrorMessage>
#include <QFile>
#include <QHeaderView>
#include <QHelpEvent>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QStatusBar>
#include <QToolButton>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBrowser>
#include <QTextCursor>
#include <QThread>
#include <QTimer>
#include <QToolTip>
#include <QTreeWidget>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <string>
#include <sys/resource.h>

namespace {

void require(bool condition, const char *message)
{
    if (!condition)
        qFatal("%s", message);
}

QString sample(const QTemporaryDir &directory, const QString &name, const QByteArray &contents)
{
    QFile file(directory.filePath(name));
    require(file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size(), "cannot write test trace");
    return file.fileName();
}

std::string ownedText(char *text)
{
    const std::unique_ptr<char, decltype(&free)> owner(text, free);
    return text ? text : "";
}

template <typename Ready>
void waitFor(Ready ready, const char *message)
{
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 15000) {
        QApplication::processEvents();
        QThread::msleep(2);
    }
    require(ready(), message);
}

void expandTask(KsMainWindow &window, int stream, int pid)
{
    QMenu menu;
    window.graphPtr()->prepareTaskContextMenu(&menu, stream, pid);
    require(menu.actions().size() == 1 && menu.actions().front()->isEnabled(), "missing task Timeline action");
    menu.actions().front()->trigger();
    const auto *tasks = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    const auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-status"));
    require(tasks, "missing FuncGraph Timeline task picker");
    const auto ready = [&] {
        const auto selected = tasks->currentData().toList();
        return selected.size() == 2 && selected[0].toInt() == stream && selected[1].toInt() == pid &&
            window.graphPtr()->glPtr()->taskExtensionHeight() > 0;
    };
    waitFor([&] {
        if (!ready() && status && status->text().startsWith(QStringLiteral("No complete")))
            qFatal("stream %d PID %d: %s", stream, pid, qPrintable(status->text()));
        return ready();
    }, "task did not get FuncGraph lanes");
}

QTreeWidget *openTree(KsMainWindow &window)
{
    auto *panel = window.findChild<QWidget *>(QStringLiteral("funcgraph-call-tree"));
    auto *tree = panel ? panel->findChild<QTreeWidget *>() : nullptr;
    require(tree, "missing Call Tree panel");
    for (auto *action : window.findChildren<QAction *>()) {
        if (action->text() == QStringLiteral("FuncGraph Call Tree")) {
            action->trigger();
            return tree;
        }
    }
    qFatal("missing Call Tree action");
}

QString waitCoverage(KsMainWindow &window)
{
    auto *button = window.findChild<QToolButton *>(QStringLiteral("funcgraph-timeline-coverage-button"));
    require(button, "missing coverage button");
    for (const auto &line : button->toolTip().split(QLatin1Char('\n')))
        if (line.startsWith(QStringLiteral("Off-CPU waits:")))
            return line;
    qFatal("missing off-CPU coverage");
}

} // namespace

int main(int argc, char **argv)
{
    require((argc >= 2 && argc <= 5) || argc == 7,
            "usage: text-input-smoke TRACE.dat [fgcapture.txt [trace-cmd-report.txt [same-trace.txt [WAKE.dat same-wake.txt]]]]");
    QTemporaryDir directory;
    require(directory.isValid(), "cannot isolate test settings");
    const rlimit coreLimit{};
    setrlimit(RLIMIT_CORE, &coreLimit);
    qputenv("XDG_CONFIG_HOME", directory.path().toLocal8Bit());
    qputenv("XDG_CACHE_HOME", directory.path().toLocal8Bit());
    qputenv("KS_USER_CACHE_DIR", directory.path().toLocal8Bit());
    const auto worker = sample(directory, "metadata-worker", R"SH(#!/bin/sh
while IFS= read -r request; do
    case "$request" in
        *'"op":"presets"'*) printf '{"id":0,"presets":["test-source"],"inline_sites":true}\n'; continue ;;
    esac
    id=${request#*'"id":'}
    id=${id%%,*}
    case "$request" in
        *'"op":"inline_sites"'*'"preset":"test-source"'*'"sites":["outer+0x8/0x10"]'*)
            printf '{"id":%s,"sites":{"outer+0x8/0x10":[{"location":"leaf_wrapper at caller.h:10","function":"leaf_wrapper","file":"caller.h","line":10,"inlined_by":false},{"location":"(inlined by) outer at caller.c:17","function":"outer","file":"caller.c","line":17,"inlined_by":true}]}}\n' "$id" ;;
        *'"op":"inline_sites"'*) printf '{"id":%s,"sites":{}}\n' "$id" ;;
        *'"include_source":false'*) printf '{"id":%s,"source_deferred":true}\n' "$id" ;;
        *'"call_site":"outer+0x8/0x10"'*'"preset":"test-source"'*)
            printf '{"id":%s,"caller_source":[{"location":"outer at caller.c:17","line":17,"code":[[17,"leaf();"]]}]}\n' "$id" ;;
        *) printf '{"id":%s,"caller_source":[]}\n' "$id" ;;
    esac
done
)SH");
    require(QFile::setPermissions(worker, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner),
            "cannot make metadata worker executable");
    qputenv("FUNCGRAPH_FGREPORT", worker.toLocal8Bit());
    QApplication app(argc, argv);
    qRegisterMetaType<size_t>("size_t");

    const QByteArray lastLine = "  31.000003 | 2) worker-8 | ...1. | 0.750 us |  } /* outer */";
    const auto text = sample(directory, "input without an extension",
        "# tracer: function_graph\r\n"
        "  31.000003 | 2) worker-8 | ...1. |    |  outer(x=1 | 2) {\r\n"
        "  31.000001 | 2) worker-8 | ...1. |    |  /* sched_waking: comm=target pid=10 */\n"
        "  31.000002 | 2) worker-8 | ...1. |    |  /* note | payload */\n"
        "  31.000003 | 2) worker-8 | dNh1. | 2.100 us |    leaf(value=17); /* <-outer+0x9/0x10 <ffffffff81000009> ret=-7 */\n"
        "  2) worker-8 => target-10\n" + lastLine);
    const auto report = sample(directory, "trace-cmd report.txt",
        "cpus=3\n"
        "  target-10 [002] d..2. 31.000006001: sched_switch: target:10 ==> worker:8\n"
        "vm: worker-8 [002] 31.000004001: sched:sched_waking: pid=10\n"
        "  leaf-only-12 [002] d.s2. 31.000005: funcgraph_entry:        0.121 us |  f();\n");
    const auto palette = sample(directory, "context colors.txt",
        "  40.000000 | 2) worker-8 | ...1. | 1000.000 us |  task_call();\n"
        "  40.002000 | 2) worker-8 | d.H2. | 1000.000 us |  irq_call();\n"
        "  40.004000 | 2) worker-8 | d.s2 | 1000.000 us |  softirq_call();\n"
        "  40.006000 | 2) worker-8 | d.Z3. | 1000.000 us |  nmi_call();\n"
        "  40.008000 | 2) worker-8 | 1000.000 us |  no_context();\n"
        "  40.010000 | 2) worker-8 | ..?1. | 1.000 us |  unsupported();\n"
        "  40.012000 | 2) worker-8 |               |  tail() {\n");
    const auto inferred = sample(directory, "inferred contexts.txt",
        "  40.100000 | 2) worker-8 |                |  __sysvec_timer.isra.0() {\n"
        "  40.101000 | 2) worker-8 | 500.000 us     |    inherited_irq();\n"
        "  40.102000 | 2) worker-8 | ...2. | 0.121 us |    recorded_task();\n"
        "  40.103000 | 2) worker-8 | 0.121 us       |    exc_nmi();\n"
        "  40.104000 | 2) worker-8 | 4000.000 us    |  } /* __sysvec_timer.isra.0 */\n"
        "  40.105000 | 2) worker-8 | ..?1. | 0.121 us |  handle_softirqs [test]();\n"
        "  40.106000 | 2) <idle>-0  |                |  ==========>\n"
        "  40.107000 | 2) <idle>-0  | 0.121 us       |  marked_irq();\n"
        "  40.108000 | 3) <idle>-0  | 0.121 us       |  unrelated_cpu();\n"
        "  40.109000 | 2) <idle>-0  |                |  <==========\n"
        "  40.110000 | 2) <idle>-0  | 0.121 us       |  after_irq();\n"
        "  40.111000 | 2) worker-8 | 0.121 us       |  after_return();\n");
    const auto scheduling = sample(directory, "scheduling.txt",
        "  41.000000 | 2) worker-8 | ...1. | 0.121 us |  work();\n"
        "  41.000001 | 2) worker-8 | d..2. | |  /* sched_switch: prev_comm=worker prev_pid=8 prev_prio=121 prev_state=D ==> next_comm=other next_pid=9 next_prio=98 */\n"
        "  41.000002 | 2) worker-8 | d..2. | |  /* sched:sched_blocked_reason: pid=8 iowait=1 caller=wait_for_io+0x1/0x10 */\n"
        "  41.000003 | 2) other-9 | ...2. | |  /* sched:sched_waking: comm=worker pid=8 prio=120 target_cpu=002 */\n"
        "  other-9 [002] dNh2. 41.000004: sched/sched_wakeup: worker:8 [123] CPU:002\n"
        "  other-9 [002] d..2. 41.000006: sched:sched_switch: other:9 [97] R ==> worker:8 [122]\n"
        "  41.000009 | 2) worker-8 | ...1. | 0.345 us |  resumed();\n");

    KsMainWindow window;
    window.registerPlugins("funcgraph");
    window.show();
    const auto *store = window.traceDataStore();
    const auto binary = QString::fromLocal8Bit(argv[1]);
    window.loadDataFile(binary);
    kshark_context *context = nullptr;
    require(kshark_instance(&context) && store->size() > 0 && kshark_is_tep(context->stream[0]), "binary load failed");
    const auto binaryCount = store->size();

    window.loadDataFile(text);
    require(store->size() == 5 && !kshark_is_tep(context->stream[0]), "native graph text load failed");
    const auto rows = store->rows();
    require(rows[0]->ts == 31000001000 && rows[1]->ts == 31000002000 && rows[2]->ts == 31000003000 &&
            rows[2]->offset < rows[3]->offset && rows[3]->offset < rows[4]->offset &&
            rows[0]->next == rows[1] && rows[4]->next == nullptr, "timestamp order or CPU links are wrong");
    require(rows[0]->pid == 8 && rows[0]->cpu == 2 && ownedText(kshark_get_task(rows[0])) == "worker", "wrong task or CPU");
    require(ownedText(kshark_get_event_name(rows[0])) == "sched_waking" &&
            ownedText(kshark_get_event_name(rows[1])) == "funcgraph_comment" &&
            ownedText(kshark_get_event_name(rows[3])) == "funcgraph_entry" &&
            ownedText(kshark_get_event_name(rows[4])) == "funcgraph_exit", "wrong graph event names");
    require(ownedText(kshark_get_info(rows[4])) == lastLine.toStdString(), "original line was not preserved");
    require(ownedText(kshark_get_aux_info(rows[3])) == "dNh1.", "Events lost the original latency column");
    require(KsUtils::getEventIdList(0).size() == 4 && KsUtils::getPidList(0) == QVector<int>{8}, "catalog unavailable");
    require(kshark_get_tep(context->stream[0]) == nullptr && kshark_get_tep_input(context->stream[0]) == nullptr,
            "text stream was treated as a trace-cmd buffer");
    auto *viewer = window.viewPtr();
    viewer->showAllEventTimes();
    auto *table = viewer->eventTable()->model();
    require(table->rowCount() == 5, "Events table omitted graph records");
    int latencyColumn = 0;
    while (latencyColumn < table->columnCount() &&
           table->headerData(latencyColumn, Qt::Horizontal).toString() != QStringLiteral("Latency"))
        ++latencyColumn;
    require(latencyColumn < table->columnCount() && table->index(3, latencyColumn).data().toString() == QStringLiteral("dNh1."),
            "Events table did not display the original text flags");
    viewer->restoreLocalFilters(2, QStringLiteral("sched_waking"));
    require(table->rowCount() == 1, "CPU and event filters did not reach the Events table");
    viewer->restoreLocalFilters(-1, {});
    window.markEntry(ssize_t(0), DualMarkerState::A);

    const auto reject = [&](const QString &file) {
        bool dismissed = false;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &window, [&] {
            for (auto *dialog : window.findChildren<QErrorMessage *>())
                if (dialog->isVisible()) {
                    dismissed = true;
                    dialog->reject();
                }
        });
        timer.start(10);
        window.loadDataFile(file);
        require(dismissed && store->size() == 5 && store->rows() == rows && window.traceMarkers()->markerAPos() == 0,
                "bad input replaced the active trace or marker");
    };
    reject(sample(directory, "empty.txt", {}));
    reject(sample(directory, "no timestamps.txt", "# tracer: function_graph\n 2) worker-8 | | outer();\n"));
    reject(sample(directory, "not ftrace.txt", "not an ftrace event\n"));
    reject(sample(directory, "overflow.txt", "worker-8 [2] 9223372036.854775807: function: f\n"));
    reject(sample(directory, "not text.txt", QByteArray("binary\0junk", 11)));

    expandTask(window, 0, 8);
    auto *preset = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-preset"));
    auto *overlay = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-inline-frames"));
    require(preset && overlay, "missing text Inline controls");
    waitFor([&] { return preset->findData(QStringLiteral("test-source")) >= 0; }, "test preset was not loaded");
    const auto originalPreset = preset->currentIndex();
    preset->setCurrentIndex(preset->findData(QStringLiteral("test-source")));
    window.markEntry(ssize_t{4}, DualMarkerState::B);
    auto *timelineGraph = window.graphPtr()->glPtr();
    const auto *histo = timelineGraph->model()->histo();
    const auto minimum = histo->min, maximum = histo->max;
    const auto selected = window.viewPtr()->originalSelectedRow();
    const auto recordedHeight = timelineGraph->taskExtensionHeight();
    overlay->trigger();
    waitFor([&] { return timelineGraph->taskExtensionHeight() > recordedHeight; },
            "text Inline did not resolve the visible return site before selection");
    require(histo->min == minimum && histo->max == maximum && window.viewPtr()->originalSelectedRow() == selected &&
            window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == 4,
            "automatic text Inline changed the viewport, selection or markers");
    overlay->trigger();
    preset->setCurrentIndex(originalPreset);
    qInfo("PASS automatic text Inline without selection or navigation changes");
    auto *tree = openTree(window);
    waitFor([&] { return tree->topLevelItemCount() > 0 && tree->topLevelItem(0)->childCount() > 0; },
            "Call Tree did not pair the text call or attach its leaf child");
    const auto *outer = tree->topLevelItem(0);
    auto *leaf = outer->child(0);
    require(outer->text(0) == QStringLiteral("outer") && outer->text(1).contains(QStringLiteral("750")) &&
            leaf->text(0) == QStringLiteral("leaf") && leaf->text(1).contains(QStringLiteral("2.1")),
            "Call Tree lost the function names or printed durations");
    require(outer->data(0, Qt::UserRole + 1).isValid() && !leaf->data(0, Qt::UserRole + 1).isValid(),
            "Call Tree invented a return row for the leaf");
    tree->setCurrentItem(leaf);
    auto *inspect = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-tree-inspect"));
    auto *timing = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-context"));
    auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    auto *badge = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-badge"));
    require(inspect && inspect->isEnabled() && timing && tabs && badge, "leaf Call Tree selection cannot open details");
    inspect->click();
    tabs->setCurrentWidget(timing);
    waitFor([&] { return timing->toPlainText().contains(QStringLiteral("Recorded event time")); }, "leaf timing was not shown in details");
    require(timing->toPlainText().contains(QStringLiteral("2.1")) &&
            !timing->toPlainText().contains(QStringLiteral("Return time")), "leaf details lost duration or invented a return time");
    require(badge->text() == QStringLiteral("HardIRQ"), "text call context did not reach details");
    const auto sampleText = timing->toPlainText();
    require(sampleText.contains(QStringLiteral("Preempt depth\n1\nNot recorded")) &&
            sampleText.contains(QStringLiteral("Preempt resched\nSet\nNot recorded")) &&
            sampleText.contains(QStringLiteral("Raw flags\nNot recorded\nNot recorded")) &&
            sampleText.contains(QStringLiteral("outer+0x9/0x10 <ffffffff81000009>")),
            "printed scheduling or return site missing, or raw flags invented");
    auto *source = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-source"));
    require(source, "missing source pane");
    if (tabs->indexOf(source->parentWidget()) >= 0)
        tabs->setCurrentWidget(source->parentWidget());
    waitFor([&] { return source->toPlainText().contains(QStringLiteral("No call site resolved")); },
            "text call site lookup did not report unresolved source");
    require(source->toPlainText().contains(QStringLiteral("outer+0x9/0x10 <ffffffff81000009>")) &&
            !source->toPlainText().contains(QStringLiteral("no recorded return address")),
            "Source did not show the recorded return position as a fallback");
    waitFor([&] { return preset->findData(QStringLiteral("test-source")) >= 0; }, "test preset was not loaded");
    preset->setCurrentIndex(preset->findData(QStringLiteral("test-source")));
    waitFor([&] { return source->toPlainText().contains(QStringLiteral("outer at caller.c:17")) &&
                         source->toPlainText().contains(QStringLiteral("leaf();")); },
            "Source did not resolve the text return position to the call site");
    qInfo("PASS text Call Site fallback and source lookup at return offset minus one");
    auto *arguments = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-text"));
    auto *returnValue = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-return"));
    require(arguments, "missing function arguments");
    require(returnValue && returnValue->text() == QStringLiteral("-7"), "printed leaf return value was not shown");
    tabs->setCurrentIndex(0);
    waitFor([&] { return arguments->toPlainText().contains(QStringLiteral("value=17")); }, "printed arguments were not shown");

    window.appendDataFile(report);
    require(store->size() == 8 && context->n_streams == 2 && store->rows()[5]->ts == 31000004001 &&
            ownedText(kshark_get_event_name(store->rows()[5])) == "sched:sched_waking" &&
            ownedText(kshark_get_event_name(store->rows()[7])) == "sched_switch", "trace-cmd report append failed");
    kshark_text_call decoded{};
    auto *reportStream = context->stream[store->rows()[6]->stream_id];
    const auto *leafName = kshark_text_function_name(reportStream, 1);
    require(kshark_text_read_call(reportStream, store->rows()[6], &decoded) &&
            decoded.kind == KS_TEXT_CALL_LEAF && decoded.duration_ns == 121 && decoded.symbol_id == 1 &&
            decoded.context == KS_TEXT_CONTEXT_SOFTIRQ &&
            leafName && std::string(leafName) == "f",
            "trace-cmd report lost the leaf metadata");
    const auto reportStreamId = store->rows()[6]->stream_id;
    constexpr int64_t sessionOffset = 50000, restoredOffset = 90000;
    auto *sessionStore = const_cast<KsDataStore *>(store);
    sessionStore->setClockOffset(reportStreamId, sessionOffset);
    expandTask(window, reportStreamId, 12);
    auto *sessionGraph = window.graphPtr()->glPtr();
    auto *sessionHisto = sessionGraph->model()->histo();
    const auto sessionLeafTime = store->rows()[6]->ts;
    ksmodel_set_exact_binning(sessionHisto, sessionHisto->n_bins, sessionLeafTime - 300, sessionLeafTime + 300);
    sessionGraph->model()->update();
    sessionGraph->grabFramebuffer();
    const auto dragPoint = [&](int64_t timestamp) {
        return QPoint(sessionGraph->timePlotLeft() + ksmodel_time_to_bin(sessionHisto, timestamp),
                      sessionGraph->taskExtensionRect().top() + 6);
    };
    const auto dragStart = dragPoint(sessionLeafTime - 60), dragEnd = dragPoint(sessionLeafTime + 170);
    QMouseEvent rangePress(QEvent::MouseButtonPress, dragStart, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    QMouseEvent rangeMove(QEvent::MouseMove, dragEnd, Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
    QMouseEvent rangeRelease(QEvent::MouseButtonRelease, dragEnd, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
    QApplication::sendEvent(sessionGraph, &rangePress);
    QApplication::sendEvent(sessionGraph, &rangeMove);
    QApplication::sendEvent(sessionGraph, &rangeRelease);
    auto *rangeMenu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    require(rangeMenu && rangeMenu->objectName() == QStringLiteral("funcgraph-timeline-range-actions"),
            "could not brush a range on the text task track");
    const auto rangeActions = rangeMenu->actions();
    const auto browseRange = std::find_if(rangeActions.cbegin(), rangeActions.cend(), [](const QAction *action) {
        return action->text() == QStringLiteral("Browse Events in this range");
    });
    require(browseRange != rangeActions.cend(), "missing Events action for the text task range");
    rangeMenu->hide();
    (*browseRange)->trigger();
    const auto savedTime = viewer->capturedTimeFilter();
    require(savedTime && savedTime->clock == KsTraceViewer::CapturedTime::Clock{reportStreamId, sessionOffset} &&
            viewer->streamFilter() < 0 && !viewer->taskFilter() && !savedTime->task,
            "the text task range did not follow its source clock without adding filters");
    viewer->showRow(6, true);
    const auto sessionPath = directory.filePath("text session.json");
    KsSession session;
    session.saveDataStreams(context);
    session.saveGraphs(context, *window.graphPtr());
    session.saveVisModel(window.graphPtr()->glPtr()->model()->histo());
    session.saveTable(*viewer);
    session.exportToFile(sessionPath);
    window.loadDataFile(binary);
    require(store->size() == binaryCount && kshark_is_tep(context->stream[0]), "binary reload failed");
    window.loadSession(sessionPath);
    require(store->size() == 8 && context->n_streams == 2 && store->rows()[5]->ts == 31000004001 + sessionOffset &&
            strcmp(context->stream[0]->file, text.toStdString().c_str()) == 0, "text session restore failed");
    const auto restoredTime = viewer->capturedTimeFilter();
    const auto *selectedReportEvent = store->rows()[6];
    const auto restoredStream = selectedReportEvent->stream_id;
    require(restoredTime && restoredTime->range == savedTime->range &&
            restoredTime->clock == KsTraceViewer::CapturedTime::Clock{restoredStream, sessionOffset} &&
            restoredStream != store->rows()[0]->stream_id && viewer->originalSelectedRow() == 6,
            "restoring the text session lost the selected event or its clock-bound range");
    sessionStore->setClockOffset(store->rows()[0]->stream_id, -80000);
    require(viewer->capturedTimeFilter()->range == savedTime->range, "another text stream changed the restored range");
    sessionStore->setClockOffset(restoredStream, restoredOffset);
    constexpr auto difference = restoredOffset - sessionOffset;
    require(viewer->capturedTimeFilter()->range == qMakePair(savedTime->range.first + difference, savedTime->range.second + difference) &&
            selectedReportEvent->ts == sessionLeafTime + difference && viewer->readingPosition().selected == selectedReportEvent &&
            viewer->selectedRow() == store->rowOf(selectedReportEvent), "recalibration lost the original text event or shifted the range twice");
    qInfo("PASS clock-bound text task range: saved nonzero offset, restored selection and isolated recalibration");

    window.loadDataFile(palette);
    require(store->size() >= 5, "palette fixture failed to load");
    const std::array expected{KS_TEXT_CONTEXT_TASK, KS_TEXT_CONTEXT_HARDIRQ, KS_TEXT_CONTEXT_SOFTIRQ,
                              KS_TEXT_CONTEXT_NMI, KS_TEXT_CONTEXT_UNKNOWN};
    for (size_t index = 0; index < expected.size(); ++index)
        require(kshark_text_read_call(context->stream[0], store->rows()[index], &decoded) &&
                decoded.context == expected[index], "wrong context in palette fixture");
    expandTask(window, 0, 8);
    auto *graph = window.graphPtr()->glPtr();
    auto *colors = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-color"));
    require(colors && colors->currentText() == QStringLiteral("Context"), "missing default Context color mode");
    const auto fill = [&](const QImage &frame, int index) {
        const auto plot = graph->taskExtensionRect();
        const auto *histo = graph->model()->histo();
        const int bin = ksmodel_time_to_bin(histo, store->rows()[index]->ts + 750000);
        const QPoint point(plot.left() + bin, plot.top() + plot.height() - 8);
        require(frame.rect().contains(point * graph->devicePixelRatioF()), "sample pixel outside rendered track");
        return frame.pixelColor(point * graph->devicePixelRatioF());
    };
    const auto frame = graph->grabFramebuffer();
    const auto taskColor = fill(frame, 0), irqColor = fill(frame, 1);
    const auto softirqColor = fill(frame, 2), nmiColor = fill(frame, 3), fallback = fill(frame, 4);
    require(taskColor.blue() - taskColor.red() > 25 && irqColor.red() - irqColor.blue() > 30 &&
            softirqColor.green() - softirqColor.red() > 25 && nmiColor.blue() - nmiColor.green() > 25,
            "text slices did not render the task, HardIRQ, SoftIRQ and NMI palettes");
    colors->setCurrentText(QStringLiteral("Function"));
    const auto functionFrame = graph->grabFramebuffer();
    require(fill(functionFrame, 4) == fallback && fill(functionFrame, 0) != taskColor && fallback.hslSaturation() > 55,
            "context-free text slice did not render in its function color");
    qInfo("PASS text timeline context colors and function fallback");

    window.loadDataFile(inferred);
    require(store->size() == 12, "inference fixture lost function or marker rows");
    const auto expectContext = [&](int row, kshark_text_call_context type, bool isInferred) {
        require(kshark_text_read_call(context->stream[0], store->rows()[row], &decoded) &&
                decoded.context == type && decoded.context_inferred == isInferred,
                "text execution context or its provenance is incorrect");
    };
    expectContext(0, KS_TEXT_CONTEXT_HARDIRQ, true);
    expectContext(1, KS_TEXT_CONTEXT_HARDIRQ, true);
    expectContext(2, KS_TEXT_CONTEXT_TASK, false);
    expectContext(3, KS_TEXT_CONTEXT_NMI, true);
    expectContext(5, KS_TEXT_CONTEXT_SOFTIRQ, true);
    expectContext(7, KS_TEXT_CONTEXT_HARDIRQ, true);
    expectContext(8, KS_TEXT_CONTEXT_UNKNOWN, false);
    expectContext(10, KS_TEXT_CONTEXT_UNKNOWN, false);
    expectContext(11, KS_TEXT_CONTEXT_UNKNOWN, false);
    require(ownedText(kshark_get_aux_info(store->rows()[1])).empty() &&
            ownedText(kshark_get_aux_info(store->rows()[5])) == "..?1.", "inference altered the recorded flags");
    expandTask(window, 0, 8);
    window.showTraceDetailsTab(viewer);
    viewer->showAllEventTimes();
    viewer->revealRow(1);
    QMenu inferredMenu;
    viewer->prepareEventContextMenu(&inferredMenu, 1);
    auto *inspectInferred = inferredMenu.findChild<QAction *>(QStringLiteral("funcgraph-inspect-event"));
    require(inspectInferred && inspectInferred->isEnabled(), "inferred call cannot be inspected");
    inspectInferred->trigger();
    waitFor([&] { return badge->isVisible() && badge->text() == QStringLiteral("HardIRQ (inferred)"); },
            "inference provenance did not reach function details");
    qInfo("PASS text context inference from symbols, call stack and per-CPU interrupt markers");

    {
        const QByteArray truncated = "  40.200001 | 4) fgcaptu-649 | ...1. | 0.121 us |  work();";
        const auto taskNames = sample(directory, "text task names.txt", QByteArray(
            "  <idle>-0 [004] d..2. 40.200000: sched:sched_switch: swapper/4:0 [120] R ==> cpuserver:901 [120]\n") +
            truncated + '\n' +
            "  40.200002 | 4) cpuserv-901 | ...1. | 0.121 us |  work();\n"
            "  40.200003 | 4) worker -902 | ...1. | 0.121 us |  work();\n"
            "  40.200004 | 4) conflic-903 | ...1. | 0.121 us |  work();\n"
            "  40.200005 | 4) renamed-904 | ...1. | 0.121 us |  work();\n"
            "  regular-905 [004] ...1. 40.200006: test: normal event header\n"
            "  40.200007 | 4) wakecli-906 | ...1. | 0.121 us |  work();\n"
            "  40.200008 | 4) startup-907 | ...1. | 0.121 us |  work();\n"
            "  40.200009 | 4) small-908 | ...1. | 0.121 us |  work();\n"
            "  40.200010 | 4) fgcaptu-649 | d..2. | |  /* sched_switch: prev_comm=fgcapture.sh prev_pid=649 prev_prio=120 prev_state=S ==> next_comm=swapper/4 next_pid=0 next_prio=120 */\n"
            "  40.200011 | 4) <idle>-0 | d.h2. | |  /* sched/sched_waking: comm=worker pool pid=902 prio=120 target_cpu=004 */\n"
            "  <idle>-0 [004] d.h2. 40.200012: sched_wakeup: conflict-one:903 [120] CPU:004\n"
            "  <idle>-0 [004] d.h2. 40.200013: sched_wakeup: conflict-two:903 [120] CPU:004\n"
            "  <idle>-0 [004] d.h2. 40.200014: sched_waking: comm=unrelated pid=904 prio=120 target_cpu=004\n"
            "  <idle>-0 [004] d.h2. 40.200015: custom:sched_waking: comm=renamed thread pid=904 prio=120 target_cpu=004\n"
            "  <idle>-0 [004] d.h2. 40.200016: sched_waking: comm=regular thread pid=905 prio=120 target_cpu=004\n"
            "  <idle>-0 [004] d.h2. 40.200017: sched/sched_wakeup: wakecli:thread:906 [120] CPU:004\n"
            "  <idle>-0 [004] d..2. 40.200018: sched:sched_wakeup_new: comm=startup-worker pid=907 prio=120 target_cpu=004\n"
            "  <idle>-0 [004] d..2. 40.200019: sched_waking: comm=payload-only pid=999 prio=120 target_cpu=004\n"
            "  <idle>-0 [004] d.h2. 40.200020: sched_waking: comm=smaller pid=908 prio=120 target_cpu=004\n");
        window.loadDataFile(taskNames);
        require(store->size() == 21, "text task-name fixture failed to load");
        const auto nameAt = [&](ssize_t row) { return ownedText(kshark_get_task(store->rows()[row])); };
        require(nameAt(1) == "fgcapture.sh", "sched_switch prev_comm did not restore the graph task name");
        require(nameAt(2) == "cpuserver", "compact sched_switch did not restore a later graph task name");
        require(nameAt(3) == "worker pool", "sched_waking lost the space in a graph task name");
        require(nameAt(4) == "conflic" && nameAt(5) == "renamed", "ambiguous or unrelated comm replaced the graph name");
        require(nameAt(6) == "regular" && nameAt(9) == "small", "a complete task header was replaced");
        require(nameAt(7) == "wakecli:thread" && nameAt(8) == "startup-worker", "a wake-up event lost the target comm");
        require(nameAt(0) == "<idle>" && !KsUtils::getPidList(0).contains(999), "idle or payload-only task entered the name catalog");
        window.showTraceDetailsTab(viewer);
        viewer->showAllEventTimes();
        const auto *nameTable = viewer->eventTable()->model();
        const auto column = [&](const QString &name) {
            for (int index = 0; index < nameTable->columnCount(); ++index)
                if (nameTable->headerData(index, Qt::Horizontal).toString() == name)
                    return index;
            return -1;
        };
        require(nameTable->index(1, column(QStringLiteral("Task"))).data().toString() == QStringLiteral("fgcapture.sh") &&
                nameTable->index(1, column(QStringLiteral("PID"))).data().toInt() == 649 &&
                nameTable->index(1, column(QStringLiteral("Info"))).data().toString() == QString::fromLatin1(truncated),
                "Events did not show the full task name and preserve the recorded PID and Info");
        expandTask(window, 0, 649);
        const auto *taskPicker = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
        require(taskPicker->currentText().contains(QStringLiteral("fgcapture.sh")), "Timeline lost the full task name");
        qInfo("PASS text task names: truncated graph labels, exact PID and original Info");
    }

    {
        const auto loss = sample(directory, "text recording gaps.txt",
            "  40.300000 | 2) worker-81 | ...1. | 0.121 us |  intact_before();\n"
            "  40.300001 | 2) worker-81 | d.h1. | |  broken_parent() {\n"
            "  40.300002 | 2) worker-81 | d..2. | |  /* sched_switch: prev_comm=worker prev_pid=81 prev_prio=120 prev_state=S ==> next_comm=other next_pid=82 next_prio=120 */\n"
            "CPU:2 [LOST 11 EVENTS]\n"
            "  worker-81 [001] ...1. 40.300003: test: event on another CPU\n"
            "CPU:2 [EVENTS DROPPED]\n"
            "CPU:2 [LOST EVENTS]\n"
            "CPU:2 [LOST ? EVENTS]\n"
            "CPU:2 [3 EVENTS DROPPED]\n"
            "  40.300005 | 2) worker-81 | 0.121 us |    unproven_context();\n"
            "  40.300006 | 2) other-82 | d..2. | |  /* sched_switch: prev_comm=other prev_pid=82 prev_prio=120 prev_state=R ==> next_comm=worker next_pid=81 next_prio=120 */\n"
            "  40.300007 | 2) worker-81 | d.h1. | 6.000 us |  } /* broken_parent */\n"
            "  40.300008 | 2) worker-81 | ...1. | 0.121 us |  intact_after();\n"
            "CPU:5 [4 EVENTS DROPPED]\n");
        window.loadDataFile(loss);
        require(store->size() == 13, "reported text loss markers were not loaded as native gap rows");
        const auto *const *lossRows = store->rows();
        const char *originalMarkers[] = {"CPU:2 [LOST 11 EVENTS]", "CPU:2 [EVENTS DROPPED]", "CPU:2 [LOST EVENTS]",
                                         "CPU:2 [LOST ? EVENTS]", "CPU:2 [3 EVENTS DROPPED]"};
        require(lossRows[3]->cpu == 1 && lossRows[3]->ts < lossRows[4]->ts && lossRows[9]->event_id >= 0,
                "text gaps were placed before the next event on the wrong CPU");
        for (ssize_t row = 4; row < 9; ++row)
            require(lossRows[row]->event_id == KS_EVENT_OVERFLOW && lossRows[row]->cpu == 2 &&
                    lossRows[row]->ts == lossRows[9]->ts && lossRows[row]->next == lossRows[row + 1] &&
                    ownedText(kshark_get_event_name(lossRows[row])) == "missed_events" &&
                    ownedText(kshark_get_info(lossRows[row])) == originalMarkers[row - 4],
                    "text gap did not retain its CPU, order, or original Info");
        require(kshark_text_read_call(context->stream[0], lossRows[9], &decoded) &&
                decoded.context == KS_TEXT_CONTEXT_UNKNOWN && !decoded.context_inferred,
                "text context inference crossed a reported gap");
        expandTask(window, 0, 81);
        require(waitCoverage(window) == QStringLiteral("Off-CPU waits: 0 complete, 0 with a matched wake-up."),
                "Timeline joined an off-CPU wait across a text gap");
        const auto *coverage = window.findChild<QToolButton *>(QStringLiteral("funcgraph-timeline-coverage-button"));
        require(coverage && coverage->text() == QStringLiteral("Partial data") &&
                coverage->toolTip().contains(QStringLiteral("reported lost events")), "text loss was not reported in Coverage");
        const auto *tree = openTree(window);
        waitFor([&] { return !tree->findItems(QStringLiteral("intact_after"), Qt::MatchExactly | Qt::MatchRecursive, 0).isEmpty(); },
                "Call Tree did not keep the complete calls after a text gap");
        const auto incomplete = tree->findItems(QStringLiteral("broken_parent"), Qt::MatchExactly | Qt::MatchRecursive, 0);
        require(incomplete.size() == 1 && incomplete.front()->text(1) == QStringLiteral("Incomplete"),
                "Call Tree did not mark the interrupted function call incomplete");
        qInfo("PASS text data loss: original markers, CPU anchoring, and no pairing across gaps");
    }

    {
        const QByteArray complete =
            "  40.400000 | 2) worker-81 | ...1. | 0.121 us |  intact_first();\n"
            "  40.400008 | 2) worker-81 | ...1. | 0.121 us |  intact_last();\n";
        const auto verifyCoverage = [&](const QString &name, const QByteArray &contents, const QString &expected) {
            window.loadDataFile(sample(directory, name, contents));
            require(store->size() == 2 && store->rows()[1]->ts == 40400008000 && store->rows()[1]->event_id >= 0,
                    "unpositioned loss changed the original event rows or time range");
            expandTask(window, 0, 81);
            const auto *coverage = window.findChild<QToolButton *>(QStringLiteral("funcgraph-timeline-coverage-button"));
            require(coverage && coverage->text() == (expected.isEmpty() ? QStringLiteral("No switches") : QStringLiteral("Partial data")),
                    "Coverage badge did not account for unpositioned text loss");
            const auto info = coverage->toolTip();
            require(expected.isEmpty() ? !info.contains(QStringLiteral("Coverage warnings:")) : info.contains(expected),
                    "Coverage did not describe the reported loss without inventing a timestamp");
        };
        verifyCoverage(QStringLiteral("unplaced loss.txt"),
            complete + "CPU:2 [LOST 11 EVENTS]\nCPU:5 [EVENTS DROPPED]\nCPU:2 [LOST ? EVENTS]\n",
            QStringLiteral("Unplaced loss markers: 3 across 2 CPU(s)"));
        verifyCoverage(QStringLiteral("buffer overruns.txt"),
            "# entries-in-buffer/entries-written: 50/70   #P:8\n" + complete,
            QStringLiteral("Ring buffer overwrites reported by the recording header: at least 20"));
        verifyCoverage(QStringLiteral("latency header overruns.txt"),
            "# latency: 0 us, #50/57, CPU#0 | (M:PREEMPT(full) VP:0, KP:0, SP:0 HP:0 #P:8)\n" + complete,
            QStringLiteral("Ring buffer overwrites reported by the recording header: at least 7"));
        verifyCoverage(QStringLiteral("complete buffer.txt"),
            "# entries-in-buffer/entries-written: 50/50   #P:8\n# latency: 0 us, #50/40, CPU#0 | broken\n" + complete +
                "CPU:2 [0 EVENTS DROPPED]\nCPU:2 [SUBBUFFER START]\n",
            {});
        qInfo("PASS text Coverage: unplaced loss and buffer header overruns without invented events");
    }

    {
        const auto fieldLikeNames = sample(directory, "scheduler field-like comm.txt",
            "  other-9 [002] d..2. 40.400001: sched_switch: prev_comm=a prev_prio=1 prev_pid=9 prev_prio=97 prev_state=R ==> next_comm=b next_pid=99 next_pid=8 next_prio=122\n"
            "  other-9 [002] d..2. 40.400002: sched_waking: comm=io pid=9 pid=8 prio=122 target_cpu=002\n"
            "  other-9 [002] d..2. 40.400003: sched_wakeup: comm=c target_cpu=7 pid=8 prio=122 target_cpu=002\n"
            "  other-9 [002] d..2. 40.400004: sched_wakeup: io pid=9:8 [122] CPU:002\n");
        window.loadDataFile(fieldLikeNames);
        require(store->size() == 4, "field-like comm fixture failed to load");
        auto *stream = context->stream[0];
        kshark_text_sched_fields fields{};
        kshark_text_sched route{};
        const auto comm = [](kshark_text_span value) { return QByteArray(value.data, int(value.size)); };
        require(kshark_text_read_sched(stream, store->rows()[0], &route) && route.prev_pid == 9 && route.next_pid == 8 &&
                kshark_text_read_sched_fields(stream, store->rows()[0], &fields) &&
                comm(fields.prev_comm) == "a prev_prio=1" && comm(fields.next_comm) == "b next_pid=99",
                "the switch parser mistook text in comm for scheduling fields");
        for (const int row : {1, 2, 3}) {
            require(kshark_text_read_sched(stream, store->rows()[row], &route) && route.target_pid == 8 &&
                    kshark_text_read_sched_fields(stream, store->rows()[row], &fields) &&
                    fields.target_cpu == 2 && comm(fields.target_comm) == (row == 2 ? "c target_cpu=7" : "io pid=9"),
                    "the wake parser mistook text in comm for scheduling fields");
        }
        qInfo("PASS scheduler routing and fields keep field-like text inside task names");
    }
    window.loadDataFile(scheduling);
    require(store->size() == 7, "scheduling fixture failed to load");
    expandTask(window, 0, 8);
    require(waitCoverage(window) == QStringLiteral("Off-CPU waits: 1 complete, 1 with a matched wake-up."),
            "mixed scheduler event names did not form a complete wait");
    window.showTraceDetailsTab(viewer);
    viewer->showAllEventTimes();
    {
        viewer->revealRow(1);
        auto *eventTable = viewer->eventTable();
        QTimer::singleShot(0, eventTable, [] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            auto *action = menu ? menu->findChild<QAction *>(QStringLiteral("trace-event-read-fields")) : nullptr;
            require(action && action->isEnabled(), "missing text Event Fields action");
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
        });
        eventTable->customContextMenuRequested(eventTable->visualRect(eventTable->currentIndex()).center());
        QPointer<QDialog> reader = viewer->findChild<QDialog *>(QStringLiteral("trace-event-fields-dialog"));
        require(reader && reader->isVisible(), "could not open the text Event Fields reader");
        const auto *fields = reader->findChild<QLabel *>(QStringLiteral("trace-event-fields-parsed-text"));
        const auto *raw = reader->findChild<QPlainTextEdit *>(QStringLiteral("trace-event-fields-info"));
        auto *next = reader->findChild<QPushButton *>(QStringLiteral("trace-event-fields-next"));
        auto *previous = reader->findChild<QPushButton *>(QStringLiteral("trace-event-fields-previous"));
        require(fields && raw && next && previous, "missing the parsed text scheduling fields");
        const auto check = [&](int row, std::initializer_list<QString> values) {
            require(fields->isVisible() && raw->toPlainText() == QString::fromStdString(ownedText(kshark_get_info(store->rows()[row]))),
                    "parsed scheduling fields replaced the raw Info or were not visible");
            for (const auto &value : values)
                require(fields->text().contains(value), "missing or incorrect parsed scheduling field");
        };
        check(1, {QStringLiteral("Switch out: worker (PID 8)"), QStringLiteral("Switch in: other (PID 9)"), QStringLiteral("State: D"),
                  QStringLiteral("Outgoing priority: 121"), QStringLiteral("Incoming priority: 98")});
        next->click();
        check(2, {QStringLiteral("Target: PID 8"), QStringLiteral("I/O wait: Yes"), QStringLiteral("Caller: wait_for_io+0x1/0x10")});
        require(!fields->text().contains(QStringLiteral("priority"), Qt::CaseInsensitive), "block reason invented a scheduling priority");
        next->click();
        check(3, {QStringLiteral("Target: worker (PID 8)"), QStringLiteral("Target CPU: 2"), QStringLiteral("Target priority: 120")});
        next->click();
        check(4, {QStringLiteral("Target: worker (PID 8)"), QStringLiteral("Target CPU: 2"), QStringLiteral("Target priority: 123")});
        next->click();
        check(5, {QStringLiteral("Switch out: other (PID 9)"), QStringLiteral("Switch in: worker (PID 8)"), QStringLiteral("State: R"),
                  QStringLiteral("Outgoing priority: 97"), QStringLiteral("Incoming priority: 122")});
        next->click();
        require(!fields->isVisible() && raw->toPlainText().contains(QStringLiteral("resumed()")),
                "non-scheduling text kept stale scheduling fields");
        previous->click();
        check(5, {QStringLiteral("Switch out: other (PID 9)")});
        reader->close();
        if (reader)
            QCoreApplication::sendPostedEvents(reader, QEvent::DeferredDelete);
        require(!reader, "the text Event Fields reader did not close");
        require(viewer->originalSelectedRow() == 1, "reading text scheduling fields changed the Events selection");
        qInfo("PASS text Event Fields: keyed and compact scheduler records, raw Info and reader navigation");
    }
    viewer->revealRow(4);
    QMenu wakeMenu;
    window.viewPtr()->prepareEventContextMenu(&wakeMenu, 4);
    auto *inspectWake = wakeMenu.findChild<QAction *>(QStringLiteral("funcgraph-inspect-wait"));
    require(inspectWake && inspectWake->isEnabled(), "text wake-up cannot be inspected from Events");
    inspectWake->trigger();
    auto *waitDetails = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-wait-details-text"));
    require(waitDetails, "missing wait details");
    waitFor([&] { return waitDetails->isVisible() && waitDetails->toPlainText().contains(QStringLiteral("Wake request from")); },
            "text wake-up did not open the wait details");
    require(waitDetails->toPlainText().contains(QStringLiteral("wait_for_io")) &&
            waitDetails->toPlainText().contains(QStringLiteral("PID 9")), "text wait lost the blocked caller or waking task");
    qInfo("PASS text wait phases, original wake event inspection and wake origin");

    auto *resumeCpu = window.findChild<QToolButton *>(QStringLiteral("funcgraph-wait-analyze-resume-cpu"));
    require(resumeCpu && resumeCpu->isVisible(), "mixed scheduler names did not expose resume CPU activity");
    resumeCpu->click();
    auto *counts = window.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    require(counts, "missing text analysis results");
    waitFor([&] {
        const auto *name = counts->item(0, 0), *duration = counts->item(0, 2);
        return counts->isVisible() && counts->rowCount() == 1 && name && duration &&
            name->text() == QStringLiteral("CPU 2 · other (PID 9)") && duration->data(Qt::UserRole).toLongLong() == 2000;
    }, "CPU activity did not pair the mixed switch names across the runnable phase");
    qInfo("PASS mixed scheduler names reconstruct 2 us of resume CPU activity");

    auto *count = wakeMenu.findChild<QAction *>(QStringLiteral("funcgraph-count-events-on-cpu"));
    require(count && count->isEnabled(), "missing text event count action");
    count->trigger();
    const auto countOf = [counts](const QString &event) {
        for (int row = 0; row < counts->rowCount(); ++row)
            if (const auto *name = counts->item(row, 0); name && name->toolTip() == event)
                if (const auto *value = counts->item(row, 1))
                    return value->text().toInt();
        return 0;
    };
    waitFor([&] { return countOf(QStringLiteral("sched_switch")) == 1 && countOf(QStringLiteral("sched:sched_switch")) == 1 &&
                         countOf(QStringLiteral("sched:sched_waking")) == 1 && countOf(QStringLiteral("sched/sched_wakeup")) == 1; },
            "text event counts lost the original names or merged scheduler aliases");
    qInfo("PASS text range event counts with recorded names and subsystems");

    {
        const QByteArray migratedWait =
            "  41.100000 | 2) worker-8 | ...1. | 0.121 us |  work();\n"
            "  41.100001 | 2) worker-8 | d..2. | |  /* sched_switch: prev_comm=worker prev_pid=8 prev_prio=120 prev_state=S ==> next_comm=other next_pid=9 next_prio=120 */\n"
            "  41.100002 | 1) sender-10 | ...2. | |  /* sched_waking: comm=worker pid=8 prio=120 target_cpu=003 */\n"
            "  41.100004 | 3) other-11 | d..2. | |  /* sched_wakeup: comm=worker pid=8 prio=120 target_cpu=003 */\n"
            "  41.100006 | 3) other-11 | d..2. | |  /* sched_switch: prev_comm=other prev_pid=11 prev_prio=120 prev_state=R ==> next_comm=worker next_pid=8 next_prio=120 */\n"
            "  41.100009 | 3) worker-8 | ...1. | 0.345 us |  resumed();\n";
        const auto localClock = sample(directory, "per CPU clock.txt", "# fgcapture: clock=local\n" + migratedWait);
        const auto monoClock = sample(directory, "shared clock.txt", "# raw: trace-cmd container; timestamps in ns; clock=mono\n" + migratedWait);
        const auto mixedClocks = sample(directory, "conflicting clocks.txt", "# fgcapture: clock=local\n# fgcapture: clock=mono\n" + migratedWait);
        const auto remoteRequest = sample(directory, "local clock remote request.txt", "# fgcapture: clock=local\n" +
            QByteArray(migratedWait).replace("2) worker-8 | d..2.", "3) worker-8 | d..2."));
        const auto mixedResume = QByteArray(migratedWait).replace("41.100004 | 3) other-11", "41.100004 | 2) other-9");
        const auto localResume = sample(directory, "local clock remote wake-up.txt", "# fgcapture: clock=local\n" + mixedResume);
        const auto monoResume = sample(directory, "shared clock remote wake-up.txt", "# fgcapture: clock=mono\n" + mixedResume);
        const auto conflictingResume = sample(directory, "conflicting clocks remote wake-up.txt",
            "# fgcapture: clock=local\n# fgcapture: clock=mono\n" + mixedResume);
        const auto *markerA = window.findChild<QLabel *>(QStringLiteral("trace-marker-a-time"));
        const auto *markerB = window.findChild<QLabel *>(QStringLiteral("trace-marker-b-time"));
        const auto *markerDelta = window.findChild<QLabel *>(QStringLiteral("trace-marker-delta-time"));
        require(markerA && markerB && markerDelta, "missing native A/B readouts");
        const auto checkMarkerDelta = [&](const QString &rawDelta, bool unverified, bool differentStreams = false) {
            require(markerDelta->text() == (unverified ? QStringLiteral("Unverified") : rawDelta),
                    "A/B delta treated a cross-CPU text timestamp difference as elapsed or hid a verified delta");
            require(unverified ? markerDelta->toolTip().contains(differentStreams ? QStringLiteral("different streams") : QStringLiteral("different CPUs")) &&
                                 markerDelta->toolTip().contains(rawDelta + QStringLiteral(" s")) : markerDelta->toolTip().isEmpty(),
                    "A/B delta lost the warning, signed raw difference, or kept a stale warning");
            const int available = markerDelta->contentsRect().width() - 2 * markerDelta->margin();
            require(markerDelta->fontMetrics().horizontalAdvance(markerDelta->text()) <= available,
                    "A/B delta did not reserve room for its value");
        };
        const auto inspectWakePhase = [&](const QString &file) {
            window.loadDataFile(file);
            expandTask(window, 0, 8);
            window.showTraceDetailsTab(viewer);
            viewer->showAllEventTimes();
            viewer->revealRow(3);
            QMenu menu;
            viewer->prepareEventContextMenu(&menu, 3);
            auto *inspect = menu.findChild<QAction *>(QStringLiteral("funcgraph-inspect-wait"));
            require(inspect && inspect->isEnabled(), "migrated text wait lost its original event navigation");
            inspect->trigger();
            waitFor([&] { return waitDetails->isVisible() && badge->text() == QStringLiteral("Woken · runnable") &&
                    waitDetails->toPlainText().contains(QStringLiteral("Wake request from")); }, "migrated text wait lost its summary");
        };
        const auto checkClock = [&](const QString &file, const QString &clock, const QString &warning, bool unverified) {
            inspectWakePhase(file);
            const auto *coverage = window.findChild<QToolButton *>(QStringLiteral("funcgraph-timeline-coverage-button"));
            require(coverage && coverage->toolTip().contains(QStringLiteral("Trace clock: %1").arg(clock)),
                    "Coverage did not report the declared text trace clock");
            auto *before = window.findChild<QPushButton *>(QStringLiteral("funcgraph-wait-before-wake"));
            const auto *after = window.findChild<QPushButton *>(QStringLiteral("funcgraph-wait-after-wake"));
            const auto *bar = window.findChild<QWidget *>(QStringLiteral("funcgraph-wait-phase-bar"));
            const auto *elapsed = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-elapsed"));
            require(before && after && bar && before->isVisible() && after->isVisible(), "migration hid phase navigation");
            require(before->text().contains(unverified ? QStringLiteral("Unverified") : QStringLiteral("3.000")) &&
                    after->text().contains(QStringLiteral("2.000")) && bar->isVisible() != unverified,
                    "phase durations did not distinguish cross-CPU and same-CPU timestamps");
            require(elapsed && elapsed->text().startsWith(unverified ? QStringLiteral("Unverified") : QStringLiteral("5.000")) &&
                    elapsed->toolTip().contains(QStringLiteral("5.000")) == unverified,
                    "wait elapsed time did not distinguish raw differences from verified durations");
            require(warning.isEmpty() ? !waitDetails->toPlainText().contains(QStringLiteral("Trace clock"))
                                      : waitDetails->toPlainText().contains(warning),
                    "wait details did not explain the trace clock limitation accurately");
            require(resumeCpu->isVisible(), "the same-CPU wake-up and switch-in did not offer resume CPU analysis");
            const auto selectedEvent = viewer->originalSelectedRow();
            before->click();
            waitFor([&] { return before->isChecked() && badge->text() == QStringLiteral("Blocked"); },
                    "the earlier phase did not open after a clock warning");
            require(viewer->originalSelectedRow() == selectedEvent, "phase navigation changed the original Events selection");
            window.markEntry(ssize_t(1), DualMarkerState::A);
            window.markEntry(ssize_t(4), DualMarkerState::B);
            checkMarkerDelta(QStringLiteral("0.000005000"), unverified);
            require(markerA->text() == QStringLiteral("41.100001000") && markerB->text() == QStringLiteral("41.100006000") &&
                    window.traceMarkers()->markerAPos() == 1 && window.traceMarkers()->markerBPos() == 4,
                    "a clock warning changed the A/B rows or their original timestamps");
            window.markEntry(ssize_t(4), DualMarkerState::A);
            window.markEntry(ssize_t(1), DualMarkerState::B);
            checkMarkerDelta(QStringLiteral("-0.000005000"), unverified);
            window.markEntry(ssize_t(3), DualMarkerState::B);
            checkMarkerDelta(QStringLiteral("-0.000002000"), false);
            if (unverified) {
                window.markEntry(ssize_t(1), DualMarkerState::B);
                checkMarkerDelta(QStringLiteral("-0.000005000"), true);
                const auto buttons = window.findChildren<KsMarkerButton *>();
                const auto button = std::find_if(buttons.cbegin(), buttons.cend(), [](const auto *candidate) {
                    return candidate->text() == QStringLiteral("Marker B");
                });
                require(button != buttons.cend(), "missing Marker B button");
                QTest::mouseClick(*button, Qt::RightButton);
                require(window.traceMarkers()->markerAPos() == 4 && window.traceMarkers()->markerBPos() < 0 &&
                        markerB->text().isEmpty() && markerDelta->text().isEmpty() && markerDelta->toolTip().isEmpty(),
                        "clearing a marker left stale time or clock readouts");
            }
        };
        const auto localWarning = QStringLiteral("may not be synchronized across CPUs");
        checkClock(localClock, QStringLiteral("local"), localWarning, true);
        checkClock(remoteRequest, QStringLiteral("local"), localWarning, false);
        checkClock(monoClock, QStringLiteral("mono"), {}, false);
        checkClock(mixedClocks, QStringLiteral("conflicting headers"), QStringLiteral("Conflicting trace clock headers"), true);
        auto waitWithInfo = migratedWait;
        waitWithInfo.insert(waitWithInfo.indexOf("  41.100009"),
            "  41.100008 | 3) worker-8 | ...1. | |  /* tracing_mark_write: search-needle " +
            QByteArray("wrapped payload ").repeated(240) + "search-needle */\n");
        const auto localClockWithInfo = sample(directory, "per CPU clock with long Info.txt", "# fgcapture: clock=local\n" + waitWithInfo);
        window.loadDataFile(monoClock);
        window.appendDataFile(localClockWithInfo);
        const auto findMarkerRow = [&](int streamId, int64_t time) -> ssize_t {
            for (ssize_t row = 0; row < store->size(); ++row)
                if (store->rows()[row]->stream_id == streamId && store->rows()[row]->ts == time)
                    return row;
            return -1;
        };
        const auto sharedSwitchOut = findMarkerRow(0, 41100001000);
        const auto localSwitchOut = findMarkerRow(1, 41100001000);
        const auto localSwitchIn = findMarkerRow(1, 41100006000);
        require(sharedSwitchOut >= 0 && localSwitchOut >= 0 && localSwitchIn >= 0,
                "missing marker fixtures after appending a local-clock stream");
        window.markEntry(store->rows()[sharedSwitchOut], DualMarkerState::A);
        window.markEntry(localSwitchIn, DualMarkerState::B);
        checkMarkerDelta(QStringLiteral("0.000005000"), true, true);
        window.markEntry(store->rows()[localSwitchOut], DualMarkerState::B);
        require(window.traceMarkers()->markerAPos() == sharedSwitchOut && window.traceMarkers()->markerBPos() == localSwitchOut &&
                viewer->originalSelectedRow() == localSwitchOut,
                "an event-linked marker did not retain the exact row when streams shared a timestamp");
        checkMarkerDelta(QStringLiteral("0.000000000"), true, true);
        const auto unrecorded = *store->rows()[localSwitchOut];
        window.markEntry(&unrecorded, DualMarkerState::A);
        require(window.traceMarkers()->markerAPos() == sharedSwitchOut && window.traceMarkers()->markerBPos() == localSwitchOut &&
                viewer->originalSelectedRow() == localSwitchOut, "an event outside the data store changed a marker or selected row");
        const auto *eventA = store->rows()[sharedSwitchOut];
        const auto *eventB = store->rows()[localSwitchOut];
        const auto *readingEvent = store->rows()[localSwitchIn];
        viewer->showAllEventTimes();
        const auto fieldsRow = findMarkerRow(1, 41100008000);
        require(fieldsRow > localSwitchIn, "missing long Info in the clock offset fixture");
        const auto *fieldsEvent = store->rows()[fieldsRow];
        window.showTraceDetailsTab(viewer);
        auto *searchToggle = viewer->findChild<QToolButton *>(QStringLiteral("trace-event-search-toggle"));
        auto *search = viewer->findChild<QLineEdit *>(QStringLiteral("trace-event-search-query"));
        auto *searchCount = viewer->findChild<QLabel *>(QStringLiteral("trace-event-search-count"));
        auto *pause = viewer->findChild<QPushButton *>(QStringLiteral("trace-event-search-pause"));
        auto *resume = viewer->findChild<QPushButton *>(QStringLiteral("trace-event-search-resume"));
        require(searchToggle && search && searchCount && pause && resume, "missing Events search controls for reorder test");
        auto browseOptions = viewer->browseOptions();
        browseOptions.searchColumn = QStringLiteral("Time Stamp");
        browseOptions.matchMode = 1;
        browseOptions.searchOpen = true;
        viewer->restoreBrowseOptions(browseOptions);
        search->setText(QStringLiteral("41.100001000"));
        require(QMetaObject::invokeMethod(search, "returnPressed") && searchCount->text().endsWith(QStringLiteral(" / 2")),
                "the two-stream fixture did not find both switch-out events");
        window.selectTraceRow(fieldsRow);
        auto *eventTable = viewer->eventTable();
        emit eventTable->doubleClicked(eventTable->currentIndex());
        QPointer<QDialog> reader = viewer->findChild<QDialog *>(QStringLiteral("trace-event-fields-dialog"));
        require(reader && reader->isVisible(), "could not open Event Fields before reordering");
        window.selectTraceRow(localSwitchIn);
        auto *findInfo = reader->findChild<QToolButton *>(QStringLiteral("trace-event-fields-find"));
        auto *query = reader->findChild<QLineEdit *>(QStringLiteral("trace-event-info-query"));
        auto *matchNext = reader->findChild<QToolButton *>(QStringLiteral("trace-event-info-find-next"));
        auto *body = reader->findChild<QPlainTextEdit *>(QStringLiteral("trace-event-fields-info"));
        auto *heading = reader->findChild<QLabel *>(QStringLiteral("trace-event-fields-title"));
        auto *metadata = reader->findChild<QLabel *>(QStringLiteral("trace-event-fields-metadata"));
        auto *copyTime = reader->findChild<QPushButton *>(QStringLiteral("trace-event-fields-copy-time"));
        auto *prevFields = reader->findChild<QPushButton *>(QStringLiteral("trace-event-fields-previous"));
        require(findInfo && query && matchNext && body && heading && metadata && copyTime && prevFields,
                "missing controls for the Event Fields reorder test");
        findInfo->click();
        const auto needle = QStringLiteral("search-needle");
        query->setText(needle);
        matchNext->click();
        QApplication::processEvents();
        const auto payload = body->toPlainText();
        const auto savedFields = viewer->eventFieldsReading(reader);
        require(savedFields && savedFields->vertical > 0 && body->textCursor().selectionStart() == payload.lastIndexOf(needle) &&
                body->textCursor().selectedText() == needle, "long Info fixture did not establish a scrolled search match");
        const auto checkReader = [&](const QString &time) {
            require(reader && reader->isVisible(), "reordering the trace closed Event Fields");
            const auto row = store->rowOf(fieldsEvent);
            require(row >= 0 && heading->text() == QStringLiteral("Event #%1").arg(row) &&
                    metadata->text().contains(QStringLiteral("Timestamp: %1 ns").arg(fieldsEvent->ts)) && body->toPlainText() == payload,
                    "Event Fields did not follow its own original event or refresh its metadata");
            const auto current = viewer->eventFieldsReading(reader);
            require(current && current->infoQuery == needle && current->infoFindOpen &&
                    current->anchor == savedFields->anchor && current->position == savedFields->position && current->vertical == savedFields->vertical,
                    "reordering lost the search, text selection or scroll position in Event Fields");
            copyTime->click();
            require(QApplication::clipboard()->text() == time, "Event Fields copied the wrong timestamp after reordering");
        };
        auto *offsetStore = window.findChild<KsDataStore *>();
        require(offsetStore == store, "missing data store for A/B offset test");
        offsetStore->setClockOffset(1, 1000000000);
        require(store->rowOf(eventB) > localSwitchOut && window.traceMarkers()->markerAPos() == store->rowOf(eventA) &&
                window.traceMarkers()->markerBPos() == store->rowOf(eventB), "clock offset left markers pointing at stale row indices");
        require(viewer->originalSelectedRow() == store->rowOf(readingEvent) && window.traceMarkers()->getState() == DualMarkerState::B,
                "clock offset moved the Events selection to a different event or changed the active marker");
        waitFor([&] { return markerB->text() == QStringLiteral("42.100001000"); }, "clock offset did not refresh the marked timestamp");
        require(markerA->text() == QStringLiteral("41.100001000"), "clock offset changed the other stream's timestamp");
        checkMarkerDelta(QStringLiteral("1.000000000"), true, true);
        require(store->rowOf(fieldsEvent) > fieldsRow, "clock offset did not move the event displayed by Event Fields");
        checkReader(QStringLiteral("42.100008000"));
        waitFor([&] { return searchCount->text() == QStringLiteral("1 found"); }, "clock offset did not refresh the active timestamp search");
        require(viewer->originalSelectedRow() == store->rowOf(readingEvent), "refreshing timestamp search moved the Events selection");
        offsetStore->setClockOffset(1, 0);
        waitFor([&] { return markerB->text() == QStringLiteral("41.100001000"); }, "reversing a clock offset did not restore the timestamp");
        require(window.traceMarkers()->markerAPos() == store->rowOf(eventA) && window.traceMarkers()->markerBPos() == store->rowOf(eventB) &&
                viewer->originalSelectedRow() == store->rowOf(readingEvent), "reversing the offset confused equal timestamps");
        checkMarkerDelta(QStringLiteral("0.000000000"), true, true);
        checkReader(QStringLiteral("41.100008000"));
        waitFor([&] { return searchCount->text() == QStringLiteral("2 found"); }, "reversing the offset left stale timestamp search results");
        const auto beforeAppend = store->rowOf(fieldsEvent);
        window.appendDataFile(monoClock);
        require(store->rowOf(fieldsEvent) > beforeAppend && viewer->originalSelectedRow() == store->rowOf(readingEvent) &&
                window.traceMarkers()->markerAPos() == store->rowOf(eventA) && window.traceMarkers()->markerBPos() == store->rowOf(eventB),
                "appending a stream did not preserve the independent Events selection or markers");
        checkReader(QStringLiteral("41.100008000"));
        waitFor([&] { return searchCount->text() == QStringLiteral("3 found"); }, "append did not include new events in the timestamp search");
        const auto previousFields = store->rowOf(fieldsEvent) - 1;
        prevFields->click();
        require(heading->text() == QStringLiteral("Event #%1").arg(previousFields) &&
                viewer->originalSelectedRow() == store->rowOf(readingEvent),
                "reader navigation after append did not use the reordered Events list");
        window.markEntry(nullptr, DualMarkerState::B);
        require(window.traceMarkers()->markerAPos() == store->rowOf(eventA) && window.traceMarkers()->markerBPos() < 0 &&
                markerB->text().isEmpty() && markerDelta->text().isEmpty() && markerDelta->toolTip().isEmpty(),
                "clearing an event-linked marker left stale time or clock readouts");
        qInfo("PASS A/B clock provenance: exact endpoints, signed raw differences, and unverified cross-CPU or cross-stream deltas");
        window.loadDataFile(monoClock);
        require(!reader || !reader->isVisible(), "opening a replacement trace kept the old Event Fields reader open");
        qInfo("PASS Event Fields: independent event, timestamp, search match, scroll and navigation through clock offset and append");
        viewer->showAllEventTimes();
        browseOptions.searchColumn = QStringLiteral("Info");
        browseOptions.matchMode = 0;
        viewer->restoreBrowseOptions(browseOptions);
        const auto *searchSelection = store->rows()[0];
        window.selectTraceRow(0);
        search->setText(QStringLiteral("target_cpu"));
        window.appendDataFile(monoClock);
        QTest::qWait(120);
        require(search->text() == QStringLiteral("target_cpu") && searchCount->text().isEmpty() && !pause->isVisible(),
                "append unexpectedly ran an unsubmitted Events search");
        require(QMetaObject::invokeMethod(search, "returnPressed") && pause->isVisible(), "the Info query did not start a search");
        pause->click();
        require(resume->isVisible(), "the Info search did not pause before reordering");
        offsetStore->setClockOffset(0, 1000000000);
        require(resume->isVisible() && searchCount->text() == QStringLiteral("Paused") &&
                viewer->originalSelectedRow() == store->rowOf(searchSelection), "clock offset lost the paused Events search or its selection");
        resume->click();
        waitFor([&] { return searchCount->text() == QStringLiteral("4 found"); }, "resuming did not count the reordered Info matches");
        require(viewer->originalSelectedRow() == store->rowOf(searchSelection), "resuming after reordering selected a different event");
        qInfo("PASS Events search: exact counts after offset and append, unsubmitted queries and paused search without changing selection");
        search->clear();
        searchToggle->click();
        auto *undo = viewer->findChild<QToolButton *>(QStringLiteral("trace-events-undo-scope"));
        auto *reveal = viewer->findChild<QPushButton *>(QStringLiteral("trace-filtered-event-reveal"));
        auto *previewTitle = viewer->findChild<QLabel *>(QStringLiteral("trace-filtered-event-title"));
        auto *previewInfo = viewer->findChild<QLineEdit *>(QStringLiteral("trace-filtered-event-fields"));
        auto *proxy = qobject_cast<QAbstractProxyModel *>(eventTable->model());
        const auto rowFilter = findMarkerRow(0, 42100004000);
        const auto hiddenRow = findMarkerRow(0, 42100001000);
        const auto scopeRow = findMarkerRow(0, 42100009000);
        require(undo && reveal && previewTitle && previewInfo && proxy && rowFilter >= 0 && hiddenRow >= 0 && scopeRow >= 0,
                "missing controls or rows for layered filter undo");
        const auto *hidden = store->rows()[hiddenRow];
        const auto *scopeSelection = store->rows()[scopeRow];
        const QPair<int64_t, int64_t> scopeRange{41100000000, 42100009000};
        const int tableMaxHeight = eventTable->maximumHeight();
        eventTable->setMaximumHeight(eventTable->horizontalHeader()->height() + 3 * eventTable->verticalHeader()->defaultSectionSize());
        QApplication::processEvents();
        window.markEntry(hidden, DualMarkerState::A);
        const auto originalTop = store->rowOf(searchSelection);
        viewer->restoreReadingPosition(originalTop, originalTop, 0);
        require(viewer->readingPosition().top == searchSelection, "the filter undo fixture did not establish a scrolled reading position");
        viewer->filterToTimelineWindow(scopeRange.first, scopeRange.second);
        require(undo->isVisible() && undo->text() == QStringLiteral("Undo scope"), "capturing time did not create an undo point");
        window.selectTraceRow(scopeRow);
        const auto filterIndex = proxy->mapFromSource(proxy->sourceModel()->index(rowFilter, eventTable->columnAt(1)));
        require(filterIndex.isValid(), "the scoped table did not contain the row used for filtering");
        eventTable->scrollTo(filterIndex, QAbstractItemView::EnsureVisible);
        QTimer::singleShot(0, eventTable, [] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            auto *action = menu ? menu->findChild<QAction *>(QStringLiteral("trace-event-filter-this-cpu-and-type")) : nullptr;
            require(action && action->isEnabled(), "could not filter Events to the selected CPU and event type");
            action->trigger();
            menu->close();
        });
        eventTable->customContextMenuRequested(eventTable->visualRect(filterIndex).center());
        const auto filtered = viewer->localFilters();
        require(filtered.first == 3 && filtered.second.endsWith(QStringLiteral("sched_wakeup")) &&
                undo->text() == QStringLiteral("Undo filter"), "filtering did not create a second undo point");
        viewer->revealRow(hiddenRow);
        require(reveal->isVisible() && viewer->selectedRow() < 0 && viewer->originalSelectedRow() == hiddenRow,
                "the excluded event did not open a preview before revealing it");
        reveal->click();
        require(undo->text() == QStringLiteral("Undo reveal") && viewer->selectedRow() == hiddenRow,
                "revealing the hidden event did not create a third undo point");
        window.appendDataFile(monoClock);
        require(undo->isVisible() && undo->text() == QStringLiteral("Undo reveal"), "append discarded the Events filter undo history");
        offsetStore->setClockOffset(0, 0);
        const auto reorderedHidden = store->rowOf(hidden);
        require(reorderedHidden != hiddenRow && viewer->selectedRow() == reorderedHidden && undo->text() == QStringLiteral("Undo reveal"),
                "clock offset discarded the Events filter history or selected a different event");
        undo->click();
        require(undo->text() == QStringLiteral("Undo filter") && viewer->localFilters() == filtered && viewer->selectedRow() < 0 &&
                viewer->originalSelectedRow() == reorderedHidden && reveal->isVisible() &&
                previewTitle->text().startsWith(QStringLiteral("Event #%1 is hidden").arg(reorderedHidden)) &&
                previewInfo->text().contains(QStringLiteral("Timestamp: 41100001000 ns")),
                "Undo reveal restored stale row data instead of the original hidden event");
        undo->click();
        require(undo->text() == QStringLiteral("Undo scope") && viewer->localFilters() == qMakePair(-1, QString()) &&
                viewer->capturedTimeFilter() && viewer->capturedTimeFilter()->range == scopeRange &&
                viewer->selectedRow() == store->rowOf(scopeSelection), "Undo filter did not restore its earlier scope and original event");
        undo->click();
        require(!undo->isVisible() && !viewer->capturedTimeFilter() && viewer->selectedRow() == store->rowOf(searchSelection) &&
                window.traceMarkers()->markerAPos() == reorderedHidden, "Undo scope lost the earlier event or changed the marker");
        require(store->rowOf(searchSelection) != originalTop && viewer->readingPosition().top == searchSelection,
                "Undo scope did not restore the relocated top event");
        eventTable->setMaximumHeight(tableMaxHeight);
        viewer->filterToTimelineWindow(scopeRange.first, scopeRange.second);
        require(undo->isVisible(), "the replacement-trace check needs an undo point");
        window.loadDataFile(monoClock);
        require(!undo->isVisible(), "opening another trace kept a stale filter undo point");
        qInfo("PASS Events undo after reordering: reveal, row filter, time scope, original events and scroll; replacement clears history");
        const auto positionOnWaitLane = [&](int64_t time) {
            graph->grabFramebuffer();
            const auto plot = graph->taskExtensionRect();
            return QPoint(plot.left() + int(ksmodel_time_to_bin(graph->model()->histo(), time)), plot.top() + 6);
        };
        const auto hoverWait = [&](int64_t time) {
            const auto point = positionOnWaitLane(time);
            QToolTip::hideText();
            QHelpEvent tooltip(QEvent::ToolTip, point, graph->mapToGlobal(point));
            QApplication::sendEvent(graph, &tooltip);
            return QToolTip::text();
        };
        const auto setWaitRange = [&](int64_t first, int64_t last) {
            auto *histo = graph->model()->histo();
            ksmodel_set_bining(histo, histo->n_bins, first, last);
            graph->model()->update();
            QApplication::processEvents();
        };
        auto *analyzeWait = window.findChild<QToolButton *>(QStringLiteral("funcgraph-selection-analyze"));
        auto *waitAnalysisStatus = window.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-status"));
        auto *waitAnalysisScope = window.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-scope"));
        auto *waitAnalysisRun = window.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-run"));
        require(analyzeWait && waitAnalysisStatus && waitAnalysisScope && waitAnalysisRun, "missing wait analysis controls");
        const auto waitAnalysisReady = [&] {
            return counts->isVisible() && waitAnalysisRun->text() == QStringLiteral("Analyze");
        };
        for (const auto &file : {localResume, conflictingResume, monoResume}) {
            inspectWakePhase(file);
            const auto *after = window.findChild<QPushButton *>(QStringLiteral("funcgraph-wait-after-wake"));
            require(after && after->isVisible() && viewer->originalSelectedRow() == 3,
                    "the cross-CPU runnable phase lost its original wake-up row");
            const bool sharedClock = file == monoResume;
            require(after->text().contains(sharedClock ? QStringLiteral("2.000") : QStringLiteral("Unverified")),
                    "the cross-CPU runnable phase did not report clock provenance");
            require(resumeCpu->isVisible() == sharedClock, "resume CPU analysis ignored the runnable phase's clock provenance");
            require(waitDetails->toPlainText().contains(QStringLiteral("Resume CPU analysis")) != sharedClock,
                    "the wait summary did not explain unavailable resume CPU analysis");
            const auto switchOut = store->rows()[1]->ts, wakeUp = store->rows()[3]->ts, switchIn = store->rows()[4]->ts;
            setWaitRange(switchOut - 1000, switchIn + 1000);
            const auto beforeTip = hoverWait(switchOut + 1000);
            const auto afterTip = hoverWait(wakeUp + 1000);
            QToolTip::hideText();
            require(beforeTip.startsWith(QStringLiteral("Blocked")) && beforeTip.contains(QStringLiteral("3.000 µs in this phase")) &&
                    beforeTip.contains(sharedClock ? QStringLiteral("5.000 µs off-CPU") : QStringLiteral("Off-CPU duration: Unverified")),
                    "timeline hover lost the same-CPU duration or showed an unverified total as elapsed time");
            require(afterTip.startsWith(QStringLiteral("Woken")) &&
                    afterTip.contains(sharedClock ? QStringLiteral("2.000 µs in this phase") : QStringLiteral("Phase duration: Unverified")) &&
                    afterTip.contains(QStringLiteral("2.000 µs in this phase")) == sharedClock,
                    "timeline hover did not distinguish an unverified runnable duration");
            if (file == localResume) {
                const auto bins = int64_t(graph->model()->histo()->n_bins);
                setWaitRange(switchOut - 1000, switchOut - 1000 + bins * 10000);
                const auto point = positionOnWaitLane(switchOut);
                QContextMenuEvent menuEvent(QContextMenuEvent::Mouse, point, graph->mapToGlobal(point));
                QApplication::sendEvent(graph, &menuEvent);
                const auto group = [&] { return graph->findChild<QMenu *>(QStringLiteral("funcgraph-timeline-group-menu")); };
                waitFor([&] { return group() && group()->isVisible(); }, "did not open the grouped wait phases");
                QStringList labels;
                for (const auto *action : group()->actions())
                    labels << action->text();
                const auto choices = labels.join(QLatin1Char('\n'));
                require(choices.contains(QStringLiteral("Blocked · 3000 ns")) &&
                        choices.contains(QStringLiteral("Woken · waiting to run · Unverified")) &&
                        !choices.contains(QStringLiteral("2000 ns")), "grouped wait menu treated the cross-CPU phase as measured");
                QTest::keyClick(group(), Qt::Key_Escape);
                waitFor([&] { return !group()->isVisible(); }, "grouped wait menu did not close");
            }
            analyzeWait->click();
            waitFor(waitAnalysisReady, "selected wait phase analysis did not finish");
            const auto excluded = QStringLiteral("Excluded 1 cross-CPU wait phase");
            require(counts->rowCount() == (sharedClock ? 1 : 0) &&
                    waitAnalysisStatus->text().contains(excluded) != sharedClock,
                    "selected wait analysis measured an unverified cross-CPU wait phase");
            waitAnalysisScope->setCurrentText(QStringLiteral("Whole task"));
            waitAnalysisRun->click();
            waitFor(waitAnalysisReady, "whole-task wait analysis did not finish");
            require(counts->rowCount() == (sharedClock ? 2 : 1) && counts->item(0, 2) &&
                    counts->item(0, 2)->data(Qt::UserRole).toLongLong() == 3000 &&
                    waitAnalysisStatus->text().contains(excluded) != sharedClock,
                    "whole-task wait analysis did not preserve the same-CPU phase separately");
        }
        const auto longWait = QByteArray(mixedResume).replace("41.100006", "41.100012").replace("41.100009", "41.100013");
        const auto sameCpuWait = QByteArray(mixedResume).replace("41.1000", "41.1001").replace("2) worker-8 | d..2.", "3) worker-8 | d..2.");
        const auto longestWait = QByteArray(mixedResume).replace("41.100006", "41.100016").replace("41.100009", "41.100017")
            .replace("41.1000", "41.1002");
        const auto clockSearchTrace = longWait + sameCpuWait + longestWait;
        auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
        auto *kind = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-kind"));
        auto *threshold = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-duration"));
        auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-find-status"));
        auto *results = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-results"));
        auto *table = window.findChild<QTableView *>(QStringLiteral("funcgraph-timeline-results-table"));
        auto *order = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-results-order"));
        auto *ordering = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-results-order-status"));
        auto *close = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-close"));
        require(find && kind && threshold && status && results && table && order && ordering && close, "missing Off-CPU Find controls");
        for (const auto &clock : {QStringLiteral("local"), QStringLiteral("conflicting"), QStringLiteral("mono")}) {
            const auto header = clock == QStringLiteral("conflicting") ? QByteArray("# fgcapture: clock=local\n# fgcapture: clock=mono\n")
                : "# fgcapture: clock=" + clock.toLatin1() + '\n';
            const bool shared = clock == QStringLiteral("mono");
            window.loadDataFile(sample(directory, "Off-CPU Find " + clock + ".txt", header + clockSearchTrace));
            expandTask(window, 0, 8);
            find->trigger();
            kind->setCurrentText(QStringLiteral("Off-CPU: any"));
            waitFor([&] { return status->text() == QStringLiteral("3 matching waits"); }, "unfiltered Off-CPU Find dropped a recorded wait");
            results->trigger();
            require(table->isVisible() && order->currentIndex() == 0, "Off-CPU Find did not open trace-order results");
            const auto cell = [&](int row, int column) { return table->model()->index(row, column).data().toString(); };
            const auto unverified = QStringLiteral("Unverified");
            const auto firstTime = cell(0, 1), sameCpuTime = cell(1, 1), lastTime = cell(2, 1);
            require(cell(0, 5) == (shared ? QStringLiteral("11.000 µs") : unverified) &&
                    cell(1, 5) == QStringLiteral("5.000 µs") &&
                    cell(2, 5) == (shared ? QStringLiteral("15.000 µs") : unverified),
                    "Off-CPU Find treated an unverified total as elapsed or ignored same-CPU switch endpoints");
            order->setCurrentIndex(1);
            waitFor([&] { return ordering->isHidden() && cell(0, 1) == (shared ? lastTime : sameCpuTime); },
                    "Longest first did not place the longest verified wait first");
            require(cell(1, 1) == firstTime && cell(2, 1) == (shared ? sameCpuTime : lastTime),
                    "Longest first lost trace order among unverified waits");
            ssize_t revealed = -1;
            const auto link = QObject::connect(&window, &KsMainWindow::traceRowRevealed, &window,
                [&](size_t row) { revealed = row; });
            table->setCurrentIndex(table->model()->index(1, 0));
            QTest::keyClick(table, Qt::Key_Return);
            QObject::disconnect(link);
            require(revealed == 1, "opening a ranked wait did not reveal its exact switch-out event");
            threshold->setCurrentIndex(threshold->findData(1000));
            waitFor([&] { return status->text() == (shared ? QStringLiteral("3 matching waits") : QStringLiteral("1 matching wait")); },
                    "a positive minimum duration matched unverified waits or excluded a verified wait");
            threshold->setCurrentIndex(threshold->findData(10000));
            waitFor([&] { return status->text() == (shared ? QStringLiteral("2 matching waits") :
                QStringLiteral("No matching Off-CPU waits")); }, "Off-CPU Find ignored the selected minimum duration");
            threshold->setCurrentIndex(0);
            order->setCurrentIndex(0);
            close->trigger();
        }
        qInfo("PASS Off-CPU Find: unverified waits remain navigable, sort last, and never match positive duration thresholds");
        QByteArray denseLocal = "# fgcapture: clock=local\n";
        constexpr int waitCount = 13;
        for (int waitIndex = 0; waitIndex < waitCount; ++waitIndex) {
            auto waitRows = mixedResume;
            waitRows.replace("41.100006", "41.100012").replace("41.100009", "41.100013");
            if (waitIndex == waitCount - 1)
                waitRows.replace("41.100004", "41.100005");
            denseLocal += waitRows.replace("41.1000", "41." + QByteArray::number(1000 + waitIndex));
        }
        window.loadDataFile(sample(directory, "dense local clock waits.txt", denseLocal));
        require(store->size() == waitCount * 6, "dense local-clock fixture lost records");
        expandTask(window, 0, 8);
        const auto firstWait = store->rows()[1]->ts;
        const auto bins = int64_t(graph->model()->histo()->n_bins);
        setWaitRange(firstWait - 1000, firstWait - 1000 + bins * 2000000);
        const auto groupPoint = positionOnWaitLane(firstWait);
        QContextMenuEvent groupEvent(QContextMenuEvent::Mouse, groupPoint, graph->mapToGlobal(groupPoint));
        QApplication::sendEvent(graph, &groupEvent);
        const auto waitGroupTable = [&] { return graph->findChild<QTableView *>(QStringLiteral("funcgraph-timeline-group-table")); };
        waitFor([&] { return waitGroupTable() && waitGroupTable()->isVisible(); }, "did not open the dense local-clock wait group");
        auto *groupTable = waitGroupTable();
        const auto *model = groupTable->model();
        const auto durationAt = [model](int row) { return model->index(row, 2).data().toString(); };
        require(model->rowCount() == waitCount * 2 && durationAt(1) == QStringLiteral("Unverified") &&
                durationAt(waitCount * 2 - 1) == QStringLiteral("Unverified"),
                "the dense wait group did not label cross-CPU durations");
        auto *longest = graph->findChild<QPushButton *>(QStringLiteral("funcgraph-timeline-group-longest"));
        require(longest && longest->isVisible(), "the dense wait group did not offer Select longest");
        longest->click();
        waitFor([&] { return longest->text() == QStringLiteral("Select longest"); }, "wait group duration scan did not finish");
        require(groupTable->currentIndex().row() == waitCount * 2 - 2,
                "Select longest ranked an unverified cross-CPU duration ahead of a measured one");
        QTest::keyClick(groupTable, Qt::Key_Escape);
        waitFor([&] { return !groupTable->isVisible(); }, "dense local-clock wait group did not close");
        qInfo("PASS dense text wait groups: unverified durations are readable but not ranked");
        qInfo("PASS text clock provenance: wait details, timeline, wait statistics, resume CPU analysis and original event navigation");
    }

    const auto inlineSiblings = sample(directory, "inline siblings.txt",
        "  42.000000 | 2) worker-8 | ...1. |          |  outer() {\n"
        "  42.000001 | 2) worker-8 | ...1. | 1.125 us |    first(); /* <-outer+0x9/0x10 */\n"
        "  42.000004 | 2) worker-8 | ...1. | 1.875 us |    second(); /* <-outer+0x9/0x10 */\n"
        "  42.000008 | 2) worker-8 | ...1. | 8.000 us |  } /* outer */\n");
    window.loadDataFile(inlineSiblings);
    require(store->size() == 4, "inline sibling fixture failed to load");
    expandTask(window, 0, 8);
    const int baseHeight = graph->taskExtensionHeight();
    const int laneHeight = (baseHeight - 3) / 3;
    overlay->trigger();
    waitFor([&] { return graph->taskExtensionHeight() == baseHeight + laneHeight; },
            "text siblings did not get a shared Inline lane");
    graph->grabFramebuffer();
    const auto plot = graph->taskExtensionRect();
    const auto *siblingHisto = graph->model()->histo();
    const int bin = ksmodel_time_to_bin(siblingHisto, store->rows()[2]->ts + 1000);
    const QPoint inlinePoint(plot.left() + bin, plot.top() + 2 * laneHeight + laneHeight / 2);
    QHelpEvent help(QEvent::ToolTip, inlinePoint, graph->mapToGlobal(inlinePoint));
    QApplication::sendEvent(graph, &help);
    const auto inlineTip = QToolTip::text();
    require(inlineTip.contains(QStringLiteral("leaf_wrapper")) &&
            inlineTip.contains(QStringLiteral("Traced extent: 4.875 µs")) &&
            inlineTip.contains(QStringLiteral("Traced calls: 2 (3.000 µs recorded)")) &&
            inlineTip.contains(QStringLiteral("Between traced calls: 1.875 µs")),
            "shared Inline span did not use both printed leaf durations");
    QToolTip::hideText();
    overlay->trigger();
    qInfo("PASS shared text Inline span includes measured leaf durations and separates the gap");

    const auto overlap = sample(directory, "overlapping leaves.txt",
        QByteArray("  43.000000 | 2) worker-8 | ...1. |          |  outer() {\n"
                   "  43.000001 | 2) worker-8 | ...1. | 8.000 us |    long_leaf(); /* <-outer+0x9/0x10 */\n") +
        QByteArray("  43.000001 | 2) worker-8 | ...1. | 0.250 us |    short_leaf();\n").repeated(129) +
        "  43.000002 | 2) worker-8 | ...1. | 0.250 us |    other_leaf();\n"
        "  43.000003 | 3) worker-8 | ...1. | 0.250 us |    another_cpu();\n"
        "  43.000012 | 2) worker-8 | ...1. | 12.000 us |  } /* outer */\n");
    window.loadDataFile(overlap);
    require(store->size() == 134, "overlapping text fixture failed to load");
    expandTask(window, 0, 8);
    auto *overlapHisto = graph->model()->histo();
    constexpr int64_t middle = 43000006000;
    ksmodel_set_bining(overlapHisto, overlapHisto->n_bins, middle - 1000, middle + 1000);
    graph->model()->update();
    QApplication::processEvents();
    const auto tipAt = [&](int lane) {
        QToolTip::hideText();
        graph->grabFramebuffer();
        const auto bounds = graph->taskExtensionRect();
        const int column = ksmodel_time_to_bin(overlapHisto, middle);
        const QPoint point(bounds.left() + column, bounds.top() + lane * laneHeight + laneHeight / 2);
        QHelpEvent tooltip(QEvent::ToolTip, point, graph->mapToGlobal(point));
        QApplication::sendEvent(graph, &tooltip);
        return QToolTip::isVisible() ? QToolTip::text() : QString{};
    };
    auto *cpuPicker = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    require(cpuPicker && cpuPicker->findData(2) >= 0, "missing CPU filter for overlapping calls");
    const auto allCpus = cpuPicker->currentIndex();
    for (const int filter : {allCpus, cpuPicker->findData(2)}) {
        cpuPicker->setCurrentIndex(filter);
        require(tipAt(2).contains(QStringLiteral("long_leaf")), "wide text leaf disappeared behind earlier short endings");
        overlay->trigger();
        waitFor([&] { return tipAt(2).contains(QStringLiteral("leaf_wrapper")); },
                "the overlapping leaf's visible tail did not discover its inline location");
        require(tipAt(3).contains(QStringLiteral("long_leaf")), "inline projection hid the recorded leaf's visible tail");
        overlay->trigger();
    }
    cpuPicker->setCurrentIndex(allCpus);
    QToolTip::hideText();
    qInfo("PASS clipped overlapping text leaves in recorded and Inline lanes with All CPUs and CPU 2");

    window.markEntry(ssize_t{0}, DualMarkerState::A);
    window.markEntry(store->size() - 2, DualMarkerState::B);
    ksmodel_set_bining(overlapHisto, overlapHisto->n_bins, middle - 1000, middle + 1000);
    graph->model()->update();
    window.showTraceDetailsTab(viewer);
    window.activateWindow();
    graph->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return graph->hasFocus(); }, "could not focus Timeline for interval marker shortcuts");
    const auto pointAt = [&](int lane) {
        graph->grabFramebuffer();
        const auto bounds = graph->taskExtensionRect();
        return QPoint(bounds.left() + int(ksmodel_time_to_bin(overlapHisto, middle)),
                      bounds.top() + lane * laneHeight + laneHeight / 2);
    };
    const auto openIntervalMenu = [&](int lane) {
        const auto point = pointAt(lane);
        QContextMenuEvent event(QContextMenuEvent::Mouse, point, graph->mapToGlobal(point));
        QApplication::sendEvent(graph, &event);
        auto *menu = graph->findChild<QMenu *>(QStringLiteral("funcgraph-timeline-slice-menu"));
        require(menu && menu->isVisible(), "cannot open text slice menu");
        return menu;
    };
    const auto menuAction = [](QMenu *menu, const QString &label) {
        for (auto *action : menu->actions())
            if (action->text() == label)
                return action;
        qFatal("text slice menu is missing %s", qPrintable(label));
    };
    const auto markerLabel = QStringLiteral("Set A/B to this interval\tR");
    auto *menu = openIntervalMenu(2);
    auto *markerAction = menuAction(menu, markerLabel);
    require(!markerAction->isEnabled() && markerAction->toolTip().contains(QStringLiteral("recorded event")) &&
            menuAction(menu, QStringLiteral("Fit this interval"))->isEnabled() &&
            menuAction(menu, QStringLiteral("Analyze this interval"))->isEnabled(),
            "text leaf offered A/B without a return event or lost its displayed interval actions");
    menu->hide();
    const auto leafPoint = pointAt(2);
    for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent event(type, leafPoint, Qt::LeftButton,
                          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(graph, &event);
    }
    waitFor([&] { return viewer->originalSelectedRow() == 1 && graph->hasFocus(); },
            "clicking the visible tail did not select the original text leaf event");
    const auto markerBounds = std::make_pair(overlapHisto->min, overlapHisto->max);
    QKeyEvent markLeaf(QEvent::KeyPress, Qt::Key_R, Qt::NoModifier);
    QApplication::sendEvent(graph, &markLeaf);
    require(markLeaf.isAccepted() && window.statusBar()->currentMessage().contains(QStringLiteral("one recorded event")) &&
            window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == store->size() - 2,
            "the text leaf marker shortcut replaced existing A/B or did not explain why it could not mark a pair");
    menu = openIntervalMenu(1);
    markerAction = menuAction(menu, markerLabel);
    require(markerAction->isEnabled(), "paired text call lost the interval marker action");
    menu->hide();
    markerAction->trigger();
    require(window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == store->size() - 1 &&
            viewer->originalSelectedRow() == 1 && markerBounds == std::make_pair(overlapHisto->min, overlapHisto->max),
            "marking a paired text call changed selection or zoom or lost a recorded endpoint");
    qInfo("PASS text interval markers preserve A/B for a leaf and mark both real events for a paired call");

    const auto tail = sample(directory, "leaf beyond final event.txt",
        "  44.000000 | 2) worker-8 | ...1. | 40.000 us |  longest_tail();\n"
        "  44.000004 | 2) worker-8 | ...1. | 15.000 us |  medium_tail();\n"
        "  44.000010 | 2) worker-8 | ...1. |  1.000 us |  final_event();\n");
    constexpr int64_t firstTail = 44000000000, lastRecorded = firstTail + 10000, tailEnd = firstTail + 40000;
    constexpr ssize_t lastTailRow = 2;
    window.loadDataFile(tail);
    auto *tailHisto = graph->model()->histo();
    require(store->size() == 3 && store->rows()[lastTailRow]->ts == lastRecorded && tailHisto->max == tailEnd,
            "full text overview clipped the longest leaf at the last recorded event or invented a row");
    expandTask(window, 0, 8);
    window.traceMarkers()->reset();
    window.showTraceDetailsTab(viewer);
    window.selectTraceRow(0);
    const auto zoomToTail = [&](int64_t start) {
        require(graph->zoomToTimeRange(firstTail + start, firstTail + start + 4000) &&
                tailHisto->min > lastRecorded && tailHisto->max <= tailEnd && tailHisto->tot_count == 0,
                "fit could not enter the leaf tail without inventing events");
    };
    zoomToTail(16000);
    auto *tailTree = openTree(window);
    auto *treeScope = window.findChild<QComboBox *>(QStringLiteral("funcgraph-call-tree-scope"));
    require(tailTree && treeScope, "missing Call Tree scope controls");
    const auto treeCalls = [&](std::initializer_list<const char *> names) {
        if (!tailTree->isEnabled() || tailTree->topLevelItemCount() != int(names.size()))
            return false;
        int row = 0;
        for (const auto *name : names)
            if (tailTree->topLevelItem(row++)->text(0) != QLatin1String(name))
                return false;
        return true;
    };
    for (const auto *scope : {"Selected task", "Selected CPU", "All tasks"}) {
        treeScope->setCurrentText(QLatin1String(scope));
        waitFor([&] { return treeCalls({"longest_tail", "medium_tail"}); },
                "Call Tree missed folded leaves whose tails are the only calls in view");
        zoomToTail(24000);
        waitFor([&] { return treeCalls({"longest_tail"}); },
                "Call Tree kept a leaf after a pan with the same empty event range");
        zoomToTail(16000);
        waitFor([&] { return treeCalls({"longest_tail", "medium_tail"}); },
                "Call Tree did not restore a leaf when panning back into its tail");
    }
    const auto *firstLeaf = tailTree->topLevelItem(0);
    require(firstLeaf && firstLeaf->data(0, Qt::UserRole).toLongLong() == 0 &&
            !firstLeaf->data(0, Qt::UserRole + 1).isValid(), "Call Tree invented a return row for a visible text tail");
    window.showTraceDetailsTab(viewer);
    qInfo("PASS Call Tree tracks folded text tails through empty viewports in task, CPU and all-task scopes");
    const auto tailView = std::make_pair(tailHisto->min, tailHisto->max);
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *findQuery = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *findScope = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-scope"));
    auto *findStatus = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-find-status"));
    auto *findNext = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-next"));
    auto *findClose = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-close"));
    require(find && findQuery && findScope && findStatus && findNext && findClose, "missing Timeline Find controls");
    find->trigger();
    findScope->setCurrentText(QStringLiteral("In view"));
    findQuery->setText(QStringLiteral("=longest_tail"));
    waitFor([&] { return findStatus->text() == QStringLiteral("1 matching call"); },
            "Find In view missed a text leaf with only its measured tail in view");
    findQuery->setText(QStringLiteral("=final_event"));
    waitFor([&] { return findStatus->text() == QStringLiteral("No matching calls in current filters"); },
            "Find In view included a leaf ending before the viewport");
    window.markEntry(lastTailRow, DualMarkerState::A);
    window.markEntry(lastTailRow, DualMarkerState::B);
    findScope->setCurrentText(QStringLiteral("Between A/B"));
    findQuery->setText(QStringLiteral("=longest_tail"));
    waitFor([&] { return findStatus->text() == QStringLiteral("1 matching call"); },
            "Find Between A/B missed a text leaf overlapping the marker time");
    ssize_t revealed = -1;
    const auto connection = QObject::connect(&window, &KsMainWindow::traceRowRevealed, &window,
        [&](size_t row) { revealed = row; });
    findNext->trigger();
    QObject::disconnect(connection);
    require(revealed == 0 && store->size() == 3 && window.traceMarkers()->markerAPos() == lastTailRow &&
            window.traceMarkers()->markerBPos() == lastTailRow, "Find did not inspect the single real leaf row without changing A/B");
    findClose->trigger();
    zoomToTail(16000);
    openTree(window);
    waitFor([&] { return treeCalls({"longest_tail", "medium_tail", "final_event"}); },
            "Call Tree did not use the zero-width A/B range instead of the tail viewport");
    require(tailView == std::make_pair(tailHisto->min, tailHisto->max) && window.traceMarkers()->markerAPos() == lastTailRow &&
            window.traceMarkers()->markerBPos() == lastTailRow, "opening the text Call Tree changed the viewport or A/B");
    window.showTraceDetailsTab(viewer);
    qInfo("PASS Timeline Find includes text leaf tails in the viewport and A/B range without inventing events");
    graph->model()->shiftForward(tailHisto->n_bins);
    require(tailHisto->min > tailView.first && tailHisto->max > tailView.second && tailHisto->max <= tailEnd &&
            tailHisto->tot_count == 0, "panning stopped at the last real row instead of the displayed call end");
    graph->model()->quickZoomOut();
    require(tailHisto->min == firstTail && tailHisto->max == tailEnd && tailHisto->tot_count == 3,
            "full zoom-out did not preserve the separate text timeline extent");
    for (auto *action : window.findChildren<QAction *>()) {
        if (action->text() == QStringLiteral("FuncGraph Range Analysis")) {
            action->trigger();
            break;
        }
    }
    auto *analysisMetric = window.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-metric"));
    auto *analysisScope = window.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-scope"));
    auto *analysisRun = window.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-run"));
    require(counts && analysisMetric && analysisScope && analysisRun, "missing tail analysis controls");
    analysisMetric->setCurrentText(QStringLiteral("Function calls"));
    analysisScope->setCurrentText(QStringLiteral("Whole task"));
    analysisRun->click();
    waitFor([&] {
        for (int row = 0; row < counts->rowCount(); ++row)
            if (const auto *name = counts->item(row, 0); name && name->text() == QStringLiteral("longest_tail"))
                if (const auto *total = counts->item(row, 2))
                    return total->data(Qt::UserRole).toLongLong() == 40000;
        return false;
    }, "Whole task analysis clipped the longest printed call duration");
    auto *mutableStore = window.findChild<KsDataStore *>();
    require(mutableStore == store, "could not find the active data store for offset test");
    constexpr int64_t offset = 1000000;
    mutableStore->setClockOffset(0, offset);
    graph->model()->quickZoomOut();
    require(store->size() == 3 && store->rows()[lastTailRow]->ts == lastRecorded + offset &&
            tailHisto->min == firstTail + offset && tailHisto->max == tailEnd + offset,
            "text leaf extent did not follow its stream's clock offset");
    qInfo("PASS text leaf tails extend fit, pan, Home and analysis without creating an event; clock offset follows the stream");

    QByteArray denseTail =
        "  45.000000 | 2) worker-177 | ...1. | 20000.000 us |  far_on_cpu();\n"
        "  45.000001 | 3) other-178  | ...1. | 16000.000 us |  far_other_cpu();\n"
        "  45.000002 | 2) worker-177 | ...1. |   100.000 us |  already_ended();\n";
    for (int usec = 1000; usec < 6000; ++usec)
        denseTail += "  45." + QByteArray::number(usec).rightJustified(6, '0') +
                     " | 2) worker-177 | ...1. | |  /* unrelated event */\n";
    const auto denseTailFile = sample(directory, "text leaf before scan window.txt", denseTail);
    window.loadDataFile(denseTailFile);
    require(store->size() == 5003, "dense tail fixture did not load all original rows");
    window.traceMarkers()->reset();
    window.showTraceDetailsTab(viewer);
    window.selectTraceRow(store->size() - 1);
    constexpr int64_t denseTailStart = 45000000000;
    const auto denseTailView = [&](int64_t start, int64_t clockOffset = 0) {
        const auto left = denseTailStart + start + clockOffset;
        require(graph->zoomToTimeRange(left, left + 1000000) &&
                graph->model()->histo()->tot_count == 0, "dense tail viewport should contain no events");
    };
    denseTailView(12000000);
    openTree(window);
    treeScope->setCurrentText(QStringLiteral("All tasks"));
    waitFor([&] { return treeCalls({"far_on_cpu", "far_other_cpu"}); },
            "all-task Call Tree missed folded leaves starting before the context scan");
    treeScope->setCurrentText(QStringLiteral("Selected CPU"));
    waitFor([&] { return treeCalls({"far_on_cpu"}); }, "CPU Call Tree lost or misfiltered a far folded leaf");
    treeScope->setCurrentText(QStringLiteral("Selected task"));
    waitFor([&] { return treeCalls({"far_on_cpu"}); }, "unindexed task Call Tree missed a far folded leaf");
    treeScope->setCurrentText(QStringLiteral("All tasks"));
    denseTailView(17000000);
    waitFor([&] { return treeCalls({"far_on_cpu"}); }, "Call Tree retained a far leaf that ended before the view");
    const auto *farLeaf = tailTree->topLevelItem(0);
    require(farLeaf->data(0, Qt::UserRole).toLongLong() == 0 && !farLeaf->data(0, Qt::UserRole + 1).isValid() &&
            store->size() == 5003, "far leaf did not keep its original entry row or invented a return row");
    constexpr int64_t denseClockOffset = 50000000;
    mutableStore->setClockOffset(0, denseClockOffset);
    denseTailView(12000000, denseClockOffset);
    waitFor([&] { return treeCalls({"far_on_cpu", "far_other_cpu"}); },
            "far-leaf block index did not follow the calibrated clock");
    qInfo("PASS unindexed Call Tree includes far folded text tails without widening the context scan");

    constexpr int pagedLeaves = 10005;
    QByteArray pagedTail;
    for (int usec = 0; usec < pagedLeaves; ++usec)
        pagedTail += "  46." + QByteArray::number(usec).rightJustified(6, '0') +
                     " | 2) worker-179 | ...1. | 30000.000 us |  paged_tail();\n";
    window.loadDataFile(sample(directory, "paged text tails.txt", pagedTail));
    window.traceMarkers()->reset();
    require(store->size() == pagedLeaves && graph->zoomToTimeRange(46020000000, 46021000000) &&
            graph->model()->histo()->tot_count == 0, "paging fixture needs a range after the last event");
    const auto *pagedHisto = graph->model()->histo();
    const auto pagedRange = std::make_pair(pagedHisto->min, pagedHisto->max);
    const auto originalRow = viewer->originalSelectedRow();
    openTree(window);
    treeScope->setCurrentText(QStringLiteral("All tasks"));
    auto *earlier = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-tree-earlier"));
    auto *later = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-tree-later"));
    auto *page = window.findChild<QLabel *>(QStringLiteral("funcgraph-call-tree-page"));
    require(earlier && later && page, "missing Call Tree page controls");
    const auto verifyTailPage = [&](int first, int count, const QString &label, bool hasEarlier, bool hasLater,
                                    const kshark_entry *selectedEvent = nullptr) {
        waitFor([&] {
            return tailTree->isEnabled() && tailTree->topLevelItemCount() == count && page->text() == label &&
                tailTree->topLevelItem(0)->data(0, Qt::UserRole).toLongLong() == first;
        }, "Call Tree page skipped or duplicated folded text leaves");
        for (int index = 0; index < count; ++index) {
            const auto *item = tailTree->topLevelItem(index);
            require(item->data(0, Qt::UserRole).toLongLong() == first + index &&
                    !item->data(0, Qt::UserRole + 1).isValid(), "paging lost a leaf identity or invented a return event");
        }
        require(earlier->isEnabled() == hasEarlier && later->isEnabled() == hasLater &&
                std::make_pair(pagedHisto->min, pagedHisto->max) == pagedRange &&
                viewer->originalSelectedRow() == (selectedEvent ? store->rowOf(selectedEvent) : originalRow) &&
                window.traceMarkers()->markerAPos() < 0 && window.traceMarkers()->markerBPos() < 0,
                "paging changed the viewport, selection, or marker state, or offered the wrong continuation");
    };
    verifyTailPage(0, 5000, QStringLiteral("Page 1"), false, true);
    require(page->toolTip().contains(QStringLiteral("event #5000)")), "pager hid the first omitted text entry");
    later->click();
    verifyTailPage(5000, 5000, QStringLiteral("Page 2"), true, true);
    later->click();
    verifyTailPage(10000, 5, QStringLiteral("Page 3 (end)"), true, false);
    earlier->click();
    verifyTailPage(5000, 5000, QStringLiteral("Page 2"), true, true);
    earlier->click();
    verifyTailPage(0, 5000, QStringLiteral("Page 1"), false, true);
    qInfo("PASS Call Tree pages through all folded leaves in an event-free viewport, without skips or duplicates");

    auto *pageScroll = tailTree->verticalScrollBar();
    const auto topPageEvent = [&]() -> const kshark_entry * {
        const auto *item = tailTree->itemAt(QPoint(4, 1));
        const auto row = item ? item->data(0, Qt::UserRole).toLongLong() : -1;
        return row >= 0 && row < store->size() ? store->rows()[row] : nullptr;
    };
    const auto *pageFirst = store->rows()[0];
    const auto *pageSecond = store->rows()[5000];
    const auto *pageThird = store->rows()[10000];
    pageScroll->setValue(25);
    const auto *firstPageTop = topPageEvent();
    later->click();
    verifyTailPage(5000, 5000, QStringLiteral("Page 2"), true, true);
    pageScroll->setValue(45);
    const auto *secondPageTop = topPageEvent();
    require(firstPageTop && secondPageTop && firstPageTop != pageFirst && secondPageTop != pageSecond,
            "both Call Tree pages must be scrolled away from their first entry");
    const auto pagePeer = sample(directory, "paged tree clock peer.txt",
        "  45.000000 | 0) peer-179 | ...1. | 1.000 us |  page_peer();\n");
    window.appendDataFile(pagePeer);
    require(store->rowOf(pageSecond) != 5000, "appending a stream did not relocate the second page's first event");
    mutableStore->setClockOffset(1, 3000000000);
    mutableStore->setClockOffset(1, 0);
    verifyTailPage(store->rowOf(pageSecond), 5000, QStringLiteral("Page 2"), true, true);
    require(topPageEvent() == secondPageTop, "reordering kept the second page but lost its scrolled reading position");
    earlier->click();
    verifyTailPage(store->rowOf(pageFirst), 5000, QStringLiteral("Page 1"), false, true);
    require(topPageEvent() == firstPageTop, "Earlier did not restore the first page's saved reading position after reordering");
    later->click();
    verifyTailPage(store->rowOf(pageSecond), 5000, QStringLiteral("Page 2"), true, true);
    require(topPageEvent() == secondPageTop, "Later did not restore the second page's saved reading position after reordering");
    later->click();
    require(!later->isEnabled() && page->text() == QStringLiteral("Page 2"),
            "the clock offset must arrive after requesting, but before showing, the third page");
    mutableStore->setClockOffset(1, 3000000000);
    verifyTailPage(store->rowOf(pageThird), 5, QStringLiteral("Page 3 (end)"), true, false);
    earlier->click();
    verifyTailPage(store->rowOf(pageSecond), 5000, QStringLiteral("Page 2"), true, true);
    require(topPageEvent() == secondPageTop, "reordering while paging lost the previous page's reading position");
    qInfo("PASS Call Tree keeps the later page, exact continuation and both scroll anchors across append and clock offsets");

    auto *returnPagedCall = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-tree-return-selection"));
    require(returnPagedCall, "missing Call Tree page return button");
    const auto canReturnToPagedCall = [&] {
        return returnPagedCall->isVisible() && returnPagedCall->text() == QStringLiteral("Return to selected call");
    };
    const auto *selectedPagedCall = store->rows()[store->rowOf(pageSecond) + 700];
    const auto treeSelectedEvent = [&](const kshark_entry *event) {
        const auto *item = tailTree->currentItem();
        return item && item->isSelected() && item->data(0, Qt::UserRole).toLongLong() == store->rowOf(event);
    };
    window.selectTraceRow(store->rowOf(selectedPagedCall));
    waitFor([&] { return treeSelectedEvent(selectedPagedCall); }, "could not select the original call on Page 2");
    pageScroll->setValue(45);
    earlier->click();
    verifyTailPage(store->rowOf(pageFirst), 5000, QStringLiteral("Page 1"), false, true, selectedPagedCall);
    waitFor(canReturnToPagedCall, "could not establish a return to the selected call on Page 2");
    const auto selectedBeforeOffset = store->rowOf(selectedPagedCall);
    mutableStore->setClockOffset(1, 0);
    require(store->rowOf(selectedPagedCall) != selectedBeforeOffset, "clock offset did not move the saved selected call");
    window.appendDataFile(pagePeer);
    verifyTailPage(store->rowOf(pageFirst), 5000, QStringLiteral("Page 1"), false, true, selectedPagedCall);
    waitFor(canReturnToPagedCall, "clock offset or append removed Return to selected call");
    returnPagedCall->click();
    require(!later->isEnabled() && page->text() == QStringLiteral("Page 1"), "the call return must still be waiting for Page 2");
    mutableStore->setClockOffset(1, 3000000000);
    verifyTailPage(store->rowOf(pageSecond), 5000, QStringLiteral("Page 2"), true, true, selectedPagedCall);
    require(treeSelectedEvent(selectedPagedCall) && tailTree->visualItemRect(tailTree->currentItem()).intersects(tailTree->viewport()->rect()),
            "return during reordering did not reveal the original selected call on its page");
    qInfo("PASS Call Tree selected-call return survives append and clock offsets before and during the return");

    earlier->click();
    verifyTailPage(store->rowOf(pageFirst), 5000, QStringLiteral("Page 1"), false, true, selectedPagedCall);
    waitFor(canReturnToPagedCall, "could not establish a page return before changing the selection");
    mutableStore->setClockOffset(1, 0);
    require(tailTree->topLevelItemCount() == 0, "the latest selection must arrive before Call Tree finishes rebuilding");
    window.selectTraceRow(store->rowOf(pageFirst));
    mutableStore->setClockOffset(1, 3000000000);
    verifyTailPage(store->rowOf(pageFirst), 5000, QStringLiteral("Page 1"), false, true, pageFirst);
    waitFor([&] { return treeSelectedEvent(pageFirst) && !canReturnToPagedCall(); },
            "reordering kept the old selected-call return instead of following the latest selected event");
    qInfo("PASS changing the selection during rebuild drops the previous Call Tree page return");

    const auto contextTail = sample(directory, "event inside text leaf.txt",
        "  47.000000 | 2) worker-180 | ...1. |           |  enclosing_parent() {\n"
        "  47.000001 | 2) worker-180 | ...1. | 20.000 us |    enclosing_leaf();\n"
        "  47.000003 | 2) worker-180 | ...1. |  2.000 us |    expired_leaf();\n"
        "  47.000009 | 2) worker-180 | ...1. |           |    /* sched_wakeup: comm=peer pid=181 */\n"
        "  47.000010 | 3) worker-180 | ...1. |           |    /* sched_wakeup: comm=peer pid=182 */\n"
        "  47.000021 | 2) worker-180 | ...1. |           |    /* sched_wakeup: comm=peer pid=183 */\n"
        "  47.000031 | 2) worker-180 | ...1. | 31.000 us |  } /* enclosing_parent */\n");
    window.loadDataFile(contextTail);
    require(store->size() == 7, "missing folded context test events");
    expandTask(window, 0, 180);
    openTree(window);
    treeScope->setCurrentText(QStringLiteral("Selected task"));
    auto *contextTitle = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    require(contextTitle, "missing context inspection title");
    const auto contextBounds = std::make_pair(graph->model()->histo()->min, graph->model()->histo()->max);
    for (const auto &test : {std::make_pair(3, "enclosing_leaf"), std::make_pair(4, "enclosing_parent"),
                             std::make_pair(5, "enclosing_parent")}) {
        openTree(window);
        window.selectTraceRow(test.first);
        waitFor([&] {
            const auto *item = tailTree->currentItem();
            return item && tailTree->isEnabled() && item->text(0) == QLatin1String(test.second);
        }, "Call Tree did not highlight the innermost call enclosing the text event");
        window.showTraceDetailsTab(viewer);
        viewer->showAllEventTimes();
        QMenu eventMenu;
        viewer->prepareEventContextMenu(&eventMenu, test.first);
        auto *inspectContext = eventMenu.findChild<QAction *>(QStringLiteral("funcgraph-inspect-context"));
        require(inspectContext && inspectContext->isEnabled(), "text event lacks its enclosing-call action");
        inspectContext->trigger();
        waitFor([&] { return contextTitle->isVisible() && contextTitle->text() == QLatin1String(test.second); },
                "Events inspected a different text call than Call Tree");
        require(viewer->originalSelectedRow() == test.first &&
                std::make_pair(graph->model()->histo()->min, graph->model()->histo()->max) == contextBounds,
                "text context inspection lost the original scheduling event or moved the viewport");
    }
    qInfo("PASS text enclosing-call inspection uses a same-CPU leaf tail but excludes its estimated end");

    const auto leafOnlyContext = sample(directory, "context without text return rows.txt",
        "  48.000000 | 2) worker-184 | ...1. | 10.000 us |  only_leaf();\n"
        "  48.000005 | 2) worker-184 | ...1. |           |  /* inside leaf */\n"
        "  48.000010 | 2) worker-184 | ...1. |           |  /* at estimated end */\n");
    for (const bool intoTree : {false, true}) {
        window.loadDataFile(leafOnlyContext);
        require(store->size() == 3 && kshark_find_event_id(context->stream[0], "funcgraph_exit") < 0,
                "leaf-only context fixture must not have a return event type");
        window.showTraceDetailsTab(viewer);
        viewer->showAllEventTimes();
        viewer->revealRow(1);
        QApplication::processEvents();
        const auto *contextHisto = graph->model()->histo();
        const auto bounds = std::make_pair(contextHisto->min, contextHisto->max);
        QMenu menu;
        viewer->prepareEventContextMenu(&menu, 1);
        auto *find = menu.findChild<QAction *>(intoTree ? QStringLiteral("funcgraph-show-context-in-call-tree") :
            QStringLiteral("funcgraph-inspect-context"));
        require(find && find->isEnabled() && find->text().startsWith(QStringLiteral("Find enclosing call")),
                "an unindexed leaf-only text stream did not offer to find the enclosing call");
        find->trigger();
        waitFor([&] {
            if (!intoTree)
                return contextTitle->isVisible() && contextTitle->text() == QStringLiteral("only_leaf");
            const auto *item = tailTree->currentItem();
            return tailTree->isVisible() && item && item->text(0) == QStringLiteral("only_leaf") &&
                item->data(0, Qt::UserRole).toLongLong() == 0 && !item->data(0, Qt::UserRole + 1).isValid();
        }, "the Events action did not locate the only recorded leaf");
        require(viewer->originalSelectedRow() == 1 && bounds == std::make_pair(contextHisto->min, contextHisto->max),
                "leaf-only context navigation changed the original event or viewport");
        window.showTraceDetailsTab(viewer);
        QMenu endMenu;
        viewer->prepareEventContextMenu(&endMenu, 2);
        require(!endMenu.findChild<QAction *>(QStringLiteral("funcgraph-inspect-context")),
                "the leaf-only context included an event at the estimated end");
    }
    qInfo("PASS Events opens a leaf-only text context in Selection Details or Call Tree without a recorded return");

#ifdef KS_HAS_EVENT_FIELDS_RETURN
    for (const bool fromFields : {false, true}) {
        window.loadDataFile(contextTail);
        window.showTraceDetailsTab(viewer);
        viewer->showAllEventTimes();
        constexpr ssize_t eventRow = 3, topRow = 2;
        const auto *event = store->rows()[eventRow];
        const auto *top = store->rows()[topRow];
        const auto *marker = store->rows()[1];
        const auto *parent = store->rows()[0];
        auto *table = viewer->eventTable();
        auto *back = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
        auto *clock = window.findChild<KsDataStore *>();
        require(back && clock == store, "missing details return or clock controls");
        const int tableMaxHeight = table->maximumHeight();
        table->setMaximumHeight(table->horizontalHeader()->height() + 3 * table->verticalHeader()->defaultSectionSize());
        QApplication::processEvents();
        window.markEntry(marker, DualMarkerState::A);
        viewer->restoreReadingPosition(eventRow, topRow, 0);
        require(viewer->readingPosition().top == top, "could not establish a scrolled Events return position");
        QPointer<QDialog> reader;
        QMenu actions;
        if (fromFields) {
            emit table->doubleClicked(table->currentIndex());
            reader = viewer->findChild<QDialog *>(QStringLiteral("trace-event-fields-dialog"));
            require(reader && reader->isVisible(), "could not open the originating Event Fields window");
            auto *find = reader->findChild<QToolButton *>(QStringLiteral("trace-event-fields-find"));
            auto *query = reader->findChild<QLineEdit *>(QStringLiteral("trace-event-info-query"));
            require(find && query, "missing original Event Fields search controls");
            find->click();
            query->setText(QStringLiteral("peer"));
            viewer->prepareEventFieldsInspectionMenu(&actions, eventRow, reader);
        } else {
            viewer->prepareEventContextMenu(&actions, eventRow);
        }
        const auto savedFields = viewer->eventFieldsReading(reader);
        auto *inspect = actions.findChild<QAction *>(QStringLiteral("funcgraph-inspect-context"));
        require(inspect && inspect->isEnabled(), "missing enclosing-call action before reorder");
        inspect->trigger();
        const auto backLabel = fromFields ? QStringLiteral("Back to event fields") : QStringLiteral("Back to Events");
        waitFor([&] { return contextTitle->isVisible() && contextTitle->text() == QStringLiteral("enclosing_leaf") &&
                             back->isVisible() && back->accessibleName() == backLabel; },
                "the inspected call did not offer to return to its original event");
        tabs->setCurrentWidget(timing);
        require(timing->isVisible() && timing->toPlainText().contains(QStringLiteral("47.000001000")),
                "could not open Context & Timing before reordering");
        window.appendDataFile(contextTail);
        waitFor([&] { return timing->isVisible() && contextTitle->text() == QStringLiteral("enclosing_leaf") &&
                             timing->toPlainText().contains(QStringLiteral("47.000001000")); },
                "append did not restore the original folded call and its timing tab");
        require(back->isVisible() && back->accessibleName() == backLabel, "append discarded the return to the original event");
        clock->setClockOffset(0, 500000000);
        clock->setClockOffset(0, 1000000000);
        waitFor([&] { return timing->isVisible() && contextTitle->text() == QStringLiteral("enclosing_leaf") &&
                             timing->toPlainText().contains(QStringLiteral("48.000001000")) &&
                             timing->toHtml().contains(QStringLiteral("href=\"trace-call:%1\"").arg(store->rowOf(parent))); },
                "clock changes lost the folded call, timing tab or relocated parent link");
        require(viewer->originalSelectedRow() == store->rowOf(event) && window.traceMarkers()->markerAPos() == store->rowOf(marker),
                "restoring the folded call after reordering changed the original Events selection or marker");
        require(back->isVisible() && back->accessibleName() == backLabel && store->rowOf(event) != eventRow,
                "clock offset discarded the return or did not reorder the original event");
        viewer->restoreReadingPosition(0, 0, 0);
        const auto *histogram = graph->model()->histo();
        const auto timeline = std::make_pair(histogram->min, histogram->max);
        back->click();
        require(viewer->isVisible() && viewer->selectedRow() == store->rowOf(event) &&
                viewer->readingPosition().top == top && !back->isVisible() &&
                window.traceMarkers()->markerAPos() == store->rowOf(marker) && std::make_pair(histogram->min, histogram->max) == timeline,
                "returning after reorder lost the original Events row, scroll position, marker or viewport");
        if (fromFields) {
            auto *restored = QApplication::activeModalWidget();
            auto *heading = restored ? restored->findChild<QLabel *>(QStringLiteral("trace-event-fields-title")) : nullptr;
            auto *summary = restored ? restored->findChild<QLabel *>(QStringLiteral("trace-event-fields-metadata")) : nullptr;
            const auto reading = viewer->eventFieldsReading(qobject_cast<QDialog *>(restored));
            require(heading && summary && reading && savedFields && heading->text() == QStringLiteral("Event #%1").arg(store->rowOf(event)) &&
                    summary->text().contains(QStringLiteral("Timestamp: 48000009000 ns")) && reading->infoQuery == savedFields->infoQuery &&
                    reading->infoFindOpen && reading->anchor == savedFields->anchor && reading->position == savedFields->position,
                    "Back to event fields did not restore the relocated event and its find selection");
            restored->close();
        }
        table->setMaximumHeight(tableMaxHeight);
        QMenu reloadActions;
        viewer->prepareEventContextMenu(&reloadActions, store->rowOf(event));
        auto *inspectBeforeReload = reloadActions.findChild<QAction *>(QStringLiteral("funcgraph-inspect-context"));
        require(inspectBeforeReload && inspectBeforeReload->isEnabled(), "could not open a return path before replacing rows");
        inspectBeforeReload->trigger();
        waitFor([&] { return back->isVisible() && back->accessibleName() == QStringLiteral("Back to Events"); },
                "the row replacement check did not establish a return path");
        if (fromFields)
            clock->reload();
        else
            window.loadDataFile(leafOnlyContext);
        require(!back->isVisible(), "replacing the rows left a stale Events return path");
    }
    qInfo("PASS Details return after reorder: original Events selection, scroll and Event Fields; replacement clears the path");
#endif

    const QByteArray wakeContextRows =
        "  49.000000 | 2) sleeper-190 | ...1. |         |  /* sched_switch: prev_comm=sleeper prev_pid=190 prev_prio=120 prev_state=S ==> next_comm=waker next_pid=191 next_prio=120 */\n"
        "  49.000001 | 2) waker-191   | ...1. | 8.000 us |  wake_source();\n"
        "  49.000003 | 2) waker-191   | ...1. |         |  /* sched_waking: comm=sleeper pid=190 prio=120 target_cpu=002 */\n"
        "  49.000004 | 2) waker-191   | ...1. |         |  /* sched_wakeup: comm=sleeper pid=190 prio=120 target_cpu=002 */\n"
        "  49.000009 | 2) waker-191   | ...1. |         |  /* sched_switch: prev_comm=waker prev_pid=191 prev_prio=120 prev_state=R ==> next_comm=sleeper next_pid=190 next_prio=120 */\n";
    const auto wakeContext = sample(directory, "enclosing call on a wake event.txt", wakeContextRows);
    for (const bool intoTree : {false, true}) {
        window.loadDataFile(wakeContext);
        const ssize_t row = intoTree ? 3 : 2;
        require(store->size() == 5 && store->rows()[row]->pid == 191, "missing original wake event or waker PID");
        window.showTraceDetailsTab(viewer);
        viewer->showAllEventTimes();
        viewer->revealRow(row);
        QMenu menu;
        viewer->prepareEventContextMenu(&menu, row);
        auto *find = menu.findChild<QAction *>(intoTree ? QStringLiteral("funcgraph-show-context-in-call-tree") :
            QStringLiteral("funcgraph-inspect-context"));
        require(find && find->isEnabled() && find->text().startsWith(QStringLiteral("Find enclosing call")),
                "an unindexed wake event did not offer to find its enclosing call");
        const auto bounds = std::make_pair(graph->model()->histo()->min, graph->model()->histo()->max);
        find->trigger();
        waitFor([&] {
            if (!intoTree)
                return contextTitle->isVisible() && contextTitle->text() == QStringLiteral("wake_source");
            const auto *item = tailTree->currentItem();
            return tailTree->isVisible() && item && item->text(0) == QStringLiteral("wake_source") &&
                item->data(0, Qt::UserRole).toLongLong() == 1;
        }, "the wake event did not locate the waker's call");
        require(viewer->originalSelectedRow() == row && bounds == std::make_pair(graph->model()->histo()->min, graph->model()->histo()->max),
                "locating the wake call replaced the original event or moved the viewport");
    }
    auto *inspectSelected = window.findChild<QToolButton *>(QStringLiteral("funcgraph-inspect-selected-event"));
    const auto inspectWakee = [&](const QString &path, ssize_t wakeup = 3, bool filterToWakeup = false) {
        window.loadDataFile(path);
        window.showTraceDetailsTab(viewer);
        viewer->showAllEventTimes();
        if (filterToWakeup)
            viewer->filterToEventType(wakeup);
        viewer->revealRow(wakeup);
        require(inspectSelected && inspectSelected->isEnabled(), "wake event has no default Inspect button");
        inspectSelected->click();
        waitFor([&] { return waitDetails->isVisible() && badge->text() == QStringLiteral("Woken · runnable"); },
                "default Inspect no longer opens the wakee's wait");
    };
    inspectWakee(wakeContext);
    require(viewer->originalSelectedRow() == 3 && waitDetails->toPlainText().contains(QStringLiteral("PID 191")),
            "inspecting the wakee lost the original wake-up event or the waker identity");
    qInfo("PASS cold wake actions locate the waker's call and keep the default wakee wait");

    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(ssize_t(4), DualMarkerState::B);
    window.selectTraceRow(3);
    const auto *wakeHisto = graph->model()->histo();
    waitDetails->setMaximumHeight(2 * (waitDetails->fontMetrics().lineSpacing() + waitDetails->frameWidth()));
    QApplication::processEvents();
    require(viewer->originalSelectedRow() == 3, "expected the wake completion to be selected before following the link");
    const auto waitBounds = std::make_pair(wakeHisto->min, wakeHisto->max);
    const auto clickDetailsLink = [](QTextBrowser *pane, const QString &label, const QString &href) {
        require(pane->isVisible(), "expected a visible pane for the details link");
        auto *document = pane->document();
        for (auto block = document->begin(); block.isValid(); block = block.next()) {
            for (auto item = block.begin(); !item.atEnd(); ++item) {
                const auto fragment = item.fragment();
                if (fragment.charFormat().anchorHref() != href || fragment.text().trimmed() != label)
                    continue;
                QTextCursor cursor(document);
                for (int offset = 0; offset < fragment.length(); ++offset) {
                    cursor.setPosition(fragment.position() + offset);
                    pane->setTextCursor(cursor);
                    pane->ensureCursorVisible();
                    const auto start = pane->cursorRect(cursor).center();
                    cursor.movePosition(QTextCursor::NextCharacter);
                    const auto end = pane->cursorRect(cursor).center();
                    if (start.y() != end.y())
                        continue;
                    const auto point = (start + end) / 2;
                    if (!pane->viewport()->rect().contains(point) || pane->anchorAt(point) != href)
                        continue;
                    const int scroll = pane->verticalScrollBar()->value();
                    QTest::mouseClick(pane->viewport(), Qt::LeftButton, Qt::NoModifier, point);
                    return scroll;
                }
            }
        }
        qFatal("No hit-testable details link %s (%s)", qPrintable(label), qPrintable(href));
    };
    const auto clickWakeCall = [&](ssize_t request = 2) {
        return clickDetailsLink(waitDetails, QStringLiteral("Find enclosing call"), QStringLiteral("trace-wake-call:%1").arg(request));
    };
    const auto reading = clickWakeCall();
    require(reading > 0, "expected to follow the wake request from a scrolled summary");
    auto *backToWait = window.findChild<QToolButton *>(QStringLiteral("funcgraph-call-stack-back"));
    waitFor([&] { return contextTitle->text() == QStringLiteral("wake_source") && backToWait && backToWait->isVisible(); },
            "the wake request call did not offer a return to the wakee's wait");
    require(viewer->originalSelectedRow() == 2 && backToWait->accessibleName() == QStringLiteral("Back to wait"),
            "the wake request detour selected the wake completion instead of the request");
    window.activateWindow();
    backToWait->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return backToWait->hasFocus(); }, "could not focus Back to wait before returning across tasks");
    backToWait->click();
    waitFor([&] { return waitDetails->isVisible() && badge->text() == QStringLiteral("Woken · runnable") &&
                         waitDetails->verticalScrollBar()->value() == reading && waitDetails->hasFocus(); },
            "Back to wait did not restore the original phase, scroll and focus across tasks");
    require(viewer->originalSelectedRow() == 3 && backToWait->isHidden(), "Back to wait did not restore the original event");
    require(std::make_pair(wakeHisto->min, wakeHisto->max) == waitBounds, "Back to wait did not restore the original viewport");
    require(window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == 4,
            "Back to wait changed the markers");
    waitDetails->setMaximumHeight(QWIDGETSIZE_MAX);
    qInfo("PASS wait summary opens the waker call and returns to the wakee's original phase and reading position");

#ifdef KS_HAS_EVENT_ORIGIN_PRESERVATION
    inspectWakee(wakeContext, 3, true);
    auto *relatedWake = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-wait-details-events"));
    auto *waitTabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-wait-summary-tabs"));
    auto *eventsBack = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    auto *preview = viewer->findChild<QWidget *>(QStringLiteral("trace-filtered-event"));
    auto *previewTitle = viewer->findChild<QLabel *>(QStringLiteral("trace-filtered-event-title"));
    auto *previewFields = viewer->findChild<QLineEdit *>(QStringLiteral("trace-filtered-event-fields"));
    require(relatedWake && waitTabs && eventsBack && preview && previewTitle && previewFields &&
            eventsBack->accessibleName() == QStringLiteral("Back to Events"), "missing the exact Events origin or wake preview controls");
    if (waitTabs->indexOf(relatedWake) >= 0)
        waitTabs->setCurrentWidget(relatedWake);
    require(relatedWake->isVisible(), "could not open Related events for the filtered wake request");
    const auto filters = viewer->eventTypeFilters();
    require(filters.size() == 1 && filters.first().endsWith(QStringLiteral("sched_wakeup")), "expected only wake-up events to be visible");
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(ssize_t(4), DualMarkerState::B);
    const auto filteredBounds = std::make_pair(wakeHisto->min, wakeHisto->max);
    clickDetailsLink(relatedWake, QStringLiteral("Wake request"), QStringLiteral("trace-event:2"));
    waitFor([&] { return viewer->isVisible() && preview->isVisible() && viewer->originalSelectedRow() == 2 &&
                         previewTitle->text().contains(QStringLiteral("event type filter")) &&
                         previewFields->text().contains(QStringLiteral("sched_waking")); }, "Related events did not preview the exact filtered wake request");
    require(viewer->eventTypeFilters() == filters && eventsBack->accessibleName() == QStringLiteral("Back to Selection Details"),
            "previewing the hidden wake request removed the type filter or the details return");
    eventsBack->click();
    waitFor([&] { return relatedWake->isVisible() && badge->text() == QStringLiteral("Woken · runnable"); },
            "returning from the hidden request did not restore Related events and the original wait phase");
    require(eventsBack->isVisible() && eventsBack->accessibleName() == QStringLiteral("Back to Events"),
            "previewing the related wake request lost the original Events return");
    eventsBack->click();
    waitFor([&] { return viewer->isVisible() && viewer->originalSelectedRow() == 3 && !preview->isVisible(); },
            "Back to Events did not restore the original wake-up row after the filtered preview");
    require(viewer->eventTypeFilters() == filters && std::make_pair(wakeHisto->min, wakeHisto->max) == filteredBounds &&
            window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == 4,
            "the filtered wake request detour changed the event filter, timeline or markers");
    viewer->restoreLocalFilters(-1, {});
    qInfo("PASS Related events previews a filtered wake request and restores the exact wake-up row and filters");

    inspectWakee(wakeContext, 3, true);
    if (waitTabs->indexOf(relatedWake) >= 0)
        waitTabs->setCurrentWidget(relatedWake);
    const auto *switchOut = store->rows()[0];
    const auto *request = store->rows()[2];
    const auto *wakeup = store->rows()[3];
    const auto *switchIn = store->rows()[4];
    window.markEntry(switchOut, DualMarkerState::A);
    window.markEntry(switchIn, DualMarkerState::B);
    viewer->revealRow(store->rowOf(wakeup));
    require(viewer->originalSelectedRow() == store->rowOf(wakeup) && relatedWake->isVisible(),
            "could not separate Events selection from the markers before changing the clock");
    window.appendDataFile(wakeContext);
    waitFor([&] { return relatedWake->isVisible() && badge->text() == QStringLiteral("Woken · runnable") &&
                         relatedWake->toPlainText().contains(QStringLiteral("49.000003000")); },
            "append did not restore the original wait phase and Related events tab");
    window.findChild<KsDataStore *>()->setClockOffset(0, 1000000000);
    waitFor([&] { return relatedWake->isVisible() && badge->text() == QStringLiteral("Woken · runnable") &&
                         relatedWake->toPlainText().contains(QStringLiteral("50.000003000")); },
            "clock offset lost the original wait phase, Related events tab or relocated timestamp");
    require(viewer->originalSelectedRow() == store->rowOf(wakeup) && viewer->eventTypeFilters() == filters &&
            window.traceMarkers()->markerAPos() == store->rowOf(switchOut) && window.traceMarkers()->markerBPos() == store->rowOf(switchIn),
            "restoring the wait changed the original Events selection, type filter or markers");
    clickDetailsLink(relatedWake, QStringLiteral("Wake request"), QStringLiteral("trace-event:%1").arg(store->rowOf(request)));
    waitFor([&] { return preview->isVisible() && viewer->originalSelectedRow() == store->rowOf(request); },
            "the restored Related events link did not open the original stream's hidden wake request");
    viewer->restoreLocalFilters(-1, {});
    qInfo("PASS clock offset restores the original wait phase, Related events and exact wake request link");
#endif

    auto noEnclosingWake = wakeContextRows;
    noEnclosingWake.replace("8.000 us", "1.000 us");
    const auto noEnclosingFile = sample(directory, "wake outside caller's duration.txt", noEnclosingWake);
    inspectWakee(noEnclosingFile);
    clickWakeCall();
    waitFor([&] { return waitDetails->isVisible() && badge->text() == QStringLiteral("Woken · runnable") &&
                         window.statusBar()->currentMessage().contains(QStringLiteral("No complete recorded call encloses")); },
            "a wake request without an enclosing call did not return to the wait with an explanation");
    require(viewer->originalSelectedRow() == 3 && backToWait->isHidden(), "the failed lookup changed the original wake selection");

    auto unattributedWake = wakeContextRows;
    unattributedWake.replace("...1. |         |  /* sched_waking", "..h1. |         |  /* sched_waking");
    const auto unattributedFile = sample(directory, "unattributed IRQ wake.txt", unattributedWake);
    inspectWakee(unattributedFile, 3, true);
    require(waitDetails->toPlainText().contains(QStringLiteral("no task attributed")) &&
            waitDetails->document()->find(QStringLiteral("Find enclosing call")).isNull(),
            "an IRQ request was offered as an attributed task call");
#ifdef KS_HAS_EVENT_ORIGIN_PRESERVATION
    const auto irqFilters = viewer->eventTypeFilters();
    const auto irqBounds = std::make_pair(wakeHisto->min, wakeHisto->max);
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(ssize_t(4), DualMarkerState::B);
    window.activateWindow();
    waitFor([&] { return window.isActiveWindow(); }, "could not activate the workspace before opening the IRQ request");
    clickDetailsLink(waitDetails, QStringLiteral("Open in Events"), QStringLiteral("trace-event:2"));
    waitFor([&] { return viewer->isVisible() && preview->isVisible() && viewer->originalSelectedRow() == 2 &&
                         previewFields->text().contains(QStringLiteral("sched_waking")); },
            "the wait summary did not preview the original filtered IRQ request");
    require(viewer->eventTypeFilters() == irqFilters && eventsBack->accessibleName() == QStringLiteral("Back to Selection Details"),
            "opening the IRQ request changed filters or lost the wait summary return");
    eventsBack->click();
    waitFor([&] { return waitDetails->isVisible() && waitDetails->hasFocus() && badge->text() == QStringLiteral("Woken · runnable"); },
            "returning from the IRQ request did not restore the wait summary, focus and phase");
    require(eventsBack->isVisible() && eventsBack->accessibleName() == QStringLiteral("Back to Events"),
            "the wait summary lost its original Events return after opening the IRQ request");
    eventsBack->click();
    waitFor([&] { return viewer->isVisible() && viewer->originalSelectedRow() == 3 && !preview->isVisible(); },
            "Back to Events did not restore the wake-up row after the IRQ request preview");
    require(viewer->eventTypeFilters() == irqFilters && std::make_pair(wakeHisto->min, wakeHisto->max) == irqBounds &&
            window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == 4,
            "the IRQ request changed the filter, timeline or markers");
    viewer->restoreLocalFilters(-1, {});
    qInfo("PASS wait summary opens the exact filtered IRQ request without attributing it to the interrupted task");
#endif
    qInfo("PASS wait summary preserves the wakee when no call matches and never attributes an IRQ request to the interrupted task");

    auto *callTabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    auto *wakeRequests = window.findChild<QToolButton *>(QStringLiteral("funcgraph-selection-wake-requests"));
    require(callTabs && timing && wakeRequests, "missing wake request controls for the waker's call");
    const auto inspectWaker = [&](const QString &path) {
        window.loadDataFile(path);
        window.showTraceDetailsTab(viewer);
        viewer->showAllEventTimes();
        viewer->revealRow(1);
        QMenu menu;
        viewer->prepareEventContextMenu(&menu, 1);
        auto *inspect = menu.findChild<QAction *>(QStringLiteral("funcgraph-inspect-event"));
        require(inspect && inspect->isEnabled(), "text waker entry did not offer inspection");
        inspect->trigger();
        waitFor([&] { return contextTitle->isVisible() && contextTitle->text() == QStringLiteral("wake_source"); },
                "could not inspect the folded waker call");
    };
    for (const auto &path : {wakeContext, noEnclosingFile, unattributedFile}) {
        inspectWaker(path);
        require(wakeRequests->isVisible() == (path == wakeContext),
                "the wake requests button did not respect the leaf's duration or IRQ attribution");
        callTabs->setCurrentWidget(timing);
        waitFor([&] { return timing->isVisible() && timing->toPlainText().contains(QStringLiteral("Call context")); },
                "could not read the text waker's Context & Timing");
        const bool hasRequest = timing->toHtml().contains(QStringLiteral("trace-wake-wait:2"));
        require(hasRequest == (path == wakeContext), "waker links did not respect the leaf's duration or IRQ attribution");
    }
    qInfo("PASS folded text waker lists only the attributed wake request inside the call");

    const auto wakeLines = wakeContextRows.split('\n');
    QByteArray denseWakeRows = wakeLines[0] + '\n';
    denseWakeRows += QByteArray(wakeLines[1]).replace("8.000 us", "200.000 us") + '\n';
    const auto requestLine = [](int micros, bool irq, int target) {
        return QStringLiteral("  49.%1 | 2) waker-191   | %2 |         |  /* sched_waking: comm=sleeper pid=%3 prio=120 target_cpu=002 */\n")
            .arg(micros, 6, 10, QLatin1Char('0')).arg(irq ? QStringLiteral("..h1.") : QStringLiteral("...1.")).arg(target).toLatin1();
    };
    for (int request = 0; request < 80; ++request)
        denseWakeRows += requestLine(3 + request, request >= 16, 200 + request);
    denseWakeRows += requestLine(100, false, 190).replace("sched_waking:", "sched:sched_waking:");
    denseWakeRows += QByteArray(wakeLines[3]).replace("49.000004", "49.000101") + '\n';
    denseWakeRows += requestLine(201, false, 199);
    denseWakeRows += QByteArray(wakeLines[4]).replace("49.000009", "49.000210") + '\n';
    const auto denseWake = sample(directory, "paged wake requests.txt", denseWakeRows);
    inspectWaker(denseWake);
    require(wakeRequests->isVisible() && wakeRequests->menu() && callTabs->currentIndex() == 0,
            "dense wake requests not discoverable from the default tab");
    auto *requestMenu = wakeRequests->menu();
    auto *metadataPreset = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-preset"));
    require(metadataPreset && metadataPreset->count() >= 2, "missing the source metadata preset control");
    window.activateWindow();
    waitFor([&] { return window.isActiveWindow(); }, "could not activate the workspace before opening the paged wake menu");
    QTimer::singleShot(0, requestMenu, [requestMenu, metadataPreset] {
        const auto actions = requestMenu->actions();
        require(requestMenu->isVisible() && actions.size() == 17 && actions.back()->text().startsWith(QStringLiteral("More requests")),
                "the menu did not keep the first page bounded and offer the next requests");
        const auto originalPreset = metadataPreset->currentIndex();
        metadataPreset->setCurrentIndex(originalPreset == 0 ? 1 : 0);
        metadataPreset->setCurrentIndex(originalPreset);
        requestMenu->setActiveAction(actions.back());
        QTest::keyClick(requestMenu, Qt::Key_Return);
    });
    QTest::mouseClick(wakeRequests, Qt::LeftButton);
    waitFor([&] { return timing->isVisible() && timing->toPlainText().contains(QStringLiteral("Page 1")); },
            "More requests did not open the first Context & Timing page after a metadata refresh");
    waitFor([&] { return timing->hasFocus(); }, "More requests did not focus Context & Timing");
    const auto followWakeLink = [&](const QString &text, const QString &href) {
        clickDetailsLink(timing, text, href);
    };
    require(timing->toHtml().count(QStringLiteral("trace-wake-wait:")) == 16, "first page lost requests");
#ifdef KS_HAS_TRACE_DETAILS_RETURN
    auto *backFromRequestEvent = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    require(backFromRequestEvent, "missing Events return control");
    followWakeLink(QStringLiteral("Open in Events"), QStringLiteral("trace-event:2"));
    waitFor([&] { return viewer->isVisible() && viewer->originalSelectedRow() == 2 && backFromRequestEvent->isVisible(); },
            "the text request without a matching wait did not open its exact original event");
    backFromRequestEvent->click();
    waitFor([&] { return timing->isVisible() && timing->toPlainText().contains(QStringLiteral("Page 1")); },
            "returning from the unmatched text request event did not restore the first page");
#endif
    followWakeLink(QStringLiteral("Next requests"), QStringLiteral("trace-wake-page:1"));
    require(timing->toPlainText().contains(QStringLiteral("No task-attributed requests on this page.")) &&
            !timing->toHtml().contains(QStringLiteral("trace-wake-wait:")) &&
            !timing->toHtml().contains(QStringLiteral("trace-event:")), "IRQ-only page incorrectly attributed a request");
    followWakeLink(QStringLiteral("Next requests"), QStringLiteral("trace-wake-page:1"));
    require(timing->toPlainText().contains(QStringLiteral("Page 3")) &&
            timing->toHtml().count(QStringLiteral("trace-wake-wait:")) == 1 &&
            !timing->toPlainText().contains(QStringLiteral("Next requests")), "last page lost the later request or included the estimated end");
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(ssize_t(85), DualMarkerState::B);
    const auto denseBounds = std::make_pair(wakeHisto->min, wakeHisto->max);
#ifdef KS_HAS_TRACE_DETAILS_RETURN
    followWakeLink(QStringLiteral("Open in Events"), QStringLiteral("trace-event:82"));
    waitFor([&] { return viewer->isVisible() && viewer->originalSelectedRow() == 82 && backFromRequestEvent->isVisible(); },
            "the text request did not open its exact original event");
    require(std::make_pair(wakeHisto->min, wakeHisto->max) == denseBounds && window.traceMarkers()->markerAPos() == 0 &&
            window.traceMarkers()->markerBPos() == 85, "viewing the original text request changed the viewport or markers");
    backFromRequestEvent->click();
    waitFor([&] { return timing->isVisible() && timing->toPlainText().contains(QStringLiteral("Page 3")); },
            "returning from the text request event did not restore the request page");
#endif
    followWakeLink(QStringLiteral("Inspect wait · PID 190"), QStringLiteral("trace-wake-wait:82"));
    waitFor([&] { return waitDetails->isVisible() && badge->text() == QStringLiteral("Blocked") &&
                         backToWait->accessibleName() == QStringLiteral("Back to wake call"); },
            "later-page request did not open the matching wait");
    require(viewer->originalSelectedRow() == 82, "later-page jump selected a different request");
    clickWakeCall(82);
    waitFor([&] { return timing->isVisible() && timing->toPlainText().contains(QStringLiteral("Followed wake request")) &&
                         backToWait->accessibleName() == QStringLiteral("Back to wait"); },
            "following a later text request did not show it above the waker's paged list");
    require(timing->toPlainText().contains(QStringLiteral("Page 1")) &&
            timing->toHtml().contains(QStringLiteral("trace-event:82\"")) &&
            viewer->originalSelectedRow() == 82, "the followed text request was not shown without paging");
    backToWait->click();
    waitFor([&] { return waitDetails->isVisible() && badge->text() == QStringLiteral("Blocked") &&
                         backToWait->accessibleName() == QStringLiteral("Back to wake call"); },
            "returning from the focused text request lost the original wait or its return path");
    backToWait->click();
    waitFor([&] { return timing->isVisible() && timing->toPlainText().contains(QStringLiteral("Page 3")) &&
                        viewer->originalSelectedRow() == 1; }, "Back to wake call did not restore the paged request and original row");
    require(!timing->toPlainText().contains(QStringLiteral("Followed wake request")),
            "returning to the directly inspected call retained the followed request from a detour");
    require(std::make_pair(wakeHisto->min, wakeHisto->max) == denseBounds && window.traceMarkers()->markerAPos() == 0 &&
            window.traceMarkers()->markerBPos() == 85, "later-page detour changed the viewport or markers");
    followWakeLink(QStringLiteral("Previous requests"), QStringLiteral("trace-wake-page:0"));
    require(timing->toPlainText().contains(QStringLiteral("Page 2")), "could not return one page after the wake detour");
    followWakeLink(QStringLiteral("Previous requests"), QStringLiteral("trace-wake-page:0"));
    require(timing->toPlainText().contains(QStringLiteral("Page 1")) &&
            timing->toHtml().count(QStringLiteral("trace-wake-wait:")) == 16, "previous pages lost or duplicated requests");
#if defined(KS_HAS_TRACE_DETAILS_RETURN) && defined(KS_HAS_RETURN_TO_EVENT) && defined(KS_HAS_EVENT_ORIGIN_PRESERVATION)
    require(backFromRequestEvent->isVisible() && backFromRequestEvent->accessibleName() == QStringLiteral("Back to Events"),
            "reading a wake request lost the return to the original call row in Events");
    backFromRequestEvent->click();
    waitFor([&] { return viewer->isVisible() && viewer->originalSelectedRow() == 1 &&
                         !backFromRequestEvent->isVisible(); }, "Back to Events did not restore the original text call row");
    require(std::make_pair(wakeHisto->min, wakeHisto->max) == denseBounds && window.traceMarkers()->markerAPos() == 0 &&
            window.traceMarkers()->markerBPos() == 85, "returning to the original text event changed the viewport or markers");
#endif
    qInfo("PASS paged wake requests: bounded pages, IRQ filtering, exact later request and restored reading page");

    inspectWaker(denseWake);
    callTabs->setCurrentWidget(timing);
    followWakeLink(QStringLiteral("Next requests"), QStringLiteral("trace-wake-page:1"));
    followWakeLink(QStringLiteral("Next requests"), QStringLiteral("trace-wake-page:1"));
    const auto *laterRequest = store->rows()[82];
    window.appendDataFile(denseWake);
    window.findChild<KsDataStore *>()->setClockOffset(1, -1000000000);
    waitFor([&] { return timing->isVisible() && timing->toPlainText().contains(QStringLiteral("Page 3")) &&
                         timing->toPlainText().contains(QStringLiteral("49.000100000")); },
            "reordering another stream lost the waker's request page or changed its timestamp");
    followWakeLink(QStringLiteral("Inspect wait · PID 190"), QStringLiteral("trace-wake-wait:%1").arg(store->rowOf(laterRequest)));
    waitFor([&] { return waitDetails->isVisible() && viewer->originalSelectedRow() == store->rowOf(laterRequest); },
            "relocated request page linked to a different stream or request");
    qInfo("PASS paged wake requests: append and an unrelated clock offset keep the later page and exact request");

    inspectWaker(denseWake);
    auto *wakerDepth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    require(wakerDepth && wakerDepth->findData(1) >= 0 && cpuPicker->findData(2) >= 0, "missing saved task filters");
    cpuPicker->setCurrentIndex(cpuPicker->findData(2));
    wakerDepth->setCurrentIndex(wakerDepth->findData(1));
    callTabs->setCurrentWidget(timing);
    followWakeLink(QStringLiteral("Next requests"), QStringLiteral("trace-wake-page:1"));
    followWakeLink(QStringLiteral("Next requests"), QStringLiteral("trace-wake-page:1"));
    require(timing->toPlainText().contains(QStringLiteral("Page 3")), "could not reach the page to remember for the inactive task");
    const auto *inactiveRequest = store->rows()[82];
    const auto *inactiveMarkerA = store->rows()[0];
    const auto *inactiveMarkerB = store->rows()[85];
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(ssize_t(85), DualMarkerState::B);
    expandTask(window, 0, 190);
    window.appendDataFile(denseWake);
    auto *inactiveClock = window.findChild<KsDataStore *>();
    inactiveClock->setClockOffset(0, 500000000);
    inactiveClock->setClockOffset(0, 1000000000);
    const auto inactiveViewport = std::make_pair(wakeHisto->min, wakeHisto->max);
    const auto inactiveSelection = viewer->originalSelectedRow();
    expandTask(window, 0, 191);
    require(cpuPicker->currentData().toInt() == 2 && wakerDepth->currentData().toInt() == 1,
            "reordering while another task was active discarded the waker's saved CPU and depth");
    require(contextTitle->text() == QStringLiteral("wake_source") && callTabs->currentWidget() == timing &&
            timing->toPlainText().contains(QStringLiteral("Page 3")) && timing->toPlainText().contains(QStringLiteral("50.000100000")) &&
            timing->toHtml().contains(QStringLiteral("href=\"trace-wake-wait:%1\"").arg(store->rowOf(inactiveRequest))),
            "reordering discarded the inactive waker's call, request page or original event link");
    require(std::make_pair(wakeHisto->min, wakeHisto->max) == inactiveViewport && viewer->originalSelectedRow() == inactiveSelection &&
            window.traceMarkers()->markerAPos() == store->rowOf(inactiveMarkerA) && window.traceMarkers()->markerBPos() == store->rowOf(inactiveMarkerB),
            "returning to the inactive waker changed the viewport, Events row or A/B");
    qInfo("PASS inactive task state after append and clock offsets: CPU, depth, inspected call, request page and exact event link");

    auto *timelineToggle = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-toggle"));
    auto *selectionDetails = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    require(timelineToggle && timelineToggle->isChecked() && selectionDetails, "missing active timeline toggle or Selection Details");
    timelineToggle->trigger();
    require(!timelineToggle->isChecked(), "could not collapse the task timeline");
    inactiveClock->setClockOffset(0, 1200000000);
    require(!timelineToggle->isChecked(), "reordering reopened a collapsed task timeline");
    expandTask(window, 0, 191);
    window.showTraceDetailsTab(selectionDetails);
    waitFor([&] { return timing->isVisible() && timing->toPlainText().contains(QStringLiteral("Page 3")) &&
                         timing->toPlainText().contains(QStringLiteral("50.200100000")); },
            "reordering a collapsed timeline discarded the saved wake request page");
    require(cpuPicker->currentData().toInt() == 2 && wakerDepth->currentData().toInt() == 1 &&
            timing->toHtml().contains(QStringLiteral("href=\"trace-wake-wait:%1\"").arg(store->rowOf(inactiveRequest))),
            "a collapsed timeline lost its saved filters or linked to an incorrect event");
    inspectWaker(denseWake);
    require(cpuPicker->currentData().toInt() == -1 && wakerDepth->currentIndex() == 0 && callTabs->currentWidget() != timing,
            "opening a replacement recording kept an old task's filters or reading tab");
    qInfo("PASS collapsed task timeline keeps saved state without reopening; replacement discards it");

    QByteArray chainedWakeRows = wakeLines[0] + '\n';
    chainedWakeRows += "  49.000001 | 3) second-192 | ...1. |         |  /* sched_switch: prev_comm=second prev_pid=192 prev_prio=120 prev_state=S ==> next_comm=busy next_pid=193 next_prio=120 */\n";
    chainedWakeRows += QByteArray(wakeLines[1]).replace("49.000001", "49.000002") + '\n';
    chainedWakeRows += "  49.000003 | 4) lonely-194 | ...1. | 2.000 us |  no_wait();\n";
    chainedWakeRows += QByteArray(wakeLines[2]).replace("49.000003", "49.000004") + '\n';
    chainedWakeRows += QByteArray(wakeLines[3]).replace("49.000004", "49.000005") + '\n';
    chainedWakeRows += "  49.000006 | 2) waker-191 | ...1. |         |  /* sched_waking: comm=second pid=192 prio=120 target_cpu=003 */\n"
                       "  49.000007 | 2) waker-191 | ...1. |         |  /* sched_wakeup: comm=second pid=192 prio=120 target_cpu=003 */\n"
                       "  49.000008 | 2) waker-191 | ...1. |         |  /* sched_waking: comm=lonely pid=194 prio=120 target_cpu=004 */\n";
    chainedWakeRows += wakeLines[4] + '\n';
    chainedWakeRows += "  49.000011 | 3) busy-193 | ...1. |         |  /* sched_switch: prev_comm=busy prev_pid=193 prev_prio=120 prev_state=R ==> next_comm=second next_pid=192 next_prio=120 */\n";
    constexpr ssize_t firstRequest = 4, firstWakeup = 5, secondRequest = 6, missingWait = 8, lastSwitch = 10;
    const auto chainedWake = sample(directory, "chained wake navigation.txt", chainedWakeRows);
    inspectWakee(chainedWake, firstWakeup);
    const auto *chainMarkerA = store->rows()[0];
    const auto *chainMarkerB = store->rows()[lastSwitch];
    const auto *chainFirstRequest = store->rows()[firstRequest];
    const auto *chainFirstWakeup = store->rows()[firstWakeup];
    const auto *chainSecondRequest = store->rows()[secondRequest];
    const auto *chainMissingWait = store->rows()[missingWait];
    const auto wakeIndexPeer = sample(directory, "wake navigation clock peer.txt",
        "  49.500000 | 0) peer-196 | ...1. | 3.000 us |  peer_call();\n");
    window.appendDataFile(wakeIndexPeer);
    auto *chainClock = window.findChild<KsDataStore *>();
    auto *chainFind = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    require(chainClock && chainFind, "missing clock or index readiness control for wake navigation");
    waitFor([&] { return chainFind->isEnabled() && waitDetails->isVisible(); }, "append did not restore the original wakee's wait");
    window.markEntry(store->rowOf(chainMarkerA), DualMarkerState::A);
    window.markEntry(store->rowOf(chainMarkerB), DualMarkerState::B);
    auto *returnView = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-return-view"));
    require(returnView, "missing Back to view action");
    if (returnView->isVisible())
        returnView->trigger();
    require(!returnView->isVisible(), "could not consume the return point from opening the first wait");
    const auto viewport = [&] { return std::make_pair(wakeHisto->min, wakeHisto->max); };
    const auto lastSwitchTime = chainMarkerB->ts;
    require(graph->zoomToTimeRange(lastSwitchTime - 1000, lastSwitchTime), "could not narrow the viewport before the wake chain");
    const auto preWakeView = viewport();
    viewer->showInTimeline(store->rowOf(chainFirstWakeup));
    require(viewport() != preWakeView && returnView->isVisible() && viewer->originalSelectedRow() == store->rowOf(chainFirstWakeup) &&
            badge->text() == QStringLiteral("Woken · runnable"),
            "locating the first wake completion did not select the phase and save a return point");
    const auto chainedWaitBounds = std::make_pair(wakeHisto->min, wakeHisto->max);
    const auto reorderDuringWakeIndex = [&](const kshark_entry *target, int64_t offset) {
        require(!chainFind->isEnabled(), "wake navigation must still be waiting for the target task index");
        const auto row = store->rowOf(target);
        chainClock->setClockOffset(1, offset);
        require(store->rowOf(target) >= 0 && store->rowOf(target) != row, "clock adjustment did not reorder the requested wake event");
    };
    clickWakeCall(store->rowOf(chainFirstRequest));
    reorderDuringWakeIndex(chainFirstRequest, -1000000000);
    waitFor([&] { return contextTitle->text() == QStringLiteral("wake_source") && backToWait->isVisible(); },
            "reordering cancelled the deferred jump from the first wait to the shared waker");
    require(viewer->originalSelectedRow() == store->rowOf(chainFirstRequest), "deferred jump did not select the original wake request");
    callTabs->setCurrentIndex(0);
    QTimer::singleShot(0, requestMenu, [requestMenu] {
        const auto actions = requestMenu->actions();
        require(actions.size() == 4 && actions.back()->text().startsWith(QStringLiteral("View requests in Context")),
                "the short wake list did not offer an entry to open its raw requests");
        actions.back()->trigger();
        requestMenu->hide();
    });
    wakeRequests->showMenu();
    waitFor([&] { return timing->isVisible() && timing->toPlainText().contains(QStringLiteral("Followed wake request")); },
            "the short wake list did not open Context & Timing with its followed request");
    const auto chainedCallBounds = std::make_pair(wakeHisto->min, wakeHisto->max);
    followWakeLink(QStringLiteral("Inspect wait · PID 194"), QStringLiteral("trace-wake-wait:%1").arg(store->rowOf(chainMissingWait)));
    waitFor([&] { return timing->isVisible() && window.statusBar()->currentMessage().contains(QStringLiteral("No complete recorded wait")); },
            "a known target without a matching wait did not return to the waker with an explanation");
    require(backToWait->isVisible() && backToWait->accessibleName() == QStringLiteral("Back to wait") &&
            viewer->originalSelectedRow() == store->rowOf(chainFirstRequest) && std::make_pair(wakeHisto->min, wakeHisto->max) == chainedCallBounds,
            "a failed jump lost the original return path, request or viewport");
    followWakeLink(QStringLiteral("Inspect wait · PID 192"), QStringLiteral("trace-wake-wait:%1").arg(store->rowOf(chainSecondRequest)));
    reorderDuringWakeIndex(chainSecondRequest, 0);
    require(!chainFind->isEnabled(), "the append must occur before the second wakee's index is ready");
    window.appendDataFile(chainedWake);
    waitFor([&] { return waitDetails->isVisible() && viewer->originalSelectedRow() == store->rowOf(chainSecondRequest) &&
                         backToWait->accessibleName() == QStringLiteral("Back to wake call"); },
            "clock offset or append cancelled the deferred jump to the second wakee's wait");
    const auto secondPhase = badge->text();
    constexpr int64_t chainOffset = 1000000000;
    chainClock->setClockOffset(0, chainOffset / 2);
    chainClock->setClockOffset(0, chainOffset);
    waitFor([&] { return waitDetails->isVisible() && badge->text() == secondPhase &&
                         backToWait->isVisible() && backToWait->accessibleName() == QStringLiteral("Back to wake call"); },
            "consecutive clock offsets dropped the second wait or its return to the shared waker");
    require(viewer->originalSelectedRow() == store->rowOf(chainSecondRequest) && store->rowOf(chainSecondRequest) > secondRequest,
            "the second wake request was not relocated after reordering");
    backToWait->click();
    reorderDuringWakeIndex(chainFirstRequest, 2000000000);
    waitFor([&] { return timing->isVisible() && viewer->originalSelectedRow() == store->rowOf(chainFirstRequest); },
            "could not return to the original shared waker after reordering");
    require(backToWait->isVisible() && backToWait->accessibleName() == QStringLiteral("Back to wait") &&
            timing->toPlainText().contains(QStringLiteral("Followed wake request")) &&
            timing->toPlainText().contains(QStringLiteral("50.000004000")) &&
            timing->toHtml().contains(QStringLiteral("href=\"trace-event:%1\"").arg(store->rowOf(chainFirstRequest))),
            "returning from the second wait lost the followed request or original return path");
    backToWait->click();
    reorderDuringWakeIndex(chainFirstWakeup, -1000000000);
    waitFor([&] { return waitDetails->isVisible() && backToWait->isHidden(); }, "could not return to the first wakee's wait");
    require(badge->text() == QStringLiteral("Woken · runnable") && viewer->originalSelectedRow() == store->rowOf(chainFirstWakeup),
            "returning to the first wait did not restore its phase and exact wake completion");
    require(std::make_pair(wakeHisto->min, wakeHisto->max) ==
                std::make_pair(chainedWaitBounds.first + chainOffset, chainedWaitBounds.second + chainOffset) &&
            window.traceMarkers()->markerAPos() == store->rowOf(chainMarkerA) && window.traceMarkers()->markerBPos() == store->rowOf(chainMarkerB),
            "nested wake navigation lost the original viewport relative to the shifted stream or moved the markers");
    require(returnView->isVisible() && returnView->isEnabled(), "returning through the wake chain lost the pre-Locate Back to view point");
    returnView->trigger();
    const auto shiftedWakeView = std::make_pair(preWakeView.first + chainOffset, preWakeView.second + chainOffset);
    if (viewport() != shiftedWakeView || returnView->isVisible())
        qFatal("Back to view restored [%lld, %lld] instead of [%lld, %lld] (return point still visible: %d)",
               static_cast<long long>(wakeHisto->min), static_cast<long long>(wakeHisto->max),
               static_cast<long long>(shiftedWakeView.first), static_cast<long long>(shiftedWakeView.second), returnView->isVisible());
    require(viewer->originalSelectedRow() == store->rowOf(chainFirstWakeup), "Back to view changed the selected wake completion");
    qInfo("PASS chained wake navigation: append and clock offsets preserve jumps and both return steps, even during target indexing");

    auto *detailsToggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
    require(detailsToggle, "missing details collapse button");
    enum class WakeInterruption { ReselectEvent, SwitchPage, CollapseDetails, ChangeEvent };
    for (const auto &[interruption, description] : {
             std::pair{WakeInterruption::ReselectEvent, "leaving and reselecting the original event"},
             std::pair{WakeInterruption::SwitchPage, "switching away and back to Selection Details"},
             std::pair{WakeInterruption::CollapseDetails, "collapsing and reopening Selection Details"},
             std::pair{WakeInterruption::ChangeEvent, "selecting a different event"}}) {
        inspectWakee(chainedWake, firstWakeup);
        const auto *request = store->rows()[firstRequest];
        const auto *wakeup = store->rows()[firstWakeup];
        const auto *otherEvent = store->rows()[lastSwitch];
        window.appendDataFile(wakeIndexPeer);
        waitFor([&] { return chainFind->isEnabled() && waitDetails->isVisible(); }, "could not restore the wakee for the cancellation case");
        clickWakeCall(store->rowOf(request));
        waitFor([&] { return chainFind->isEnabled() && viewer->originalSelectedRow() == store->rowOf(request) && backToWait->isVisible(); },
                "could not open the waker for the cancellation case");
        chainClock->setClockOffset(1, -1000000000);
        waitFor([&] { return chainFind->isEnabled() && backToWait->isVisible(); }, "could not restore the waker without a cached wakee index");
        backToWait->click();
        require(!chainFind->isEnabled(), "the return must still be waiting for the wakee index");
        if (interruption == WakeInterruption::SwitchPage) {
            window.showTraceDetailsTab(viewer);
            require(viewer->isVisible() && !selectionDetails->isVisible(), "could not leave Selection Details during the deferred return");
            window.showTraceDetailsTab(selectionDetails);
            require(selectionDetails->isVisible(), "could not reopen Selection Details before indexing finished");
        } else if (interruption == WakeInterruption::CollapseDetails) {
            detailsToggle->click();
            require(!selectionDetails->isVisible(), "could not collapse Selection Details during the deferred return");
            detailsToggle->click();
            require(selectionDetails->isVisible(), "could not expand Selection Details before indexing finished");
        } else {
            window.selectTraceRow(store->rowOf(otherEvent));
            require(viewer->originalSelectedRow() == store->rowOf(otherEvent), "could not change the selected event during the deferred return");
            if (interruption == WakeInterruption::ReselectEvent)
                window.selectTraceRow(store->rowOf(request));
        }
        const auto *expected = interruption == WakeInterruption::ChangeEvent ? otherEvent : request;
        require(viewer->originalSelectedRow() == store->rowOf(expected), "the interruption did not leave the intended Events selection");
        reorderDuringWakeIndex(wakeup, 0);
        waitFor([&] { return chainFind->isEnabled(); }, "the wakee index did not finish after interrupting the deferred return");
        if (viewer->originalSelectedRow() != store->rowOf(expected))
            qFatal("a deferred wake return resumed after %s", description);
    }
    qInfo("PASS deferred wake return stays cancelled after reselecting an event, switching tabs or collapsing details across a clock offset");

    const auto viewTrace = sample(directory, "timeline return.txt",
        "  51.000000 | 2) worker-196 | ...1. | 3.000 us |  first_call();\n"
        "  51.100000 | 2) worker-196 | ...1. | 3.000 us |  last_call();\n");
    window.loadDataFile(viewTrace);
    expandTask(window, 0, 196);
    window.showTraceDetailsTab(viewer);
    viewer->showAllEventTimes();
    const auto *viewFirst = store->rows()[0];
    const auto *viewLast = store->rows()[1];
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(ssize_t(1), DualMarkerState::B);
    require(graph->zoomToTimeRange(viewFirst->ts, viewFirst->ts + 1000000), "could not narrow the viewport for the return test");
    const auto viewOrigin = viewport();
    viewer->showInTimeline(1);
    require(viewport() != viewOrigin && returnView->isVisible(), "the off-screen Events jump did not create a view return point");
    window.appendDataFile(viewTrace);
    require(returnView->isVisible(), "append discarded the independent Back to view point");
    auto *viewClock = window.findChild<KsDataStore *>();
    viewClock->setClockOffset(1, -1000000000);
    viewClock->setClockOffset(0, 500000000);
    viewClock->setClockOffset(0, 1000000000);
    require(returnView->isVisible() && returnView->isEnabled(), "clock adjustment discarded Back to view during reindexing");
    window.showTraceDetailsTab(viewer);
    auto *viewTable = viewer->eventTable();
    returnView->trigger();
    waitFor([&] { return viewport() == std::make_pair(viewOrigin.first + 1000000000, viewOrigin.second + 1000000000) &&
                         viewTable->hasFocus(); }, "Back to view did not restore the shifted origin and Events focus");
    require(!returnView->isVisible() && viewer->originalSelectedRow() == store->rowOf(viewLast) &&
            window.traceMarkers()->markerAPos() == store->rowOf(viewFirst) && window.traceMarkers()->markerBPos() == store->rowOf(viewLast),
            "Back to view changed the selected event or A/B, or retained a consumed origin");
    viewer->showInTimeline(0);
    require(returnView->isVisible(), "the replacement test did not establish a view return point");
    window.loadDataFile(viewTrace);
    require(!returnView->isVisible(), "opening a replacement recording retained the previous Back to view point");
    qInfo("PASS Back to view after append and clock offsets: original stream range, focus, selection, markers and replacement cleanup");

    expandTask(window, 0, 196);
    window.showTraceDetailsTab(selectionDetails);
    auto *centerSelection = window.findChild<QToolButton *>(QStringLiteral("funcgraph-center-offscreen-selection"));
    require(centerSelection, "missing offscreen selection control");
    const auto *clearFirst = store->rows()[0];
    const auto *clearLast = store->rows()[1];
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.traceMarkers()->setState(DualMarkerState::B);
    const auto narrowToFirst = [&] {
        require(graph->zoomToTimeRange(clearFirst->ts, clearFirst->ts + 1000000) && viewport().second < clearLast->ts,
                "could not keep the last call offscreen for the clear test");
    };
    narrowToFirst();
    window.selectTraceRow(store->rowOf(clearLast));
    callTabs->setCurrentWidget(timing);
    waitFor([&] { return contextTitle->text() == QStringLiteral("last_call") && timing->isVisible() && centerSelection->isVisible(); },
            "the offscreen call did not have an active selection");
    window.activateWindow();
    graph->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return graph->hasFocus(); }, "could not focus timeline before clearing the selection");
    QTest::keyClick(graph, Qt::Key_D, Qt::ControlModifier);
    require(viewer->originalSelectedRow() < 0 && !centerSelection->isVisible() && timing->isVisible(),
            "Ctrl+D did not clear the selection independently of the inspected call");
    window.appendDataFile(viewTrace);
    waitFor([&] { return contextTitle->text() == QStringLiteral("last_call") && timing->isVisible(); },
            "append lost the details for an unselected call");
    narrowToFirst();
    require(viewer->originalSelectedRow() < 0 && !centerSelection->isVisible() &&
            window.traceMarkers()->markerAPos() == store->rowOf(clearFirst) && window.traceMarkers()->markerBPos() < 0,
            "append revived the cleared call selection or changed the passive marker");

    window.selectTraceRow(store->rowOf(clearLast));
    waitFor([&] { return centerSelection->isVisible(); }, "an explicit selection did not restore the offscreen call control");
    const kshark_entry *otherStreamEvent = nullptr;
    for (ssize_t row = 0; row < store->size(); ++row)
        if (store->rows()[row]->stream_id == 1) {
            otherStreamEvent = store->rows()[row];
            break;
        }
    require(otherStreamEvent, "missing appended event from the other stream");
    window.selectTraceRow(store->rowOf(otherStreamEvent));
    require(!centerSelection->isVisible(), "the older call was still selected after choosing another stream");
    viewClock->setClockOffset(0, 1000000000);
    waitFor([&] { return contextTitle->text() == QStringLiteral("last_call") && timing->isVisible() &&
                         timing->toPlainText().contains(QStringLiteral("52.100000000")); },
            "clock adjustment lost the original inspected call or tab");
    narrowToFirst();
    require(!centerSelection->isVisible() && viewer->originalSelectedRow() == store->rowOf(otherStreamEvent) &&
            window.traceMarkers()->markerAPos() == store->rowOf(clearFirst) && window.traceMarkers()->markerBPos() < 0,
            "clock adjustment revived the old highlighted call or replaced the newer event or passive marker");
    qInfo("PASS reordering restores reading without reviving a cleared or superseded call selection");

    auto *timelineFind = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    require(timelineFind && timelineFind->isEnabled(), "missing the task's ready-state control");
    window.selectTraceRow(store->rowOf(clearLast));
    require(contextTitle->text() == QStringLiteral("last_call") && centerSelection->isVisible(),
            "could not establish the old selection before rebuilding");
    viewClock->setClockOffset(0, 1100000000);
    require(!timelineFind->isEnabled(), "the selection must arrive while the task index is rebuilding");
    window.selectTraceRow(store->rowOf(clearFirst));
    require(viewer->originalSelectedRow() == store->rowOf(clearFirst), "Events did not accept the newer selection during indexing");
    viewClock->setClockOffset(0, 1200000000);
    waitFor([&] { return timelineFind->isEnabled(); }, "the task did not finish rebuilding after consecutive offsets");
    narrowToFirst();
    require(contextTitle->text() == QStringLiteral("first_call") && !centerSelection->isVisible() &&
            viewer->originalSelectedRow() == store->rowOf(clearFirst) &&
            window.traceMarkers()->markerAPos() == store->rowOf(clearFirst) && window.traceMarkers()->markerBPos() < 0,
            "the completed rebuild restored an older inspection instead of following the latest selected event");
    qInfo("PASS event selection during reindexing survives consecutive clock offsets and wins over the older inspection");

#ifdef KS_HAS_TRACE_DETAILS_RETURN
    auto *pendingInspectBack = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    require(pendingInspectBack, "missing Back to Events control for deferred inspection");
    window.showTraceDetailsTab(viewer);
    viewer->showAllEventTimes();
    viewClock->setClockOffset(0, 1300000000);
    require(!timelineFind->isEnabled(), "the inspection must be requested during indexing");
    window.selectTraceRow(store->rowOf(clearLast));
    require(inspectSelected->isEnabled(), "the call could not be inspected while indexing");
    inspectSelected->click();
    require(viewer->isVisible(), "the inspection did not stay deferred until indexing finished");
    const auto originalRequestRow = store->rowOf(clearLast);
    viewClock->setClockOffset(1, 2000000000);
    require(store->rowOf(clearLast) != originalRequestRow, "the second offset did not move the requested call row");
    waitFor([&] { return selectionDetails->isVisible() && contextTitle->text() == QStringLiteral("last_call") &&
                         pendingInspectBack->isVisible() && pendingInspectBack->accessibleName() == QStringLiteral("Back to Events"); },
            "reordering cancelled the deferred Inspect or lost its return to Events");
    require(viewer->originalSelectedRow() == store->rowOf(clearLast) && window.traceMarkers()->markerAPos() == store->rowOf(clearFirst),
            "deferred inspection did not target the original event, or moved the marker");
    pendingInspectBack->click();
    require(viewer->isVisible() && viewer->originalSelectedRow() == store->rowOf(clearLast) && !pendingInspectBack->isVisible(),
            "returning from the deferred inspection restored a pre-reorder row number");
    qInfo("PASS Inspect requested during indexing opens the original call and keeps Back to Events after a second reorder");

    viewClock->setClockOffset(0, 1400000000);
    require(!timelineFind->isEnabled(), "the cancellation must happen while indexing");
    window.selectTraceRow(store->rowOf(clearFirst));
    require(inspectSelected->isEnabled(), "the deferred Inspect action could not be requested for cancellation");
    inspectSelected->click();
    window.selectTraceRow(store->rowOf(clearLast));
    viewClock->setClockOffset(0, 1500000000);
    waitFor([&] { return timelineFind->isEnabled(); }, "the task did not finish rebuilding after cancelling Inspect");
    require(viewer->isVisible() && !pendingInspectBack->isVisible(), "an older Inspect reopened details after the event changed");
    require(viewer->originalSelectedRow() == store->rowOf(clearLast), "cancelling Inspect did not keep the latest Events row");
    window.showTraceDetailsTab(selectionDetails);
    waitFor([&] { return contextTitle->text() == QStringLiteral("last_call"); },
            "the detail page did not follow the latest selected event after cancelling Inspect");
    qInfo("PASS changing the selected event cancels a deferred Inspect, even across a reorder");

    const auto treeInspectTrace = sample(directory, "deferred tree inspection.txt",
        "  56.000000 | 2) worker-197 | ...1. |           |  tree_parent() {\n"
        "  56.000002 | 2) worker-197 | ...1. |           |    tree_child() {\n"
        "  56.000008 | 2) worker-197 | ...1. |  6.000 us |    } /* tree_child */\n"
        "  56.000011 | 2) worker-197 | ...1. | 11.000 us |  } /* tree_parent */\n");
    window.loadDataFile(treeInspectTrace);
    require(store->size() == 4, "missing Call Tree inspection fixture");
    const auto *treeEntry = store->rows()[1];
    const auto *treeReturn = store->rows()[2];
    const auto *treeMarkerA = store->rows()[0];
    const auto *treeMarkerB = store->rows()[3];
    if (timelineToggle->isChecked())
        timelineToggle->trigger();
    window.appendDataFile(treeInspectTrace);
    window.markEntry(store->rowOf(treeMarkerA), DualMarkerState::A);
    window.markEntry(store->rowOf(treeMarkerB), DualMarkerState::B);
    auto *deferredTree = openTree(window);
    auto *treeInspect = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-tree-inspect"));
    auto *treePanel = window.findChild<QWidget *>(QStringLiteral("funcgraph-call-tree"));
    require(treeInspect && treePanel, "missing Call Tree panel or Inspect button");
    treeScope->setCurrentText(QStringLiteral("Selected task"));
    const auto treeHasOriginalChild = [&] {
        const auto *item = deferredTree->currentItem();
        return deferredTree->isVisible() && deferredTree->isEnabled() && item && item->text(0) == QStringLiteral("tree_child") &&
            item->data(0, Qt::UserRole).toLongLong() == store->rowOf(treeEntry);
    };
    const auto queueTreeInspect = [&] {
        window.selectTraceRow(store->rowOf(treeReturn));
        waitFor([&] { return treeHasOriginalChild() && treeInspect->isEnabled(); }, "Call Tree did not select the original child before Inspect");
        treeInspect->setFocus(Qt::OtherFocusReason);
        treeInspect->click();
        require(!timelineFind->isEnabled() && deferredTree->isVisible(), "the Call Tree request must be deferred until timeline indexing finishes");
    };
    queueTreeInspect();
    const auto entryBefore = store->rowOf(treeEntry), returnBefore = store->rowOf(treeReturn);
    viewClock->setClockOffset(1, -1000000000);
    require(store->rowOf(treeEntry) != entryBefore && store->rowOf(treeReturn) != returnBefore,
            "the second stream did not reorder both endpoints of the deferred tree inspection");
    require(!timelineFind->isEnabled(), "the append must occur before the deferred Call Tree request finishes");
    window.appendDataFile(treeInspectTrace);
    const auto treeViewport = viewport();
    waitFor([&] { return selectionDetails->isVisible() && contextTitle->text() == QStringLiteral("tree_child") &&
                         pendingInspectBack->isVisible() && pendingInspectBack->accessibleName() == QStringLiteral("Back to Call Tree"); },
            "clock adjustment or append cancelled the deferred Call Tree Inspect or dropped its return link");
    require(viewer->originalSelectedRow() == store->rowOf(treeReturn) && viewport() == treeViewport &&
            window.traceMarkers()->markerAPos() == store->rowOf(treeMarkerA) && window.traceMarkers()->markerBPos() == store->rowOf(treeMarkerB),
            "deferred Call Tree Inspect did not preserve the exact return, viewport or A/B");
    pendingInspectBack->click();
    waitFor(treeHasOriginalChild, "Back to Call Tree did not find the original child after reordering");
    require(viewer->originalSelectedRow() == store->rowOf(treeReturn) && !pendingInspectBack->isVisible(),
            "Back to Call Tree lost the original return or retained a consumed link");
    require(treePanel->isAncestorOf(window.focusWidget()), "Back to Call Tree did not restore keyboard focus to the tree page");
    qInfo("PASS deferred Call Tree Inspect and its return survive clock offsets and append with both call endpoints relocated");

    for (const bool switchPage : {false, true}) {
        require(timelineToggle->isChecked(), "the timeline must be open before its index is evicted");
        timelineToggle->trigger();
        viewClock->setClockOffset(1, 0);
        queueTreeInspect();
        if (switchPage) {
            window.showTraceDetailsTab(viewer);
            require(viewer->isVisible() && !deferredTree->isVisible(), "could not switch away from the origin Call Tree");
            window.showTraceDetailsTab(treePanel);
        } else {
            window.selectTraceRow(store->rowOf(treeMarkerA));
            require(viewer->originalSelectedRow() == store->rowOf(treeMarkerA), "could not change the selected event during Call Tree Inspect");
            window.selectTraceRow(store->rowOf(treeReturn));
        }
        viewClock->setClockOffset(1, -1000000000);
        waitFor([&] { return timelineFind->isEnabled(); }, "the timeline did not finish rebuilding after cancelling Call Tree Inspect");
        require(deferredTree->isVisible() && !pendingInspectBack->isVisible() && viewer->originalSelectedRow() == store->rowOf(treeReturn),
                "the deferred Call Tree Inspect resumed after dismissing its origin or changing the selection");
    }
    qInfo("PASS deferred Call Tree Inspect stays cancelled after reselecting an event or switching tabs across a clock offset");

    QByteArray readingTraceRows =
        "  57.000000 | 2) worker-198 | ...1. |           |  reading_outer() {\n"
        "  57.000001 | 2) worker-198 | ...1. |           |    reading_branch() {\n"
        "  57.000002 | 2) worker-198 | ...1. |           |      reading_group() {\n";
    for (int leaf = 0; leaf < 100; ++leaf) {
        readingTraceRows += QStringLiteral("  57.%1 | 2) worker-198 | ...1. |  1.000 us |        reading_leaf_%2();\n")
            .arg(3 + 2 * leaf, 6, 10, QLatin1Char('0')).arg(leaf).toLatin1();
    }
    readingTraceRows +=
        "  57.000203 | 2) worker-198 | ...1. | 201.000 us |      } /* reading_group */\n"
        "  57.000204 | 2) worker-198 | ...1. | 203.000 us |    } /* reading_branch */\n"
        "  57.000205 | 2) worker-198 | ...1. | 205.000 us |  } /* reading_outer */\n";
    const auto readingTrace = sample(directory, "call tree reading state.txt", readingTraceRows);
    window.loadDataFile(readingTrace);
    require(store->size() == 106, "missing Call Tree reading fixture");
    const auto *readingFirst = store->rows()[0];
    const auto *readingBranch = store->rows()[1];
    const auto *readingGroup = store->rows()[2];
    const auto *readingSelection = store->rows()[83];
    const auto *readingNewSelection = store->rows()[28];
    const auto *readingLast = store->rows()[105];
    window.appendDataFile(treeInspectTrace);
    window.markEntry(store->rowOf(readingFirst), DualMarkerState::A);
    window.markEntry(store->rowOf(readingLast), DualMarkerState::B);
    treeScope->setCurrentText(QStringLiteral("Selected task"));
    openTree(window);
    const auto currentTreeRow = [&] {
        const auto *current = deferredTree->currentItem();
        return current && current->data(0, Qt::UserRole).isValid() ? current->data(0, Qt::UserRole).toLongLong() : -1;
    };
    window.selectTraceRow(store->rowOf(readingBranch));
    waitFor([&] { return treeInspect->isEnabled() && currentTreeRow() == store->rowOf(readingBranch); },
            "could not select the original reading branch");
    QTest::keyClick(deferredTree, Qt::Key_Return, Qt::ControlModifier | Qt::ShiftModifier);
    const auto focusedBranch = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-tree-full-tree"));
    require(focusedBranch && focusedBranch->isVisible(), "could not focus the original reading branch");
    window.selectTraceRow(store->rowOf(readingSelection));
    waitFor([&] { return currentTreeRow() == store->rowOf(readingSelection); }, "could not select a call deep in the reading branch");
    auto *treeScroll = deferredTree->verticalScrollBar();
    require(treeScroll->maximum() > 40, "Call Tree must have enough rows to test its reading position");
    treeScroll->setValue(20);
    const auto *topItem = deferredTree->itemAt(QPoint(4, 1));
    require(topItem && topItem != deferredTree->currentItem(), "expected the viewport to be scrolled away from the selected call");
    const auto *readingTop = store->rows()[topItem->data(0, Qt::UserRole).toLongLong()];
    const auto beforeReadingRow = store->rowOf(readingTop);
    viewClock->setClockOffset(1, 2000000000);
    require(store->rowOf(readingTop) != beforeReadingRow, "clock offset did not move the Call Tree's saved top event");
    viewClock->setClockOffset(1, 1500000000);
    window.appendDataFile(treeInspectTrace);
    waitFor([&] { return deferredTree->topLevelItemCount() > 0 && deferredTree->isEnabled(); }, "Call Tree did not rebuild after reordering");
    require(focusedBranch->isVisible() && deferredTree->rootIndex().data(Qt::UserRole).toLongLong() == store->rowOf(readingFirst),
            "reordering lost the focused Call Tree branch");
    const auto *restoredTop = deferredTree->itemAt(QPoint(4, 1));
    require(restoredTop && restoredTop->data(0, Qt::UserRole).toLongLong() == store->rowOf(readingTop) && restoredTop->parent() &&
            restoredTop->parent()->data(0, Qt::UserRole).toLongLong() == store->rowOf(readingGroup) && restoredTop->parent()->isExpanded(),
            "reordering lost the original top event or its expanded parent branch");
    require(currentTreeRow() == store->rowOf(readingSelection) && viewer->originalSelectedRow() == store->rowOf(readingSelection) &&
            window.traceMarkers()->markerAPos() == store->rowOf(readingFirst) && window.traceMarkers()->markerBPos() == store->rowOf(readingLast),
            "reordering changed the original Call Tree or Events selection or A/B");
    qInfo("PASS Call Tree keeps the original branch, selection and scrolled reading position across consecutive reorders");

    window.showTraceDetailsTab(viewer);
    viewClock->setClockOffset(1, 2000000000);
    require(deferredTree->topLevelItemCount() == 0, "the new event selection must arrive before Call Tree rebuilds");
    window.selectTraceRow(store->rowOf(readingNewSelection));
    viewClock->setClockOffset(1, 0);
    require(viewer->isVisible() && viewer->originalSelectedRow() == store->rowOf(readingNewSelection),
            "reordering reopened a hidden Call Tree or changed the newer Events selection");
    window.showTraceDetailsTab(treePanel);
    waitFor([&] { return treeInspect->isEnabled() && currentTreeRow() == store->rowOf(readingNewSelection); },
            "the rebuilt Call Tree did not follow the latest selected event");
    require(focusedBranch->isVisible() && deferredTree->rootIndex().data(Qt::UserRole).toLongLong() == store->rowOf(readingFirst),
            "hidden Call Tree lost its original branch while the user selected a new event within it");

    window.loadDataFile(treeInspectTrace);
    openTree(window);
    window.selectTraceRow(2);
    waitFor([&] { return treeInspect->isEnabled() && currentTreeRow() == 1; }, "Call Tree did not show the replacement recording");
    require(!focusedBranch->isVisible() && !deferredTree->rootIndex().isValid(),
            "opening a replacement recording carried over a focused branch from the previous one");
    qInfo("PASS hidden Call Tree keeps its branch, follows newer selections and clears reading state on replacement");
#endif

    for (int index = 2; index < std::min(argc, 4); ++index) {
        window.loadDataFile(QString::fromLocal8Bit(argv[index]));
        require(store->size() > 0 && !kshark_is_tep(context->stream[0]), "real text trace did not open");
        std::array<size_t, KS_TEXT_CONTEXT_NMI + 1> recordedContexts{};
        size_t inferredContexts = 0;
        for (ssize_t row = 0; row < store->size(); ++row) {
            const auto *event = store->rows()[row];
            if (!kshark_text_read_call(context->stream[0], event, &decoded) || decoded.kind == KS_TEXT_CALL_RETURN)
                continue;
            if (decoded.context_inferred)
                ++inferredContexts;
            else
                ++recordedContexts[decoded.context];
        }
        bool expanded = false;
        for (ssize_t row = 0; row < store->size(); ++row) {
            const auto *entry = store->rows()[row];
            if (entry->pid > 0 && kshark_text_read_call(context->stream[0], entry, &decoded) &&
                decoded.kind == KS_TEXT_CALL_LEAF) {
                expandTask(window, entry->stream_id, entry->pid);
                expanded = true;
                break;
            }
        }
        require(expanded, "real text trace has no task with a decoded leaf call");
        qInfo("Opened %s: %zd native events and rendered FuncGraph lanes", argv[index], store->size());
        qInfo("Call contexts: Task %zu, SoftIRQ %zu, HardIRQ %zu, NMI %zu, inferred %zu, unknown %zu",
              recordedContexts[KS_TEXT_CONTEXT_TASK], recordedContexts[KS_TEXT_CONTEXT_SOFTIRQ],
              recordedContexts[KS_TEXT_CONTEXT_HARDIRQ], recordedContexts[KS_TEXT_CONTEXT_NMI], inferredContexts,
              recordedContexts[KS_TEXT_CONTEXT_UNKNOWN]);
    }
    if (argc >= 5) {
        window.loadDataFile(binary);
        const auto pid = store->rows()[0]->pid;
        require(pid > 0, "same-source parity fixture must start with a task");
        expandTask(window, 0, pid);
        const auto binaryWaits = waitCoverage(window);
        const auto binaryHeight = graph->taskExtensionHeight();
        window.loadDataFile(QString::fromLocal8Bit(argv[4]));
        expandTask(window, 0, pid);
        qInfo("Same-source PID %d: dat '%s', height %d; text '%s', height %d", pid,
              qPrintable(binaryWaits), binaryHeight, qPrintable(waitCoverage(window)), graph->taskExtensionHeight());
        require(binaryWaits == waitCoverage(window) && binaryHeight == graph->taskExtensionHeight(),
                "same-source text and trace.dat produced different wait counts or depth lanes");
    }
    if (argc == 7) {
        const auto inspectFirstWake = [&](const char *path) {
            window.loadDataFile(QString::fromLocal8Bit(path));
            ssize_t wakeRow = 0;
            while (wakeRow < store->size()) {
                const auto name = QString::fromStdString(ownedText(kshark_get_event_name(store->rows()[wakeRow])));
                if (name.section(QLatin1Char(':'), -1).section(QLatin1Char('/'), -1) == QStringLiteral("sched_wakeup"))
                    break;
                ++wakeRow;
            }
            require(wakeRow < store->size(), "same-source wake fixture has no wakeup");
            window.showTraceDetailsTab(viewer);
            viewer->showAllEventTimes();
            viewer->revealRow(wakeRow);
            QMenu menu;
            viewer->prepareEventContextMenu(&menu, wakeRow);
            auto *action = menu.findChild<QAction *>(QStringLiteral("funcgraph-inspect-wait"));
            require(action && action->isEnabled(), "same-source wake event cannot open wait details");
            action->trigger();
            const auto *before = window.findChild<QPushButton *>(QStringLiteral("funcgraph-wait-before-wake"));
            const auto *after = window.findChild<QPushButton *>(QStringLiteral("funcgraph-wait-after-wake"));
            require(before && after, "missing wake phase controls");
            waitFor([&] { return waitDetails->isVisible() && badge->text() == QStringLiteral("Woken · runnable"); },
                    "same-source wake event did not produce both wait phases");
            require(!before->isHidden() && !after->isHidden(), "same-source details do not expose the wake phases");
            return QStringList{before->text(), after->text(), waitDetails->toPlainText()};
        };
        const auto binaryWake = inspectFirstWake(argv[5]);
        const auto textWake = inspectFirstWake(argv[6]);
        require(binaryWake == textWake, "same-source text and trace.dat produced different wake phases or task attribution");
        qInfo("PASS same-source wake phases: %s / %s", qPrintable(binaryWake[0]), qPrintable(binaryWake[1]));
    }
    qInfo("PASS native text Events, Timeline, Call Tree, append, session restore, invalid input and binary reload");
}
