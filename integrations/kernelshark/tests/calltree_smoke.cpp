#include <functional>

#include <QAbstractProxyModel>
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>

#include "KsMainWindow.hpp"

namespace {
constexpr int entryRole = Qt::UserRole;
constexpr int exitRole = Qt::UserRole + 1;

void require(bool condition, const char *message)
{
    if (!condition)
        qFatal("%s", message);
}

void waitFor(const std::function<bool()> &condition, const char *message)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (!condition() && elapsed.elapsed() < 5000) {
        QApplication::processEvents();
        QThread::msleep(20);
    }
    require(condition(), message);
}

QTreeWidgetItem *findEntry(QTreeWidget *tree, qlonglong row)
{
    for (QTreeWidgetItemIterator it(tree); *it; ++it)
        if ((*it)->data(0, entryRole).toLongLong() == row)
            return *it;
    return nullptr;
}

#ifdef KS_HAS_TIMELINE_KEYS
void keyPress(int key, const QString &text = {}, bool repeat = false)
{
    auto *focus = QApplication::focusWidget();
    require(focus, "no focused widget to receive the key");
    QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier, text, repeat);
    QApplication::sendEvent(focus, &event);
}

void verifyKeyboardNavigation(KsMainWindow &window, ssize_t first, ssize_t last)
{
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    const auto *data = window.traceDataStore();
    const auto span = [histo] { return histo->max - histo->min; };
    window.activateWindow();
    graph->setFocus(Qt::TabFocusReason);
    waitFor([graph] { return graph->hasFocus(); }, "timeline did not receive keyboard focus");

    keyPress(Qt::Key_0);
    const auto full = span();
    require(histo->min <= data->rows()[0]->ts && histo->max >= data->rows()[data->size() - 1]->ts,
            "0 did not fit the trace");
    const int bins = histo->n_bins;
    const int plotLeft = graph->width() - graph->hMargin() - bins;
    const int graphY = graph->visibleRegion().boundingRect().center().y();
    const auto zoomAt = [&](int pointerX, int anchorBin) {
        const QPoint pointer = graph->mapToGlobal(QPoint(pointerX, graphY));
        QCursor::setPos(pointer);
        waitFor([&] { return QCursor::pos() == pointer && QApplication::widgetAt(pointer) == graph; },
                "cursor did not reach the timeline");
        const auto anchorTime = [&] { return histo->min + anchorBin * histo->bin_size; };
        const auto step = [&](int key, bool in, bool repeat = false) {
            const auto before = span();
            const auto beforeAnchor = anchorTime();
            const auto tolerance = qMax<int64_t>(histo->bin_size, bins);
            keyPress(key, {}, repeat);
            require(in ? span() < before : span() > before, "shortcut did not zoom in the expected direction");
            require(qAbs(anchorTime() - beforeAnchor) <= tolerance, "keyboard zoom moved the time under its anchor");
        };
        step(Qt::Key_W, true);
        step(Qt::Key_W, true, true);
        step(Qt::Key_S, false);
        step(Qt::Key_Plus, true);
        step(Qt::Key_Minus, false);
    };
    zoomAt(plotLeft + bins / 4, bins / 4);
    keyPress(Qt::Key_Home);
    zoomAt(plotLeft + bins * 3 / 4, bins * 3 / 4);
    keyPress(Qt::Key_Home);
    zoomAt(plotLeft - 1, bins / 2);

    const auto left = histo->min;
    keyPress(Qt::Key_D);
    require(histo->min > left, "D did not pan right");
    const auto right = histo->min;
    keyPress(Qt::Key_A);
    require(histo->min < right, "A did not pan left");

    auto *search = window.viewPtr()->findChild<QLineEdit *>();
    require(search, "event search field not found");
    search->setFocus();
    search->clear();
    QEvent enter(QEvent::Enter);
    QApplication::sendEvent(graph, &enter);
    const auto beforeTyping = histo->min;
    const auto beforeTypingSpan = span();
    keyPress(Qt::Key_W, QStringLiteral("w"));
    require(search->hasFocus() && search->text() == QStringLiteral("w") && histo->min == beforeTyping &&
            span() == beforeTypingSpan, "timeline stole keyboard input from event search");
    search->clear();

    graph->setFocus();
    keyPress(Qt::Key_Home);
    require(span() == full, "Home did not fit the trace");
    keyPress(Qt::Key_F);
    require(span() < full && histo->min <= data->rows()[first]->ts && histo->max >= data->rows()[last]->ts &&
            histo->tot_count > 0, "F did not fit A/B and refill the graph bins");
    require(window.traceMarkers()->markerAPos() == first && window.traceMarkers()->markerBPos() == last,
            "keyboard navigation moved the A/B markers");
    bool helpExists = false;
    for (const auto *action : window.findChildren<QAction *>())
        helpExists |= action->text() == QStringLiteral("Timeline Shortcuts");
    require(helpExists, "no discoverable Timeline Shortcuts help action");
}
#endif

#ifdef KS_HAS_TASK_TRACK_EXTENSION
void mouse(KsGLWidget *graph, QEvent::Type type, const QPoint &point)
{
    QMouseEvent event(type, point, Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(graph, &event);
}

QImage showRange(KsGLWidget *graph, int64_t first, int64_t last)
{
    auto *histo = graph->model()->histo();
    ksmodel_set_bining(histo, histo->n_bins, first, last);
    graph->model()->update();
    QApplication::processEvents();
    return graph->grabFramebuffer();
}

int xAt(KsGLWidget *graph, int64_t time)
{
    const auto *histo = graph->model()->histo();
    return graph->taskExtensionRect().left() + (time - histo->min) / histo->bin_size;
}

void expandTask(KsMainWindow &window, const kshark_entry *entry)
{
    QMenu context;
    window.graphPtr()->prepareTaskContextMenu(&context, entry->stream_id, entry->pid);
    require(context.actions().size() == 1 && context.actions().first()->text() == QStringLiteral("Expand FuncGraph Timeline"),
            "expand action missing from task context menu");
    context.actions().first()->trigger();
}

void verifyAllLevels(KsMainWindow &window, int expected)
{
    const auto *data = window.traceDataStore();
    require(data->size() > 0, "deep trace is empty");
    expandTask(window, data->rows()[0]);
    auto *graph = window.graphPtr()->glPtr();
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    require(depth && depth->isEnabled() && depth->currentData().toInt() == 0 &&
            depth->currentText() == QStringLiteral("All levels (%1)").arg(expected),
            "Timeline did not default to all recorded call levels");
    const auto allHeight = graph->taskExtensionHeight();
    depth->setCurrentIndex(depth->findData(4));
    const auto fourHeight = graph->taskExtensionHeight();
    depth->setCurrentIndex(depth->findData(12));
    const auto twelveHeight = graph->taskExtensionHeight();
    const auto laneHeight = (twelveHeight - fourHeight) / 8;
    require(laneHeight > 0 && allHeight == twelveHeight + (expected - 12) * laneHeight,
            "Timeline did not reserve space for calls deeper than 12 levels");
    depth->setCurrentIndex(depth->findData(0));
    require(graph->taskExtensionHeight() == allHeight, "Timeline did not restore all levels");
    auto *scroll = window.graphPtr()->findChild<QScrollArea *>();
    require(scroll, "Timeline scroll area is missing");
    scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
    QApplication::processEvents();
    const auto frame = graph->grabFramebuffer();
    require(!frame.isNull(), "all levels did not render");
    const auto plot = graph->taskExtensionRect();
    const auto end = graph->mapTo(scroll->viewport(), plot.bottomLeft());
    require(scroll->viewport()->rect().contains(end), "the last call level could not be scrolled into view");
    const int laneCenter = plot.top() + expected * laneHeight + laneHeight / 2;
    bool painted = false;
    for (int column = plot.left(); column <= plot.right(); ++column) {
        const auto color = frame.pixelColor(QPoint(column, laneCenter) * graph->devicePixelRatioF());
        if (color == QColor("#737373") || (color.saturation() > 35 && color.lightness() > 128)) {
            painted = true;
            break;
        }
    }
    require(painted, "the deepest lane did not paint any call slices");
    qInfo("PASS native timeline: all %d levels, compact view, and scrolling", expected);
}

#ifdef KS_HAS_TRACE_DETAILS
void verifyFunctionDetails(KsMainWindow &window, const QString &file, bool recorded, bool testPreset)
{
    const auto *data = window.traceDataStore();
    require(data->size() == 4, "expected the two-call fixture");
    auto *tabs = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
    auto *toggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
    auto *text = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-text"));
    require(tabs && toggle && text && tabs->count() == 3 && tabs->tabText(2) == QStringLiteral("Function Details"),
            "Function Details tab is missing");
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    require(details && tabs->currentIndex() == 0, "expected the initial Events tab");
    auto *table = window.viewPtr()->findChild<KsTableView *>();
    const auto *proxy = table ? qobject_cast<QAbstractProxyModel *>(table->model()) : nullptr;
    require(proxy, "expected the raw event list");
    window.markEntry(3, DualMarkerState::B);
    window.markEntry(ssize_t(0), DualMarkerState::A);
    auto *graph = window.graphPtr()->glPtr();
    const int64_t begin = data->rows()[1]->ts, end = data->rows()[2]->ts;
    expandTask(window, data->rows()[1]);
    auto *colors = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-color"));
    require(colors && colors->currentText() == QStringLiteral("Context"), "Context color should be the default");
    const auto childFill = [&] (int margin) {
        showRange(graph, begin - margin, end + margin);
        const auto plot = graph->taskExtensionRect();
        QImage image(graph->size(), QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        graph->paintTaskExtension(&painter, plot);
        return image.pixelColor(xAt(graph, begin + (end - begin) / 2), plot.top() + 2 * (plot.height() / 3) + 3);
    };
    const auto contextFill = childFill(1000);
    require(contextFill.blue() > contextFill.red() && contextFill == childFill(1200),
            "task context should be blue and stable across zoom");
    colors->setCurrentText(QStringLiteral("CPU"));
    require(childFill(1000) != contextFill, "CPU color did not change the slice fill");
    colors->setCurrentText(QStringLiteral("Context"));
    const auto clickChild = [&] {
        showRange(graph, begin - 1000, end + 1000);
        const auto *histo = graph->model()->histo();
        const auto low = histo->min, high = histo->max;
        QPoint hit;
        for (int pos = graph->taskExtensionRect().top() + 6; pos < graph->taskExtensionRect().bottom(); ++pos) {
            const QPoint point(xAt(graph, begin + (end - begin) / 2), pos);
            QToolTip::hideText();
            QHelpEvent hover(QEvent::ToolTip, point, graph->mapToGlobal(point));
            QApplication::sendEvent(graph, &hover);
            if (QToolTip::text().startsWith(QStringLiteral("child\n"))) {
                hit = point;
                break;
            }
        }
        require(!hit.isNull(), "could not pick the nested child slice");
        mouse(graph, QEvent::MouseButtonPress, hit);
        mouse(graph, QEvent::MouseButtonRelease, hit);
        QApplication::processEvents();
        require(proxy->mapToSource(table->currentIndex()).row() == 1, "slice did not select its raw entry");
        const auto tolerance = (high - low) / 50;
        require(window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == 3 &&
                qAbs(histo->min - low) <= tolerance && qAbs(histo->max - high) <= tolerance,
                "slice click moved markers or changed the viewport");
    };

    toggle->click();
    clickChild();
    require(!details->isVisible() && !window.viewPtr()->isVisible() && tabs->currentIndex() == 0,
            "slice click forcibly opened the collapsed details panel");
    const auto content = text->toPlainText();
    require(content.startsWith(QStringLiteral("child\n")) && content.contains(QStringLiteral("PID 42")) &&
            content.contains(QStringLiteral("Elapsed (event timestamps)\n0.209 µs")) &&
            content.contains(QStringLiteral("Recorded duration (tracer)\n0.209 µs")) &&
            content.contains(QStringLiteral("0 · root")) && content.contains(QStringLiteral("1 · child")),
            "details did not show the selected call, measured times, and recorded stack");
    if (recorded) {
        require(content.contains(QStringLiteral("root+0x8 (0x1008)")) &&
                content.contains(QStringLiteral("arg0 = 0x123")) && content.contains(QStringLiteral("arg1 = 0x456")) &&
                content.contains(QStringLiteral("0xfffffffffffffffe")), "captured return site, arguments, or return bits are missing");
    } else {
        for (const auto &fieldName : {QStringLiteral("Return address"), QStringLiteral("Arguments (raw)"),
                                      QStringLiteral("Return value (raw)")})
            require(content.contains(fieldName + QStringLiteral("\nNot recorded")), "missing field was not labeled");
    }

    toggle->click();
    clickChild();
    require(details->isVisible() && text->viewport()->height() > 20 && tabs->currentIndex() == 2,
            "slice did not visibly activate the expanded details panel");
    if (testPreset) {
        auto *preset = details->findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-preset"));
        require(preset, "missing preset picker");
        waitFor([&] { return preset->currentText() == QStringLiteral("Default (alpha)") &&
                             text->toPlainText().contains(QStringLiteral("alpha.c:8")); }, "initial preset not applied");
        const auto *histo = graph->model()->histo();
        const auto low = histo->min, high = histo->max;
        preset->setCurrentText(QStringLiteral("slow"));
        preset->setCurrentText(QStringLiteral("beta"));
        waitFor([&] { return text->toPlainText().contains(QStringLiteral("beta.c:42")); }, "switched preset not applied");
        const auto updated = text->toPlainText();
        require(updated.contains(QStringLiteral("arg0 (fd) = 0x123")) && updated.contains(QStringLiteral("int child(int fd)")) &&
                updated.contains(QStringLiteral("root.c:18")) && !updated.contains(QStringLiteral("slow.c")),
                "preset metadata was stale or discarded captured values");
        require(histo->min == low && histo->max == high && proxy->mapToSource(table->currentIndex()).row() == 1 &&
                window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == 3,
                "preset switch changed the viewport, event selection or markers");
        preset->setCurrentText(QStringLiteral("No preset"));
        waitFor([&] { return text->toPlainText().contains(QStringLiteral("No source or prototype")); }, "No preset did not refresh metadata");
        require(text->toPlainText().contains(QStringLiteral("arg0 = 0x123")), "No preset should preserve raw arguments");
    }
    for (auto *button : details->findChildren<QPushButton *>())
        if (button->text() == QStringLiteral("Go to return event"))
            button->click();
    require(window.viewPtr()->isVisible() && proxy->mapToSource(table->currentIndex()).row() == 2,
            "return action did not show the original return event");
    tabs->setCurrentIndex(2);
    for (auto *button : details->findChildren<QPushButton *>())
        if (button->text() == QStringLiteral("Go to entry event"))
            button->click();
    require(window.viewPtr()->isVisible() && proxy->mapToSource(table->currentIndex()).row() == 1,
            "entry action did not show the original entry event");
    window.loadDataFile(file);
    require(text->toPlainText().startsWith(QStringLiteral("Select a function slice")), "old call details survived a reload");
    qInfo("PASS Function Details: stable palette, %s, measured timing, call stack, event navigation, and reload",
          testPreset ? "preset switch" : recorded ? "recorded values" : "absent values");
}
#endif
#endif
}

int main(int argc, char **argv)
{
    require(argc == 4, "usage: calltree-smoke PLUGIN FUNCTION-GRAPH.dat SCHED-ONLY.dat|--all-levels=N|--function-details=recorded|missing|preset");
    QTemporaryDir settings;
    require(settings.isValid(), "failed to create temporary settings directory");
    qputenv("XDG_CACHE_HOME", settings.path().toLocal8Bit());
    qputenv("XDG_CONFIG_HOME", settings.path().toLocal8Bit());
    const bool testPreset = QByteArray(argv[3]) == "--function-details=preset";
    if (testPreset) {
        const auto helperPath = settings.filePath(QStringLiteral("metadata-helper"));
        QFile helper(helperPath);
        require(helper.open(QIODevice::WriteOnly), "failed to create fixture metadata helper");
        helper.write(R"SCRIPT(#!/bin/sh
while IFS= read -r request; do
    id=${request#*\"id\":}
    id=${id%%,*}
    case "$request" in
        *'"op":"presets"'*) printf '%s\n' '{"id":0,"presets":["alpha","slow","beta"],"default":"alpha"}' ;;
        *'"preset":"slow"'*) sleep 0.1; printf '{"id":%s,"source":["child at slow.c:8"]}\n' "$id" ;;
        *'"preset":"beta"'*) printf '{"id":%s,"source":["child at beta.c:42"],"caller_source":["root at root.c:18"],"prototype":"int child(int fd)","argument_names":["fd"]}\n' "$id" ;;
        *'"preset":""'*) printf '{"id":%s}\n' "$id" ;;
        *) printf '{"id":%s,"source":["child at alpha.c:8"]}\n' "$id" ;;
    esac
done
)SCRIPT");
        helper.close();
        require(helper.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner),
                "failed to make fixture metadata helper executable");
        qputenv("FUNCGRAPH_FGREPORT", helperPath.toLocal8Bit());
        qunsetenv("FUNCGRAPH_KERNELSHARK_NO_PRESET");
    }
    QApplication app(argc, argv);
    KsMainWindow window;
    window.registerPlugins(QString::fromLocal8Bit(argv[1]));
#ifdef KS_HAS_TRACE_DETAILS
    window.resize(1440, 880);
#endif
    window.show();
    QTimer::singleShot(0, &window, [&] {
        window.loadDataFile(QString::fromLocal8Bit(argv[2]));
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        const auto option = QString::fromLocal8Bit(argv[3]);
        if (option.startsWith(QStringLiteral("--all-levels="))) {
            const int expected = option.mid(option.indexOf(QLatin1Char('=')) + 1).toInt();
            require(expected > 12, "all-levels test requires a fixture deeper than 12 levels");
            verifyAllLevels(window, expected);
            window.close();
            return;
        }
#ifdef KS_HAS_TRACE_DETAILS
        if (testPreset || option == QStringLiteral("--function-details=recorded") || option == QStringLiteral("--function-details=missing")) {
            verifyFunctionDetails(window, QString::fromLocal8Bit(argv[2]), !option.endsWith(QStringLiteral("=missing")), testPreset);
            window.close();
            return;
        }
#endif
#endif
#ifdef KS_HAS_TRACE_DETAILS
        auto *tabs = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
        auto *toggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
        auto *details = window.findChild<QWidget *>(QStringLiteral("trace-details"));
        auto *splitter = qobject_cast<QSplitter *>(window.centralWidget());
        require(tabs && toggle && details && splitter && splitter->count() == 2 && splitter->widget(1) == details &&
                tabs->count() == 3 && tabs->tabText(0) == QStringLiteral("Events") &&
                tabs->tabText(1) == QStringLiteral("Call Tree") && tabs->currentIndex() == 0 && window.viewPtr()->isVisible(),
                "expected the timeline and one shared tabbed details panel");
        const int expandedHeight = details->height();
        require(expandedHeight * 5 <= splitter->height() * 2, "details panel took too much of the initial view");
        toggle->click();
        QApplication::processEvents();
        require(!window.viewPtr()->isVisible() && tabs->isVisible() && details->height() < expandedHeight &&
                splitter->widget(0)->height() > expandedHeight, "collapsing details did not make space for the timeline");
        const QPoint eventsTab = tabs->tabRect(0).center();
        QMouseEvent tabDown(QEvent::MouseButtonPress, eventsTab, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent tabUp(QEvent::MouseButtonRelease, eventsTab, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(tabs, &tabDown);
        QApplication::sendEvent(tabs, &tabUp);
        QApplication::processEvents();
        require(window.viewPtr()->isVisible() && qAbs(details->height() - expandedHeight) <= 1,
                "clicking the current tab should reopen the details panel at its previous height");
        toggle->click();
#endif
        QAction *action = nullptr;
        for (auto *candidate : window.findChildren<QAction *>())
            if (candidate->text() == QStringLiteral("FuncGraph Call Tree"))
                action = candidate;
        require(action, "call-tree menu is missing");
        action->trigger();
        auto *panel = window.findChild<QWidget *>(QStringLiteral("funcgraph-call-tree"));
        require(panel && panel->isVisible(), "call-tree panel did not open");
#ifdef KS_HAS_TRACE_DETAILS
        require(details->isAncestorOf(panel) && tabs->currentIndex() == 1 && !window.viewPtr()->isVisible(),
                "the Tools action must open only the Call Tree tab");
#endif
        auto *tree = panel->findChild<QTreeWidget *>();
        auto *scope = panel->findChild<QComboBox *>();
        auto *summary = panel->findChild<QLabel *>(QStringLiteral("funcgraph-call-tree-summary"));
        require(tree && scope && summary, "expected panel widgets are missing");
        waitFor([&] { return !summary->text().isEmpty(); }, "call-tree summary was not initialized");
        if (!tree->topLevelItemCount())
            qWarning() << summary->text() << window.graphPtr()->glPtr()->model()->histo()->min
                       << window.graphPtr()->glPtr()->model()->histo()->max;
        require(tree->topLevelItemCount() > 0, "viewport contains no calls");

        qlonglong first = -1, last = -1;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            const auto *call = *it;
            if (call->parent() && call->data(0, exitRole).isValid() && call->text(1).endsWith(QStringLiteral("µs"))) {
                first = call->data(0, entryRole).toLongLong();
                last = call->data(0, exitRole).toLongLong();
                break;
            }
        }
        require(first >= 0 && last > first, "expected a complete nested call with a recorded duration");
        const auto *entry = window.traceDataStore()->rows()[first];
        window.markEntry(last, DualMarkerState::B);
        window.markEntry(first, DualMarkerState::A);
        waitFor([&] { return summary->text().startsWith(QStringLiteral("A–B range")) &&
            summary->text().contains(QStringLiteral("PID %1").arg(entry->pid)) && tree->currentItem() &&
            tree->currentItem()->data(0, entryRole).toLongLong() == first; }, "A/B scope or marker-to-tree selection failed");
        const QString rangeSummary = summary->text();
        window.graphPtr()->glPtr()->model()->zoomIn(0.25);
        for (int attempt = 0; attempt < 8; ++attempt) {
            QApplication::processEvents();
            QThread::msleep(15);
        }
        require(summary->text() == rangeSummary, "zoom changed the A/B analysis scope");

        scope->setCurrentIndex(1);
        waitFor([&] { return summary->text().contains(QStringLiteral("CPU %1").arg(entry->cpu)) &&
            !summary->text().contains(QStringLiteral("PID")) && findEntry(tree, first); }, "CPU selection did not follow the active marker");
        tree->setCurrentItem(findEntry(tree, first));
        for (auto *button : panel->findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("Go to return"))
                button->click();
        auto *table = window.viewPtr()->findChild<KsTableView *>();
        require(table, "event list not found");
        const auto *proxy = qobject_cast<QAbstractProxyModel *>(table->model());
        require(proxy && proxy->mapToSource(table->currentIndex()).row() == last, "tree did not select the exact return row");
        require(window.traceMarkers()->markerAPos() == first && window.traceMarkers()->markerBPos() == last,
                "jumping from the tree moved an A/B marker");

#ifdef KS_HAS_TIMELINE_KEYS
        verifyKeyboardNavigation(window, first, last);
        require(proxy->mapToSource(table->currentIndex()).row() == last, "keyboard navigation changed the selected event");
#endif

#ifdef KS_HAS_TASK_TRACK_EXTENSION
        auto *graph = window.graphPtr()->glPtr();
        expandTask(window, entry);
        auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
        require(depth && depth->isEnabled(), "call depth control unavailable for the function trace");
        require(depth->currentData().toInt() == 0, "Timeline did not default to all call levels");
        const auto allHeight = graph->taskExtensionHeight();
        depth->setCurrentIndex(depth->findData(1));
        require(graph->taskExtensionHeight() < allHeight, "compact view did not shrink the main graph");
        depth->setCurrentIndex(depth->findData(0));
        require(graph->taskExtensionHeight() == allHeight, "expanding depth did not restore space in the main graph");
        const int64_t beginCall = entry->ts, endCall = window.traceDataStore()->rows()[last]->ts;
        require(endCall > beginCall, "expected a nonzero elapsed call for the graph");
        const int64_t middle = beginCall + (endCall - beginCall) / 2;
        const auto image = showRange(graph, beginCall - (endCall - beginCall), endCall + (endCall - beginCall));
        QPoint hit;
        for (int pos = graph->taskExtensionRect().top() + 6; pos < graph->taskExtensionRect().bottom(); ++pos) {
            const QPoint point(xAt(graph, middle), pos);
            QToolTip::hideText();
            QHelpEvent hover(QEvent::ToolTip, point, graph->mapToGlobal(point));
            QApplication::sendEvent(graph, &hover);
            if (QToolTip::text().startsWith(findEntry(tree, first)->text(0) + QLatin1Char('\n'))) {
                hit = point;
                break;
            }
        }
        require(!hit.isNull(), "could not hover the expected function slice");
        const auto colorAt = [graph](const QImage &frame, const QPoint &point) {
            return frame.pixelColor(point * graph->devicePixelRatioF());
        };
        const auto color = colorAt(image, hit);
        require(color.saturation() > 35, "function slice was not painted in the framebuffer");
        const auto plot = graph->taskExtensionRect();
        require(colorAt(image, QPoint(plot.right() - 6, plot.top() - 4)).lightness() < 128,
                "the native task baseline disappeared when the extension was painted");
        const auto zoomed = showRange(graph, beginCall - 300, endCall + 300);
        hit.setX(xAt(graph, middle));
        require(color == colorAt(zoomed, hit), "function slice changed color when zooming");
#ifdef KS_HAS_TRACE_DETAILS
        tabs->setCurrentIndex(0);
        toggle->click();
        QApplication::processEvents();
        graph->setFocus();
        graph->grabFramebuffer();
        hit.setX(xAt(graph, middle));
        const auto *histo = graph->model()->histo();
        const auto beforeMin = histo->min, beforeMax = histo->max;
#endif
        mouse(graph, QEvent::MouseButtonPress, hit);
        mouse(graph, QEvent::MouseButtonRelease, hit);
        waitFor([&] { return proxy->mapToSource(table->currentIndex()).row() == first; }, "slice did not select the exact entry row");
        require(window.traceMarkers()->markerAPos() == first && window.traceMarkers()->markerBPos() == last,
                "clicking on the timeline moved A/B");
#ifdef KS_HAS_TRACE_DETAILS
        require(!window.viewPtr()->isVisible() && !panel->isVisible() && tabs->currentIndex() == 0 && graph->hasFocus() &&
                histo->min == beforeMin && histo->max == beforeMax, "slice click changed the panel, focus or viewport");
        toggle->click();
        require(window.viewPtr()->isVisible() && proxy->mapToSource(table->currentIndex()).row() == first,
                "the Events tab lost its selected row while collapsed");
        tabs->setCurrentIndex(1);
        waitFor([&] { return tree->currentItem() && tree->currentItem()->data(0, entryRole).toLongLong() == first; },
                "the Call Tree tab did not follow the slice selected while collapsed");
        require(histo->min == beforeMin && histo->max == beforeMax, "switching details tabs changed the viewport");
        qInfo("PASS trace details: single panel, collapse and restore, tab switching and selection without focus stealing");
#endif
        const auto *visible = graph->model()->histo();
        const auto oldSpan = visible->max - visible->min;
        showRange(graph, beginCall - oldSpan * 10, endCall + oldSpan * 10);
        hit.setX(xAt(graph, middle));
        const auto wideSpan = visible->max - visible->min;
        mouse(graph, QEvent::MouseButtonDblClick, hit);
        mouse(graph, QEvent::MouseButtonRelease, hit);
        require(visible->max - visible->min < wideSpan && window.traceMarkers()->markerAPos() == first &&
                window.traceMarkers()->markerBPos() == last, "double-click did not zoom without moving A/B");
        const auto preview = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT");
        if (!preview.isEmpty()) {
            QApplication::processEvents();
            require(graph->grabFramebuffer().save(preview + QStringLiteral(".graph.png")), "failed to save timeline framebuffer");
            require(window.screen()->grabWindow(window.winId()).save(preview), "failed to save timeline screenshot");
        }
#endif

        window.loadDataFile(QString::fromLocal8Bit(argv[3]));
        waitFor([&] { return summary->text().contains(QStringLiteral("No function calls found")); }, "tree did not refresh on file change");
        require(tree->topLevelItemCount() == 0, "old calls leaked into the scheduling-only trace");
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        require(!depth->isEnabled() && graph->taskExtensionHeight() > 0, "scheduling-only trace did not leave an off-CPU track");
        bool clickedReason = false;
        const auto *data = window.traceDataStore();
        for (ssize_t row = 0; row < data->size() && !clickedReason; ++row) {
            const auto *event = data->rows()[row];
            if (event->event_id < 0 || event->pid <= 0)
                continue;
            char *name = kshark_get_event_name(event);
            const bool reason = QString::fromLatin1(name).endsWith(QStringLiteral("sched_blocked_reason"));
            std::free(name);
            if (!reason)
                continue;
            auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
            task->setCurrentIndex(task->findData(QVariantList{int(event->stream_id), int(event->pid)}));
            showRange(graph, event->ts - 20000, event->ts + 20000);
            const QPoint point(xAt(graph, event->ts), graph->taskExtensionRect().top() + 6);
            QToolTip::hideText();
            QHelpEvent hover(QEvent::ToolTip, point, graph->mapToGlobal(point));
            QApplication::sendEvent(graph, &hover);
            if (!QToolTip::text().startsWith(QStringLiteral("Blocked · ")))
                continue;
            mouse(graph, QEvent::MouseButtonPress, point);
            mouse(graph, QEvent::MouseButtonRelease, point);
            waitFor([&] { return proxy->mapToSource(table->currentIndex()).row() == row; },
                    "blocked-reason segment did not select the original event");
#ifdef KS_HAS_TIMELINE_KEYS
            graph->setFocus();
            keyPress(Qt::Key_0);
            const auto *histo = graph->model()->histo();
            const auto full = histo->max - histo->min;
            keyPress(Qt::Key_F);
            require(histo->max - histo->min < full && histo->min <= event->ts && histo->max >= event->ts,
                    "F did not fit the picked wait after going back to the full trace");
#endif
            clickedReason = true;
        }
        require(clickedReason, "expected an observed blocked reason in the scheduling-only fixture");
        qInfo("PASS native timeline: depth, stable slice color, exact event clicks, A/B and scheduling-only fallback");
#endif
#ifdef KS_HAS_TIMELINE_KEYS
        qInfo("PASS keyboard navigation: cursor-anchored zoom, center fallback, pan, fit, selection and search focus");
#endif
        qInfo("PASS native call tree: pairing, marker and CPU scopes, exact navigation, reload");
        window.close();
    });
    return app.exec();
}
