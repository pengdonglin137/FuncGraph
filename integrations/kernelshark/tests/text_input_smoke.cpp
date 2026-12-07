#include "KsMainWindow.hpp"
#include "libkshark-tepdata.h"
#include "libkshark-text.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QErrorMessage>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QToolButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>

#include <cstdlib>
#include <array>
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
        *'"op":"presets"'*) printf '{"id":0,"presets":["test-source"]}\n'; continue ;;
    esac
    id=${request#*'"id":'}
    id=${id%%[!0-9]*}
    case "$request" in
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
        "  41.000001 | 2) worker-8 | d..2. | |  /* sched_switch: prev_comm=worker prev_pid=8 prev_prio=120 prev_state=D ==> next_comm=other next_pid=9 next_prio=120 */\n"
        "  41.000002 | 2) worker-8 | d..2. | |  /* sched:sched_blocked_reason: pid=8 iowait=1 caller=wait_for_io+0x1/0x10 */\n"
        "  41.000003 | 2) other-9 | ...2. | |  /* sched:sched_waking: comm=worker pid=8 prio=120 target_cpu=002 */\n"
        "  other-9 [002] dNh2. 41.000004: sched_wakeup: worker:8 [120] CPU:002\n"
        "  other-9 [002] d..2. 41.000006: sched_switch: other:9 [120] R ==> worker:8 [120]\n"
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
    auto *preset = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-preset"));
    require(source && preset, "missing source pane or preset selector");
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
    expandTask(window, store->rows()[6]->stream_id, 12);
    const auto sessionPath = directory.filePath("text session.json");
    KsSession session;
    session.saveDataStreams(context);
    session.saveGraphs(context, *window.graphPtr());
    session.saveVisModel(window.graphPtr()->glPtr()->model()->histo());
    session.exportToFile(sessionPath);
    window.loadDataFile(binary);
    require(store->size() == binaryCount && kshark_is_tep(context->stream[0]), "binary reload failed");
    window.loadSession(sessionPath);
    require(store->size() == 8 && context->n_streams == 2 && store->rows()[5]->ts == 31000004001 &&
            strcmp(context->stream[0]->file, text.toStdString().c_str()) == 0, "text session restore failed");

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

    window.loadDataFile(scheduling);
    require(store->size() == 7, "scheduling fixture failed to load");
    expandTask(window, 0, 8);
    require(waitCoverage(window) == QStringLiteral("Off-CPU waits: 1 complete, 1 with a matched wake-up."),
            "text switch and wake records did not form a complete wait");
    window.showTraceDetailsTab(viewer);
    viewer->showAllEventTimes();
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

    auto *count = wakeMenu.findChild<QAction *>(QStringLiteral("funcgraph-count-events-on-cpu"));
    require(count && count->isEnabled(), "missing text event count action");
    count->trigger();
    auto *counts = window.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    require(counts, "missing text event count results");
    const auto countOf = [counts](const QString &event) {
        for (int row = 0; row < counts->rowCount(); ++row)
            if (const auto *name = counts->item(row, 0); name && name->toolTip() == event)
                if (const auto *value = counts->item(row, 1))
                    return value->text().toInt();
        return 0;
    };
    waitFor([&] { return countOf(QStringLiteral("sched_switch")) == 2 &&
                         countOf(QStringLiteral("sched:sched_waking")) == 1; }, "text event counts lost names or subsystem labels");
    qInfo("PASS text range event counts with recorded names and subsystems");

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
