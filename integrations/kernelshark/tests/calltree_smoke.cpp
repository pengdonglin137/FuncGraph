#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <tuple>
#include <vector>

#include <QAbstractProxyModel>
#include <QTabWidget>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDesktopServices>
#include <QDialog>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QErrorMessage>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QSignalSpy>
#include <QRegularExpression>
#include <QScreen>
#include <QSemaphore>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStatusBar>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUrl>

#include "KsMainWindow.hpp"
#include "KsPlugins.hpp"
#include "../preset.hpp"

class SourceUrlReceiver : public QObject {
    Q_OBJECT
public:
    QUrl opened;

public slots:
    void capture(const QUrl &url) { opened = url; }
};

namespace {
constexpr int entryRole = Qt::UserRole;
constexpr int exitRole = Qt::UserRole + 1;

class SmokeApplication : public QApplication {
public:
    using QApplication::QApplication;
    bool profileNotifications = false;

    bool notify(QObject *receiver, QEvent *event) override
    {
        if (QThread::currentThread() != thread() || !profileNotifications)
            return QApplication::notify(receiver, event);
        const auto type = event->type();
        const auto name = receiver->objectName();
        const auto widget = QByteArray(receiver->metaObject()->className());
        QElapsedTimer elapsed;
        elapsed.start();
        const bool result = QApplication::notify(receiver, event);
        if (elapsed.elapsed() >= 8)
            qInfo() << "Slow UI notification" << elapsed.nsecsElapsed() / 1.e6 << type << widget << name;
        return result;
    }
};

void require(bool condition, const char *message)
{
    if (!condition)
        qFatal("%s", message);
}

QList<QComboBox *> eventSearchCombos(QWidget *bar)
{
    auto combos = bar->findChildren<QComboBox *>();
    combos.removeAll(bar->findChild<QComboBox *>(QStringLiteral("trace-events-cpu")));
    combos.removeAll(bar->findChild<QComboBox *>(QStringLiteral("trace-events-type")));
    return combos;
}

void clickComboItem(QComboBox *combo, int item)
{
    combo->showPopup();
    auto *list = combo->view();
    const auto index = list->model()->index(item, 0);
    require(list->isVisible() && index.isValid(), "filter popup did not open");
    list->scrollTo(index);
    const auto point = list->visualRect(index).center();
    QMouseEvent press(QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &press);
    QApplication::sendEvent(list->viewport(), &release);
    require(combo->currentIndex() == item && !list->isVisible(), "mouse selection did not apply the filter");
}

void waitFor(const std::function<bool()> &condition, const char *message, int timeoutMs = 5000)
{
    if (condition())
        return;
    QEventLoop loop;
    QTimer check;
    check.setTimerType(Qt::PreciseTimer);
    QObject::connect(&check, &QTimer::timeout, &loop, [&] {
        if (condition())
            loop.quit();
    });
    QTimer::singleShot(timeoutMs, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    check.start(2);
    loop.exec();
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

void verifyEventTableNavigation(KsMainWindow &window)
{
    auto *table = window.viewPtr()->findChild<KsTableView *>();
    auto *markers = window.traceMarkers();
    auto *model = window.graphPtr()->glPtr()->model();
    const auto *histo = model->histo();
    const auto span = [histo] { return histo->max - histo->min; };
    require(table && table->isVisible() && table->model()->rowCount() > 1, "event table is empty or hidden");
    window.activateWindow();
    table->setFocus(Qt::MouseFocusReason);
    waitFor([&] { return table->hasFocus(); }, "event table did not receive focus");
    const auto index = table->model()->index(1, 0);
    table->scrollTo(index, QAbstractItemView::EnsureVisible);
    const auto point = table->visualRect(index).center();
    QMouseEvent press(QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(table->viewport(), &press);
    QApplication::sendEvent(table->viewport(), &release);
    require(table->currentIndex().row() == 1 && (markers->markerAPos() >= 0 || markers->markerBPos() >= 0),
            "event click did not select a row and set a marker");
    const auto selected = table->currentIndex();
    const auto markerA = markers->markerAPos(), markerB = markers->markerBPos();
    keyPress(Qt::Key_0, QStringLiteral("0"));
    const auto full = span();
    keyPress(Qt::Key_W, QStringLiteral("w"));
    require(span() < full, "W did not zoom after clicking an event");
    const auto zoomed = span(), start = histo->min;
    keyPress(Qt::Key_D, QStringLiteral("d"));
    require(histo->min > start, "D did not pan after clicking an event");
    keyPress(Qt::Key_S, QStringLiteral("s"));
    require(span() > zoomed && table->hasFocus() && table->currentIndex() == selected &&
            markers->markerAPos() == markerA && markers->markerBPos() == markerB,
            "timeline shortcut changed focus, event selection, or markers");
    const auto beforeHome = span(), homeStart = histo->min;
    keyPress(Qt::Key_Home);
    require(span() == beforeHome && histo->min == homeStart, "Home in Events unexpectedly moved the timeline");
    auto *search = window.viewPtr()->findChild<QLineEdit *>();
    require(search, "event search field not found");
    search->setFocus();
    search->clear();
    keyPress(Qt::Key_W, QStringLiteral("w"));
    require(search->text() == QStringLiteral("w") && span() == beforeHome, "timeline stole search input after selecting an event");
    qInfo("PASS event-table shortcuts after a real row click; event selection, markers and search input preserved");
}
#endif

#ifdef KS_HAS_TASK_TRACK_EXTENSION
void mouse(QWidget *widget, QEvent::Type type, const QPoint &point)
{
    QMouseEvent event(type, point, Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &event);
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

void requestTaskExpansion(KsMainWindow &window, int stream, int pid)
{
    QMenu context;
    window.graphPtr()->prepareTaskContextMenu(&context, stream, pid);
    require(context.actions().size() == 1 && context.actions().first()->text() == QStringLiteral("Expand FuncGraph Timeline"),
            "expand action missing from task context menu");
    context.actions().first()->trigger();
}

void expandTask(KsMainWindow &window, int stream, int pid, int timeoutMs = 5000)
{
    QElapsedTimer elapsed;
    elapsed.start();
    requestTaskExpansion(window, stream, pid);
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-status"));
    require(status && (status->text().startsWith(QStringLiteral("Finding tasks")) ||
                       status->text().startsWith(QStringLiteral("Indexing")) ||
                       window.graphPtr()->glPtr()->taskExtensionHeight() > 0), "no indexing feedback");
    auto *graph = window.graphPtr()->glPtr();
    waitFor([&] { return !graph->taskExtensionRect().isEmpty(); }, "task lanes did not render", timeoutMs);
#ifdef KS_HAS_TASK_EXTENSION_GEOMETRY
    auto *scroll = window.graphPtr()->findChild<QScrollArea *>();
    require(scroll && graph->taskExtensionTop() == graph->mapTo(scroll->widget(), graph->taskExtensionRect().topLeft()).y(),
            "layout and painted task lane positions differ");
#endif
    qInfo("Indexed stream %d, PID %d in %lld ms", stream, pid, static_cast<long long>(elapsed.elapsed()));
}

void expandTask(KsMainWindow &window, const kshark_entry *entry, int timeoutMs = 5000)
{
    expandTask(window, entry->stream_id, entry->pid, timeoutMs);
}

void verifyNativeIntervals()
{
    kshark_trace_histo histo{};
    histo.n_bins = 16;
    histo.bin_size = 1000;
    histo.min = 1000;
    histo.max = 17000;

    for (const int count : {2, 512}) {
        struct Events {
            std::vector<kshark_entry> entries;
            std::vector<kshark_data_field_int64> fields;
            std::vector<kshark_data_field_int64 *> rows;

            explicit Events(int count) : entries(2 * count + 3), fields(entries.size()), rows(entries.size())
            {
                for (size_t index = 0; index < rows.size(); ++index) {
                    fields[index].entry = &entries[index];
                    rows[index] = &fields[index];
                }
            }

            void fill(int count, int64_t first, int64_t second, int64_t edge, bool selectEdge)
            {
                entries.front().ts = 900;
                fields.front().field = 1;
                for (int offset = 0; offset < count; ++offset) {
                    entries[1 + offset].ts = first;
                    entries[1 + count + offset].ts = second;
                    fields[1 + offset].field = fields[1 + count + offset].field = (offset % 2 == 0);
                }
                entries[1 + 2 * count].ts = edge;
                fields[1 + 2 * count].field = selectEdge;
                entries.back().ts = 17100;
                fields.back().field = 1;
            }

            kshark_data_container container()
            {
                const auto size = ssize_t(rows.size());
                return {rows.data(), size, size, true};
            }
        } starts(count), ends(count);
        starts.fill(count, 1100, 8100, 8190, false);
        ends.fill(count, 5100, 16900, histo.max, true);
        auto startData = starts.container();
        auto endData = ends.container();
        KsPlot::PlotObjList shapes;
        KsCppArgV args{&histo, nullptr, &shapes};
        int checks = 0;
        const auto isApplicable = [&](kshark_data_container *events, ssize_t row) {
            ++checks;
            return events->data[row]->field != 0;
        };
        using Endpoints = std::pair<kshark_data_field_int64 *, kshark_data_field_int64 *>;
        std::vector<Endpoints> intervals;
        std::vector<std::vector<int>> bins;
        const auto record = [&](auto, auto positions, auto data, auto, auto) -> KsPlot::PlotObject * {
            intervals.emplace_back(data.at(0), data.at(1));
            bins.push_back(std::move(positions));
            return nullptr;
        };
        eventFieldIntervalPlot(&args, &startData, isApplicable, &endData, isApplicable, record, {0, 255, 0}, -1);
        require(bins == std::vector<std::vector<int>>{{0, 4}, {7, 15}} &&
                    intervals == std::vector<Endpoints>{{starts.rows[count - 1], ends.rows[count - 1]},
                                                        {starts.rows[2 * count - 1], ends.rows[2 * count + 1]}},
                "native interval bins changed the last matching event, tied endpoint, or right boundary");
        require(checks < 64, "native interval plotting scanned redundant events after finding the last match in a bin");

        const auto noStart = [](kshark_data_container *, ssize_t) { return false; };
        std::reverse(ends.rows.begin(), ends.rows.end());
        endData.sorted = false;
        checks = 0;
        intervals.clear();
        eventFieldIntervalPlot(&args, &startData, noStart, &endData, isApplicable, record, {0, 255, 0}, -1);
        require(!endData.sorted && checks == 0 && intervals.empty(),
                "native interval plotting sorted or scanned end events without a matching start");
    }
    qInfo("PASS native intervals: exact endpoints, clipped window, bounded bin scans and no work on unused end events");
}

struct IndexTiming { double firstFrameMs, longestGapMs; };

#ifdef KS_HAS_TASK_TIMELINE_POSITIONED_LAYOUT
class IndexPaintProbe : public QObject {
public:
    bool paintedOffscreen = false;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Paint) {
            auto *graph = static_cast<KsGLWidget *>(watched);
            const int top = graph->taskExtensionTop();
            const int relativeTop = top - graph->y();
            if (top >= 0 && (relativeTop >= graph->QWidget::height() ||
                    relativeTop + graph->taskExtensionHeight() <= 0))
                paintedOffscreen = true;
        }
        return false;
    }
};
#endif

IndexTiming measureTaskExpansion(KsMainWindow &window, int stream, int pid)
{
    auto *graph = window.graphPtr()->glPtr();
    bool settled = false;
    const auto nativeFrame = QObject::connect(graph, &QOpenGLWidget::frameSwapped, &window, [&] { settled = true; });
    graph->QWidget::update();
    waitFor([&] { return settled; }, "the native trace did not present its first frame before expansion");
    QObject::disconnect(nativeFrame);
    QElapsedTimer indexing;
    QTimer heartbeat;
    heartbeat.setInterval(2);
    heartbeat.setTimerType(Qt::PreciseTimer);
    qint64 previousTick = 0, longestGap = 0;
    const auto recordTick = [&](qint64 now) {
        longestGap = std::max(longestGap, now - previousTick);
        previousTick = now;
    };
    QObject::connect(&heartbeat, &QTimer::timeout, &window, [&] { recordTick(indexing.nsecsElapsed()); });
    bool painted = false;
    qint64 firstFrame = 0;
    const auto firstPaint = QObject::connect(graph, &KsGLWidget::paintTaskExtension, &window, [&] { painted = true; });
    const auto swap = QObject::connect(graph, &QOpenGLWidget::frameSwapped, &window, [&] {
        if (painted && !firstFrame) {
            firstFrame = indexing.nsecsElapsed();
            heartbeat.stop();
            recordTick(firstFrame);
        }
    });
    auto *application = static_cast<SmokeApplication *>(qApp);
    application->profileNotifications = qEnvironmentVariableIsSet("FG_TEST_INDEX_NOTIFICATIONS");
#ifdef KS_HAS_TASK_TIMELINE_POSITIONED_LAYOUT
    IndexPaintProbe indexPaint;
    graph->installEventFilter(&indexPaint);
#endif
    indexing.start();
    heartbeat.start();
    expandTask(window, stream, pid, 60000);
    waitFor([&] { return firstFrame > 0; }, "the FuncGraph Timeline did not present its first frame", 60000);
    QObject::disconnect(swap);
    QObject::disconnect(firstPaint);
    application->profileNotifications = false;
#ifdef KS_HAS_TASK_TIMELINE_POSITIONED_LAYOUT
    require(!indexPaint.paintedOffscreen, "first task expansion painted the lanes' offscreen layout before scrolling to them");
#endif
    return {firstFrame / 1.e6, longestGap / 1.e6};
}

void verifyDenseWaits(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    auto **rows = data->rows();
    require(data->size() >= 5000 && data->size() % 100 == 0,
            "expected the dense scheduling fixture");
    const auto timing = measureTaskExpansion(window, rows[0]->stream_id, 42);
    qInfo("Index %zd scheduling events: first frame %.1f ms, longest UI heartbeat gap %.1f ms",
          data->size(), timing.firstFrameMs, timing.longestGapMs);
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    const int64_t start = rows[0]->ts, bins = histo->n_bins;
    const auto span = rows[data->size() - 1]->ts - start;
    const int64_t nsPerBin = std::max<int64_t>(128, ((span + bins * 128 - 1) / (bins * 128)) * 128);
    showRange(graph, start, start + bins * nsPerBin);
    constexpr int samples = 21;
    std::array<qint64, samples> nativeTimings;
    for (auto &sample : nativeTimings) {
        QElapsedTimer elapsed;
        elapsed.start();
        graph->render();
        sample = elapsed.nsecsElapsed();
    }
    std::sort(nativeTimings.begin(), nativeTimings.end());
    qInfo("Dense native track preparation: p50 %.3f ms, p90 %.3f ms",
          nativeTimings[samples / 2] / 1e6, nativeTimings[samples * 9 / 10] / 1e6);
    const auto plot = graph->taskExtensionRect();
    require(histo->bin_size == nsPerBin && span >= nsPerBin * 2, "fixture is too short for the benchmark");
    auto *cpus = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    require(cpus && cpus->findData(0) >= 0 && cpus->findData(1) >= 0, "both scheduling CPUs must be selectable");

    const auto verifyCounts = [&](int cpuFilter) {
        cpus->setCurrentIndex(cpus->findData(cpuFilter));
        graph->grabFramebuffer();
        const auto phases = nsPerBin / 128 * (cpuFilter < 0 ? 6 : 3);
        for (int column : {0, 1}) {
            const QPoint point(plot.left() + column, plot.top() + 6);
            QHelpEvent hover(QEvent::ToolTip, point, graph->mapToGlobal(point));
            QApplication::sendEvent(graph, &hover);
            require(QToolTip::text() == QStringLiteral("%1 wait phases · click to zoom in").arg(phases),
                    "a dense wait column lost phases or counted hidden CPUs");
            QToolTip::hideText();
        }
    };
    QImage frame(plot.right() + 1, plot.bottom() + 1, QImage::Format_ARGB32_Premultiplied);
    for (int cpuFilter : {-1, 0, 1}) {
        verifyCounts(cpuFilter);
        std::array<qint64, samples> timings;
        for (auto &sample : timings) {
            QPainter painter(&frame);
            QElapsedTimer elapsed;
            elapsed.start();
            graph->paintTaskExtension(&painter, plot);
            sample = elapsed.nsecsElapsed();
        }
        std::sort(timings.begin(), timings.end());
        qInfo("Dense wait raster CPU %d: p50 %.3f ms, p90 %.3f ms", cpuFilter,
              timings[samples / 2] / 1e6, timings[samples * 9 / 10] / 1e6);
    }
    showRange(graph, start + 8, start + 8 + bins * nsPerBin);
    for (int cpuFilter : {-1, 0, 1})
        verifyCounts(cpuFilter);

    require(rows[1]->ts == start + 8 && rows[1]->cpu == 0, "expected a wake-up on CPU 0");
    window.revealTraceRow(1);
    const auto outline = [&](int cpuFilter) {
        cpus->setCurrentIndex(cpus->findData(cpuFilter));
        QPainter painter(&frame);
        graph->paintTaskExtension(&painter, plot);
        return frame.pixelColor(plot.left(), plot.top() + 2);
    };
    require(outline(-1) == Qt::black && outline(0) == Qt::black && outline(1) == QColor("#737373"),
            "a grouped wait lost its selection or highlighted the wrong CPU");
    qInfo("PASS dense waits: exact counts and CPU filtering on %lld records", static_cast<long long>(data->size()));
}

void verifyNativeScheduling(KsMainWindow &window, const QString &file)
{
    auto *store = window.findChild<KsDataStore *>();
    kshark_context *context = nullptr;
    require(store && store->size() == 8 && kshark_instance(&context), "expected the eight-event wait search fixture");
    const auto verifyStream = [&](int streamId) {
        auto *stream = kshark_get_data_stream(context, streamId);
        require(stream && stream->draw_handlers, "scheduling draw handlers are missing");
        std::vector<const kshark_entry *> rows;
        for (ssize_t row = 0; row < store->size(); ++row)
            if (store->rows()[row]->stream_id == streamId)
                rows.push_back(store->rows()[row]);
        require(rows.size() == 8, "scheduling fixture lost stream rows");
        kshark_trace_histo histo{};
        ksmodel_init(&histo);
        const auto startTime = rows.front()->ts - 4000;
        ksmodel_set_bining(&histo, 256, startTime, startTime + 256 * 4000);
        ksmodel_fill(&histo, store->rows(), store->size());
        KsPlot::Graph task;
        task.setModelPtr(&histo);
        task.setHeight(32);
        using Interval = std::tuple<int, int, int>;
        const auto check = [&](int pid, std::vector<Interval> expected) {
            KsPlot::PlotObjList shapes;
            KsCppArgV args{&histo, &task, &shapes};
            for (auto *handler = stream->draw_handlers; handler; handler = handler->next)
                handler->draw_func(args.toC(), streamId, pid, KSHARK_TASK_DRAW);
            std::vector<Interval> actual;
            for (auto *shape : shapes) {
                const std::unique_ptr<KsPlot::PlotObject> owned(shape);
                const auto *box = dynamic_cast<LatencyBox *>(shape);
                require(box && box->_data.size() == 2, "expected a scheduling latency box");
                const auto start = std::find(rows.cbegin(), rows.cend(), box->_data[0]->entry);
                const auto end = std::find(rows.cbegin(), rows.cend(), box->_data[1]->entry);
                require(start != rows.cend() && end != rows.cend(), "scheduler interval used another stream's event");
                actual.emplace_back(int(start - rows.cbegin()), int(end - rows.cbegin()), box->_color.g() ? 1 : 0);
            }
            std::sort(actual.begin(), actual.end());
            require(actual == expected, "native scheduler drew the wrong wakeup or runnable intervals");
        };
        check(42, {{2, 3, 1}, {4, 5, 0}, {6, 7, 0}});
        check(43, {{3, 4, 0}, {5, 6, 0}});
        check(99, {});
        ksmodel_clear(&histo);
    };
    verifyStream(store->rows()[0]->stream_id);
    window.appendDataFile(file);
    require(store->size() == 16, "could not append the scheduling fixture");
    for (int streamId : KsUtils::getStreamIdList(context))
        verifyStream(streamId);
    store->reload();
    require(store->size() == 16, "could not reload the scheduling fixture");
    for (int streamId : KsUtils::getStreamIdList(context))
        verifyStream(streamId);
    qInfo("PASS native scheduling intervals: original wake/runnable endpoints and stream identity after append and reload");
}

#ifdef KS_HAS_TRACE_DETAILS
QMenu *openSliceMenu(KsGLWidget *graph, const QPoint &point)
{
    graph->grabFramebuffer();
    QContextMenuEvent context(QContextMenuEvent::Mouse, point, graph->mapToGlobal(point));
    QApplication::sendEvent(graph, &context);
    auto *menu = graph->findChild<QMenu *>(QStringLiteral("funcgraph-timeline-slice-menu"));
    require(menu && menu->isVisible() && context.isAccepted(), "right-click did not open the slice menu");
    return menu;
}

QAction *sliceMenuAction(QMenu *menu, const QString &label)
{
    for (auto *action : menu->actions())
        if (action->text() == label)
            return action;
    return nullptr;
}

void chooseSliceAction(QMenu *menu, QAction *action)
{
    require(action && action->isEnabled(), "slice menu action missing or disabled");
    menu->hide();
    action->trigger();
}
#endif

void verifyRescheduleMarkers(KsMainWindow &window, const QString &mode)
{
    const auto *data = window.traceDataStore();
    const bool grouped = mode == QStringLiteral("grouped");
    const bool marked = mode == QStringLiteral("recorded");
    require(grouped ? data->size() > 4 : data->size() == 4, "expected root and child calls for the reschedule overlay");
    auto **rows = data->rows();
    expandTask(window, rows[1]);
    auto *graph = window.graphPtr()->glPtr();
    auto *view = window.findChild<QToolButton *>(QStringLiteral("funcgraph-timeline-view"));
    auto *toggle = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-reschedule-samples"));
    require(view && view->isVisible() && view->menu() && toggle && !toggle->isChecked(),
            "reschedule overlay must be accessible and off by default");
    const auto first = rows[0]->ts - 32, last = rows[data->size() - 1]->ts + 32;
    const auto entry = rows[1]->ts, returned = rows[2]->ts;
    const auto before = showRange(graph, first, last);
    const auto plot = graph->taskExtensionRect();
    constexpr int laneHeight = 23;
    const auto top = plot.top() + laneHeight * 2 + 2;
    const int bottom = top + laneHeight - 5;
    const QColor ink("#9a4b00");
    const auto at = [graph](const QImage &frame, int column, int line) {
        const auto scale = graph->devicePixelRatioF();
        return frame.pixelColor(qRound((column + .5) * scale - .5), qRound((line + .5) * scale - .5));
    };
    const auto *histo = graph->model()->histo();
    const auto bounds = std::make_pair(histo->min, histo->max);
    const auto markerA = window.traceMarkers()->markerAPos(), markerB = window.traceMarkers()->markerBPos();
    bool revealed = false;
    const auto reveal = QObject::connect(&window, &KsMainWindow::traceRowRevealed, &window, [&](size_t) { revealed = true; });
    view->menu()->popup(view->mapToGlobal(view->rect().bottomLeft()));
    require(view->menu()->actions().contains(toggle), "wide View menu does not offer the scheduling overlay");
    view->menu()->setActiveAction(toggle);
    QKeyEvent enable(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(view->menu(), &enable);
    require(toggle->isChecked() && !view->menu()->isVisible(), "View did not toggle the reschedule overlay");
    const auto frame = graph->grabFramebuffer();
    const int entryX = xAt(graph, entry);
    if (grouped) {
        require(at(frame, entryX, top + 2) == QColor("#737373") && at(frame, entryX, bottom - 2) == QColor("#737373"),
                "the overlay gave a grouped pixel the appearance of a single call's sample");
    } else {
        const int returnX = xAt(graph, returned) - 1;
        require(entryX + 8 < returnX && at(before, entryX, top + 2) != ink && at(before, returnX, bottom - 2) != ink,
                "fixture is too narrow or the overlay was painted before it was enabled");
        require((at(frame, entryX, top + 2) == ink) == marked && (at(frame, returnX, bottom - 2) == ink) == marked &&
                at(frame, (entryX + returnX) / 2, top + 2) != ink,
                "the overlay missed an endpoint, painted a continuous interval, or guessed an unknown bit");
        if (marked) {
            const QPoint center((entryX + returnX) / 2, (top + bottom) / 2);
            QHelpEvent hover(QEvent::ToolTip, center, graph->mapToGlobal(center));
            QApplication::sendEvent(graph, &hover);
            require(QToolTip::text().contains(QStringLiteral("Reschedule request sampled at entry and return")),
                    "tooltip did not explain both endpoint marks");
            QToolTip::hideText();
        }
    }
    require(!revealed && bounds == std::make_pair(histo->min, histo->max) &&
            window.traceMarkers()->markerAPos() == markerA && window.traceMarkers()->markerBPos() == markerB,
            "changing overlay unexpectedly altered event selection, viewport or markers");
    if (marked) {
        const auto clipped = showRange(graph, entry + 20, last);
        require(at(clipped, plot.left(), top + 2) != ink && at(clipped, xAt(graph, returned) - 1, bottom - 2) == ink,
                "an offscreen entry sample was painted at the clipped edge");
    }
    toggle->setChecked(false);
    require(showRange(graph, first, last) == before, "disabling the overlay did not restore the original raster");
    QObject::disconnect(reveal);
    qInfo("PASS reschedule overlay (%s): marks, grouping or unknown flags, viewport and selection", qPrintable(mode));
}

void verifyZoomPrecision(KsMainWindow &window, bool compilerSuffix)
{
    const auto *data = window.traceDataStore();
    require(data->size() >= 4, "expected a root call and a short child");
    auto **rows = data->rows();
    const auto start = rows[1]->ts, end = rows[2]->ts;
    const auto duration = end - start;
    require(duration == 6 || duration == 48, "expected a synthetic 6 ns or 48 ns call");
    const auto name = duration == 6 ? QStringLiteral("child") : QStringLiteral("child_with_a_long_kernel_symbol");
    const auto rawName = compilerSuffix ? name + QStringLiteral(".isra.3.constprop.2.llvm.deadbeef.cold") : name;
    expandTask(window, rows[1]);
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    auto *markers = window.traceMarkers();
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    window.activateWindow();
    graph->setFocus(Qt::TabFocusReason);
    waitFor([&] { return graph->hasFocus(); }, "timeline did not receive focus");
    const auto markerA = markers->markerAPos(), markerB = markers->markerBPos();
    const auto traceMiddle = rows[0]->ts + (rows[data->size() - 1]->ts - rows[0]->ts) / 2;
    const auto bins = int64_t(histo->n_bins);
    showRange(graph, traceMiddle - bins * 8, traceMiddle + bins * 8);
    const int anchorBin = int(bins / 3);
    const QPoint anchor(graph->taskExtensionRect().left() + anchorBin, graph->visibleRegion().boundingRect().center().y());
    QCursor::setPos(graph->mapToGlobal(anchor));
    waitFor([&] { return QApplication::widgetAt(QCursor::pos()) == graph; }, "cursor did not reach the timeline");
    const auto anchorTime = histo->min + anchorBin * histo->bin_size;
    for (int attempt = 0; histo->bin_size > 1 && attempt < 24; ++attempt) {
        const auto previous = histo->bin_size;
        keyPress(Qt::Key_W, QStringLiteral("w"), attempt > 0);
        require(histo->bin_size < previous, "keyboard zoom stalled above 1 ns per bin");
        require(histo->min + anchorBin * histo->bin_size == anchorTime, "zoom did not hold the cursor time");
    }
    require(histo->bin_size == 1, "keyboard zoom did not reach 1 ns per bin");
    const auto minimum = histo->min;
    keyPress(Qt::Key_Plus, QStringLiteral("+"));
    require(histo->bin_size == 1 && histo->min == minimum, "zoom drifted at maximum magnification");
    showRange(graph, traceMiddle - bins * 4, traceMiddle + bins * 4);
    for (int attempt = 0; histo->bin_size > 1 && attempt < 8; ++attempt) {
        const auto previous = histo->bin_size;
        graph->model()->zoomIn(.05, anchorBin);
        require(histo->bin_size < previous, "small zoom step stalled after bin rounding");
    }
    require(histo->bin_size == 1, "small zoom steps did not reach 1 ns per bin");

    constexpr int laneHeight = 23;
    window.graphPtr()->scrollToTaskExtensionLane(2 * laneHeight + laneHeight / 2);
    QApplication::processEvents();
    const auto narrow = showRange(graph, rows[0]->ts, rows[0]->ts + bins);
    if (const auto screenshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !screenshot.isEmpty())
        require(narrow.save(screenshot), "could not save the short-call timeline framebuffer");
    const auto plot = graph->taskExtensionRect();
    const int childTop = plot.top() + 2 * laneHeight + 2;
    const auto colorAt = [&](const QImage &frame, int xpos, int ypos) {
        const auto scale = graph->devicePixelRatioF();
        return frame.pixelColor(qRound((xpos + .5) * scale - .5), qRound((ypos + .5) * scale - .5));
    };
    const auto hasNameInk = [&](const QImage &frame, int firstX, int stopX) {
        const auto ratio = graph->devicePixelRatioF();
        for (int xpos = qRound(firstX * ratio); xpos < qRound(stopX * ratio); ++xpos)
            for (int ypos = qRound((childTop + 2) * ratio); ypos < qRound((childTop + laneHeight - 6) * ratio); ++ypos)
                if (frame.pixelColor(xpos, ypos).lightness() < 160)
                    return true;
        return false;
    };
    const int childEnd = xAt(graph, end);
    const int nameWidth = graph->fontMetrics().horizontalAdvance(name);
    require(hasNameInk(narrow, childEnd + 1, childEnd + 4) &&
            hasNameInk(narrow, childEnd + 5 + nameWidth - 12, childEnd + 5 + nameWidth),
            "short call did not show its full label in the free lane space at maximum zoom");
    require(colorAt(narrow, childEnd + 2, childTop + 2) == QColor("#f6f8fb"),
            "the short call's label changed the rendered slice width");
    const auto nearRightEdge = showRange(graph, end + 10 - bins, end + 10);
    const int childStart = xAt(graph, start);
    require(plot.right() - xAt(graph, end) < 12 &&
            hasNameInk(nearRightEdge, childStart - 4, childStart - 1) &&
            hasNameInk(nearRightEdge, childStart - 5 - nameWidth, childStart - 5 - nameWidth + 12),
            "short call near the right edge did not put its name in the gap to its left");
    const auto expectLabelTip = [&](const QPoint &point) {
        QHelpEvent event(QEvent::ToolTip, point, graph->mapToGlobal(point));
        QApplication::sendEvent(graph, &event);
        require(QToolTip::text().startsWith(rawName + QLatin1Char('\n')) &&
                QToolTip::text().contains(QString::number(duration / 1000., 'f', 3)),
                "an outside label did not show its call's name and duration");
        QToolTip::hideText();
    };
    expectLabelTip(QPoint(childStart - 5 - nameWidth / 2, childTop + 8));

    constexpr int coarseScale = 12;
    const auto coarse = showRange(graph, rows[0]->ts, rows[0]->ts + bins * coarseScale);
    const int coarseEnd = xAt(graph, end);
    require(histo->bin_size == coarseScale && coarseEnd - xAt(graph, start) < nameWidth &&
            hasNameInk(coarse, coarseEnd + 5 + nameWidth - 12, coarseEnd + 5 + nameWidth),
            "short call with a free lane was hidden at the coarser scale");
    require(!hasNameInk(coarse, coarseEnd + 5 + nameWidth + 3, coarseEnd + 5 + nameWidth + 35),
            "the canvas label drew text past the clean function name");

    const auto closeUp = showRange(graph, rows[0]->ts, rows[0]->ts + bins * 4);
    const int closeUpEnd = xAt(graph, end);
    require(hasNameInk(closeUp, closeUpEnd + 5 + nameWidth - 12, closeUpEnd + 5 + nameWidth),
            "short call did not show its full label before hitting the zoom limit");
    const QPoint hitPoint(xAt(graph, start), childTop + (laneHeight - 4) / 2);
    QHelpEvent initialTip(QEvent::ToolTip, hitPoint, graph->mapToGlobal(hitPoint));
    QApplication::sendEvent(graph, &initialTip);
    require(QToolTip::text().startsWith(rawName + QLatin1Char('\n')), "the short call lost its raw symbol in the tooltip");
    QToolTip::hideText();
    const QPoint labelPoint(closeUpEnd + 5 + nameWidth / 2, hitPoint.y());
    expectLabelTip(labelPoint);
    mouse(graph, QEvent::MouseButtonPress, labelPoint);
    mouse(graph, QEvent::MouseButtonRelease, labelPoint);
    waitFor([&] { return window.viewPtr()->selectedRow() == 1; }, "clicking an outside label did not select its call");
    graph->grabFramebuffer();
    auto *returnView = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-return-view"));
    require(returnView && !returnView->isVisible(), "clicking an individual call saved a return view");
    const auto beforeDoubleClick = std::make_pair(histo->min, histo->max);
    mouse(graph, QEvent::MouseButtonDblClick, labelPoint);
    mouse(graph, QEvent::MouseButtonRelease, labelPoint);
    require(histo->bin_size == 1 && histo->min <= start && histo->max >= end,
            "double-click fit did not use the full precision for a short call");
    const auto image = graph->grabFramebuffer();
    const int left = xAt(graph, start), right = xAt(graph, end);
    require(right - left == duration, "fit changed the effective slice duration");
    require(colorAt(image, right + 10, childTop + 2) == QColor(0x24, 0x32, 0x46),
            "selected short call did not get an out-of-slice name label");
    const QPoint slicePoint(left + 2, hitPoint.y());
    QHelpEvent tip(QEvent::ToolTip, slicePoint, graph->mapToGlobal(slicePoint));
    QApplication::sendEvent(graph, &tip);
    require(QToolTip::text().startsWith(rawName + QLatin1Char('\n')) &&
            QToolTip::text().contains(QString::number(duration / 1000., 'f', 3)),
            "short call lost its exact-duration tooltip");
    QToolTip::hideText();
    require(markers->markerAPos() == markerA && markers->markerBPos() == markerB,
            "zooming and selecting the short call moved the A/B markers");
    require(returnView->isVisible(), "double-click did not save the starting view");
    returnView->trigger();
    require(!returnView->isVisible() && beforeDoubleClick == std::make_pair(histo->min, histo->max) &&
            markers->markerAPos() == markerA && markers->markerBPos() == markerB,
            "back from double-click did not restore the original range or keep A/B");
#ifdef KS_HAS_TRACE_DETAILS
    const auto callPoint = [&] {
        return QPoint(xAt(graph, start), graph->taskExtensionRect().top() + 2 * laneHeight + 8);
    };
    ssize_t revealed = -1;
    const auto reveal = QObject::connect(&window, &KsMainWindow::traceRowRevealed, graph, [&](size_t row) { revealed = row; });
    showRange(graph, rows[0]->ts, rows[0]->ts + bins * 4);
    const auto beforeMenuFit = std::make_pair(histo->min, histo->max);
    auto *menu = openSliceMenu(graph, labelPoint);
    require(revealed < 0 && histo->bin_size == 4, "right-click changed the selected event or zoom");
    chooseSliceAction(menu, sliceMenuAction(menu, QStringLiteral("Fit this interval")));
    require(histo->bin_size == 1 && histo->min <= start && histo->max >= end && revealed < 0,
            "Fit this interval did not zoom to the call without changing selection");
    require(returnView->isVisible(), "Fit this interval did not save the starting view");
    returnView->trigger();
    require(!returnView->isVisible() && beforeMenuFit == std::make_pair(histo->min, histo->max) && revealed < 0,
            "return from Fit this interval did not restore the range or preserve selection");
    graph->grabFramebuffer();
    menu = openSliceMenu(graph, callPoint());
    chooseSliceAction(menu, sliceMenuAction(menu, QStringLiteral("Copy function name")));
    require(QApplication::clipboard()->text() == rawName && revealed < 0, "Copy did not use the raw symbol");
    auto *toggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    require(toggle && details && details->isVisible(), "expected the selected call details");
    toggle->click();
    require(!details->isVisible(), "could not collapse details before opening the menu");
    menu = openSliceMenu(graph, callPoint());
    chooseSliceAction(menu, sliceMenuAction(menu, QStringLiteral("Show Selection Details")));
    require(details->isVisible() && revealed == 1, "explicit menu action did not open the collapsed details for this call");
    menu = openSliceMenu(graph, callPoint());
    auto *eventsAction = sliceMenuAction(menu, QStringLiteral("Original events"));
    require(eventsAction && eventsAction->menu(), "call menu is missing its original events");
    auto *events = eventsAction->menu();
    require(sliceMenuAction(events, QStringLiteral("Entry event")), "no entry event in the call menu");
    const auto beforeReturnEvent = std::make_pair(histo->min, histo->max);
    chooseSliceAction(menu, sliceMenuAction(events, QStringLiteral("Return event")));
    require(window.viewPtr()->isVisible() && revealed == 2 && markers->markerAPos() == markerA &&
            markers->markerBPos() == markerB && !returnView->isVisible() &&
            beforeReturnEvent == std::make_pair(histo->min, histo->max),
            "an in-view return event picked the wrong row, moved A/B or created a view jump");
#ifdef KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN
    auto *eventTable = window.viewPtr()->eventTable();
    auto *backFromEvent = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    require(eventTable->hasFocus() && backFromEvent && backFromEvent->isVisible(),
            "opening a slice event did not focus Events or offer a return to the open details");
    QTest::keyClick(eventTable, Qt::Key_Left, Qt::AltModifier);
    require(details->isVisible() && backFromEvent->isHidden() && revealed == 2 &&
            beforeReturnEvent == std::make_pair(histo->min, histo->max),
            "returning to slice details changed the raw row or viewport");
    window.showTraceDetailsTab(window.viewPtr());
#endif
    menu = openSliceMenu(graph, callPoint());
    auto *staleAction = sliceMenuAction(menu, QStringLiteral("Show Selection Details"));
    auto *staleMarkerAction = sliceMenuAction(menu, QStringLiteral("Set A/B to this interval"));
    require(staleAction && staleMarkerAction, "slice menu action missing");
    showRange(graph, rows[0]->ts + 10000, rows[0]->ts + 10000 + bins);
    require(!menu->isVisible(), "the slice menu stayed open after the viewport changed");
    staleAction->trigger();
    staleMarkerAction->trigger();
    require(window.viewPtr()->isVisible() && revealed == 2 && markers->markerAPos() == markerA && markers->markerBPos() == markerB,
            "the old menu acted on a slice after the viewport changed");
    showRange(graph, start + 1, start + 1 + bins);
    const auto clipped = std::make_pair(histo->min, histo->max);
    require(clipped.first > start, "slice marker test did not clip the entry endpoint");
    const auto mode = markers->getState();
    int notifications = 0;
    const auto markerChange = QObject::connect(markers, &KsDualMarkerSM::markersChanged, graph, [&] { ++notifications; });
    menu = openSliceMenu(graph, QPoint(xAt(graph, start + 2), graph->taskExtensionRect().top() + 2 * laneHeight + 8));
    chooseSliceAction(menu, sliceMenuAction(menu, QStringLiteral("Set A/B to this interval")));
    require(markers->markerAPos() == 1 && markers->markerBPos() == 2 && markers->getState() == mode && notifications == 1 &&
            !markers->markerA().isVisible() && clipped == std::make_pair(histo->min, histo->max) &&
            window.viewPtr()->isVisible() && window.viewPtr()->selectedRow() == 2 && revealed == 2,
            "setting the call interval did not preserve the selected event, viewport and active marker");
    QObject::disconnect(markerChange);
    menu = openSliceMenu(graph, QPoint(xAt(graph, start + 2), graph->taskExtensionRect().top() + 2 * laneHeight + 8));
    eventsAction = sliceMenuAction(menu, QStringLiteral("Original events"));
    require(eventsAction && eventsAction->menu(), "clipped call is missing original events");
    chooseSliceAction(menu, sliceMenuAction(eventsAction->menu(), QStringLiteral("Entry event")));
    require(revealed == 1 && window.viewPtr()->selectedRow() == 1 && histo->min <= start && histo->max >= start &&
            returnView->isVisible() && markers->markerA().isVisible(),
            "opening a clipped call entry did not reveal the exact row and marker or save the view");
#ifdef KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN
    require(eventTable->hasFocus() && backFromEvent->isHidden(),
            "opening a clipped event from Events lost focus or invented a details origin");
#endif
    returnView->trigger();
    require(!returnView->isVisible() && clipped == std::make_pair(histo->min, histo->max) &&
            window.viewPtr()->isVisible() && window.viewPtr()->selectedRow() == 1 &&
            markers->markerAPos() == 1 && markers->markerBPos() == 2 && !markers->markerA().isVisible(),
            "returning from a clipped event did not restore the viewport independently of Events and A/B");
    QObject::disconnect(reveal);
    qInfo("PASS call slice menu: exact fit, full name, raw-event focus and returns, clipped interval markers, and stale-action guard");
#endif
    qInfo("PASS timeline zoom precision: strict progress to 1 ns/bin, stable cursor and markers, interactive short-call labels");
}

void verifyCrampedLabels(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    auto **rows = data->rows();
    require(data->size() >= 8 && rows[3]->ts - rows[1]->ts == 96 && rows[2]->ts - rows[1]->ts == 6,
            "expected a lane with three 6 ns calls 96 ns apart");
    expandTask(window, rows[1]);
    auto *graph = window.graphPtr()->glPtr();
    constexpr int laneHeight = 23;
    window.graphPtr()->scrollToTaskExtensionLane(2 * laneHeight + laneHeight / 2);
    const auto bins = int64_t(graph->model()->histo()->n_bins);
    const int top = graph->taskExtensionRect().top() + 2 * laneHeight + 2;
    const auto ratio = graph->devicePixelRatioF();
    const auto background = QColor("#f6f8fb");
    for (const int scale : {1, 2}) {
        const auto start = rows[1]->ts - 12 * scale;
        const auto frame = showRange(graph, start, start + bins * scale);
        const auto pixel = [&](int xpos, int ypos) {
            return frame.pixelColor(qRound((xpos + .5) * ratio - .5), qRound((ypos + .5) * ratio - .5));
        };
        for (const int row : {1, 3}) {
            const int end = xAt(graph, rows[row + 1]->ts);
            const int next = xAt(graph, rows[row + 2]->ts);
            bool prefix = false;
            for (int xpos = end + 8; xpos < next - 5; ++xpos)
                for (int ypos = top + 2; ypos < top + laneHeight - 6; ++ypos)
                    prefix = prefix || pixel(xpos, ypos).lightness() < 160;
            require(prefix, "long function name was hidden instead of elided in the gap");
            for (int xpos = next - 4; xpos < next; ++xpos)
                for (int ypos = top + 2; ypos < top + laneHeight - 6; ++ypos)
                    require(pixel(xpos, ypos) == background, "side label ran into the neighboring call");
        }
        const QPoint point(xAt(graph, rows[3]->ts), top + (laneHeight - 4) / 2);
        QHelpEvent tip(QEvent::ToolTip, point, graph->mapToGlobal(point));
        QApplication::sendEvent(graph, &tip);
        require(QToolTip::text().startsWith(QStringLiteral("child_with_a_long_kernel_symbol\n")),
                "eliding the label lost the full name in the tooltip");
        QToolTip::hideText();
    }
    const auto first = rows[1]->ts - 12;
    showRange(graph, first, first + bins);
    const auto select = [&](const QPoint &point, ssize_t row, const char *failure) {
        mouse(graph, QEvent::MouseButtonPress, point);
        mouse(graph, QEvent::MouseButtonRelease, point);
        waitFor([&] { return window.viewPtr()->selectedRow() == row; }, failure);
    };
    select(QPoint(xAt(graph, rows[2]->ts) + 12, top + 8), 1, "an elided label did not select its call");
    const auto selected = graph->grabFramebuffer();
    const int neighbor = xAt(graph, rows[3]->ts) + 2;
    require(selected.pixelColor(qRound((neighbor + .5) * ratio - .5), qRound((top + 2.5) * ratio - .5)) == QColor("#243246"),
            "fixture did not place the selected badge across the neighboring call");
    select(QPoint(neighbor, top + 8), 3, "an overlapping selected label intercepted a real slice");
    qInfo("PASS cramped slice labels: elision, untouched gaps, full tooltips, and slice priority over an overlapping label");
}

void verifyTiedCalls(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    const auto *entry = data->rows()[1];
    const auto stamp = entry->ts;
    constexpr int groupSize = 15;
    constexpr int laneHeight = 23;
    require(data->size() > groupSize * 2 && data->rows()[groupSize * 2]->ts == stamp,
            "expected 15 calls at one timestamp");
    expandTask(window, entry);
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    const auto bins = int64_t(histo->n_bins);
    auto *markers = window.traceMarkers();
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    const auto markerA = markers->markerAPos(), markerB = markers->markerBPos();
    size_t revealed = 0;
    const auto trackReveal = QObject::connect(&window, &KsMainWindow::traceRowRevealed, &window,
        [&](size_t row) { revealed = row; });
    auto *cpus = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    require(cpus && cpus->findData(0) >= 0, "the group CPU filter is missing");
    const auto open = [&] {
        graph->grabFramebuffer();
        const QPoint point(xAt(graph, stamp), graph->taskExtensionRect().top() + 2 * laneHeight + laneHeight / 2);
        QHelpEvent hover(QEvent::ToolTip, point, graph->mapToGlobal(point));
        QApplication::sendEvent(graph, &hover);
        require(QToolTip::text() == QStringLiteral("15 calls · click to choose a call"),
                "the tied group suggested zoom instead of selection");
        const auto bounds = std::make_pair(histo->min, histo->max);
        mouse(graph, QEvent::MouseButtonPress, point);
        mouse(graph, QEvent::MouseButtonRelease, point);
        QMenu *menu = nullptr;
        waitFor([&] {
            menu = graph->findChild<QMenu *>(QStringLiteral("funcgraph-timeline-group-menu"));
            return menu && menu->isVisible();
        }, "clicking the tied group did not open the call list");
        require(bounds == std::make_pair(histo->min, histo->max), "opening the call list changed the time window");
        return menu;
    };
    const auto findAction = [](QMenu *menu, const QString &prefix) -> QAction * {
        for (auto *action : menu->actions())
            if (action->isEnabled() && action->text().startsWith(prefix))
                return action;
        return nullptr;
    };
    const auto traceStart = data->rows()[0]->ts;
    showRange(graph, traceStart, traceStart + bins * 4);
    window.graphPtr()->scrollToTaskExtensionLane(2 * laneHeight + laneHeight / 2);
    QApplication::processEvents();
    require(histo->bin_size > 1, "expected a coarser view before inspecting the tied group");
    auto *menu = open();
    auto *staleChoice = findAction(menu, QStringLiteral("1. child"));
    require(staleChoice, "the first original call was not listed");
    cpus->setCurrentIndex(cpus->findData(0));
    require(!menu->isVisible(), "changing the CPU filter left the stale call list open");
    staleChoice->trigger();
    require(!revealed, "an action from the old filter selected an event");

    showRange(graph, traceStart, traceStart + bins);
    require(histo->bin_size == 1, "expected a 1 ns per bin view");
    menu = open();
    auto *more = findAction(menu, QStringLiteral("More calls"));
    require(more && !findAction(menu, QStringLiteral("14.")), "the first page did not bound the list");
    menu->setActiveAction(more);
    QKeyEvent nextPage(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(menu, &nextPage);
    waitFor([&] { return menu->isVisible() && findAction(menu, QStringLiteral("Previous calls")); },
            "could not page through the calls");
    auto *choice = findAction(menu, QStringLiteral("14. boundary"));
    require(choice && choice->text().contains(QStringLiteral("0 ns · CPU 0")), "the final page did not retain duration and CPU");
    const auto bounds = std::make_pair(histo->min, histo->max);
    menu->setActiveAction(choice);
    QKeyEvent selectCall(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(menu, &selectCall);
    waitFor([&] { return revealed == 27 && !menu->isVisible(); }, "the call did not select its exact entry row");
#ifdef KS_HAS_TRACE_DETAILS
    auto *title = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    require(title && title->isVisible() && title->text().contains(QStringLiteral("boundary")),
            "the chosen call did not open its function details");
#endif
    require(bounds == std::make_pair(histo->min, histo->max) && markers->markerAPos() == markerA && markers->markerBPos() == markerB,
            "choosing one tied call changed the time window or A/B markers");
    const auto image = graph->grabFramebuffer();
    const int groupPixel = xAt(graph, stamp);
    const int badgeTop = graph->taskExtensionRect().top() + 2 * laneHeight + 2;
    const auto colorAt = [&](int xpos, int ypos) {
        const auto scale = graph->devicePixelRatioF();
        return image.pixelColor(qRound((xpos + .5) * scale - .5), qRound((ypos + .5) * scale - .5));
    };
    require(colorAt(groupPixel, badgeTop + 2) == QColor("#737373") &&
            colorAt(groupPixel + 10, badgeTop + 2) == QColor("#243246"),
            "selecting a tied call did not label the original, unexpanded group");
    QObject::disconnect(trackReveal);
    qInfo("PASS tied calls: exact-timestamp drill-down at both scales, bounded pages, exact event, filter invalidation");
}

void verifyAllLevels(KsMainWindow &window, int expected, [[maybe_unused]] bool verifyReading = false)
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
    QPoint painted;
    for (int column = plot.left(); column <= plot.right(); ++column) {
        const auto color = frame.pixelColor(QPoint(column, laneCenter) * graph->devicePixelRatioF());
        if (color == QColor("#737373") || (color.saturation() > 35 && color.lightness() > 128)) {
            painted = QPoint(column, laneCenter);
            break;
        }
    }
    require(!painted.isNull(), "the deepest lane did not paint any call slices");
    qInfo("PASS native timeline: all %d levels, compact view, and scrolling", expected);
#ifdef KS_HAS_TRACE_DETAILS
    if (verifyReading) {
        auto *panel = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
        auto *stack = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-stack"));
        auto *sourcePage = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details-source-page"));
        auto *toggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
        auto *locate = window.findChild<QToolButton *>(QStringLiteral("funcgraph-selection-locate"));
        auto *filterHint = window.findChild<QLabel *>(QStringLiteral("funcgraph-selection-filter-hint"));
        auto *showFiltered = window.findChild<QToolButton *>(QStringLiteral("funcgraph-selection-show-filtered"));
        auto *cpus = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
        require(panel && tabs && stack && sourcePage && toggle && locate && locate->isHidden() && filterHint && showFiltered && cpus &&
                !filterHint->isVisible() && !showFiltered->isVisible(), "stack reading or empty selection UI is missing");
        mouse(graph, QEvent::MouseButtonPress, painted);
        mouse(graph, QEvent::MouseButtonRelease, painted);
        waitFor([&] { return panel->isVisible(); }, "no details for the deep boundary call");
        tabs->setCurrentWidget(stack->parentWidget());
        require(stack->toPlainText().contains(QStringLiteral("boundary")), "deep boundary call was not in the stack");
        auto *bar = stack->verticalScrollBar();
        waitFor([&] { return bar->maximum() > 100 && bar->value() == bar->maximum(); }, "new call did not reveal its selected frame");
        const auto readingPosition = bar->maximum() / 3;
        bar->setValue(readingPosition);
        tabs->setCurrentIndex(0);
        tabs->setCurrentWidget(stack->parentWidget());
        require(bar->value() == readingPosition, "returning to the stack reset the reading position");
        toggle->click();
        window.showTraceDetailsTab(panel);
        require(stack->isVisible() && bar->value() == readingPosition, "reopening details reset the stack position");
        const auto wide = window.size();
        window.resize(840, wide.height());
        waitFor([&] { return tabs->indexOf(sourcePage) >= 0; }, "stack did not switch to the narrow layout");
        require(tabs->currentWidget() == stack->parentWidget() && bar->value() == readingPosition, "narrow layout reset the stack position");
        window.resize(wide);
        waitFor([&] { return tabs->indexOf(sourcePage) < 0; }, "stack did not restore the wide layout");
        require(tabs->currentWidget() == stack->parentWidget() && bar->value() == readingPosition, "wide layout reset the stack position");
        qInfo("PASS stack reading: reveal the newly selected frame, preserve manual scroll across tabs, collapse and resize");

        auto *table = window.viewPtr()->findChild<KsTableView *>();
        const auto *proxy = table ? qobject_cast<QAbstractProxyModel *>(table->model()) : nullptr;
        require(proxy, "could not check the original event selection");
        const auto selectedRow = [&] { return proxy->mapToSource(table->currentIndex()).row(); };
        std::vector<ssize_t> boundary;
        for (ssize_t row = 0; row < data->size(); ++row) {
            int64_t recordedDepth = -1;
            if (kshark_read_event_field_int(data->rows()[row], "depth", &recordedDepth) == 0 && recordedDepth == expected - 1)
                boundary.push_back(row);
        }
        require(boundary.size() == 2, "fixture must have exactly one deepest call");
        const auto *histo = graph->model()->histo();
        window.markEntry(ssize_t(0), DualMarkerState::A);
        window.markEntry(data->size() - 1, DualMarkerState::B);
        window.revealTraceRow(0);
        window.resize(640, wide.height());
        waitFor([&] { return tabs->indexOf(sourcePage) >= 0 && locate->isVisible(); }, "Locate missing in compact details");
        require(locate->toolButtonStyle() == Qt::ToolButtonTextOnly && panel->width() <= 660 &&
                panel->rect().contains(locate->mapTo(panel, locate->rect().bottomRight())),
                "Locate did not fit the compact header");
        const auto start = data->rows()[0]->ts;
        showRange(graph, start, start + int64_t(histo->n_bins) * 2);
        const auto away = histo->max;
        auto *returnView = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-return-view"));
        require(returnView && !returnView->isVisible(), "return point appeared before a view jump");
        const auto *first = data->rows()[boundary.front()], *last = data->rows()[boundary.back()];
        require(away < first->ts && selectedRow() == 0, "fixture did not pan away with an independent event selected");
        depth->setCurrentIndex(depth->findData(4));
        require(filterHint->isVisible() && filterHint->text().contains(QStringLiteral("depth")) &&
                !filterHint->text().contains(QStringLiteral("CPU")) && showFiltered->isVisible(),
                "details did not explain the active depth filter");
        locate->click();
        require(histo->max == away && depth->currentData().toInt() == 4 && !returnView->isVisible() &&
                window.statusBar()->currentMessage().contains(QStringLiteral("filter hides")),
                "Locate changed the viewport or depth filter for a hidden call");
        const int separateCpu = first->cpu ? 0 : 1;
        require(cpus->findData(separateCpu) >= 0, "fixture needs a CPU that did not run the inspected call");
        cpus->setCurrentIndex(cpus->findData(separateCpu));
        QApplication::processEvents();
        require(filterHint->text().contains(QStringLiteral("CPU %1").arg(first->cpu)) &&
                filterHint->text().contains(QStringLiteral("depth")) && panel->width() <= 660 &&
                panel->rect().contains(showFiltered->mapTo(panel, showFiltered->rect().bottomRight())),
                "combined filter hint or reveal action did not fit the narrow details pane");
        if (const auto screenshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !screenshot.isEmpty())
            require(window.screen()->grabWindow(window.winId()).save(screenshot + QStringLiteral(".filtered.png")),
                    "could not capture the compact filter hint");
        scroll->verticalScrollBar()->setValue(0);
        const auto currentReadingPosition = bar->value();
        window.activateWindow();
        waitFor([&] { return window.isActiveWindow(); }, "could not activate the window before using Locate");
        const auto beforeLocate = std::make_pair(histo->min, histo->max);
        const int beforeLocateScroll = scroll->verticalScrollBar()->value();
        bool presented = false;
        const auto present = QObject::connect(graph, &QOpenGLWidget::frameSwapped, &window, [&] { presented = true; });
        showFiltered->click();
        waitFor([&] { return presented; }, "Show on timeline did not present an updated timeline");
        QObject::disconnect(present);
        require(cpus->currentData().toInt() == first->cpu && depth->currentData().toInt() == 0 &&
                !filterHint->isVisible() && !showFiltered->isVisible(),
                "Show on timeline did not remove only the blocking filters or clear its hint");
        graph->grabFramebuffer();
        const QPoint restored(xAt(graph, first->ts), graph->taskExtensionRect().top() + expected * laneHeight + laneHeight / 2);
        require(histo->min <= first->ts && histo->max >= last->ts && histo->max > away && graph->hasFocus() &&
                scroll->viewport()->rect().contains(graph->mapTo(scroll->viewport(), restored)),
                "Locate did not bring the selected call's time and depth back into view");
        require(tabs->currentWidget() == stack->parentWidget() && bar->value() == currentReadingPosition && selectedRow() == 0 &&
                window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == data->size() - 1,
                "Locate changed the details reading position, Events selection, or A/B markers");
        require(!window.statusBar()->currentMessage().contains(QStringLiteral("filter hides")),
                "Locate left a stale filter warning after revealing the call");
        if (const auto screenshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !screenshot.isEmpty())
            require(window.screen()->grabWindow(window.winId()).save(screenshot), "could not capture the compact Locate button");
        require(returnView->isVisible(), "Locate did not save the range and vertical scroll");
        returnView->trigger();
        require(!returnView->isVisible() && beforeLocate == std::make_pair(histo->min, histo->max) &&
                scroll->verticalScrollBar()->value() == beforeLocateScroll &&
                cpus->currentData().toInt() == first->cpu && depth->currentData().toInt() == 0 &&
                tabs->currentWidget() == stack->parentWidget() && bar->value() == currentReadingPosition && selectedRow() == 0 &&
                window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == data->size() - 1,
                "return from Locate changed filters, reading state, selection or markers");
        qInfo("PASS Locate and filter hint: compact header, opt-in CPU/depth adjustment and preserved reading state");

#ifdef KS_HAS_TIMELINE_SELECTION_FIT
        stack->setFocus(Qt::TabFocusReason);
        waitFor([&] { return stack->hasFocus(); }, "Call Stack did not receive keyboard focus");
        require(graph->zoomToTimeRange(start, start + int64_t(histo->n_bins) * 8),
                "could not set the timeline range for Call Stack keyboard navigation");
        const auto beforePan = histo->min, beforeZoom = histo->bin_size;
        keyPress(Qt::Key_D, QStringLiteral("d"));
        require(histo->min > beforePan, "D did not pan while reading Call Stack");
        keyPress(Qt::Key_W, QStringLiteral("w"));
        require(histo->bin_size < beforeZoom, "W did not zoom while reading Call Stack");
        const auto beforeReadingKeys = std::make_pair(histo->min, histo->max);
        const int beforePageDown = bar->value();
        keyPress(Qt::Key_PageDown);
        require(beforeReadingKeys == std::make_pair(histo->min, histo->max) && bar->value() > beforePageDown,
                "Page Down did not remain a Call Stack reading key");
        keyPress(Qt::Key_Home);
        keyPress(Qt::Key_Left);
        require(beforeReadingKeys == std::make_pair(histo->min, histo->max), "reading keys in Call Stack moved the timeline");
        bar->setValue(currentReadingPosition);
        showRange(graph, start, start + int64_t(histo->n_bins) * 2);
        scroll->verticalScrollBar()->setValue(0);
        depth->setCurrentIndex(depth->findData(4));
        const auto hiddenRange = std::make_pair(histo->min, histo->max);
        keyPress(Qt::Key_F, QStringLiteral("f"));
        require(hiddenRange == std::make_pair(histo->min, histo->max) && stack->hasFocus() &&
                window.statusBar()->currentMessage().contains(QStringLiteral("filter hides")) && !returnView->isVisible(),
                "F in Call Stack did not honor the current depth filter");
        depth->setCurrentIndex(depth->findData(0));
        const int beforeFitScroll = scroll->verticalScrollBar()->value();
        keyPress(Qt::Key_F, QStringLiteral("f"));
        graph->grabFramebuffer();
        const QPoint fittedFromStack(xAt(graph, first->ts), graph->taskExtensionRect().top() + expected * laneHeight + laneHeight / 2);
        require(histo->max > away && histo->min <= first->ts && histo->max >= last->ts && stack->hasFocus() &&
                scroll->viewport()->rect().contains(graph->mapTo(scroll->viewport(), fittedFromStack)) &&
                tabs->currentWidget() == stack->parentWidget() && bar->value() == currentReadingPosition && selectedRow() == 0 &&
                window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == data->size() - 1,
                "F in Call Stack did not fit the call independently of the Events row or changed reading state");
        require(returnView->isVisible(), "F did not save a return view");
        returnView->trigger();
        require(hiddenRange == std::make_pair(histo->min, histo->max) && !returnView->isVisible() &&
                scroll->verticalScrollBar()->value() == beforeFitScroll && selectedRow() == 0 &&
                tabs->currentWidget() == stack->parentWidget() && bar->value() == currentReadingPosition &&
                window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == data->size() - 1,
                "return from F did not restore the viewport or preserve reading position, selected event and markers");
        qInfo("PASS timeline keys in Selection Details: pan, zoom, fit, scroll and preserved focus");

        window.showTraceDetailsTab(window.viewPtr());
        window.revealTraceRow(boundary.back());
        table->setFocus(Qt::TabFocusReason);
        waitFor([&] { return table->hasFocus(); }, "Events did not receive focus for selection fit");
        showRange(graph, start, start + int64_t(histo->n_bins) * 2);
        depth->setCurrentIndex(depth->findData(4));
        const auto awayRange = std::make_pair(histo->min, histo->max);
        keyPress(Qt::Key_F, QStringLiteral("f"));
        require(awayRange == std::make_pair(histo->min, histo->max) && table->hasFocus() &&
                window.statusBar()->currentMessage().contains(QStringLiteral("filter hides")),
                "F fitted A/B instead of explaining that the inspected call was hidden");
        depth->setCurrentIndex(depth->findData(0));
        scroll->verticalScrollBar()->setValue(0);
        keyPress(Qt::Key_F, QStringLiteral("f"));
        graph->grabFramebuffer();
        const QPoint fitted(xAt(graph, first->ts), graph->taskExtensionRect().top() + expected * laneHeight + laneHeight / 2);
        require(histo->min > start && histo->min <= first->ts && histo->max >= last->ts && table->hasFocus() &&
                selectedRow() == boundary.back() && scroll->viewport()->rect().contains(graph->mapTo(scroll->viewport(), fitted)),
                "F in Events did not fit and reveal the same inspected call from its return record");
        window.revealTraceRow(0);
        keyPress(Qt::Key_F, QStringLiteral("f"));
        require(histo->min <= start && histo->max >= data->rows()[data->size() - 1]->ts &&
                selectedRow() == 0 && table->hasFocus() && window.traceMarkers()->markerAPos() == 0 &&
                window.traceMarkers()->markerBPos() == data->size() - 1,
                "unrelated event did not restore A/B fit or preserve its selection and focus");
        qInfo("PASS shared F: Events fits the inspected return, reveals its depth, honors filters and falls back to A/B");
#endif
    }
#endif
}

void verifyLateTask(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    require(data->size() > 2000004 && data->rows()[0]->pid != 42 && data->rows()[data->size() - 1]->pid == 42,
            "fixture must put task 42 beyond the old two-million-row limit");
    const auto *entry = data->rows()[data->size() - 1];
    auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    require(task && !task->count(), "late task test requires a cold catalog");
    QElapsedTimer elapsed;
    qint64 catalogNs = 0;
    const auto watchCatalog = QObject::connect(task->model(), &QAbstractItemModel::modelReset, &window, [&] {
        if (task->count() > 0 && !catalogNs)
            catalogNs = elapsed.nsecsElapsed();
    });
    QEventLoop settle;
    QTimer::singleShot(75, &settle, &QEventLoop::quit);
    settle.exec();
    elapsed.start();
    expandTask(window, entry);
    QObject::disconnect(watchCatalog);
    require(catalogNs > 0 && task->currentData().toList().value(1).toInt() == 42,
            "catalog did not publish or select the late task");
    qInfo("Late task from %lld rows: catalog %.1f ms, lanes %.1f ms",
          static_cast<long long>(data->size()), catalogNs / 1.e6, elapsed.nsecsElapsed() / 1.e6);
    const auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    require(depth && depth->currentText() == QStringLiteral("All levels (2)"), "late task or its complete calls were omitted");
    qInfo("PASS full-file discovery and indexing: task and calls past row 2,000,000");
}

void verifyTimelineNotice(KsMainWindow &window, bool slow)
{
    auto *banner = window.findChild<QFrame *>(QStringLiteral("funcgraph-timeline-index-banner"));
    auto *notice = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-index-notice"));
    auto *cancel = window.findChild<QPushButton *>(QStringLiteral("funcgraph-timeline-cancel-indexing"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-status"));
    auto *tasks = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *cpus = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    auto *toolbar = window.findChild<QToolBar *>(QStringLiteral("funcgraph-timeline-toolbar"));
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    const auto *data = window.traceDataStore();
    auto *graph = window.graphPtr()->glPtr();
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
    auto *toolbarToggle = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-toggle"));
    require(toolbarToggle && toolbarToggle->isEnabled() && !toolbarToggle->isChecked(),
            "the timeline toolbar button did not start off");
#endif
    require(banner && notice && cancel && status && tasks && cpus && toolbar && find && data->size() > 0 &&
            banner->isHidden() && notice->testAttribute(Qt::WA_TransparentForMouseEvents),
            "the timeline notice must start hidden and leave mouse input to the graph");
    window.resize(640, window.height());
    const int stream = data->rows()[0]->stream_id;
    window.graphPtr()->addTaskPlot(stream, 42);
    if (!slow)
        window.graphPtr()->addTaskPlot(stream, 7);
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    auto *markers = window.traceMarkers();
    const auto savedMarkers = std::make_pair(markers->markerAPos(), markers->markerBPos());
    const auto selected = window.viewPtr()->selectedRow();
    QTest::qWait(35);
    QMenu context;
    window.graphPtr()->prepareTaskContextMenu(&context, stream, slow ? 42 : 7);
    require(context.actions().size() == 1, "no task expansion action for the notice fixture");
    const auto *histo = graph->model()->histo();
    context.actions().first()->trigger();
    QApplication::processEvents();
    const auto view = std::make_pair(histo->min, histo->max);
    const auto bins = histo->n_bins;
    require(banner->isHidden(), "timeline notice flashed before the delay elapsed");
    if (slow) {
        waitFor([&] { return notice->isVisible(); }, "a slow task did not show progress inside the timeline", 15000);
        require(!find->isEnabled() && !notice->text().isEmpty() && graph->taskExtensionHeight() == 0,
                "pending progress exposed stale lanes or search");
    } else {
        waitFor([&] { return notice->isVisible() && notice->text().startsWith(QStringLiteral("No complete calls or off-CPU waits")); },
                "the incomplete task did not explain why it has no lanes");
        require(!find->isEnabled() && graph->taskExtensionHeight() == 0, "an empty task should not allocate blank FuncGraph lanes");
    }
    const auto *surface = banner->parentWidget();
    const auto *ruler = window.graphPtr()->findChild<QWidget *>(QStringLiteral("trace-time-ruler"));
    QApplication::processEvents();
    require(surface && ruler && surface->rect().contains(banner->geometry()) &&
            banner->geometry().bottom() < ruler->mapTo(surface, QPoint()).y(),
            "the notice clipped or covered the timestamp ruler");
    require(cancel->isVisible() == slow && (!slow || banner->rect().contains(cancel->geometry())) &&
            status->toolTip() == notice->text(), "cancel affordance or toolbar tooltip did not match the banner state");
    require(!cpus->isEnabled() && cpus->currentText() == QStringLiteral("All CPUs"),
            "the CPU picker was blank or showed stale choices before lanes were available");
    if (const auto screenshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !screenshot.isEmpty()) {
        notice->repaint();
        require(window.screen()->grabWindow(window.winId()).save(screenshot), "could not save the timeline notice screenshot");
    }
    if (slow) {
        QTest::mouseClick(cancel, Qt::LeftButton);
        require(!toolbar->isVisible() && banner->isHidden(), "cancelling the timeline left progress on screen");
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
        require(toolbarToggle->isEnabled() && !toolbarToggle->isChecked(), "cancelling did not release the toolbar button");
#endif
        QTest::qWait(150);
        require(banner->isHidden() && graph->taskExtensionHeight() == 0, "cancelled indexing published a stale notice or lanes");
        require(savedMarkers == std::make_pair(markers->markerAPos(), markers->markerBPos()) &&
                window.viewPtr()->selectedRow() == selected, "cancelling indexing changed the Events selection or markers");
        expandTask(window, stream, 42, 15000);
    } else {
        const int completeTask = tasks->findData(QVariantList{stream, 42});
        require(completeTask >= 0, "the fixture must include a task with complete calls");
        tasks->setCurrentIndex(completeTask);
        waitFor([&] { return !graph->taskExtensionRect().isEmpty(); }, "switching from an empty task did not render calls");
    }
    require(banner->isHidden() && find->isEnabled(), "ready task left the notice visible or search disabled");
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
    require(toolbarToggle->isChecked(), "expansion from the task menu did not check the toolbar button");
#endif
    if (view != std::make_pair(histo->min, histo->max))
        qWarning() << "Timeline notice range" << view << std::make_pair(histo->min, histo->max) << "bins" << bins << histo->n_bins;
    require(view == std::make_pair(histo->min, histo->max), "timeline notice changed the time window");
    qInfo("PASS timeline notice (%s): unobstructed feedback and appropriate actions in a narrow window", slow ? "progress" : "empty");
}

#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
void verifyAppendDiscovery(KsMainWindow &window, const QString &trace)
{
    const auto *data = window.traceDataStore();
    const auto rows = data->size();
    require(rows >= 1000000, "append discovery benchmark needs a million event rows");
    const auto *entry = data->rows()[0];
    expandTask(window, entry, 30000);
    const auto *graph = window.graphPtr()->glPtr();
    auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    require(task && task->count() == 2 && depth && depth->isEnabled(), "expected two function tasks in one stream");
    const auto chosen = task->currentData();
    const auto depthText = depth->itemText(0);
    const auto *model = task->model();
    QElapsedTimer elapsed;
    qint64 catalogNs = 0;
    const auto reset = QObject::connect(model, &QAbstractItemModel::modelReset, &window, [&] {
        if (task->count() == 4 && !catalogNs)
            catalogNs = elapsed.nsecsElapsed();
    });
    window.appendDataFile(trace);
    require(data->size() == 2 * rows && data->rowOf(entry) >= 0, "the fixture did not append a second stream");
    elapsed.start();
    waitFor([&] { return catalogNs && !graph->taskExtensionRect().isEmpty() && depth->isEnabled(); },
            "task choices or restored lanes did not appear after append", 30000);
    QObject::disconnect(reset);
    const auto choices = task->count();
    require(choices == 4 && task->currentData() == chosen && depth->itemText(0) == depthText,
            "task discovery merged distinct streams or changed the restored task's call depth");
    qInfo("PASS append discovery: %zd rows; catalog %.1f ms, restored lanes %.1f ms after file load",
          data->size(), catalogNs / 1.e6, elapsed.nsecsElapsed() / 1.e6);
}
#endif

void verifyTimeRuler(KsMainWindow &window)
{
    auto *traceGraph = window.graphPtr();
    auto *graph = traceGraph->glPtr();
    auto *ruler = traceGraph->findChild<QWidget *>(QStringLiteral("trace-time-ruler"));
    auto *scroll = traceGraph->findChild<QScrollArea *>();
    require(ruler && ruler->isVisible() && scroll && !scroll->isAncestorOf(ruler), "time ruler is not outside the track scroll area");
    const auto *data = window.traceDataStore();
    expandTask(window, data->rows()[0]);
    auto *bar = scroll->verticalScrollBar();
    waitFor([&] { return bar->maximum() > 0; }, "deep trace does not scroll");
    const auto *histo = graph->model()->histo();
    const auto readTicks = [&](const QImage &image) {
        const int tickRow = qRound((ruler->height() - 5) * image.devicePixelRatio());
        const auto tickColor = ruler->palette().color(QPalette::Mid).rgb();
        std::vector<std::pair<int, int>> ticks;
        for (int column = 0; column < image.width(); ++column) {
            if (image.pixel(column, tickRow) != tickColor)
                continue;
            if (ticks.empty() || ticks.back().second + 1 != column)
                ticks.emplace_back(column, column);
            else
                ticks.back().second = column;
        }
        return ticks;
    };
    const auto tickCenter = [](const std::pair<int, int> &ink) { return (ink.first + ink.second) / 2.0; };
    const auto tickIsAligned = [&] {
        const auto image = ruler->grab().toImage();
        const auto plot = graph->taskExtensionRect();
        const auto left = ruler->mapFromGlobal(graph->mapToGlobal(plot.topLeft())).x();
        const auto ticks = readTicks(image);
        const auto ratio = image.devicePixelRatio();
        return !plot.isEmpty() && ticks.size() >= 2 &&
            qAbs(tickCenter(ticks.front()) - left * ratio) <= 1.0 &&
            qAbs(tickCenter(ticks.back()) - (left + plot.width()) * ratio) <= 1.0;
    };
    const auto readGrid = [&] {
        const auto image = ruler->grab().toImage();
        const auto ratio = image.devicePixelRatio();
        const int left = ruler->mapFromGlobal(graph->mapToGlobal(QPoint(graph->timePlotLeft(), 0))).x();
        const int right = left + histo->n_bins;
        const int labelEnd = qRound((ruler->height() - 9) * ratio);
        const int labelGap = qRound(ruler->fontMetrics().horizontalAdvance(QLatin1Char('0')) * ratio);
        const auto background = ruler->palette().color(QPalette::Base).rgb();
        require(qRound(right * ratio) < image.width(), "ruler plot extends outside its viewport");
        std::vector<std::pair<int, int>> labels;
        for (int column = qRound(left * ratio); column < qRound(right * ratio); ++column) {
            bool ink = false;
            for (int row = 0; row < labelEnd && !ink; ++row)
                ink = image.pixel(column, row) != background;
            if (!ink)
                continue;
            if (labels.empty() || column - labels.back().second >= labelGap)
                labels.emplace_back(column, column);
            else
                labels.back().second = column;
        }
        const auto ticks = readTicks(image);
        require(labels.size() >= 2 && ticks.size() == labels.size() + 2,
                "expected separate labels and one tick per label between the ruler endpoints");
        require(qAbs(tickCenter(ticks.front()) - left * ratio) <= 1.0 &&
                qAbs(tickCenter(ticks.back()) - right * ratio) <= 1.0, "ruler endpoints are not aligned with the plot");
        std::vector<std::pair<int64_t, int64_t>> times;
        for (size_t index = 0; index < labels.size(); ++index) {
            const auto pixel = tickCenter(ticks[index + 1]);
            require(labels[index].first <= pixel && labels[index].second >= pixel,
                    "ruler labels overlapped or did not align with their ticks");
            const int firstColumn = qCeil((pixel - 1) / ratio);
            const int lastColumn = qFloor((pixel + 1) / ratio);
            times.emplace_back(histo->min + (firstColumn - left) * histo->bin_size,
                               histo->min + (lastColumn - left + 1) * histo->bin_size);
        }
        return times;
    };
    bar->setValue(0);
    QApplication::processEvents();
    graph->grabFramebuffer();
    require(tickIsAligned(), "the ruler does not align with the start of the function tracks");
    const auto rulerPosition = ruler->mapToGlobal(QPoint());
    const auto trackPosition = graph->mapToGlobal(graph->taskExtensionRect().topLeft());
    const auto top = ruler->grab().toImage();
    bar->setValue(bar->maximum());
    QApplication::processEvents();
    require(graph->mapToGlobal(graph->taskExtensionRect().topLeft()).y() < trackPosition.y() &&
            ruler->mapToGlobal(QPoint()) == rulerPosition &&
            ruler->grab().toImage() == top && tickIsAligned(), "scrolling moved the ruler or changed its time labels");
    const auto last = data->size() - 1;
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(last, DualMarkerState::B);
    const auto plot = graph->taskExtensionRect();
    const int bin = plot.width() / 4;
    const auto beforeZoom = ruler->grab().toImage();
    const auto span = histo->max - histo->min;
    const auto timeAtBin = [&] { return histo->min + bin * histo->bin_size; };
    const auto timeBefore = timeAtBin();
    const auto anchor = ruler->mapFromGlobal(graph->mapToGlobal(QPoint(plot.left() + bin, 0)));
    const auto pointer = ruler->mapToGlobal(QPoint(anchor.x(), ruler->height() / 2));
    window.activateWindow();
    graph->setFocus(Qt::TabFocusReason);
    QCursor::setPos(pointer);
    waitFor([&] { return QApplication::widgetAt(pointer) == ruler; }, "pointer did not reach the ruler");
    QKeyEvent zoom(QEvent::KeyPress, Qt::Key_W, Qt::NoModifier, QStringLiteral("w"));
    QApplication::sendEvent(graph, &zoom);
    const auto zoomed = ruler->grab().toImage();
    require(histo->max - histo->min < span && qAbs(timeAtBin() - timeBefore) <= plot.width() && zoomed != beforeZoom,
            "zoom did not respect the ruler pointer or update its time labels");
    require(window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == last,
            "using the ruler moved the A/B markers");
    QCursor::setPos(window.mapToGlobal(QPoint(0, 0)));
    window.resize(1100, 720);
    QApplication::processEvents();
    graph->grabFramebuffer();
    require(ruler->width() * ruler->devicePixelRatioF() < top.width() && tickIsAligned(), "the ruler and plot diverged after resizing the window");
    window.resize(840, 720);
    QApplication::processEvents();
    const auto begin = data->rows()[0]->ts - 1000;
    const auto end = data->rows()[0]->ts + 15000;
    showRange(graph, begin, end);
    if (const auto screenshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !screenshot.isEmpty())
        require(ruler->grab().save(screenshot), "could not save the time ruler screenshot");
    const auto beforePan = readGrid();
    const auto binSize = histo->bin_size;
    const auto leftBeforePan = histo->min;
    const auto spanBeforePan = histo->max - histo->min;
    showRange(graph, begin + 1311, end + 1311);
    const auto afterPan = readGrid();
    require(histo->min > leftBeforePan && histo->bin_size == binSize && histo->max - histo->min == spanBeforePan,
            "ruler pan did not move the window at a fixed zoom");
    const auto common = std::count_if(beforePan.begin(), beforePan.end(), [&](const auto &tick) {
        return std::any_of(afterPan.begin(), afterPan.end(), [&](const auto &other) {
            return tick.first < other.second && other.first < tick.second;
        });
    });
    require(common >= 2, "tick timestamps shifted when panning at the same zoom");
    qInfo("Ruler pan: %zu and %zu labeled ticks, %td stayed on the same timestamps", beforePan.size(), afterPan.size(), common);
    const auto cueHasInk = [&] {
        const auto image = ruler->grab().toImage();
        const auto ratio = image.devicePixelRatio();
        const auto background = ruler->palette().color(QPalette::Base).rgb();
        const auto left = ruler->mapFromGlobal(graph->mapToGlobal(QPoint(graph->timePlotLeft(), 0))).x();
        for (int row = qCeil((ruler->height() - 8) * ratio); row < image.height(); ++row)
            for (int column = qRound(8 * ratio); column < qRound((left - 2) * ratio); ++column)
                if (image.pixel(column, row) != background)
                    return true;
        return false;
    };
    const auto rulerHeight = ruler->height();
    const int64_t bins = histo->n_bins;
    showRange(graph, begin, begin + bins * 2);
    require(!cueHasInk(), "maximum zoom cue appeared before the zoom limit");
    showRange(graph, begin, begin + bins);
    require(histo->bin_size == 1 && cueHasInk() && ruler->height() == rulerHeight && tickIsAligned(),
            "maximum zoom cue was missing or changed the ruler geometry");
    if (const auto screenshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !screenshot.isEmpty())
        require(ruler->grab().save(screenshot + QStringLiteral(".max.png")), "could not save maximum zoom screenshot");
    showRange(graph, begin, begin + bins * 2);
    require(!cueHasInk(), "maximum zoom cue did not disappear after zooming out");
    qInfo("PASS time ruler: pinned during scroll, anchored zoom, aligned ticks across pan, and visible zoom limit");
}

void verifyCursorTime(KsMainWindow &window, const QString &file)
{
    auto *traceGraph = window.graphPtr();
    auto *graph = traceGraph->glPtr();
    auto *ruler = traceGraph->findChild<QWidget *>(QStringLiteral("trace-time-ruler"));
    const auto *data = window.traceDataStore();
    require(ruler && ruler->isVisible() && data->size() > 1, "expected a visible ruler and a trace");
    expandTask(window, data->rows()[0]);
    const auto *histo = graph->model()->histo();
    auto *markers = window.traceMarkers();
    const auto last = data->size() - 1;
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(last, DualMarkerState::B);
    window.resize(840, 720);
    window.activateWindow();
    graph->setFocus(Qt::TabFocusReason);
    QApplication::processEvents();
    auto *readout = ruler->findChild<QLabel *>(QStringLiteral("funcgraph-timeline-cursor-time"));
    auto *line = graph->findChild<QWidget *>(QStringLiteral("funcgraph-timeline-hover-line"));
    require(readout && line && readout->testAttribute(Qt::WA_TransparentForMouseEvents), "cursor time overlay is missing or interactive");
    const auto origin = data->rows()[0]->ts;
    const auto expectedTime = [](int64_t ns) {
        return QString::number(ns / 1000000000) + QLatin1Char('.') +
            QString::number(ns % 1000000000).rightJustified(9, QLatin1Char('0')) + QStringLiteral(" s");
    };
    const auto move = [](QWidget *target, const QPoint &position, Qt::MouseButtons buttons = Qt::NoButton) {
        QMouseEvent event(QEvent::MouseMove, position, Qt::NoButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(target, &event);
    };
    const auto expectReadout = [&](int column, int64_t time) {
        require(readout->isVisible() && readout->text() == expectedTime(time) && line->isVisible() &&
                line->x() == graph->timePlotLeft() + column && ruler->rect().contains(readout->geometry()),
                "cursor readout, line, and ruler coordinates do not agree");
    };
    const auto currentFocus = QApplication::focusWidget();
    const auto bins = histo->n_bins;
    showRange(graph, origin, origin + bins);
    const auto middle = QPoint(graph->timePlotLeft() + 123, graph->visibleRegion().boundingRect().center().y());
    move(graph, middle);
    expectReadout(123, origin + 123);
    if (const auto screenshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !screenshot.isEmpty())
        require(window.grab().save(screenshot), "could not save cursor time screenshot");
    showRange(graph, origin + 37, origin + 37 + bins);
    expectReadout(123, origin + 160);
    showRange(graph, origin + 37, origin + 37 + bins * 3);
    expectReadout(123, origin + 37 + 123 * 3);
    const auto nearEdge = [&](int column) {
        return QPoint(ruler->mapFromGlobal(graph->mapToGlobal(QPoint(graph->timePlotLeft() + column, 0))).x(),
                      ruler->height() / 2);
    };
    move(ruler, nearEdge(0));
    expectReadout(0, origin + 37);
    require(readout->geometry().left() > nearEdge(0).x(), "cursor label overlaps the left boundary");
    move(ruler, nearEdge(bins - 1));
    expectReadout(bins - 1, origin + 37 + (bins - 1) * 3);
    require(readout->geometry().right() < nearEdge(bins - 1).x(), "cursor label did not flip near the right edge");
    move(ruler, nearEdge(bins));
    require(readout->isHidden() && line->isHidden(), "cursor readout displayed a timestamp outside the plot");
    move(graph, middle);
    move(graph, middle, Qt::LeftButton);
    require(readout->isHidden() && line->isHidden(), "cursor readout stayed visible during a drag");
    move(graph, middle);
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(graph, &leave);
    require(readout->isHidden() && line->isHidden() && QApplication::focusWidget() == currentFocus &&
            markers->markerAPos() == 0 && markers->markerBPos() == last,
            "cursor readout persisted after leaving, stole focus, or changed markers");
    move(graph, middle);
    require(readout->isVisible(), "cursor readout did not recover after leaving");
    window.loadDataFile(file);
    require(readout->isHidden() && line->isHidden(), "stale cursor time survived a reload");
    qInfo("PASS cursor time: exact ns, pan/zoom, both ruler edges, drag/leave, focus, markers and reload");
}

void verifyPointerHover(KsMainWindow &window)
{
    auto *traceGraph = window.graphPtr();
    auto *graph = traceGraph->glPtr();
    const auto *data = window.traceDataStore();
    require(data->size() >= 1000, "pointer benchmark needs a dense trace");
    expandTask(window, data->rows()[0], 60000);
    const auto *histo = graph->model()->histo();
    const int left = graph->timePlotLeft();
    const int right = left + histo->n_bins;
    int plotY = -1;
    for (int position = graph->visibleRegion().boundingRect().top();
         position < graph->taskExtensionRect().top(); ++position) {
        size_t row = 0;
        if (graph->find(QPoint((left + right) / 2, position), 0, false, &row)) {
            plotY = position;
            break;
        }
    }
    require(plotY >= 0, "pointer benchmark could not find the native event plot");

    const auto move = [&](const QPoint &position) {
        QMouseEvent event(QEvent::MouseMove, position, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(graph, &event);
    };
    const auto repeated = QPoint((left + right) / 2, plotY);
    move(repeated);
    QApplication::processEvents();
    int found = 0;
    const auto connection = QObject::connect(graph, &KsGLWidget::found, graph, [&](size_t) { ++found; });
    constexpr int samples = 240;
    const auto measure = [&](const char *kind, bool sweep) {
        std::array<qint64, samples> times{};
        found = 0;
        QElapsedTimer timer;
        for (int index = 0; index < samples; ++index) {
            const auto point = sweep ? QPoint(left + index * (right - left - 1) / samples, plotY) : repeated;
            timer.restart();
            move(point);
            times[index] = timer.nsecsElapsed();
        }
        std::sort(times.begin(), times.end());
        qInfo("Pointer %s: p50 %.3f ms, p90 %.3f ms, max %.3f ms (%d/%d native hits)", kind,
              times[samples / 2] / 1.e6, times[samples * 9 / 10] / 1.e6, times.back() / 1.e6, found, samples);
        require(found > samples / 2, "pointer benchmark did not hit enough native events");
    };
    measure("same event", false);
    measure("sweep", true);
    QObject::disconnect(connection);
}

void verifyDenseCalls(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    require(data->size() > 0 && data->size() % 2 == 0, "dense fixture requires pairs of entry and return events");
    const int pid = data->rows()[0]->pid;
    ssize_t count = 0;
    for (ssize_t row = 0; row + 1 < data->size(); row += 2) {
        require(data->rows()[row]->pid == data->rows()[row + 1]->pid, "dense fixture has an unpaired event");
        if (data->rows()[row]->pid == pid)
            ++count;
    }
    require(count >= 100000, "dense fixture requires at least 100,000 complete calls");
    auto *graph = window.graphPtr()->glPtr();
    const auto timing = measureTaskExpansion(window, data->rows()[0]->stream_id, pid);
    qInfo("Index %zd calls: first frame %.1f ms, longest UI heartbeat gap %.1f ms",
          count, timing.firstFrameMs, timing.longestGapMs);
    const auto start = data->rows()[0]->ts, end = data->rows()[data->size() - 1]->ts;
    const auto overview = showRange(graph, start, end);
    const auto plot = graph->taskExtensionRect();
    require(!plot.isEmpty(), "dense plot is empty");
    const QPoint point(plot.center().x(), plot.bottom() - 12);
    const auto frameColor = [graph](const QImage &frame, const QPoint &logical) {
        const auto ratio = graph->devicePixelRatioF();
        return frame.pixelColor(int((logical.x() + .5) * ratio), int((logical.y() + .5) * ratio));
    };
    const auto *histo = graph->model()->histo();
    const auto verifyBins = [&](const QImage &frame) {
        std::vector<int> groupSizes(plot.width());
        const auto binFor = [&](int64_t time) {
            return qBound<int64_t>(0, (time - histo->min) / histo->bin_size, plot.width() - 1);
        };
        for (ssize_t row = 0; row + 1 < data->size(); row += 2) {
            const auto *entry = data->rows()[row];
            const auto *ret = data->rows()[row + 1];
            if (entry->pid != pid || entry->ts > histo->max || ret->ts < histo->min)
                continue;
            const auto first = binFor(entry->ts), last = binFor(ret->ts);
            if (first == last)
                ++groupSizes[first];
            else
                std::fill(groupSizes.begin() + first, groupSizes.begin() + last, 0);
        }
        int inspected = 0, groups = 0;
        const int stride = qMax(1, plot.width() / 16);
        for (int bin = 0; bin < plot.width(); ++bin) {
            const QPoint at(plot.left() + bin, point.y());
            const bool grouped = groupSizes[bin] > 1;
            require((frameColor(frame, at) == QColor("#737373")) == grouped, "dense group paint diverged from raw intervals");
            if (grouped && (groups++ % stride == 0 || bin == plot.width() - 1)) {
                QHelpEvent hover(QEvent::ToolTip, at, graph->mapToGlobal(at));
                QApplication::sendEvent(graph, &hover);
                require(QToolTip::text() == QStringLiteral("%1 calls · click to zoom in").arg(groupSizes[bin]),
                        "dense group hit used the wrong call count");
                ++inspected;
            }
        }
        QToolTip::hideText();
        require(inspected >= 3, "not enough aggregate samples in the dense trace");
    };
    verifyBins(overview);
    const auto clippedBin = histo->bin_size - 100;
    const auto clippedStart = start + histo->bin_size + 13;
    verifyBins(showRange(graph, clippedStart, clippedStart + clippedBin * plot.width()));
    showRange(graph, start, end);
    require(frameColor(overview, point) == QColor("#737373"), "OpenGL frame lost the dense group color");
    int groupCount = 0;
    ssize_t firstInGroup = -1;
    for (ssize_t row = 0; row + 1 < data->size(); row += 2) {
        if (data->rows()[row]->pid == pid && xAt(graph, data->rows()[row]->ts) == point.x() &&
            xAt(graph, data->rows()[row + 1]->ts) == point.x()) {
            if (firstInGroup < 0)
                firstInGroup = row;
            ++groupCount;
        }
    }
    require(groupCount > 1, "no dense group at the test point");
    QImage image(graph->size(), QImage::Format_ARGB32_Premultiplied);
    auto paint = [&] {
        QPainter painter(&image);
        graph->paintTaskExtension(&painter, plot);
    };
    paint();
    constexpr int samples = 21;
    std::array<qint64, samples> times;
    QElapsedTimer timer;
    for (auto &elapsed : times) {
        timer.start();
        paint();
        elapsed = timer.nsecsElapsed();
    }
    std::sort(times.begin(), times.end());
    qInfo("Paint %lld calls, %d plot bins: p50 %.3f ms, p90 %.3f ms", static_cast<long long>(count), plot.width(),
          times[samples / 2] / 1e6, times[samples * 9 / 10] / 1e6);
    const QPoint gap(point.x(), plot.bottom() - 3);
    constexpr int hoverChecks = 4000;
    const auto gapGlobal = graph->mapToGlobal(gap);
    timer.start();
    for (int check = 0; check < hoverChecks; ++check) {
        QHelpEvent miss(QEvent::ToolTip, gap, gapGlobal);
        QApplication::sendEvent(graph, &miss);
    }
    qInfo("Hover gap with %d plotted bins: %.3f µs per query (%d queries)", plot.width(),
          timer.nsecsElapsed() / (hoverChecks * 1000.0), hoverChecks);
    require(image.pixelColor(point) == QColor("#737373"), "dense calls did not retain the neutral group color");
    QHelpEvent tip(QEvent::ToolTip, point, graph->mapToGlobal(point));
    QApplication::sendEvent(graph, &tip);
    require(QToolTip::text() == QStringLiteral("%1 calls · click to zoom in").arg(groupCount), "dense group miscounted calls");
    const QPoint topCap(point.x(), plot.bottom() - 23);
    const QPoint bottomCap(point.x(), plot.bottom() - 5);
    const auto unselectedFrame = graph->grabFramebuffer();
    for (const auto &cap : {topCap, bottomCap}) {
        require(image.pixelColor(cap) == QColor("#737373"), "unselected density group unexpectedly had an outline");
        require(frameColor(unselectedFrame, cap) == QColor("#737373"), "unselected OpenGL group unexpectedly had an outline");
    }
    window.revealTraceRow(firstInGroup + 1);
    const auto selectedFrame = graph->grabFramebuffer();
    require(frameColor(selectedFrame, topCap) == QColor(Qt::black) && frameColor(selectedFrame, bottomCap) == QColor(Qt::black) &&
            frameColor(selectedFrame, point) == QColor("#737373"),
            "OpenGL did not mark the selected return without recoloring its dense group");
    for (const auto &outside : {topCap - QPoint(0, 1), bottomCap + QPoint(0, 1)})
        require(frameColor(selectedFrame, outside) == frameColor(unselectedFrame, outside),
                "the selected outline spilled outside its dense group");
    paint();
    require(image.pixelColor(topCap) == QColor(Qt::black) && image.pixelColor(bottomCap) == QColor(Qt::black) &&
            image.pixelColor(point) == QColor("#737373"),
            "the selected return did not mark its dense group without recoloring it");
    const auto span = histo->max - histo->min;
    mouse(graph, QEvent::MouseButtonPress, point);
    mouse(graph, QEvent::MouseButtonRelease, point);
    waitFor([&] { return histo->max - histo->min < span; }, "dense group did not zoom on click");
    const auto zoomed = showRange(graph, start, start + 4 * plot.width());
    const auto closePlot = graph->taskExtensionRect();
    const QPoint call(closePlot.left() + 1, closePlot.bottom() - 12);
    QToolTip::hideText();
    QHelpEvent callTip(QEvent::ToolTip, call, graph->mapToGlobal(call));
    QApplication::sendEvent(graph, &callTip);
    require(QToolTip::text().startsWith(QStringLiteral("child\n")), "zoom did not restore the individual call");
    QImage reference(graph->size(), QImage::Format_ARGB32_Premultiplied);
    {
        QPainter painter(&reference);
        graph->paintTaskExtension(&painter, closePlot);
    }
    require(frameColor(zoomed, call) == reference.pixelColor(call), "OpenGL slice color differs from the raster reference");

    auto *cpus = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    require(cpus && cpus->findData(0) >= 0 && cpus->findData(-1) >= 0, "dense fixture CPU choices are missing");
    int reveals = 0;
    size_t picked = std::numeric_limits<size_t>::max();
    const auto reveal = QObject::connect(&window, &KsMainWindow::traceRowRevealed, &window, [&](size_t row) {
        ++reveals;
        picked = row;
    });
    const auto checkDeferredClick = [&] {
        bool drained = false;
        QTimer::singleShot(0, &window, [&] { drained = true; });
        waitFor([&] { return drained; }, "deferred click did not drain");
    };
    const auto click = [&] {
        mouse(graph, QEvent::MouseButtonPress, call);
        mouse(graph, QEvent::MouseButtonRelease, call);
    };
    click();
    waitFor([&] { return reveals == 1 && picked == 0; }, "single slice did not reveal its recorded entry");

    mouse(graph, QEvent::MouseButtonPress, call);
    cpus->setCurrentIndex(cpus->findData(0));
    graph->grabFramebuffer();
    mouse(graph, QEvent::MouseButtonRelease, call);
    checkDeferredClick();
    require(reveals == 1, "a press from the old CPU filter selected a slice in the new frame");

    click();
    cpus->setCurrentIndex(cpus->findData(-1));
    checkDeferredClick();
    require(reveals == 1, "an old click was still delivered after the CPU filter changed");

    graph->grabFramebuffer();
    click();
    waitFor([&] { return reveals == 2 && picked == 0; }, "fresh hit did not work after restoring the filter");
    QObject::disconnect(reveal);
    qInfo("PASS dense call pixels and counts across bin boundaries, selected group, zoom, individual tooltip and click invalidation");
}

enum class RevisitMode { Cached, Baseline, Oversized, FirstSwitch };

void verifyInitialTimelineTask(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    require(data->size() > 0 && data->rows()[0]->pid == 7, "expected an entry-only task at the start of the trace");
    const int stream = data->rows()[0]->stream_id;
    const auto findRow = [data](int pid, const QString &name = {}, const char *field = nullptr) {
        for (ssize_t row = 0; row < data->size(); ++row) {
            const auto *entry = data->rows()[row];
            if (!name.isEmpty()) {
                const std::unique_ptr<char, decltype(&std::free)> event(kshark_get_event_name(entry), std::free);
                if (!QString::fromUtf8(event.get()).endsWith(name))
                    continue;
            }
            int64_t eventPid = entry->pid;
            if ((!field || kshark_read_event_field_int(entry, field, &eventPid) == 0) && eventPid == pid)
                return row;
        }
        return ssize_t(-1);
    };
    const auto root = findRow(42), peer = findRow(51);
    const auto wake = findRow(43, QStringLiteral("sched_wakeup"));
    const auto switchOut = findRow(43, QStringLiteral("sched_switch"), "prev_pid");
    require(root >= 0 && peer >= 0 && wake >= 0 && switchOut >= 0, "missing call or scheduling events in the initial-task fixture");

    const auto actions = window.findChildren<QAction *>();
    const auto toggle = std::find_if(actions.cbegin(), actions.cend(), [](const QAction *action) {
        return action->text() == QStringLiteral("FuncGraph Timeline") && action->isVisible();
    });
    auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *toolbar = window.findChild<QToolBar *>(QStringLiteral("funcgraph-timeline-toolbar"));
    auto *notice = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-index-notice"));
    require(toggle != actions.cend() && task && toolbar && notice, "missing the timeline toggle, task selector or notice");
    for (const int pid : {42, 43, 51})
        window.graphPtr()->addTaskPlot(stream, pid);
    auto *graph = window.graphPtr()->glPtr();
    auto *viewer = window.viewPtr();
    const auto *histo = graph->model()->histo();
    auto *markers = window.traceMarkers();
    const auto check = [&](int pid, bool hasLanes = true) {
        const auto selection = viewer->selectedRow();
        const auto range = std::make_pair(histo->min, histo->max);
        const auto markerA = markers->markerAPos(), markerB = markers->markerBPos();
        (*toggle)->trigger();
        waitFor([&] { return hasLanes ? graph->taskExtensionHeight() > 0 : notice->isVisible(); },
                qPrintable(QStringLiteral("initial task for row %1 (expected PID %2) did not show lanes or explain their absence")
                               .arg(selection).arg(pid)));
        require(task->currentData().toList() == QVariantList{stream, pid}, "timeline opened the wrong initial task");
        require(viewer->selectedRow() == selection && range == std::make_pair(histo->min, histo->max) &&
                markers->markerAPos() == markerA && markers->markerBPos() == markerB,
                "opening the task changed the Events selection, time range or A/B markers");
        (*toggle)->trigger();
        require(!toolbar->isVisible(), "Tools action stopped toggling the timeline closed");
    };

    viewer->clearSelection();
    require(markers->markerAPos() < 0 && markers->markerBPos() < 0, "expected no initial markers");
    check(42);
    window.markEntry(root, DualMarkerState::A);
    window.revealTraceRow(peer);
    require(viewer->selectedRow() == peer, "fixture did not select the peer call");
    check(51);
    window.markEntry(peer, DualMarkerState::A);
    window.revealTraceRow(wake);
    check(42);
    window.revealTraceRow(switchOut);
    check(43, false);
    viewer->clearSelection();
    check(51);
    qInfo("PASS initial timeline task: useful fallback, selected call, wake target, outgoing task, and active marker");
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
    auto *toolbarToggle = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-toggle"));
    auto *navigation = window.findChild<QToolBar *>(QStringLiteral("trace-navigation-tools"));
    auto *button = navigation && toolbarToggle ? navigation->widgetForAction(toolbarToggle) : nullptr;
    require(button && toolbarToggle->isEnabled() && toolbarToggle->isCheckable() && !toolbarToggle->isChecked(),
            "missing a usable and initially unchecked FuncGraph button in Timeline navigation");
    window.resize(520, window.height());
    waitFor([&] {
        const auto rect = QRect(button->mapTo(navigation, QPoint()), button->size());
        return window.width() == 520 && button->isVisible() && navigation->rect().contains(rect);
    }, "FuncGraph button is clipped or forces the window wider at 520px");
    window.revealTraceRow(root);
    const auto range = std::make_pair(histo->min, histo->max);
    const auto markerA = markers->markerAPos(), markerB = markers->markerBPos();
    QTest::mouseClick(button, Qt::LeftButton);
    waitFor([&] { return graph->taskExtensionHeight() > 0; }, "the toolbar button did not expand the selected task");
    require(toolbarToggle->isChecked() && toolbar->isVisible() && task->currentData().toList() == QVariantList{stream, 42},
            "the toolbar button did not follow the same task as Tools");
    if (const auto screenshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !screenshot.isEmpty()) {
        bool presented = false;
        const auto frame = QObject::connect(graph, &QOpenGLWidget::frameSwapped, &window, [&] {
            presented = !graph->taskExtensionRect().isEmpty();
        });
        graph->QWidget::update();
        waitFor([&] { return presented; }, "the open Timeline did not present its lanes");
        QObject::disconnect(frame);
        QApplication::sync();
        require(window.screen()->grabWindow(window.winId()).save(screenshot), "could not save the narrow Timeline screenshot");
    }
    (*toggle)->trigger();
    require(!toolbarToggle->isChecked() && !toolbar->isVisible(), "Tools closed Timeline but left the toolbar button checked");
    window.activateWindow();
    waitFor([&] { return window.isActiveWindow(); }, "could not activate the narrow window for keyboard navigation");
    auto *previous = button->previousInFocusChain();
    while (previous != button && (!(previous->focusPolicy() & Qt::TabFocus) || !previous->isVisible() || !previous->isEnabled()))
        previous = previous->previousInFocusChain();
    require(previous != button, "there is no predecessor for the FuncGraph button in the tab order");
    previous->setFocus(Qt::TabFocusReason);
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    require(button->hasFocus(), "FuncGraph button cannot be reached with Tab");
    QTest::keyClick(button, Qt::Key_Space);
    require(toolbarToggle->isChecked() && toolbar->isVisible(), "Space did not open Timeline from the toolbar button");
    QTest::keyClick(button, Qt::Key_Space);
    require(!toolbarToggle->isChecked() && !toolbar->isVisible(), "Space did not close Timeline from the toolbar button");
    require(viewer->selectedRow() == root && range == std::make_pair(histo->min, histo->max) &&
            markers->markerAPos() == markerA && markers->markerBPos() == markerB,
            "the toolbar button changed the Events selection, time range or A/B markers");
    qInfo("PASS Timeline toolbar: narrow layout, mouse and Space, checked state synced with Tools, preserved Events and A/B");
#endif
}

void verifyTaskPicker(KsMainWindow &window, const QString &file)
{
    const auto *data = window.traceDataStore();
    require(data->size() > 0, "task picker requires the multi-task fixture");
    const int stream = data->rows()[0]->stream_id;
    expandTask(window, stream, 42);
    auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *popup = window.findChild<QWidget *>(QStringLiteral("funcgraph-task-picker"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-task-picker-query"));
    auto *results = window.findChild<QListView *>(QStringLiteral("funcgraph-task-picker-results"));
    auto *calls = window.findChild<QCheckBox *>(QStringLiteral("funcgraph-task-picker-calls"));
    auto *summary = window.findChild<QLabel *>(QStringLiteral("funcgraph-task-picker-summary"));
    require(task && popup && query && results && calls && summary, "searchable task picker is missing");
    const auto selectedPid = [&] { return task->currentData().toList().value(1).toInt(); };
    const auto matchPid = [&] { return results->currentIndex().data(Qt::UserRole).toList().value(1).toInt(); };
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    const auto low = histo->min, high = histo->max;
    auto *markers = window.traceMarkers();
    const auto startA = markers->markerAPos(), startB = markers->markerBPos();
    window.activateWindow();
    const QPoint arrow(task->width() - 10, task->height() / 2);
    mouse(task, QEvent::MouseButtonPress, arrow);
    mouse(task, QEvent::MouseButtonRelease, arrow);
    waitFor([&] { return popup->isVisible() && query->hasFocus(); }, "task dropdown did not focus the filter");
    require(results->model()->rowCount() == task->count() && matchPid() == 42, "picker did not show the current task");
    query->setText(QStringLiteral("WORKER"));
    require(results->model()->rowCount() >= 1 && results->currentIndex().data().toString().contains(QStringLiteral("worker")),
            "task name did not match case-insensitively");
    query->setText(QStringLiteral("4"));
    require(results->model()->rowCount() == 0 && summary->text() == QStringLiteral("No matching tasks"),
            "numeric task query matched a partial PID");
    keyPress(Qt::Key_Return);
    require(popup->isVisible() && selectedPid() == 42, "Enter accepted an empty task result");
    query->setText(QStringLiteral("43"));
    require(results->model()->rowCount() == 1 && matchPid() == 43, "exact PID search did not match the scheduling-only task");
    calls->click();
    require(results->model()->rowCount() == 0 && selectedPid() == 42, "function filter included a scheduling-only task");
    query->clear();
    keyPress(Qt::Key_Down);
    require(matchPid() != 42 && selectedPid() == 42, "moving the task highlight unexpectedly changed the timeline");
    if (const auto screenshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !screenshot.isEmpty())
        require(popup->grab().save(screenshot), "could not save task picker screenshot");
    keyPress(Qt::Key_Escape);
    require(!popup->isVisible() && selectedPid() == 42, "Escape did not cancel task selection");

    task->showPopup();
    waitFor([&] { return query->hasFocus(); }, "task filter did not regain focus");
    require(query->text().isEmpty() && calls->isChecked(), "reopening the picker did not reset the query and keep the filter");
    query->setText(QStringLiteral(" 51 "));
    require(results->model()->rowCount() == 1 && matchPid() == 51, "function filter hid a recorded function task");
    keyPress(Qt::Key_Return);
    require(!popup->isVisible() && selectedPid() == 51, "Enter did not select the filtered task");
    waitFor([&] { return graph->taskExtensionHeight() > 0; }, "accepted task did not index");
    require(histo->min == low && histo->max == high && markers->markerAPos() == startA && markers->markerBPos() == startB,
            "committing a task changed the time range or A/B markers");

    task->showPopup();
    query->setText(QStringLiteral("42"));
    const auto point = results->visualRect(results->currentIndex()).center();
    require(results->viewport()->rect().contains(point), "filtered task was not visible for mouse selection");
    mouse(results->viewport(), QEvent::MouseButtonPress, point);
    mouse(results->viewport(), QEvent::MouseButtonRelease, point);
    require(!popup->isVisible() && selectedPid() == 42, "clicking a filtered row selected the wrong task");
    window.loadDataFile(file);
    waitFor([&] { return task->count() > 0 && graph->taskExtensionHeight() > 0; }, "picker did not recover after loading a trace");
    require(!popup->isVisible() && query->text().isEmpty() && !calls->isChecked(), "a new trace inherited a stale picker filter");
    qInfo("PASS task picker: mouse and keyboard, name and exact PID, function filter, cancel, and reload");
}

#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
void verifyTaskPickerStreams(KsMainWindow &window, const QString &file)
{
    const auto *data = window.traceDataStore();
    require(data->size() > 0, "stream picker requires a function trace");
    const int firstStream = data->rows()[0]->stream_id;
    expandTask(window, firstStream, 42);
    auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *popup = window.findChild<QWidget *>(QStringLiteral("funcgraph-task-picker"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-task-picker-query"));
    auto *results = window.findChild<QListView *>(QStringLiteral("funcgraph-task-picker-results"));
    auto *streams = window.findChild<QComboBox *>(QStringLiteral("funcgraph-task-picker-streams"));
    auto *calls = window.findChild<QCheckBox *>(QStringLiteral("funcgraph-task-picker-calls"));
    require(task && popup && query && results && streams && calls && streams->isHidden(),
            "single-stream picker exposed a redundant stream filter");

    QTemporaryDir directory;
    const auto extra = directory.filePath(QStringLiteral("second-recording.dat"));
    require(directory.isValid() && QFile::copy(file, extra), "could not prepare the second recording");
    const int firstCount = task->count();
    window.appendDataFile(extra);
    auto *graph = window.graphPtr()->glPtr();
    waitFor([&] { return task->count() == 2 * firstCount && graph->taskExtensionHeight() > 0; },
            "appending did not repopulate the multi-stream task picker");
    const auto second = std::find_if(data->rows(), data->rows() + data->size(),
        [firstStream](const kshark_entry *entry) { return entry->stream_id != firstStream && entry->pid == 42; });
    require(second != data->rows() + data->size(), "appended stream did not contain the same PID");
    const int secondStream = (*second)->stream_id;
    const int secondChoice = streams->findData(secondStream);
    require(streams->count() == 3 && secondChoice > 0 &&
            streams->itemText(secondChoice).contains(QStringLiteral("second-recording.dat")) &&
            streams->itemData(secondChoice, Qt::ToolTipRole).toString().contains(extra),
            "stream choices did not identify the appended recording");
    window.graphPtr()->addTaskPlot(secondStream, 42);
    QApplication::processEvents();
    const auto *histo = graph->model()->histo();
    const auto range = std::make_pair(histo->min, histo->max);
    const QVariantList firstKey{firstStream, 42}, secondKey{secondStream, 42};
    const auto selectedTask = [&] { return task->currentData().toList(); };
    const auto highlighted = [&] { return results->currentIndex().data(Qt::UserRole).toList(); };
    const auto open = [&] {
        task->showPopup();
        waitFor([&] { return popup->isVisible() && streams->isVisible() && query->hasFocus(); }, "could not open the stream picker");
    };

    open();
    query->setText(QStringLiteral("42"));
    require(results->model()->rowCount() == 2 && highlighted() == firstKey && selectedTask() == firstKey,
            "exact PID search did not expose both copies and keep the active one highlighted");
    clickComboItem(streams, secondChoice);
    require(popup->isVisible() && results->model()->rowCount() == 1 && highlighted() == secondKey && selectedTask() == firstKey,
            "mouse stream filtering closed the picker or changed the active task before confirmation");
    if (const auto screenshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !screenshot.isEmpty())
        require(popup->grab().save(screenshot), "could not save stream picker screenshot");
    QTest::mouseClick(results->viewport(), Qt::LeftButton, Qt::NoModifier, results->visualRect(results->currentIndex()).center());
    waitFor([&] { return !popup->isVisible() && selectedTask() == secondKey && graph->taskExtensionHeight() > 0; },
            "mouse confirmation selected the same PID in the wrong stream");

    open();
    require(streams->currentData().toInt() == secondStream, "reopening the picker lost the stream scope");
    streams->setFocus();
    QTest::keyClick(streams, Qt::Key_Home);
    require(streams->currentData().toInt() == -1, "keyboard could not clear the stream scope");
    query->setFocus();
    query->setText(QStringLiteral("42"));
    require(results->model()->rowCount() == 2 && highlighted() == secondKey,
            "exact PID search highlighted the first stream instead of the current one");
    QTest::keyClick(query, Qt::Key_Return);
    require(!popup->isVisible() && selectedTask() == secondKey, "Enter switched away from the current stream");

    open();
    clickComboItem(streams, secondChoice);
    calls->click();
    query->setText(QStringLiteral("43"));
    require(results->model()->rowCount() == 0, "stream and function-event filters did not combine");
    require(range == std::make_pair(histo->min, histo->max), "selecting a duplicate PID shifted the time window");
    window.loadDataFile(file);
    waitFor([&] { return task->count() == firstCount && graph->taskExtensionHeight() > 0; }, "reloading did not refresh task choices");
    require(!popup->isVisible() && streams->isHidden() && streams->currentData().toInt() == -1,
            "reloading inherited the old stream filter");
    qInfo("PASS multi-stream task picker: duplicate PID, stream labels, mouse and keyboard, combined filters, reload");
}
#endif

void verifyEventColumnFit(KsMainWindow &window)
{
    class MeasuringDelegate : public QStyledItemDelegate {
    public:
        QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
        {
            ++measurements[index.column()];
            return QStyledItemDelegate::sizeHint(option, index);
        }
        mutable QHash<int, int> measurements;
    } delegate;

    auto *view = window.viewPtr();
    auto *table = view->eventTable();
    auto *header = table->horizontalHeader();
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    const int info = header->count() - 1;
    require(data->size() >= 1000000 && info >= 0 &&
                table->model()->headerData(info, Qt::Horizontal).toString() == QStringLiteral("Info"),
            "column fit needs a large trace with Info available");
    auto *originalDelegate = table->itemDelegate();
    const int originalPrecision = header->resizeContentsPrecision();
    table->setItemDelegate(&delegate);
    header->setResizeContentsPrecision(320);
    QElapsedTimer timer;
    QVector<double> fitTimes;
    for (int trial = 0; trial < 4; ++trial) {
        delegate.measurements.clear();
        timer.start();
        view->loadData(data);
        fitTimes.append(timer.nsecsElapsed() / 1.e6);
        require(delegate.measurements.value(info) == 96 && header->resizeContentsPrecision() == 320 &&
                    table->model()->rowCount() == data->size(),
                "initial fit did not bound Info measurement or changed manual precision or row count");
    }
    delegate.measurements.clear();
    const auto originalWidth = table->columnWidth(info);
    table->setColumnWidth(info, header->minimumSectionSize());
    require(QMetaObject::invokeMethod(header, "sectionHandleDoubleClicked", Qt::DirectConnection, Q_ARG(int, info)) &&
                table->columnWidth(info) > header->minimumSectionSize() && delegate.measurements.value(info) == 320,
            "header double-click did not use the full manual fit budget");
    table->setColumnWidth(info, originalWidth);
    header->setResizeContentsPrecision(originalPrecision);
    table->setItemDelegate(originalDelegate);
    std::sort(fitTimes.begin(), fitTimes.end());
    qInfo("PASS Events column fit: %zd rows; initial 96 Info cells, manual 320, Events load p50 %.1f ms",
          data->size(), (fitTimes[1] + fitTimes[2]) / 2);
}

void verifyEventColumnResize(KsMainWindow &window)
{
    auto *view = window.viewPtr();
    auto *table = view->eventTable();
    const auto findColumn = [table](const QString &label) {
        for (int column = 0; column < table->model()->columnCount(); ++column)
            if (table->model()->headerData(column, Qt::Horizontal).toString() == label)
                return column;
        return -1;
    };
    const int pid = findColumn(QStringLiteral("PID")), info = findColumn(QStringLiteral("Info"));
    constexpr ssize_t chosenRow = 1;
    require(view->isVisible() && table->model()->rowCount() > chosenRow && pid >= 0 && info >= 0,
            "expected a visible Events table with PID and Info columns");
    window.revealTraceRow(chosenRow);
    const auto wide = window.size();
    const auto eventSize = view->size();
    const int customWidth = table->columnWidth(pid) + 94;
    table->setColumnWidth(pid, customWidth);

    window.resize(wide.width(), wide.height() - 160);
    waitFor([&] { return view->height() != eventSize.height(); }, "height changes did not reach the Events table");
    require(view->width() == eventSize.width() && table->columnWidth(pid) == customWidth,
            "height-only changes refit and reset a manually sized event column");
    require(view->selectedRow() == chosenRow, "height-only changes lost the exact event selection");

    window.resize(860, window.height());
    waitFor([&] { return view->width() < eventSize.width(); }, "width changes did not reach the Events table");
    const auto infoNarrow = table->columnWidth(info);
    require(infoNarrow > 0 && table->columnWidth(pid) == customWidth, "narrow layout reset a manually sized column");
    window.resize(wide);
    waitFor([&] { return view->width() == eventSize.width(); }, "wide Events layout was not restored");
    int otherColumns = 0;
    for (int column = 0; column < table->model()->columnCount(); ++column)
        if (column != info && !table->isColumnHidden(column))
            otherColumns += table->columnWidth(column);
    const int infoWide = table->columnWidth(info);
    const int available = table->viewport()->width() - otherColumns;
    require(infoWide >= infoNarrow && (available <= infoNarrow + 24 || infoWide > infoNarrow),
            "wide layout did not grow Info when there was room");
    require(table->columnWidth(pid) == customWidth && view->selectedRow() == chosenRow,
            "wide layout lost the manual column width or exact selection");
#ifdef KS_HAS_DATA_UPDATE_KIND
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    const int stream = data->rows()[chosenRow]->stream_id;
    const int event = data->rows()[chosenRow]->event_id;
    data->applyNegEventFilter(stream, {event});
    auto *proxy = qobject_cast<QAbstractProxyModel *>(table->model());
    require(proxy && table->columnWidth(pid) == customWidth && view->selectedRow() < 0,
            "filtering after resizing lost the column width or left a hidden row selected");
    int count = 0;
    for (ssize_t row = 0; row < data->size(); ++row) {
        if (data->rows()[row]->stream_id == stream && data->rows()[row]->event_id == event)
            continue;
        require(proxy->mapToSource(proxy->index(count++, 0)).row() == row,
                "filtering one stream changed an unrelated Events row mapping");
    }
    require(table->model()->rowCount() == count, "filtering one stream left unexpected Events rows");
    data->clearAllFilters();
    require(table->columnWidth(pid) == customWidth && view->selectedRow() == chosenRow,
            "clearing filters after resizing lost the width or exact event selection");
#endif
    qInfo("PASS Events column resize: keep manual width and exact selection (Info %d px narrow, %d px wide)", infoNarrow, infoWide);
}

void verifyLargeCatalog(KsMainWindow &window, const QString &trace)
{
    const auto *data = window.traceDataStore();
    const int stream = data->rows()[0]->stream_id;
    const int lastPid = data->rows()[data->size() - 1]->pid;
    const int expected = lastPid - 51 + 2;
    require(expected >= 20000, "expected a trace with at least 20,000 distinct function tasks");

    QMenu menu;
    window.graphPtr()->prepareTaskContextMenu(&menu, stream, lastPid);
    require(menu.actions().size() == 1, "missing task context action");
    auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    require(task, "task selector missing");
    QEventLoop settle;
    QTimer::singleShot(75, &settle, &QEventLoop::quit);
    settle.exec();
    QElapsedTimer elapsed;
    QTimer heartbeat;
    heartbeat.setTimerType(Qt::PreciseTimer);
    heartbeat.setInterval(1);
    qint64 previous = 0, longest = 0;
    qint64 resetStart = 0, resetNs = 0;
    const auto watchResetStart = QObject::connect(task->model(), &QAbstractItemModel::modelAboutToBeReset, &window, [&] {
        resetStart = elapsed.nsecsElapsed();
    });
    const auto watchResetEnd = QObject::connect(task->model(), &QAbstractItemModel::modelReset, &window, [&] {
        resetNs = elapsed.nsecsElapsed() - resetStart;
    });
    const auto tick = [&] {
        const auto now = elapsed.nsecsElapsed();
        longest = std::max(longest, now - previous);
        previous = now;
    };
    QObject::connect(&heartbeat, &QTimer::timeout, &window, tick);
    elapsed.start();
    heartbeat.start();
    auto *application = static_cast<SmokeApplication *>(qApp);
    application->profileNotifications = qEnvironmentVariableIsSet("FG_TEST_CATALOG_NOTIFICATIONS");
    menu.actions().first()->trigger();
    waitFor([&] { return task->count() == expected; }, "task catalog did not become available", 30000);
    application->profileNotifications = false;
    tick();
    heartbeat.stop();
    QObject::disconnect(watchResetStart);
    QObject::disconnect(watchResetEnd);
    qInfo("Catalog %d tasks: ready in %.1f ms, picker model reset %.1f ms, longest UI heartbeat gap %.1f ms",
          expected, previous / 1.e6, resetNs / 1.e6, longest / 1.e6);
    const auto selectedPid = [&] { return task->currentData().toList().value(1).toInt(); };
    require(selectedPid() == lastPid && task->itemData(0).toList().value(1).toInt() == 42,
            "task catalog selection or order changed");
    auto *graph = window.graphPtr()->glPtr();
    waitFor([&] { return !graph->taskExtensionRect().isEmpty(); }, "last task did not render its calls");

    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-task-picker-query"));
    auto *results = window.findChild<QListView *>(QStringLiteral("funcgraph-task-picker-results"));
    require(query && results, "task search widgets missing");
    std::array<qint64, 5> opens{}, pids{}, names{}, clears{};
    const auto timeAction = [&](const auto &action) {
        QElapsedTimer timer;
        timer.start();
        action();
        return timer.nsecsElapsed();
    };
    for (size_t sample = 0; sample < opens.size(); ++sample) {
        opens[sample] = timeAction([&] { task->showPopup(); });
        waitFor([&] { return query->hasFocus(); }, "task search did not receive focus");
        const auto active = results->currentIndex();
        require(results->model()->rowCount() == expected && active.row() == expected - 1 &&
                results->viewport()->rect().contains(results->visualRect(active).center()),
                "opening the large picker did not reveal the selected task");
        pids[sample] = timeAction([&] { query->setText(QStringLiteral("42")); });
        require(results->model()->rowCount() == 1, "exact PID did not resolve in a large task catalog");
        names[sample] = timeAction([&] { query->setText(QStringLiteral("WORKER")); });
        require(results->model()->rowCount() >= 1 && results->currentIndex().data().toString().contains(QStringLiteral("worker")),
                "name filter did not match case-insensitively in the large catalog");
        clears[sample] = timeAction([&] { query->clear(); });
        require(results->model()->rowCount() == expected && results->currentIndex().row() == expected - 1,
                "clearing the query did not restore the selected task");
        if (sample + 1 < opens.size())
            keyPress(Qt::Key_Escape);
    }
    const auto medianMs = [](auto times) {
        std::sort(times.begin(), times.end());
        return times[times.size() / 2] / 1.e6;
    };
    qInfo("Picker %d tasks: first open %.1f ms, open p50 %.1f ms, exact PID p50 %.1f ms, name p50 %.1f ms, clear p50 %.1f ms",
          expected, opens.front() / 1.e6, medianMs(opens), medianMs(pids), medianMs(names), medianMs(clears));
    query->setText(QStringLiteral("42"));
    keyPress(Qt::Key_Return);
    waitFor([&] { return selectedPid() == 42 && !graph->taskExtensionRect().isEmpty(); }, "first task did not render its calls");
    qInfo("PASS large catalog: ordered tasks, explicit PID, exact search and call row mapping");

    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-status"));
    auto *toolbar = window.findChild<QToolBar *>(QStringLiteral("funcgraph-timeline-toolbar"));
    const auto actions = window.findChildren<QAction *>();
    const auto toggle = std::find_if(actions.cbegin(), actions.cend(), [](const QAction *action) {
        return action->text() == QStringLiteral("FuncGraph Timeline") && action->isVisible();
    });
    require(status && toolbar && toggle != actions.cend(), "timeline toggle or progress indicator missing");
    window.loadDataFile(trace);
    require(task->count() == 0, "reload left the previous catalog available");
    waitFor([&] { return toolbar->isVisible() && !status->text().isEmpty(); }, "reload did not restart task discovery");
    (*toggle)->trigger();
    require(!toolbar->isVisible(), "could not close the timeline during discovery");
    QTimer::singleShot(35, &settle, &QEventLoop::quit);
    settle.exec();
    require(task->count() == 0 && graph->taskExtensionHeight() == 0, "cancelled discovery published a partial catalog");

    (*toggle)->trigger();
    require(toolbar->isVisible(), "could not reopen the timeline");
    waitFor([&] { return task->count() == expected && !graph->taskExtensionRect().isEmpty(); },
            "catalog was not rebuilt after cancellation", 30000);
    require(selectedPid() == 42, "reopening did not select the first function task");
    qInfo("PASS catalog lifecycle: reload clears old tasks, close cancels discovery, reopen selects the first function task");
}

#ifdef KS_HAS_TRANSIENT_TASK_PLOT
void verifyTaskPreview(KsMainWindow &window, const QString &file)
{
    auto *traceGraph = window.graphPtr();
    auto *graph = traceGraph->glPtr();
    const auto *data = window.traceDataStore();
    require(data->size() > 2, "missing task preview fixture rows");
    const int stream = data->rows()[0]->stream_id;
    const int pinned = 7;
    traceGraph->addTaskPlot(stream, pinned);
    graph->setCpuTracksExpanded(false, 0);
    traceGraph->updateGeom();
    graph->grabFramebuffer();
    graph->update();
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    const auto *histo = graph->model()->histo();
    const auto range = std::make_pair(histo->min, histo->max);
    auto *markers = window.traceMarkers();
    const auto markerA = markers->markerAPos(), markerB = markers->markerBPos();
    const auto originalRow = window.viewPtr()->selectedRow();

    const auto check = [&](int pid, const QVector<int> &kept) {
        graph->grabFramebuffer();
        const auto &plots = graph->_streamPlots.value(stream);
        auto visible = kept;
        const bool preview = !kept.contains(pid);
        if (preview)
            visible.append(pid);
        require(plots._taskList == kept && plots._taskGraphPids == visible &&
                graph->isTaskPreview(stream, pid) == preview && graph->totGraphCount() == visible.size(),
                "switching tasks changed configured plots, duplicated the task, or left an old preview");
        int atStream, atCpu, atPid;
        const QPoint point(1, graph->taskExtensionRect().top() - 10);
        require(graph->getPlotInfo(point, &atStream, &atCpu, &atPid) &&
                atStream == stream && atCpu == -1 && atPid == pid,
                "the task above the extension does not support native hit testing");
        require(std::make_pair(histo->min, histo->max) == range, "switching tasks moved the horizontal viewport");
        require(markers->markerAPos() == markerA && markers->markerBPos() == markerB, "switching tasks moved A/B");
        require(window.viewPtr()->selectedRow() == originalRow, "switching tasks moved the Events selection");
        return point;
    };

    for (const int pid : {42, 51, 52, 53, 54, pinned, 42}) {
        expandTask(window, stream, pid);
        check(pid, {pinned});
    }

    expandTask(window, stream, 51);
    expandTask(window, stream, 52);
    const int peerHeight = graph->taskExtensionHeight();
    bool paintedPeer = false, presentedPeer = false;
    const auto paint = QObject::connect(graph, &KsGLWidget::paintTaskExtension, &window, [&] {
        paintedPeer = graph->_streamPlots.value(stream)._taskGraphPids == QVector<int>{pinned, 51};
    });
    const auto frame = QObject::connect(graph, &QOpenGLWidget::frameSwapped, &window, [&] {
        presentedPeer |= paintedPeer;
    });
    auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    require(task && task->findData(QVariantList{stream, 51}) >= 0, "missing cached preview task");
    task->setCurrentIndex(task->findData(QVariantList{stream, 51}));
    require(graph->taskExtensionHeight() == peerHeight, "same-height preview did not reuse the Task index");
    waitFor([&] { return presentedPeer; }, "same-height cached preview did not present a new frame");
    QObject::disconnect(frame);
    QObject::disconnect(paint);

    expandTask(window, stream, 42);
    const auto position = check(42, {pinned});
    bool keptPreview = false;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, graph, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        require(menu, "preview context menu did not open");
        const auto actions = menu->actions();
        const auto keep = std::find_if(actions.cbegin(), actions.cend(), [](const QAction *action) {
            return action->text() == QStringLiteral("Keep task plot");
        });
        require(keep != actions.cend(), "preview cannot be kept from the native menu");
        keptPreview = true;
        menu->close();
        (*keep)->trigger();
    });
    timer.start(0);
    graph->customContextMenuRequested(position);
    require(keptPreview, "native preview context action did not run");
    check(42, {pinned, 42});

    expandTask(window, stream, 51);
    check(51, {pinned, 42});
    QMenu menu;
    traceGraph->prepareTaskContextMenu(&menu, stream, 51);
    require(menu.actions().size() == 1 && menu.actions().first()->text() == QStringLiteral("Collapse FuncGraph Timeline"),
            "the active preview cannot be collapsed");
    menu.actions().first()->trigger();
    graph->grabFramebuffer();
    require(graph->taskExtensionHeight() == 0 && graph->totGraphCount() == 2 &&
            graph->_streamPlots.value(stream)._taskGraphPids == QVector<int>{pinned, 42},
            "closing the Timeline removed a kept plot or left the old preview");

    window.loadDataFile(file);
    graph->grabFramebuffer();
    require(graph->taskExtensionHeight() == 0 && graph->_streamPlots.value(stream)._taskList.isEmpty() &&
            graph->_streamPlots.value(stream)._taskGraphPids.isEmpty(), "a new recording inherited old task plots");
    qInfo("PASS task preview: one temporary plot, same-height repaint, native pinning, unchanged range and markers, collapse and reload");
}
#endif

struct ReloadPluginProbe {
    struct Counts { int opened = 0, closed = 0; };
    static inline QHash<int, Counts> streams;
    static inline const KsDataStore *store = nullptr;

    static int open(kshark_data_stream *stream)
    {
        ++streams[stream->stream_id].opened;
        return 1;
    }

    static int close(kshark_data_stream *stream)
    {
        require(store && store->size() > 0, "plugin closed after the data store freed the rows");
        ++streams[stream->stream_id].closed;
        return 1;
    }
};

void verifyPluginReload(KsMainWindow &window, const QString &file)
{
    auto *store = window.findChild<KsDataStore *>();
    require(store && store->size() > 0, "plugin reload requires a loaded recording");
    const auto originalRows = store->size();
    window.appendDataFile(file);
    kshark_context *context = nullptr;
    require(store->size() == 2 * originalRows && kshark_instance(&context), "could not append a second stream for plugin reload");
    const auto ids = KsUtils::getStreamIdList(context);
    require(ids.size() == 2, "plugin reload fixture requires two streams");

    char name[] = "smoke_reload_probe";
    kshark_dpi probe{name, ReloadPluginProbe::open, ReloadPluginProbe::close};
    ReloadPluginProbe::store = store;
    ReloadPluginProbe::streams.clear();
    for (int id : ids) {
        auto *stream = kshark_get_data_stream(context, id);
        auto *registration = kshark_register_plugin_to_stream(stream, &probe, true);
        require(registration && kshark_handle_dpi(stream, registration, KSHARK_PLUGIN_INIT) == 1,
                "failed to initialize the reload probe");
    }

    const auto checkRows = [&] {
        const auto *histo = window.graphPtr()->glPtr()->model()->histo();
        require(store->size() == 2 * originalRows && histo->data == store->rows() && histo->data_size == size_t(store->size()),
                "reload did not rebind the timeline to both streams");
    };
    QAction *manage = nullptr;
    for (auto *menu : window.findChildren<QMenu *>())
        for (auto *action : menu->actions())
            if (action->statusTip() == QStringLiteral("Manage plugins"))
                manage = action;
    require(manage, "missing Manage plugins action");
    const auto configure = [&](bool enabled) {
        manage->trigger();
        KsWidgetsLib::KsCheckBoxDialog *dialog = nullptr;
        for (auto *candidate : window.findChildren<KsWidgetsLib::KsCheckBoxDialog *>())
            if (candidate->isVisible())
                dialog = candidate;
        require(dialog, "Manage plugins did not open");
        QCheckBox *check = nullptr;
        for (auto *panel : dialog->findChildren<KsWidgetsLib::KsCheckBoxWidget *>()) {
            if (panel->sd() != ids.front())
                continue;
            auto *table = panel->findChild<QTableWidget *>();
            require(table, "the first stream has no plugin table");
            for (int row = 0; row < table->rowCount(); ++row)
                if (table->item(row, 1)->text() == QLatin1String(name))
                    check = table->cellWidget(row, 0)->findChild<QCheckBox *>();
        }
        require(check, "the first stream did not list the reload probe");
        if (check->isChecked() != enabled)
            check->click();
        QPushButton *apply = nullptr;
        for (auto *button : dialog->findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("Apply"))
                apply = button;
        require(apply, "Manage plugins has no Apply button");
        apply->click();
        require(!dialog->isVisible(), "Manage plugins did not close after Apply");
        checkRows();
    };
    const auto expect = [](int id, int opened, int closed) {
        const auto counts = ReloadPluginProbe::streams.value(id);
        require(counts.opened == opened && counts.closed == closed, "reload did not reset the stream plugin exactly once");
    };
    store->reload();
    checkRows();
    expect(ids[0], 2, 1);
    expect(ids[1], 2, 1);
    configure(true);
    expect(ids[0], 2, 1);
    expect(ids[1], 2, 1);
    configure(false);
    expect(ids[0], 2, 2);
    expect(ids[1], 3, 2);
    configure(true);
    expect(ids[0], 3, 2);
    expect(ids[1], 4, 3);

    for (int id : ids)
        kshark_unregister_plugin_from_stream(kshark_get_data_stream(context, id), &probe);
    ReloadPluginProbe::store = nullptr;
    qInfo("PASS processing plugin reload: teardown before freeing rows, both streams reset once, and disabled state preserved");
}

void verifyTaskRevisit(KsMainWindow &window, const QString &file, int pid, RevisitMode mode, int peerPid = 0)
{
    const bool fixture = pid == 0;
    require(!fixture || mode == RevisitMode::Cached, "performance modes require a task PID");
    const auto *data = window.traceDataStore();
    if (fixture)
        pid = 42;
    const auto first = std::find_if(data->rows(), data->rows() + data->size(),
        [pid](const kshark_entry *entry) { return entry->pid == pid; });
    require(first != data->rows() + data->size(), "task PID is missing in the recording");
    const int stream = (*first)->stream_id;
    if (mode == RevisitMode::FirstSwitch) {
        const auto peer = std::find_if(data->rows(), data->rows() + data->size(), [stream, pid](const kshark_entry *entry) {
            return entry->stream_id == stream && entry->pid > 0 && entry->pid != pid && entry->event_id >= 0;
        });
        require(peer != data->rows() + data->size(), "expected another task for the first switch benchmark");
        expandTask(window, *peer, 15000);
    } else {
        expandTask(window, stream, pid, 15000);
    }
    auto *graph = window.graphPtr()->glPtr();
    auto *tasks = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *cpus = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-status"));
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *searchStatus = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-find-status"));
    require(tasks && cpus && depth && status && find && query && searchStatus && tasks->count() >= 2,
            "expected task switching, CPU and search controls");
    const auto taskIndex = [&](int taskPid) {
        const int index = tasks->findData(QVariantList{stream, taskPid});
        require(index >= 0, "expected PID missing from task selector");
        return index;
    };
    const auto ready = [&] { return graph->taskExtensionHeight() > 0; };
    const auto finish = [&] { waitFor(ready, "task index did not become ready", 15000); };
    const auto selectTask = [&](int index, bool cached) {
        require(tasks->currentIndex() != index, "task revisit needs two distinct selections");
        tasks->setCurrentIndex(index);
        require(ready() == cached && (cached || status->text().startsWith(QStringLiteral("Indexing"))),
                "task switch did not use the expected cached or fresh index");
    };

    const int mainIndex = taskIndex(pid);
    if (mode == RevisitMode::FirstSwitch) {
        QElapsedTimer elapsed;
        elapsed.start();
        selectTask(mainIndex, false);
        finish();
        const auto readyNs = elapsed.nsecsElapsed();
        waitFor([&] { return !graph->taskExtensionRect().isEmpty(); }, "fresh task did not present its lanes", 15000);
        qInfo("PASS first task switch PID %d: ready %.3f ms / lanes displayed %.3f ms", pid,
              readyNs / 1e6, elapsed.nsecsElapsed() / 1e6);
        return;
    }
    const int peerIndex = fixture ? taskIndex(7) : peerPid > 0 ? taskIndex(peerPid) : mainIndex == 0 ? 1 : 0;
    if (!fixture) {
        selectTask(peerIndex, false);
        finish();
        if (mode == RevisitMode::Oversized) {
            require(data->size() > 2000000, "expected a recording with a long call index");
            selectTask(mainIndex, false);
            finish();
            selectTask(peerIndex, true);
            qInfo("PASS oversized index is not retained; smaller peer is cached");
            return;
        }
        const bool cached = mode == RevisitMode::Cached;
        std::array<qint64, 5> readyTimes, frameTimes;
        QElapsedTimer elapsed;
        qint64 firstFrame = -1;
        bool painted = false;
        int surfaceResizes = 0;
        const auto resize = QObject::connect(graph, &QOpenGLWidget::aboutToResize, &window, [&] { ++surfaceResizes; });
        const auto paint = QObject::connect(graph, &KsGLWidget::paintTaskExtension, &window,
            [&] { painted = true; });
        const auto frame = QObject::connect(graph, &QOpenGLWidget::frameSwapped, &window, [&] {
            if (elapsed.isValid() && firstFrame < 0 && painted && ready())
                firstFrame = elapsed.nsecsElapsed();
        });
        for (size_t sample = 0; sample < readyTimes.size(); ++sample) {
            firstFrame = -1;
            painted = false;
            elapsed.start();
            selectTask(mainIndex, cached);
            finish();
            readyTimes[sample] = elapsed.nsecsElapsed();
            waitFor([&] { return firstFrame >= 0; }, "revisited task did not present a frame", 15000);
            frameTimes[sample] = firstFrame;
            firstFrame = -1;
            painted = false;
            selectTask(peerIndex, cached);
            waitFor([&] { return firstFrame >= 0; }, "peer task did not present a frame", 15000);
        }
        QObject::disconnect(paint);
        QObject::disconnect(frame);
        QObject::disconnect(resize);
        std::sort(readyTimes.begin(), readyTimes.end());
        std::sort(frameTimes.begin(), frameTimes.end());
        const auto middle = readyTimes.size() / 2;
        qInfo("PASS task revisit PID %d: %s p50 ready %.3f ms / first frame %.3f ms (%zu samples)", pid,
              cached ? "cached" : "uncached", readyTimes[middle] / 1e6, frameTimes[middle] / 1e6, readyTimes.size());
        qInfo("Task revisit: %d surface resizes across %zu switches", surfaceResizes, 2 * readyTimes.size());
#ifdef KS_HAS_STABLE_TASK_TIMELINE_SURFACE
        require(surfaceResizes == 0, "task switches reallocated the viewport framebuffer");
#endif
        return;
    }

    require(cpus->findData(0) >= 0, "fixture did not expose CPU 0");
    cpus->setCurrentIndex(cpus->findData(0));
    depth->setCurrentIndex(depth->findData(4));
    const auto summary = status->text();
    const auto height = graph->taskExtensionHeight();
    const auto depthText = depth->itemText(0);
    require(summary.startsWith(QStringLiteral("Calls · off-CPU")), "fixture did not index the wait span");
    find->trigger();
    query->setText(QStringLiteral("child"));
    waitFor([&] { return searchStatus->text() == QStringLiteral("1 matching call"); }, "initial call search did not find child");
    auto *nextMatch = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-next"));
    require(nextMatch && nextMatch->isEnabled(), "the child could not be inspected");
    nextMatch->trigger();
#ifdef KS_HAS_TRACE_DETAILS
    auto *detailTabs = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
    auto *detailTitle = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    auto *overview = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    auto *stackPage = window.findChild<QWidget *>(QStringLiteral("funcgraph-call-stack-page"));
    require(detailTabs && detailTitle && overview && stackPage && detailTitle->isVisible() && detailTitle->text() == QStringLiteral("child"),
            "the initial child inspection did not appear in details");
    overview->setCurrentWidget(stackPage);
    require(stackPage->isVisible(), "could not open Call Stack before changing tasks");
    detailTabs->setCurrentIndex(0);
#endif
#ifdef KS_HAS_TASK_EXTENSION_GEOMETRY
    auto *traceGraph = window.graphPtr();
    for (const int extraPid : {7, 51, 52, 53, 54})
        traceGraph->addTaskPlot(stream, extraPid);
    auto *scroll = traceGraph->findChild<QScrollArea *>();
    const auto firstTop = graph->taskExtensionTop();
    require(scroll && firstTop >= 0, "expanded task had no scroll area or layout position");
    auto *bar = scroll->verticalScrollBar();
    traceGraph->scrollToTaskExtension();
    const int initialScroll = bar->value();
    bar->setValue(initialScroll < bar->maximum() ? initialScroll + 8 : initialScroll - 8);
    require(bar->value() != initialScroll, "fixture cannot test a manual scroll position");
    const int scrollOffset = bar->value() - firstTop;
#endif
    int reveals = 0;
    const auto revealConnection = QObject::connect(&window, &KsMainWindow::traceRowRevealed, &window, [&](size_t) { ++reveals; });
    selectTask(peerIndex, false);
    finish();
    require(cpus->currentData().toInt() == -1 && depth->currentData().toInt() == 0,
            "a task visited for the first time inherited another task's filters");
    depth->setCurrentIndex(depth->findData(1));
    waitFor([&] { return searchStatus->text().startsWith(QStringLiteral("No matching calls")); }, "search still displayed the prior task's calls");
    window.markEntry(ssize_t(0), DualMarkerState::A);
    const auto last = data->size() - 1;
    window.markEntry(last, DualMarkerState::B);
    const auto *histo = graph->model()->histo();
    const auto low = histo->min, high = histo->max;
    selectTask(mainIndex, true);
    require(cpus->currentData().toInt() == 0 && depth->itemText(0) == depthText && status->text() == summary &&
            depth->currentData().toInt() == 4 && reveals == 0 &&
            graph->taskExtensionHeight() == height && histo->min == low && histo->max == high &&
            window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == last,
            "cache hit lost the task's controls, wait summary, time window or markers");
#ifdef KS_HAS_TASK_EXTENSION_GEOMETRY
    const auto top = graph->taskExtensionTop();
    require(top >= 0 && bar->value() == qBound(bar->minimum(), top + scrollOffset, bar->maximum()),
            "cached task did not restore its manual scroll position");
    const auto expected = qBound(bar->minimum(), top - KS_GRAPH_HEIGHT - 10, bar->maximum());
    bar->setValue(bar->minimum());
    graph->setTaskExtension(stream, pid, height);
    traceGraph->scrollToTaskExtension();
    require(bar->value() == expected && graph->taskExtensionRect().isEmpty(),
            "scrolling to the current task forced a synchronous render or missed its layout position");
    graph->QWidget::update();
    waitFor([&] { return !graph->taskExtensionRect().isEmpty(); }, "cached task did not render after reveal");
    require(graph->mapTo(scroll->widget(), graph->taskExtensionRect().topLeft()).y() == top,
            "cached task rendered at a different canvas position from its reveal");
#endif
#ifdef KS_HAS_TRACE_DETAILS
    require(detailTabs->currentIndex() == 0, "restoring an inspection switched away from Events");
    detailTabs->setCurrentIndex(2);
    require(detailTitle->isVisible() && detailTitle->text() == QStringLiteral("child") && stackPage->isVisible(),
            "cached task did not restore the inspected call and its Call Stack page");
#endif
    waitFor([&] { return searchStatus->text() == QStringLiteral("1 matching call"); }, "revisited task could not search cached symbols");
    require(query->text() == QStringLiteral("child"), "switching tasks reset the search query");

    selectTask(taskIndex(51), false);
    selectTask(taskIndex(52), false);
    selectTask(taskIndex(51), false);
    finish();
    for (const int nextPid : {52, 53, 54}) {
        selectTask(taskIndex(nextPid), false);
        finish();
    }
    selectTask(mainIndex, false);
    finish();
    require(cpus->currentData().toInt() == 0 && depth->currentData().toInt() == 4 && reveals == 0 && status->text() == summary,
            "evicting the call index also discarded saved task filters or changed the event selection");
#ifdef KS_HAS_TRACE_DETAILS
    require(detailTitle->isVisible() && detailTitle->text() == QStringLiteral("child") && stackPage->isVisible(),
            "rebuilding a task index did not restore the inspected call and its Call Stack page");
#endif
    selectTask(taskIndex(54), true);
    selectTask(mainIndex, true);
    auto *searchKind = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-kind"));
    require(searchKind, "missing task search types");
    searchKind->setCurrentText(QStringLiteral("Off-CPU: blocked"));
    require(query->text().isEmpty(), "the function name was reused as the blocker query");
    query->setText(QStringLiteral("recorded blocker"));
    selectTask(taskIndex(54), true);
    const auto waitMode = searchKind->model()->index(searchKind->findText(QStringLiteral("Off-CPU: blocked")), 0);
    require(searchKind->currentText() == QStringLiteral("All calls") && !(waitMode.flags() & Qt::ItemIsEnabled) &&
            query->text() == QStringLiteral("child"), "a calls-only task did not restore the call query and disable waiting modes");
    selectTask(mainIndex, true);
    require(searchKind->currentText() == QStringLiteral("Off-CPU: blocked") && (waitMode.flags() & Qt::ItemIsEnabled) &&
            query->text() == QStringLiteral("recorded blocker"), "returning to a task with waits lost the chosen filter or blocker query");
    searchKind->setCurrentText(QStringLiteral("All calls"));
    require(query->text() == QStringLiteral("child"), "switching back lost the previous function query");
    window.loadDataFile(file);
    finish();
    require(cpus->currentData().toInt() == -1 && depth->currentData().toInt() == 0,
            "reopening a trace reused stale view state");
#ifdef KS_HAS_TRACE_DETAILS
    require(detailTitle->text() == QStringLiteral("Selection details"), "old inspection survived a trace reload");
#endif
    const auto reopened = tasks->currentIndex();
    selectTask(taskIndex(54), false);
    finish();
    selectTask(taskIndex(pid), reopened == taskIndex(pid));
    finish();
    auto *store = window.findChild<KsDataStore *>();
    require(store == data, "could not locate the data store for in-place reload");
    store->reload();
    require(histo->data == store->rows() && histo->data_size == size_t(store->size()),
            "native timeline did not bind its histogram to the reloaded rows");
    waitFor([&] { return ready() && tasks->currentData().toList() == QVariantList{stream, pid}; },
            "task index did not return after a data store update");
    selectTask(taskIndex(54), false);
    finish();
    QObject::disconnect(revealConnection);
    qInfo("PASS task revisit: per-task filters, scroll, call and detail page, fixed time range and markers, index eviction and reload");
}

#ifdef KS_HAS_TRACE_DETAILS
int clickTraceLink(QTextBrowser *browser, const QString &href, const QString &label = {})
{
    require(browser && browser->isVisible(), "expected a visible linked detail pane");
    auto *document = browser->document();
    for (auto block = document->begin(); block.isValid(); block = block.next()) {
        for (auto iterator = block.begin(); !iterator.atEnd(); ++iterator) {
            const auto fragment = iterator.fragment();
            if (fragment.charFormat().anchorHref() != href || (!label.isEmpty() && fragment.text() != label))
                continue;
            QTextCursor cursor(document);
            cursor.setPosition(fragment.position() + fragment.length() / 2);
            browser->setTextCursor(cursor);
            browser->ensureCursorVisible();
            const auto point = browser->cursorRect(cursor).center();
            require(browser->anchorAt(point) == href, "the linked field did not hit the intended trace row");
            const int scroll = browser->verticalScrollBar()->value();
            mouse(browser->viewport(), QEvent::MouseButtonPress, point);
            mouse(browser->viewport(), QEvent::MouseButtonRelease, point);
            return scroll;
        }
    }
    require(false, "could not find the expected trace link");
    return -1;
}

void clickSourceLocation(QLabel *location, SourceUrlReceiver &receiver, const QString &href)
{
    require(location && location->isVisible() && location->width() >= 8, "expected a visible linked source location");
    receiver.opened.clear();
    const QPoint point(4, location->height() / 2);
    mouse(location, QEvent::MouseButtonPress, point);
    mouse(location, QEvent::MouseButtonRelease, point);
    require(receiver.opened == QUrl(href), "the source location did not open the expected URL");
}
#endif

void verifyTallTimeline(KsMainWindow &window)
{
    constexpr int frames = 1024;
    const auto *data = window.traceDataStore();
    require(data->size() == 2 * frames, "expected the tall timeline fixture");
    auto *host = window.graphPtr();
    auto *graph = host->glPtr();
    auto *scroll = host->findChild<QScrollArea *>();
    auto *ruler = host->findChild<QWidget *>(QStringLiteral("trace-time-ruler"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    require(scroll && ruler && depth, "missing timeline controls");
    auto **rows = data->rows();
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    expandTask(window, rows[0]);
    host->comboReDraw(1, {1, rows[0]->stream_id, KSHARK_CPU_DRAW, rows[0]->cpu});
    require(depth->currentText() == QStringLiteral("All levels (1024)") && scroll->verticalScrollBar()->maximum() > 16000,
            "the logical timeline did not keep all levels");
    waitFor([&] { return static_cast<QWidget *>(graph)->height() == scroll->viewport()->height(); },
            "the tall timeline still allocated a full-height GL widget");
    const int rowHeight = (graph->taskExtensionHeight() - 3) / (frames + 1);
    const auto rulerPosition = ruler->mapToGlobal(QPoint());
    for (const int level : {frames - 1, frames / 2, 0, frames - 1}) {
        const auto start = rows[level]->ts, end = rows[data->size() - level - 1]->ts;
        showRange(graph, start - 100, end + 100);
        const int offset = (level + 1) * rowHeight + rowHeight / 2;
        host->scrollToTaskExtensionLane(offset);
        QApplication::processEvents();
#ifdef KS_HAS_CPU_TRACK_COLLAPSE
        if (level == frames / 2 || level == 0) {
            const auto *range = graph->model()->histo();
            const auto originalRange = std::make_pair(range->min, range->max);
            const int trackTop = graph->taskExtensionTop();
            host->cpuTracksAction()->trigger();
            QApplication::processEvents();
            require(graph->cpuTracksExpanded() == (level == 0) && graph->comboGraphCount() == 1 &&
                        (level == 0 ? graph->taskExtensionTop() > trackTop : graph->taskExtensionTop() < trackTop) &&
                        std::make_pair(range->min, range->max) == originalRange,
                    "toggling CPU tracks changed a combo plot or the time range of the FuncGraph lane");
        }
#endif
        const auto image = graph->grabFramebuffer();
        const QPoint point(xAt(graph, start + (end - start) * 3 / 4), graph->taskExtensionRect().top() + offset);
        require(image.height() == qRound(scroll->viewport()->height() * graph->devicePixelRatioF()) &&
                graph->rect().contains(point) && scroll->viewport()->rect().contains(graph->mapTo(scroll->viewport(), point)),
                "the scrolled lane was not in the viewport-sized framebuffer");
        const auto color = image.pixelColor(point * graph->devicePixelRatioF());
        if (const auto snapshot = qEnvironmentVariable("FG_TALL_TIMELINE_FRAME"); !snapshot.isEmpty())
            require(image.save(QStringLiteral("%1.%2.png").arg(snapshot).arg(level)), "could not save a scrolled framebuffer");
        require(color.saturation() > 35 && color.lightness() > 128, "the scrolled lane did not paint the expected slice");
        QToolTip::hideText();
        QHelpEvent hover(QEvent::ToolTip, point, graph->mapToGlobal(point));
        QApplication::sendEvent(graph, &hover);
        require(QToolTip::text().startsWith(level == 0 ? QStringLiteral("root\n") : QStringLiteral("child\n")),
                "hit testing used the wrong scroll offset");
        mouse(graph, QEvent::MouseButtonPress, point);
        mouse(graph, QEvent::MouseButtonRelease, point);
        waitFor([&] { return window.viewPtr()->selectedRow() == level; }, "click did not select the exact raw row");
        require(ruler->mapToGlobal(QPoint()) == rulerPosition, "scrolling moved the pinned ruler");
        require(window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == data->size() - 1,
                "click changed the A/B markers");
    }
    graph->model()->update(const_cast<KsDataStore *>(data));
    auto *histo = graph->model()->histo();
    const auto range = std::make_pair(histo->min, histo->max);
    auto *bar = scroll->verticalScrollBar();
    bar->setValue(bar->maximum());
    graph->grabFramebuffer();
    const int comboY = graph->_comboPlots.first().first().base() - KS_GRAPH_HEIGHT / 2;
    int nativeBin = 0;
    ssize_t expectedRow = -1;
    for (; size_t(nativeBin) < histo->n_bins; ++nativeBin) {
        expectedRow = ksmodel_first_index_at_cpu(histo, nativeBin, rows[0]->stream_id, rows[0]->cpu);
        if (expectedRow >= 0)
            break;
    }
    require(expectedRow >= 0, "fixture has no visible native CPU event in the current time window");
    const auto local = graph->mapFrom(scroll->widget(), QPoint(graph->timePlotLeft() + nativeBin, comboY));
    int stream = -1, cpu = -1, pid = -1;
    size_t rawRow = 0;
    require(graph->rect().contains(local), "the native combo plot was outside the scrolled viewport");
    require(graph->getPlotInfo(local, &stream, &cpu, &pid) && stream == rows[0]->stream_id && cpu == rows[0]->cpu && pid == -1,
            "scrolled native combo plot did not map back to its CPU");
    require(graph->find(local, 0, false, &rawRow) && rawRow == size_t(expectedRow),
            "scrolled native combo plot did not map back to its exact event");
    depth->setCurrentIndex(depth->findData(1));
    QApplication::processEvents();
    require(graph->height() < scroll->viewport()->height() && scroll->verticalScrollBar()->maximum() == 0 &&
            graph->taskExtensionRect().top() == graph->taskExtensionTop() &&
            std::make_pair(histo->min, histo->max) == range, "reducing depth did not shrink the canvas while preserving horizontal zoom");
#ifdef KS_HAS_STABLE_TASK_TIMELINE_SURFACE
    require(graph->QWidget::height() == scroll->viewport()->height(), "reducing depth shrank the backing framebuffer");
#else
    require(graph->QWidget::height() == graph->height(), "reducing depth did not restore the short surface");
#endif
    qInfo("PASS tall timeline: 1024 levels, viewport-sized framebuffer, exact slice and native event hits, ruler and A/B");
}

void verifyDeepPaint(KsMainWindow &window, bool peerSelection)
{
    const auto *data = window.traceDataStore();
    require(data->size() > 200000, "deep paint benchmark requires a dense trace");
    auto **rows = data->rows();
    expandTask(window, rows[0], 60000);
    auto *graph = window.graphPtr()->glPtr();
    auto *scroll = window.graphPtr()->findChild<QScrollArea *>();
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    require(scroll && depth && depth->currentText() == QStringLiteral("All levels (48)"), "expected 48 dense call lanes");
    auto *bar = scroll->verticalScrollBar();
    const auto start = rows[0]->ts, end = rows[data->size() - 1]->ts;
    showRange(graph, start, end);
    const auto snapshot = qEnvironmentVariable("FG_DEEP_PAINT_FRAME");
    if (!snapshot.isEmpty())
        require(graph->grabFramebuffer().save(snapshot), "could not save the dense timeline framebuffer");
    const auto plot = graph->taskExtensionRect();
    require(plot.height() > scroll->viewport()->height(), "deep fixture fits without scrolling");
    const int rowHeight = (plot.height() - 3) / 49;
    require(rowHeight > 0, "could not calculate dense lane geometry");
    auto *model = graph->model();
    const auto *histo = model->histo();
    qInfo("Deep frame benchmark: %zd rows, %d × %d logical viewport at %.2f×", data->size(),
          scroll->viewport()->width(), scroll->viewport()->height(), graph->devicePixelRatioF());
    const bool nativeOnly = qEnvironmentVariableIntValue("FG_DEEP_PAINT_NATIVE_ONLY") != 0;
    if (nativeOnly)
        qInfo("Deep frame benchmark: native plots only during timed samples");
    const auto measure = [&](const char *position, const std::function<void(int)> &change = {}, bool changesTime = true,
                             int firstSteps = 0) {
        constexpr int samples = 15;
        std::array<qint64, samples> times;
        std::array<qint64, samples> updateTimes, paintTimes;
        QElapsedTimer timer;
        const auto expected = graph->grabFramebuffer();
        require(!expected.isNull() && graph->grabFramebuffer() == expected,
                "repainting the same viewport changed the framebuffer");
        if (!snapshot.isEmpty())
            require(expected.save(QStringLiteral("%1.%2.png").arg(snapshot, QString::fromLatin1(position))),
                    "could not save the timeline frame for comparison");
        for (int sample = 0; sample < samples; ++sample) {
            const auto range = std::make_pair(histo->min, histo->max);
            timer.start();
            if (change)
                change(sample);
            updateTimes[sample] = timer.nsecsElapsed();
            const auto capture = [&] {
                if (nativeOnly) {
                    const QSignalBlocker block(graph);
                    return graph->grabFramebuffer();
                }
                return graph->grabFramebuffer();
            };
            require(!capture().isNull(), "could not capture the dense timeline framebuffer");
            times[sample] = timer.nsecsElapsed();
            paintTimes[sample] = times[sample] - updateTimes[sample];
            require(!change || (range != std::make_pair(histo->min, histo->max)) == changesTime,
                    "dynamic paint sample changed the viewport unexpectedly or did not change it when expected");
        }
        if (firstSteps > 0 && firstSteps < samples) {
            const auto later = times.begin() + firstSteps;
            const auto firstMax = *std::max_element(times.begin(), later);
            std::sort(later, times.end());
            const int remaining = samples - firstSteps;
            qInfo("Deep frame %s split: first %d steps max %.3f ms; next %d p50 %.3f ms, p90 %.3f ms",
                  position, firstSteps, firstMax / 1e6, remaining, later[remaining / 2] / 1e6, later[remaining * 9 / 10] / 1e6);
        }
        std::sort(times.begin(), times.end());
        qInfo("Deep frame %s: p50 %.3f ms, p90 %.3f ms", position, times[samples / 2] / 1e6, times[samples * 9 / 10] / 1e6);
        if (change) {
            std::sort(updateTimes.begin(), updateTimes.end());
            std::sort(paintTimes.begin(), paintTimes.end());
            qInfo("Deep frame %s breakdown: update p50 %.3f ms, paint and readback p50 %.3f ms", position,
                  updateTimes[samples / 2] / 1e6, paintTimes[samples / 2] / 1e6);
        }
    };
    measure("top");
    if (peerSelection) {
        require(rows[1]->pid != rows[0]->pid && rows[2]->pid == rows[1]->pid, "expected paired events from the other task");
        window.revealTraceRow(1);
        const auto peerFrame = graph->grabFramebuffer();
        window.revealTraceRow(0);
        require(graph->grabFramebuffer() != peerFrame, "a selected call did not update the visible slice highlight");
        window.revealTraceRow(2);
        require(graph->grabFramebuffer() == peerFrame, "an unrelated event kept a stale slice highlight");
        const auto markers = std::make_pair(window.traceMarkers()->markerAPos(), window.traceMarkers()->markerBPos());
        measure("peer event", [&](int sample) {
            const auto row = ssize_t(1 + sample % 2);
            window.revealTraceRow(row);
            require(window.viewPtr()->selectedRow() == row, "the peer event was not selected in Events");
        }, false);
        require(graph->grabFramebuffer() == peerFrame && markers ==
                std::make_pair(window.traceMarkers()->markerAPos(), window.traceMarkers()->markerBPos()),
                "switching peer events changed the Timeline image or A/B markers");
        qInfo("PASS dense peer selection: Events selection and call highlight remain exact on a fixed viewport");
        return;
    }
    const auto inset = (end - start) / 8;
    require(graph->zoomToTimeRange(start + inset, end - inset), "could not initialize the pan benchmark window");
    measure("pan", [&](int sample) {
        const auto step = std::max(1, histo->n_bins / 20);
        if (sample % 2)
            model->shiftBackward(step);
        else
            model->shiftForward(step);
    });
    require(graph->zoomToTimeRange(start + inset, end - inset), "could not reset the pan benchmark window");
    const auto forwardStep = std::max(1, histo->n_bins / 128);
    measure("pan-forward", [&](int) { model->shiftForward(forwardStep); });
    if (!snapshot.isEmpty())
        require(graph->grabFramebuffer().save(snapshot + QStringLiteral(".pan-forward-end.png")),
                "could not save the panned timeline frame for comparison");
    require(graph->zoomToTimeRange(start + inset, end - inset), "could not initialize the zoom benchmark window");
    measure("zoom", [&](int sample) {
        if (sample % 2)
            model->zoomOut(.25, histo->n_bins / 2);
        else
            model->zoomIn(.20, histo->n_bins / 2);
    });
    require(graph->zoomToTimeRange(start, end), "could not restore the full viewport after the benchmark");
    const int canvasTop = graph->mapTo(scroll->widget(), graph->taskExtensionRect().topLeft()).y();
    const int scrollStart = std::max(0, canvasTop - 16);
    require(scrollStart + 15 < bar->maximum(), "dense fixture has no room for the scroll benchmark");
    bar->setValue(scrollStart);
    graph->grabFramebuffer();
    measure("scroll", [&](int sample) {
        bar->setValue(scrollStart + sample + 1);
        require(bar->value() == scrollStart + sample + 1, "could not advance the vertical scroll benchmark");
    }, false, 4);
    const int trackStep = rowHeight + 1;
    require(scrollStart + 15 * trackStep <= bar->maximum(), "dense fixture has no room to scroll across tracks");
    bar->setValue(scrollStart);
    measure("scroll-tracks", [&](int sample) {
        const int offset = scrollStart + (sample + 1) * trackStep;
        bar->setValue(offset);
        require(bar->value() == offset, "could not advance the cross-track scroll benchmark");
    }, false);
    if (!snapshot.isEmpty())
        require(graph->grabFramebuffer().save(snapshot + QStringLiteral(".scroll-tracks-end.png")),
                "could not save the cross-track scroll frame for comparison");
    const auto crossTrackFrame = graph->grabFramebuffer();
    const int crossTrackEnd = bar->value();
    bar->setValue(bar->maximum());
    graph->grabFramebuffer();
    bar->setValue(crossTrackEnd);
    require(graph->grabFramebuffer() == crossTrackFrame,
            "cross-track scroll and a direct jump painted different pixels at the same position");

    bar->setValue(scrollStart);
    graph->grabFramebuffer();
    std::array<QImage, 6> crossPhaseFrames;
    for (size_t step = 0; step < crossPhaseFrames.size(); ++step) {
        bar->setValue(scrollStart + int(step + 1) * rowHeight);
        crossPhaseFrames[step] = graph->grabFramebuffer();
        require(!crossPhaseFrames[step].isNull(), "could not capture the cross-phase scroll frame");
    }
    for (size_t step = 0; step < crossPhaseFrames.size(); ++step) {
        bar->setValue(bar->maximum());
        graph->grabFramebuffer();
        bar->setValue(scrollStart + int(step + 1) * rowHeight);
        const auto jumped = graph->grabFramebuffer();
        if (!snapshot.isEmpty() && jumped != crossPhaseFrames[step]) {
            crossPhaseFrames[step].save(snapshot + QStringLiteral(".cross-phase-scroll.png"));
            jumped.save(snapshot + QStringLiteral(".cross-phase-jump.png"));
        }
        require(jumped == crossPhaseFrames[step],
                "cross-phase scroll and a direct jump painted different pixels at the same position");
    }
    const auto compareScrollFrames = [&](const QString &label) {
        std::array<QImage, 4> scrolledFrames;
        for (size_t phase = 0; phase < scrolledFrames.size(); ++phase) {
            bar->setValue(scrollStart + int(phase));
            scrolledFrames[phase] = graph->grabFramebuffer();
            require(!scrolledFrames[phase].isNull(), "could not capture the scrolled timeline");
            if (!snapshot.isEmpty())
                require(scrolledFrames[phase].save(QStringLiteral("%1.%2-%3.png").arg(snapshot, label).arg(phase)),
                        "could not save a scrolled frame for comparison");
        }
        for (size_t phase = 0; phase < scrolledFrames.size(); ++phase) {
            bar->setValue(bar->maximum());
            graph->grabFramebuffer();
            bar->setValue(scrollStart + int(phase));
            require(graph->grabFramebuffer() == scrolledFrames[phase],
                    "nearby scrolling painted different pixels from returning from the bottom");
        }
        return scrolledFrames.front();
    };
    const auto originalFrame = compareScrollFrames(QStringLiteral("scroll"));
    const auto selected = window.viewPtr()->selectedRow() == 0 ? data->size() - 1 : 0;
    window.revealTraceRow(selected);
    require(window.viewPtr()->selectedRow() == selected, "could not select a different call in the dense trace");
    require(compareScrollFrames(QStringLiteral("scroll-selected")) != originalFrame,
            "changing the selected call left a stale highlight across scroll frames");
    const auto groupAt = [&](int lane) {
        const auto currentPlot = graph->taskExtensionRect();
        const int ypos = currentPlot.top() + lane * rowHeight + rowHeight / 2;
        const QPoint center(currentPlot.center().x(), ypos);
        if (!graph->rect().contains(center) || !scroll->viewport()->rect().contains(graph->mapTo(scroll->viewport(), center)))
            return QPoint();
        const auto frame = graph->grabFramebuffer();
        const auto ratio = graph->devicePixelRatioF();
        for (int xpos = center.x(); xpos < currentPlot.right(); ++xpos)
            if (frame.pixelColor(int((xpos + .5) * ratio), int((ypos + .5) * ratio)) == QColor(0x73, 0x73, 0x73))
                return QPoint(xpos, ypos);
        return QPoint();
    };
    const auto tooltipAt = [&](const QPoint &point) {
        if (!scroll->viewport()->rect().contains(graph->mapTo(scroll->viewport(), point)))
            return false;
        QToolTip::hideText();
        QHelpEvent hover(QEvent::ToolTip, point, graph->mapToGlobal(point));
        return QApplication::sendEvent(graph, &hover) && QToolTip::text().contains(QStringLiteral("click to zoom in"));
    };
    bar->setValue(bar->maximum());
    waitFor([&] {
        const auto bottom = groupAt(48);
        return !bottom.isNull() && tooltipAt(bottom);
    }, "the deepest visible lane did not paint a hit-testable group after scrolling");
    measure("bottom");
    bar->setValue(std::max(0, canvasTop - 1));
    QApplication::processEvents();
    const auto top = groupAt(1);
    require(!top.isNull() && tooltipAt(top), "the top lane did not recover its hit targets after scrolling back");
    const auto span = histo->max - histo->min;
    const auto position = bar->value();
    const auto cursor = graph->mapTo(scroll->viewport(), top);
    mouse(graph, QEvent::MouseButtonPress, top);
    bar->setValue(position + 1);
    require(bar->value() == position + 1, "could not scroll a pixel during a press");
    const auto shifted = graph->mapFrom(scroll->viewport(), cursor);
    require(tooltipAt(shifted), "the one-pixel scroll left the dense hit target");
    mouse(graph, QEvent::MouseButtonRelease, shifted);
    QApplication::processEvents();
    require(histo->max - histo->min == span, "scrolling during a press unexpectedly zoomed the dense group");
    mouse(graph, QEvent::MouseButtonPress, shifted);
    mouse(graph, QEvent::MouseButtonRelease, shifted);
    bar->setValue(position + 2);
    require(bar->value() == position + 2, "could not scroll before the queued click executes");
    QApplication::processEvents();
    require(histo->max - histo->min == span, "a queued dense-group zoom survived scrolling");
    const auto settled = groupAt(1);
    require(!settled.isNull() && tooltipAt(settled), "scrolling invalidation left the group without a hit target");
    mouse(graph, QEvent::MouseButtonPress, settled);
    mouse(graph, QEvent::MouseButtonRelease, settled);
    waitFor([&] { return histo->max - histo->min < span; }, "the dense group was not clickable after scrolling");
    QToolTip::hideText();
    qInfo("PASS deep timeline paint: 48 dense lanes, identical scrolled frames, exact hits, and cancellation of stale clicks");
}

void verifyDenseTree(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    require(data->size() > 200000, "dense tree requires at least 100,000 calls");
    auto **rows = data->rows();
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    auto *panel = window.findChild<QWidget *>(QStringLiteral("funcgraph-call-tree"));
    require(panel, "expected call tree panel");
    auto *tree = panel->findChild<QTreeWidget *>();
    auto *summary = panel->findChild<QLabel *>(QStringLiteral("funcgraph-call-tree-summary"));
    require(tree && summary, "expected call tree and summary");
    const auto setRange = [graph, histo](int64_t low, int64_t high) {
        ksmodel_set_bining(graph->model()->histo(), histo->n_bins, low, high);
        graph->model()->update();
    };
    ssize_t entryRow = data->size() - 10001;
    require(entryRow > 0 && entryRow % 2 == 1, "expected a complete child near the end");
    setRange(rows[entryRow]->ts - 2, rows[entryRow + 5]->ts + 2);
    window.revealTraceRow(entryRow);
    for (auto *action : window.findChildren<QAction *>()) {
        if (action->text() == QStringLiteral("FuncGraph Call Tree")) {
            action->trigger();
            break;
        }
    }
    require(panel->isVisible(), "call tree was not opened");
    waitFor([&] { return findEntry(tree, entryRow) != nullptr; }, "initial range did not show the late child");
    require(findEntry(tree, 0) == nullptr, "fixture must start outside the local scan's context");
    expandTask(window, rows[0], 60000);
    waitFor([&] { return findEntry(tree, 0) != nullptr; }, "tree did not upgrade to the ready task index");
    for (int sample = 0; sample < 5; ++sample) {
        entryRow += 320;
        QElapsedTimer timer;
        timer.start();
        setRange(rows[entryRow]->ts - 2, rows[entryRow + 5]->ts + 2);
        waitFor([&] { return findEntry(tree, entryRow) != nullptr; }, "range did not show the expected child");
        const auto rangeMs = timer.nsecsElapsed() / 1e6;
        auto *child = findEntry(tree, entryRow);
        auto *root = findEntry(tree, 0);
        int children = 0;
        for (ssize_t row = entryRow; row < data->size() - 1 && rows[row]->ts <= histo->max; row += 2)
            ++children;
        require(root && root->text(0) == QStringLiteral("root") && root->data(0, exitRole).toLongLong() == data->size() - 1 &&
                child->parent() == root && root->childCount() == children && tree->topLevelItemCount() == 1 &&
                summary->text().contains(QStringLiteral(" · %1 calls").arg(children + 1)),
                "narrow range lost the enclosing call or included out-of-range siblings");
        timer.restart();
        window.revealTraceRow(entryRow + 3);
        waitFor([&] { return tree->currentItem() == findEntry(tree, entryRow + 2); }, "return did not highlight its call");
        qInfo("Dense tree: range %.1f ms, return highlight %.1f ms", rangeMs, timer.nsecsElapsed() / 1e6);
    }
    const int markerRole = Qt::UserRole + 3;
    const auto *root = findEntry(tree, 0);
    require(root && root->isExpanded(), "expected the return selection to expand the root");
    findEntry(tree, 0)->setData(0, markerRole, QStringLiteral("preserved"));
    const auto low = histo->min, high = histo->max;
    const auto maxOffset = (high - rows[entryRow]->ts) % 32;
    const int shift = maxOffset == 12 || maxOffset == 0 ? 1 : -1;
    setRange(low + shift, high + shift);
    QEventLoop settle;
    QTimer::singleShot(100, &settle, &QEventLoop::quit);
    settle.exec();
    root = findEntry(tree, 0);
    require(root && root->isExpanded() && root->data(0, markerRole).toString() == QStringLiteral("preserved"),
            "panning without crossing any event rebuilt the call tree");

    const auto selectedEntry = entryRow + 160, topEntry = entryRow + 120;
    const auto topItem = [&] { return tree->itemAt(QPoint(4, 4)); };
    setRange(low, rows[entryRow + 500]->ts);
    waitFor([&] { return findEntry(tree, selectedEntry) != nullptr; }, "reading test needs a scrollable tree");
    findEntry(tree, 0)->setExpanded(true);
    tree->setCurrentItem(findEntry(tree, selectedEntry));
    tree->scrollToItem(findEntry(tree, topEntry), QAbstractItemView::PositionAtTop);
    require(topItem() && topItem()->data(0, entryRole).toLongLong() == topEntry,
            "could not establish a reading position in the call tree");

    setRange(rows[entryRow - 40]->ts - 1, rows[entryRow + 500]->ts);
    waitFor([&] { return findEntry(tree, entryRow - 40) != nullptr; }, "panning did not rebuild the overlapping range");
    require(findEntry(tree, 0)->isExpanded() && tree->currentItem() == findEntry(tree, selectedEntry) &&
            topItem() == findEntry(tree, topEntry), "panning lost the manually selected call, expansion or reading position");

#ifdef KS_HAS_DATA_UPDATE_KIND
    findEntry(tree, selectedEntry)->setData(0, markerRole, QStringLiteral("kept across filter"));
    auto *store = const_cast<KsDataStore *>(data);
    store->applyNegEventFilter(rows[selectedEntry]->stream_id, {rows[selectedEntry]->event_id});
    QTimer::singleShot(125, &settle, &QEventLoop::quit);
    settle.exec();
    require(tree->currentItem() == findEntry(tree, selectedEntry) && topItem() == findEntry(tree, topEntry) &&
            tree->currentItem()->data(0, markerRole).toString() == QStringLiteral("kept across filter"),
            "a visibility-only Events filter unnecessarily rebuilt the call tree");
    store->clearAllFilters();
#endif

    const auto explicitEntry = entryRow + 380;
    window.revealTraceRow(explicitEntry + 1);
    waitFor([&] { return tree->currentItem() && tree->currentItem() == findEntry(tree, explicitEntry); },
            "an explicit return did not refocus the call tree");
    findEntry(tree, 0)->setExpanded(false);
    setRange(rows[entryRow - 60]->ts - 1, rows[entryRow + 500]->ts);
    waitFor([&] { return findEntry(tree, entryRow - 60) != nullptr; }, "second overlapping range did not rebuild");
    require(!findEntry(tree, 0)->isExpanded(), "an unchanged external selection reopened a manually collapsed branch");
    qInfo("PASS call tree reading state: exact selection, expansion, scroll anchor and explicit event follow");

    auto *scope = panel->findChild<QComboBox *>();
    const auto buttons = panel->findChildren<QPushButton *>();
    require(scope && !buttons.isEmpty(), "expected call tree scope and navigation controls");
    const auto building = [&] { return summary->text().startsWith(QStringLiteral("Building call tree")); };
    const auto wideReady = [&] { return summary->text().contains(QStringLiteral(" · 5000 calls · Partial results")); };
    setRange(rows[0]->ts, rows[data->size() - 1]->ts);
    QTimer heartbeat;
    heartbeat.setTimerType(Qt::PreciseTimer);
    heartbeat.setInterval(1);
    QElapsedTimer elapsed;
    qint64 lastTick = 0, longestGap = 0;
    int ticksWhileBuilding = 0;
    QObject::connect(&heartbeat, &QTimer::timeout, &window, [&] {
        const auto now = elapsed.nsecsElapsed();
        longestGap = std::max(longestGap, now - lastTick);
        lastTick = now;
        if (building())
            ++ticksWhileBuilding;
    });
    elapsed.start();
    heartbeat.start();
    scope->setCurrentIndex(2);
    waitFor(wideReady, "all-tasks wide range did not publish its limited result");
    heartbeat.stop();
    longestGap = std::max(longestGap, elapsed.nsecsElapsed() - lastTick);
    qInfo("Wide call tree: ready in %.1f ms, longest UI heartbeat gap %.1f ms, %d yields while building",
          elapsed.nsecsElapsed() / 1e6, longestGap / 1e6, ticksWhileBuilding);
    require(ticksWhileBuilding > 0, "wide call tree did not yield to the UI while building");

    scope->setCurrentIndex(1);
    waitFor(building, "wide CPU view did not begin preparing a new tree");
    require(tree->topLevelItemCount() == 0 && std::none_of(buttons.cbegin(), buttons.cend(),
        [](const auto *button) { return button->isEnabled(); }), "pending tree exposed stale rows or navigation");
    scope->setCurrentIndex(0);
    setRange(low, high);
    waitFor([&] { return findEntry(tree, entryRow) != nullptr && summary->text().contains(QStringLiteral(" · PID 42")); },
            "changing the scope and time range did not replace the pending tree");
    require(findEntry(tree, 0) && tree->topLevelItemCount() == 1 && !wideReady(),
            "the cancelled wide result overwrote the requested range");
    qInfo("PASS dense call tree: enclosing calls, exact returns, responsive wide rebuild and cancellation");
}

QPoint previewSearchResult(QTableView *table, int row, int column = 0)
{
    const auto index = table->model()->index(row, column);
    require(table->isVisible() && index.isValid(), "expected a visible result");
    table->scrollTo(index);
    const auto point = table->visualRect(index).center();
    require(table->viewport()->rect().contains(point), "result is clipped by its popup");
    QMouseEvent press(QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(table->viewport(), &press);
    QApplication::sendEvent(table->viewport(), &release);
    return point;
}

void openSearchResult(QTableView *table, int row, int column = 0)
{
    const auto point = previewSearchResult(table, row, column);
    require(table->isVisible() && table->currentIndex().row() == row, "preview did not select a result for opening");
    QMouseEvent doubleClick(QEvent::MouseButtonDblClick, point, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(table->viewport(), &doubleClick);
}

#ifdef KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN
void verifySearchReturnToEvents(KsMainWindow &window, QAction *find, QLineEdit *query, int origin, int result)
{
    auto *view = window.viewPtr();
    auto *back = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    require(back && details, "missing details controls for finding from Events");
    window.showTraceDetailsTab(view);
    window.revealTraceRow(origin);
    const auto filters = view->localFilters();
    const auto markerPositions = [&] {
        auto *markers = window.traceMarkers();
        return std::make_pair(markers->markerAPos(), markers->markerBPos());
    };
    const auto markers = markerPositions();
    const auto text = query->text();
    require(view->isVisible() && view->selectedRow() == origin, "could not start Timeline Find from a selected event");
    window.activateWindow();
    find->trigger();
    waitFor([&] { return query->hasFocus(); }, "could not focus Timeline Find from Events");
    QTest::keyClick(query, Qt::Key_F3);
    require(details->isVisible() && !view->isVisible() && view->selectedRow() == result && query->hasFocus(),
            "a Find result did not open its details and retain the search focus");
    require(back->isVisible() && back->text() == QStringLiteral("Back to Events"),
            "finding from Events discarded the original row");
    const auto *histo = window.graphPtr()->glPtr()->model()->histo();
    const auto range = std::make_pair(histo->min, histo->max);
    QTest::keyClick(query, Qt::Key_Left, Qt::AltModifier);
    require(view->isVisible() && view->selectedRow() == origin && view->eventTable()->hasFocus() && back->isHidden() &&
            view->localFilters() == filters && markerPositions() == markers && query->text() == text &&
            range == std::make_pair(histo->min, histo->max), "returning from Find changed the search or Events context");
    QTest::keyClick(view->eventTable(), Qt::Key_F3);
    require(view->isVisible() && view->selectedRow() == origin && view->eventTable()->hasFocus() &&
            range == std::make_pair(histo->min, histo->max), "F3 took over navigation from the Events table");
    qInfo("PASS Find from Events: show result details, keep query focus, and return to the original event");
}
#endif

class RankWorkerProbe : public QObject {
public:
    int launches = 0;
    bool pauseNext = false;
    QPointer<QThread> worker;
    QSemaphore gate;

protected:
    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::ChildAdded) {
            if (auto *thread = qobject_cast<QThread *>(static_cast<QChildEvent *>(event)->child())) {
                ++launches;
                if (pauseNext) {
                    pauseNext = false;
                    worker = thread;
                    connect(thread, &QThread::started, this, [this] { gate.acquire(); }, Qt::DirectConnection);
                }
            }
        }
        return false;
    }
};

void verifyWaitSearch(KsMainWindow &window, bool dense)
{
    const auto *data = window.traceDataStore();
    auto **rows = data->rows();
    expandTask(window, rows[0]->stream_id, 42, 60000);
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *kind = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-kind"));
    auto *threshold = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-duration"));
    auto *cpu = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-find-status"));
    auto *results = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-results"));
    auto *returnView = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-return-view"));
    auto *table = window.findChild<QTableView *>(QStringLiteral("funcgraph-timeline-results-table"));
    auto *order = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-results-order"));
    auto *ordering = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-results-order-status"));
    auto *next = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-next"));
    auto *previous = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-previous"));
    require(find && find->isEnabled() && query && kind && threshold && cpu && status && results && returnView && table && order && ordering && next && previous,
            "wait search controls did not work on a scheduling-only trace");
    const auto callMode = kind->model()->index(kind->findText(QStringLiteral("All calls")), 0);
    require(kind->currentText() == QStringLiteral("Off-CPU: any") && !(callMode.flags() & Qt::ItemIsEnabled),
            "wait-only Find did not default to Off-CPU or still offers function searches");
    auto *markers = window.traceMarkers();
    const auto last = data->size() - 1;
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(last, DualMarkerState::B);
    ssize_t revealed = -1;
    const auto connection = QObject::connect(&window, &KsMainWindow::traceRowRevealed, &window,
        [&](size_t row) { revealed = row; });
    const auto choose = [&](const QString &label) {
        const auto index = kind->findText(label);
        require(index >= 0, "missing wait search mode");
        kind->setCurrentIndex(index);
    };
    const auto expect = [&](const QString &text) {
        const auto message = QStringLiteral("expected wait result: %1 after selecting %2").arg(text, kind->currentText()).toLocal8Bit();
        waitFor([&] { return status->text() == text; }, message.constData());
    };
    QElapsedTimer timer;
    timer.start();
    find->trigger();
    require(query->placeholderText().startsWith(QStringLiteral("Blocked location")),
            "wait-only Find still asks for a function name");
    if (dense) {
        std::array<int, 2> totals{};
        ssize_t lastOut = -1, longestOut = -1, shortestOut = -1;
        int64_t longest = 0, shortest = std::numeric_limits<int64_t>::max();
        for (ssize_t row = 0; row <= last; ++row) {
            if (rows[row]->event_id != rows[0]->event_id)
                continue;
            if (rows[row]->pid == rows[0]->pid) {
                ++totals.at(rows[row]->cpu);
                if (rows[row]->cpu == 1)
                    lastOut = row;
            } else if (rows[row]->cpu == 1 && lastOut >= 0) {
                const auto length = rows[row]->ts - rows[lastOut]->ts;
                if (length > longest) {
                    longest = length;
                    longestOut = lastOut;
                }
                if (length <= shortest) {
                    shortest = length;
                    shortestOut = lastOut;
                }
            }
        }
        const auto total = totals[0] + totals[1];
        require(total >= 100000 && lastOut >= 0, "expected a large two-CPU wait fixture");
        timer.restart();
        choose(QStringLiteral("Off-CPU: blocked"));
        expect(QStringLiteral("%1 matching waits").arg(total));
        const auto searchMs = timer.nsecsElapsed() / 1e6;
        cpu->setCurrentIndex(cpu->findData(1));
        expect(QStringLiteral("%1 matching waits").arg(totals[1]));
        timer.restart();
        results->trigger();
        require(table->isVisible() && table->model()->rowCount() == totals[1], "dense wait popup lost CPU-filtered rows");
        QApplication::processEvents();
        const auto popupMs = timer.nsecsElapsed() / 1e6;
        require(popupMs < 500, "dense wait popup was too slow");
        const auto verifyScrollResume = [&] {
            auto *scroll = table->verticalScrollBar();
            const int limit = scroll->maximum();
            require(limit > 100, "result list is too short for the scroll resume test");
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            const auto check = [&](int offset, bool keepHighlight) {
                scroll->setValue(offset);
                const int first = table->rowAt(0);
                const int highlighted = table->currentIndex().row();
                const auto revealedBefore = revealed;
                require(first >= 0 && keepHighlight == table->viewport()->rect().intersects(table->visualRect(table->currentIndex())),
                        "failed to place the result preview relative to the viewport");
                QApplication::sendEvent(table, &escape);
                require(!table->isVisible(), "Esc did not dismiss the scrolled result list");
                results->trigger();
                require(table->isVisible() && scroll->value() == offset && table->rowAt(0) == first &&
                        table->currentIndex().row() == (keepHighlight ? highlighted : first) && revealed == revealedBefore &&
                        markers->markerAPos() == 0 && markers->markerBPos() == last,
                        "reopening results lost the scroll position, the visible preview, or the trace selection");
            };
            check(limit / 3, false);
            scroll->setValue(2 * limit / 3);
            const int middle = table->rowAt(table->viewport()->height() / 2);
            require(middle > 0, "could not find a visible result in the middle of the list");
            table->setCurrentIndex(table->model()->index(middle, 0));
            check(scroll->value(), true);
        };
        verifyScrollResume();
        openSearchResult(table, totals[1] - 1);
        require(revealed == lastOut && markers->markerAPos() == 0 && markers->markerBPos() == last,
                "dense wait search revealed the wrong event or changed the markers");
        qInfo("PASS dense wait search: %d matches in %.1f ms, %d filtered rows opened in %.1f ms", total, searchMs, totals[1], popupMs);
        results->trigger();
        QTimer heartbeat;
        heartbeat.setInterval(1);
        int ticks = 0;
        QObject::connect(&heartbeat, &QTimer::timeout, &window, [&] { ++ticks; });
        heartbeat.start();
        timer.restart();
        order->setCurrentIndex(1);
        require(ordering->isVisible() && table->isEnabled() && table->hasFocus(),
                "background ranking disabled the table or moved keyboard focus");
        QKeyEvent home(QEvent::KeyPress, Qt::Key_Home, Qt::ControlModifier);
        QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
        QApplication::sendEvent(table, &home);
        QApplication::sendEvent(table, &down);
        const auto model = table->model();
        require(ordering->isVisible() && table->currentIndex().row() == 1 && revealed == lastOut,
                "trace-order results could not be browsed while sorting");
        const auto previewTime = model->index(1, 1).data();
        const auto pressPoint = table->visualRect(model->index(1, 0)).center();
        require(table->viewport()->rect().contains(pressPoint), "could not press the pending result before it moved");
        QMouseEvent press(QEvent::MouseButtonPress, pressPoint, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(table->viewport(), &press);
        waitFor([&] { return ordering->isHidden(); }, "could not finish ranking a dense set of waits");
        const auto rankMs = timer.nsecsElapsed() / 1e6;
        heartbeat.stop();
        QMouseEvent release(QEvent::MouseButtonRelease, pressPoint, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(table->viewport(), &release);
        require(table->isVisible() && revealed == lastOut, "reordering under a pending mouse click activated a result");
        require(ticks > 0 && model->rowCount() == totals[1] && table->hasFocus() && revealed == lastOut &&
                model->index(table->currentIndex().row(), 1).data() == previewTime,
                "duration sorting blocked input, truncated results, or lost the active preview");
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        const auto copied = QApplication::clipboard()->text().split(QLatin1Char('\t'));
        require(copied.size() == 6 && copied[1] == previewTime.toString() && copied[2] == QStringLiteral("1") &&
                copied[4] == QStringLiteral("Blocked") && table->isVisible() && revealed == lastOut,
                "copy used the old row number after sorting instead of the preserved preview");
        require(model->index(0, 5).data().toString() == QStringLiteral("%1 ns").arg(longest) &&
                model->index(totals[1] - 1, 5).data().toString() == QStringLiteral("%1 ns").arg(shortest),
                "dense ranked list did not expose the longest and shortest durations");
        openSearchResult(table, totals[1] - 1);
        require(revealed == shortestOut, "the last ranked row did not resolve to the latest shortest wait");
        results->trigger();
        require(ordering->isHidden() && table->currentIndex().row() == totals[1] - 1,
                "reopening the dense ranked list did not restore the last opened result");
        require(table->viewport()->rect().contains(table->visualRect(table->currentIndex()).center()),
                "the restored ranked result was not scrolled into view");
        verifyScrollResume();
        const auto scrolledPreview = table->model()->index(table->currentIndex().row(), 1).data();
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(table, &escape);
        next->trigger();
        results->trigger();
        require(revealed != shortestOut && table->isVisible() &&
                table->viewport()->rect().intersects(table->visualRect(table->currentIndex())) &&
                table->model()->index(table->currentIndex().row(), 1).data() != scrolledPreview,
                "stepping to another match did not replace the saved preview and scroll position");
        openSearchResult(table, 0);
        require(revealed == longestOut, "the first ranked row did not resolve to the earliest longest wait");
        cpu->setCurrentIndex(cpu->findData(-1));
        expect(QStringLiteral("%1 matching waits").arg(total));
        RankWorkerProbe ranking;
        auto *timeline = window.findChild<QObject *>(QStringLiteral("funcgraph-timeline-controls"));
        require(timeline, "missing the duration worker owner");
        timeline->installEventFilter(&ranking);
        results->trigger();
        require(ordering->isVisible(), "changing CPU reused an old duration ranking");
        QApplication::sendEvent(table, &home);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(table, &enter);
        require(!table->isVisible() && revealed == 0,
                "activating an unsorted visible row did not select the chronological event");
        QTest::qWait(120);
        require(!ranking.launches, "duration ranking started after the popup closed");

        results->trigger();
        auto *popup = order->window();
        require(popup->isVisible(), "results popup could not reopen after invalidation");
        order->setCurrentIndex(0);
        QTest::qWait(120);
        require(!ranking.launches && ordering->isHidden(), "duration ranking started after switching to trace time");
        ranking.pauseNext = true;
        order->setCurrentIndex(1);
        waitFor([&] { return ranking.worker && ranking.worker->isRunning(); }, "large ranking did not start a worker");
        cpu->setCurrentIndex(cpu->findData(1));
        const bool interrupted = ranking.worker && ranking.worker->isInterruptionRequested();
        ranking.gate.release();
        require(!popup->isVisible() && interrupted, "changing CPU did not dismiss results and interrupt the active ranking");
        expect(QStringLiteral("%1 matching waits").arg(totals[1]));
        results->trigger();
        waitFor([&] { return ordering->isHidden(); }, "ranking did not recover after a filter change");
        openSearchResult(table, 0);
        require(revealed == longestOut && markers->markerAPos() == 0 && markers->markerBPos() == last,
                "rank invalidation changed markers or navigated to the wrong CPU");
        qInfo("PASS dense duration order: %d rows ranked in %.1f ms, %d event-loop ticks, live navigation, stable ties and cancellation", totals[1], rankMs, ticks);
        auto *scope = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-scope"));
        require(scope, "missing dense wait search scope");
        window.markEntry(lastOut, DualMarkerState::A);
        window.markEntry(lastOut, DualMarkerState::B);
        scope->setCurrentText(QStringLiteral("Between A/B"));
        expect(QStringLiteral("1 matching wait"));
        next->trigger();
        require(revealed == lastOut, "bounded dense wait search did not find the last selected CPU interval");
        QObject::disconnect(connection);
        return;
    }
    require(last == 7, "expected blocked, preempted, and otherwise runnable waits");
    expect(QStringLiteral("3 matching waits"));
    threshold->setCurrentIndex(threshold->findData(100000));
    expect(QStringLiteral("2 matching waits"));
    choose(QStringLiteral("Off-CPU: preempted"));
    expect(QStringLiteral("1 matching wait"));
    results->trigger();
    require(table->isColumnHidden(3) && table->model()->headerData(4, Qt::Horizontal).toString() == QStringLiteral("State at switch-out") &&
            table->model()->index(0, 4).data().toString() == QStringLiteral("Preempted") &&
            table->model()->index(0, 5).data().toString() == QStringLiteral("100.000 µs"),
            "wait results lost the switch-out state or an exact duration boundary");
    threshold->setCurrentIndex(threshold->findData(1000000));
    require(!table->isVisible() && !results->isEnabled(), "changing duration left the old wait list active");
    expect(QStringLiteral("No matching Off-CPU waits"));
    threshold->setCurrentIndex(threshold->findData(0));
    choose(QStringLiteral("Off-CPU: runnable"));
    expect(QStringLiteral("1 matching wait"));
    auto *graph = window.graphPtr()->glPtr();
    showRange(graph, rows[0]->ts, rows[3]->ts);
    const auto *histo = graph->model()->histo();
    const auto originalRange = std::make_pair(histo->min, histo->max);
    require(!returnView->isVisible(), "search offered a return before navigating");
    results->trigger();
    openSearchResult(table, 0, 5);
    require(revealed == 6 && histo->min <= rows[6]->ts && histo->max >= rows[7]->ts,
            "jumping to the off-screen runnable wait did not reveal the switch-out and full interval");
    require(returnView->isVisible() && returnView->isEnabled(), "off-screen wait did not offer a return to the original view");
    returnView->trigger();
    require(std::make_pair(histo->min, histo->max) == originalRange && window.viewPtr()->selectedRow() == 6 &&
            revealed == 6 && status->text() == QStringLiteral("1 / 1") && !returnView->isVisible(),
            "returning from a wait lost its event, search position or original time range");
#ifdef KS_HAS_TRACE_DETAILS
    auto *badge = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-badge"));
    auto *afterWake = window.findChild<QPushButton *>(QStringLiteral("funcgraph-wait-after-wake"));
    require(badge && badge->isVisible() && badge->text() == QStringLiteral("Runnable"), "wait search did not update Selection Details");
    require(afterWake && !afterWake->isVisible(), "a wait without wake-up offered a fabricated phase");
#endif
    choose(QStringLiteral("Off-CPU: blocked"));
    query->setText(QStringLiteral("CHILD"));
    expect(QStringLiteral("1 matching wait"));
    results->trigger();
    require(table->model()->index(0, 0).data().toString().startsWith(QStringLiteral("child")) &&
            table->model()->index(0, 5).data().toString() == QStringLiteral("50.000 µs"),
            "blocked search lost the recorded cause or confused full wait with one phase");
    openSearchResult(table, 0);
    require(revealed == 0 && markers->markerAPos() == 0 && markers->markerBPos() == last,
            "blocked result selected another phase or moved a marker");
    query->clear();
    choose(QStringLiteral("Off-CPU: any"));
    expect(QStringLiteral("3 matching waits"));
    window.activateWindow();
    graph->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return graph->hasFocus(); }, "Timeline did not receive focus for wait search");
    QTest::keyClick(graph, Qt::Key_F3);
    require(revealed == 0 && graph->hasFocus(), "F3 did not start at the current wait and keep Timeline focus");
    QTest::keyClick(graph, Qt::Key_F3, Qt::ShiftModifier);
    require(revealed == 6 && status->text() == QStringLiteral("3 / 3") && graph->hasFocus(),
            "Shift+F3 did not wrap in trace order and keep Timeline focus");
    results->trigger();
    auto *resultSummary = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-results-summary"));
    require(resultSummary, "missing highlighted-result preview");
    QTest::keyClick(table, Qt::Key_Home, Qt::ControlModifier);
    require(table->currentIndex().row() == 0, "could not preview the first chronological wait");
    const auto preview = resultSummary->text();
    order->setCurrentIndex(1);
    waitFor([&] { return ordering->isHidden(); }, "duration sorting did not finish");
    const auto lengthAt = [table](int row) { return table->model()->index(row, 5).data().toString(); };
    require(lengthAt(0) == QStringLiteral("200.000 µs") && lengthAt(1) == QStringLiteral("100.000 µs") &&
            lengthAt(2) == QStringLiteral("50.000 µs"), "wait results were not ordered by full elapsed duration");
    require(table->currentIndex().row() == 2 && resultSummary->text() == preview && revealed == 6,
            "duration sorting lost the keyboard preview or navigated before activation");
    order->setCurrentIndex(0);
    require(table->currentIndex().row() == 0 && resultSummary->text() == preview && revealed == 6,
            "restoring trace order lost the keyboard preview");
    order->setCurrentIndex(1);
    require(table->currentIndex().row() == 2 && resultSummary->text() == preview,
            "cached duration sorting did not find the preview's new row");
    const auto previewRange = std::make_pair(histo->min, histo->max);
    QTest::keyClick(table, Qt::Key_Escape);
    require(!table->isVisible() && query->hasFocus(), "Escape did not return focus to the query");
    QTest::keyClick(query, Qt::Key_Down);
    require(table->isVisible() && table->hasFocus() && table->currentIndex().row() == 2 && resultSummary->text() == preview,
            "reopening results did not preserve the highlighted preview");
    require(revealed == 6 && previewRange == std::make_pair(histo->min, histo->max) &&
            markers->markerAPos() == 0 && markers->markerBPos() == last,
            "reopening the preview changed the selected event, viewport or A/B");
    openSearchResult(table, 1);
    require(revealed == 4 && status->text() == QStringLiteral("2 / 3"), "ranked row did not select the original wait");
    results->trigger();
    require(table->currentIndex().row() == 1 && revealed == 4, "ranked results lost the last opened wait");
    QTest::keyClick(table, Qt::Key_Down);
    require(table->currentIndex().row() == 2 && revealed == 4, "browsing a ranked result changed the selected wait");
    QTest::keyClick(table, Qt::Key_Escape);
    next->trigger();
    require(revealed == 6, "ranking unexpectedly changed Next navigation order");
    results->trigger();
    require(table->currentIndex().row() == 0 && revealed == 6, "ranked results did not follow the latest Next selection");
    order->setCurrentIndex(0);
    require(lengthAt(0) == QStringLiteral("50.000 µs") && table->currentIndex().row() == 2,
            "restoring trace order did not keep the selected match");
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(order, &escape);
    require(!table->isVisible() && query->isVisible(), "Escape from the sort control closed more than the results");
    auto *scope = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-scope"));
    require(scope && scope->findText(QStringLiteral("Between A/B")) >= 0, "missing wait search range");
    results->trigger();
    order->setCurrentIndex(1);
    window.markEntry(ssize_t(2), DualMarkerState::A);
    window.markEntry(ssize_t(1), DualMarkerState::B);
    scope->setCurrentText(QStringLiteral("Between A/B"));
    require(!table->isVisible() && !results->isEnabled(), "changing wait scope kept the old ranked list active");
    expect(QStringLiteral("1 matching wait"));
    results->trigger();
    waitFor([&] { return ordering->isHidden(); }, "could not rank scoped waits");
    require(table->model()->rowCount() == 1 && lengthAt(0) == QStringLiteral("50.000 µs"),
            "a wait crossing both boundaries was excluded or clipped");
    openSearchResult(table, 0);
    require(revealed == 0 && markers->markerAPos() == 2 && markers->markerBPos() == 1,
            "a scoped wait did not reveal the original interval or moved A/B");
    window.markEntry(ssize_t(3), DualMarkerState::A);
    window.markEntry(ssize_t(3), DualMarkerState::B);
    expect(QStringLiteral("1 matching wait"));
    next->trigger();
    require(revealed == 0, "an exact switch-in boundary did not include its wait");
    window.markEntry(ssize_t(4), DualMarkerState::A);
    window.markEntry(ssize_t(4), DualMarkerState::B);
    expect(QStringLiteral("1 matching wait"));
    next->trigger();
    require(revealed == 4, "moving A/B did not refresh the wait search at the new switch-out boundary");
#ifdef KS_HAS_TRACE_DETAILS
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(last, DualMarkerState::B);
    expect(QStringLiteral("3 matching waits"));
    showRange(graph, rows[0]->ts, rows[last]->ts);
    const auto rangeBeforeMarking = std::make_pair(histo->min, histo->max);
    const auto selectedBeforeMarking = window.viewPtr()->selectedRow();
    const auto activeMarker = markers->getState();
    const auto middle = rows[4]->ts + (rows[5]->ts - rows[4]->ts) / 2;
    auto *menu = openSliceMenu(graph, QPoint(xAt(graph, middle), graph->taskExtensionRect().top() + 6));
    chooseSliceAction(menu, sliceMenuAction(menu, QStringLiteral("Set A/B to this interval")));
    expect(QStringLiteral("1 matching wait"));
    require(markers->markerAPos() == 4 && markers->markerBPos() == 5 && markers->getState() == activeMarker &&
            rangeBeforeMarking == std::make_pair(histo->min, histo->max) &&
            window.viewPtr()->selectedRow() == selectedBeforeMarking && revealed == 4,
            "marking a wait without a wake event did not preserve the current view or use switch-out and switch-in");
#endif
#ifdef KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN
    verifySearchReturnToEvents(window, find, query, 3, 4);
#endif
    QObject::disconnect(connection);
    qInfo("PASS wait search: states, minimum duration, blocker text, F3, both result orders and markers");
}

void verifyDenseSearch(KsMainWindow &window, bool reschedule = false)
{
    const auto *data = window.traceDataStore();
    const auto pid = data->rows()[0]->pid;
    const auto last = data->size() - 1;
    size_t calls = 0;
    for (ssize_t row = 0; row < last; row += 2)
        calls += data->rows()[row]->pid == pid;
    require(calls >= 100000, "dense search fixture requires at least 100,000 calls in the selected task");
    QElapsedTimer timer;
    timer.start();
    expandTask(window, data->rows()[0], 60000);
    qInfo("Dense search index: %.1f ms (%zu calls)", timer.nsecsElapsed() / 1e6, calls);
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-find-status"));
    auto *next = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-next"));
    require(find && query && status && next, "dense search controls are missing");
    ssize_t revealed = -1;
    const auto connection = QObject::connect(&window, &KsMainWindow::traceRowRevealed, &window,
        [&](size_t row) { revealed = row; });
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(last, DualMarkerState::B);
    find->trigger();
    QApplication::processEvents();
    if (reschedule) {
        auto *kind = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-kind"));
        auto *results = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-results"));
        auto *table = window.findChild<QTableView *>(QStringLiteral("funcgraph-timeline-results-table"));
        auto *order = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-results-order"));
        auto *ordering = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-results-order-status"));
        require(kind && results && table && order && ordering && query->text().isEmpty(), "dense reschedule search requires results and an empty search field");
        const auto timedFilter = [&](const QString &filter, qulonglong total, int firstParity) {
            const auto target = kind->findText(filter);
            require(target >= 0, "dense reschedule filter is unavailable");
            timer.restart();
            kind->setCurrentIndex(target);
            const auto count = QStringLiteral("%1 matching events").arg(total);
            waitFor([&] { return status->text() == count; }, "dense reschedule count was incorrect");
            const auto ready = timer.nsecsElapsed() / 1e6;
            revealed = -1;
            next->trigger();
            waitFor([&] { return revealed >= 0; }, "could not jump to a dense reschedule event");
            require(data->rows()[revealed]->pid == pid && (firstParity < 0 || revealed % 2 == firstParity),
                    "dense reschedule search selected another task or the wrong endpoint");
            qInfo("Dense %s: %llu events ready in %.1f ms", qPrintable(filter), total, ready);
            if (firstParity < 0) {
                timer.restart();
                results->trigger();
                require(table->isVisible() && table->model()->rowCount() == int(total), "dense results popup lost rows");
                QApplication::processEvents();
                const auto popupMs = timer.nsecsElapsed() / 1e6;
                require(popupMs < 500, "dense results popup took too long to render");
                QKeyEvent end(QEvent::KeyPress, Qt::Key_End, Qt::ControlModifier);
                QApplication::sendEvent(table, &end);
                require(table->currentIndex().row() == int(total - 1), "Ctrl+End could not reach the last dense result");
                const auto lastResult = table->currentIndex().row();
                require(table->model()->index(lastResult, 4).data().toString() == QStringLiteral("Return"),
                        "the last dense result was not a return");
                const auto lastTime = table->model()->index(lastResult, 1).data();
                order->setCurrentIndex(1);
                waitFor([&] { return ordering->isHidden(); }, "dense reschedule results did not sort by duration");
                const auto rankedRow = table->currentIndex().row();
                require(table->model()->index(rankedRow, 1).data() == lastTime &&
                        table->model()->index(rankedRow, 4).data().toString() == QStringLiteral("Return"),
                        "duration sorting lost the exact return among tied durations");
                order->setCurrentIndex(0);
                require(table->currentIndex().row() == lastResult, "trace order lost the last exact result after sorting");
                auto lastForTask = last;
                while (data->rows()[lastForTask]->pid != pid)
                    --lastForTask;
                QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(table, &enter);
                require(!table->isVisible() && revealed == lastForTask, "selecting the last dense result revealed a different event");
                qInfo("Dense results: %llu rows opened and painted in %.1f ms; jumped directly to the last return", total, popupMs);
            }
        };
        timedFilter(QStringLiteral("Resched: any"), 2 * calls, -1);
        timedFilter(QStringLiteral("Resched: return"), calls, 1);
        timedFilter(QStringLiteral("Resched: entry"), calls, 0);
        require(window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == last,
                "dense reschedule search moved the markers");
        QObject::disconnect(connection);
        qInfo("PASS dense reschedule search: exact per-task counts and endpoint navigation");
        return;
    }
    auto *scope = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-scope"));
    require(scope, "missing dense call search scope");
    const auto measureSparseScopes = [&](const QString &term, const char *label) {
        query->setText(term);
        waitFor([&] { return status->text() == QStringLiteral("3 matching calls"); }, "sparse scope benchmark did not find three calls");
        std::array<double, 7> times;
        for (auto &elapsed : times) {
            const auto target = scope->currentText() == QStringLiteral("Whole task")
                ? QStringLiteral("Between A/B") : QStringLiteral("Whole task");
            timer.restart();
            scope->setCurrentText(target);
            waitFor([&] { return status->text() == QStringLiteral("3 matching calls"); }, "changing scope lost sparse calls");
            elapsed = timer.nsecsElapsed() / 1e6;
        }
        std::sort(times.begin(), times.end());
        qInfo("Dense search %s scope p50: %.1f ms (%zu samples)", label, times[times.size() / 2], times.size());
        scope->setCurrentText(QStringLiteral("Whole task"));
    };
    measureSparseScopes(QStringLiteral("=root"), "exact");
    measureSparseScopes(QStringLiteral("ro"), "substring");
    for (int iteration = 0; iteration < 5; ++iteration) {
        const auto timedQuery = [&](const QString &text, const QString &expected, const char *kind) {
            timer.restart();
            query->setText(text);
            waitFor([&] { return status->text() == expected; }, "unexpected result count in dense search");
            const auto resultMs = timer.nsecsElapsed() / 1e6;
            double jumpMs = 0;
            if (next->isEnabled()) {
                revealed = -1;
                timer.restart();
                next->trigger();
                waitFor([&] { return revealed >= 0; }, "dense search did not reveal its first result");
                jumpMs = timer.nsecsElapsed() / 1e6;
                require(data->rows()[revealed]->pid == pid && revealed % 2 == 0,
                        "dense search revealed a different task or a return event");
            }
            qInfo("Dense search %s: ready %.1f ms, first jump %.1f ms", kind, resultMs, jumpMs);
        };
        timedQuery(QStringLiteral("boundary"), QStringLiteral("No matching calls in current filters"), "absent");
        timedQuery(QStringLiteral(" ROOT "), QStringLiteral("3 matching calls"), "sparse");
        timedQuery(QStringLiteral("child"), QStringLiteral("%1 matching calls").arg(qulonglong(calls - 3)), "common");
    }
    for (int iteration = 0; iteration < 5; ++iteration) {
        query->setText(QStringLiteral("o"));
        waitFor([&] { return status->text() == QStringLiteral("3 matching calls"); }, "sparse base query did not match");
        timer.restart();
        query->setText(QStringLiteral("ro"));
        query->setText(QStringLiteral(" ROOT "));
        waitFor([&] { return status->text() == QStringLiteral("3 matching calls"); }, "typing a refinement lost sparse matches");
        qInfo("Dense search refinement: ready %.1f ms", timer.nsecsElapsed() / 1e6);
        query->setText(QStringLiteral("root_missing"));
        waitFor([&] { return status->text() == QStringLiteral("No matching calls in current filters"); },
                "refining to an absent term retained old matches");
        query->setText(QStringLiteral("root"));
        waitFor([&] { return status->text() == QStringLiteral("3 matching calls"); }, "shortening a term reused an empty result");
        query->setText(QStringLiteral("child"));
        waitFor([&] { return status->text() == QStringLiteral("%1 matching calls").arg(qulonglong(calls - 3)); },
                "replacing the term did not find calls outside the previous result set");
    }
    query->setText(QStringLiteral("o"));
    waitFor([&] { return status->text() == QStringLiteral("3 matching calls"); }, "sparse substring did not match");
    auto *graph = window.graphPtr()->glPtr();
    showRange(graph, data->rows()[0]->ts, data->rows()[last]->ts);
    std::array<ssize_t, 3> order;
    for (auto &row : order) {
        next->trigger();
        row = revealed;
    }
    constexpr ssize_t rowsPerPage = 96;
    const std::array<ssize_t, 3> expected{0, data->size() / rowsPerPage / 2 * rowsPerPage, data->size() - rowsPerPage};
    const auto first = std::find(expected.cbegin(), expected.cend(), order.front());
    require(first != expected.cend(), "sparse search did not start at a matching entry");
    for (size_t index = 0; index < order.size(); ++index)
        require(order[index] == expected[(size_t(first - expected.cbegin()) + index) % expected.size()],
                "sparse results did not navigate the three matching entries in time order");
    next->trigger();
    require(revealed == order[0] && window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == last,
            "dense search did not wrap or moved the markers");
    window.markEntry(expected.back() + 1, DualMarkerState::A);
    window.markEntry(expected.back() + 1, DualMarkerState::B);
    scope->setCurrentText(QStringLiteral("Between A/B"));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "bounded dense search lost the matching call at the end");
    next->trigger();
    require(revealed == expected.back(), "bounded dense search did not select the correct call");
    query->setText(QStringLiteral("=root"));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "exact search lost a call straddling both markers");
    next->trigger();
    require(revealed == expected.back(), "bounded exact search selected a different call");
    QObject::disconnect(connection);
    qInfo("PASS dense function search: exact per-task counts, time-ordered navigation and preserved markers");
}

void verifyCompactToolbar(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    require(data->size() == 64, "compact toolbar requires two child calls and a deep branch");
    expandTask(window, data->rows()[0]);
    auto *toolbar = window.findChild<QToolBar *>(QStringLiteral("funcgraph-timeline-toolbar"));
    auto *findBar = window.findChild<QToolBar *>(QStringLiteral("funcgraph-timeline-find-toolbar"));
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *report = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-html-report"));
    auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *cpu = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    auto *color = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-color"));
    require(toolbar && findBar && find && report && task && cpu && depth && color, "missing timeline controls");
    const auto wide = window.size();
    window.resize(640, wide.height());
    QApplication::processEvents();
    require(window.width() <= 700 && task->isVisible() && cpu->isVisible() && toolbar->widgetForAction(find)->isVisible(),
            "narrow toolbar hid task selection, CPU filtering, or Find calls");
    require(toolbar->widgetForAction(report)->isVisible() && report->isEnabled(), "narrow toolbar hid the HTML report action");

    auto *view = window.findChild<QToolButton *>(QStringLiteral("funcgraph-timeline-view"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-status"));
    require(view && view->isVisible() && view->menu() && !depth->isVisible() && !color->isVisible(),
            "narrow toolbar did not consolidate display settings");
    require(status && status->width() > 20 && status->toolTip() == status->text(), "status did not fit or lost its full text");
    const auto choice = [&](const QString &label) -> QAction * {
        for (auto *action : view->menu()->actions())
            if (action->text() == label)
                return action;
        return nullptr;
    };
    const auto openMenu = [&] {
        view->menu()->popup(view->mapToGlobal(view->rect().bottomLeft()));
        require(view->menu()->isVisible() && !view->menu()->actions().isEmpty(), "View menu did not open");
    };
    const auto select = [&](QAction *action) {
        if (!action || !action->isEnabled()) {
            for (const auto *option : view->menu()->actions())
                qWarning() << "View option:" << option->text() << option->isEnabled();
            require(false, "View option was not available");
        }
        view->menu()->setActiveAction(action);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(view->menu(), &enter);
        require(!view->menu()->isVisible(), "selecting a View option did not close the menu");
    };
    openMenu();
    require(choice(depth->currentText()) && choice(depth->currentText())->isChecked() &&
            choice(QStringLiteral("Context")) && choice(QStringLiteral("Context"))->isChecked(),
            "View menu did not show the current call depth and color");
    select(choice(QStringLiteral("2 levels")));
    openMenu();
    select(choice(QStringLiteral("Function")));
    cpu->setCurrentIndex(cpu->findData(1));
    require(depth->currentData().toInt() == 2 && color->currentText() == QStringLiteral("Function") && cpu->currentData().toInt() == 1,
            "compact settings did not change the actual timeline filters");
    openMenu();
    select(choice(QStringLiteral("Reschedule samples")));

    auto *findButton = qobject_cast<QToolButton *>(toolbar->widgetForAction(find));
    require(findButton, "Find calls is not a toolbar button");
    findButton->click();
    auto *query = findBar->findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *kind = findBar->findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-kind"));
    auto *threshold = findBar->findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-duration"));
    auto *scope = findBar->findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-scope"));
    auto *refresh = findBar->findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-refresh-view"));
    auto *result = findBar->findChild<QLabel *>(QStringLiteral("funcgraph-timeline-find-status"));
    auto *next = findBar->findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-next"));
    auto *close = findBar->findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-close"));
    auto *results = findBar->findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-results"));
    auto *table = findBar->findChild<QTableView *>(QStringLiteral("funcgraph-timeline-results-table"));
    require(query && kind && threshold && scope && refresh && result && next && close && results && table && query->isVisible() &&
            kind->isVisible() && threshold->isVisible() && scope->isVisible(), "compact search bar lost a filter");
    scope->setCurrentText(QStringLiteral("In view"));
    query->setText(QStringLiteral("noSuchFunction"));
    waitFor([&] { return result->text() == QStringLiteral("No matching calls in current filters"); }, "wrong compact search result");
    const auto centerRow = [findBar](const QWidget *widget) { return widget->mapTo(findBar, widget->rect().center()).y(); };
    const auto searchButton = [findBar](const QAction *action) {
        return findBar->findChild<QToolButton *>(action->objectName() + QStringLiteral("-button"));
    };
    const auto visibleAction = [findBar, searchButton](const QAction *action) {
        const auto *button = searchButton(action);
        return button && button->isVisible() && findBar->rect().contains(QRect(button->mapTo(findBar, QPoint()), button->size()));
    };
    require(visibleAction(close) && visibleAction(next) && visibleAction(results) && visibleAction(refresh) &&
            centerRow(kind) > centerRow(query) + 10 && query->width() >= 220 && result->width() >= 90,
            "compact search clipped an action or crowded the query and status");
    qInfo("Compact search: %d px query, %d px result status in a %d px window", query->width(), result->width(), window.width());
    scope->setCurrentText(QStringLiteral("Whole task"));
    if (const auto snapshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !snapshot.isEmpty()) {
        waitFor([&] { return result->text() == QStringLiteral("No matching calls in current filters"); }, "compact screenshot did not settle");
        require(window.screen()->grabWindow(window.winId()).save(snapshot), "failed to save the compact toolbar screenshot");
    }
    query->setText(QStringLiteral("child"));
    waitFor([&] { return result->text() == QStringLiteral("1 matching call"); }, "search did not use the compact filters");
    threshold->setCurrentIndex(threshold->findData(10000));
    waitFor([&] { return result->text() == QStringLiteral("No matching calls in current filters"); }, "call duration filter kept a short match");
    threshold->setCurrentIndex(threshold->findData(1000));
    waitFor([&] { return result->text() == QStringLiteral("1 matching call"); }, "call duration filter lost an eligible match");
    auto *graph = window.graphPtr()->glPtr();
    showRange(graph, data->rows()[0]->ts, data->rows()[3]->ts - 5000);
    QTest::mouseClick(searchButton(results), Qt::LeftButton);
    const auto screen = table->screen()->availableGeometry();
    auto *popup = table->window();
    require(popup->isVisible() && screen.contains(popup->geometry()), "the compact results popup is clipped or off screen");
    openSearchResult(table, 0);
    require(!table->isVisible() && result->text() == QStringLiteral("1 / 1"), "Results did not work in the compact search bar");
    auto *returnView = toolbar->findChild<QAction *>(QStringLiteral("funcgraph-timeline-return-view"));
    auto *returnButton = returnView ? qobject_cast<QToolButton *>(toolbar->widgetForAction(returnView)) : nullptr;
    const auto fitsToolbar = [toolbar](const QWidget *widget) {
        return widget && widget->isVisible() && toolbar->rect().contains(QRect(widget->mapTo(toolbar, QPoint()), widget->size()));
    };
    const auto actionsFit = [&] {
        return fitsToolbar(task) && fitsToolbar(cpu) && fitsToolbar(view) && fitsToolbar(findButton) &&
               fitsToolbar(toolbar->widgetForAction(report)) && fitsToolbar(returnButton) &&
               fitsToolbar(status) && status->width() > 20 && status->toolTip() == status->text();
    };
    waitFor([&] { return actionsFit() && returnButton->toolButtonStyle() == Qt::ToolButtonIconOnly; },
            "the back button or status did not fit the compact timeline toolbar");

    window.activateWindow();
    query->setFocus();
    query->setSelection(1, 2);
    window.resize(wide);
    waitFor([&] { return view->isVisible() && depth->isVisible() && color->isVisible() &&
                         std::abs(centerRow(kind) - centerRow(query)) <= 2; }, "wide toolbar did not restore direct controls and one-row search");
    require(query->hasFocus() && query->selectedText() == QStringLiteral("hi"), "resizing interrupted the search input");
    window.resize(640, wide.height());
    waitFor([&] { return centerRow(kind) > centerRow(query) + 10 && query->width() >= 220; }, "search width was pinned by the wide layout");
    require(query->hasFocus() && query->selectedText() == QStringLiteral("hi"), "wrapping the filters interrupted the search input");
    window.resize(500, wide.height());
    waitFor([&] {
        const int narrowWidth = std::max(500, window.minimumWidth());
        return narrowWidth <= 700 && window.width() == narrowWidth && query->width() >= 200 &&
               visibleAction(results) && visibleAction(close);
    }, "Find did not fit the narrowest available workspace");
    waitFor(actionsFit, "narrow window clipped a Timeline action or status");
    require(query->hasFocus() && query->selectedText() == QStringLiteral("hi"), "narrow reflow interrupted search input");
    if (const auto snapshot = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !snapshot.isEmpty()) {
        QTest::qWait(100);
        require(window.screen()->grabWindow(window.winId()).save(snapshot + QStringLiteral(".narrow.png")), "failed to save the narrow workspace");
    }
    window.resize(wide);
    waitFor([&] { return depth->isVisible() && std::abs(centerRow(kind) - centerRow(query)) <= 2; }, "search did not return to the wide layout");
    openMenu();
    require(choice(QStringLiteral("Reschedule samples")) && choice(QStringLiteral("Reschedule samples"))->isChecked() &&
            !choice(QStringLiteral("Function")), "the overlay setting did not survive the toolbar layout change");
    view->menu()->hide();
    require(depth->currentData().toInt() == 2 && color->currentText() == QStringLiteral("Function") &&
            cpu->currentData().toInt() == 1 && query->text() == QStringLiteral("child") && result->text() == QStringLiteral("1 / 1"),
            "changing toolbar layouts modified filters or the active search");
    QTest::mouseClick(searchButton(close), Qt::LeftButton);
    require(!findBar->isVisible(), "clicking Close did not hide the responsive search toolbar");
    qInfo("PASS compact toolbar: two-row search with readable input, preserved selection and focus, and accessible filters and actions");
}

void verifyRescheduleSearch(KsMainWindow &window, bool recorded)
{
    const auto *data = window.traceDataStore();
    require(data->size() == 64, "expected two child calls and a nested, multi-CPU trace");
    auto **rows = data->rows();
    auto *graph = window.graphPtr()->glPtr();
    expandTask(window, rows[0]);
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *kind = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-kind"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-find-status"));
    auto *next = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-next"));
    auto *previous = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-previous"));
    auto *results = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-results"));
    auto *table = window.findChild<QTableView *>(QStringLiteral("funcgraph-timeline-results-table"));
    auto *order = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-results-order"));
    auto *cpu = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    auto *ordering = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-results-order-status"));
    require(find && kind && query && status && next && previous && results && table && order && ordering && cpu && depth, "missing reschedule search controls");
    const ssize_t last = data->size() - 1;
    showRange(graph, rows[0]->ts, rows[last]->ts);
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(last, DualMarkerState::B);
    window.revealTraceRow(0);
    ssize_t revealed = -1;
    const auto reveal = QObject::connect(&window, &KsMainWindow::traceRowRevealed, &window,
        [&](size_t row) { revealed = row; });
    const auto select = [&](const QString &text) {
        const auto index = kind->findText(text);
        require(index >= 0, "reschedule search option not found");
        kind->setCurrentIndex(index);
    };
    const auto expect = [&](const QString &text) {
        waitFor([&] { return status->text() == text; }, "reschedule result count or position was wrong");
    };
    find->trigger();
    require(query->text().isEmpty() && !next->isEnabled(), "plain search unexpectedly ran without a query");
    select(QStringLiteral("Resched: any"));
    if (!recorded) {
        expect(QStringLiteral("No matching reschedule events"));
        require(!next->isEnabled() && !previous->isEnabled() && revealed == -1,
                "unknown or absent fields produced a selectable result");
        QObject::disconnect(reveal);
        qInfo("PASS reschedule search: no results for unknown or missing flags");
        return;
    }
    expect(QStringLiteral("64 matching events"));
    previous->trigger();
    require(revealed == 0, "first result did not select its exact entry event");
    previous->trigger();
    require(revealed == last, "reschedule events were not sorted in original event order");
    previous->trigger();
    require(revealed == last - 1, "nested returns were not visited in chronological order");
    results->trigger();
    order->setCurrentIndex(1);
    waitFor([&] { return ordering->isHidden(); }, "could not rank reschedule results");
    require(table->model()->index(0, 4).data().toString() == QStringLiteral("Entry") &&
            table->model()->index(1, 4).data().toString() == QStringLiteral("Return"),
            "same-duration reschedule samples did not keep their chronological order");
    openSearchResult(table, 1, 4);
    require(revealed == last && status->text() == QStringLiteral("64 / 64"), "ranked return picked the wrong raw result or search position");
    order->setCurrentIndex(0);
    query->setText(QStringLiteral("child"));
    expect(QStringLiteral("4 matching events"));
    cpu->setCurrentIndex(cpu->findData(1));
    depth->setCurrentIndex(depth->findData(2));
    expect(QStringLiteral("2 matching events"));
    select(QStringLiteral("Resched: entry"));
    expect(QStringLiteral("1 matching event"));
    next->trigger();
    require(revealed == 3, "entry filter did not select the original child entry");
    select(QStringLiteral("Resched: return"));
    expect(QStringLiteral("1 matching event"));
    results->trigger();
    require(table->model()->index(0, 4).data().toString() == QStringLiteral("Return"), "results did not identify a return endpoint");
    openSearchResult(table, 0, 4);
    require(revealed == last - 1 && status->text() == QStringLiteral("1 / 1"), "return result selected the wrong raw event");
#ifdef KS_HAS_TRACE_DETAILS
    const auto *title = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    require(title && title->text() == QStringLiteral("child"), "return search did not inspect the paired call");
#endif
    depth->setCurrentIndex(depth->findData(1));
    expect(QStringLiteral("No matching reschedule events"));
    require(!next->isEnabled() && window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == last,
            "filtering reschedule results moved markers or ignored the selected depth");
    auto *scope = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-scope"));
    require(scope, "missing reschedule search scope");
    depth->setCurrentIndex(depth->findData(2));
    window.markEntry(ssize_t(3), DualMarkerState::A);
    window.markEntry(last - 2, DualMarkerState::B);
    scope->setCurrentText(QStringLiteral("Between A/B"));
    expect(QStringLiteral("No matching reschedule events"));
    select(QStringLiteral("Resched: any"));
    expect(QStringLiteral("1 matching event"));
    next->trigger();
    require(revealed == 3, "range did not include the exact entry boundary");
    window.markEntry(last - 1, DualMarkerState::A);
    expect(QStringLiteral("1 matching event"));
    next->trigger();
    require(revealed == last - 1, "reversed A/B did not reveal the exact return boundary");
    QObject::disconnect(reveal);
    qInfo("PASS reschedule search: optional name, chronological endpoints, entry CPU and depth, exact return details and markers");
}

#ifdef KS_HAS_TRACE_DETAILS
void verifyFunctionMenuSearch(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    auto **rows = data->rows();
    require(data->size() == 8 && rows[1]->ts - rows[0]->ts == 101, "unexpected exact search fixture");
    expandTask(window, rows[1]);
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *kind = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-kind"));
    auto *scope = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-scope"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-find-status"));
    auto *next = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-next"));
    auto *results = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-results"));
    auto *table = window.findChild<QTableView *>(QStringLiteral("funcgraph-timeline-results-table"));
    auto *summary = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-results-summary"));
    require(find && query && kind && scope && status && next && results && table && summary, "missing exact search controls");

    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(7, DualMarkerState::B);
    window.revealTraceRow(0);
    auto *markers = window.traceMarkers();
    window.activateWindow();
    graph->setFocus(Qt::TabFocusReason);
    waitFor([&] { return graph->hasFocus(); }, "graph did not get focus before slice search");
    showRange(graph, rows[0]->ts, rows[0]->ts + histo->n_bins);
    const auto range = std::make_pair(histo->min, histo->max);
    find->trigger();
    kind->setCurrentText(QStringLiteral("Off-CPU: any"));
    scope->setCurrentText(QStringLiteral("Between A/B"));
    query->setText(QStringLiteral("root"));
    waitFor([&] { return status->text() == QStringLiteral("1 matching wait"); }, "missing wait before slice search");

    constexpr int laneHeight = 23;
    const auto callPoint = [&] {
        return QPoint(xAt(graph, rows[1]->ts) + 2, graph->taskExtensionRect().top() + 2 * laneHeight + 8);
    };
    auto *menu = openSliceMenu(graph, callPoint());
    chooseSliceAction(menu, sliceMenuAction(menu, QStringLiteral("Find this function")));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call") && query->hasFocus(); },
            "slice search did not show and focus its exact match");
    require(query->text() == QStringLiteral("=root.isra.0") && kind->currentText() == QStringLiteral("All calls") &&
            scope->currentText() == QStringLiteral("Between A/B") &&
            std::make_pair(histo->min, histo->max) == range && window.viewPtr()->selectedRow() == 0 &&
            markers->markerAPos() == 0 && markers->markerBPos() == 7,
            "slice search lost the raw symbol, changed filters, or navigated before a match was activated");
    next->trigger();
    require(window.viewPtr()->selectedRow() == 1, "slice search did not navigate to the called clone");

    kind->setCurrentText(QStringLiteral("Off-CPU: any"));
    require(query->text() == QStringLiteral("root"), "slice search changed the saved wait query");
    kind->setCurrentText(QStringLiteral("All calls"));
    require(query->text() == QStringLiteral("=root.isra.0"), "switching from wait search lost the exact function query");
    query->setText(QStringLiteral("=root"));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "exact search conflated the base symbol and clone");
    next->trigger();
    require(window.viewPtr()->selectedRow() == 0, "exact base symbol returned the called clone");
    query->setText(QStringLiteral("=Root"));
    waitFor([&] { return status->text().startsWith(QStringLiteral("No matching")); }, "exact symbol search was case insensitive");
    query->setText(QStringLiteral("Root"));
    waitFor([&] { return status->text() == QStringLiteral("2 matching calls"); }, "editing exact search did not restore substring matching");
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(query, &escape);
    require(!query->isVisible(), "could not close exact search");
    menu = openSliceMenu(graph, callPoint());
    chooseSliceAction(menu, sliceMenuAction(menu, QStringLiteral("Find this function")));
    waitFor([&] { return query->isVisible() && status->text() == QStringLiteral("1 matching call"); },
            "slice did not reopen a closed search");
    window.showTraceDetailsTab(window.viewPtr());
    const auto wide = window.size();
    window.resize(500, wide.height());
    waitFor([&] { return window.width() <= 520; }, "could not open a narrow search workspace");
    query->setText(QStringLiteral("root"));
    waitFor([&] { return status->text() == QStringLiteral("2 matching calls"); }, "narrow popup requires two distinct symbols");
    results->trigger();
    waitFor([&] { return table->isVisible() && summary->isVisible() && table->hasFocus(); }, "compact results did not focus the table");
    const auto compact = [&] {
        return !table->isColumnHidden(0) && !table->isColumnHidden(1) && !table->isColumnHidden(5) &&
            table->isColumnHidden(2) && table->isColumnHidden(3) && table->isColumnHidden(4) &&
            table->columnWidth(0) >= 130 && table->horizontalScrollBar()->maximum() == 0 && table->window()->width() <= window.width();
    };
    waitFor(compact, "the compact results clipped important columns or needed horizontal scrolling");
    require(table->currentIndex().row() == 0 && summary->text() == QStringLiteral("CPU 0 · Entry · Depth 0 · root"),
            "compact results did not preview the first call");
    const auto beforePreview = std::make_pair(histo->min, histo->max);
    previewSearchResult(table, 1);
    require(table->isVisible() && table->currentIndex().row() == 1 &&
            summary->text() == QStringLiteral("CPU 0 · Entry · Depth 1 · root.isra.0") &&
            window.viewPtr()->selectedRow() == 0 && std::make_pair(histo->min, histo->max) == beforePreview,
            "single-click preview did not stay in the list or changed the trace view");
    QTest::keyClick(table, Qt::Key_Up);
    QTest::keyClick(table, Qt::Key_Down);
    require(table->currentIndex().row() == 1 && summary->text() == QStringLiteral("CPU 0 · Entry · Depth 1 · root.isra.0") &&
            table->model()->index(1, 0).data().toString() == QStringLiteral("root") &&
            table->model()->index(1, 0).data(Qt::ToolTipRole).toString().contains(QStringLiteral("root.isra.0")) &&
            window.viewPtr()->selectedRow() == 0 && markers->markerAPos() == 0 && markers->markerBPos() == 7,
            "previewing the next result lost the recorded symbol or navigated implicitly");
    auto *clipboard = QApplication::clipboard();
    clipboard->setText(QStringLiteral("clipboard before result copy"));
    QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
    require(clipboard->text() == QStringLiteral("root.isra.0\t1.000000101 s\t0\t1\tEntry\t209 ns") &&
            table->isVisible() && window.viewPtr()->selectedRow() == 0 && std::make_pair(histo->min, histo->max) == beforePreview,
            "copying the preview did not include the exact symbol and hidden columns, or moved the trace");
    const auto openCopyMenu = [&](int row) {
        const auto point = table->visualRect(table->model()->index(row, 0)).center();
        QContextMenuEvent context(QContextMenuEvent::Mouse, point, table->viewport()->mapToGlobal(point));
        QApplication::sendEvent(table->viewport(), &context);
        auto *copyMenu = table->findChild<QMenu *>(QStringLiteral("funcgraph-timeline-results-copy-menu"));
        require(copyMenu && copyMenu->isVisible() && table->isVisible() && table->currentIndex().row() == row,
                "right-click did not preview the result row or open the copy menu");
        return copyMenu;
    };
    auto *copyMenu = openCopyMenu(0);
    chooseSliceAction(copyMenu, sliceMenuAction(copyMenu, QStringLiteral("Copy trace time")));
    require(clipboard->text() == QStringLiteral("1.000000000 s"), "right-click copied the wrong row's trace time");
    copyMenu = openCopyMenu(1);
    chooseSliceAction(copyMenu, sliceMenuAction(copyMenu, QStringLiteral("Copy function name")));
    require(clipboard->text() == QStringLiteral("root.isra.0") && table->isVisible() && window.viewPtr()->selectedRow() == 0 &&
            std::make_pair(histo->min, histo->max) == beforePreview && markers->markerAPos() == 0 && markers->markerBPos() == 7,
            "copying a symbol stripped its suffix or changed the workspace");
    if (const auto preview = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !preview.isEmpty())
        require(table->window()->grab().save(preview), "failed to save the compact results screenshot");
    auto *open = table->window()->findChild<QPushButton *>(QStringLiteral("funcgraph-timeline-results-open"));
    require(open && open->isVisible() && open->isEnabled() &&
            table->window()->rect().contains(QRect(open->mapTo(table->window(), QPoint()), open->size())),
            "the preview has no usable Open button in a compact popup");
    open->setFocus(Qt::TabFocusReason);
    require(open->hasFocus(), "the Open button could not receive keyboard focus");
    QTest::keyClick(open, Qt::Key_Escape);
    require(!table->isVisible() && query->hasFocus() && window.viewPtr()->selectedRow() == 0,
            "Escape from the Open button should return to the query without a jump");
    results->trigger();
    require(table->currentIndex().row() == 1 && open->isEnabled(), "reopening did not resume the mouse preview");
    QTest::mouseClick(open, Qt::LeftButton);
    require(!table->isVisible() && query->hasFocus() && window.viewPtr()->selectedRow() == 1 &&
            markers->markerAPos() == 0 && markers->markerBPos() == 7,
            "Open did not jump to the exact previewed clone or changed A/B");
    window.resize(wide);
    QApplication::processEvents();
    results->trigger();
    require(table->isVisible() && !table->isColumnHidden(2) && !table->isColumnHidden(3) && !table->isColumnHidden(4),
            "wide results did not restore the call metadata columns");
    QTest::keyClick(table, Qt::Key_Escape);
    window.resize(500, wide.height());
    kind->setCurrentText(QStringLiteral("Off-CPU: any"));
    waitFor([&] { return status->text() == QStringLiteral("1 matching wait"); }, "compact wait fixture lost the current query");
    results->trigger();
    waitFor(compact, "compact wait results did not fit the key columns");
    require(summary->text().startsWith(QStringLiteral("CPU 0 · Blocked · ")) && summary->text().contains(QStringLiteral("root")),
            "compact wait results did not show the state and blocker");
    copyMenu = openCopyMenu(0);
    chooseSliceAction(copyMenu, sliceMenuAction(copyMenu, QStringLiteral("Copy row")));
    const auto waitFields = clipboard->text().split(QLatin1Char('\t'));
    require(waitFields.size() == 6 && waitFields[0].contains(QStringLiteral("root")) &&
            waitFields[2] == QStringLiteral("0") && waitFields[3].isEmpty() && waitFields[4] == QStringLiteral("Blocked") &&
            table->isVisible() && window.viewPtr()->selectedRow() == 1,
            "copying a wait must retain its blocker, state, and empty depth without jumping");
    QTest::keyClick(table, Qt::Key_Escape);
    qInfo("PASS slice search: exact recorded symbol, no implicit jump, retained filters and separate wait query");
    qInfo("PASS responsive search results: mouse and keyboard preview, exact Open, compact and wide columns");
    qInfo("PASS result copy: exact symbol, trace time and all columns for calls and waits without jumping");
}
#endif

void verifyFunctionSearch(KsMainWindow &window, const QString &file)
{
    const auto *data = window.traceDataStore();
    require(data->size() == 64, "find fixture requires two child calls and a deep branch");
    expandTask(window, data->rows()[0]);
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-find-status"));
    auto *previous = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-previous"));
    auto *next = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-next"));
    auto *results = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-results"));
    auto *returnView = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-return-view"));
    auto *table = window.findChild<QTableView *>(QStringLiteral("funcgraph-timeline-results-table"));
    auto *levels = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    auto *cpus = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    require(find && query && status && previous && next && results && returnView && table && levels && cpus && cpus->findData(1) != -1 &&
            find->isEnabled() && !query->isVisible(),
            "find controls are not available or clutter the initial view");
    ssize_t revealed = -1;
    const auto connection = QObject::connect(&window, &KsMainWindow::traceRowRevealed, &window,
        [&](size_t row) { revealed = row; });
    window.markEntry(ssize_t(0), DualMarkerState::A);
    const auto lastRow = data->size() - 1;
    window.markEntry(lastRow, DualMarkerState::B);
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    showRange(graph, data->rows()[0]->ts, data->rows()[2]->ts + 5000);
    window.activateWindow();
    graph->setFocus(Qt::TabFocusReason);
    waitFor([&] { return graph->hasFocus(); }, "graph did not get focus before search");
    QKeyEvent findShortcut(QEvent::KeyPress, Qt::Key_F, Qt::ControlModifier, QStringLiteral("f"));
    QApplication::sendEvent(graph, &findShortcut);
    waitFor([&] { return query->isVisible() && query->hasFocus(); }, "Ctrl+F did not focus call search");
    auto *searchScroll = window.graphPtr()->findChild<QScrollArea *>();
    require(searchScroll && !returnView->isVisible(), "back to view should be unavailable before a search jump");
    const auto initialRange = std::make_pair(histo->min, histo->max);
    const auto initialScroll = searchScroll->verticalScrollBar()->value();
    query->setText(QStringLiteral("chil"));
    waitFor([&] { return status->text() == QStringLiteral("2 matching calls"); }, "missing substring search before refining");
    query->setText(QStringLiteral("=chil"));
    waitFor([&] { return status->text().startsWith(QStringLiteral("No matching")); }, "exact query matched a substring");
    const auto rowBeforeNoMatch = revealed;
    graph->setFocus(Qt::OtherFocusReason);
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_F3);
    require(revealed == rowBeforeNoMatch && graph->hasFocus() && !returnView->isVisible(),
            "F3 jumped with no matches or moved focus off Timeline");
    query->setFocus(Qt::OtherFocusReason);
    query->setText(QStringLiteral("="));
    require(!next->isEnabled() && status->text().startsWith(QStringLiteral("Enter a full function name")),
            "empty exact query matched all calls");
    query->setText(QStringLiteral("bad match"));
    query->setText(QStringLiteral(" ChIL "));
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(query, &enter);
    require(status->text() == QStringLiteral("1 / 2"), "Enter should bypass the typing delay on a small task");
    require(revealed == 1, "first match did not reveal the first child entry");
#ifdef KS_HAS_TRACE_DETAILS
    auto *title = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    require(title && title->text() == QStringLiteral("child") && title->isVisible(), "navigation did not show call details");
#endif
    results->trigger();
    require(table->model()->rowCount() == 2 && table->currentIndex().row() == 0 &&
            table->model()->index(1, 0).data().toString() == QStringLiteral("child") &&
            table->model()->index(1, 1).data().toString().endsWith(QStringLiteral(" s")) &&
            table->model()->index(1, 2).data().toInt() == 1 && table->model()->index(1, 3).data().toInt() == 1 &&
            table->model()->index(1, 4).data().toString() == QStringLiteral("Entry"), "result rows did not describe the matched calls");
    openSearchResult(table, 1);
    require(revealed == 3 && status->text() == QStringLiteral("2 / 2") &&
            histo->min <= data->rows()[3]->ts && histo->max > data->rows()[3]->ts,
            "clicking a result did not navigate to the off-screen call");
    graph->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return graph->hasFocus(); }, "Timeline did not regain focus after choosing a result");
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_F3);
    require(revealed == 1 && status->text() == QStringLiteral("1 / 2") && graph->hasFocus(),
            "F3 did not wrap forwards on Timeline and keep its focus");
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_F3, Qt::ShiftModifier);
    require(revealed == 3 && status->text() == QStringLiteral("2 / 2") && graph->hasFocus(),
            "Shift+F3 did not wrap backwards on Timeline and keep its focus");
    next->trigger();
    require(revealed == 1 && status->text() == QStringLiteral("1 / 2"), "Next did not wrap");
    query->setFocus(Qt::OtherFocusReason);
    QKeyEvent back(QEvent::KeyPress, Qt::Key_Return, Qt::ShiftModifier);
    QApplication::sendEvent(query, &back);
    require(revealed == 3 && status->text() == QStringLiteral("2 / 2"), "Shift+Enter did not wrap backwards");
    QKeyEvent openResults(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QApplication::sendEvent(query, &openResults);
    require(table->isVisible() && table->currentIndex().row() == 1, "Down did not open the results at the current match");
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_F3);
    require(table->isVisible() && table->hasFocus() && table->currentIndex().row() == 1 && revealed == 3,
            "F3 stole navigation from the open results list");
    QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
    QApplication::sendEvent(table, &up);
    QApplication::sendEvent(table, &enter);
    require(!table->isVisible() && revealed == 1 && status->text() == QStringLiteral("1 / 2"), "keyboard result navigation failed");
    QApplication::sendEvent(query, &openResults);
    QKeyEvent dismiss(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(table, &dismiss);
    require(!table->isVisible() && query->isVisible() && revealed == 1, "Escape should dismiss only the results without selecting a call");
    require(window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == lastRow,
            "search moved the A/B markers");
    require(returnView->isVisible(), "result navigation did not save the starting view");
    returnView->trigger();
    require(std::make_pair(histo->min, histo->max) == initialRange && searchScroll->verticalScrollBar()->value() == initialScroll &&
            graph->hasFocus() && !returnView->isVisible() && window.viewPtr()->selectedRow() == 1 && revealed == 1 &&
            status->text() == QStringLiteral("1 / 2") && window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == lastRow,
            "return after several results did not restore the first view or preserve selection and A/B");
    showRange(graph, data->rows()[0]->ts, data->rows()[lastRow]->ts);
    const auto plotForCpus = graph->taskExtensionRect();
    const auto heightPerLane = (plotForCpus.height() - 3) / 32;
    const auto childY = plotForCpus.top() + 2 * heightPerLane + heightPerLane / 2;
    const QPoint firstChild(xAt(graph, data->rows()[1]->ts), childY);
    const QPoint secondChild(xAt(graph, data->rows()[3]->ts) + 2, childY);
    const auto colorsAtChildren = [&] {
        QImage panel(graph->size(), QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&panel);
        graph->paintTaskExtension(&painter, plotForCpus);
        painter.end();
        return qMakePair(panel.pixelColor(firstChild), panel.pixelColor(secondChild));
    };
    const auto bothChildren = colorsAtChildren();
    results->trigger();
    require(table->isVisible(), "results popup did not reopen before changing the CPU filter");
    cpus->setCurrentIndex(cpus->findData(0));
    require(!table->isVisible() && !results->isEnabled() && table->model()->rowCount() == 0,
            "stale results remained available after the CPU filter changed");
    const auto firstCpu = colorsAtChildren();
    require(firstCpu.first == bothChildren.first && firstCpu.second != bothChildren.second,
            "CPU 0 paint did not selectively hide the migrated child");
    cpus->setCurrentIndex(cpus->findData(1));
    const auto secondCpu = colorsAtChildren();
    require(secondCpu.first != bothChildren.first && secondCpu.second == bothChildren.second,
            "CPU 1 paint did not selectively hide the first child");
    cpus->setCurrentIndex(cpus->findData(0));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "CPU filter did not remove the migrated child");
    next->trigger();
    require(revealed == 1, "CPU 0 search returned the wrong entry");
    cpus->setCurrentIndex(cpus->findData(1));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "CPU 1 search lost its child");
    next->trigger();
    require(revealed == 3 && data->rows()[revealed]->cpu == 1, "CPU 1 search returned the wrong entry");
    cpus->setCurrentIndex(cpus->findData(-1));
    levels->setCurrentIndex(levels->findData(1));
    const auto rowBeforeDepthChange = revealed;
    graph->setFocus(Qt::OtherFocusReason);
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_F3);
    waitFor([&] { return status->text().startsWith(QStringLiteral("No matching")); }, "depth limit did not exclude child calls");
    require(revealed == rowBeforeDepthChange && !next->isEnabled() && !previous->isEnabled(),
            "old results remained navigable after filtering");
    query->setText(QStringLiteral("root"));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "visible root not found under depth filter");
    query->clear();
    require(!next->isEnabled() && status->text().startsWith(QStringLiteral("Search current")), "clear did not reset search");
    query->setText(QStringLiteral("child"));
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(query, &escape);
    require(!query->isVisible() && graph->hasFocus() && !next->isEnabled(), "Escape did not cancel search and return focus");
    const auto rowAfterClosingSearch = revealed;
    QTest::keyClick(graph, Qt::Key_F3);
    require(!query->isVisible() && revealed == rowAfterClosingSearch, "F3 navigated after closing Find");
    levels->setCurrentIndex(levels->findData(0));
    find->trigger();
    waitFor([&] { return status->text() == QStringLiteral("2 matching calls"); }, "reopened search did not use updated filters");
    auto *scroll = searchScroll;
    scroll->verticalScrollBar()->setValue(0);
    query->setText(QStringLiteral("boundary"));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "deepest call not found");
    next->trigger();
    constexpr ssize_t boundaryRow = 32;
    require(revealed == boundaryRow && scroll->verticalScrollBar()->value() > 0, "search did not scroll to the deep call");
    const auto plot = graph->taskExtensionRect();
    require(!plot.isEmpty() && scroll->viewport()->rect().contains(graph->mapTo(scroll->viewport(), plot.bottomLeft() - QPoint(0, 12))),
            "the matching deep lane is outside the visible Timeline");
    if (const auto preview = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !preview.isEmpty()) {
        QApplication::processEvents();
        graph->grabFramebuffer();
        QApplication::processEvents();
        require(window.screen()->grabWindow(window.winId()).save(preview), "failed to save search screenshot");
    }
#ifdef KS_HAS_TRACE_DETAILS
    auto *stack = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-stack"));
    auto *overview = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    auto *backToCall = window.findChild<QToolButton *>(QStringLiteral("funcgraph-call-stack-back"));
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    require(stack && overview && backToCall && details, "expected stack navigation in Selection Details");
    window.showTraceDetailsTab(details);
    overview->setCurrentWidget(stack->parentWidget());
    const auto showsSelectedFrame = [stack] {
        const auto *bar = stack->verticalScrollBar();
        return bar->maximum() > 0 && bar->value() == bar->maximum();
    };
    require(showsSelectedFrame(), "opening a long call stack did not scroll to its selected frame");
    cpus->setCurrentIndex(cpus->findData(1));
    constexpr ssize_t parentRow = boundaryRow - 1;
    const auto parentLink = QStringLiteral("trace-call:%1").arg(parentRow);
    clickTraceLink(stack, parentLink);
    require(revealed == parentRow && backToCall->isVisible() && stack->isVisible() && showsSelectedFrame(),
            "stack did not open the exact recursive frame and keep its details tab");
    QApplication::processEvents();
    const auto selectionFrame = graph->grabFramebuffer();
    const auto borderColor = [&](ssize_t row, int depth) {
        const auto currentPlot = graph->taskExtensionRect();
        const auto currentLaneHeight = (currentPlot.height() - 3) / 32;
        const QPoint border(xAt(graph, data->rows()[row]->ts) + 15,
                            currentPlot.top() + (depth + 1) * currentLaneHeight + 2);
        return selectionFrame.pixelColor(border * graph->devicePixelRatioF());
    };
    require(borderColor(parentRow, 29) == Qt::black && borderColor(boundaryRow, 30) != Qt::black,
            "stack navigation did not move the selected slice outline to the parent lane");
    if (const auto preview = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !preview.isEmpty()) {
        QApplication::processEvents();
        require(window.screen()->grabWindow(window.winId()).save(preview + QStringLiteral(".stack.png")),
                "failed to save a screenshot of the selected stack frame");
    }
    clickTraceLink(stack, QStringLiteral("trace-call:0"));
    require(revealed == 0 && cpus->currentData().toInt() == 1 &&
            window.statusBar()->currentMessage().contains(QStringLiteral("filter hides")),
            "a hidden ancestor was not inspected without changing the active CPU filter");
    backToCall->click();
    require(revealed == parentRow && backToCall->isVisible(), "Back lost one step of the stack trail");
    backToCall->click();
    require(revealed == boundaryRow && backToCall->isHidden() && stack->isVisible() &&
            window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == lastRow,
            "Back did not return to the original slice without changing its tab and A/B");
    require(scroll->viewport()->rect().contains(graph->mapTo(scroll->viewport(), plot.bottomLeft() - QPoint(0, 12))),
            "Back did not reveal the deepest lane");
    clickTraceLink(stack, parentLink);
#endif
    cpus->setCurrentIndex(cpus->findData(-1));
    auto *scope = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-scope"));
    auto *refresh = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-refresh-view"));
    require(scope && refresh && scope->currentText() == QStringLiteral("Whole task"), "missing default call search scope");
    auto **rows = data->rows();
    query->setText(QStringLiteral("child"));
    showRange(graph, rows[2]->ts, (rows[2]->ts + rows[3]->ts) / 2);
    scope->setCurrentText(QStringLiteral("In view"));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "viewport lost a call touching its left boundary");
    next->trigger();
    require(revealed == 1 && status->text() == QStringLiteral("1 / 1"), "scoped jump did not reveal the earlier entry");
    showRange(graph, rows[3]->ts + 200, rows[lastRow - 1]->ts - 200);
    query->setText(QStringLiteral("CHILD"));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "query edit lost the saved viewport range");
    next->trigger();
    require(revealed == 1, "jump or pan silently changed the saved search range");
    showRange(graph, rows[3]->ts + 200, rows[lastRow - 1]->ts - 200);
    refresh->trigger();
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "refreshed viewport did not include the crossing call");
    next->trigger();
    require(revealed == 3, "refresh did not adopt the new viewport");
    window.traceMarkers()->reset();
    window.markEntry(ssize_t(2), DualMarkerState::A);
    scope->setCurrentText(QStringLiteral("Between A/B"));
    require(status->text() == QStringLiteral("Set both A and B to search between them") && !results->isEnabled(),
            "missing marker did not clear results and explain how to proceed");
    window.markEntry(ssize_t(2), DualMarkerState::B);
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "a single-timestamp range lost the call ending there");
    next->trigger();
    require(revealed == 1, "a zero-width range selected the wrong call");
    scope->setCurrentText(QStringLiteral("Whole task"));
    if (returnView->isVisible())
        returnView->trigger();
    showRange(graph, rows[0]->ts, rows[2]->ts + 5000);
    scroll->verticalScrollBar()->setValue(0);
    const auto shallowRange = std::make_pair(histo->min, histo->max);
    query->setText(QStringLiteral("boundary"));
    waitFor([&] { return status->text() == QStringLiteral("1 matching call"); }, "could not search for a distant, deep call");
    next->trigger();
    require(revealed == boundaryRow && scroll->verticalScrollBar()->value() > 0 && returnView->isVisible(),
            "did not capture the view when scrolling to a deep search result");
    QApplication::sendEvent(query, &escape);
    require(!query->isVisible() && returnView->isVisible(), "closing Find made it impossible to return to the saved view");
    returnView->trigger();
    require(!returnView->isVisible() && scroll->verticalScrollBar()->value() == 0 && shallowRange == std::make_pair(histo->min, histo->max) &&
            window.viewPtr()->selectedRow() == boundaryRow && revealed == boundaryRow,
            "return after closing Find did not restore both axes with the result still selected");
    find->trigger();
    waitFor([&] { return next->isEnabled(); }, "could not reopen the deep-call search");
    next->trigger();
    require(returnView->isVisible(), "second navigation did not capture a fresh return point");
#ifdef KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN
    verifySearchReturnToEvents(window, find, query, 0, boundaryRow);
    auto *detailsToggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
    auto *backToEvents = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    require(detailsToggle && backToEvents, "missing collapsible details controls");
    detailsToggle->click();
    require(!window.viewPtr()->isVisible() && !details->isVisible(), "details did not collapse before Find");
    if (returnView->isVisible())
        returnView->trigger();
    find->trigger();
    QApplication::processEvents();
    const int laneHeight = (graph->taskExtensionHeight() - 3) / 32;
    const int laneBottom = graph->taskExtensionTop() + 32 * laneHeight - 1;
    const int collapsedHeight = scroll->viewport()->height();
    auto *scrollBar = scroll->verticalScrollBar();
    scrollBar->setValue(laneBottom - collapsedHeight + 22);
    const int originScroll = scrollBar->value();
    require(laneBottom - originScroll >= collapsedHeight - 22 && laneBottom - originScroll < collapsedHeight && laneHeight > 0,
            "could not position the deepest lane at the bottom of the expanded timeline");
    QTest::keyClick(query, Qt::Key_Return);
    require(details->isVisible() && title->text() == QStringLiteral("boundary") && revealed == boundaryRow &&
            query->hasFocus() && backToEvents->isHidden(), "Find did not reopen the collapsed call details correctly");
    require(scroll->viewport()->height() < collapsedHeight - 22 && laneBottom - scrollBar->value() < scroll->viewport()->height() &&
            laneBottom - laneHeight + 1 >= scrollBar->value(), "opening Find details clipped the selected lane");
    require(returnView->isVisible(), "opening Find details did not save the previous scroll position");
    returnView->trigger();
    require(scrollBar->value() == originScroll && window.viewPtr()->selectedRow() == boundaryRow,
            "Back to view did not restore the scroll position with the result still selected");
    auto *splitter = qobject_cast<QSplitter *>(window.graphPtr()->parentWidget());
    require(splitter && splitter->count() == 2, "missing Timeline details splitter");
    showRange(graph, rows[boundaryRow]->ts - 5000, rows[boundaryRow + 1]->ts + 5000);
    const auto rangeBeforeShrink = std::make_pair(histo->min, histo->max);
    const auto markerRows = [&] {
        auto *markers = window.traceMarkers();
        return std::make_pair(markers->markerAPos(), markers->markerBPos());
    };
    const auto markersBeforeShrink = markerRows();
    const auto laneVisible = [&] {
        const int top = scrollBar->value();
        return laneBottom - laneHeight + 1 >= top && laneBottom < top + scroll->viewport()->height();
    };
    const auto shrinkTimeline = [&](int amount) {
        const auto sizes = splitter->sizes();
        splitter->setSizes({sizes[0] - amount, sizes[1] + amount});
        QApplication::processEvents();
    };
    scrollBar->setValue(scrollBar->maximum());
    const int scrollBeforeShrink = scrollBar->value();
    require(laneVisible(), "the selected lane was not visible before resizing details");
    shrinkTimeline(80);
    require(laneBottom >= scrollBeforeShrink + scroll->viewport()->height() && laneVisible(),
            "resizing details clipped a previously visible selection");
    require(window.viewPtr()->selectedRow() == boundaryRow && !returnView->isVisible() &&
            markerRows() == markersBeforeShrink && std::make_pair(histo->min, histo->max) == rangeBeforeShrink,
            "resizing details changed the selected event, markers, time window or saved view");
    scrollBar->setValue(0);
    require(!laneVisible(), "could not scroll away from the selected lane");
    shrinkTimeline(40);
    require(scrollBar->value() == 0 && !laneVisible(), "resizing details pulled back a scrolled-away selection");
    qInfo("PASS selection anchoring: anchor visible lane on shrink, preserve context and respect manual scrolling");
#endif
    query->setText(QStringLiteral("root"));
    waitFor([&] { return results->isEnabled(); }, "results were not ready before trace reload");
    results->trigger();
    require(table->isVisible(), "results failed to open before trace reload");
    window.loadDataFile(file);
    require(!next->isEnabled() && !results->isEnabled() && !returnView->isVisible() && !table->isVisible() && table->model()->rowCount() == 0,
            "old search results survived reloading the trace");
#ifdef KS_HAS_TRACE_DETAILS
    require(backToCall->isHidden(), "the old stack trail survived reloading the trace");
    qInfo("PASS call stack: recursive frame identity, active CPU filter, Back trail, scroll and trace reload");
#endif
    QObject::disconnect(connection);
    qInfo("PASS function search: Ctrl+F, F3, direct mouse and keyboard selection, off-screen and deep matches, CPU, depth, markers and cancellation");
}

#ifdef KS_HAS_TRACE_DETAILS
void verifyTreeInspection(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    auto **rows = data->rows();
    const auto lastRow = data->size() - 1;
    require(lastRow > 0, "expected a function graph fixture");
    auto *panel = window.findChild<QWidget *>(QStringLiteral("funcgraph-call-tree"));
    auto *tree = panel ? panel->findChild<QTreeWidget *>() : nullptr;
    auto *scope = panel ? panel->findChild<QComboBox *>() : nullptr;
    auto *inspect = panel ? panel->findChild<QPushButton *>(QStringLiteral("funcgraph-call-tree-inspect")) : nullptr;
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    auto *title = details ? details->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title")) : nullptr;
    auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    require(tree && scope && inspect && details && title && task && depth, "missing call tree inspection controls");
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    auto *markers = window.traceMarkers();
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(lastRow, DualMarkerState::B);
    showRange(graph, rows[0]->ts - 500000, rows[lastRow]->ts + 500000);
    window.showTraceDetailsTab(panel);
    scope->setCurrentIndex(2);
    waitFor([&] { return tree->topLevelItemCount() > 0; }, "the call tree did not load");
    QTreeWidgetItem *child = nullptr, *unpaired = nullptr;
    for (QTreeWidgetItemIterator item(tree); *item; ++item) {
        if ((*item)->text(0) == QStringLiteral("child") && (*item)->text(2) == QStringLiteral("42") &&
            (*item)->data(0, exitRole).isValid())
            child = *item;
        if ((*item)->text(2) == QStringLiteral("7") && !(*item)->data(0, exitRole).isValid())
            unpaired = *item;
    }
    require(child && unpaired && !task->isVisible(), "expected a complete child, unpaired entry and closed timeline");
    const auto entry = child->data(0, entryRole).toLongLong(), returned = child->data(0, exitRole).toLongLong();
    const auto unpairedEntry = unpaired->data(0, entryRole).toLongLong();
    tree->setCurrentItem(unpaired);
    require(!inspect->isEnabled(), "unpaired entries should not offer slice inspection");
    tree->setCurrentItem(child);
    require(inspect->isEnabled(), "complete child should offer slice inspection");

    const auto wide = window.size();
    require(!tree->isColumnHidden(4), "wide call tree did not show the entry time");
    window.resize(640, wide.height());
    QApplication::processEvents();
    auto *navigate = panel->findChild<QToolButton *>(QStringLiteral("funcgraph-call-tree-navigate"));
    qInfo("Narrow Call Tree: window %d px, Function %d px", window.width(), tree->columnWidth(0));
    require(window.width() <= 700 && navigate && navigate->isVisible() && inspect->isVisible() && scope->isVisible(),
            "narrow Call Tree did not keep its primary controls and consolidate event jumps");
    require(tree->isColumnHidden(4) && tree->columnWidth(0) > tree->viewport()->width() / 2 &&
            tree->currentItem() == findEntry(tree, entry) && scope->currentIndex() == 2,
            "narrow layout crowded the function name or changed the selection or scope");
    require(tree->currentItem()->parent(), "expected a nested child in the compact layout");
    tree->currentItem()->parent()->setExpanded(true);
    tree->scrollToItem(tree->currentItem());
    if (const auto snapshot = qEnvironmentVariable("FG_CALL_TREE_SCREENSHOT"); !snapshot.isEmpty()) {
        QApplication::processEvents();
        require(window.screen()->grabWindow(window.winId()).save(snapshot), "failed to save the compact call tree screenshot");
    }
    const auto cell = tree->visualItemRect(tree->currentItem()).center();
    QHelpEvent hover(QEvent::ToolTip, cell, tree->viewport()->mapToGlobal(cell));
    QApplication::sendEvent(tree->viewport(), &hover);
    require(QToolTip::text().contains(QStringLiteral("child")) && QToolTip::text().contains(QStringLiteral("PID 42")) &&
            QToolTip::text().contains(QStringLiteral("Entry CPU")) && QToolTip::text().contains(QStringLiteral(" s")),
            "compact hover omitted the function name or original entry metadata");
    QToolTip::hideText();
    const auto actions = navigate->menu()->actions();
    require(actions.size() == 2 && actions[0]->text() == QStringLiteral("Go to entry") &&
            actions[1]->text() == QStringLiteral("Go to return"), "compact navigation menu is missing an endpoint");
    tree->setCurrentItem(findEntry(tree, unpairedEntry));
    require(actions[0]->isEnabled() && !actions[1]->isEnabled(), "an incomplete call offered a return in the compact menu");
    tree->setCurrentItem(findEntry(tree, entry));
    require(actions[1]->isEnabled(), "complete call did not offer its return in the compact menu");
    auto *menu = navigate->menu();
    menu->popup(navigate->mapToGlobal(navigate->rect().bottomLeft()));
    menu->setActiveAction(actions[1]);
    QKeyEvent selectReturn(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(menu, &selectReturn);
    require(window.viewPtr()->selectedRow() == returned && markers->markerAPos() == 0 && markers->markerBPos() == lastRow,
            "compact menu did not jump to the exact return or moved A/B");
    window.resize(wide);
    QApplication::processEvents();
    const auto directButtons = panel->findChildren<QPushButton *>();
    const auto directJumpVisible = [&](const QString &text) {
        return std::any_of(directButtons.cbegin(), directButtons.cend(), [&](const auto *button) {
            return button->text() == text && button->isVisible() && button->isEnabled();
        });
    };
    require(!navigate->isVisible() && !tree->isColumnHidden(4) && tree->currentItem() == findEntry(tree, entry) &&
            directJumpVisible(QStringLiteral("Go to entry")) && directJumpVisible(QStringLiteral("Go to return")),
            "wide layout did not restore timestamp and direct actions or lost the selected call");
    qInfo("PASS call tree layout: function width, endpoint menu, tooltip metadata, return navigation, and wide restore");

    const auto start = rows[entry]->ts, end = rows[returned]->ts;
    require(end - start < 4 * histo->bin_size, "fixture must start with a call too small to inspect visually");
    const auto oldSpan = histo->max - histo->min;
    inspect->click();
    waitFor([&] { return details->isVisible() && title->text() == QStringLiteral("child"); }, "tree inspection did not open the call details");
    require(task->isVisible() && task->currentData().toList().value(1).toInt() == 42 && window.viewPtr()->selectedRow() == entry,
            "tree inspection did not select the exact entry and task");
    require(histo->min <= start && histo->max >= end && histo->max - histo->min < oldSpan,
            "tree inspection did not zoom into the tiny call");
    graph->grabFramebuffer();
    const auto plot = graph->taskExtensionRect();
    const auto x = xAt(graph, start + (end - start) / 2);
    bool sliceFound = false;
    for (int y = plot.top(); y <= plot.bottom() && !sliceFound; ++y) {
        const QPoint pointer(x, y);
        QToolTip::hideText();
        QHelpEvent hover(QEvent::ToolTip, pointer, graph->mapToGlobal(pointer));
        QApplication::sendEvent(graph, &hover);
        sliceFound = QToolTip::text().startsWith(QStringLiteral("child\n"));
    }
    QToolTip::hideText();
    require(sliceFound, "the corresponding call did not become an individually inspectable slice");
    const auto low = histo->min, high = histo->max;
    window.showTraceDetailsTab(panel);
    waitFor([&] { return tree->currentItem() && tree->currentItem()->data(0, entryRole).toLongLong() == entry; },
            "the tree did not retain the inspected invocation");
    inspect->click();
    require(details->isVisible() && histo->min == low && histo->max == high,
            "reinspecting a visible call unnecessarily changed the time range");
    depth->setCurrentIndex(depth->findData(1));
    window.showTraceDetailsTab(panel);
    inspect->click();
    require(details->isVisible() && window.viewPtr()->selectedRow() == entry && depth->currentData().toInt() == 1 &&
            window.statusBar()->currentMessage().contains(QStringLiteral("filter hides")) && histo->min == low && histo->max == high,
            "tree inspection unexpectedly changed filters or zoomed into a hidden lane");
    require(markers->markerAPos() == 0 && markers->markerBPos() == lastRow, "tree inspection moved the A/B markers");
    qInfo("PASS call tree inspection: cold timeline, precise slice, retained selection, filters, incomplete entry and A/B");
}

#ifdef KS_HAS_EVENT_MENU_EXTENSION
void inspectFromEvents(KsMainWindow &window, ssize_t row, const QString &actionName, bool supported = true,
                       const QString &label = {})
{
    window.showTraceDetailsTab(window.viewPtr());
    auto *table = window.viewPtr()->eventTable();
    const auto *proxy = qobject_cast<QAbstractProxyModel *>(table->model());
    require(proxy, "expected the Events proxy model");
    const auto index = proxy->mapFromSource(proxy->sourceModel()->index(row, 0));
    require(index.isValid(), "test event is not visible in the proxy");
    table->scrollTo(index, QAbstractItemView::PositionAtCenter);
    const auto point = table->visualRect(index).center();
    require(table->viewport()->rect().contains(point), "test event is outside the Events viewport");
    bool examined = false;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, table, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        require(menu, "native Events context menu did not open");
        auto *action = menu->findChild<QAction *>(actionName);
        require(bool(action) == supported && (!action || label.isEmpty() || action->text() == label),
                "the context action did not match the event type or target task");
        examined = true;
        menu->close();
        if (action)
            action->trigger();
    });
    timer.start(0);
    table->customContextMenuRequested(point);
    require(examined, "test did not exercise the native Events menu");
}

void verifyStackPages(KsMainWindow &window, const QString &trace, bool partial)
{
    const int frames = partial ? 1057 : 1024;
    const int baseDepth = partial ? 17 : 0;
    const int last = frames - 1;
    const auto selectedFrame = QStringLiteral("▸ %1\nchild").arg(baseDepth + last);
    const auto outermostFrame = QStringLiteral("%1\nroot").arg(baseDepth);
    auto *stack = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-stack"));
    auto *overview = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    auto *depth = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-depth"));
    require(stack && overview && depth && window.traceDataStore()->size() == 2 * frames, "expected the deep stack fixture");
    inspectFromEvents(window, last, QStringLiteral("funcgraph-inspect-event"));
    waitFor([&] { return depth->isVisible() && depth->text() == QString::number(baseDepth + last); }, "could not inspect the deepest frame");
    std::vector<double> times;
    for (int attempt = 0; attempt < 8; ++attempt) {
        QElapsedTimer elapsed;
        elapsed.start();
        inspectFromEvents(window, last - 1 + (attempt % 2), QStringLiteral("funcgraph-inspect-event"));
        times.push_back(elapsed.nsecsElapsed() / 1e6);
    }
    std::sort(times.begin(), times.end());
    qInfo("Deep stack selection on Arguments: p50 %.2f ms, hidden document %d characters", times[times.size() / 2], stack->document()->characterCount() - 1);
    require(stack->document()->isEmpty(), "selecting a call formatted the hidden stack");
    auto *page = window.findChild<QWidget *>(QStringLiteral("funcgraph-call-stack-page"));
    auto *older = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-stack-older"));
    auto *newer = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-stack-newer"));
    auto *range = window.findChild<QToolButton *>(QStringLiteral("funcgraph-call-stack-range"));
    auto *context = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-context"));
    auto *back = window.findChild<QToolButton *>(QStringLiteral("funcgraph-call-stack-back"));
    require(page && older && newer && range && context && back, "missing stack paging controls");
    const auto frameRange = [frames](int first, int lastOnPage) {
        return QStringLiteral("Frames %1–%2 of %3").arg(first).arg(lastOnPage).arg(frames);
    };
    const auto selected = [&] { return window.viewPtr()->selectedRow(); };
    overview->setCurrentWidget(context);
    clickTraceLink(context, QStringLiteral("trace-call:%1").arg(last - 1));
    require(selected() == last - 1 && back->isVisible(), "Context did not open the parent without a browsed stack");
    overview->setCurrentWidget(page);
    back->click();
    require(selected() == last && overview->currentWidget() == context, "Back did not restore Context from the parent's stack");
    overview->setCurrentWidget(page);
    require(stack->toPlainText().contains(selectedFrame) && !stack->toPlainText().contains(outermostFrame) &&
            stack->toPlainText().contains(QStringLiteral("earlier frames unavailable")) == partial &&
            range->text() == frameRange(frames - 63, frames) &&
            stack->document()->blockCount() < 160 && older->isEnabled() && !newer->isEnabled(), "wrong first page or recorded frame total");
    auto *jumpMenu = range->menu();
    require(jumpMenu && jumpMenu->actions().size() == 2, "missing stack endpoint jumps");
    auto *toRoot = jumpMenu->actions().front();
    auto *toSelection = jumpMenu->actions().back();
    require(toRoot->isEnabled() && !toSelection->isEnabled(), "wrong jump actions on the selected frame's page");
    older->click();
    const auto previous = stack->toPlainText();
    require(!previous.contains(selectedFrame) && newer->isEnabled() && selected() == last &&
            range->text() == frameRange(frames - 127, frames - 64),
            "paging changed the selected call or retained the wrong frames");
    overview->setCurrentIndex(0);
    overview->setCurrentWidget(page);
    require(stack->toPlainText() == previous, "switching tabs lost the current stack page");
    newer->click();
    require(stack->toPlainText().contains(selectedFrame), "could not page back to the selected frame");
    window.resize(740, 820);
    window.activateWindow();
    QApplication::processEvents();
    for (const auto *control : {static_cast<QWidget *>(range), static_cast<QWidget *>(older), static_cast<QWidget *>(newer)})
        require(control->isVisible() && page->rect().contains(QRect(control->mapTo(page, QPoint()), control->size())),
                "compact stack pager clipped a control");

    auto *markers = window.traceMarkers();
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(2 * frames - 1, DualMarkerState::B);
    const auto eventRow = selected();
    const auto *histo = window.graphPtr()->glPtr()->model()->histo();
    const auto low = histo->min, high = histo->max;
    const auto jump = [&](QAction *action, bool keyboard) {
        require(action->isEnabled(), "requested jump target was disabled");
        QSignalSpy renders(stack->document(), &QTextDocument::contentsChanged);
        bool opened = false;
        QTimer clickAction;
        clickAction.setSingleShot(true);
        QObject::connect(&clickAction, &QTimer::timeout, jumpMenu, [&] {
            opened = jumpMenu->isVisible();
            if (opened && keyboard) {
                jumpMenu->setActiveAction(action);
                QTest::keyClick(jumpMenu, Qt::Key_Return);
            } else if (opened) {
                QTest::mouseClick(jumpMenu, Qt::LeftButton, Qt::NoModifier, jumpMenu->actionGeometry(action).center());
            }
            jumpMenu->hide();
        });
        clickAction.start(0);
        if (keyboard) {
            range->setFocus(Qt::OtherFocusReason);
            require(range->hasFocus(), "stack range menu could not be focused");
            QTest::keyClick(range, Qt::Key_Space);
        } else {
            QTest::mouseClick(range, Qt::LeftButton);
        }
        if (!opened || renders.size() != 1 || selected() != eventRow || histo->min != low || histo->max != high ||
            markers->markerAPos() != 0 || markers->markerBPos() != 2 * frames - 1) {
            qCritical() << "stack jump" << action->text() << "keyboard" << keyboard << "menu" << opened << "renders" << renders.size()
                        << "event" << selected() << "window" << histo->min << histo->max << "expected" << low << high
                        << "markers" << markers->markerAPos() << markers->markerBPos() << "frames" << range->text();
            require(false, "stack jump failed, rendered extra pages, or moved Events, viewport or markers");
        }
    };
    jump(toRoot, false);
    require(!older->isEnabled() && stack->toPlainText().contains(outermostFrame) &&
            range->text() == frameRange(1, (frames - 1) % 64 + 1) && !toRoot->isEnabled() && toSelection->isEnabled(),
            "wrong outermost frame or final page");
    const auto outerPage = stack->toPlainText();
    jump(toSelection, true);
    require(stack->toPlainText().contains(selectedFrame) && range->text() == frameRange(frames - 63, frames),
            "keyboard stack jump did not return to the selected frame");
    jump(toRoot, false);
    require(stack->toPlainText() == outerPage, "returning to the outermost page changed the frames");
    auto *scroll = stack->verticalScrollBar();
    scroll->setValue(scroll->maximum() / 2);
    constexpr ssize_t ancestor = 24;
    const int position = clickTraceLink(stack, QStringLiteral("trace-call:%1").arg(ancestor));
    require(selected() == ancestor && back->isVisible() && position > 0, "paging did not retain exact ancestor navigation");
    overview->setCurrentIndex(0);
    window.activateWindow();
    QApplication::processEvents();
    back->setFocus(Qt::OtherFocusReason);
    require(back->hasFocus(), "could not focus the stack Back button");
    QTest::keyClick(back, Qt::Key_Space);
    require(selected() == last, "Back did not restore the inspected call");
    require(overview->currentWidget() == page && stack->toPlainText() == outerPage, "Back did not restore the older stack page");
    require(scroll->value() == position, "Back did not restore the stack scroll position");
    require(stack->hasFocus(), "Back did not restore the stack's keyboard focus");
    newer->click();
    require(stack->toPlainText() != outerPage && older->isEnabled(), "restored stack page did not support paging");
    window.loadDataFile(trace);
    require(stack->document()->isEmpty(), "trace reload retained stale frames");
    qInfo("PASS deep stack: %d frames (base depth %d), compact mouse/keyboard endpoint jumps, page/scroll/focus return and reload", frames, baseDepth);
}

void verifyStackTaskRevisit(KsMainWindow &window)
{
    constexpr ssize_t frameRow = 1023;
    const auto *data = window.traceDataStore();
    require(data->size() == 2056 && data->rows()[frameRow]->pid == 42, "expected a deep stack with four peer tasks");
    const int stream = data->rows()[frameRow]->stream_id;
    auto *graph = window.graphPtr()->glPtr();
    auto *tasks = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *details = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
    auto *toggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
    auto *stack = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-stack"));
    auto *overview = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    auto *page = window.findChild<QWidget *>(QStringLiteral("funcgraph-call-stack-page"));
    auto *older = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-stack-older"));
    auto *newer = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-stack-newer"));
    auto *range = window.findChild<QToolButton *>(QStringLiteral("funcgraph-call-stack-range"));
    require(tasks && details && toggle && stack && overview && page && older && newer && range, "missing stack revisit controls");

    inspectFromEvents(window, frameRow, QStringLiteral("funcgraph-inspect-event"));
    waitFor([&] { return overview->isVisible(); }, "could not inspect the deepest frame");
    const int selectionTab = details->currentIndex();
    overview->setCurrentWidget(page);
    for (int step = 0; step < 3; ++step) {
        require(older->isEnabled(), "the deep stack did not have enough pages");
        older->click();
    }
    const auto expectedRange = range->text();
    const auto expectedFrames = stack->toPlainText();
    require(expectedRange == QStringLiteral("Frames 769–832 of 1024"), "wrong initial reading page");
    auto *scroll = stack->verticalScrollBar();
    waitFor([&] { return scroll->maximum() > 2; }, "deep stack page could not scroll");
    const int position = scroll->maximum() / 3;
    scroll->setValue(position);
    details->setCurrentIndex(0);
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    const auto eventRow = window.viewPtr()->selectedRow();
    const auto *histo = graph->model()->histo();
    const auto low = histo->min, high = histo->max;
    const auto ready = [&] { return graph->taskExtensionHeight() > 0; };
    const auto switchTask = [&](int pid, bool cached, bool expanded) {
        const int index = tasks->findData(QVariantList{stream, pid});
        require(index >= 0 && index != tasks->currentIndex(), "missing another task in the selector");
        tasks->setCurrentIndex(index);
        require(ready() == cached, "stack revisit did not use the expected cached or fresh index");
        waitFor(ready, "stack revisit task index did not become ready");
        require(details->currentIndex() == 0 && window.viewPtr()->isVisible() == expanded && stack->document()->isEmpty() &&
                window.viewPtr()->selectedRow() == eventRow && histo->min == low && histo->max == high &&
                window.traceMarkers()->markerAPos() == 0 && window.traceMarkers()->markerBPos() == data->size() - 1,
                "task switch changed Events, details visibility, the time range or markers, or rendered a hidden stack");
    };
    const auto showReadingPosition = [&] {
        details->setCurrentIndex(selectionTab);
        waitFor([&] { return stack->isVisible() && range->text() == expectedRange; }, "task did not reopen the same stack page");
        require(stack->toPlainText() == expectedFrames && scroll->value() == position && older->isEnabled() && newer->isEnabled(),
                "task lost the reading position or paging controls");
    };

    switchTask(51, false, true);
    switchTask(42, true, true);
    showReadingPosition();
    details->setCurrentIndex(0);
    toggle->click();
    require(!window.viewPtr()->isVisible(), "could not collapse details before switching tasks");
    switchTask(51, true, false);
    switchTask(42, true, false);
    switchTask(51, true, false);
    for (int pid : {52, 53, 54})
        switchTask(pid, false, false);
    switchTask(42, false, false);
    toggle->click();
    showReadingPosition();
    newer->click();
    require(range->text() == QStringLiteral("Frames 833–896 of 1024"), "could not page toward the selected frame after reindexing");
    older->click();
    require(stack->toPlainText() == expectedFrames, "could not page back to the restored frames");
    qInfo("PASS deep stack task revisit: exact page and scroll after cache hit, deferred visits and eviction; Events, time and markers unchanged");
}

void verifySelectionHeader(KsMainWindow &window)
{
    auto *header = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details-header"));
    auto *title = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    auto *preset = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-preset"));
    auto *locate = window.findChild<QToolButton *>(QStringLiteral("funcgraph-selection-locate"));
    auto *original = window.findChild<QToolButton *>(QStringLiteral("funcgraph-selection-events"));
    auto *summary = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details-summary"));
    require(header && title && preset && locate && original && summary, "missing Selection Details header controls");
    inspectFromEvents(window, 1, QStringLiteral("funcgraph-inspect-event"));
    const auto symbol = QStringLiteral("child_with_a_long_kernel_symbol_and_suffix");
    waitFor([&] { return header->isVisible() && title->text() == symbol; }, "long-symbol fixture did not open function details");
    const auto rectInHeader = [header](const QWidget *widget) {
        return QRect(widget->mapTo(header, QPoint()), widget->size());
    };
    const auto fits = [title] {
        return title->contentsRect().width() >= title->fontMetrics().horizontalAdvance(title->text());
    };
    const auto oneRow = [&] { return rectInHeader(title).intersects(QRect(0, rectInHeader(preset).top(), header->width(), preset->height())); };
    waitFor([&] { return fits() && oneRow(); }, "wide header unnecessarily wrapped a function name that fits");
    window.activateWindow();
    preset->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return preset->hasFocus(); }, "preset picker could not receive focus");
    const auto wide = window.size();
    window.resize(640, wide.height());
    waitFor([&] { return window.width() <= 650 && title->text() == symbol && fits() && !oneRow(); },
            "narrow Selection Details header clipped the long function name instead of wrapping actions");
    require(preset->hasFocus() && summary->isVisible() && window.viewPtr()->selectedRow() == 1,
            "wrapping header actions lost focus, summary or the exact event");
    waitFor([&] {
        for (auto *control : {static_cast<QWidget *>(title), static_cast<QWidget *>(preset),
                              static_cast<QWidget *>(locate), static_cast<QWidget *>(original)}) {
            const auto rect = rectInHeader(control);
            if (!control->isVisible() || !header->rect().contains(rect) || rect.height() < control->minimumSizeHint().height())
                return false;
        }
        return true;
    }, "wrapping the header clipped the title or an action vertically");
    const auto screenshot = qEnvironmentVariable("FG_SELECTION_HEADER_SCREENSHOT");
    if (!screenshot.isEmpty())
        require(window.screen()->grabWindow(window.winId()).save(screenshot), "could not save Selection Details screenshot");
    window.resize(wide);
    waitFor([&] { return oneRow() && fits(); }, "wide header did not restore the inline controls");
    window.resize(640, wide.height());
    inspectFromEvents(window, 0, QStringLiteral("funcgraph-inspect-event"));
    waitFor([&] { return title->text() == QStringLiteral("root") && oneRow() && fits(); },
            "selecting a short name at the same width did not recover the extra body space");
    auto *splitter = qobject_cast<QSplitter *>(window.graphPtr()->parentWidget());
    auto *elapsed = summary->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-elapsed"));
    auto *returned = summary->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-return"));
    auto *cpu = summary->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-cpu"));
    auto *depth = summary->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-depth"));
    auto *task = summary->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-task"));
    require(splitter && elapsed && returned && cpu && depth && task, "missing call summary controls");
    splitter->setSizes({splitter->height() - 460, 460});
    window.resize(500, wide.height());
    const auto inSummary = [summary](const QWidget *widget) {
        return QRect(widget->mapTo(summary, QPoint()), widget->size());
    };
    waitFor([&] {
        if (window.width() > 520 || inSummary(cpu->parentWidget()).top() <= inSummary(returned->parentWidget()).bottom())
            return false;
        for (const auto *value : {elapsed, returned, cpu, depth, task}) {
            for (auto *label : value->parentWidget()->findChildren<QLabel *>(QString(), Qt::FindDirectChildrenOnly)) {
                const int textWidth = label->fontMetrics().horizontalAdvance(label->text());
                if (!label->isVisible() || !summary->rect().contains(inSummary(label)) || label->contentsRect().width() < textWidth)
                    return false;
            }
        }
        return true;
    }, "narrow summary did not wrap timing and context or clipped a metric");
    require(window.viewPtr()->selectedRow() == 0, "wrapping the summary changed the inspected call");
    auto *overview = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    auto *source = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-source"));
    require(overview && source, "missing function details tabs");
    auto *bar = overview->tabBar();
    const int sourceIndex = overview->indexOf(source->parentWidget());
    require(sourceIndex >= 0 && bar->isVisible(), "Source did not join the narrow overview tabs");
    waitFor([&] {
        for (int index = 0; index < bar->count(); ++index) {
            const auto tab = bar->tabRect(index);
            if (!bar->rect().contains(tab) || bar->childAt(tab.center()) || bar->tabAt(tab.center()) != index)
                return false;
        }
        return bar->tabText(sourceIndex) == QStringLiteral("Source");
    }, "narrow details required scrolling the tabs to reach Source");
    if (bar->tabText(0) != QStringLiteral("Arguments")) {
        require(bar->tabToolTip(0) == QStringLiteral("Arguments"), "the compact Arguments label lost its full name");
#ifndef QT_NO_ACCESSIBILITY
        require(bar->accessibleTabName(0) == QStringLiteral("Arguments"), "the compact label lost its accessible name");
#endif
    }
    if (!screenshot.isEmpty())
        require(window.screen()->grabWindow(window.winId()).save(screenshot + QStringLiteral(".narrow.png")),
                "could not save the narrow summary screenshot");
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, bar->tabRect(sourceIndex).center());
    require(source->isVisible() && window.viewPtr()->selectedRow() == 0, "visible Source tab did not open the inspected call's source");
    source->setFocus(Qt::OtherFocusReason);
    require(source->hasFocus(), "could not focus the narrow Source pane");
    window.resize(wide);
    waitFor([&] { return inSummary(cpu->parentWidget()).top() == inSummary(returned->parentWidget()).top(); },
            "widening did not return summary metrics to one row");
    require(overview->indexOf(source->parentWidget()) < 0 && overview->tabText(0) == QStringLiteral("Arguments") &&
            source->isVisible() && source->hasFocus(), "widening did not restore full tab labels and keep Source focused");
    qInfo("PASS Selection Details header: long name visible at 640 px, controls and focus kept, short name stays inline");
    qInfo("PASS Selection Details summary: compact timing/context rows with all labels and values visible");
    qInfo("PASS Selection Details tabs: reach Source without scrolling and preserve focus after widening");
}

void verifyEventFollow(KsMainWindow &window)
{
    auto *view = window.viewPtr();
    auto *table = view->eventTable();
    auto *model = window.graphPtr()->glPtr()->model();
    const auto *histo = model->histo();
    const auto *data = window.traceDataStore();
    const int last = data->size() - 1;
    auto *markers = window.traceMarkers();
    window.showTraceDetailsTab(view);
    auto *bar = view->findChild<QWidget *>(QStringLiteral("trace-events-search"));
    require(bar && last > 3, "expected Events controls and a trace with several rows");
    auto *follow = bar->findChild<QCheckBox *>();
    auto *search = bar->findChild<QLineEdit *>();
    auto *count = bar->findChild<QLabel *>(QStringLiteral("trace-event-search-count"));
    const auto columns = eventSearchCombos(bar);
    require(follow && search && count && columns.size() == 2, "missing Events search controls");
    const auto range = [&] { return std::make_pair(histo->min, histo->max); };
    const auto markerRows = [&] { return std::make_pair(markers->markerAPos(), markers->markerBPos()); };
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(last, DualMarkerState::B);
    const auto fixedMarkers = markerRows();
    follow->setChecked(false);
    window.revealTraceRow(0);
    const auto beforeBrowse = range();
    columns.front()->setCurrentText(QStringLiteral("Event"));
    search->setText(QStringLiteral("funcgraph_entry"));
    QMetaObject::invokeMethod(search, "returnPressed");
    int matches = 0;
    for (int row = 0; row <= last; ++row)
        matches += data->rows()[row]->event_id == data->rows()[0]->event_id;
    require(matches > 1, "the follow test needs multiple entry events");
    waitFor([&] { return count->text() == QStringLiteral("1 / %1").arg(matches); }, "initial search rank is wrong");

    window.activateWindow();
    table->setFocus(Qt::MouseFocusReason);
    waitFor([&] { return table->hasFocus(); }, "the Events table did not receive focus");
    const auto navigate = [&](int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QKeyEvent press(QEvent::KeyPress, key, modifiers);
        QApplication::sendEvent(table, &press);
        QKeyEvent release(QEvent::KeyRelease, key, modifiers);
        QApplication::sendEvent(table, &release);
        require(table->hasFocus(), "row navigation took focus away from Events");
    };
    navigate(Qt::Key_Down);
    require(view->selectedRow() == 1 && markerRows() == fixedMarkers && range() == beforeBrowse,
            "a keyboard selection bypassed Follow in timeline");
    const auto nextRank = data->rows()[1]->event_id == data->rows()[0]->event_id
        ? QStringLiteral("2 / %1").arg(matches) : QStringLiteral("%1 found").arg(matches);
    require(count->text() == nextRank, "keyboard navigation left the old match rank in place");
    navigate(Qt::Key_End, Qt::ControlModifier);
    require(view->selectedRow() == last && markerRows() == fixedMarkers && range() == beforeBrowse,
            "Ctrl+End should browse to the last event without moving the timeline or markers");

    navigate(Qt::Key_Home, Qt::ControlModifier);
    model->zoomIn(0.93, 0);
    require(histo->max < data->rows()[last]->ts, "fixture failed to put the target outside the viewport");
    const auto zoomed = histo->bin_size;
    inspectFromEvents(window, last, QStringLiteral("trace-event-show-in-timeline"), true, QStringLiteral("Show in timeline"));
    require(view->selectedRow() == last && histo->min <= data->rows()[last]->ts && histo->max >= data->rows()[last]->ts &&
            histo->bin_size == zoomed && markerRows() == fixedMarkers && !follow->isChecked(),
            "an explicit timeline reveal changed zoom, markers, or automatic following");

    follow->setChecked(true);
    keyPress(Qt::Key_0);
    navigate(Qt::Key_Home, Qt::ControlModifier);
    require(view->selectedRow() == 0 && markers->activeMarker()._pos == 0,
            "Ctrl+Home did not follow the exact first row when automatic following was enabled");
    QObject observer;
    int resets = 0;
    QObject::connect(model, &QAbstractItemModel::modelReset, &observer, [&] { ++resets; });
    require(data->rows()[1]->ts > histo->min && data->rows()[1]->ts < histo->max,
            "the next test event must already be inside the timeline viewport");
    navigate(Qt::Key_Down);
    require(view->selectedRow() == 1 && markers->activeMarker()._pos == 1 && markers->markerAPos() == 0 && resets == 0,
            "following an already visible event lost the marker or rebuilt the time model");
    qInfo("PASS Events follow: keyboard and search ranks, marker-free reveal, zero redundant time-model resets");
}

void verifyEventCopy(KsMainWindow &window)
{
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    auto *view = window.viewPtr();
    auto *table = view->eventTable();
    const auto *proxy = qobject_cast<QAbstractProxyModel *>(table->model());
    require(proxy && data->size() >= 4, "event copy test needs a trace with several rows");
    const auto *histo = window.graphPtr()->glPtr()->model()->histo();
    auto *markers = window.traceMarkers();
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    const auto originalMarkers = std::make_pair(markers->markerAPos(), markers->markerBPos());
    data->applyNegEventFilter(data->rows()[0]->stream_id, {data->rows()[0]->event_id});
    require(proxy->rowCount() > 1, "filter must leave several visible rows");
    window.showTraceDetailsTab(view);
    const int infoColumn = proxy->columnCount() - 1;
    const auto info = proxy->index(0, infoColumn);
    const int row = proxy->mapToSource(info).row();
    const auto expectedInfo = info.data().toString();
    require(row > 0 && !expectedInfo.isEmpty() && expectedInfo != proxy->sourceModel()->index(0, infoColumn).data().toString(),
            "the fixture must distinguish the filtered row's Info from the source row at the same index");
    window.revealTraceRow(row);
    const auto range = std::make_pair(histo->min, histo->max);
    table->edit(info);
    auto *editor = table->findChild<QTextEdit *>();
    require(editor && editor->isReadOnly() && editor->toPlainText() == expectedInfo,
            "opening Info after filtering read the wrong source event");
    window.activateWindow();
    editor->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return editor->hasFocus(); }, "the Info editor could not receive focus");
    const auto copy = [](QWidget *target) {
        QKeyEvent key(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier, QStringLiteral("c"));
        QApplication::sendEvent(target, &key);
        return QApplication::clipboard()->text();
    };
    auto *clipboard = QApplication::clipboard();
    clipboard->setText(QStringLiteral("sentinel"));
    editor->selectAll();
    require(copy(editor) == expectedInfo, "the event shortcut stole a cell copy");
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(editor, &escape);
    table->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return table->hasFocus() && view->selectedRow() == row; }, "the selected event could not receive focus");
    const auto checkCopy = [&](const QString &copied, int originalRow, const QString &fullInfo) {
        require(copied.startsWith(QStringLiteral("Event #%1\n").arg(originalRow)) &&
                copied.contains(QStringLiteral("Timestamp: %1 ns\n").arg(data->rows()[originalRow]->ts)) &&
                copied.contains(QStringLiteral("Stream: %1\n").arg(data->rows()[originalRow]->stream_id)) &&
                copied.contains(QStringLiteral("Info: %1").arg(fullInfo)), "copied text lost event identity or full fields");
    };
    checkCopy(copy(table), row, expectedInfo);
    auto *searchBar = view->findChild<QWidget *>(QStringLiteral("trace-events-search"));
    require(searchBar, "missing Events search bar");
    auto *search = searchBar->findChild<QLineEdit *>();
    require(search, "missing Events search field");
    search->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return search->hasFocus(); }, "the Events search field could not receive focus");
    const auto query = QStringLiteral("funcgraph_exit");
    search->setText(query);
    search->selectAll();
    require(copy(search) == query, "the event shortcut stole a search query copy");
    const auto other = proxy->index(proxy->rowCount() - 1, infoColumn);
    const int otherRow = proxy->mapToSource(other).row();
    const auto otherInfo = other.data().toString();
    inspectFromEvents(window, otherRow, QStringLiteral("trace-event-copy"), true, QStringLiteral("Copy event"));
    checkCopy(clipboard->text(), otherRow, otherInfo);
    require(view->selectedRow() == row && std::make_pair(histo->min, histo->max) == range &&
            std::make_pair(markers->markerAPos(), markers->markerBPos()) == originalMarkers &&
            !(data->rows()[0]->visible & KS_TEXT_VIEW_FILTER_MASK), "copying an event changed selection, zoom, A/B or filtering");
    qInfo("PASS Events copy: filtered source mapping, full fields, and unchanged timeline state");
}

void verifyEventInspection(KsMainWindow &window, const QString &trace)
{
    auto *tabs = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
    auto *tasks = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *title = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    require(tabs && tasks && title && depth, "event inspection controls are missing");
    const auto *data = window.traceDataStore();
    ssize_t incomplete = -1, childEntry = -1, childExit = -1, otherExit = -1, schedRow = -1;
    for (ssize_t row = 0; row < data->size(); ++row) {
        const auto *entry = data->rows()[row];
        char *rawName = kshark_get_event_name(entry);
        const auto event = QString::fromLocal8Bit(rawName);
        std::free(rawName);
        if (entry->pid == 7 && incomplete < 0 && event.endsWith(QStringLiteral("fgraph_retaddr_entry")))
            incomplete = row;
        if (entry->pid == 7 && event.endsWith(QStringLiteral("funcgraph_exit")))
            otherExit = row;
        if (entry->pid == 42 && event.endsWith(QStringLiteral("fgraph_retaddr_entry")))
            childEntry = row;
        if (entry->pid == 42 && childExit < 0 && event.endsWith(QStringLiteral("funcgraph_exit")))
            childExit = row;
        if (event.endsWith(QStringLiteral("sched_switch")))
            schedRow = row;
    }
    require(incomplete >= 0 && childEntry >= 0 && childExit >= 0 && otherExit >= 0 && schedRow >= 0,
            "event inspection fixture is missing paired and unpaired records");
    window.markEntry(childEntry, DualMarkerState::A);
    window.markEntry(childExit, DualMarkerState::B);
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    const auto exitTime = data->rows()[otherExit]->ts;
    const auto firstTime = data->rows()[0]->ts;
    auto *view = window.viewPtr();
    auto *back = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    auto *searchBar = view->findChild<QWidget *>(QStringLiteral("trace-events-search"));
    require(back && searchBar, "missing Events navigation controls");
    auto *search = searchBar->findChild<QLineEdit *>();
    require(search, "missing Events search field");
    search->setText(QStringLiteral("boundary"));
    showRange(graph, firstTime, firstTime + 1000 * histo->n_bins);
    const auto overviewSpan = histo->max - histo->min;
    auto openMenu = [&](ssize_t row, bool supported) {
        inspectFromEvents(window, row, QStringLiteral("funcgraph-inspect-event"), supported);
    };
    const auto selected = [&] { return window.viewPtr()->selectedRow(); };
    openMenu(schedRow, false);
#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
    auto *inspect = searchBar->findChild<QToolButton *>(QStringLiteral("funcgraph-inspect-selected-event"));
    auto *eventType = searchBar->findChild<QComboBox *>(QStringLiteral("trace-events-type"));
    require(inspect && eventType, "missing Events toolbar inspection or filter");
    window.resize(650, window.height());
    QApplication::processEvents();
    require(inspect->isVisible() && searchBar->rect().contains(QRect(inspect->mapTo(searchBar, QPoint()), inspect->size())),
            "the narrow Events toolbar clipped Inspect");
    view->clearSelection();
    require(!inspect->isEnabled(), "Inspect is enabled without a selected event");
    char *exitName = kshark_get_event_name(data->rows()[otherExit]);
    const auto exitFilter = eventType->findData(QString::fromUtf8(exitName));
    std::free(exitName);
    require(exitFilter > 0, "missing event type filter for returns");
    eventType->setCurrentIndex(exitFilter);
    view->revealRow(schedRow);
    require(selected() < 0 && !inspect->isEnabled(), "Inspect is enabled for a filtered-out selection");
    view->revealRow(otherExit);
    require(selected() == otherExit && inspect->isEnabled(), "Inspect did not bind the selected visible return");
    auto *table = view->eventTable();
    int searchSubmissions = 0;
    const auto searchConnection = QObject::connect(search, &QLineEdit::returnPressed, search, [&] { ++searchSubmissions; });
    window.activateWindow();
    search->setFocus();
    waitFor([&] { return search->hasFocus(); }, "could not focus the Events search field");
    QTest::keyClick(search, Qt::Key_Return);
    require(searchSubmissions == 1 && tabs->currentIndex() == 0 && search->hasFocus(),
            "Inspect took Enter away from the Events search field");
    QObject::disconnect(searchConnection);
    view->revealRow(otherExit);
    table->setFocus();
    require(table->hasFocus(), "could not focus Events for Enter inspection");
    QTest::keyClick(table, Qt::Key_Return);
#else
    openMenu(otherExit, true);
#endif
    waitFor([&] { return tabs->currentIndex() == 2 && title->text() == QStringLiteral("boundary"); },
            "opening a return event did not load the matching task and call");
    require(selected() == otherExit && tasks->currentData().toList().value(1).toInt() == 7,
            "inspection did not preserve the exact return record or select its task");
    require(histo->min < exitTime && histo->max >= exitTime && histo->max - histo->min < overviewSpan,
            "return inspection left its slice too small to see");
    const auto visibleRange = std::make_pair(histo->min, histo->max);
    require(back->isVisible() && back->text() == QStringLiteral("Back to Events"),
            "cold call inspection did not offer a return to its original event");
    view->revealRow(childEntry);
    window.activateWindow();
#if defined(KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN) && defined(KS_HAS_EVENT_TOOLBAR_EXTENSION)
    auto *focused = QApplication::focusWidget();
    require(qobject_cast<QTextBrowser *>(focused) && focused->isVisible() && !view->isAncestorOf(focused),
            "Enter inspection did not move focus to the call details");
    QTest::keyClick(focused, Qt::Key_Left, Qt::AltModifier);
#else
    back->click();
#endif
    waitFor([&] { return view->isVisible() && view->eventTable()->hasFocus(); },
            "returning to Events did not restore keyboard navigation");
    require(selected() == otherExit && back->isHidden() && search->text() == QStringLiteral("boundary") &&
            visibleRange == std::make_pair(histo->min, histo->max), "returning to Events lost the launch row, search, or viewport");
#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
    require(eventType->currentIndex() == exitFilter, "Inspect or Back to Events reset the event-type filter");
#ifdef KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN
    QTest::keyClick(table, Qt::Key_Left, Qt::AltModifier);
    require(view->isVisible() && table->hasFocus() && selected() == otherExit && back->isHidden() &&
            visibleRange == std::make_pair(histo->min, histo->max), "Alt+Left reused a consumed return target");
#endif
    eventType->setCurrentIndex(0);
#endif
    openMenu(otherExit, true);
    require(visibleRange == std::make_pair(histo->min, histo->max), "reinspecting a visible call moved its viewport");
#if defined(KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN) && defined(KS_HAS_EVENT_TOOLBAR_EXTENSION)
    auto *callDetails = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    auto *source = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-source"));
    auto *sourceTabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-source-tabs"));
    auto *overviewTabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    require(callDetails && source && sourceTabs && overviewTabs, "missing source reading controls for Events inspection");
    const auto inspectSize = window.size();
    for (const int width : {1440, 840}) {
        window.showTraceDetailsTab(callDetails);
        window.resize(width, inspectSize.height());
        QApplication::processEvents();
        auto *sourcePage = source->parentWidget();
        auto *readingTabs = sourceTabs->isVisible() ? sourceTabs : overviewTabs;
        require(readingTabs->indexOf(sourcePage) >= 0, "the source page did not follow the layout");
        readingTabs->setCurrentWidget(sourcePage);
        source->setFocus(Qt::OtherFocusReason);
        require(source->isVisible() && source->hasFocus(), "could not start reading Source");
        window.showTraceDetailsTab(view);
        view->revealRow(otherExit);
        table->setFocus(Qt::OtherFocusReason);
        const auto range = std::make_pair(histo->min, histo->max);
        QTest::keyClick(table, Qt::Key_Return);
        require(source->isVisible() && source->hasFocus() && selected() == otherExit,
                "Events Enter did not focus the remembered Source page");
        QTest::keyClick(source, Qt::Key_Left, Qt::AltModifier);
        require(view->isVisible() && table->hasFocus() && selected() == otherExit &&
                range == std::make_pair(histo->min, histo->max), "Source round trip changed Events focus, row, or viewport");
    }
    window.resize(inspectSize);
    QApplication::processEvents();
    qInfo("PASS Events Source focus: remembered pane, exact row and return in wide and compact layouts");
#endif
    openMenu(incomplete, true);
    require(tabs->currentIndex() == 0 && window.statusBar()->currentMessage().contains(QStringLiteral("no complete recorded call")),
            "an incomplete event was silently associated with a different call");
    openMenu(childEntry, true);
    waitFor([&] { return tabs->currentIndex() == 2 && title->text() == QStringLiteral("child"); },
            "inspection did not switch tasks and resolve an entry event");
    require(selected() == childEntry && tasks->currentData().toList().value(1).toInt() == 42,
            "entry inspection selected the wrong source row or task");
    depth->setCurrentIndex(depth->findData(1));
    showRange(graph, firstTime, firstTime + 1000 * histo->n_bins);
    const auto filteredRange = std::make_pair(histo->min, histo->max);
    openMenu(childExit, true);
    require(tabs->currentIndex() == 2 && selected() == childExit && title->text() == QStringLiteral("child") &&
            depth->currentData().toInt() == 1 && window.statusBar()->currentMessage().contains(QStringLiteral("filter hides")),
            "a hidden return event was not inspected exactly while preserving the depth filter");
    require(filteredRange == std::make_pair(histo->min, histo->max), "inspection zoomed to a filtered-out call");
    openMenu(incomplete, true);
    require(tabs->currentIndex() == 0 && title->text() == QStringLiteral("Selection details") &&
            back->isHidden() && window.statusBar()->currentMessage().contains(QStringLiteral("no complete recorded call")),
            "a saved inspection masked a new incomplete event in a cached task");
    require(window.traceMarkers()->markerAPos() == childEntry && window.traceMarkers()->markerBPos() == childExit,
            "Events inspection moved A/B markers");
    auto *returnView = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-return-view"));
    require(returnView, "missing Timeline return action");
    showRange(graph, firstTime, firstTime + 1000 * histo->n_bins);
    const auto beforeInspect = std::make_pair(histo->min, histo->max);
    openMenu(otherExit, true);
    waitFor([&] { return back->isVisible() && back->text() == QStringLiteral("Back to Events") && returnView->isVisible(); },
            "Inspect did not offer separate returns to the original event and viewport");
    require(beforeInspect != std::make_pair(histo->min, histo->max), "Inspect did not zoom in from the overview");
    returnView->trigger();
    require(beforeInspect == std::make_pair(histo->min, histo->max) && !returnView->isVisible() &&
            tabs->currentIndex() == 2 && title->text() == QStringLiteral("boundary") && selected() == otherExit && back->isVisible() &&
            window.traceMarkers()->markerAPos() == childEntry && window.traceMarkers()->markerBPos() == childExit,
            "Back to view discarded inspection details, the exact record, or markers");
    openMenu(otherExit, true);
    waitFor([&] { return back->isVisible() && returnView->isVisible(); }, "could not save a new return point before reload");
    window.loadDataFile(trace);
    require(back->isHidden() && !returnView->isVisible(), "reloading a trace kept a stale return point");
#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
    window.showTraceDetailsTab(view);
    view->clearSelection();
    require(!inspect->isEnabled(), "reloading let Inspect reuse a stale event selection");
    view->revealRow(childEntry);
    require(inspect->isEnabled(), "Inspect did not reclassify events after trace reload");
#endif
    qInfo("PASS Events inspection: cold start, return to Events, exact entry and return, task switch, filters and reload");
}

void verifyWaitInspection(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    require(data->size() == 4, "expected the scheduling-only fixture with a blocked reason");
    constexpr ssize_t out = 0, reason = 1, wake = 2, in = 3;
    auto *badge = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-badge"));
    auto *wait = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-wait-details-text"));
    auto *events = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-wait-details-events"));
    auto *tasks = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    require(badge && wait && events && tasks, "expected wait inspection controls");
    const auto selected = [&] { return window.viewPtr()->selectedRow(); };
    const auto selectedPid = [&] { return tasks->currentData().toList().value(1).toInt(); };
    auto *markers = window.traceMarkers();
    window.markEntry(out, DualMarkerState::A);
    window.markEntry(in, DualMarkerState::B);
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    const auto wakeTime = data->rows()[wake]->ts, inTime = data->rows()[in]->ts;
    const auto outTime = data->rows()[out]->ts;
    showRange(graph, outTime, outTime + histo->n_bins);
    require(histo->max < wakeTime, "fixture did not put the wake-up off-screen");
#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
    auto *view = window.viewPtr();
    window.showTraceDetailsTab(view);
    auto *inspect = view->findChild<QToolButton *>(QStringLiteral("funcgraph-inspect-selected-event"));
    view->revealRow(wake);
    require(inspect && inspect->isVisible() && inspect->isEnabled(), "wake-up event is not supported by toolbar Inspect");
    auto *table = view->eventTable();
    window.activateWindow();
    table->setFocus();
    waitFor([&] { return table->hasFocus(); }, "could not focus Events for keypad Enter inspection");
    QTest::keyClick(table, Qt::Key_Enter, Qt::KeypadModifier);
#else
    inspectFromEvents(window, wake, QStringLiteral("funcgraph-inspect-wait"), true, QStringLiteral("Inspect wait in FuncGraph"));
#endif
    waitFor([&] { return wait->isVisible() && badge->text() == QStringLiteral("Woken · runnable"); },
            "cold wake-up inspection did not open the matched wait");
    require(selected() == wake && selectedPid() == 42, "wake-up inspection followed the waker instead of the target");
    require(histo->min <= wakeTime && histo->max >= inTime, "wake inspection left its phase outside the horizontal viewport");
    const auto visibleRange = std::make_pair(histo->min, histo->max);
    auto *back = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    require(back && back->isVisible() && back->text() == QStringLiteral("Back to Events"),
            "wake-up inspection did not offer a return to Events");
    auto *store = const_cast<KsDataStore *>(data);
    store->applyNegEventFilter(data->rows()[wake]->stream_id, {data->rows()[wake]->event_id});
#if defined(KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN) && defined(KS_HAS_EVENT_TOOLBAR_EXTENSION)
    require(wait->hasFocus(), "keypad Enter did not focus the wait details");
    QTest::keyClick(wait, Qt::Key_Left, Qt::AltModifier);
#else
    back->click();
#endif
#ifndef KS_HAS_EVENT_TOOLBAR_EXTENSION
    auto *view = window.viewPtr();
#endif
    auto *preview = view->findChild<QWidget *>(QStringLiteral("trace-filtered-event"));
    auto *previewTitle = view->findChild<QLabel *>(QStringLiteral("trace-filtered-event-title"));
    require(view->isVisible() && back->isHidden() && preview && preview->isVisible() && previewTitle &&
            previewTitle->text().contains(QStringLiteral("#%1").arg(wake)) && selected() < 0 &&
            !(data->rows()[wake]->visible & KS_TEXT_VIEW_FILTER_MASK) &&
            visibleRange == std::make_pair(histo->min, histo->max),
            "returning to a hidden wake-up lost the exact preview or changed filters or time range");
    store->clearAllFilters();
    require(preview->isHidden() && selected() == wake, "clearing filters did not select the original wake-up row");
#if defined(KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN) && defined(KS_HAS_EVENT_TOOLBAR_EXTENSION)
    auto *eventSearchBar = view->findChild<QWidget *>(QStringLiteral("trace-events-search"));
    auto *eventSearch = eventSearchBar ? eventSearchBar->findChild<QLineEdit *>() : nullptr;
    auto *findForRoundTrip = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-find-status"));
    auto *resultsTable = window.findChild<QTableView *>(QStringLiteral("funcgraph-timeline-results-table"));
    require(eventSearch && findForRoundTrip && query && status && resultsTable, "missing search controls for Events round trip");
    eventSearch->setText(QStringLiteral("sched_wak"));
    store->applyNegEventFilter(data->rows()[reason]->stream_id, {data->rows()[reason]->event_id});
    for (const bool focusTimeline : {false, true}) {
        require(table->hasFocus() && selected() == wake, "could not start from the Events keyboard selection");
        QTest::keyClick(table, Qt::Key_Return);
        waitFor([&] { return wait->isVisible() && findForRoundTrip->isEnabled(); }, "could not inspect a wait before searching");
        findForRoundTrip->trigger();
        waitFor([&] { return query->hasFocus() && status->text() == QStringLiteral("1 matching wait"); },
                "Find did not focus the query or find the inspected wait");
        QTest::keyClick(query, Qt::Key_Down);
        waitFor([&] { return resultsTable->hasFocus(); }, "could not browse wait results with the keyboard");
        QTest::keyClick(resultsTable, Qt::Key_Return);
        waitFor([&] { return query->hasFocus() && selected() == out; }, "the wait result did not select its switch-out");
        require(back->isVisible() && !view->isVisible() && badge->text() == QStringLiteral("Blocked"),
                "navigating a wait result discarded the Events return target or failed to update details");
        const auto searchRange = std::make_pair(histo->min, histo->max);
        if (focusTimeline) {
            QTest::keyClick(query, Qt::Key_Escape);
            require(graph->hasFocus(), "closing Find did not return focus to Timeline");
        }
        QTest::keyClick(focusTimeline ? static_cast<QWidget *>(graph) : query, Qt::Key_Left, Qt::AltModifier);
        require(view->isVisible() && selected() == wake && table->hasFocus() && back->isHidden(),
                focusTimeline ? "Alt+Left from Timeline did not restore the inspected Events row"
                              : "Alt+Left from Find did not restore the inspected Events row");
        require(eventSearch->text() == QStringLiteral("sched_wak") &&
                !(data->rows()[reason]->visible & KS_TEXT_VIEW_FILTER_MASK) &&
                markers->markerAPos() == out && markers->markerBPos() == in &&
                searchRange == std::make_pair(histo->min, histo->max),
                "returning after Find changed the Events search, filter, markers or timeline range");
    }
    store->clearAllFilters();
    showRange(graph, visibleRange.first, visibleRange.second);
    qInfo("PASS Events → Inspect → Find → Back: exact row, keyboard focus, filters, markers and viewport");
#endif
    inspectFromEvents(window, wake, QStringLiteral("funcgraph-inspect-wait"));
    require(visibleRange == std::make_pair(histo->min, histo->max), "reinspecting a visible wait moved its viewport");
    require(wait->toPlainText().contains(QStringLiteral("I/O wait\nYes")), "wait inspection lost its blocked reason");
    require(!wait->toPlainText().contains(QStringLiteral("Call at switch-out")), "a scheduling-only trace invented a covering call");
    clickTraceLink(events, QStringLiteral("trace-event:%1").arg(reason));
    require(window.viewPtr()->isVisible() && selected() == reason, "related event did not return to the exact row");
    inspectFromEvents(window, reason, QStringLiteral("funcgraph-inspect-wait"));
    require(wait->isVisible() && badge->text() == QStringLiteral("Blocked") && selected() == reason,
            "blocked reason did not navigate back to its wait");
    inspectFromEvents(window, out, QStringLiteral("funcgraph-inspect-switch-out"), true, QStringLiteral("Switch-out · PID 42"));
    require(wait->isVisible() && selected() == out && selectedPid() == 42 && badge->text() == QStringLiteral("Blocked"),
            "switch-out inspection picked the wrong task or phase");
    inspectFromEvents(window, in, QStringLiteral("funcgraph-inspect-switch-out"), true, QStringLiteral("Switch-out · PID 43"));
    waitFor([&] { return window.statusBar()->currentMessage().contains(QStringLiteral("no complete recorded wait for PID 43")); },
            "an unpaired switch-out was presented as a complete interval");
    require(window.viewPtr()->isVisible() && selectedPid() == 43, "unpaired inspection reused another task's details");
#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
    view->revealRow(in);
    require(selected() == in && inspect->isEnabled(), "Inspect is not available for a switch with both task choices");
    table->setFocus();
    require(table->hasFocus(), "could not focus Events for switch inspection");
    QTest::keyClick(table, Qt::Key_Return);
    auto *menu = inspect->findChild<QMenu *>(QStringLiteral("funcgraph-inspect-switch-tasks"));
    require(menu && menu->isVisible() && menu->actions().size() == 2, "Inspect did not offer both switch task choices");
    const auto choices = menu->actions();
    require(choices[0]->text() == QStringLiteral("Switch-out · PID 43") &&
            choices[1]->text() == QStringLiteral("Switch-in · PID 42"), "Inspect decoded the wrong PIDs for this switch");
    menu->setActiveAction(choices[1]);
    QTest::keyClick(menu, Qt::Key_Return);
#else
    inspectFromEvents(window, in, QStringLiteral("funcgraph-inspect-switch-in"), true, QStringLiteral("Switch-in · PID 42"));
#endif
    waitFor([&] { return wait->isVisible() && selectedPid() == 42; }, "switch-in did not reopen the waiting task");
    require(selected() == in && badge->text() == QStringLiteral("Woken · runnable") &&
            markers->markerAPos() == out && markers->markerBPos() == in, "switch-in inspection moved markers or lost the exact event");
#if defined(KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN) && defined(KS_HAS_EVENT_TOOLBAR_EXTENSION)
    auto *waitDetails = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    auto *waitSummaryTabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-wait-summary-tabs"));
    auto *waitEventTabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-wait-event-tabs"));
    require(waitDetails && waitSummaryTabs && waitEventTabs, "missing wait reading controls for Events inspection");
    const auto inspectSize = window.size();
    for (const int width : {1440, 840}) {
        window.showTraceDetailsTab(waitDetails);
        window.resize(width, inspectSize.height());
        QApplication::processEvents();
        auto *readingTabs = waitEventTabs->isVisible() ? waitEventTabs : waitSummaryTabs;
        require(readingTabs->indexOf(events) >= 0, "the related events page did not follow the layout");
        readingTabs->setCurrentWidget(events);
        events->setFocus(Qt::OtherFocusReason);
        require(events->isVisible() && events->hasFocus(), "could not start reading Related events");
        window.showTraceDetailsTab(view);
        view->revealRow(wake);
        table->setFocus(Qt::OtherFocusReason);
        const auto range = std::make_pair(histo->min, histo->max);
        QTest::keyClick(table, Qt::Key_Return);
        require(events->isVisible() && events->hasFocus() && selected() == wake,
                "Events Enter did not focus the remembered Related events page");
        QTest::keyClick(events, Qt::Key_Left, Qt::AltModifier);
        require(view->isVisible() && table->hasFocus() && selected() == wake &&
                range == std::make_pair(histo->min, histo->max), "Related events round trip changed Events focus, row, or viewport");
    }
    window.resize(inspectSize);
    QApplication::processEvents();
    qInfo("PASS Events Related events focus: remembered pane, exact row and return in wide and compact layouts");
#endif
    QMenu taskMenu;
    const int stream = data->rows()[out]->stream_id;
    window.graphPtr()->prepareTaskContextMenu(&taskMenu, stream, 42);
    require(taskMenu.actions().size() == 1 && taskMenu.actions().first()->text() == QStringLiteral("Collapse FuncGraph Timeline"),
            "the active wait timeline cannot be collapsed");
    taskMenu.actions().first()->trigger();
    expandTask(window, stream, 42);
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    require(find && find->isEnabled(), "reopening the indexed wait disabled Find");
    qInfo("PASS Events wait inspection: exact event/return, switch-out/in, missing wait, A/B and searchable reopened wait");
}

void verifyDirectCalls(KsMainWindow &window, const QString &file, bool sparse)
{
    const auto *data = window.traceDataStore();
    constexpr int children = 35;
    const int gap = sparse ? 9000 : 0;
    const ssize_t lastRow = 74 + 3 * gap;
    require(data->size() == lastRow + 1 && data->rows()[1]->ts == data->rows()[lastRow - 1]->ts,
            "expected tied siblings, a recursive grandchild and an incomplete child");
    auto *overview = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    auto *page = window.findChild<QWidget *>(QStringLiteral("funcgraph-direct-calls-page"));
    auto *calls = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-direct-calls"));
    auto *previous = window.findChild<QPushButton *>(QStringLiteral("funcgraph-direct-calls-previous"));
    auto *next = window.findChild<QPushButton *>(QStringLiteral("funcgraph-direct-calls-next"));
    auto *back = window.findChild<QToolButton *>(QStringLiteral("funcgraph-call-stack-back"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    auto *cpu = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    require(overview && page && calls && previous && next && back && depth && cpu, "missing Direct Calls controls");
    const auto link = [](ssize_t row) { return QStringLiteral("trace-call:%1").arg(row); };
    const auto links = [calls] {
        QStringList result;
        for (auto block = calls->document()->begin(); block.isValid(); block = block.next())
            for (auto item = block.begin(); !item.atEnd(); ++item) {
                const auto href = item.fragment().charFormat().anchorHref();
                if (!href.isEmpty())
                    result.append(href);
            }
        return result;
    };
    QStringList expected;
    expected.append(link(1 + gap));
    for (int index = 1; index < children; ++index)
        expected.append(link(2 * index + 3 + gap * (index >= 32 ? 2 : 1)));
    const auto awaitPage = [&](int start) {
        waitFor([&] { return links() == expected.mid(start, 32); }, "Direct Calls did not reach the next complete page");
    };

    auto *markers = window.traceMarkers();
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(lastRow, DualMarkerState::B);
    inspectFromEvents(window, 0, QStringLiteral("funcgraph-inspect-event"));
    waitFor([&] { return overview->isVisible(); }, "root inspection did not open the details");
    depth->setCurrentIndex(depth->findData(1));
    require(cpu->findData(0) >= 0, "CPU 0 is not available for filtering");
    cpu->setCurrentIndex(cpu->findData(0));
    overview->setCurrentWidget(page);
    if (sparse) {
        const auto pending = calls->toPlainText();
        require(pending.contains(QStringLiteral("Looking for complete direct calls")) && !next->isEnabled(),
                "sparse scan did not yield before offering a page");
        overview->setCurrentIndex(0);
        QTest::qWait(25);
        require(calls->toPlainText() == pending, "hidden Direct Calls continued scanning in the background");
        overview->setCurrentWidget(page);
    }
    awaitPage(0);
    require(links() == expected.mid(0, 32) && next->isEnabled() && !previous->isEnabled(),
            "first page did not preserve tied row order or exclude the grandchild");
    clickTraceLink(calls, expected.front());
    require(window.viewPtr()->selectedRow() == 1 + gap && links() == QStringList{link(2 + gap)},
            "the nested child's list did not link to the recursive call");
    back->click();
    awaitPage(0);
    require(window.viewPtr()->selectedRow() == 0 && links() == expected.mid(0, 32), "back did not restore the root");

    auto *scroll = calls->verticalScrollBar();
    scroll->setValue(scroll->maximum() / 2);
    const int position = clickTraceLink(calls, expected[16]);
    require(window.viewPtr()->selectedRow() == 35 + gap && position > 0, "could not open a child from the scrolled direct calls page");
    overview->setCurrentIndex(0);
    window.activateWindow();
    QApplication::processEvents();
    back->setFocus(Qt::OtherFocusReason);
    require(back->hasFocus(), "could not focus the Direct Calls Back button");
    QTest::keyClick(back, Qt::Key_Space);
    awaitPage(0);
    require(window.viewPtr()->selectedRow() == 0 && overview->currentWidget() == page &&
            links() == expected.mid(0, 32) && scroll->value() == position && calls->hasFocus(),
            "Back did not restore the direct calls tab, scroll and focus");

    next->click();
    awaitPage(32);
    require(links() == expected.mid(32) && previous->isEnabled() && !next->isEnabled(),
            "the final page lost tied calls or included the incomplete child");
    window.resize(840, window.height());
    QApplication::processEvents();
    require(overview->currentWidget() == page && links() == expected.mid(32), "compact layout lost the current page");
    clickTraceLink(calls, expected.last());
    require(window.viewPtr()->selectedRow() == 71 + 2 * gap && links().isEmpty() && back->isVisible(),
            "navigation did not open the exact tied invocation and its empty child list");
    require(depth->currentData().toInt() == 1 && cpu->currentData().toInt() == 0 &&
            markers->markerAPos() == 0 && markers->markerBPos() == lastRow, "navigation changed filters or A/B markers");
    back->click();
    awaitPage(32);
    require(window.viewPtr()->selectedRow() == 0 && links() == expected.mid(32) && back->isHidden(),
            "back did not restore the parent's last page and exact selection");
    previous->click();
    awaitPage(0);
    require(links() == expected.mid(0, 32), "Previous did not return to the first page");

    if (sparse) {
        next->click();
        require(calls->toPlainText().contains(QStringLiteral("Looking for complete direct calls")),
                "expected an unfinished sparse page before reload");
    }
    window.loadDataFile(file);
    if (sparse)
        QTest::qWait(25);
    require(back->isHidden() && links().isEmpty(), "reloading a trace left stale direct-call links");
    qInfo("PASS Direct Calls: tied rows, recursive nesting, incomplete records, compact paging, back and reload");
    if (sparse)
        qInfo("PASS sparse Direct Calls: skipped %d incomplete entries, paused off-screen and discarded pending work on reload", 3 * gap);
}

void verifyHostFilters(KsMainWindow &window)
{
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    constexpr ssize_t callRow = 71, returnRow = 72, lastRow = 74;
    require(data->size() > lastRow, "host filter test needs the Direct Calls fixture");
    const auto stream = data->rows()[callRow]->stream_id;
    const auto entryId = data->rows()[callRow]->event_id, exitId = data->rows()[returnRow]->event_id;
    require(entryId != exitId, "host filter fixture is missing call entry and exit records");
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    auto *markers = window.traceMarkers();
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(lastRow, DualMarkerState::B);
    auto *cpu = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-status"));
    auto *title = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    require(cpu && depth && status && title && details, "host filter test needs the Timeline controls");
    inspectFromEvents(window, callRow, QStringLiteral("funcgraph-inspect-event"));
    waitFor([&] { return details->isVisible() && window.viewPtr()->selectedRow() == callRow; },
            "could not inspect tied call before filtering");
    require(cpu->findData(0) >= 0 && depth->findData(2) >= 0, "the fixture needs CPU and depth controls");
    cpu->setCurrentIndex(cpu->findData(0));
    depth->setCurrentIndex(depth->findData(2));
    const auto before = std::make_pair(histo->min, histo->max);
    const auto height = graph->taskExtensionHeight();
    const auto name = title->text(), ready = status->text();
    const auto checkTimeline = [&] {
        require(status->text() == ready && graph->taskExtensionHeight() == height && cpu->currentData().toInt() == 0 &&
                depth->currentData().toInt() == 2 && title->text() == name && details->isVisible(),
                "a native visibility filter discarded the active FuncGraph index or view state");
        require(before == std::make_pair(histo->min, histo->max) && markers->markerAPos() == 0 && markers->markerBPos() == lastRow,
                "native visibility filtering moved the time range or A/B markers");
    };

    auto *view = window.viewPtr();
    auto *table = view->eventTable();
    auto *proxy = qobject_cast<QAbstractProxyModel *>(table->model());
    require(proxy && proxy->sourceModel(), "Events is not backed by a trace proxy");
    auto *source = proxy->sourceModel();
    const int indexColumn = source->columnCount() - 8;
    const int pidColumn = indexColumn + 4;
    const int customWidth = table->columnWidth(pidColumn) + 94;
    table->setColumnWidth(pidColumn, customWidth);
    const QPersistentModelIndex stableRow(source->index(callRow, indexColumn));
    const auto checkTable = [&] {
        require(table->columnWidth(pidColumn) == customWidth, "a native filter reset a manually sized column");
        require(stableRow.isValid() && data->size() == source->rowCount(), "a native filter rebuilt the Events source model");
        require(table->verticalHeader()->count() == proxy->rowCount(), "a native filter left stale event row sections");
        int visibleRows = 0;
        for (ssize_t row = 0; row < data->size(); ++row) {
            if (!(data->rows()[row]->visible & KS_TEXT_VIEW_FILTER_MASK))
                continue;
            require(proxy->mapToSource(proxy->index(visibleRows, indexColumn)).row() == row,
                    "a native filter lost the mapping to the exact original row");
            ++visibleRows;
        }
        require(proxy->rowCount() == visibleRows, "a native filter left stale event rows");
    };

    data->applyNegEventFilter(stream, {exitId});
    checkTimeline();
    checkTable();
    require(view->selectedRow() == callRow, "the visible original event was replaced by a marker row");
    data->clearAllFilters();
    checkTimeline();
    checkTable();
    require(view->selectedRow() == callRow, "clearing filters lost the visible selection");
    data->applyNegEventFilter(stream, {entryId});
    checkTimeline();
    checkTable();
    require(view->selectedRow() < 0, "hiding the selected event should not select a different row");
    data->clearAllFilters();
    checkTable();
    require(view->selectedRow() == callRow, "unhiding the event did not restore the selected row");

    auto *toolbar = view->findChild<QWidget *>(QStringLiteral("trace-events-search"));
    require(toolbar, "Events has no search toolbar");
    auto *search = toolbar->findChild<QLineEdit *>();
    auto *follows = toolbar->findChild<QCheckBox *>();
    const auto combos = eventSearchCombos(toolbar);
    require(search && follows && combos.size() == 2 && combos.front()->itemText(indexColumn) == QStringLiteral("#"),
            "Events has no row-number search");
    follows->setChecked(false);
    combos.front()->setCurrentIndex(indexColumn);
    search->setText(QString::number(returnRow));
    const auto startSearch = [&] { require(QMetaObject::invokeMethod(search, "returnPressed"), "could not start Events search"); };
    auto *countLabel = toolbar->findChild<QLabel *>(QStringLiteral("trace-event-search-count"));
    auto *progress = toolbar->findChild<QProgressBar *>(QStringLiteral("trace-event-search-progress"));
    require(countLabel && progress, "Events search has no count or progress indicator");
    const auto hasOneMatch = [&] {
        return countLabel->text() == QStringLiteral("1 / 1") && view->selectedRow() == returnRow;
    };
    startSearch();
    waitFor(hasOneMatch, "Events search did not select the expected row before filtering");
    data->applyNegEventFilter(stream, {entryId, exitId});
    checkTable();
    require(!hasOneMatch() && view->selectedRow() < 0, "Events kept a stale search result after filtering");
    require(search->text() == QString::number(returnRow) && combos.front()->currentIndex() == indexColumn,
            "filtering cleared the Events search settings");
    startSearch();
    waitFor([&] { return countLabel->text() == QStringLiteral("No matches") && view->selectedRow() < 0; },
            "Events search did not report the missing filtered match");
    data->clearAllFilters();
    checkTable();
    startSearch();
    waitFor(hasOneMatch, "Events search did not include the restored row");

    combos.back()->setCurrentText(QStringLiteral("full match"));
    window.showTraceDetailsTab(view);
    startSearch();
    const auto progressVisible = [&] { return !progress->isHidden(); };
    require(progressVisible(), "Events search did not yield before filtering");
    data->applyNegEventFilter(stream, {exitId});
    require(!progressVisible() && countLabel->text().isEmpty() && view->selectedRow() < 0,
            "filtering during search did not cancel results from the old view");
    checkTable();
    data->clearAllFilters();
    startSearch();
    waitFor(hasOneMatch, "search did not restart after the filter update");

    search->setText(QString::number(callRow));
    startSearch();
    data->reload();
    require(!progressVisible() && countLabel->text().isEmpty(), "reloading the trace did not cancel Events search");
    require(!stableRow.isValid(), "a real row reload did not reset the Events source model");
    require(!depth->isEnabled() && title->text() != name, "a real row reload reused the previous index or details");
    waitFor([&] { return depth->isEnabled(); }, "timeline did not rebuild after a real row reload");
    const auto timeBeforeOffset = data->rows()[0]->ts;
    data->setClockOffset(stream, 10000);
    require(data->rows()[0]->ts == timeBeforeOffset + 10000 && !depth->isEnabled(),
            "changing the clock offset reused a timeline index with stale timestamps");
    waitFor([&] { return depth->isEnabled(); }, "timeline did not rebuild after changing the clock offset");
    qInfo("PASS host filters: preserve timeline state, event columns and exact rows; refresh search and rebuild on row/clock updates");
}

void verifyDenseEventSearch(KsMainWindow &window, bool compact)
{
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    auto *view = window.viewPtr();
    window.showTraceDetailsTab(view);
    auto *toolbar = view->findChild<QWidget *>(QStringLiteral("trace-events-search"));
    require(toolbar && data->size() >= 1000000, "dense Events search needs a million trace rows");
    const auto combos = eventSearchCombos(toolbar);
    auto *search = toolbar->findChild<QLineEdit *>();
    auto *follows = toolbar->findChild<QCheckBox *>();
    auto *count = toolbar->findChild<QLabel *>(QStringLiteral("trace-event-search-count"));
    auto *progress = toolbar->findChild<QProgressBar *>(QStringLiteral("trace-event-search-progress"));
    auto *pause = toolbar->findChild<QPushButton *>(QStringLiteral("trace-event-search-pause"));
    auto *resume = toolbar->findChild<QPushButton *>(QStringLiteral("trace-event-search-resume"));
    require(combos.size() == 2 && search && follows && count && progress && pause && resume,
            "missing dense Events search controls");
    const auto centerY = [](const QWidget *widget) { return widget->mapToGlobal(widget->rect().center()).y(); };
    const auto wide = window.size();
    if (compact) {
        auto *cpu = toolbar->findChild<QComboBox *>(QStringLiteral("trace-events-cpu"));
        auto *type = toolbar->findChild<QComboBox *>(QStringLiteral("trace-events-type"));
        require(cpu && type, "missing Events filters");
        window.activateWindow();
        search->setFocus(Qt::OtherFocusReason);
        waitFor([&] { return search->hasFocus(); }, "Events query did not receive keyboard focus");
        search->setText(QStringLiteral("sched/sched_switch"));
        search->setSelection(6, 5);
        window.resize(900, wide.height());
        waitFor([&] { return qAbs(centerY(cpu) - centerY(search)) <= 4 &&
                             centerY(follows) > centerY(search) + search->height() / 2; },
                "medium-width Events window did not keep filters and query together above the results");
        window.resize(630, wide.height());
        waitFor([&] { return window.width() == 630 && search->isVisible() && follows->isVisible() &&
                             centerY(search) > centerY(cpu) + cpu->height() / 2 &&
                             centerY(follows) > centerY(search) + search->height() / 2; },
                "narrow Events window did not wrap its search controls while keeping them visible");
        qInfo("Compact Events query width: %d px at %d px window (preferred %d px)",
              search->width(), window.width(), search->sizeHint().width());
        require(search->width() >= search->sizeHint().width() && cpu->isVisible() && type->isVisible() &&
                centerY(search) > centerY(cpu) + cpu->height() / 2 && qAbs(centerY(cpu) - centerY(type)) <= 4,
                "narrow Events did not give the query a readable width on its own row");
        window.resize(520, wide.height());
        waitFor([&] { return window.width() == 520 && count->isVisible() &&
                             centerY(follows) > centerY(count) + count->height() / 2; },
                "the Events action row did not wrap independently of the results");
        require(search->hasFocus() && search->text() == QStringLiteral("sched/sched_switch") &&
                search->selectionStart() == 6 && search->selectedText() == QStringLiteral("sched"),
                "reflow interrupted typing or lost the query selection");
    }
    const int switchType = data->rows()[0]->event_id;
    const int stream = data->rows()[0]->stream_id;
    const auto isSwitch = [&](int row) { return data->rows()[row]->event_id == switchType; };
    int total = 0, last = -1;
    for (int row = 0; row < data->size(); ++row)
        if (isSwitch(row)) {
            ++total;
            last = row;
        }
    require(total > 100000 && last > 0, "fixture has no dense switch events");
    follows->setChecked(false);
    combos.front()->setCurrentText(QStringLiteral("Info"));
    search->setText(QStringLiteral("==>"));
    view->clearSelection();
    const auto startSearch = [&] { require(QMetaObject::invokeMethod(search, "returnPressed"), "could not start Events search"); };
    QTimer heartbeat;
    heartbeat.setTimerType(Qt::PreciseTimer);
    heartbeat.setInterval(5);
    QElapsedTimer gap;
    int ticks = 0;
    qint64 longestGap = 0;
    QObject::connect(&heartbeat, &QTimer::timeout, &heartbeat, [&] {
        ++ticks;
        longestGap = std::max(longestGap, gap.restart());
    });
    gap.start();
    heartbeat.start();
    startSearch();
    require(!progress->isHidden() && !pause->isHidden() && !search->isReadOnly(),
            "search did not immediately return control to the UI");
    waitFor([&] { return progress->isVisible() && pause->isVisible() && progress->value() > 0 && ticks > 0; },
            "the UI did not show progress and dispatch events during search");
    if (compact) {
        const QRect bounds(toolbar->mapToGlobal(QPoint(0, 0)), toolbar->size());
        QVector<QRect> occupied;
        for (auto *control : std::array<QWidget *, 7>{search, follows, progress, pause, count, combos.front(), combos.back()}) {
            const QRect rect(control->mapToGlobal(QPoint(0, 0)), control->size());
            require(control->isVisible() && bounds.contains(rect) && rect.height() >= control->minimumSizeHint().height(),
                    "a compact Events search control was clipped");
            require(std::none_of(occupied.cbegin(), occupied.cend(), [&](const QRect &other) { return rect.intersects(other); }),
                    "compact Events search controls overlap");
            occupied.push_back(rect);
        }
        require(count->width() >= count->fontMetrics().horizontalAdvance(count->text()), "the compact match count is truncated");
        const auto screenshot = qEnvironmentVariable("FG_EVENT_SEARCH_SCREENSHOT");
        if (!screenshot.isEmpty())
            require(window.grab().save(screenshot), "could not save the compact Events search screenshot");
    }
    window.activateWindow();
    auto *table = view->eventTable();
    table->setFocus(Qt::MouseFocusReason);
    waitFor([&] { return table->hasFocus(); }, "the Events table could not receive focus during search");
    const auto *histo = window.graphPtr()->glPtr()->model()->histo();
    const auto beforeZoom = histo->max - histo->min;
    keyPress(Qt::Key_W, QStringLiteral("w"));
    require(histo->max - histo->min < beforeZoom && !progress->isHidden(),
            "timeline zoom did not work while Events search was running");
    pause->click();
    const int pausedAt = progress->value();
    const int pausedTick = ticks;
    const auto partial = count->text();
    waitFor([&] { return ticks > pausedTick + 4; }, "the UI stalled after pausing");
    require(resume->isVisible() && progress->value() == pausedAt && count->text() == partial,
            "a paused search kept scanning or lost its matches");
    resume->click();
    if (compact) {
        window.resize(wide);
        waitFor([&] { return view->width() > 1000 && qAbs(centerY(follows) - centerY(search)) <= 4; },
                "wide Events window did not put the search controls back on one row");
        require(search->text() == QStringLiteral("==>") && !follows->isChecked(),
                "resizing reset the Events search settings");
    }
    waitFor([&] { return progress->isHidden(); }, "the resumed search did not finish", 30000);
    heartbeat.stop();
    require(view->selectedRow() == 0 && count->text() == QStringLiteral("1 / %1").arg(total),
            "resuming lost or duplicated matching trace rows");
    for (auto *button : toolbar->findChildren<QPushButton *>())
        if (button->text() == QStringLiteral("Prev"))
            button->click();
    require(view->selectedRow() == last && count->text() == QStringLiteral("%1 / %1").arg(total),
            "Prev did not wrap to the exact last match");
    startSearch();
    require(view->selectedRow() == 0, "Next did not wrap to the exact first match");

    auto *types = toolbar->findChild<QComboBox *>(QStringLiteral("trace-events-type"));
    require(types && types->findData(QStringLiteral("sched/sched_switch")) > 0, "missing dense switch type filter");
    types->setCurrentIndex(types->findData(QStringLiteral("sched/sched_switch")));
    QElapsedTimer filteredSearch;
    filteredSearch.start();
    startSearch();
    waitFor([&] { return progress->isHidden(); }, "search through filtered switch events did not finish", 30000);
    qInfo("Filtered Events search: %d matching rows in %lld ms", total, static_cast<long long>(filteredSearch.elapsed()));
    require(view->selectedRow() == 0 && count->text() == QStringLiteral("1 / %1").arg(total),
            "search through a dense filter skipped or duplicated visible rows");
    for (auto *button : toolbar->findChildren<QPushButton *>())
        if (button->text() == QStringLiteral("Prev"))
            button->click();
    require(view->selectedRow() == last && count->text() == QStringLiteral("%1 / %1").arg(total),
            "search through a dense filter did not reach the exact last event");
    types->setCurrentIndex(0);

    search->setText(QStringLiteral("==> worker"));
    startSearch();
    require(!progress->isHidden(), "a new search did not begin");
    search->setText(QStringLiteral("==>"));
    require(progress->isHidden() && count->text().isEmpty(), "editing the query did not cancel the running search");
    startSearch();
    data->applyNegEventFilter(stream, {switchType});
    require(progress->isHidden() && count->text().isEmpty(), "filtering did not stop the running search");
    startSearch();
    waitFor([&] { return progress->isHidden() && count->text() == QStringLiteral("No matches"); },
            "the new search reused rows from before filtering", 30000);
    qInfo("PASS %s Events search: %d matches; %d UI ticks during search, longest %lld ms gap",
          compact ? "compact" : "dense", total, ticks, static_cast<long long>(longestGap));
}

void checkNativeCpuIntervals(kshark_context *context, const KsDataStore *data, int stream)
{
    const int cpuCount = context->stream[stream]->n_cpus;
    for (int cpu = 0; cpu < cpuCount; ++cpu) {
        kshark_entry_collection *referenceList = nullptr;
        const auto *reference = kshark_add_collection_to_list(context, &referenceList, data->rows(),
            data->size(), KsUtils::matchCPUVisible, stream, &cpu, 1, 0);
        const auto *indexed = kshark_find_data_collection(context->collections, KsUtils::matchCPUVisible,
            stream, &cpu, 1);
        require(reference && indexed && indexed->size == reference->size &&
                (!reference->size ||
                 (std::equal(reference->resume_points, reference->resume_points + reference->size,
                             indexed->resume_points) &&
                  std::equal(reference->break_points, reference->break_points + reference->size,
                             indexed->break_points))),
                "indexed CPU collection differs from the full trace scan");
        kshark_free_collection_list(referenceList);
    }
}

void verifyNativeFilterVisibility(KsMainWindow &window, const QString &file)
{
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    require(data->size() > 0, "native filter fixture is empty");
    const int firstStream = data->rows()[0]->stream_id;
    const int firstEvent = data->rows()[0]->event_id;
    const int firstTask = data->rows()[0]->pid;
    window.appendDataFile(file + QStringLiteral(".other.dat"));
    kshark_context *context = nullptr;
    require(kshark_instance(&context) && context->n_streams == 2, "expected two native filter streams");
    int secondStream = -1, secondEvent = -1;
    QVector<uint16_t> originalVisibility;
    for (ssize_t row = 0; row < data->size(); ++row) {
        const auto *entry = data->rows()[row];
        if (entry->stream_id != firstStream) {
            secondStream = entry->stream_id;
            secondEvent = entry->event_id;
        }
        originalVisibility.push_back(entry->visible);
    }
    require(secondStream >= 0, "the appended stream has no Events rows");

    auto *view = window.viewPtr();
    auto *proxy = qobject_cast<QAbstractProxyModel *>(view->eventTable()->model());
    require(proxy, "native filter fixture has no Events proxy");
    const auto check = [&] {
        int visible = 0;
        for (int row = 0; row < data->size(); ++row) {
            auto expected = *data->rows()[row];
            expected.visible = originalVisibility[row] | (0xff & ~KS_PLUGIN_UNTOUCHED_MASK);
            kshark_apply_filters(context, context->stream[expected.stream_id], &expected);
            require(data->rows()[row]->visible == expected.visible, "bulk filter changed visibility bits incorrectly");
            if (expected.visible & KS_TEXT_VIEW_FILTER_MASK)
                require(proxy->mapToSource(proxy->index(visible++, 0)).row() == row,
                        "native filter changed the original Events row mapping");
        }
        require(proxy->rowCount() == visible, "native filter did not expose the expected rows");
        checkNativeCpuIntervals(context, data, firstStream);
        checkNativeCpuIntervals(context, data, secondStream);
    };
    const int cpu = 1;
    const auto findCollection = [&](int stream, int number) {
        return kshark_find_data_collection(context->collections, KsUtils::matchCPUVisible, stream, &number, 1);
    };
    const auto findCpu = [&] {
        return findCollection(firstStream, cpu);
    };
    const auto *cpuCollection = findCpu();
    require(cpuCollection && cpuCollection->size > 0, "the first stream must have a CPU 1 collection");
    const auto originalMask = context->filter_mask;
    context->filter_mask = KS_TEXT_VIEW_FILTER_MASK | KS_GRAPH_VIEW_FILTER_MASK | KS_EVENT_VIEW_FILTER_MASK;
    data->applyNegEventFilter(firstStream, {firstEvent});
    check();
    require(findCpu() == cpuCollection, "event-only filtering replaced an unchanged CPU collection");
    const auto *sameStreamCollection = findCollection(firstStream, 0);
    const auto *otherStreamCollection = findCollection(secondStream, 0);
    require(sameStreamCollection && otherStreamCollection, "missing unchanged CPU reference collections");
    const auto checkUnchanged = [&] {
        require(findCollection(firstStream, 0) == sameStreamCollection &&
                findCollection(secondStream, 0) == otherStreamCollection,
                "CPU filtering rebuilt indexes from unaffected CPUs or recordings");
    };
    data->applyNegCPUFilter(firstStream, {cpu});
    check();
    checkUnchanged();
    require(!findCpu() || findCpu()->size == 0, "native CPU filter left a visible index for the hidden CPU");

    context->filter_mask = KS_TEXT_VIEW_FILTER_MASK;
    kshark_filter_add_id(context, secondStream, KS_HIDE_EVENT_FILTER, secondEvent);
    data->update();
    check();
    checkUnchanged();
    require(findCpu() && findCpu()->size > 0, "switching to Events-only filtering did not restore the CPU collection");
    data->applyNegEventFilter(secondStream, {});
    check();
    const auto *tableOnlyCollection = findCpu();
    data->applyNegTaskFilter(firstStream, {firstTask});
    check();
    require(findCpu() == tableOnlyCollection, "Events-only task filtering replaced a CPU index");
    data->clearAllFilters();
    check();
    require(findCpu() == tableOnlyCollection && proxy->rowCount() == data->size(),
            "clearing Events-only filters replaced a CPU index or did not restore all Events");
    context->filter_mask = originalMask;
    context->filter_mask = KS_TEXT_VIEW_FILTER_MASK | KS_GRAPH_VIEW_FILTER_MASK | KS_EVENT_VIEW_FILTER_MASK;
    data->applyNegCPUFilter(firstStream, {cpu});
    data->clearAllFilters();
    check();
    checkUnchanged();
    context->filter_mask = originalMask;
    qInfo("PASS native visibility: two streams, filter masks, exact rows and selective CPU index reuse");
}

void verifyDenseEventFilters(KsMainWindow &window)
{
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    auto *view = window.viewPtr();
    auto *table = view->eventTable();
    auto *proxy = qobject_cast<QAbstractProxyModel *>(table->model());
    require(proxy && data->size() >= 1000000 && proxy->rowCount() == data->size(),
            "dense Events filter needs a million initially visible rows");
    const int stream = data->rows()[0]->stream_id;
    const int hiddenEvent = data->rows()[0]->event_id;
    int first = -1, last = -1, visibleRows = 0;
    for (int row = 0; row < data->size(); ++row)
        if (data->rows()[row]->event_id != hiddenEvent) {
            if (first < 0)
                first = row;
            last = row;
            ++visibleRows;
        }
    require(visibleRows >= 100000 && data->size() - visibleRows >= 100000,
            "dense Events filter needs many matching and nonmatching events");
    window.revealTraceRow(last);
    QApplication::processEvents();
    QElapsedTimer timer;
    QVector<double> filterTimes, clearTimes;
    for (int trial = 0; trial < 5; ++trial) {
        timer.start();
        data->applyNegEventFilter(stream, {hiddenEvent});
        QApplication::processEvents();
        filterTimes.push_back(timer.nsecsElapsed() / 1.e6);
        require(proxy->rowCount() == visibleRows && table->verticalHeader()->count() == visibleRows &&
                proxy->mapToSource(proxy->index(0, 0)).row() == first &&
                proxy->mapToSource(proxy->index(visibleRows - 1, 0)).row() == last && view->selectedRow() == last,
                "dense Events filter left stale row geometry, mapping or selection");

        timer.restart();
        data->clearAllFilters();
        QApplication::processEvents();
        clearTimes.push_back(timer.nsecsElapsed() / 1.e6);
        require(proxy->rowCount() == data->size() && table->verticalHeader()->count() == data->size() &&
                view->selectedRow() == last, "clearing a dense filter did not restore the Events table");
    }
    std::sort(filterTimes.begin(), filterTimes.end());
    std::sort(clearTimes.begin(), clearTimes.end());
    qInfo("PASS dense Events filters: %zd rows, %d visible; filter p50 %.1f ms, clear p50 %.1f ms",
          data->size(), visibleRows, filterTimes[2], clearTimes[2]);
}

#ifdef KS_HAS_CPU_TRACK_COLLAPSE
void verifyTimelineInteraction(KsMainWindow &window)
{
    auto *traceGraph = window.graphPtr();
    auto *graph = traceGraph->glPtr();
    auto *scrollArea = traceGraph->findChild<QScrollArea *>();
    const auto *data = window.traceDataStore();
    auto *view = window.viewPtr();
    require(scrollArea && data->size() >= 1000000 && graph->configuredCpuTrackCount() >= 16,
            "timeline interaction needs a dense, many-CPU recording");
    const auto *histo = graph->model()->histo();
    auto *scroll = scrollArea->verticalScrollBar();
    const auto wide = window.size();
    window.showTraceDetailsTab(view);
    auto *table = view->eventTable();
    if (qEnvironmentVariableIsSet("FG_TIMELINE_INTERACTION_ALL_CPUS")) {
        kshark_context *context = nullptr;
        require(kshark_instance(&context), "missing trace context");
        const int stream = data->rows()[0]->stream_id;
        const auto *input = kshark_get_data_stream(context, stream);
        require(input, "missing trace stream");
        QVector<int> cpus;
        for (int cpu = 0; cpu < input->n_cpus; ++cpu)
            cpus.push_back(cpu);
        traceGraph->cpuReDraw(stream, cpus);
    }
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    window.revealTraceRow(data->size() / 2);
    window.activateWindow();
    table->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return table->hasFocus() && scroll->maximum() > 0; }, "timeline or Events table did not settle");
    scroll->setValue(0);
    QApplication::processEvents();
    require(!graph->grabFramebuffer().isNull(), "could not repaint the top CPU tracks");
    const int selected = view->selectedRow();
    auto *markers = window.traceMarkers();
    const auto markerRows = std::make_pair(markers->markerAPos(), markers->markerBPos());
    const auto capture = [&](const char *position) {
        const auto path = qEnvironmentVariable("FG_TIMELINE_INTERACTION_FRAME");
        if (path.isEmpty())
            return;
        auto *viewport = scrollArea->viewport();
        const auto visible = graph->rect().intersected(QRect(graph->mapFrom(viewport, QPoint()), viewport->size()));
        const auto ratio = graph->devicePixelRatioF();
        const QRect pixels(qRound(visible.x() * ratio), qRound(visible.y() * ratio),
                           qRound(visible.width() * ratio), qRound(visible.height() * ratio));
        require(!pixels.isEmpty() && graph->grabFramebuffer().copy(pixels).save(
                    path + QStringLiteral(".%1.png").arg(QString::fromLatin1(position))),
                "could not capture timeline interaction frame");
    };
    QElapsedTimer timer;
    qint64 firstFrame = -1;
    bool pending = false;
    QSize previousSurface;
    int surfaceResizes = 0;
    int modelResets = 0;
    const auto countResize = QObject::connect(graph, &QOpenGLWidget::aboutToResize, graph, [&] {
        if (pending)
            ++surfaceResizes;
    });
    const auto countReset = QObject::connect(graph->model(), &QAbstractItemModel::modelReset, graph, [&] {
        if (pending)
            ++modelResets;
    });
    const auto present = QObject::connect(graph, &QOpenGLWidget::frameSwapped, graph, [&] {
        if (pending && firstFrame < 0 && (previousSurface.isEmpty() || graph->size() != previousSurface))
            firstFrame = timer.nsecsElapsed();
    });
    enum class Update { Zoom, Width, Height };
    const auto measure = [&](const char *name, const std::function<void(int)> &action, Update kind) {
        constexpr int samples = 12;
        std::array<qint64, samples> dispatchTimes, frameTimes;
        surfaceResizes = 0;
        modelResets = 0;
        for (int sample = 0; sample < samples; ++sample) {
            const auto range = std::make_pair(histo->min, histo->max);
            const auto surface = graph->size();
            previousSurface = kind == Update::Zoom ? QSize() : surface;
            firstFrame = -1;
            pending = true;
            timer.start();
            action(sample);
            dispatchTimes[sample] = timer.nsecsElapsed();
            waitFor([&] { return firstFrame >= 0; }, "timeline did not present an updated frame");
            pending = false;
            frameTimes[sample] = firstFrame;
            if (kind == Update::Zoom)
                require(range != std::make_pair(histo->min, histo->max), "timeline zoom did not change the time window");
            else
                require((kind == Update::Width ? graph->width() != surface.width() :
                         graph->width() == surface.width() && graph->size().height() != surface.height()) &&
                        graph->size() == scrollArea->viewport()->size(),
                        "the resized timeline surface did not match the settled viewport");
            require(view->selectedRow() == selected &&
                    std::make_pair(markers->markerAPos(), markers->markerBPos()) == markerRows && table->hasFocus(),
                    "zoom or resize changed the selected event, A/B or keyboard focus");
        }
        std::sort(dispatchTimes.begin(), dispatchTimes.end());
        std::sort(frameTimes.begin(), frameTimes.end());
        qInfo("Timeline %s: dispatch p50 %.2f ms; first frame p50 %.2f ms, p90 %.2f ms", name,
              dispatchTimes[samples / 2] / 1.e6, frameTimes[samples / 2] / 1.e6, frameTimes[samples * 9 / 10] / 1.e6);
        qInfo("Timeline %s work: %d surface resizes and %d model resets across %d updates",
              name, surfaceResizes, modelResets, samples);
        require(surfaceResizes == (kind == Update::Zoom ? 0 : samples) &&
                modelResets == (kind == Update::Height ? 0 : samples),
                "timeline resized the surface or rebuilt its time bins unnecessarily");
    };
    const auto hit = [&] {
        auto *viewport = scrollArea->viewport();
        for (int y = 1; y < viewport->height(); ++y) {
            int stream, cpu, task;
            const auto point = graph->mapFrom(viewport, QPoint(graph->timePlotLeft() + 5, y));
            if (graph->rect().contains(point) && graph->getPlotInfo(point, &stream, &cpu, &task) && cpu >= 0)
                return cpu;
        }
        return -1;
    };
    capture("top");
    const int topCpu = hit();
    require(topCpu >= 0, "top CPU track cannot be hit");
    measure("zoom", [&](int sample) {
        keyPress(sample % 2 ? Qt::Key_S : Qt::Key_W, sample % 2 ? QStringLiteral("s") : QStringLiteral("w"));
    }, Update::Zoom);
    measure("resize", [&](int sample) {
        window.resize(sample % 2 ? wide : QSize(630, wide.height()));
    }, Update::Width);
    measure("height", [&](int sample) {
        window.resize(sample % 2 ? wide : QSize(wide.width(), wide.height() - 100));
    }, Update::Height);
    graph->zoomToTimeRange(data->rows()[0]->ts, data->rows()[data->size() - 1]->ts);
    scroll->setValue(scroll->maximum());
    QApplication::processEvents();
    require(!graph->grabFramebuffer().isNull(), "could not repaint the bottom CPU tracks");
    const int bottomCpu = hit();
    require(bottomCpu > topCpu, "scrolling to the bottom could not hit the newly exposed CPU tracks");
    require(std::make_pair(markers->markerAPos(), markers->markerBPos()) == markerRows,
            "scrolling moved the original A/B marker rows");
    capture("bottom");
    scroll->setValue(0);
    QApplication::processEvents();
    require(hit() == topCpu, "top CPU hit target did not return after scrolling back");
    QObject::disconnect(present);
    QObject::disconnect(countResize);
    QObject::disconnect(countReset);
    qInfo("PASS timeline interaction: %d CPU tracks; %d px canvas, %d px surface, %d px viewport; hits CPU %d and CPU %d",
          graph->configuredCpuTrackCount(), graph->height(), graph->QWidget::height(), scrollArea->viewport()->height(),
          topCpu, bottomCpu);
}

void verifyCpuTrackCollapse(KsMainWindow &window)
{
    auto *traceGraph = window.graphPtr();
    auto *graph = traceGraph->glPtr();
    auto *action = traceGraph->findChild<QAction *>(QStringLiteral("trace-cpu-tracks"));
    auto *hint = traceGraph->findChild<QLabel *>(QStringLiteral("trace-cpu-tracks-hint"));
    auto *ruler = traceGraph->findChild<QWidget *>(QStringLiteral("trace-time-ruler"));
    auto *scrollArea = traceGraph->findChild<QScrollArea *>();
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    auto *view = window.viewPtr();
    require(data->size() > 0 && action && hint && ruler && scrollArea, "missing CPU track collapse controls");
    auto *scroll = scrollArea->verticalScrollBar();
    const int stream = data->rows()[0]->stream_id;
    const int originalCpuCount = graph->cpuGraphCount(stream);
    require(originalCpuCount >= 8 && originalCpuCount == graph->configuredCpuTrackCount() &&
                action->isEnabled() && action->isChecked() && !hint->isVisible(),
            "CPU collapse smoke needs a trace with many CPU tracks and no other streams");

    auto paint = [&] {
        QApplication::processEvents();
        if (scrollArea->isVisible())
            graph->grabFramebuffer();
    };
    const auto *histo = graph->model()->histo();
    auto horizontalRange = [&] { return std::make_tuple(histo->min, histo->max, histo->n_bins); };
    paint();
    const auto initialRange = horizontalRange();
    action->trigger();
    paint();
    require(hint->isVisible() && !action->isChecked() && graph->totGraphCount() == 0 &&
                graph->cpuGraphCount(stream) == originalCpuCount && horizontalRange() == initialRange,
            "collapsing a CPU-only view must show recovery instructions without changing CPU choices or time");
    action->trigger();
    paint();
    require(!hint->isVisible() && ruler->isVisible() && graph->totGraphCount() == originalCpuCount,
            "expanding from the empty view did not restore the CPU plots");

    int taskRow = 0;
    while (taskRow < data->size() && data->rows()[taskRow]->pid <= 0)
        ++taskRow;
    require(taskRow < data->size(), "no non-idle task to plot");
    const auto *entry = data->rows()[taskRow];
    const int task = entry->pid, firstCpu = entry->cpu;
    traceGraph->cpuReDraw(stream, {firstCpu});
    traceGraph->addTaskPlot(stream, task);
    graph->setTaskExtension(stream, task, 1000);
    traceGraph->updateGeom();
    window.resize(720, 720);
    paint();
    window.markEntry(taskRow, DualMarkerState::A);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    window.revealTraceRow(taskRow);
    paint();
    const auto range = horizontalRange();
    const auto labelWidth = graph->timePlotLeft();
    const int rowCount = view->eventTable()->model()->rowCount();
    const auto selected = view->selectedRow();
    auto *markers = window.traceMarkers();
    const int cpuHeight = KS_GRAPH_HEIGHT + graph->vSpacing();
    const int expandedTaskTop = graph->taskExtensionTop();
    scroll->setValue(expandedTaskTop + 120);
    paint();
    const int expandedScroll = scroll->value();
    require(expandedScroll == expandedTaskTop + 120 && markers->markerA()._mark.cpuIsVisible(),
            "failed to place the viewport in a scrolled task extension with a CPU marker");

    int dataUpdates = 0;
    const auto watch = QObject::connect(data, &KsDataStore::updateWidgets, &window, [&] { ++dataUpdates; });
    action->trigger();
    paint();
    require(!hint->isVisible() && ruler->isVisible() && graph->totGraphCount() == 1 &&
                graph->taskExtensionTop() == expandedTaskTop - cpuHeight && scroll->value() == expandedScroll - cpuHeight &&
                !markers->markerA()._mark.cpuIsVisible() && markers->markerA()._mark.taskIsVisible(),
            "collapse lost the viewport anchor or kept a marker on a hidden CPU track");
    action->trigger();
    paint();
    require(graph->totGraphCount() == 2 && graph->taskExtensionTop() == expandedTaskTop &&
                scroll->value() == expandedScroll && markers->markerA()._mark.cpuIsVisible(),
            "expand did not restore the configured CPU, marker, and viewport anchor");

    scroll->setValue(0);
    action->trigger();
    paint();
    int hitStream, hitCpu, hitTask;
    const QPoint hit(graph->timePlotLeft() + 10, graph->taskExtensionTop() - 4 - KS_GRAPH_HEIGHT / 2);
    require(graph->getPlotInfo(hit, &hitStream, &hitCpu, &hitTask) && hitStream == stream && hitCpu == -1 && hitTask == task &&
                graph->taskExtensionRect().top() == graph->taskExtensionTop(),
            "collapsed task or its extension could not be found at the relocated track coordinates");
    action->trigger();
    paint();
    require(graph->getPlotInfo(hit, &hitStream, &hitCpu, &hitTask) && hitStream == stream && hitCpu == firstCpu && hitTask == -1,
            "expansion did not restore hit-testing of the selected CPU plot");
    QObject::disconnect(watch);
    require(horizontalRange() == range && graph->timePlotLeft() == labelWidth &&
                markers->markerAPos() == taskRow && markers->markerBPos() == data->size() - 1 &&
                view->selectedRow() == selected && view->eventTable()->model()->rowCount() == rowCount && dataUpdates == 0,
            "CPU collapse changed the time window, A/B, Events selection or data visibility");
    qInfo("PASS CPU track collapse: %d default tracks, empty hint, retained CPU selection, exact task hit and anchored scroll", originalCpuCount);
}
#endif

void verifyDenseNativeCpuFilters(KsMainWindow &window)
{
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    auto *view = window.viewPtr();
    auto *table = view->eventTable();
    auto *proxy = qobject_cast<QAbstractProxyModel *>(table->model());
    kshark_context *context = nullptr;
    require(proxy && data->size() >= 1000000 && proxy->rowCount() == data->size() &&
                kshark_instance(&context) && context->n_streams == 1,
            "dense CPU filter needs a million visible rows in one stream");
    const int stream = data->rows()[0]->stream_id;
    const int cpuCount = context->stream[stream]->n_cpus;
    require(cpuCount >= 16, "the dense native CPU fixture needs at least 16 CPUs");
    const int cpuToHide = cpuCount - 1;
    int hiddenRows = 0, lastVisible = -1;
    int taskToHide = data->rows()[0]->pid, taskRows = 0;
    for (int row = 0; row < data->size(); ++row) {
        const auto *entry = data->rows()[row];
        if (entry->cpu == cpuToHide)
            ++hiddenRows;
        else
            lastVisible = row;
        if (entry->pid == taskToHide)
            ++taskRows;
    }
    require(hiddenRows > 0 && lastVisible >= 0 && taskRows > 0 && taskRows < data->size(),
            "the dense CPU fixture needs both matching and remaining rows");
    const auto findCpu = [&](int cpu) {
        return kshark_find_data_collection(context->collections, KsUtils::matchCPUVisible, stream, &cpu, 1);
    };
    const auto checkIntervals = [&] {
        checkNativeCpuIntervals(context, data, stream);
    };
    for (int cpu = 0; cpu < cpuCount; ++cpu)
        require(findCpu(cpu) && findCpu(cpu)->size > 0, "the fixture must preindex every recorded CPU");
    checkIntervals();
    window.showTraceDetailsTab(view);
    window.revealTraceRow(lastVisible);
    QApplication::processEvents();
    const auto *histogram = window.graphPtr()->glPtr()->model()->histo();
    const auto range = std::make_pair(histogram->min, histogram->max);
    QElapsedTimer timer;
    QVector<double> hideTimes, clearTimes, taskTimes, taskClearTimes;
    for (int trial = 0; trial < 5; ++trial) {
        timer.start();
        data->applyNegCPUFilter(stream, {cpuToHide});
        QApplication::processEvents();
        hideTimes.push_back(timer.nsecsElapsed() / 1.e6);
        require(proxy->rowCount() == data->size() - hiddenRows && view->selectedRow() == lastVisible &&
                    proxy->mapToSource(proxy->index(proxy->rowCount() - 1, 0)).row() == lastVisible,
                "native CPU filter lost rows or replaced the selected event");
        require(!findCpu(cpuToHide) || findCpu(cpuToHide)->size == 0,
                "hidden CPU retained a nonempty visible index");
        timer.restart();
        data->clearAllFilters();
        QApplication::processEvents();
        clearTimes.push_back(timer.nsecsElapsed() / 1.e6);
        require(proxy->rowCount() == data->size() && findCpu(cpuToHide) && findCpu(cpuToHide)->size > 0 &&
                    std::make_pair(histogram->min, histogram->max) == range,
                "clearing the native CPU filter did not restore the rows and index");
        timer.restart();
        data->applyNegTaskFilter(stream, {taskToHide});
        QApplication::processEvents();
        taskTimes.push_back(timer.nsecsElapsed() / 1.e6);
        require(proxy->rowCount() == data->size() - taskRows && std::make_pair(histogram->min, histogram->max) == range,
                "filtering a task across CPUs changed the timeline range or event count");
        timer.restart();
        data->clearAllFilters();
        QApplication::processEvents();
        taskClearTimes.push_back(timer.nsecsElapsed() / 1.e6);
        require(proxy->rowCount() == data->size() && view->selectedRow() == lastVisible,
                "clearing the native task filter did not restore the rows and reading selection");
    }
    data->applyNegCPUFilter(stream, {cpuToHide});
    checkIntervals();
    data->applyNegTaskFilter(stream, {taskToHide});
    checkIntervals();
    data->clearAllFilters();
    checkIntervals();
    const auto median = [](QVector<double> &values) {
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    qInfo("PASS dense native CPU filters: %zd rows on %d CPUs; hide CPU/clear %.1f/%.1f ms, "
          "hide task/clear %.1f/%.1f ms (p50)", data->size(), cpuCount,
          median(hideTimes), median(clearTimes), median(taskTimes), median(taskClearTimes));
}

void verifyDenseLocalEventFilters(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    auto *view = window.viewPtr();
    auto *table = view->eventTable();
    auto *proxy = qobject_cast<QAbstractProxyModel *>(table->model());
    auto *cpu = view->findChild<QComboBox *>(QStringLiteral("trace-events-cpu"));
    auto *type = view->findChild<QComboBox *>(QStringLiteral("trace-events-type"));
    require(proxy && cpu && type && data->size() >= 1000000 && proxy->rowCount() == data->size(),
            "dense local filters need a million initially visible rows and both dropdowns");
    const int cpuIndex = cpu->findData(1);
    const int typeIndex = type->findText(QStringLiteral("sched/sched_switch"));
    require(cpuIndex > 0 && typeIndex > 0, "fixture must have CPU 1 and sched_switch events");
    int switchId = -1;
    for (ssize_t row = 0; row < data->size() && switchId < 0; ++row) {
        const auto *entry = data->rows()[row];
        auto representative = *entry;
        representative.visible |= KS_PLUGIN_UNTOUCHED_MASK;
        char *name = kshark_get_event_name(&representative);
        if (name && QString::fromUtf8(name) == QStringLiteral("sched/sched_switch"))
            switchId = entry->event_id;
        free(name);
    }
    require(switchId >= 0, "fixture has no sched_switch ID");

    struct Visible {
        int count = 0;
        int first = -1;
        int last = -1;
        QVector<QPair<int, int>> probes;
        void add(int row)
        {
            if (count < 1024 || count % 4093 < 3)
                probes.append(qMakePair(count, row));
            if (!count++)
                first = row;
            last = row;
        }
    } allRows, cpuRows, typeRows, bothRows;
    for (int row = 0; row < data->size(); ++row) {
        const auto *entry = data->rows()[row];
        allRows.add(row);
        if (entry->cpu == 1)
            cpuRows.add(row);
        if (entry->event_id == switchId) {
            typeRows.add(row);
            if (entry->cpu == 1)
                bothRows.add(row);
        }
    }
    require(bothRows.count > 10000 && cpuRows.count < allRows.count && typeRows.count < allRows.count,
            "dense local filters need a meaningful intersection and rows hidden by either choice");
    window.showTraceDetailsTab(view);
    window.revealTraceRow(bothRows.last);
    QApplication::processEvents();
    const auto *histogram = window.graphPtr()->glPtr()->model()->histo();
    auto *markers = window.traceMarkers();
    const auto range = std::make_pair(histogram->min, histogram->max);
    const auto markerRows = std::make_pair(markers->markerAPos(), markers->markerBPos());
    QElapsedTimer timer;
    const auto measure = [&](QComboBox *combo, int index, const Visible &expected) {
        timer.start();
        combo->setCurrentIndex(index);
        QApplication::processEvents();
        const double elapsed = timer.nsecsElapsed() / 1.e6;
        require(proxy->rowCount() == expected.count && table->verticalHeader()->count() == expected.count &&
                proxy->mapToSource(proxy->index(0, 0)).row() == expected.first &&
                proxy->mapToSource(proxy->index(expected.count - 1, 0)).row() == expected.last &&
                view->selectedRow() == bothRows.last,
                "dense dropdown filter changed event geometry, original rows or selection");
        require(std::make_pair(histogram->min, histogram->max) == range &&
                std::make_pair(markers->markerAPos(), markers->markerBPos()) == markerRows,
                "dense dropdown filter moved the timeline or A/B");
        for (const auto &probe : expected.probes) {
            const auto filtered = proxy->index(probe.first, 0);
            const auto original = proxy->sourceModel()->index(probe.second, 0);
            require(proxy->mapToSource(filtered) == original && proxy->mapFromSource(original) == filtered,
                    "dense filter did not round-trip an exact event across mapping boundaries");
        }
        return elapsed;
    };
    const auto coldType = measure(type, typeIndex, typeRows);
    measure(type, 0, allRows);
    const auto coldCpu = measure(cpu, cpuIndex, cpuRows);
    const auto coldBoth = measure(type, typeIndex, bothRows);
    measure(type, 0, cpuRows);
    measure(cpu, 0, allRows);
    qInfo("Dense local Events first use: standalone type %.1f ms, standalone CPU %.1f ms, add type to CPU %.1f ms",
          coldType, coldCpu, coldBoth);

    QVector<double> cpuOn, cpuOff, typeOn, typeOff, bothOn, bothOff;
    for (int trial = 0; trial < 7; ++trial) {
        cpuOn.append(measure(cpu, cpuIndex, cpuRows));
        bothOn.append(measure(type, typeIndex, bothRows));
        bothOff.append(measure(cpu, 0, typeRows));
        typeOff.append(measure(type, 0, allRows));
        typeOn.append(measure(type, typeIndex, typeRows));
        typeOff.append(measure(type, 0, allRows));
        cpuOn.append(measure(cpu, cpuIndex, cpuRows));
        cpuOff.append(measure(cpu, 0, allRows));
    }
    const auto median = [](QVector<double> &values) {
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    qInfo("PASS dense local Events filters: %zd rows; CPU apply/clear %.1f/%.1f ms, "
          "type apply/clear %.1f/%.1f ms, add type to CPU/remove CPU %.1f/%.1f ms (warm p50)",
          data->size(), median(cpuOn), median(cpuOff), median(typeOn), median(typeOff),
          median(bothOn), median(bothOff));

    table->clearSelection();
    const auto checkReadingPosition = [&](QComboBox *combo, int index, auto accepts) {
        int originalTop = data->size() / 2;
        while (originalTop < data->size() && accepts(*data->rows()[originalTop]))
            ++originalTop;
        int nextVisible = originalTop + 1;
        while (nextVisible < data->size() && !accepts(*data->rows()[nextVisible]))
            ++nextVisible;
        require(nextVisible < data->size(), "fixture has no later visible event for the reading-position test");
        view->setTopRow(originalTop);
        QApplication::processEvents();
        require(table->rowAt(0) == originalTop && view->selectedRow() < 0,
                "failed to set the reference scroll position without selecting an event");
        combo->setCurrentIndex(index);
        QApplication::processEvents();
        require(proxy->mapToSource(proxy->index(table->rowAt(0), 0)).row() == nextVisible && view->selectedRow() < 0 &&
                !proxy->mapFromSource(proxy->sourceModel()->index(originalTop, 0)).isValid(),
                "filtering did not hide the original row and keep the nearest reading position");
        combo->setCurrentIndex(0);
        QApplication::processEvents();
        require(table->rowAt(0) == nextVisible && view->selectedRow() < 0,
                "clearing a filter lost the reading position without selection");
    };
    checkReadingPosition(cpu, cpuIndex, [](const kshark_entry &entry) { return entry.cpu == 1; });
    checkReadingPosition(type, typeIndex, [switchId](const kshark_entry &entry) { return entry.event_id == switchId; });
}

void verifyEventCpuFilter(KsMainWindow &window, const QString &file)
{
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    auto *view = window.viewPtr();
    auto *proxy = qobject_cast<QAbstractProxyModel *>(view->eventTable()->model());
    auto *cpu = view->findChild<QComboBox *>(QStringLiteral("trace-events-cpu"));
    auto *bar = view->findChild<QWidget *>(QStringLiteral("trace-events-search"));
    auto *preview = view->findChild<QLabel *>(QStringLiteral("trace-filtered-event-title"));
    require(proxy && bar && cpu && preview && cpu->findData(0) > 0 && cpu->findData(1) > 0,
            "fixture must expose recorded CPUs 0 and 1 in the Events dropdown");
    const auto *histogram = window.graphPtr()->glPtr()->model()->histo();
    const auto range = [&] { return std::make_pair(histogram->min, histogram->max); };
    const auto checkRows = [&](int filter) {
        int visible = 0;
        for (int row = 0; row < data->size(); ++row) {
            const auto *entry = data->rows()[row];
            if ((entry->visible & KS_TEXT_VIEW_FILTER_MASK) && (filter < 0 || entry->cpu == filter))
                require(proxy->mapToSource(proxy->index(visible++, 0)).row() == row, "CPU filter changed original row mapping");
        }
        require(proxy->rowCount() == visible, "CPU filter exposed extra rows");
    };
    window.showTraceDetailsTab(view);
    window.resize(640, window.height());
    QApplication::processEvents();
    require(cpu->isVisible() && bar->rect().contains(QRect(cpu->mapTo(bar, QPoint()), cpu->size())),
            "narrow Events search clipped the CPU filter");
    const auto last = data->size() - 1;
    const auto cpuOne = std::find_if(data->rows(), data->rows() + data->size(),
        [](const auto *entry) { return entry->cpu == 1 && entry->event_id >= 0; }) - data->rows();
    require(data->rows()[0]->cpu == 0 && cpuOne < data->size(), "expected an initial CPU 0 event and a recorded CPU 1 event");
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(last, DualMarkerState::B);
    view->revealRow(0);
    const auto before = range();
    auto *search = bar->findChild<QLineEdit *>();
    auto *count = bar->findChild<QLabel *>(QStringLiteral("trace-event-search-count"));
    require(search && count, "missing search controls");
    eventSearchCombos(bar).front()->setCurrentText(QStringLiteral("#"));
    eventSearchCombos(bar).back()->setCurrentText(QStringLiteral("full match"));
    search->setText(QStringLiteral("0"));
    require(QMetaObject::invokeMethod(search, "returnPressed"), "could not start an Events search");
    const auto clickCpu = [&](int id) { clickComboItem(cpu, cpu->findData(id)); };
    clickCpu(1);
    checkRows(1);
    require(view->selectedRow() < 0 && preview->isVisible() && preview->text().contains(QStringLiteral("#0")) &&
            count->text().isEmpty() && search->text() == QStringLiteral("0"),
            "filtering did not preview the exact original row or clear old matches");
    require(QMetaObject::invokeMethod(search, "returnPressed"), "could not search the filtered CPU");
    waitFor([&] { return count->text() == QStringLiteral("No matches"); }, "search returned an event from another CPU");
    clickCpu(-1);
    require(view->selectedRow() == 0 && !preview->isVisible(), "reset did not restore the original row");
    clickCpu(1);
    view->revealRow(cpuOne);
    require(view->selectedRow() == cpuOne, "visible CPU row could not be selected");
    const auto *entry = data->rows()[cpuOne];
    data->applyNegEventFilter(entry->stream_id, {entry->event_id});
    checkRows(1);
    require(view->selectedRow() < 0 && preview->isVisible(), "combined filters did not preview the hidden event");
    clickCpu(-1);
    checkRows(-1);
    require(view->selectedRow() < 0 && preview->isVisible(), "clearing CPU also cleared the native event filter");
    data->clearAllFilters();
    require(view->selectedRow() == cpuOne && range() == before && window.traceMarkers()->markerAPos() == 0 &&
            window.traceMarkers()->markerBPos() == last, "CPU filtering moved the timeline or markers");
    clickCpu(1);
    window.loadDataFile(file);
    require(cpu->currentData().toInt() == -1 && proxy->rowCount() == data->size(), "a CPU filter survived trace reload");
    qInfo("PASS Events CPU filter: narrow layout, mouse selection, exact mapping, search, preview, native filters and reload");
}

void verifyEventTypeFilter(KsMainWindow &window, const QString &file)
{
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    auto *view = window.viewPtr();
    auto *proxy = qobject_cast<QAbstractProxyModel *>(view->eventTable()->model());
    auto *cpu = view->findChild<QComboBox *>(QStringLiteral("trace-events-cpu"));
    auto *types = view->findChild<QComboBox *>(QStringLiteral("trace-events-type"));
    auto *bar = view->findChild<QWidget *>(QStringLiteral("trace-events-search"));
    auto *preview = view->findChild<QLabel *>(QStringLiteral("trace-filtered-event-title"));
    require(proxy && cpu && types && bar && preview, "missing Events filter UI");
    const auto initialSize = data->size();
    window.appendDataFile(file + QStringLiteral(".other.dat"));
    require(data->size() > initialSize, "expected a second trace stream");
    window.showTraceDetailsTab(view);
    window.resize(640, window.height());
    QApplication::processEvents();
    for (auto *filter : {cpu, types})
        require(filter->isVisible() && bar->rect().contains(QRect(filter->mapTo(bar, QPoint()), filter->size())),
                "narrow Events clipped a filter");

    const QString entryType = QStringLiteral("ftrace/funcgraph_entry");
    const QString exitType = QStringLiteral("ftrace/funcgraph_exit");
    const QString otherEntry = QStringLiteral("ftrace/fgraph_retaddr_entry");
    require(types->count() == 4 && types->findData(entryType) > 0 && types->findData(exitType) > 0 &&
            types->findData(otherEntry) > 0, "event catalog did not group the common type across streams");
    const auto cols = eventSearchCombos(bar);
    const int eventCol = cols.front()->findText(QStringLiteral("Event"));
    const auto *source = proxy->sourceModel();
    const auto nameAt = [&](int row) { return source->index(row, eventCol).data().toString(); };
    const auto checkRows = [&](const QString &type, int cpuId) {
        int visible = 0;
        QSet<int> streams;
        for (int row = 0; row < data->size(); ++row) {
            const auto *entry = data->rows()[row];
            if ((entry->visible & KS_TEXT_VIEW_FILTER_MASK) && (type.isEmpty() || nameAt(row) == type) &&
                (cpuId < 0 || entry->cpu == cpuId)) {
                require(proxy->mapToSource(proxy->index(visible++, 0)).row() == row, "type filter output the wrong original row");
                streams.insert(entry->stream_id);
            }
        }
        require(visible > 0 && proxy->rowCount() == visible, "type filter did not retain exactly the matching rows");
        return streams.size();
    };
    int selected = 0;
    while (selected < data->size() && nameAt(selected) != otherEntry)
        ++selected;
    require(selected < data->size(), "expected an entry from the appended trace");
    view->revealRow(selected);
    clickComboItem(types, types->findData(entryType));
    require(checkRows(entryType, -1) == 1 && preview->isVisible() && view->selectedRow() < 0,
            "filter included another stream with a historically reused event ID or lost the hidden-event preview");
    clickComboItem(cpu, cpu->findData(1));
    checkRows(entryType, 1);
    clickComboItem(types, types->findData(exitType));
    checkRows(exitType, 1);
    clickComboItem(cpu, cpu->findData(-1));
    require(checkRows(exitType, -1) == 2, "common event name did not match across both streams");
    clickComboItem(types, 0);
    require(view->selectedRow() == selected && !preview->isVisible(), "clearing the type did not restore the precise selection");
    clickComboItem(types, types->findData(otherEntry));
    checkRows(otherEntry, -1);
    clickComboItem(cpu, cpu->findData(1));
    require(proxy->rowCount() == 0 && view->eventTable()->verticalHeader()->count() == 0 &&
            proxy->headerData(eventCol, Qt::Horizontal).toString() == QStringLiteral("Event") &&
            !proxy->mapFromSource(source->index(selected, 0)).isValid() && preview->isVisible(),
            "empty intersection lost the column headers or did not preview the selected event");
    clickComboItem(cpu, 0);
    require(view->selectedRow() == selected && !preview->isVisible(),
            "clearing the empty intersection did not restore the selected event");

    auto *show = view->findChild<QPushButton *>(QStringLiteral("trace-filtered-event-reveal"));
    auto *search = bar->findChild<QLineEdit *>();
    require(show && search, "missing filtered event recovery controls");
    const auto findCallOnCpu = [&](int cpuId) {
        for (int row = 0; row < data->size(); ++row)
            if (data->rows()[row]->cpu == cpuId && nameAt(row) == entryType)
                return row;
        return -1;
    };
    const auto cpuZeroCall = findCallOnCpu(0), cpuOneCall = findCallOnCpu(1);
    require(cpuZeroCall >= 0 && cpuOneCall >= 0, "fixture needs entries on both CPUs");
    auto *markers = window.traceMarkers();
    const auto lastRow = data->size() - 1;
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(lastRow, DualMarkerState::B);
    const auto *histo = window.graphPtr()->glPtr()->model()->histo();
    const auto range = std::make_pair(histo->min, histo->max);
    search->setText(QStringLiteral("preserved search"));
    const auto checkPreview = [&] (bool cpuHidden, bool typeHidden, bool nativeHidden) {
        require(preview->isVisible() && view->selectedRow() < 0 &&
                preview->text().contains(QStringLiteral("CPU filter")) == cpuHidden &&
                preview->text().contains(QStringLiteral("event type filter")) == typeHidden &&
                preview->text().contains(QStringLiteral("native event filters")) == nativeHidden &&
                show->isVisible() == (!nativeHidden && (cpuHidden || typeHidden)),
                "hidden event preview reported the wrong blockers or recovery action");
        if (show->isVisible()) {
            const auto *banner = preview->parentWidget();
            require(banner->rect().contains(QRect(show->mapTo(banner, QPoint()), show->size())),
                    "narrow preview clipped the recovery action");
        }
    };
    clickComboItem(types, types->findData(entryType));
    clickComboItem(cpu, cpu->findData(1));
    view->revealRow(cpuZeroCall);
    checkPreview(true, false, false);
    show->click();
    require(view->selectedRow() == cpuZeroCall && cpu->currentData().toInt() == -1 && types->currentData() == entryType,
            "revealing a CPU-hidden row cleared its unrelated type filter");
    clickComboItem(cpu, cpu->findData(1));
    clickComboItem(types, types->findData(exitType));
    view->revealRow(cpuOneCall);
    checkPreview(false, true, false);
    show->click();
    require(view->selectedRow() == cpuOneCall && cpu->currentData().toInt() == 1 && types->currentIndex() == 0,
            "revealing a type-hidden row cleared its unrelated CPU filter");
    clickComboItem(types, types->findData(exitType));
    view->revealRow(cpuZeroCall);
    checkPreview(true, true, false);
    auto *store = const_cast<KsDataStore *>(data);
    const auto *target = data->rows()[cpuZeroCall];
    store->applyNegEventFilter(target->stream_id, {target->event_id});
    checkPreview(true, true, true);
    clickComboItem(types, types->findData(entryType));
    require(proxy->rowCount() == 0, "switching back to a cached filter exposed rows hidden by a native filter");
    clickComboItem(types, types->findData(exitType));
    checkPreview(true, true, true);
    store->clearAllFilters();
    checkPreview(true, true, false);
    show->click();
    require(view->selectedRow() == cpuZeroCall && !preview->isVisible() && cpu->currentData().toInt() == -1 &&
            types->currentIndex() == 0 && search->text() == QStringLiteral("preserved search") &&
            std::make_pair(histo->min, histo->max) == range && markers->markerAPos() == 0 && markers->markerBPos() == lastRow,
            "revealing a row hidden by both local filters lost the row, search settings, view, or markers");
    qInfo("PASS Events preview: exact filter reasons and recovery, native filter protection, and preserved A/B");
    const auto unfilteredRows = proxy->rowCount();
    const auto filteredStream = target->stream_id;
    const auto filteredEvent = target->event_id;
    store->applyNegEventFilter(filteredStream, {filteredEvent});
    const auto filteredRows = proxy->rowCount();
    require(filteredRows < unfilteredRows && types->findData(entryType) > 0,
            "native filtering lost a recorded type from the Events menu");
    store->setClockOffset(filteredStream, 1000000);
    checkRows({}, -1);
    require(proxy->rowCount() == filteredRows && types->findData(entryType) > 0,
            "clock offset lost the recorded type or a native visibility filter");

    QTemporaryDir sessionDir;
    kshark_context *context = nullptr;
    require(sessionDir.isValid() && kshark_instance(&context), "could not prepare filtered session");
    const auto sessionFile = sessionDir.filePath(QStringLiteral("events.json"));
    KsSession session;
    session.saveDataStreams(context);
    session.saveGraphs(context, *window.graphPtr());
    session.saveDualMarker(markers);
    session.exportToFile(sessionFile);
    window.loadSession(sessionFile);
    checkRows({}, -1);
    require(proxy->rowCount() == filteredRows && types->findData(entryType) > 0 &&
                types->findData(otherEntry) > 0,
            "restoring a filtered session did not restore the recorded types and text visibility");
    store->clearAllFilters();
    require(proxy->rowCount() == unfilteredRows, "native visibility did not recover after session restore");
    window.showTraceDetailsTab(view);
    clickComboItem(types, types->findData(otherEntry));
    window.loadDataFile(file);
    require(types->currentIndex() == 0 && types->findData(otherEntry) < 0 && proxy->rowCount() == initialSize,
            "stale event types or selection survived loading a new trace");
    qInfo("PASS Events type filter: per-stream IDs, CPU intersection, preview, clock offset, filtered session and reload");
}

void verifyWaitCallNavigation(KsMainWindow &window, const QString &file, bool childActive)
{
    const auto *data = window.traceDataStore();
    const ssize_t out = childActive ? 2 : 3, childReturn = childActive ? 3 : 2;
    constexpr ssize_t wake = 5, in = 6;
    const ssize_t call = childActive ? 1 : 0;
    require(data->size() == 8 && data->rows()[out]->ts == data->rows()[childReturn]->ts,
            "fixture must tie the switch-out timestamp to the child return");
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    require(details, "wait-to-call navigation needs Selection Details");
    auto *title = details->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    auto *badge = details->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-badge"));
    auto *wait = details->findChild<QTextBrowser *>(QStringLiteral("funcgraph-wait-details-text"));
    auto *events = details->findChild<QTextBrowser *>(QStringLiteral("funcgraph-wait-details-events"));
    auto *context = details->findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-context"));
    auto *overview = details->findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    auto *back = details->findChild<QToolButton *>(QStringLiteral("funcgraph-call-stack-back"));
    auto *phaseBar = details->findChild<QWidget *>(QStringLiteral("funcgraph-wait-phase-bar"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    require(title && badge && wait && events && context && overview && back && phaseBar && depth,
            "missing wait-to-call inspection controls");
    auto *markers = window.traceMarkers();
    window.markEntry(out, DualMarkerState::A);
    window.markEntry(in, DualMarkerState::B);
    inspectFromEvents(window, wake, QStringLiteral("funcgraph-inspect-wait"));
    const auto name = childActive ? QStringLiteral("child") : QStringLiteral("root");
    waitFor([&] { return wait->isVisible() && wait->toPlainText().contains(QStringLiteral("Call at switch-out\n") + name); },
            "the wait did not link to the deepest call still active in record order");
    require(badge->text() == QStringLiteral("Woken · runnable"), "the wake event did not select the runnable phase");
    clickTraceLink(events, QStringLiteral("trace-event:%1").arg(in));
    require(window.viewPtr()->selectedRow() == in, "the related switch-in event was not selected");
    window.showTraceDetailsTab(details);
    if (childActive)
        depth->setCurrentIndex(depth->findData(1));
    auto *graph = window.graphPtr()->glPtr();
    auto *scrollArea = window.graphPtr()->findChild<QScrollArea *>();
    auto *returnView = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-return-view"));
    auto *splitter = qobject_cast<QSplitter *>(window.graphPtr()->parentWidget());
    require(scrollArea && returnView && splitter, "missing wait navigation view controls");
    splitter->setSizes({splitter->height() - 180, 180});
    showRange(graph, data->rows()[wake]->ts - 3, data->rows()[in]->ts + 4);
    const auto *histo = graph->model()->histo();
    auto *timelineScroll = scrollArea->verticalScrollBar();
    timelineScroll->setValue(0);
    const auto range = std::make_pair(histo->min, histo->max);
    require(range.first > data->rows()[call]->ts && range.second >= data->rows()[in]->ts,
            "the wait viewport must include the selected event but exclude the call entry");
    const bool hadViewReturn = returnView->isVisible();
    const auto target = QStringLiteral("trace-call:%1").arg(call);
    const int readingScroll = clickTraceLink(wait, target);
    require(title->text() == name && window.viewPtr()->selectedRow() == call && back->isVisible() &&
            back->accessibleName() == QStringLiteral("Back to wait") && readingScroll > 0 &&
            range != std::make_pair(histo->min, histo->max), "the wait link did not move to the off-screen call from a scrolled summary");
    require(!phaseBar->isVisible(), "wait phase controls remained visible in function details");
    if (childActive) {
        require(depth->currentData().toInt() == 1 && window.statusBar()->currentMessage().contains(QStringLiteral("filter hides")),
                "opening the filtered switch-out call unexpectedly changed filters");
        overview->setCurrentWidget(context);
        clickTraceLink(context, QStringLiteral("trace-call:0"));
        require(title->text() == QStringLiteral("root") && back->accessibleName() == QStringLiteral("Back to previous call"),
                "the existing call trail did not take precedence over Back to wait");
        back->click();
        require(title->text() == name && back->isVisible() && back->accessibleName() == QStringLiteral("Back to wait"),
                "returning from a parent call lost the original wait");
    }
    window.activateWindow();
    QApplication::processEvents();
    back->setFocus(Qt::OtherFocusReason);
    require(back->hasFocus(), "could not focus Back to wait");
    QTest::keyClick(back, Qt::Key_Space);
    require(wait->isVisible() && phaseBar->isVisible() && badge->text() == QStringLiteral("Woken · runnable") && back->isHidden() &&
            window.viewPtr()->selectedRow() == in && markers->markerAPos() == out && markers->markerBPos() == in,
            "Back to wait changed the phase, exact event or markers");
    require(range == std::make_pair(histo->min, histo->max) && timelineScroll->value() == 0,
            "Back to wait did not restore the timeline viewport");
    require(returnView->isVisible() == hadViewReturn, "the wait call detour changed Back to view availability");
    require(wait->verticalScrollBar()->value() == readingScroll && wait->hasFocus(),
            "Back to wait did not restore the reading position and focus");
    clickTraceLink(wait, target);
    require(back->isVisible(), "the wait was not linked after returning");
    window.loadDataFile(file);
    require(back->isHidden(), "loading a trace left a stale Back to wait action");
    qInfo("PASS wait-to-call navigation: %s at tied switch-out, exact phase, event, viewport and reading position", qPrintable(name));
}
#endif

void verifyDetailsSizing(KsMainWindow &window)
{
    auto *details = window.findChild<QWidget *>(QStringLiteral("trace-details"));
    auto *toggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
    auto *tabs = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
    auto *traceGraph = window.graphPtr();
    auto *splitter = qobject_cast<QSplitter *>(traceGraph->parentWidget());
    auto *ruler = traceGraph->findChild<QWidget *>(QStringLiteral("trace-time-ruler"));
    require(splitter && details && toggle && tabs && ruler && ruler->isVisible(), "missing timeline or details controls");
    QApplication::processEvents();
    const auto availableHeight = [&] { return splitter->height() - splitter->handleWidth(); };
    const auto initialHeight = availableHeight();
    require(details->height() * 5 <= initialHeight * 2, "a sparse trace should reserve most height for the timeline");
    const auto layoutOccupiesSplitter = [&] { return qAbs(traceGraph->height() + details->height() - availableHeight()) <= 1; };
    require(layoutOccupiesSplitter(), "the timeline and details do not fill the splitter");

    const int targetHeight = initialHeight * 3 / 5;
    splitter->setSizes({initialHeight - targetHeight, targetHeight});
    QApplication::processEvents();
    const int manualHeight = details->height();
    require(qAbs(manualHeight - targetHeight) <= 1, "the details pane rejected an explicit larger height");
    toggle->click();
    QApplication::processEvents();
    const auto collapsedHeight = details->height();
    require(collapsedHeight < manualHeight && !window.viewPtr()->isVisible() && tabs->isVisible() &&
            ruler->isVisible() && layoutOccupiesSplitter(), "collapsed details did not give available space to the timeline");
    toggle->click();
    QApplication::processEvents();
    require(qAbs(details->height() - manualHeight) <= 1, "collapse and expand truncated a manually enlarged height");

    toggle->click();
    window.resize(window.width(), window.height() - 200);
    QApplication::processEvents();
    const int reducedHeight = availableHeight();
    require(initialHeight > reducedHeight && qAbs(details->height() - collapsedHeight) <= 1 && layoutOccupiesSplitter(),
            "resizing while collapsed enlarged the details header");
    toggle->click();
    QApplication::processEvents();
    const auto proportionate = qRound(double(manualHeight) * reducedHeight / initialHeight);
    require(qAbs(details->height() - proportionate) <= 1 && window.viewPtr()->isVisible() && layoutOccupiesSplitter(),
            "reopening did not preserve the details share after resizing");
#ifdef KS_HAS_TRACE_DETAILS_GROW
    auto *grow = window.findChild<QToolButton *>(QStringLiteral("trace-details-grow"));
    require(grow && grow->isVisible(), "missing the expand details control");
    const int regular = reducedHeight / 3;
    splitter->setSizes({reducedHeight - regular, regular});
    QApplication::processEvents();
    const int regularHeight = details->height();
    grow->click();
    require(details->height() > regularHeight && ruler->isVisible(), "expansion did not keep the timeline visible");
    toggle->click();
    require(grow->isHidden() && !grow->defaultAction()->isEnabled(), "expansion shortcut stayed enabled when collapsed");
    toggle->click();
    require(qAbs(details->height() - regularHeight) <= 1 && grow->accessibleName() == QStringLiteral("Expand details"),
            "reopening restored the temporary expanded layout instead of the regular split");
    grow->click();
    window.resize(window.width(), window.height() + 100);
    QApplication::processEvents();
    const int restoredShare = qRound(double(regularHeight) * availableHeight() / reducedHeight);
    grow->click();
    require(qAbs(details->height() - restoredShare) <= 1, "restoring after resizing lost the original details share");
#endif
    qInfo("PASS details sizing: default share on a sparse trace, collapse, manual height and proportional restore");
}

void verifyLatestArgs(KsMainWindow &window)
{
    constexpr int64_t firstRead = 93782298174000;
    const auto *data = window.traceDataStore();
    const kshark_entry *cat = nullptr;
    for (ssize_t row = 0; row < data->size(); ++row) {
        const auto *entry = data->rows()[row];
        if (entry->pid == 4038 && entry->ts >= firstRead - 1000 && entry->ts < firstRead + 1000) {
            cat = entry;
            break;
        }
    }
    require(cat, "cat task not found in the all-options capture");
    expandTask(window, cat);
    auto *graph = window.graphPtr()->glPtr();
    showRange(graph, firstRead - 4000, firstRead + 4000);
    const auto plot = graph->taskExtensionRect();
    QPoint hit;
    for (int column = xAt(graph, firstRead - 500); column < xAt(graph, firstRead + 1700) && hit.isNull(); column += 2) {
        for (int pos = plot.top() + 27; pos < plot.bottom(); pos += 8) {
            const QPoint point(column, pos);
            QToolTip::hideText();
            QHelpEvent hover(QEvent::ToolTip, point, graph->mapToGlobal(point));
            QApplication::sendEvent(graph, &hover);
            if (QToolTip::text().startsWith(QStringLiteral("vfs_read\n"))) {
                hit = point;
                break;
            }
        }
    }
    require(!hit.isNull(), "could not locate a vfs_read slice in the real capture");
    mouse(graph, QEvent::MouseButtonPress, hit);
    mouse(graph, QEvent::MouseButtonRelease, hit);
    auto *summary = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-text"));
    auto *source = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-source"));
    auto *timing = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-context"));
    auto *preset = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-preset"));
    auto *sourceLocation = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-source-location"));
    auto *openOnline = window.findChild<QToolButton *>(QStringLiteral("funcgraph-function-details-source-open-online"));
    auto *columns = window.findChild<QSplitter *>(QStringLiteral("funcgraph-function-details-columns"));
    auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    require(summary && source && timing && preset && sourceLocation && openOnline && columns && tabs,
            "missing real trace details, preset picker or source location");
    waitFor([&] { return preset->findData(QStringLiteral("latest")) >= 0; }, "latest preset was not found");
    preset->setCurrentIndex(preset->findData(QStringLiteral("latest")));
    waitFor([&] { return summary->toPlainText().contains(QStringLiteral("count\n0x340")) &&
                         sourceLocation->accessibleDescription().contains(QStringLiteral("fs/read_write.c:")); },
            "latest preset did not resolve real argument names and source");
    require(summary->toPlainText().contains(QStringLiteral("buf\n0x")) &&
            summary->toPlainText().contains(QStringLiteral("Extra slots (not parameters)")) &&
            !summary->toPlainText().contains(QStringLiteral("slot 4\n")) &&
            !summary->toPlainText().contains(QStringLiteral("arg4")) &&
            source->toPlainText().contains(QStringLiteral("ssize_t vfs_read(")), "missing named arguments or executable source preview");
    require(sourceLocation->isVisible() && sourceLocation->accessibleDescription().contains(QStringLiteral("ksys_read")) &&
            source->extraSelections().size() >= 2 &&
            source->extraSelections().front().cursor.block().text().contains(QStringLiteral("vfs_read(")),
            "default source preview did not highlight the real vfs_read call site");
    const auto callerUrl = source->document()->find(sourceLocation->accessibleDescription()).charFormat().anchorHref();
    require(callerUrl.contains(QStringLiteral("#L")) && openOnline->isEnabled() && openOnline->toolTip() == callerUrl,
            "real call site did not link to the corresponding online line");
    SourceUrlReceiver receiver;
    QDesktopServices::setUrlHandler(QStringLiteral("https"), &receiver, "capture");
    clickSourceLocation(sourceLocation, receiver, callerUrl);
    QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
    const auto callLine = source->extraSelections().front().cursor.block();
    bool linkedCallLine = false;
    for (auto fragment = callLine.begin(); !fragment.atEnd(); ++fragment)
        linkedCallLine |= fragment.fragment().charFormat().anchorHref() == callerUrl;
    require(linkedCallLine, "the highlighted real call line number did not link to the same URL as its caption");
    auto *previousPage = tabs->currentWidget();
    tabs->setCurrentWidget(timing);
    const auto scheduling = timing->toPlainText();
    tabs->setCurrentWidget(previousPage);
    require(QRegularExpression(QStringLiteral("Preempt depth\\n[0-9]+\\n[0-9]+\\nNeed resched\\n(?:Set|Clear)\\n(?:Set|Clear)"))
                .match(scheduling).hasMatch(), "the real vfs_read pair did not resolve recorded scheduling samples");
    require(source->viewport()->rect().intersects(source->cursorRect(source->extraSelections().front().cursor)),
            "the highlighted calling line was not visible in the initial source viewport");
    auto *returnValue = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-return"));
    require(returnValue && returnValue->isVisible() && returnValue->text() == QStringLiteral("0x340"),
            "real return value did not appear above the argument list");
    require(tabs->tabText(0) == QStringLiteral("Arguments") && source->isVisible() &&
            columns->sizes().at(1) > columns->sizes().at(0) * 3 / 2,
            "default desktop layout did not prioritize code without hiding arguments");
    const auto extraSlots = QStringLiteral("trace-arguments:extra");
    const auto beforeSource = source->toPlainText();
    clickTraceLink(summary, extraSlots);
    require(summary->toPlainText().contains(QStringLiteral("slot 4\n0x")) && source->toPlainText() == beforeSource,
            "expanding captured slots should reveal raw values without redrawing the source preview");
    auto *argumentsScroll = summary->verticalScrollBar();
    require(argumentsScroll->maximum() > 0, "expected a scrollable argument list for the real capture");
    const auto pinnedPosition = returnValue->mapToGlobal(QPoint());
    argumentsScroll->setValue(argumentsScroll->maximum());
    require(returnValue->isVisible() && returnValue->mapToGlobal(QPoint()) == pinnedPosition,
            "scrolling the parameters should leave the return value in view");
    clickTraceLink(summary, extraSlots);
    require(!summary->toPlainText().contains(QStringLiteral("slot 4\n")), "extra slots did not collapse");
    argumentsScroll->setValue(0);
    const auto preview = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT");
    if (!preview.isEmpty()) {
        const auto mousePoint = QPoint(hit.x() + 12, hit.y());
        QMouseEvent motion(QEvent::MouseMove, mousePoint, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(graph, &motion);
        QToolTip::hideText();
        QApplication::processEvents();
        require(window.screen()->grabWindow(window.winId()).save(preview), "could not save the screenshot");
    }
    auto *sourcePage = source->parentWidget();
    window.resize(840, window.height());
    waitFor([&] { return tabs->indexOf(sourcePage) >= 0; }, "compact source tab did not appear");
    tabs->setCurrentWidget(sourcePage);
    waitFor([&] { return source->isVisible() && source->width() > window.width() * 3 / 4; },
            "compact source did not use the full width");
    require(source->toPlainText() == beforeSource && returnValue->isVisible(),
            "compact layout lost the source preview or pinned summary");
    if (!preview.isEmpty())
        require(window.screen()->grabWindow(window.winId()).save(preview + QStringLiteral(".compact.png")),
                "could not save the compact screenshot");
    const auto compactSize = window.size();
    const auto inspectedRow = window.viewPtr()->selectedRow();
    const auto inspectedMarks = std::make_pair(window.traceMarkers()->markerAPos(), window.traceMarkers()->markerBPos());
    const auto *shortHistogram = graph->model()->histo();
    const auto inspectedRange = std::make_pair(shortHistogram->min, shortHistogram->max);
    auto *metricCaption = returnValue->parentWidget()->layout()->itemAt(0)->widget();
    const auto callSite = source->extraSelections().front().cursor;
    const auto callSiteVisible = [&] {
        const auto position = source->cursorRect(callSite);
        return position.top() >= 0 && position.bottom() < source->viewport()->height();
    };
    require(callSiteVisible(), "expected the vfs_read call site to be visible in the compact pane");
    window.activateWindow();
    source->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return source->hasFocus(); }, "could not focus source before shortening the window");
    window.resize(compactSize.width(), 640);
    QApplication::processEvents();
    if (!preview.isEmpty()) {
        QTest::qWait(80);
        require(window.screen()->grabWindow(window.winId()).save(preview + QStringLiteral(".short.png")),
                "could not save the short source screenshot");
    }
    qInfo("Short source: %d px of code in a %d px window", source->viewport()->height(), window.height());
    require(metricCaption->geometry().right() < returnValue->geometry().left() &&
            callSiteVisible(),
            "short details did not fit the summary beside its values and leave room for source");
    require(source->hasFocus() && source->toPlainText() == beforeSource &&
            window.viewPtr()->selectedRow() == inspectedRow &&
            std::make_pair(window.traceMarkers()->markerAPos(), window.traceMarkers()->markerBPos()) == inspectedMarks &&
            std::make_pair(shortHistogram->min, shortHistogram->max) == inspectedRange,
            "short details changed focus, source content, trace range, selection or markers");
    window.resize(compactSize);
    QApplication::processEvents();
    auto *sourceScroll = source->verticalScrollBar();
    const int readingScroll = sourceScroll->value();
    sourceScroll->setValue(0);
    require(!callSiteVisible(), "expected the code pane to be scrolled away from the call site");
    window.resize(compactSize.width(), 640);
    QApplication::processEvents();
    require(sourceScroll->value() == 0 && !callSiteVisible(), "resizing returned to a manually scrolled-away call site");
    window.resize(compactSize);
    QApplication::processEvents();
    sourceScroll->setValue(readingScroll);
    qInfo("PASS short details: inline metrics, readable source, stable focus and trace state");
#ifdef KS_HAS_TRACE_DETAILS_GROW
    auto *grow = window.findChild<QToolButton *>(QStringLiteral("trace-details-grow"));
    auto *details = window.findChild<QWidget *>(QStringLiteral("trace-details"));
    auto *ruler = window.graphPtr()->findChild<QWidget *>(QStringLiteral("trace-time-ruler"));
    require(grow && details && ruler && grow->isVisible(), "missing the expand details control");
    const int regularHeight = details->height();
    const int regularCodeHeight = source->viewport()->height();
    const auto *readingHistogram = graph->model()->histo();
    const auto readingRange = std::make_pair(readingHistogram->min, readingHistogram->max);
    const auto selectedRow = window.viewPtr()->selectedRow();
    const auto markers = std::make_pair(window.traceMarkers()->markerAPos(), window.traceMarkers()->markerBPos());
    const auto checkTrace = [&] {
        require(ruler->isVisible() && graph->isVisible() && returnValue->isVisible() && source->isVisible() &&
                source->toPlainText() == beforeSource && window.viewPtr()->selectedRow() == selectedRow &&
                markers == std::make_pair(window.traceMarkers()->markerAPos(), window.traceMarkers()->markerBPos()) &&
                std::make_pair(readingHistogram->min, readingHistogram->max) == readingRange,
                "resizing details changed the timeline, call selection or source tab");
    };
    window.activateWindow();
    source->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return source->hasFocus(); }, "could not focus the source preview");
    QTest::mouseClick(grow, Qt::LeftButton);
    waitFor([&] { return source->viewport()->height() >= regularCodeHeight + 80; },
            "expanding details did not make room for more source");
    require(source->hasFocus() && grow->accessibleName() == QStringLiteral("Restore details height"),
            "expanding details lost source focus or did not offer restoration");
    checkTrace();
    if (!preview.isEmpty()) {
        QTest::qWait(80);
        require(window.screen()->grabWindow(window.winId()).save(preview + QStringLiteral(".expanded.png")),
                "could not save the expanded screenshot");
    }
    qInfo("Source preview height: %d to %d logical pixels", regularCodeHeight, source->viewport()->height());
    QTest::keyClick(source, Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
    waitFor([&] { return qAbs(details->height() - regularHeight) <= 1; }, "shortcut did not restore the details height");
    checkTrace();
    qInfo("PASS expand details: added source space, exact height restore, stable focus and trace selection");
#endif
#if defined(KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN) && defined(KS_HAS_EVENT_TOOLBAR_EXTENSION)
    auto *view = window.viewPtr();
    auto *table = view->eventTable();
    auto *title = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *back = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    const auto launchRow = view->selectedRow();
    require(launchRow >= 0 && title && find && query && back, "missing controls for the real trace round trip");
    window.showTraceDetailsTab(view);
    window.activateWindow();
    table->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return table->hasFocus(); }, "could not focus Events for real call inspection");
    QTest::keyClick(table, Qt::Key_Return);
    waitFor([&] { return back->isVisible() && title->text() == QStringLiteral("vfs_read"); },
            "could not inspect the real vfs_read event");
    find->trigger();
    waitFor([&] { return query->hasFocus(); }, "could not focus Find for the real call");
    const auto callee = QStringLiteral("ext4_file_read_iter");
    const auto exactQuery = QLatin1Char('=') + callee;
    query->setText(exactQuery);
    QTest::keyClick(query, Qt::Key_Return);
    waitFor([&] { return title->text() == callee && view->selectedRow() != launchRow; },
            "Find did not locate the recorded callee");
    const auto *histo = graph->model()->histo();
    const auto range = std::make_pair(histo->min, histo->max);
    QTest::keyClick(query, Qt::Key_Left, Qt::AltModifier);
    require(view->isVisible() && table->hasFocus() && view->selectedRow() == launchRow && back->isHidden() &&
            query->text() == exactQuery && range == std::make_pair(histo->min, histo->max),
            "returning from a real call result did not restore the original row and preserve the Find context");
    qInfo("PASS real cat capture: Events → vfs_read → Find =ext4_file_read_iter → Back to Events");
#endif
    qInfo("PASS latest preset: real cat vfs_read, named arguments, and kernel source preview");
}

void selectOriginalEvent(QWidget *details, const QString &name)
{
    auto *button = details->findChild<QToolButton *>(QStringLiteral("funcgraph-selection-events"));
    require(button && button->isVisible() && button->menu(), "missing Original events menu");
    for (auto *action : button->menu()->actions()) {
        if (action->text() == name) {
            action->trigger();
            return;
        }
    }
    require(false, "expected action not found in Original events menu");
}

#ifdef KS_HAS_EVENT_MENU_EXTENSION
void verifyFilteredOriginalEvent(KsMainWindow &window, const QString &trace)
{
    auto *data = const_cast<KsDataStore *>(window.traceDataStore());
    constexpr ssize_t entry = 71, returned = 72, last = 74;
    require(data->size() > last, "expected the tied Direct Calls fixture");
    const auto stream = data->rows()[entry]->stream_id;
    const auto exitId = data->rows()[returned]->event_id;
    auto *view = window.viewPtr();
    auto *preview = view->findChild<QWidget *>(QStringLiteral("trace-filtered-event"));
    require(preview, "Events has no filtered row preview");
    auto *title = preview->findChild<QLabel *>(QStringLiteral("trace-filtered-event-title"));
    auto *fields = preview->findChild<QLineEdit *>(QStringLiteral("trace-filtered-event-fields"));
    auto *dismiss = preview->findChild<QPushButton *>(QStringLiteral("trace-filtered-event-dismiss"));
    auto *copy = preview->findChild<QPushButton *>(QStringLiteral("trace-filtered-event-copy"));
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    require(title && fields && fields->isReadOnly() && dismiss && details, "missing filtered row preview controls");
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(last, DualMarkerState::B);
    auto *markers = window.traceMarkers();
    auto *table = view->eventTable();
    const auto requestReturn = [&] {
#ifdef KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN
        window.activateWindow();
        waitFor([&] { return window.isActiveWindow(); }, "could not activate the trace window");
#endif
        window.showTraceDetailsTab(details);
        selectOriginalEvent(details, QStringLiteral("Return event"));
        require(view->isVisible() && preview->isVisible() && view->selectedRow() < 0, "did not show the filtered event in Events");
#ifdef KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN
        require(table->hasFocus(), "opening a hidden original event did not focus Events");
#endif
        require(title->text().contains(QStringLiteral("#72")) && fields->text().contains(QStringLiteral("PID: 42")) &&
                fields->text().contains(QStringLiteral("funcgraph_exit")), "the preview did not show the exact original return fields");
        require(!(data->rows()[returned]->visible & KS_TEXT_VIEW_FILTER_MASK) &&
                markers->markerAPos() == 0 && markers->markerBPos() == last, "revealing the event changed filters or A/B");
    };
    data->applyNegEventFilter(stream, {exitId});
    const int filteredCount = table->model()->rowCount();
    inspectFromEvents(window, entry, QStringLiteral("funcgraph-inspect-event"));
    waitFor([&] { return details->isVisible(); }, "could not inspect the visible entry");
    auto *titleLabel = details->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    require(titleLabel, "missing inspected function title");
    const auto inspectedTitle = titleLabel->text();
    requestReturn();
    require(copy && copy->isVisible(), "filtered event preview has no whole-event copy button");
    copy->click();
    const auto copied = QApplication::clipboard()->text();
    require(copied.startsWith(QStringLiteral("Event #72\n")) && copied.contains(QStringLiteral("PID: 42\n")) &&
            copied.contains(QStringLiteral("Timestamp: %1 ns\n").arg(data->rows()[returned]->ts)) &&
            copied.contains(QStringLiteral("funcgraph_exit")) && view->selectedRow() < 0,
            "copying a hidden event did not keep its exact fields and preview state");
    auto *back = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    require(back && back->isVisible() && back->text() == QStringLiteral("Back to Selection Details"),
            "the filtered original event has no return to its inspection");
    auto *tabs = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
    auto *toggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
    auto *navigation = window.findChild<QToolBar *>(QStringLiteral("trace-navigation-tools"));
    auto *markerTools = window.findChild<QToolBar *>(QStringLiteral("trace-marker-tools"));
    auto *markerDelta = window.findChild<QToolBar *>(QStringLiteral("trace-marker-delta"));
    require(tabs && toggle && tabs->count() == 3 && navigation && markerTools && markerDelta, "missing trace navigation controls");
    const auto markerButtons = markerTools->findChildren<QPushButton *>(QString(), Qt::FindDirectChildrenOnly);
    const auto markerLabels = markerTools->findChildren<QLabel *>(QString(), Qt::FindDirectChildrenOnly);
    const auto deltaLabels = markerDelta->findChildren<QLabel *>(QString(), Qt::FindDirectChildrenOnly);
    require(markerButtons.size() == 2 && markerLabels.size() == 2 && deltaLabels.size() == 2,
            "missing A/B buttons, timestamps or delta");
    const auto allMarkerControlsVisible = [&] {
        const auto unclipped = [](const QWidget *widget) {
            return widget->isVisible() && QRegion(widget->rect()).subtracted(widget->visibleRegion()).isEmpty();
        };
        for (const auto *button : markerButtons)
            if (!unclipped(button))
                return false;
        for (const auto *label : markerLabels)
            if (!unclipped(label))
                return false;
        for (const auto *label : deltaLabels)
            if (!unclipped(label))
                return false;
        return true;
    };
    const auto top = [&window](const QWidget *widget) { return widget->mapTo(&window, QPoint()).y(); };
    const auto expandedSize = window.size();
    const auto tabWidths = [&] {
        return std::array<int, 3>{tabs->tabRect(0).width(), tabs->tabRect(1).width(), tabs->tabRect(2).width()};
    };
    QApplication::processEvents();
    const auto naturalWidths = tabWidths();
    const auto deltaText = deltaLabels.back()->text();
    require(!deltaText.isEmpty(), "two recorded markers did not produce a delta");
    require(qAbs(top(navigation) - top(markerTools)) <= 2 && qAbs(top(markerDelta) - top(markerTools)) <= 2 && allMarkerControlsVisible(),
            "wide timeline did not fit all navigation controls on one row");
#ifdef KS_HAS_COMPACT_POINTER_NAVIGATION
    auto *pointer = window.findChild<QWidget *>(QStringLiteral("trace-pointer-tools"));
    auto *pointerTime = pointer ? pointer->findChild<QLabel *>(QStringLiteral("trace-pointer-time")) : nullptr;
    auto *pointerInfo = pointer ? pointer->findChild<QLabel *>(QStringLiteral("trace-pointer-event-info")) : nullptr;
    require(pointerTime && pointerInfo, "missing the pointer timestamp or event summary");
    require(top(pointer) + pointer->height() <= top(navigation), "wide layout did not give pointer info its own row");
    window.resize(840, expandedSize.height());
    waitFor([&] { return qAbs(top(pointer) - top(navigation)) <= 2 && top(markerTools) > top(navigation) && allMarkerControlsVisible(); },
            "medium-width navigation did not share a row with the pointer");
    const auto controlGeometry = std::make_pair(navigation->geometry(), markerTools->geometry());
    auto *hoverGraph = window.graphPtr()->glPtr();
    hoverGraph->found(returned);
    QApplication::processEvents();
    require(pointerTime->isVisible() && !pointerTime->text().isEmpty() && pointerInfo->width() > 0 &&
            pointerInfo->text().contains(QStringLiteral("CPU ")) && pointerInfo->text().contains(QStringLiteral("funcgraph_exit")) &&
            pointerInfo->toolTip().contains(pointerInfo->text().toHtmlEscaped()) &&
            pointerInfo->accessibleDescription() == pointerInfo->text() &&
            controlGeometry == std::make_pair(navigation->geometry(), markerTools->geometry()),
            "hovering did not retain the full event summary or moved timeline controls");
    hoverGraph->notFound(data->rows()[returned]->ts, data->rows()[returned]->stream_id, -1, -1);
    QApplication::processEvents();
    require(pointerInfo->text().isEmpty() && pointerInfo->toolTip().isEmpty() &&
            controlGeometry == std::make_pair(navigation->geometry(), markerTools->geometry()),
            "leaving an event did not clear its summary or moved timeline controls");
#endif
    for (int width : {640, 630, 520}) {
        window.resize(width, expandedSize.height());
        waitFor([&] {
            const bool deltaInRightRow = width == 520 ?
#ifdef KS_HAS_SHARED_TIMELINE_READOUTS
                top(markerDelta) + markerDelta->height() <= top(navigation) :
#else
                top(markerDelta) >= top(markerTools) + markerTools->height() :
#endif
                qAbs(top(markerDelta) - top(markerTools)) <= 2;
            return top(markerTools) >= top(navigation) + navigation->height() && allMarkerControlsVisible() && deltaInRightRow;
        }, "narrow timeline did not place the marker tools and readouts without clipping them");
        require(window.width() == width && tabWidths() == naturalWidths && back->isVisible() && toggle->isVisible() &&
                markers->markerAPos() == 0 && markers->markerBPos() == last && deltaLabels.back()->text() == deltaText,
                "the marker row imposed a minimum width, clipped details tabs or changed A/B readouts");
#ifdef KS_HAS_SHARED_TIMELINE_READOUTS
        if (width == 520) {
            const auto readoutGeometry = std::array{pointer->geometry(), markerDelta->geometry(), markerTools->geometry()};
            require(qAbs(top(pointer) - top(markerDelta)) <= 2 && pointerTime->isVisible() &&
                    pointer->geometry().right() < markerDelta->geometry().left(),
                    "very narrow layout did not share one row between the pointer and delta");
            hoverGraph->found(returned);
            QApplication::processEvents();
            require(!pointerTime->text().isEmpty() && pointerInfo->width() > 0 &&
                    pointerInfo->toolTip().contains(pointerInfo->text().toHtmlEscaped()) &&
                    readoutGeometry == std::array{pointer->geometry(), markerDelta->geometry(), markerTools->geometry()},
                    "hovering changed compact readout geometry or hid the pointer event");
            hoverGraph->notFound(data->rows()[returned]->ts, data->rows()[returned]->stream_id, -1, -1);
        }
#endif
        if (width == 520) {
            waitFor([&] { return back->toolButtonStyle() == Qt::ToolButtonIconOnly && back->toolTip().contains(back->text()) &&
                                 tabs->rect().contains(tabs->tabRect(2)); }, "the return action crowded the details tabs");
        }
    }
    if (const auto screenshot = qEnvironmentVariable("FG_DETAILS_HEADER_SCREENSHOT"); !screenshot.isEmpty()) {
        QEventLoop present;
        QTimer::singleShot(100, &present, &QEventLoop::quit);
        present.exec();
        require(window.screen()->grabWindow(window.winId()).save(screenshot), "could not capture the trace details header");
    }
    window.resize(expandedSize);
    waitFor([&] { return qAbs(top(navigation) - top(markerTools)) <= 2 && qAbs(top(markerDelta) - top(markerTools)) <= 2 &&
                         allMarkerControlsVisible(); },
            "widening the timeline did not restore a single navigation row");
    qInfo("PASS timeline navigation: marker readouts remain visible down to 520 px, with A/B unchanged");
    require(table->model()->rowCount() == filteredCount, "the preview inserted an exception into the filtered table");
    fields->selectAll();
    data->applyNegEventFilter(stream, {exitId});
    require(preview->isVisible() && back->isVisible() && fields->selectedText() == fields->text(),
            "a filter that kept the event hidden reset the preview text selection");
    const auto *histo = window.graphPtr()->glPtr()->model()->histo();
    const auto range = std::make_pair(histo->min, histo->max);
#ifdef KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN
    fields->setFocus();
    require(fields->hasFocus(), "could not focus the hidden event preview");
    QTest::keyClick(fields, Qt::Key_Left, Qt::AltModifier);
#else
    back->click();
#endif
    require(details->isVisible() && back->isHidden() && titleLabel->text() == inspectedTitle &&
            std::make_pair(histo->min, histo->max) == range && markers->markerAPos() == 0 && markers->markerBPos() == last,
            "returning from a hidden event changed the inspection, viewport, or markers");
    window.showTraceDetailsTab(view);
    require(preview->isVisible() && back->isHidden(), "returning changed the event preview or left a stale back action");
    data->clearAllFilters();
    require(preview->isHidden() && view->selectedRow() == returned, "clearing filters did not restore the exact return row");

    data->applyNegEventFilter(stream, {exitId});
    requestReturn();
    dismiss->click();
    data->clearAllFilters();
    require(preview->isHidden() && view->selectedRow() < 0, "dismissed preview reselected a row after clearing filters");

    data->applyNegEventFilter(stream, {exitId});
    requestReturn();
    table->selectRow(0);
    require(preview->isHidden() && view->selectedRow() == 0, "choosing another event did not dismiss the preview");
    requestReturn();
    window.loadDataFile(trace);
    require(preview->isHidden() && back->isHidden() && fields->text().isEmpty(),
            "trace reload kept an original event or return path from the old data");
    qInfo("PASS filtered Original events: exact preview, unchanged filters/A/B, restoration, dismissal and reload");
}
#endif

void verifyFunctionDetails(KsMainWindow &window, const QString &file, bool recorded, bool testPreset, bool testScheduling)
{
    const auto *data = window.traceDataStore();
    std::vector<ssize_t> taskRows;
    for (ssize_t row = 0; row < data->size(); ++row)
        if (data->rows()[row]->pid == 42)
            taskRows.push_back(row);
    require(taskRows.size() == 4, "expected two calls for task 42");
    const auto rootEntry = taskRows[0], childEntry = taskRows[1], childExit = taskRows[2], rootExit = taskRows[3];
    auto *tabs = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
    auto *toggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
    auto *text = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-text"));
    auto *returnValue = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-return"));
    auto *source = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-source"));
    auto *stack = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-stack"));
    auto *context = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-context"));
    auto *title = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    auto *summary = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details-summary"));
    auto *badge = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-badge"));
    auto *task = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-task"));
    auto *cpu = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-cpu"));
    auto *elapsed = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-elapsed"));
    auto *depth = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-depth"));
    auto *overviewTabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-overview-tabs"));
    auto *sourceTabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-function-details-source-tabs"));
    auto *columns = window.findChild<QSplitter *>(QStringLiteral("funcgraph-function-details-columns"));
    require(tabs && toggle && text && returnValue && tabs->count() == 3 && tabs->tabText(2) == QStringLiteral("Selection Details"),
            "Selection Details tab is missing");
    auto *argumentsPage = text->parentWidget();
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    require(details && source && stack && context && title && summary && overviewTabs && sourceTabs &&
            badge && task && cpu && elapsed && depth && columns && tabs->currentIndex() == 0,
            "expected split details and the initial Events tab");
    auto *table = window.viewPtr()->findChild<KsTableView *>();
    const auto *proxy = table ? qobject_cast<QAbstractProxyModel *>(table->model()) : nullptr;
    require(proxy, "expected the raw event list");
    window.markEntry(rootExit, DualMarkerState::B);
    window.markEntry(rootEntry, DualMarkerState::A);
    auto *graph = window.graphPtr()->glPtr();
    const int64_t begin = data->rows()[childEntry]->ts, end = data->rows()[childExit]->ts;
    expandTask(window, data->rows()[childEntry]);
    auto *colors = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-color"));
    require(colors && colors->currentText() == QStringLiteral("Context"), "Context color should be the default");
    const auto childFill = [&](const QImage &image) {
        const auto plot = graph->taskExtensionRect();
        const QPoint point(xAt(graph, begin + (end - begin) / 2), plot.top() + 2 * (plot.height() / 3) + 3);
        return image.pixelColor(point * graph->devicePixelRatioF());
    };
    const auto contextFill = childFill(showRange(graph, begin - 1000, end + 1000));
    require(contextFill.blue() > contextFill.red() && contextFill == childFill(showRange(graph, begin - 1200, end + 1200)),
            "task context should be blue and stable across zoom");
    colors->setCurrentText(QStringLiteral("Function"));
    const auto functionFill = childFill(graph->grabFramebuffer());
    require(functionFill != contextFill && functionFill == childFill(showRange(graph, begin - 1000, end + 1000)),
            "function color did not update or changed across zoom");
    colors->setCurrentText(QStringLiteral("CPU"));
    const auto cpuFill = childFill(graph->grabFramebuffer());
    require(cpuFill != contextFill && cpuFill != functionFill && cpuFill == childFill(showRange(graph, begin - 1200, end + 1200)),
            "CPU color did not update or changed across zoom");
    colors->setCurrentText(QStringLiteral("Context"));
    require(childFill(graph->grabFramebuffer()) == contextFill, "switching back did not restore the OpenGL context color");
    auto *line = graph->findChild<QWidget *>(QStringLiteral("funcgraph-timeline-hover-line"));
    const auto plot = graph->taskExtensionRect();
    const auto point = plot.center();
    const auto hoverAt = [&](const QPoint &position) {
        QMouseEvent motion(QEvent::MouseMove, position, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(graph, &motion);
    };
    hoverAt(point);
    require(line && line->isVisible() && line->x() == point.x(), "hover line not at pointer");
    hoverAt(point + QPoint(15, 0));
    require(line->x() == point.x() + 15, "hover line did not follow pointer");
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(graph, &leave);
    require(line->isHidden(), "hover line remained visible after leaving the graph");
    const auto clickChild = [&](bool resizeBeforeSelection = false) {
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
        if (resizeBeforeSelection)
            window.resize(window.width(), window.height() - 24);
        waitFor([&] { return proxy->mapToSource(table->currentIndex()).row() == childEntry; },
                "slice did not select its raw entry");
        const auto tolerance = (high - low) / 50;
        require(window.traceMarkers()->markerAPos() == rootEntry && window.traceMarkers()->markerBPos() == rootExit &&
                qAbs(histo->min - low) <= tolerance && qAbs(histo->max - high) <= tolerance,
                "slice click moved markers or changed the viewport");
    };

    toggle->click();
    clickChild(true);
    require(!details->isVisible() && !window.viewPtr()->isVisible() && tabs->currentIndex() == 0,
            "slice click forcibly opened the collapsed details panel");
    require(title->text() == QStringLiteral("Selection details") && text->toPlainText().isEmpty() &&
            context->toPlainText().isEmpty() && stack->toPlainText().isEmpty(),
            "selecting a call rendered hidden details while the panel was collapsed");
    window.showTraceDetailsTab(details);
    const auto content = text->toPlainText();
    require(context->document()->isEmpty(), "opening Arguments laid out the hidden Context & Timing page");
    overviewTabs->setCurrentWidget(context);
    const auto timing = context->toPlainText();
    auto *timingScroll = context->verticalScrollBar();
    timingScroll->setValue(timingScroll->maximum() / 2);
    const int timingPosition = timingScroll->value();
    require(stack->document()->isEmpty(), "opening Arguments laid out the hidden stack");
    overviewTabs->setCurrentWidget(stack->parentWidget());
    const auto recordedStack = stack->toPlainText();
    overviewTabs->setCurrentWidget(argumentsPage);
    const auto expectedContext = testScheduling && !recorded ? QStringLiteral("Unknown context") : QStringLiteral("Task");
    require(title->text() == QStringLiteral("child") && task->text().contains(QStringLiteral("PID 42")) &&
            badge->text() == expectedContext && cpu->text() == QStringLiteral("0") &&
            depth->text() == QStringLiteral("1") && elapsed->text() == QStringLiteral("0.209 µs") &&
            timing.contains(QStringLiteral("Recorded parent\nroot")) &&
            timing.contains(QStringLiteral("Elapsed (event timestamps)\n0.209 µs")) &&
            timing.contains(QStringLiteral("Recorded duration (tracer)\n0.209 µs")) &&
            recordedStack.contains(QStringLiteral("0\nroot")) && recordedStack.contains(QStringLiteral("▸ 1\nchild")),
            "details did not show the selected call, measured times, and recorded stack");
    if (testScheduling) {
        require(timing.contains(QStringLiteral("Scheduling samples\nEntry\nReturn")) &&
                timing.contains(QStringLiteral("Event snapshots, not a continuous state.")),
                "scheduling details did not present separate event snapshots");
        if (recorded) {
            require(timing.contains(QStringLiteral("Preempt depth\n3\n0")) &&
                    timing.contains(QStringLiteral("Need resched\nSet\nClear")) &&
                    timing.contains(QStringLiteral("Preempt resched\nClear\nSet")) &&
                    timing.contains(QStringLiteral("Version-dependent flag 0x02\nClear\nSet")) &&
                    timing.contains(QStringLiteral("lazy rescheduling or a legacy IRQ flag")),
                    "scheduling samples swapped events, included the high nibble, or guessed the version-dependent flag");
        } else {
            require(timing.contains(QStringLiteral("Preempt depth\nNot recorded\nNot recorded")) &&
                    timing.contains(QStringLiteral("Need resched\nNot recorded\nNot recorded")) &&
                    timing.contains(QStringLiteral("Preempt resched\nNot recorded\nNot recorded")) &&
                    !timing.contains(QStringLiteral("Version-dependent flag 0x02")),
                    "absent scheduling data should not be reported as zero depth or clear flags");
        }
    }
    require(returnValue->isVisible() && summary->isAncestorOf(returnValue) &&
            returnValue->mapTo(details, QPoint()).y() < text->mapTo(details, QPoint()).y() &&
            content.contains(QStringLiteral("Parameter\nCaptured value (raw)")),
            "captured return value should be visible in the selection summary above the argument table");
    if (recorded) {
        require(timing.contains(QStringLiteral("root+0x8 (0x1008)")) &&
                content.contains(QStringLiteral("arg0\n0x123")) && content.contains(QStringLiteral("arg1\n0x456")) &&
                returnValue->text() == QStringLiteral("0xfffffffffffffffe"), "captured return site, arguments, or return bits are missing");
    } else {
        require(timing.contains(QStringLiteral("Return address\nNot recorded")), "missing return address was not labeled");
        require(content.contains(QStringLiteral("Parameters\nNot recorded")) && returnValue->text() == QStringLiteral("Not recorded"),
                "missing arguments or return value were not labeled");
    }

    tabs->setCurrentIndex(0);
    clickChild();
    waitFor([&] { return details->isVisible() && text->viewport()->height() > 20 && tabs->currentIndex() == 2; },
            "slice did not visibly activate the expanded details panel");
    require(badge->width() == badge->sizeHint().width() && title->width() > title->sizeHint().width(),
            "the context badge should stay compact and leave the available width to the function name");
    require(source->isVisible() && columns->sizes().at(0) > 250 && columns->sizes().at(1) > 250,
            "summary and source preview should both use horizontal space");
    if (!recorded)
        require(source->toPlainText().contains(QStringLiteral("no recorded return address")),
                "a missing return address should not fall back to the callee definition");
    auto *sourcePage = source->parentWidget();
    const int timingRevision = context->document()->revision();
    clickChild();
    require(context->document()->revision() == timingRevision,
            "reselecting the same invocation rebuilt the hidden Context & Timing page");
    overviewTabs->setCurrentWidget(context);
    require(context->isVisible() && source->isVisible() && returnValue->isVisible(),
            "context should not replace the header or source pane");
    require(context->document()->revision() == timingRevision && context->toPlainText() == timing &&
            timingScroll->value() == timingPosition, "reopening unchanged Context & Timing reset its reading position");
    auto *backToCall = details->findChild<QToolButton *>(QStringLiteral("funcgraph-call-stack-back"));
    require(backToCall && backToCall->isHidden(), "a fresh selection should not have a previous call");
    clickTraceLink(context, QStringLiteral("trace-call:%1").arg(rootEntry));
    require(proxy->mapToSource(table->currentIndex()).row() == rootEntry && title->text() == QStringLiteral("root") &&
            context->isVisible() && source->isVisible() && backToCall->isVisible(),
            "clicking a recorded parent did not update the selection in place");
    backToCall->click();
    require(proxy->mapToSource(table->currentIndex()).row() == childEntry && title->text() == QStringLiteral("child") &&
            context->isVisible() && backToCall->isHidden() &&
            window.traceMarkers()->markerAPos() == rootEntry && window.traceMarkers()->markerBPos() == rootExit,
            "Back did not restore the selected child without changing A/B");
    overviewTabs->setCurrentWidget(stack->parentWidget());
    require(stack->isVisible() && source->isVisible() && summary->isVisible(),
            "call stack should not replace the header or source pane");
    overviewTabs->setCurrentWidget(argumentsPage);
    if (testPreset) {
        auto *preset = details->findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-preset"));
        auto *sourceLocation = sourcePage->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-source-location"));
        auto *copy = sourcePage->findChild<QToolButton *>(QStringLiteral("funcgraph-function-details-source-copy"));
        auto *openOnline = sourcePage->findChild<QToolButton *>(QStringLiteral("funcgraph-function-details-source-open-online"));
        auto *definition = sourcePage->findChild<QToolButton *>(QStringLiteral("funcgraph-function-details-source-jump-definition"));
        auto *callSite = sourcePage->findChild<QToolButton *>(QStringLiteral("funcgraph-function-details-source-jump-call-site"));
        require(preset && sourceLocation && copy && openOnline && definition && callSite, "missing preset picker or source controls");
        waitFor([&] { return preset->currentText() == QStringLiteral("Default (alpha)") &&
                             source->toPlainText().contains(QStringLiteral("alpha.c:8")); }, "initial preset not applied");
        require(sourceTabs->currentWidget() == sourcePage && sourceTabs->count() == 1 &&
                sourceLocation->accessibleDescription().contains(QStringLiteral("root.c:17")),
                "the default source tab did not request the instruction before the recorded return address");
        const auto *histo = graph->model()->histo();
        const auto low = histo->min, high = histo->max;
        preset->setCurrentText(QStringLiteral("slow"));
        preset->setCurrentText(QStringLiteral("beta"));
        waitFor([&] { return source->toPlainText().contains(QStringLiteral("beta.c:42")); }, "switched preset not applied");
        const auto updated = text->toPlainText();
        require(updated.contains(QStringLiteral("fd\n0x123")) && !updated.contains(QStringLiteral("arg0")) &&
                updated.contains(QStringLiteral("int child(int fd)")) &&
                sourceLocation->accessibleDescription().contains(QStringLiteral("root.c:18")) &&
                !sourceLocation->accessibleDescription().contains(QStringLiteral("slow.c")),
                "preset metadata was stale or discarded captured values");
        SourceUrlReceiver receiver;
        QDesktopServices::setUrlHandler(QStringLiteral("https"), &receiver, "capture");
        const auto callerUrl = QStringLiteral("https://elixir.bootlin.com/linux/v6.18/source/root.c#L18");
        require(openOnline->isEnabled() && openOnline->text() == QStringLiteral("Open in Elixir"),
                "the call-site link should remain available without a local excerpt");
        clickTraceLink(source, callerUrl);
        require(receiver.opened == QUrl(callerUrl), "the call-site caption did not open its online location");
        clickSourceLocation(sourceLocation, receiver, callerUrl);
        definition->click();
        require(sourceLocation->accessibleDescription() == QStringLiteral("child at beta.c:42"), "Definition did not focus the callee location");
        const auto definitionUrl = QStringLiteral("https://github.com/torvalds/linux/blob/v6.18/beta.c#L42");
        require(openOnline->text() == QStringLiteral("Open on GitHub"), "definition link did not identify GitHub");
        openOnline->click();
        require(receiver.opened == QUrl(definitionUrl), "the toolbar did not open the definition line");
        clickSourceLocation(sourceLocation, receiver, definitionUrl);
        const auto contextUrl = QStringLiteral("https://github.com/torvalds/linux/blob/v6.18/beta.c#L41");
        clickTraceLink(source, contextUrl);
        require(receiver.opened == QUrl(contextUrl), "the line number did not open the selected context line");
        copy->click();
        require(QApplication::clipboard()->text() == QStringLiteral("child at beta.c:42"), "copy did not use the resolved source location");
        const auto sourceSizes = columns->sizes();
        columns->setSizes({std::max(1, columns->width() - 350), 350});
        waitFor([&] { return sourcePage->width() < 390; }, "source splitter did not resize the right column");
        waitFor([&] { return sourceLocation->width() > sourcePage->width() * 3 / 4 &&
                             sourceLocation->geometry().bottom() < copy->geometry().top() && copy->isVisible() && openOnline->isVisible(); },
                "the narrow source column left no room for a readable file location");
        clickSourceLocation(sourceLocation, receiver, definitionUrl);
        columns->setSizes(sourceSizes);
        waitFor([&] { return sourceLocation->geometry().intersects(QRect(sourceLocation->x(), copy->y(), 1, copy->height())); },
                "the wide source column did not return to one toolbar row");
        callSite->click();
        require(sourceLocation->accessibleDescription() == QStringLiteral("root at root.c:18") && source->verticalScrollBar()->value() == 0,
                "Call Site did not return to the caller location");
        require(source->toPlainText().contains(QStringLiteral("return fd < 1;")) &&
                source->toPlainText().contains(QStringLiteral("▸     42")), "source contents or matched line missing");
        const auto highlights = source->extraSelections();
        require(highlights.size() == 1 && highlights.front().format.boolProperty(QTextFormat::FullWidthSelection),
                "resolved source line was not highlighted across the code pane");
        const auto keyword = source->document()->find(QStringLiteral("return"));
        require(!keyword.isNull() && keyword.charFormat().foreground().color() == QColor("#7620a3"),
                "C keyword color not applied by the Qt renderer");
        overviewTabs->setCurrentWidget(context);
        clickTraceLink(context, QStringLiteral("trace-call:%1").arg(rootEntry));
        require(sourceLocation->accessibleDescription().isEmpty() && sourceLocation->text().isEmpty(),
                "a distinct call reused the selected child's source location");
        backToCall->click();
        require(source->toPlainText().contains(QStringLiteral("beta.c:42")), "Back did not restore the resolved source immediately");
        overviewTabs->setCurrentWidget(argumentsPage);
        preset->setCurrentText(QStringLiteral("blocked"));
        const auto configPath = qEnvironmentVariable("FG_CONFIG");
        waitFor([&] { return QFile::exists(configPath + QStringLiteral(".busy")); }, "slow fixture lookup did not start");
        preset->setCurrentText(QStringLiteral("beta"));
        require(source->toPlainText().contains(QStringLiteral("beta.c:42")) &&
                text->toPlainText().contains(QStringLiteral("fd\n0x123")),
                "revisiting a resolved preview waited for an unrelated lookup");
        QFile config(configPath);
        require(config.open(QIODevice::WriteOnly | QIODevice::Truncate) && config.write("revised\n") == 8,
                "could not revise the fixture config");
        config.close();
        preset->setCurrentText(QStringLiteral("No preset"));
        preset->setCurrentText(QStringLiteral("beta"));
        require(!source->toPlainText().contains(QStringLiteral("beta.c:42")),
                "a config edit did not invalidate the old preview");
        waitFor([&] { return source->toPlainText().contains(QStringLiteral("revised.c:43")); },
                "the preview did not reload after a config edit");
        definition->click();
        require(openOnline->text() == QStringLiteral("Open Online"), "custom source browser should use the generic label");
        const auto customUrl = QStringLiteral("https://opengrok.example.org/xref/linux/revised.c#42");
        clickTraceLink(source, customUrl);
        require(receiver.opened == QUrl(customUrl), "the edited custom source URL or its numeric line anchor was not applied");
        preset->setCurrentText(QStringLiteral("slow"));
        waitFor([&] { return source->toPlainText().contains(QStringLiteral("slow.c:8")); }, "definition-only source did not load");
        require(sourceLocation->accessibleDescription() == QStringLiteral("child at slow.c:8") && openOnline->isEnabled() &&
                openOnline->text() == QStringLiteral("Open on GitHub"), "definition-only source did not activate its online link");
        const auto onlineOnlyUrl = QStringLiteral("https://github.com/torvalds/linux/blob/v6.18/slow.c#L8");
        openOnline->click();
        require(receiver.opened == QUrl(onlineOnlyUrl),
                "the toolbar did not open the available definition when the call site was missing");
        receiver.opened.clear();
        clickTraceLink(source, onlineOnlyUrl, QStringLiteral("Open this line online"));
        require(receiver.opened == QUrl(onlineOnlyUrl), "online-only source did not open from the inline link");
        QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
        require(source->isVisible() && text->isVisible(), "source and arguments are no longer jointly visible");
        require(histo->min == low && histo->max == high && proxy->mapToSource(table->currentIndex()).row() == childEntry &&
                window.traceMarkers()->markerAPos() == rootEntry && window.traceMarkers()->markerBPos() == rootExit,
                "preset switch changed the viewport, event selection or markers");
        preset->setCurrentText(QStringLiteral("No preset"));
        waitFor([&] { return text->toPlainText().contains(QStringLiteral("No source or prototype")); }, "No preset did not refresh metadata");
        require(text->toPlainText().contains(QStringLiteral("arg0\n0x123")), "No preset should preserve raw arguments");
        require(sourceLocation->accessibleDescription().isEmpty() && sourceLocation->text().isEmpty() &&
                !copy->isEnabled() && !openOnline->isEnabled() &&
                source->extraSelections().isEmpty(), "missing source did not clear its location, online link and highlight");

        const auto wideSize = window.size();
        window.resize(700, wideSize.height());
        waitFor([&] { return overviewTabs->indexOf(sourcePage) >= 0; }, "compact source fixture did not fit one column");
        overviewTabs->setCurrentWidget(argumentsPage);
        require(!source->isVisible(), "Source must be hidden while testing deferred rendering");
        int sourceChanges = 0;
        const auto sourceChanged = QObject::connect(source->document(), &QTextDocument::contentsChanged, details,
                                                   [&] { ++sourceChanges; });
        const auto busyPath = configPath + QStringLiteral(".busy");
        require(QFile::remove(busyPath), "missing marker from the earlier blocked lookup");
        preset->setCurrentText(QStringLiteral("blocked"));
        waitFor([&] { return QFile::exists(busyPath); }, "hidden stale lookup did not start");
        preset->setCurrentText(QStringLiteral("compact"));
        waitFor([&] { return text->toPlainText().contains(QStringLiteral("compact_fd\n0x123")); },
                "hiding Source delayed resolving parameter names");
        require(sourceChanges == 0, "changing the preset rebuilt the hidden Source document");
        const int argumentsBeforeRoot = text->document()->revision();
        overviewTabs->setCurrentWidget(context);
        clickTraceLink(context, QStringLiteral("trace-call:%1").arg(rootEntry));
        require(sourceChanges == 0 && title->text() == QStringLiteral("root"),
                "changing the call rebuilt the hidden Source document");
        overviewTabs->setCurrentWidget(sourcePage);
        waitFor([&] { return source->isVisible() && source->toPlainText().contains(QStringLiteral("compact-root.c:21")); },
                "opening Source did not render the latest selected call");
        require(!source->toPlainText().contains(QStringLiteral("compact-child.c")) &&
                !source->toPlainText().contains(QStringLiteral("obsolete fixture request")),
                "opening Source rendered stale metadata");
        require(text->document()->revision() == argumentsBeforeRoot,
                "changing the call rebuilt the hidden Arguments document");
        preset->setCurrentText(QStringLiteral("slow"));
        waitFor([&] { return source->toPlainText().contains(QStringLiteral("slow.c:8")); }, "the visible Source did not follow the preset");
        preset->setCurrentText(QStringLiteral("compact"));
        waitFor([&] { return source->toPlainText().contains(QStringLiteral("compact-root.c:21")); }, "cached Source did not return");
        require(text->document()->revision() == argumentsBeforeRoot,
                "changing the preset rebuilt the hidden Arguments document");
        const int rendered = sourceChanges;
        overviewTabs->setCurrentWidget(argumentsPage);
        require(text->toPlainText().contains(QStringLiteral("int root(void)")) &&
                !text->toPlainText().contains(QStringLiteral("compact_fd")), "opening Arguments did not render the latest prototype");
        const int argumentsAfterRoot = text->document()->revision();
        overviewTabs->setCurrentWidget(sourcePage);
        require(sourceChanges == rendered, "reopening unchanged Source rebuilt its document");
        overviewTabs->setCurrentWidget(argumentsPage);
        require(text->document()->revision() == argumentsAfterRoot, "reopening unchanged Arguments rebuilt its document");
        backToCall->click();
        require(sourceChanges == rendered && title->text() == QStringLiteral("child"),
                "returning to a call rebuilt the hidden Source document");
        window.resize(wideSize);
        waitFor([&] { return source->isVisible() && source->toPlainText().contains(QStringLiteral("compact-child.c:22")); },
                "widening the layout did not apply pending source");
        QObject::disconnect(sourceChanged);
        overviewTabs->setCurrentWidget(argumentsPage);
        preset->setCurrentText(QStringLiteral("No preset"));
        waitFor([&] { return text->toPlainText().contains(QStringLiteral("No source or prototype")); },
                "restoring No preset did not clear source metadata");
        qInfo("PASS lazy Source: no hidden document rebuilds, current metadata on show, unchanged document on reopen");
        qInfo("PASS lazy Arguments: no rebuild behind other tabs, latest prototype on show, unchanged document on reopen");
    }
    const auto wide = window.size();
    window.activateWindow();
    source->setFocus();
    waitFor([&] { return source->hasFocus(); }, "could not focus the source pane");
    window.resize(840, wide.height());
    waitFor([&] { return overviewTabs->indexOf(sourcePage) >= 0 && !sourceTabs->isVisible(); }, "narrow details did not switch to one column");
    require(overviewTabs->currentWidget() == sourcePage && source->isVisible() && source->hasFocus() && summary->isVisible(),
            "narrow layout lost the active source pane or its focus");
    overviewTabs->setCurrentWidget(sourcePage);
    waitFor([&] { return source->isVisible() && source->width() > window.width() * 3 / 4; },
            "narrow source did not use the full pane");
    window.resize(wide);
    waitFor([&] { return sourceTabs->indexOf(sourcePage) >= 0 && sourceTabs->isVisible(); }, "wide details did not restore both columns");
    require(overviewTabs->currentWidget() == argumentsPage && sourceTabs->currentWidget() == sourcePage &&
            proxy->mapToSource(table->currentIndex()).row() == childEntry, "resizing details lost the active tab or selected event");
    graph->setFocus(Qt::TabFocusReason);
    waitFor([&] { return graph->hasFocus(); }, "timeline did not receive focus before resizing");
    window.resize(840, wide.height());
    waitFor([&] { return overviewTabs->indexOf(sourcePage) >= 0; }, "details did not return to the narrow layout");
    require(overviewTabs->currentWidget() == sourcePage && graph->hasFocus(),
            "narrow layout lost the last inspected pane after leaving details");
    window.resize(wide);
    waitFor([&] { return sourceTabs->indexOf(sourcePage) >= 0 && sourceTabs->isVisible(); }, "wide layout did not return");
    selectOriginalEvent(details, QStringLiteral("Return event"));
    require(window.viewPtr()->isVisible() && proxy->mapToSource(table->currentIndex()).row() == childExit,
            "return action did not show the original return event");
    tabs->setCurrentIndex(2);
    selectOriginalEvent(details, QStringLiteral("Entry event"));
    require(window.viewPtr()->isVisible() && proxy->mapToSource(table->currentIndex()).row() == childEntry,
            "entry action did not show the original entry event");
    toggle->click();
    clickChild();
    window.loadDataFile(file);
    window.showTraceDetailsTab(details);
    auto *empty = details->findChild<QLabel *>(QStringLiteral("funcgraph-selection-empty"));
    require(empty && !empty->isHidden() && columns->isHidden() && text->toPlainText().isEmpty() &&
            context->document()->isEmpty() && returnValue->text().isEmpty(),
            "old call details survived a reload or the empty state was not restored");
    qInfo("PASS Context & Timing: deferred layout, stable reading position and clean reload");
    qInfo("PASS Function Details: stable palette, %s, click during viewport resize, timing and stack tabs, responsive panes, event navigation, and reload",
          testPreset ? "preset switch" : recorded ? "recorded values" : "absent values");
}

void verifyWaitPixel(KsMainWindow &window)
{
    const auto *data = window.traceDataStore();
    require(data->size() == 4, "expected switch-out, blocked reason, wake and switch-in");
    auto **rows = data->rows();
    const auto start = rows[0]->ts, reason = rows[1]->ts, wake = rows[2]->ts, end = rows[3]->ts;
    const bool tied = wake == start;
    require((tied ? reason == start : reason - start == 20 && wake - start == 25) && end - start == 50,
            "expected nanosecond wait fixture");
    expandTask(window, rows[0]->stream_id, 42);
    auto *graph = window.graphPtr()->glPtr();
    const auto *histo = graph->model()->histo();
    const auto bins = int64_t(histo->n_bins);
    window.markEntry(ssize_t(0), DualMarkerState::A);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    auto *markers = window.traceMarkers();
    const auto markerA = markers->markerAPos(), markerB = markers->markerBPos();
    ssize_t revealed = -1;
    const auto trackReveal = QObject::connect(&window, &KsMainWindow::traceRowRevealed, graph,
        [&](size_t row) { revealed = row; });
    const auto pointAt = [&](int64_t timestamp) {
        return QPoint(xAt(graph, timestamp), graph->taskExtensionRect().top() + 6);
    };
    const auto hover = [&](const QPoint &point) {
        QToolTip::hideText();
        QHelpEvent event(QEvent::ToolTip, point, graph->mapToGlobal(point));
        QApplication::sendEvent(graph, &event);
        return QToolTip::text();
    };
    const auto click = [&](const QPoint &point) {
        mouse(graph, QEvent::MouseButtonPress, point);
        mouse(graph, QEvent::MouseButtonRelease, point);
        QApplication::processEvents();
    };
    showRange(graph, start - 100, start - 100 + bins * 100);
    require(pointAt(start) == pointAt(reason) && pointAt(wake) == pointAt(reason) && pointAt(end) == pointAt(reason),
            "fixture does not put the two wait phases in the same column");
    const auto coarse = histo->bin_size;
    const auto tip = hover(pointAt(reason));
    click(pointAt(reason));
    if (revealed >= 0)
        qWarning() << "Ambiguous wait clicked original row" << revealed << "at" << rows[revealed]->ts << "with tooltip" << tip;
    require(revealed == -1 && tip == QStringLiteral("2 wait phases · click to zoom in"),
            "an ambiguous wait pixel looked or acted like a single phase");
    waitFor([&] { return histo->bin_size < coarse; }, "click did not zoom in on the wait phases");

    showRange(graph, start, start + bins);
    const auto reasonPoint = pointAt(reason);
    const auto wakePoint = pointAt(wake + 10);
    require(histo->bin_size == 1 && reasonPoint != wakePoint, "zoom did not separate the wait phases");
    if (tied) {
        const auto bounds = std::make_pair(histo->min, histo->max);
        const auto choose = [&](const QString &title, const QString &duration, ssize_t row) {
            require(hover(reasonPoint) == QStringLiteral("2 wait phases · click to choose a phase"),
                    "the 1 ns wait group suggested further zoom");
            click(reasonPoint);
            auto *menu = graph->findChild<QMenu *>(QStringLiteral("funcgraph-timeline-group-menu"));
            require(menu && menu->isVisible() && menu->actions().size() == 3, "expected both original wait phases in the menu");
            QAction *choice = nullptr;
            for (auto *action : menu->actions())
                if (action->isEnabled() && action->text().startsWith(title) && action->text().endsWith(duration))
                    choice = action;
            require(choice, "wait menu did not preserve the phase title or duration");
            menu->setActiveAction(choice);
            QKeyEvent selectPhase(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(menu, &selectPhase);
            waitFor([&] { return revealed == row && !menu->isVisible(); }, "menu selected the wrong wait event");
            require(bounds == std::make_pair(histo->min, histo->max), "choosing a phase moved the time window");
            graph->grabFramebuffer();
        };
        choose(QStringLiteral("Woken · waiting to run"), QStringLiteral(" · 50 ns"), 2);
        choose(QStringLiteral("Blocked · child"), QStringLiteral(" · 0 ns"), 1);
    } else {
        require(hover(reasonPoint).startsWith(QStringLiteral("Blocked · child")), "missing the blocked phase tooltip");
        click(reasonPoint);
    }
    waitFor([&] { return revealed == 1; }, "blocked phase did not select the original blocked-reason row");
    graph->grabFramebuffer();
    require(hover(wakePoint).startsWith(QStringLiteral("Woken · waiting to run")), "wake phase had a misleading tooltip");
    click(wakePoint);
    waitFor([&] { return revealed == 2; }, "wake phase did not select the original wake-up row");
    QToolTip::hideText();
    require(markers->markerAPos() == markerA && markers->markerBPos() == markerB,
            "zooming and selecting wait phases moved A/B");
    QObject::disconnect(trackReveal);
    qInfo("PASS wait pixel: zoom without selection, exact blocked-reason and wake-up rows at 1 ns/bin%s",
          tied ? " and keyboard selection for tied phases" : "");
}

void verifyWaitDetails(KsMainWindow &window, bool hasReason, bool gapped = false,
                       bool lost = false, bool prefixLoss = false)
{
    auto *data = window.traceDataStore();
    auto *graph = window.graphPtr()->glPtr();
    auto **rows = data->rows();
    ssize_t out = 0, wake = hasReason ? 2 : 1, in = wake + 1, picked = hasReason ? 1 : out;
    if (gapped) {
        out = wake = in = picked = -1;
        ssize_t overflow = -1;
        for (ssize_t row = 0; row < data->size(); ++row) {
            const auto *entry = rows[row];
            if (entry->event_id == KS_EVENT_OVERFLOW) {
                overflow = row;
                continue;
            }
            if (entry->pid != 42 && entry->pid != 43)
                continue;
            char *rawName = kshark_get_event_name(entry);
            const auto name = QString::fromLocal8Bit(rawName);
            std::free(rawName);
            if (name.endsWith(QStringLiteral("sched_switch")))
                (out < 0 ? out : in) = row;
            else if (name.endsWith(QStringLiteral("sched_wakeup")))
                wake = row;
            else if (name.endsWith(QStringLiteral("sched_blocked_reason")))
                picked = row;
        }
        require(out >= 0 && picked - out > 256 && wake > picked && in - wake > 256 && rows[picked]->pid != 42,
                "fixture must separate scheduling ranges with unrelated rows and a cross-task blocked reason");
        if (lost || prefixLoss) {
            require(overflow >= 0 && rows[overflow]->stream_id == rows[out]->stream_id &&
                    (prefixLoss ? overflow < out : wake < overflow && overflow < in),
                    "fixture loss must occur at the expected position on the wait stream");
        } else {
            require(overflow < 0, "unexpected loss in the gapped wait fixture");
        }
    } else {
        require(data->size() == (hasReason ? 4 : 3), "expected the scheduling-only wait fixture");
    }
    window.activateWindow();
    int64_t target = 0;
    require(kshark_read_event_field_int(rows[out], "prev_pid", &target) == 0 && target == 42,
            "fixture did not switch out the expected task");
    const auto *notice = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-index-notice"));
    require(notice, "missing timeline notice");
    const auto emptyReady = [&] {
        return notice->isVisible() && notice->text().startsWith(QStringLiteral("No complete calls or off-CPU waits")) &&
               graph->taskExtensionHeight() == 0;
    };
    if (gapped) {
        requestTaskExpansion(window, rows[out]->stream_id, 43);
        waitFor(emptyReady, "peer task did not finish indexing");
    }
    if (lost) {
        requestTaskExpansion(window, rows[out]->stream_id, int(target));
        waitFor([&] { return emptyReady() && notice->text().contains(QStringLiteral("partial data")); },
                "index paired an open call or wait across missing records without reporting partial data");
        qInfo("PASS same-stream loss breaks calls and waits across sparse ranges");
        return;
    }
    expandTask(window, rows[out]->stream_id, int(target));
    if (prefixLoss) {
        const auto *status = window.findChild<QLabel *>(QStringLiteral("funcgraph-timeline-status"));
        require(status && status->text().contains(QStringLiteral("partial data")),
                "skipping the cached switch prefix lost the earlier overflow warning");
    }
    auto *tabs = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
    auto *toggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    auto *waitText = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-wait-details-text"));
    auto *events = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-wait-details-events"));
    auto *columns = window.findChild<QSplitter *>(QStringLiteral("funcgraph-wait-details-columns"));
    auto *waitTabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-wait-summary-tabs"));
    auto *eventTabs = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-wait-event-tabs"));
    auto *phaseBar = window.findChild<QWidget *>(QStringLiteral("funcgraph-wait-phase-bar"));
    auto *beforeWake = window.findChild<QPushButton *>(QStringLiteral("funcgraph-wait-before-wake"));
    auto *afterWake = window.findChild<QPushButton *>(QStringLiteral("funcgraph-wait-after-wake"));
    auto *badge = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-badge"));
    auto *elapsed = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-elapsed"));
    auto *preset = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-preset"));
    auto *table = window.viewPtr()->findChild<KsTableView *>();
    const auto *proxy = table ? qobject_cast<QAbstractProxyModel *>(table->model()) : nullptr;
    require(tabs && toggle && details && waitText && events && waitTabs && eventTabs && phaseBar && beforeWake && afterWake &&
            badge && elapsed && preset && proxy, "missing wait details controls");
    window.markEntry(out, DualMarkerState::A);
    window.markEntry(in, DualMarkerState::B);
    showRange(graph, rows[out]->ts - 3000, rows[in]->ts + 3000);
    const auto pickAt = [&](int64_t time) {
        const QPoint point(xAt(graph, time), graph->taskExtensionRect().top() + 6);
        mouse(graph, QEvent::MouseButtonPress, point);
        mouse(graph, QEvent::MouseButtonRelease, point);
    };
    const auto selected = [&] { return proxy->mapToSource(table->currentIndex()).row(); };
    toggle->click();
    graph->grabFramebuffer();
    pickAt(rows[wake]->ts + 10000);
    waitFor([&] { return selected() == wake; }, "runnable slice did not select the wake-up event");
    pickAt(rows[out]->ts + 10000);
    waitFor([&] { return selected() == picked; }, "blocked slice did not select the recorded event");
    require(selected() == picked && !waitText->isVisible() && !window.viewPtr()->isVisible(),
            "blocked slice changed the wrong event or opened the collapsed panel");
    require(waitText->toPlainText().isEmpty() && badge->isHidden(),
            "selecting a wait rendered hidden details while the panel was collapsed");

    window.showTraceDetailsTab(details);
    const auto text = waitText->toPlainText();
    require(tabs->currentIndex() == 2 && waitText->isVisible() && preset->isHidden() &&
            badge->text() == QStringLiteral("Blocked") &&
            elapsed->text() == QStringLiteral("50.000 µs") &&
            beforeWake->isChecked() && beforeWake->text() == QStringLiteral("Blocked · 25.000 µs") &&
            !afterWake->isChecked() && afterWake->text() == QStringLiteral("Woken · 25.000 µs"),
            "wait summary did not show both observed phases");
    require(hasReason ? text.contains(QStringLiteral("Blocked at\nchild")) && text.contains(QStringLiteral("I/O wait\nYes"))
                      : text.contains(QStringLiteral("Blocked at\nNot recorded")) && text.contains(QStringLiteral("I/O wait\nUnknown")),
            "blocked reason was missing or guessed");
    require(phaseBar->isVisible() && events->isVisible(), "wide wait layout hid a phase bar or its event list");
    require(columns && columns->sizes().at(0) > 250 && columns->sizes().at(1) > 250 &&
            events->toPlainText().contains(QStringLiteral("Event\nTimestamp\nCPU")),
            "wait details did not align events with their timestamps and CPUs");
    const auto strip = phaseBar->grab().toImage();
    const auto midpoint = strip.width() / 2;
    require(midpoint > 0 && strip.pixelColor(midpoint - 1, 0) == QColor("#9aa3ad") &&
            strip.pixelColor(midpoint + 1, 0) == QColor("#a6ccad") &&
            phaseBar->accessibleDescription().contains(QStringLiteral("25.000 µs")),
            "phase bar did not match the split and colors of the recorded wait");
    auto *tasks = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    require(tasks, "missing the task selector");
    const int originalTask = tasks->currentIndex();
    const int peerTask = tasks->findData(QVariantList{int(rows[out]->stream_id), 43});
    require(peerTask >= 0 && originalTask != peerTask, "fixture has no second task to switch to");
    toggle->click();
    tasks->setCurrentIndex(peerTask);
    waitFor(emptyReady, "peer task did not finish indexing");
    window.revealTraceRow(in);
    tasks->setCurrentIndex(originalTask);
    require(selected() == in && !waitText->isVisible() && !window.viewPtr()->isVisible(),
            "returning to a wait changed the original event or opened the collapsed panel");
    window.showTraceDetailsTab(details);
    require(waitText->isVisible() && waitText->toPlainText() == text && badge->text() == QStringLiteral("Blocked"),
            "returning to a task did not restore the previous wait phase and reason");
    if (const auto preview = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !preview.isEmpty()) {
        QApplication::processEvents();
        require(window.screen()->grabWindow(window.winId()).save(preview), "failed to save wait details screenshot");
    }

    columns->setSizes({580, 420});
    const auto wide = window.size();
    window.resize(840, wide.height());
    waitFor([&] { return waitTabs->count() == 2 && !eventTabs->isVisible(); }, "narrow wait did not switch to one column");
    waitFor([&] { return waitText->isVisible() && waitText->width() > window.width() * 3 / 4; },
            "narrow wait summary did not use the full pane");
    require(selected() == in, "narrow wait layout lost the selected event");
    showRange(graph, rows[out]->ts - 2000, rows[wake]->ts - 1000);
    const auto *phaseHisto = graph->model()->histo();
    const auto phaseViewport = std::make_pair(phaseHisto->min, phaseHisto->max);
    auto *markerState = window.traceMarkers();
    const auto markersBeforePhase = std::make_pair(markerState->markerAPos(), markerState->markerBPos());
    const int summaryRevision = waitText->document()->revision();
    const int eventRevision = events->document()->revision();
    afterWake->setFocus(Qt::TabFocusReason);
    waitFor([&] { return afterWake->hasFocus(); }, "the phase buttons are not keyboard focusable");
    QTest::keyClick(afterWake, Qt::Key_Space);
    require(afterWake->isChecked() && !beforeWake->isChecked() && badge->text() == QStringLiteral("Woken · runnable") &&
            selected() == in && afterWake->hasFocus() && phaseViewport == std::make_pair(phaseHisto->min, phaseHisto->max),
            "switching to an off-screen phase jumped the view or lost the event or focus");
    require(waitText->document()->revision() == summaryRevision && events->document()->revision() == eventRevision,
            "switching the phase rebuilt the wait documents");
    const auto highlightedEvent = [events] {
        const auto marks = events->extraSelections();
        return marks.size() == 1 ? marks.front().cursor.selectedText() : QString();
    };
    require(highlightedEvent() == QStringLiteral("Wake-up"), "switching to the runnable phase did not highlight the wake-up");
#ifdef KS_HAS_TIMELINE_SELECTION_FIT
    if (!gapped) {
        keyPress(Qt::Key_F, QStringLiteral("f"));
        require(phaseHisto->min > rows[out]->ts && phaseHisto->min <= rows[wake]->ts && phaseHisto->max >= rows[in]->ts &&
                afterWake->hasFocus() && selected() == in, "F did not fit the chosen wake-to-switch-in phase from its button");
    }
#endif
    const auto beforeReturn = std::make_pair(phaseHisto->min, phaseHisto->max);
    QTest::mouseClick(beforeWake, Qt::LeftButton);
    require(beforeWake->isChecked() && !afterWake->isChecked() && badge->text() == QStringLiteral("Blocked") &&
            selected() == in && beforeReturn == std::make_pair(phaseHisto->min, phaseHisto->max) &&
            markersBeforePhase == std::make_pair(markerState->markerAPos(), markerState->markerBPos()),
            "returning to the blocked phase changed the timeline range, raw event, or markers");
    require(waitText->document()->revision() == summaryRevision && events->document()->revision() == eventRevision &&
            highlightedEvent() == (hasReason ? QStringLiteral("Blocked reason") : QStringLiteral("Switch out")),
            "returning to the blocked phase did not preserve the documents and update the highlight");
    qInfo("PASS wait phase controls: compact layout, duration labels, mouse and keyboard, and no implicit jump");
    waitTabs->setCurrentWidget(events);
    waitFor([&] { return events->isVisible() && events->width() > window.width() * 3 / 4; },
            "related wait events are not browsable at full width");
    require(!waitText->isVisible() && phaseBar->isVisible() && beforeWake->isVisible() && afterWake->isVisible(),
            "Related events hid the shared wait phase controls");
    window.resize(500, wide.height());
    waitFor([&] {
        return window.width() <= 520 && events->isVisible() &&
            beforeWake->contentsRect().width() >= beforeWake->fontMetrics().horizontalAdvance(beforeWake->text()) + 12 &&
            afterWake->contentsRect().width() >= afterWake->fontMetrics().horizontalAdvance(afterWake->text()) + 12;
    }, "shared phase controls did not fit beside each other in the narrow window");
    const auto eventsPhaseViewport = std::make_pair(phaseHisto->min, phaseHisto->max);
    const int eventScroll = events->verticalScrollBar()->value();
    afterWake->setFocus(Qt::TabFocusReason);
    waitFor([&] { return afterWake->hasFocus(); }, "Related events could not reach the phase buttons by keyboard");
    QTest::keyClick(afterWake, Qt::Key_Space);
    require(events->isVisible() && afterWake->hasFocus() && afterWake->isChecked() &&
            badge->text() == QStringLiteral("Woken · runnable") && highlightedEvent() == QStringLiteral("Wake-up") &&
            events->document()->revision() == eventRevision && selected() == in &&
            eventsPhaseViewport == std::make_pair(phaseHisto->min, phaseHisto->max),
            "switching phase from Related events did not preserve the pane and viewport");
    auto *waitTitle = details->findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    auto *metrics = details->findChild<QWidget *>(QStringLiteral("funcgraph-function-details-summary"));
    require(waitTitle && metrics, "missing wait title or metrics");
    QTest::qWait(40);
    waitFor([&] {
        if (waitTitle->contentsRect().width() < waitTitle->fontMetrics().horizontalAdvance(waitTitle->text()))
            return false;
        for (auto *label : metrics->findChildren<QLabel *>()) {
            if (label->isVisible() && (label->contentsRect().height() < label->fontMetrics().height() ||
                label->contentsRect().width() < label->fontMetrics().horizontalAdvance(label->text()) ||
                !metrics->rect().contains(QRect(label->mapTo(metrics, QPoint()), label->size()))))
                return false;
        }
        return true;
    }, "the narrow shared header clipped the title or a metric");
    const auto wakeMarks = events->extraSelections();
    require(wakeMarks.size() == 1 && events->viewport()->rect().contains(events->cursorRect(wakeMarks.front().cursor)) &&
            events->verticalScrollBar()->value() == eventScroll,
            "the highlighted wake-up was below the visible Related events rows or the pane scrolled to reveal it");
    if (const auto preview = qEnvironmentVariable("FG_TIMELINE_SCREENSHOT"); !preview.isEmpty()) {
        require(window.screen()->grabWindow(window.winId()).save(preview + QStringLiteral(".compact.png")),
                "failed to save compact wait details screenshot");
    }
    for (const auto *eventName : {"Switch out", "Blocked reason", "Wake-up", "Switch in"}) {
        const auto eventLabel = events->document()->find(QString::fromLatin1(eventName));
        const auto eventRect = events->cursorRect(eventLabel);
        if (eventLabel.isNull() || !events->viewport()->rect().contains(eventRect)) {
            qWarning() << eventName << eventRect << events->viewport()->rect();
            require(false, "an event was below the visible rows in the compact Related events pane");
        }
    }
    window.resize(450, wide.height());
    QTest::qWait(40);
    const auto eventViewportRect = [details, events] {
        auto *viewport = events->viewport();
        return QRect(viewport->mapTo(details, QPoint()), viewport->size());
    };
    const auto viewportBeforePhase = eventViewportRect();
    const int scrollBeforePhase = events->verticalScrollBar()->value();
    QTest::mouseClick(beforeWake, Qt::LeftButton);
    QTest::qWait(40);
    require(events->isVisible() && beforeWake->isChecked() && badge->text() == QStringLiteral("Blocked") &&
            highlightedEvent() == (hasReason ? QStringLiteral("Blocked reason") : QStringLiteral("Switch out")) &&
            events->document()->revision() == eventRevision && selected() == in &&
            markersBeforePhase == std::make_pair(markerState->markerAPos(), markerState->markerBPos()),
            "returning to the blocked phase lost Related events or changed the raw selection");
    require(eventViewportRect() == viewportBeforePhase && events->verticalScrollBar()->value() == scrollBeforePhase,
            "changing the wait badge near the header wrap boundary moved Related events");
    window.resize(840, wide.height());
    waitFor([&] { return window.width() == 840 && events->isVisible(); }, "widening the compact layout lost Related events");
    qInfo("PASS shared wait phase controls: all four event rows visible and stable layout during phase switches");

    window.activateWindow();
    events->setFocus(Qt::TabFocusReason);
    waitFor([&] { return events->hasFocus(); }, "could not focus the wait event list before visiting the raw event");
#ifdef KS_HAS_TIMELINE_SELECTION_FIT
    if (!gapped) {
        const auto *histo = graph->model()->histo();
        require(graph->zoomToTimeRange(rows[wake]->ts + 3000, rows[in]->ts - 2000) && histo->min > rows[wake]->ts,
                "could not move the timeline away from the inspected blocked phase");
        keyPress(Qt::Key_F, QStringLiteral("f"));
        require(histo->min <= rows[out]->ts && histo->max >= rows[wake]->ts && histo->max < rows[in]->ts &&
                events->hasFocus() && selected() == in && badge->text() == QStringLiteral("Blocked"),
                "F in Related events did not fit the inspected wait phase without leaving the pane");
        keyPress(Qt::Key_0, QStringLiteral("0"));
        require(histo->min <= rows[out]->ts && histo->max >= rows[in]->ts && events->hasFocus() && selected() == in &&
                window.traceMarkers()->markerAPos() == out && window.traceMarkers()->markerBPos() == in,
                "0 in Related events did not restore the full range or changed focus, selection or markers");
        qInfo("PASS timeline keys in wait details: fit the inspected phase, restore the full range and keep the raw row");
    }
#endif
    auto *returnView = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-return-view"));
    require(returnView, "missing wait timeline return action");
    if (returnView->isVisible())
        returnView->trigger();
    showRange(graph, rows[out]->ts - 2000, rows[wake]->ts - 3000);
    const auto clippedWake = std::make_pair(phaseHisto->min, phaseHisto->max);
    require(!returnView->isVisible() && clippedWake.second < rows[wake]->ts, "wait link fixture did not clip the wake event");
    events->setFocus(Qt::TabFocusReason);
    clickTraceLink(events, QStringLiteral("trace-event:%1").arg(wake));
    require(window.viewPtr()->isVisible() && selected() == wake && phaseHisto->min <= rows[wake]->ts &&
            phaseHisto->max >= rows[wake]->ts && returnView->isVisible(),
            "off-screen wake-up link did not reveal the original event and save the view");
    auto *backFromEvent = window.findChild<QToolButton *>(QStringLiteral("trace-details-return"));
    require(backFromEvent && backFromEvent->isVisible(), "the wait event did not offer a return to its details");
    const auto jumpedWake = std::make_pair(phaseHisto->min, phaseHisto->max);
    backFromEvent->click();
    require(details->isVisible() && events->isVisible() && events->hasFocus() && backFromEvent->isHidden() && selected() == wake &&
            returnView->isVisible() && jumpedWake == std::make_pair(phaseHisto->min, phaseHisto->max),
            "returning from a wake-up event did not preserve the active wait pane, focus, raw row or view");
    returnView->trigger();
    require(!returnView->isVisible() && clippedWake == std::make_pair(phaseHisto->min, phaseHisto->max) &&
            events->isVisible() && selected() == wake && markerState->markerAPos() == out && markerState->markerBPos() == in,
            "returning to the view changed the inspected wait, original event or A/B");
    showRange(graph, rows[out]->ts - 2000, rows[in]->ts + 2000);
    window.resize(wide);
    waitFor([&] { return waitTabs->count() == 1 && eventTabs->count() == 1; }, "wide wait did not restore both panes");
    require(columns->sizes().at(0) > columns->sizes().at(1), "wide wait did not restore the resized divider");
    graph->setFocus(Qt::TabFocusReason);
    window.resize(840, wide.height());
    waitFor([&] { return waitTabs->count() == 2; }, "wait details did not return to the narrow layout");
    require(waitTabs->currentWidget() == events && selected() == wake,
            "narrow wait layout forgot related events after navigating to raw events");
    window.resize(wide);
    waitFor([&] { return waitTabs->count() == 1 && eventTabs->count() == 1; }, "wide wait panes did not return");
    graph->grabFramebuffer();
    pickAt(rows[wake]->ts + 10000);
    waitFor([&] { return waitText->isVisible() && badge->text() == QStringLiteral("Woken · runnable"); },
            "clicking the runnable phase did not open its details");
    selectOriginalEvent(details, QStringLiteral("Switch-in event"));
    require(window.viewPtr()->isVisible() && selected() == in &&
            window.traceMarkers()->markerAPos() == out && window.traceMarkers()->markerBPos() == in,
            "switch-in navigation did not preserve A/B and reveal the original event");
#ifdef KS_HAS_TIMELINE_SELECTION_FIT
    table->setFocus(Qt::TabFocusReason);
    waitFor([&] { return table->hasFocus(); }, "Events did not receive focus after switch-in navigation");
    showRange(graph, rows[out]->ts, rows[wake]->ts - 3000);
    keyPress(Qt::Key_F, QStringLiteral("f"));
    const auto *fitted = graph->model()->histo();
    require(fitted->min > rows[out]->ts && fitted->min <= rows[wake]->ts && fitted->max >= rows[in]->ts &&
            table->hasFocus() && selected() == in && window.traceMarkers()->markerAPos() == out &&
            window.traceMarkers()->markerBPos() == in, "F in Events lost the inspected runnable phase after jumping to switch-in");
#endif
    window.showTraceDetailsTab(details);
    auto *locate = details->findChild<QToolButton *>(QStringLiteral("funcgraph-selection-locate"));
    require(locate && locate->isVisible(), "wait details did not expose Locate");
    showRange(graph, rows[out]->ts, rows[wake]->ts - 3000);
    const auto *histo = graph->model()->histo();
    require(histo->max < rows[wake]->ts, "fixture did not pan away from the selected wake phase");
    locate->click();
    require(histo->min > rows[out]->ts && histo->min <= rows[wake]->ts && histo->max >= rows[in]->ts &&
            graph->hasFocus() && badge->text() == QStringLiteral("Woken · runnable") && selected() == in &&
            window.traceMarkers()->markerAPos() == out && window.traceMarkers()->markerBPos() == in,
            "Locate did not restore the selected wait phase without moving event selection or markers");
    const auto located = std::make_pair(histo->min, histo->max);
    locate->click();
    require(located == std::make_pair(histo->min, histo->max), "Locate zoomed an already visible wait phase");
    beforeWake->click();
    require(badge->text() == QStringLiteral("Blocked"), "could not inspect the blocked phase before opening a runnable slice event");
    const QPoint runnable(xAt(graph, rows[wake]->ts + 10000), graph->taskExtensionRect().top() + 6);
    auto *menu = openSliceMenu(graph, runnable);
    auto *eventMenuAction = sliceMenuAction(menu, QStringLiteral("Original events"));
    require(eventMenuAction && eventMenuAction->menu(), "wait menu is missing its original events");
    auto *originalEvents = eventMenuAction->menu();
    auto *reasonAction = sliceMenuAction(originalEvents, QStringLiteral("Blocked reason event"));
    require((reasonAction != nullptr) == hasReason && sliceMenuAction(originalEvents, QStringLiteral("Switch-out event")) &&
            sliceMenuAction(originalEvents, QStringLiteral("Switch-in event")), "wait menu did not reflect recorded events");
    chooseSliceAction(menu, hasReason ? reasonAction : sliceMenuAction(originalEvents, QStringLiteral("Wake event")));
    require(window.viewPtr()->isVisible() && selected() == (hasReason ? picked : wake) &&
            window.traceMarkers()->markerAPos() == out && window.traceMarkers()->markerBPos() == in,
            "right-click wait navigation chose the wrong original event or moved A/B");
    require(backFromEvent->isVisible(), "the runnable slice event did not offer a return to the blocked phase details");
    backFromEvent->click();
    require(details->isVisible() && badge->text() == QStringLiteral("Blocked") && selected() == (hasReason ? picked : wake),
            "opening a runnable slice event replaced the inspected blocked phase");
    window.showTraceDetailsTab(window.viewPtr());
    qInfo("PASS wait raw-event navigation: restore the clipped view independently of the detail pane and inspected phase");
    auto *markers = window.traceMarkers();
    const auto selectedEvent = selected();
    const auto activeMarker = markers->getState();
    showRange(graph, rows[out]->ts, rows[in]->ts);
    const auto beforeMarking = std::make_pair(histo->min, histo->max);
    const auto markPhase = [&](ssize_t firstRow, ssize_t lastRow) {
        const auto time = rows[firstRow]->ts + (rows[lastRow]->ts - rows[firstRow]->ts) / 2;
        auto *phase = openSliceMenu(graph, QPoint(xAt(graph, time), graph->taskExtensionRect().top() + 6));
        chooseSliceAction(phase, sliceMenuAction(phase, QStringLiteral("Set A/B to this interval")));
        require(markers->markerAPos() == firstRow && markers->markerBPos() == lastRow && markers->getState() == activeMarker &&
                beforeMarking == std::make_pair(histo->min, histo->max) && selected() == selectedEvent &&
                window.viewPtr()->isVisible(), "marking a wait phase selected the wrong endpoints or moved the current view");
    };
    markPhase(out, wake);
    markPhase(wake, in);
    qInfo("PASS wait slice menu: exact original event and no fabricated reason");
    qInfo("PASS wait interval markers: switch-out to wake and wake to switch-in without moving the view or selection");
    window.resize(840, wide.height());
    window.showTraceDetailsTab(details);
    waitFor([&] { return waitTabs->indexOf(events) >= 0; }, "Related events did not enter the compact tab layout");
    waitTabs->setCurrentWidget(events);
    require(events->isVisible(), "could not open Related events before changing tasks");
    window.showTraceDetailsTab(window.viewPtr());
    const auto beforeTaskSwitch = std::make_pair(histo->min, histo->max);
    tasks->setCurrentIndex(peerTask);
    waitFor(emptyReady, "peer task did not become ready before revisiting a wait");
    tasks->setCurrentIndex(originalTask);
    require(window.viewPtr()->isVisible() && selected() == selectedEvent && markers->markerAPos() == wake &&
            markers->markerBPos() == in && beforeTaskSwitch == std::make_pair(histo->min, histo->max),
            "returning to the wait task changed Events, the viewport, or markers");
    window.showTraceDetailsTab(details);
    require(events->isVisible() && badge->text() == QStringLiteral("Blocked"),
            "revisiting a wait task forgot its Related events page or the inspected phase");
    qInfo("PASS wait task revisit: Related events and inspected phase restored without switching away from Events");
    qInfo("PASS selection details: blocked and runnable phases, %s reason, collapsed panel and event navigation",
          hasReason ? "recorded" : "unknown");
}

void verifyDisplayPreferences(KsMainWindow &window, const QString &mode)
{
    const auto *data = window.traceDataStore();
    expandTask(window, data->rows()[0]->stream_id, 42);
    auto *color = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-color"));
    auto *cpu = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    auto *overlay = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-reschedule-samples"));
    auto *view = window.findChild<QToolButton *>(QStringLiteral("funcgraph-timeline-view"));
    auto *reset = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-reset-display"));
    auto *find = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find"));
    auto *next = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-find-next"));
    auto *kind = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-find-kind"));
    auto *query = window.findChild<QLineEdit *>(QStringLiteral("funcgraph-timeline-find-query"));
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    auto *calls = window.findChild<QSplitter *>(QStringLiteral("funcgraph-function-details-columns"));
    auto *waits = window.findChild<QSplitter *>(QStringLiteral("funcgraph-wait-details-columns"));
    auto *events = window.findChild<QTabWidget *>(QStringLiteral("funcgraph-wait-event-tabs"));
    require(color && cpu && overlay && view && reset && find && next && kind && query && details && calls && waits && events,
            "missing display preference controls");
    require(cpu->currentData().toInt() == -1, "display settings restored an old CPU filter");
    const bool custom = mode == QStringLiteral("read-reset");
    require(color->currentText() == (custom ? QStringLiteral("Function") : QStringLiteral("Context")) &&
            overlay->isChecked() == custom, "display settings did not restore the expected color and overlay");

    const auto share = [](QSplitter *splitter) {
        const auto sizes = splitter->sizes();
        return sizes[0] / double(qMax(1, sizes[0] + sizes[1]));
    };
    const auto checkShare = [&](QSplitter *splitter, double expected) {
        waitFor([&] { return splitter->isVisible() && std::abs(share(splitter) - expected) < 0.02; },
                "the divider width did not match the display preference");
    };
    const auto dragDivider = [&](QSplitter *splitter, double ratio) {
        auto *handle = splitter->handle(1);
        const auto start = handle->mapToGlobal(handle->rect().center());
        const int delta = qRound((ratio - share(splitter)) * (splitter->width() - splitter->handleWidth()));
        const auto target = start + QPoint(delta, 0);
        const auto send = [handle](QEvent::Type type, const QPoint &global, Qt::MouseButton button, Qt::MouseButtons held) {
            QMouseEvent event(type, handle->mapFromGlobal(global), global, button, held, Qt::NoModifier);
            QApplication::sendEvent(handle, &event);
        };
        send(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, target, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, target, Qt::LeftButton, Qt::NoButton);
        checkShare(splitter, ratio);
    };
    const auto inspect = [&](const QString &target, QSplitter *splitter) {
        kind->setCurrentText(target);
        waitFor([&] { return next->isEnabled(); }, "search did not find a detail to inspect");
        next->trigger();
        window.showTraceDetailsTab(details);
        waitFor([&] { return splitter->isVisible(); }, "details column did not open");
    };
    find->trigger();
    query->setText(QStringLiteral("root"));
    inspect(QStringLiteral("All calls"), calls);
    checkShare(calls, custom ? .57 : .38);
    if (mode == QStringLiteral("write"))
        dragDivider(calls, .57);
    inspect(QStringLiteral("Off-CPU: any"), waits);
    checkShare(waits, custom ? .64 : .46);
    if (mode == QStringLiteral("write")) {
        dragDivider(waits, .64);
        color->setCurrentText(QStringLiteral("Function"));
        overlay->setChecked(true);
        require(cpu->findData(0) >= 0, "fixture has no CPU 0 filter");
        cpu->setCurrentIndex(cpu->findData(0));
    } else if (custom) {
        const auto wide = window.size();
        window.resize(820, wide.height());
        waitFor([&] { return events->isHidden(); }, "details did not enter compact layout before reset");
        view->menu()->popup(view->mapToGlobal(view->rect().bottomLeft()));
        require(view->menu()->actions().contains(reset), "reset is not accessible in the View menu");
        view->menu()->hide();
        auto *markers = window.traceMarkers();
        window.markEntry(ssize_t(0), DualMarkerState::A);
        window.markEntry(data->size() - 1, DualMarkerState::B);
        cpu->setCurrentIndex(cpu->findData(0));
        const auto selected = window.viewPtr()->selectedRow();
        const auto *histo = window.graphPtr()->glPtr()->model()->histo();
        const auto range = std::make_pair(histo->min, histo->max);
        color->setCurrentText(QStringLiteral("CPU"));
        reset->trigger();
        require(color->currentText() == QStringLiteral("Context") && !overlay->isChecked() && cpu->currentData().toInt() == 0 &&
                selected == window.viewPtr()->selectedRow() && range == std::make_pair(histo->min, histo->max) &&
                markers->markerAPos() == 0 && markers->markerBPos() == data->size() - 1,
                "reset did not apply defaults or changed the current trace view");
        window.resize(wide);
        checkShare(waits, .46);
        inspect(QStringLiteral("All calls"), calls);
        checkShare(calls, .38);
    }
    qInfo().noquote() << "PASS display preferences:" << mode;
}
#endif
#endif
}

void verifyTraceLoading(KsMainWindow &window, const QString &file, bool truncated)
{
    const auto *data = window.traceDataStore();
    const auto expectedRows = data->size();
    QTemporaryDir files;
    require(expectedRows > 1 && files.isValid(), "trace loading needs a valid trace and a temporary directory");
    const auto extra = files.filePath(QStringLiteral("append copy.dat"));
    const auto sessionFile = files.filePath(QStringLiteral("session.json"));
    require(QFile::copy(file, extra), "could not prepare append trace");
    int started = 0, finished = 0;
    QObject watcher;
    QObject::connect(&window, &KsMainWindow::traceRowsLoading, &watcher, [&] { ++started; });
    QObject::connect(&window, &KsMainWindow::traceRowsLoaded, &watcher, [&] { ++finished; });
    QElapsedTimer timer;
    QVector<qint64> opens, restores;
    for (int trial = 0; trial < 5; ++trial) {
        timer.start();
        window.loadDataFile(file);
        opens.append(timer.nsecsElapsed());
        require(data->size() == expectedRows, "reopening changed the number of rows");
    }
    auto *view = window.viewPtr();
    auto *cpu = view->findChild<QComboBox *>(QStringLiteral("trace-events-cpu"));
    require(cpu && cpu->findData(data->rows()[0]->cpu) > 0, "trace fixture needs a recorded CPU");
    window.showTraceDetailsTab(view);
    cpu->setCurrentIndex(cpu->findData(data->rows()[0]->cpu));
    window.markEntry(expectedRows - 1, DualMarkerState::B);
    window.markEntry(ssize_t(0), DualMarkerState::A);
    view->revealRow(0);
    const auto *marked = data->rows()[0];
    const auto *endMarked = data->rows()[expectedRows - 1];
    const auto eventIdentity = [](const kshark_entry &entry) {
        return std::make_tuple(entry.stream_id, entry.ts, entry.offset, entry.cpu, entry.event_id, entry.pid);
    };
    const auto markAIdentity = eventIdentity(*marked), markBIdentity = eventIdentity(*endMarked);
    auto *histo = window.graphPtr()->glPtr()->model()->histo();
    const auto beforeAppendRange = std::make_pair(histo->min, histo->max);
    const auto beforeAppendFilter = cpu->currentData();
    timer.start();
    window.appendDataFile(extra);
    const auto appendMs = timer.nsecsElapsed() / 1.e6;
    require(data->size() == expectedRows * 2 && data->rows()[window.traceMarkers()->markerAPos()] == marked &&
            data->rows()[window.traceMarkers()->markerBPos()] == endMarked &&
            view->selectedRow() >= 0 && data->rows()[view->selectedRow()] == marked &&
            window.traceMarkers()->getState() == DualMarkerState::A && cpu->currentData() == beforeAppendFilter &&
            beforeAppendRange == std::make_pair(histo->min, histo->max),
            "appending lost a tied-timestamp event, marker state, filter, or viewport");
    qInfo("PASS append preserves exact Events and A/B across tied timestamps, CPU filter and viewport");

    kshark_context *context = nullptr;
    require(kshark_instance(&context) && context->n_streams == 2, "appending did not keep two streams");
    auto *types = view->findChild<QComboBox *>(QStringLiteral("trace-events-type"));
    auto *table = view->eventTable();
    auto *proxy = qobject_cast<QAbstractProxyModel *>(table->model());
    require(types && proxy, "trace loading needs the Events type selector and model");
    auto *search = view->findChild<QWidget *>(QStringLiteral("trace-events-search"));
    require(search && !eventSearchCombos(search).empty(), "missing Events search controls");
    const auto eventColumn = eventSearchCombos(search).front()->findText(QStringLiteral("Event"));
    const auto eventType = proxy->sourceModel()->index(data->rowOf(marked), eventColumn).data();
    require(types->findData(eventType) > 0, "the recorded type is missing from the Events selector");
    types->setCurrentIndex(types->findData(eventType));
    require(proxy->rowCount() > 2, "trace loading needs at least three matching events");
    table->setFixedHeight(72);
    QApplication::processEvents();
    const auto selection = proxy->mapToSource(proxy->index(proxy->rowCount() - 1, 0)).row();
    view->revealRow(selection);
    table->doItemsLayout();
    require(table->verticalScrollBar()->maximum() > 0, "Events table must be scrollable for the session test");
    table->verticalScrollBar()->setValue(0);
    const auto position = view->readingPosition();
    require(position.selected && position.selected != marked && position.top, "failed to prepare the Events reading position");
    const auto selectionIdentity = eventIdentity(*position.selected), topIdentity = eventIdentity(*position.top);
    const auto savedRange = std::make_pair(histo->min, histo->max);
    KsSession session;
    session.saveDataStreams(context);
    session.saveGraphs(context, *window.graphPtr());
    session.saveVisModel(histo);
    session.saveDualMarker(window.traceMarkers(), data);
    session.saveTable(*view);
    session.exportToFile(sessionFile);
    for (int trial = 0; trial < 5; ++trial) {
        timer.start();
        window.loadSession(sessionFile);
        restores.append(timer.nsecsElapsed());
        const auto rowA = window.traceMarkers()->markerAPos();
        const auto rowB = window.traceMarkers()->markerBPos();
        require(data->size() == expectedRows * 2 && rowA >= 0 && rowB >= 0 &&
                eventIdentity(*data->rows()[rowA]) == markAIdentity && eventIdentity(*data->rows()[rowB]) == markBIdentity,
                "restoring did not find the original events for A/B");
        const auto restored = view->readingPosition();
        require(cpu->currentData() == beforeAppendFilter && types->currentData() == eventType,
                "restoring changed the Events filters");
        require(restored.selected && eventIdentity(*restored.selected) == selectionIdentity,
                "restoring changed the selected event");
        if (!restored.top || eventIdentity(*restored.top) != topIdentity) {
            int wanted = -1;
            for (int row = 0; row < proxy->rowCount(); ++row) {
                const int source = proxy->mapToSource(proxy->index(row, 0)).row();
                if (eventIdentity(*data->rows()[source]) == topIdentity)
                    wanted = row;
            }
            qFatal("restoring changed the table top: expected %d, got %d (scroll %d/%d)", wanted, table->rowAt(0),
                   table->verticalScrollBar()->value(), table->verticalScrollBar()->maximum());
        }
        require(window.traceMarkers()->getState() == DualMarkerState::A && std::make_pair(histo->min, histo->max) == savedRange,
                "restoring changed the active marker or timeline range");
    }
    require(started == 11 && finished == started, "loading didn't send one start and completion per operation");
    std::sort(opens.begin(), opens.end());
    std::sort(restores.begin(), restores.end());
    qInfo("PASS trace loading: %zd rows; open p50 %.1f ms, append %.1f ms, restore p50 %.1f ms",
          expectedRows, opens[2] / 1.e6, appendMs, restores[2] / 1.e6);

    const auto invalid = files.filePath(QStringLiteral("invalid.dat"));
    QFile invalidFile(invalid);
    if (truncated) {
        require(QFile::copy(file, invalid) && invalidFile.open(QIODevice::ReadWrite) &&
                invalidFile.resize(invalidFile.size() - 1), "could not prepare truncated trace");
    } else {
        require(invalidFile.open(QIODevice::WriteOnly) && invalidFile.write("not a recording\n") > 0,
                "could not prepare invalid trace");
    }
    invalidFile.close();
    bool showedError = false;
    QTimer dismiss;
    QObject::connect(&dismiss, &QTimer::timeout, &watcher, [&] {
        for (auto *error : window.findChildren<QErrorMessage *>())
            if (error->isVisible()) {
                showedError = true;
                error->reject();
            }
    });
    window.showTraceDetailsTab(view);
    cpu->setCurrentIndex(cpu->findData(data->rows()[0]->cpu));
    window.markEntry(data->size() - 1, DualMarkerState::B);
    view->revealRow(0);
    const auto selected = view->selectedRow();
    const auto filter = cpu->currentData();
    const auto visible = view->eventTable()->model()->rowCount();
    const auto markerA = window.traceMarkers()->markerAPos(), markerB = window.traceMarkers()->markerBPos();
    const auto range = std::make_pair(histo->min, histo->max);
    const QString title = window.windowTitle();
    const auto *oldRows = data->rows();
    const auto unchanged = [&] {
        return started == 11 && finished == started && context->n_streams == 2 &&
               data->rows() == oldRows && data->size() == expectedRows * 2 && window.windowTitle() == title &&
               view->selectedRow() == selected && cpu->currentData() == filter && types->currentData() == eventType &&
               view->eventTable()->model()->rowCount() == visible &&
               window.traceMarkers()->markerAPos() == markerA && window.traceMarkers()->markerBPos() == markerB &&
               range == std::make_pair(histo->min, histo->max);
    };
    const auto reject = [&](const QString &path, bool append) {
        showedError = false;
        dismiss.start(5);
        if (append)
            window.appendDataFile(path);
        else
            window.loadDataFile(path);
        dismiss.stop();
        require(showedError && unchanged(), "failed open or append changed the current workspace");
    };
    reject(files.filePath(QStringLiteral("missing.dat")), false);
    reject(invalid, false);
    reject(invalid, true);
    if (QFileInfo::exists(file + QStringLiteral(".empty.dat"))) {
        reject(file + QStringLiteral(".empty.dat"), false);
        reject(file + QStringLiteral(".empty.dat"), true);
        qInfo("PASS opening or appending an empty recording preserves the workspace");
    }
    QFile saved(sessionFile);
    require(saved.open(QIODevice::ReadOnly), "could not read the saved session");
    const auto savedSession = QJsonDocument::fromJson(saved.readAll()).object();
    const auto rejectSession = [&](const QJsonArray &streams, const QString &name) {
        auto failedSession = savedSession;
        failedSession.insert(QStringLiteral("data streams"), streams);
        QFile rejected(files.filePath(name + QStringLiteral(".json")));
        require(rejected.open(QIODevice::WriteOnly) && rejected.write(QJsonDocument(failedSession).toJson()) > 0,
                "could not write the unavailable session");
        rejected.close();
        showedError = false;
        dismiss.start(5);
        window.loadSession(rejected.fileName());
        dismiss.stop();
        require(unchanged(), "failed session restore changed the current workspace");
        require(showedError, "failed session restore did not show an error");
    };
    const auto savedStreams = savedSession.value(QStringLiteral("data streams")).toArray();
    require(savedStreams.size() == 2, "unable to prepare a session with two streams");
    const auto unavailableStream = [&](const QString &field, const QJsonValue &value) {
        auto streams = savedStreams;
        auto stream = streams.at(1).toObject();
        auto dataFile = stream.value(QStringLiteral("data")).toObject();
        dataFile.insert(field, value);
        stream.insert(QStringLiteral("data"), dataFile);
        streams.replace(1, stream);
        return streams;
    };
    rejectSession(unavailableStream(QStringLiteral("file"), files.filePath(QStringLiteral("missing.dat"))),
                  QStringLiteral("missing-recording"));
    rejectSession(unavailableStream(QStringLiteral("time"), 0), QStringLiteral("changed-recording"));
    rejectSession({}, QStringLiteral("no-recordings"));
    qInfo("PASS session restore guards the workspace when a referenced recording is missing or changed");

    window.loadDataFile(file);
    require(started == 12 && finished == started && data->size() == expectedRows && context->n_streams == 1 &&
            view->eventTable()->model()->rowCount() == expectedRows,
            "a valid replacement did not reset the old analysis after a failed open");
    qInfo("PASS %s recording: failed open/append preserves Events, filters, A/B and viewport; valid replacement works",
          truncated ? "truncated" : "invalid");
    const auto named = file + QStringLiteral(".named.dat");
    if (QFileInfo::exists(named)) {
        window.loadDataFile(named);
        require(started == 13 && finished == started && context->n_streams == 2 && data->size() > 0 &&
                data->rows()[0]->stream_id != 0 && view->eventTable()->model()->rowCount() == data->size(),
                "replacement without top-level events did not load its named buffer");
        qInfo("PASS opening a named buffer with an empty top-level buffer");
    }

    auto legacySession = savedSession;
    auto markers = legacySession.value(QStringLiteral("Markers")).toObject();
    auto legacyMark = [](QJsonObject mark, int row) {
        require(mark.contains(QStringLiteral("anchor")), "saved mark is missing its event anchor");
        mark.remove(QStringLiteral("anchor"));
        mark.insert(QStringLiteral("row"), row);
        return mark;
    };
    markers.insert(QStringLiteral("markA"), legacyMark(markers.value(QStringLiteral("markA")).toObject(), 0));
    markers.insert(QStringLiteral("markB"), legacyMark(markers.value(QStringLiteral("markB")).toObject(), std::numeric_limits<int>::max()));
    legacySession.insert(QStringLiteral("Markers"), markers);
    legacySession.remove(QStringLiteral("EventsView"));
    legacySession.remove(QStringLiteral("CpuTracksExpanded"));
    legacySession.insert(QStringLiteral("ViewTop"), 0);
    QFile legacy(files.filePath(QStringLiteral("legacy.json")));
    require(legacy.open(QIODevice::WriteOnly) && legacy.write(QJsonDocument(legacySession).toJson()) > 0,
            "could not write the legacy session");
    legacy.close();
    window.graphPtr()->cpuTracksAction()->trigger();
    require(!window.graphPtr()->glPtr()->cpuTracksExpanded(), "could not prepare a collapsed timeline before legacy restore");
    window.loadSession(legacy.fileName());
    require(data->size() == expectedRows * 2 && window.traceMarkers()->markerA()._isSet &&
            window.traceMarkers()->markerAPos() == 0 && !window.traceMarkers()->markerB()._isSet &&
            view->localFilters().second.isEmpty(), "legacy session did not restore a valid row or reject an invalid row");
    require(window.graphPtr()->glPtr()->cpuTracksExpanded(), "legacy session should default to expanded CPU tracks");
    qInfo("PASS session restores exact Events and A/B, and bounds-checks legacy marker rows");
}

void verifySessionProjection(KsMainWindow &window, const QString &file)
{
    QTemporaryDir files;
    require(files.isValid(), "could not create the session test directory");
    const auto *data = window.traceDataStore();
    const auto rowsPerStream = data->size();
    require(rowsPerStream > 1, "session projection needs a trace with several rows");
    for (int index = 1; index < 3; ++index) {
        const auto path = files.filePath(QStringLiteral("stream-%1.dat").arg(index));
        require(QFile::copy(file, path), "could not copy the session fixture");
        window.appendDataFile(path);
    }
    kshark_context *context = nullptr;
    require(kshark_instance(&context) && context->n_streams == 3 && data->size() == 3 * rowsPerStream,
            "could not prepare three streams for the session");
    auto *traceGraph = window.graphPtr();
    auto *graph = traceGraph->glPtr();
    const auto *first = data->rows()[0];
    const int cpu = first->cpu, pid = first->pid;
    const auto streams = KsUtils::getStreamIdList(context);
    const int comboCpuStream = first->stream_id;
    const int comboTaskStream = streams[0] == comboCpuStream ? streams[1] : streams[0];
    for (int stream : streams) {
        traceGraph->cpuReDraw(stream, {cpu});
        traceGraph->taskReDraw(stream, {pid});
    }
    traceGraph->comboReDraw(1, {2, comboCpuStream, KSHARK_CPU_DRAW, cpu, comboTaskStream, KSHARK_TASK_DRAW, pid});
    auto *view = window.viewPtr();
    char *rawName = kshark_get_event_name(first);
    const auto type = QString::fromUtf8(rawName);
    std::free(rawName);
    require(!type.isEmpty(), "first row did not have a trace event type");
    view->restoreLocalFilters(cpu, type);
    window.markEntry(data->size() - 1, DualMarkerState::B);
    window.markEntry(ssize_t(0), DualMarkerState::A);
    view->revealRow(0);
    const auto identity = [](const kshark_entry *entry) {
        return std::make_tuple(entry->stream_id, entry->ts, entry->offset, entry->cpu, entry->event_id, entry->pid);
    };
    const auto markerA = identity(data->rows()[0]), markerB = identity(data->rows()[data->size() - 1]);
    const auto *histo = graph->model()->histo();
    const auto range = std::make_pair(histo->min, histo->max);
    const auto sessionPath = files.filePath(QStringLiteral("session.json"));
    KsSession session;
    session.saveDataStreams(context);
    session.saveGraphs(context, *traceGraph);
    session.saveTable(*view);
    session.saveDualMarker(window.traceMarkers(), data);
    session.saveVisModel(graph->model()->histo());
    session.exportToFile(sessionPath);
    const int filteredCount = view->eventTable()->model()->rowCount();
    int graphResets = 0, eventResets = 0;
    QObject observer;
    QObject::connect(graph->model(), &QAbstractItemModel::modelReset, &observer, [&] { ++graphResets; });
    QObject::connect(view->eventTable()->model(), &QAbstractItemModel::modelReset, &observer, [&] { ++eventResets; });
    QVector<double> elapsed;
    for (int trial = 0; trial < 3; ++trial) {
        graphResets = eventResets = 0;
        QElapsedTimer timer;
        timer.start();
        window.loadSession(sessionPath);
        elapsed.append(timer.nsecsElapsed() / 1.e6);
        require(data->size() == 3 * rowsPerStream && view->localFilters() == qMakePair(cpu, type) &&
                view->eventTable()->model()->rowCount() == filteredCount, "session restore changed the recorded events or filters");
        const auto selected = view->selectedRow();
        require(selected >= 0 && identity(data->rows()[selected]) == markerA, "session restore changed the selected event");
        const auto rowA = window.traceMarkers()->markerAPos(), rowB = window.traceMarkers()->markerBPos();
        require(rowA >= 0 && rowB >= 0 && identity(data->rows()[rowA]) == markerA && identity(data->rows()[rowB]) == markerB &&
                range == std::make_pair(histo->min, histo->max), "session restore changed A/B or the time window");
        require(graph->_streamPlots.size() == streams.size(), "session restore changed the plotted streams");
        for (const int stream : streams) {
            const auto &plots = graph->_streamPlots[stream];
            require(plots._cpuList == QVector<int>{cpu} && plots._taskList == QVector<int>{pid},
                    "session restore did not apply exact per-stream plots");
        }
        require(graph->_comboPlots.size() == 1 && graph->_comboPlots[0].size() == 2 &&
                graph->_comboPlots[0][0]._streamId == comboCpuStream && graph->_comboPlots[0][0]._id == cpu &&
                graph->_comboPlots[0][0]._type == KSHARK_CPU_DRAW &&
                graph->_comboPlots[0][1]._streamId == comboTaskStream && graph->_comboPlots[0][1]._id == pid &&
                graph->_comboPlots[0][1]._type == KSHARK_TASK_DRAW,
                "session restore changed the combo plot");
        qInfo("Session restore: %.1f ms; %d timeline resets, %d Events resets", elapsed.back(), graphResets, eventResets);
        require(graphResets <= 5 && eventResets <= 2, "session restore rebuilt intermediate plot or filter states");
        waitFor([&] {
            const auto &mark = window.traceMarkers()->markerA()._mark;
            return mark.cpuIsVisible() && mark.taskIsVisible() && mark.comboIsVisible();
        }, "restored marker did not reach the CPU, task and combo plots after painting");
    }
    std::sort(elapsed.begin(), elapsed.end());
    qInfo("PASS session projection: %zd rows across three streams, %.1f ms p50", data->size(), elapsed[1]);
}

void verifySlowTraceLoading(KsMainWindow &window, const QString &file)
{
    const auto *data = window.traceDataStore();
    const auto expectedRows = data->size();
    require(expectedRows >= 1000000, "slow loading needs a large trace");
    int ticks = 0;
    bool sawProgress = false;
    bool preventedClose = false;
    QTimer heartbeat;
    QObject::connect(&heartbeat, &QTimer::timeout, &window, [&] {
        ++ticks;
        auto *progress = window.findChild<QDialog *>(QStringLiteral("trace-loading-progress"));
        if (progress && progress->isVisible() && !sawProgress) {
            sawProgress = true;
            preventedClose = !window.close() && window.isVisible();
        }
    });
    QElapsedTimer time;
    time.start();
    heartbeat.start(5);
    window.loadDataFile(file);
    heartbeat.stop();
    require(ticks > 1 && (!sawProgress || preventedClose) && window.isVisible() &&
                !window.findChild<QDialog *>(QStringLiteral("trace-loading-progress")) && data->size() == expectedRows,
            "the GUI stopped processing timers, allowed closing while reading, or left transient loading state behind");
    qInfo("PASS slow loading: %zd rows in %lld ms; %d GUI ticks, progress %s", expectedRows,
          static_cast<long long>(time.elapsed()), ticks, sawProgress ? "shown" : "not needed");
}

void verifyCpuMerge(const KsDataStore *data, int activeCpus)
{
    require(activeCpus >= 1 && data->size() > activeCpus && data->size() % activeCpus == 0,
            "expected equally sized recordings for all active CPUs");
    auto **rows = data->rows();
    std::vector<int> cpus;
    for (int index = 0; index < activeCpus; ++index) {
        require(rows[index]->ts == rows[0]->ts && (index == 0 || rows[index - 1]->cpu < rows[index]->cpu),
                "identical timestamps should merge in CPU order");
        cpus.push_back(rows[index]->cpu);
    }
    for (ssize_t row = 0; row < data->size(); row += activeCpus) {
        require(row == 0 || rows[row - 1]->ts < rows[row]->ts, "merged CPU groups are not ordered by timestamp");
        for (int index = 0; index < activeCpus; ++index) {
            require(rows[row + index]->ts == rows[row]->ts && rows[row + index]->cpu == cpus[index] &&
                    (row == 0 || rows[row + index - activeCpus]->offset < rows[row + index]->offset),
                    "CPU merge lost, reordered, or duplicated a recorded event");
        }
    }
}

void verifyRecentTraces(const QString &mode, const QString &trace)
{
    KsMainWindow window;
    window.show();
    QApplication::processEvents();
    auto *start = window.findChild<QWidget *>(QStringLiteral("trace-start-page"));
    auto *open = window.findChild<QPushButton *>(QStringLiteral("trace-start-open"));
    auto *list = window.findChild<QListWidget *>(QStringLiteral("trace-start-recent"));
    auto *menu = window.findChild<QMenu *>(QStringLiteral("trace-open-recent"));
    auto *details = window.findChild<QWidget *>(QStringLiteral("trace-details"));
    require(start && start->isVisible() && open && open->isVisible() && list && menu && details && !details->isVisible(),
            "empty window does not show the trace start page instead of the workspace");
    window.activateWindow();
    waitFor([&] { return window.isActiveWindow(); }, "could not activate the start page");
    if (list->count())
        require(list->hasFocus() && list->currentRow() == 0, "start page did not focus the newest recording for keyboard use");
    else
        require(open->hasFocus(), "empty start page did not focus Open Trace File");
    const auto original = QFileInfo(trace).absoluteFilePath();
    const auto copy = QDir(QString::fromLocal8Bit(qgetenv("KS_USER_CACHE_DIR"))).filePath(QFileInfo(original).fileName());
    const auto paths = [&] {
        QStringList result;
        for (int row = 0; row < list->count(); ++row)
            result.append(list->item(row)->toolTip());
        return result;
    };
    const auto verifyRecentRow = [&](int row, const QString &path) {
        const auto *item = list->item(row);
        const QFileInfo recording(path);
        require(item && item->text() == recording.fileName() && item->toolTip() == path &&
                item->data(Qt::AccessibleTextRole).toString().contains(recording.absolutePath()) &&
                list->sizeHintForRow(row) >= 2 * list->fontMetrics().height(),
                "recent trace row did not separate the file name and directory with a full accessible path");
    };
#ifdef KS_HAS_START_PAGE_SESSION_RESTORE
    auto *restore = window.findChild<QPushButton *>(QStringLiteral("trace-start-restore"));
    auto *openSession = window.findChild<QPushButton *>(QStringLiteral("trace-start-open-session"));
    const auto *data = window.traceDataStore();
    require(!data->size(), "start page opened the session automatically");
    window.resize(520, window.height());
    QApplication::processEvents();
    require(openSession && openSession->isVisible() && openSession->isEnabled() && window.width() <= 520 &&
            start->rect().contains(QRect(openSession->mapTo(start, QPoint()), openSession->size())) &&
            (!restore || start->rect().contains(QRect(restore->mapTo(start, QPoint()), restore->size()))),
            "the start page cannot open a saved session in a narrow window");
    if (mode == QStringLiteral("write")) {
        require(!restore, "a fresh start offers to restore a nonexistent session");
#ifdef KS_HAS_STARTUP_MODES
        window.restoreLastSession();
        require(start->isVisible() && !data->size() && !QApplication::activeModalWidget() &&
                window.statusBar()->currentMessage().contains(QStringLiteral("No saved session")),
                "launching without a saved session should leave the start page usable");
#endif
    } else {
        require(restore && restore->isVisible() && restore->isEnabled(), "saved session has no start page restore action");
    }
#endif
    if (mode == QStringLiteral("write")) {
        require(paths().isEmpty(), "new user sees existing history");
        bool choseFile = false;
        QTimer::singleShot(0, &window, [&] {
            if (auto *chooser = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                choseFile = true;
                chooser->reject();
            }
        });
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        require(choseFile && start->isVisible() && open->hasFocus(),
                "Return on the empty start page did not open the file picker or restore focus after cancel");
        require(QFile::copy(original, copy), "cannot create second trace with identical basename");
        int loads = 0;
        QObject::connect(&window, &KsMainWindow::traceRowsLoading, &window, [&] {
            if (++loads == 1)
                window.loadDataFile(copy);
        });
        window.loadDataFile(original);
        require(loads == 1 && !start->isVisible() && details->isVisible() && paths() == QStringList{original},
                "loading the first trace did not replace the start page or allowed a nested load");
        window.loadDataFile(copy);
        require(paths() == QStringList{copy, original}, "recent traces should be newest-first");
        verifyRecentRow(0, copy);
        verifyRecentRow(1, original);
        window.loadDataFile(QFileInfo(original).absolutePath() + "/./" + QFileInfo(original).fileName());
        require(paths() == QStringList{original, copy}, "opening a known trace duplicated it instead of moving it to the top");
#ifdef KS_HAS_START_PAGE_SESSION_RESTORE
        require(data->size() >= 2, "saved session needs at least two events");
        auto *view = window.viewPtr();
        view->restoreLocalFilters(data->rows()[0]->cpu, {});
        window.markEntry(data->size() - 1, DualMarkerState::B);
        window.markEntry(ssize_t(0), DualMarkerState::A);
        view->revealRow(0);
        require(view->selectedRow() == 0, "could not prepare a selected row for the session");
    } else if (mode == QStringLiteral("blank-exit")) {
        require(paths() == QStringList{original, copy}, "blank window did not keep recent traces");
    } else if (mode == QStringLiteral("restore") || mode == QStringLiteral("direct-restore") || mode == QStringLiteral("open-saved")) {
        if (mode == QStringLiteral("open-saved")) {
            const auto namedSession = QFileInfo(window.lastSessionFile()).absoluteDir().filePath(QStringLiteral("Saved analysis.json"));
            require(QFile::copy(window.lastSessionFile(), namedSession), "could not prepare a named workspace");
            const auto chooseFile = [&](const QString &path) {
                QTimer::singleShot(0, &window, [path] {
                    auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                    require(dialog && dialog->windowTitle() == QStringLiteral("Open Saved Session") &&
                            dialog->nameFilters().join(QLatin1Char(' ')).contains(QStringLiteral("*.json")),
                            "the start page did not open a session file chooser");
                    if (path.isEmpty()) {
                        dialog->reject();
                    } else {
                        dialog->selectFile(path);
                        static_cast<QDialog *>(dialog)->accept();
                    }
                });
                QTest::mouseClick(openSession, Qt::LeftButton);
            };
            chooseFile({});
            require(start->isVisible() && data->size() == 0 && paths() == QStringList{original, copy},
                    "canceling the workspace chooser changed the start page");
            chooseFile(namedSession);
        } else {
#ifdef KS_HAS_STARTUP_MODES
            if (mode == QStringLiteral("direct-restore"))
                window.restoreLastSession();
            else
#endif
                QTest::mouseClick(restore, Qt::LeftButton);
        }
        require(!start->isVisible() && details->isVisible() && data->size() >= 2,
                "restoring from the start page did not reopen the saved trace");
        const auto *view = window.viewPtr();
        auto *markers = window.traceMarkers();
        require(view->selectedRow() == 0 && view->localFilters().first == data->rows()[0]->cpu &&
                markers->markerAPos() == 0 && markers->markerBPos() == data->size() - 1,
                "closing a blank window or restoring from the start page lost the saved markers, filter, or selection");
        require(paths() == QStringList{original, copy}, "restoring the session changed the recent traces list");
        qInfo("PASS start page session (%s): no automatic restore, blank exit preserves session, restore keeps Events and A/B",
              qPrintable(mode));
#endif
    } else if (mode == QStringLiteral("read-clear")) {
        require(paths() == QStringList{original, copy}, "recent paths did not survive restart");
        verifyRecentRow(0, original);
        verifyRecentRow(1, copy);
        require(QFile::remove(copy), "failed to prepare a missing recent trace");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Down);
        require(list->currentRow() == 1 && start->isVisible(), "Down did not browse the history without opening it");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        require(paths() == QStringList{original} && list->hasFocus() && list->currentRow() == 0 && start->isVisible() &&
                window.statusBar()->currentMessage().contains(copy), "removing a missing recording interrupted keyboard navigation");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        waitFor([&] { return !start->isVisible() && details->isVisible() && window.windowTitle().contains(original); },
                "Return did not open the focused trace from the start page");
        require(QFile::copy(original, copy), "failed to recreate the secondary trace");
        window.loadDataFile(copy);
        menu->actions().at(1)->trigger();
        waitFor([&] { return window.windowTitle().contains(original); }, "the Open Recent menu did not reopen a recording");
        require(QFile::remove(copy), "failed to recreate the missing recent path");
        menu->actions().at(1)->trigger();
        waitFor([&] { return paths() == QStringList{original}; }, "the Open Recent menu did not remove a stale entry");
        require(window.windowTitle().contains(original) && details->isVisible() && window.statusBar()->currentMessage().contains(copy),
                "opening a missing recent file from the menu replaced the active workspace");
        qInfo("PASS start page keyboard: focus newest, browse with arrows, skip a missing file, and open with Return");
        const auto withoutSuffix = QDir(QString::fromLocal8Bit(qgetenv("KS_USER_CACHE_DIR")))
                                       .filePath(QStringLiteral("trace recording without suffix"));
        require(QFile::copy(original, withoutSuffix), "failed to prepare a trace without a filename suffix");
        window.loadDataFile(withoutSuffix);
        require(paths() == QStringList{withoutSuffix, original} && window.windowTitle().contains(withoutSuffix),
                "a trace recognized by its file signature did not load without a .dat suffix");
        menu->actions().last()->trigger();
        QApplication::processEvents();
        require(paths().isEmpty() && !menu->actions().first()->isEnabled() && QFileInfo::exists(original),
                "clearing recent traces did not preserve the recording and clear both lists");
    } else {
        require(mode == QStringLiteral("empty") && paths().isEmpty() && !menu->actions().first()->isEnabled(),
                "cleared history reappeared after restart");
    }
    window.close();
}

#ifdef KS_HAS_SESSION_EXTENSIONS
void verifyFuncGraphSession(const QString &mode, const QString &trace, const QString &plugin)
{
    KsMainWindow window;
    window.registerPlugins(plugin);
    window.resize(840, 820);
    window.show();
    QApplication::processEvents();
    auto *title = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-title"));
    auto *badge = window.findChild<QLabel *>(QStringLiteral("funcgraph-function-details-badge"));
    auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
    auto *depth = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-depth"));
    auto *cpu = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-cpu"));
    require(title && badge && task && depth && cpu, "missing FuncGraph session controls");
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
    auto *toolbarToggle = window.findChild<QAction *>(QStringLiteral("funcgraph-timeline-toggle"));
    require(toolbarToggle && !toolbarToggle->isEnabled() && !toolbarToggle->isChecked(),
            "Timeline toolbar button is active without a recording");
    QObject::connect(&window, &KsMainWindow::traceRowsLoading, &window, [toolbarToggle] {
        require(!toolbarToggle->isEnabled(), "Timeline toolbar button is active while loading a recording");
    });
#endif
    auto *view = window.viewPtr();
    auto *markers = window.traceMarkers();
    auto *graph = window.graphPtr()->glPtr();
    auto *cpuTracks = window.graphPtr()->cpuTracksAction();
    const auto *histo = graph->model()->histo();
    const auto *data = window.traceDataStore();
    const bool append = mode.endsWith(QStringLiteral("-append"));
    const bool wait = mode.endsWith(QStringLiteral("-wait-session")) || mode.endsWith(QStringLiteral("-wait-append"));
    const bool deepStack = mode.contains(QStringLiteral("-stack-"));
    const bool directCalls = mode.contains(QStringLiteral("-callees-"));
    const auto presetCase = qEnvironmentVariable("FG_TEST_SESSION_PRESET");
    const bool testSessionPreset = !wait && !append && !presetCase.isEmpty();
    auto *preset = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-preset"));
    auto *source = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-source"));
    auto *summary = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-text"));
    require(!testSessionPreset || (preset && source && summary), "missing preset picker or metadata pane");
    auto *readingTabs = window.findChild<QTabWidget *>(QString::fromLatin1(wait ? "funcgraph-wait-summary-tabs"
                                                                             : "funcgraph-function-details-overview-tabs"));
    auto *readingPage = window.findChild<QWidget *>(QString::fromLatin1(wait ? "funcgraph-wait-details-events"
        : directCalls ? "funcgraph-direct-calls-page" : append || deepStack ? "funcgraph-call-stack-page" : "funcgraph-function-details-source-page"));
    require(readingTabs && readingPage, "missing the compact inspection reading pane");
    auto *stack = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-function-details-stack"));
    auto *stackRange = window.findChild<QToolButton *>(QStringLiteral("funcgraph-call-stack-range"));
    auto *older = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-stack-older"));
    auto *newer = window.findChild<QPushButton *>(QStringLiteral("funcgraph-call-stack-newer"));
    require(!deepStack || (stack && stackRange && older && newer), "missing deep stack controls");
    const auto stackPosition = [&] {
        return QJsonObject{{QStringLiteral("range"), stackRange->text()}, {QStringLiteral("frames"), stack->toPlainText()},
                           {QStringLiteral("scroll"), stack->verticalScrollBar()->value()}};
    };
    const auto checkStack = [&](const QJsonObject &position) {
        require(stack->isVisible() && older->isEnabled() && newer->isEnabled() && stackPosition() == position,
                "workspace did not resume the original stack page and scroll position");
    };
    auto *callees = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-direct-calls"));
    auto *previousCallees = window.findChild<QPushButton *>(QStringLiteral("funcgraph-direct-calls-previous"));
    auto *nextCallees = window.findChild<QPushButton *>(QStringLiteral("funcgraph-direct-calls-next"));
    auto *details = window.findChild<QWidget *>(QStringLiteral("funcgraph-function-details"));
    require(!directCalls || (callees && previousCallees && nextCallees && details), "missing Direct Calls workspace controls");
    const auto calleeOffsets = [&] {
        QJsonArray offsets;
        for (auto block = callees->document()->begin(); block.isValid(); block = block.next()) {
            for (auto item = block.begin(); !item.atEnd(); ++item) {
                const auto href = item.fragment().charFormat().anchorHref();
                if (href.isEmpty())
                    continue;
                bool ok = false;
                const auto row = href.mid(sizeof("trace-call:") - 1).toLongLong(&ok);
                require(href.startsWith(QStringLiteral("trace-call:")) && ok && row >= 0 && row < data->size() &&
                        data->rows()[row]->stream_id == data->rows()[markers->markerAPos()]->stream_id && data->rows()[row]->pid == 42,
                        "Direct Calls linked to the wrong recording or task");
                offsets.append(QString::number(data->rows()[row]->offset));
            }
        }
        return offsets;
    };
    const auto checkCallees = [&](const QJsonObject &position) {
        waitFor([&] { return callees->isVisible() && calleeOffsets() == position.value(QStringLiteral("offsets")).toArray(); },
                "workspace did not resume the exact Direct Calls page");
        require(previousCallees->isEnabled() && nextCallees->isEnabled() &&
                callees->verticalScrollBar()->value() == position.value(QStringLiteral("scroll")).toInt(),
                "workspace lost the Direct Calls scroll or paging controls");
    };
    const ssize_t inspectionRow = directCalls ? 0 : deepStack ? 1023 : wait ? 2 : 71, taskRow = wait ? 0 : inspectionRow;
    const ssize_t eventRow = directCalls ? 9001 : 0, finalRow = directCalls ? 27142 : deepStack ? 2047 : wait ? 3 : 74;
    const int depthLimit = wait ? 0 : 1;
    if (append || mode.startsWith(QStringLiteral("write-"))) {
        window.loadDataFile(trace);
        require(data->size() == finalRow + 1, "unexpected number of records in the FuncGraph workspace fixture");
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
        require(toolbarToggle->isEnabled() && !toolbarToggle->isChecked(), "opening a recording did not enable the Timeline toolbar button");
#endif
        window.markEntry(eventRow, DualMarkerState::A);
        window.markEntry(finalRow, DualMarkerState::B);
        inspectFromEvents(window, inspectionRow, wait ? QStringLiteral("funcgraph-inspect-wait") : QStringLiteral("funcgraph-inspect-event"));
        waitFor([&] { return title->isVisible() && (wait ? badge->text() == QStringLiteral("Woken · runnable") : depth->isEnabled()); },
                "could not prepare the inspected call or wait");
        depth->setCurrentIndex(depth->findData(depthLimit));
        cpu->setCurrentIndex(cpu->findData(data->rows()[taskRow]->cpu));
        cpuTracks->trigger();
        require(!graph->cpuTracksExpanded() && !cpuTracks->isChecked(), "failed to collapse the CPU tracks before saving");
        view->revealRow(eventRow);
        require(view->selectedRow() == eventRow && title->isVisible(), "failed to separate the Events row from the inspection");
        waitFor([&] { return readingTabs->indexOf(readingPage) >= 0; }, "inspection did not enter the compact layout");
        readingTabs->setCurrentWidget(readingPage);
        require(readingPage->isVisible(), "failed to select a detail subpage before saving");
        QJsonObject savedStack, savedCallees;
        if (deepStack) {
            for (int step = 0; step < 3; ++step) {
                require(older->isEnabled(), "not enough recorded stack pages");
                older->click();
            }
            require(stackRange->text() == QStringLiteral("Frames 769–832 of 1024"), "wrong initial page for the saved stack");
            auto *scroll = stack->verticalScrollBar();
            waitFor([&] { return scroll->maximum() > 2; }, "the saved stack page could not scroll");
            scroll->setValue(scroll->maximum() / 3);
            savedStack = stackPosition();
        }
        if (directCalls) {
            waitFor([&] { return nextCallees->isEnabled(); }, "could not find the first complete Direct Calls page");
            nextCallees->click();
            QJsonArray offsets;
            for (ssize_t index = 32; index < 64; ++index)
                offsets.append(QString::number(data->rows()[2 * index + 18003]->offset));
            waitFor([&] { return calleeOffsets() == offsets && nextCallees->isEnabled(); }, "could not find the tied calls on page two");
            auto *scroll = callees->verticalScrollBar();
            waitFor([&] { return scroll->maximum() > 2; }, "page two could not scroll");
            scroll->setValue(scroll->maximum() / 3);
            savedCallees = {{QStringLiteral("offsets"), offsets}, {QStringLiteral("scroll"), scroll->value()}};
            if (!append) {
                auto *tabs = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
                require(tabs && tabs->currentIndex() != 0, "the inspection tab is not active");
                tabs->setCurrentIndex(0);
                const auto originalTask = task->currentData();
                const auto originalRange = std::make_pair(histo->min, histo->max);
                const auto peer = task->findData(QVariantList{data->rows()[0]->stream_id, 51});
                require(peer >= 0, "missing peer task");
                const auto switchBack = [&] {
                    task->setCurrentIndex(peer);
                    waitFor([&] { return !graph->taskExtensionRect().isEmpty(); }, "peer task did not index");
                    task->setCurrentIndex(task->findData(originalTask));
                    waitFor([&] { return !graph->taskExtensionRect().isEmpty(); }, "original task did not return");
                    require(view->isVisible() && !details->isVisible() && callees->document()->isEmpty(), "task switch rendered hidden Direct Calls");
                    window.showTraceDetailsTab(details);
                };
                switchBack();
                const auto pending = callees->toPlainText();
                require(pending.contains(QStringLiteral("Restoring page 2")), "sparse restoration did not yield with the intended page");
                tabs->setCurrentIndex(0);
                QTest::qWait(25);
                require(callees->toPlainText() == pending, "hidden restoration finished in the background");
                switchBack();
                checkCallees(savedCallees);
                require(view->selectedRow() == eventRow && markers->markerAPos() == eventRow && markers->markerBPos() == finalRow &&
                        originalRange == std::make_pair(histo->min, histo->max), "task switch moved Events, A/B, or the timeline range");
                tabs->setCurrentIndex(0);
            }
        }
        if (testSessionPreset) {
            waitFor([&] { return preset->findData(QStringLiteral("beta")) >= 0; }, "preset list did not load before saving");
            preset->setCurrentIndex(presetCase == QStringLiteral("none") ? 1 : presetCase == QStringLiteral("default") ? 0 :
                                    preset->findData(QStringLiteral("beta")));
            if (preset->currentIndex() >= 2) {
                waitFor([&] { return source->toPlainText().contains(QStringLiteral("beta.c:42")); },
                        "could not prepare the selected kernel preset before saving");
            }
        }
        if (append) {
            const auto *event = data->rows()[eventRow];
            const auto *inspected = data->rows()[inspectionRow];
            const auto *end = data->rows()[finalRow];
            const auto chosenTask = task->currentData();
            const auto chosenCpu = cpu->currentData();
            const auto titleText = title->text(), badgeText = badge->text();
            const auto range = std::make_pair(histo->min, histo->max);
            const auto filters = view->localFilters();
            window.appendDataFile(trace);
            require(data->size() == 2 * (finalRow + 1) && (directCalls ? data->rowOf(event) > eventRow : data->rowOf(inspected) > inspectionRow),
                    "appended trace must interleave original rows and keep their identities");
            waitFor([&] { return title->isVisible() && title->text() == titleText && badge->text() == badgeText &&
                                 task->currentData() == chosenTask; },
                    "append lost the original task or inspected interval");
            require(readingTabs->currentWidget() == readingPage && readingPage->isVisible(),
                    "append switched the reading subpage");
            if (deepStack)
                checkStack(savedStack);
            if (directCalls)
                checkCallees(savedCallees);
            require(cpu->currentData() == chosenCpu &&
                    depth->currentData().toInt() == depthLimit && !graph->cpuTracksExpanded(),
                    "append changed the FuncGraph filters or expanded CPU tracks");
            require(view->selectedRow() == data->rowOf(event) && view->localFilters() == filters &&
                    markers->markerAPos() == data->rowOf(event) && markers->markerBPos() == data->rowOf(end) &&
                    range == std::make_pair(histo->min, histo->max), "append moved Events, A/B, or the timeline range");
            if (wait) {
                auto *events = qobject_cast<QTextBrowser *>(readingPage);
                require(events, "could not find the restored wait's related events");
                clickTraceLink(events, QStringLiteral("trace-event:%1").arg(data->rowOf(inspected)));
            } else {
                auto *eventButton = window.findChild<QToolButton *>(QStringLiteral("funcgraph-selection-events"));
                require(eventButton && eventButton->isVisible() && eventButton->menu() &&
                        !eventButton->menu()->actions().isEmpty(), "could not find the restored call's original-event menu");
                auto *entryAction = eventButton->menu()->actions().front();
                require(entryAction->text() == QStringLiteral("Entry event"), "could not find the restored call's entry action");
                entryAction->trigger();
            }
            require(view->selectedRow() == data->rowOf(inspected), "details opened the wrong event after append");
            require(details && view->isVisible() && !details->isVisible(), "original event did not leave Events in front");
            window.appendDataFile(trace);
            require(data->size() == 3 * (finalRow + 1), "could not append while reading Events");
            waitFor([&] { return !graph->taskExtensionRect().isEmpty(); }, "task did not reindex while Events was open");
            require(view->isVisible() && view->selectedRow() == data->rowOf(inspected) && !details->isVisible(),
                    "restoring a hidden inspection switched away from Events");
            if (deepStack)
                require(stack->document()->isEmpty(), "append rendered a hidden stack");
            if (directCalls)
                require(callees->document()->isEmpty(), "append rendered hidden Direct Calls");
            window.showTraceDetailsTab(details);
            require(readingTabs->currentWidget() == readingPage && readingPage->isVisible() && title->text() == titleText,
                    "returning from Events did not reopen the restored reading subpage");
            if (deepStack) {
                checkStack(savedStack);
                qInfo("PASS appending preserves the deep stack page and scroll, including while Events is in front");
            }
            if (directCalls)
                checkCallees(savedCallees);
            qInfo("PASS FuncGraph append: preserved exact %s inspection, detail subpage, task filters, Events, A/B and range",
                  wait ? "wait" : "call");
            window.close();
            return;
        }
        QFile expected(window.lastSessionFile() + QStringLiteral(".expected"));
        auto state = QJsonObject{{QStringLiteral("title"), title->text()}, {QStringLiteral("badge"), badge->text()},
            {QStringLiteral("min"), QString::number(histo->min)}, {QStringLiteral("max"), QString::number(histo->max)}};
        if (deepStack)
            state.insert(QStringLiteral("stack"), savedStack);
        if (directCalls)
            state.insert(QStringLiteral("callees"), savedCallees);
        require(expected.open(QIODevice::WriteOnly) && expected.write(QJsonDocument(state).toJson()) > 0,
                "could not record the expected session state");
    } else {
        const bool resave = mode.startsWith(QStringLiteral("resave-"));
        require(resave || mode.startsWith(QStringLiteral("restore-")), "unexpected FuncGraph session test mode");
        auto *restore = window.findChild<QPushButton *>(QStringLiteral("trace-start-restore"));
        require(restore && restore->isVisible() && data->size() == 0, "saved session did not appear on the start page");
        QFile expected(window.lastSessionFile() + QStringLiteral(".expected"));
        require(expected.open(QIODevice::ReadOnly), "missing expected session state");
        const auto state = QJsonDocument::fromJson(expected.readAll()).object();
        QTest::mouseClick(restore, Qt::LeftButton);
        require(data->size() == finalRow + 1, "session did not reload the recording");
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
        require(toolbarToggle->isEnabled() && toolbarToggle->isChecked(),
                "restoring an expanded Timeline did not check the toolbar button");
#endif
        if (resave) {
            require(!title->isVisible() || title->text() != state.value(QStringLiteral("title")).toString(),
                    "the inspected interval was already restored before the early save");
            require(window.close(), "could not close the window before the restored task finished indexing");
            return;
        }
        const auto nativeRange = QString::number(histo->min) + QStringLiteral("–") + QString::number(histo->max);
        if (directCalls) {
            waitFor([&] { return !graph->taskExtensionRect().isEmpty(); }, "restored task did not index");
            require(view->isVisible() && !details->isVisible() && callees->document()->isEmpty(), "session rendered hidden Direct Calls");
            window.showTraceDetailsTab(details);
        }
        waitFor([&] { return title->isVisible() && title->text() == state.value(QStringLiteral("title")).toString() &&
                             badge->text() == state.value(QStringLiteral("badge")).toString(); },
                "session did not restore the inspected call or wait and details page");
        require(readingTabs->currentWidget() == readingPage && readingPage->isVisible(),
                "session did not restore the detail subpage");
        if (deepStack) {
            checkStack(state.value(QStringLiteral("stack")).toObject());
            qInfo("PASS restarting and saving again before indexing preserves the deep stack page and scroll");
        }
        if (directCalls)
            checkCallees(state.value(QStringLiteral("callees")).toObject());
        require(!graph->cpuTracksExpanded() && cpuTracks->isEnabled() && !cpuTracks->isChecked(),
                "session did not restore the collapsed CPU tracks");
        const int inspectedPid = wait ? 42 : data->rows()[taskRow]->pid;
        require(task->currentData().toList().value(1).toInt() == inspectedPid &&
                cpu->currentData().toInt() == data->rows()[taskRow]->cpu && depth->currentData().toInt() == depthLimit,
                "session did not restore the expanded task, CPU and depth");
        require(view->selectedRow() == eventRow, "restoring the FuncGraph inspection changed the selected Events row");
        require(markers->markerAPos() == eventRow && markers->markerBPos() == finalRow,
                "restoring the FuncGraph inspection changed the A/B markers");
        const auto actualRange = QString::number(histo->min) + QStringLiteral("–") + QString::number(histo->max);
        const auto expectedRange = state.value(QStringLiteral("min")).toString() + QStringLiteral("–") + state.value(QStringLiteral("max")).toString();
        if (actualRange != expectedRange)
            qWarning().noquote() << "Expected saved time range" << expectedRange << "native restored" << nativeRange
                                 << "then indexed" << actualRange << "bins" << histo->n_bins << "window width" << window.width();
        require(actualRange == expectedRange, "restoring the FuncGraph inspection changed the saved time range");
        if (testSessionPreset) {
            const bool named = presetCase == QStringLiteral("named");
            const bool none = presetCase == QStringLiteral("none") || presetCase == QStringLiteral("launch-none");
            const QVariant expectedPreset = named ? QVariant(QStringLiteral("beta")) : none ? QVariant(QStringLiteral("")) : QVariant();
            waitFor([&] {
                if (preset->currentData() != expectedPreset)
                    return false;
                if (none)
                    return true;
                if (named)
                    return source->toPlainText().contains(QStringLiteral("beta.c:42"));
                return source->toPlainText().contains(QStringLiteral("alpha.c:8"));
            }, "session did not restore the expected preset and metadata");
            if (none || named) {
                readingTabs->setCurrentWidget(summary->parentWidget());
                const auto expected = none ? QStringLiteral("No source or prototype") : QStringLiteral("int child(int fd)");
                waitFor([&] { return summary->toPlainText().contains(expected); }, "Arguments did not reflect the restored preset");
                readingTabs->setCurrentWidget(readingPage);
            }
            auto *analyze = [&]() -> QAction * {
                for (auto *action : window.findChildren<QAction *>())
                    if (action->text() == QStringLiteral("Analyze with FuncGraph"))
                        return action;
                return nullptr;
            }();
            require(analyze && analyze->isEnabled(), "missing HTML report action");
            bool checked = false;
            QTimer::singleShot(0, &window, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                auto *reportPreset = dialog ? dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-preset")) : nullptr;
                require(reportPreset && reportPreset->currentData() == expectedPreset,
                        "HTML report did not inherit the restored Timeline preset");
                checked = true;
                dialog->reject();
            });
            analyze->trigger();
            require(checked, "HTML report dialog did not open");
            qInfo().noquote() << "PASS restored Timeline and HTML preset:" << presetCase;
        }
        qInfo("PASS FuncGraph session: early resave preserves task, CPU/depth, exact %s and detail subpage without moving Events, A/B or time",
              wait ? "wait" : "call");
    }
    window.close();
}
#endif

void verifyTraceDrop(KsMainWindow &window, const QString &trace)
{
    const auto sendDrop = [&](const QMimeData &mime, bool accepted,
                              Qt::DropActions actions = Qt::CopyAction | Qt::MoveAction) {
        const QPoint point = window.rect().center();
        QDragEnterEvent enter(point, actions, &mime, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(&window, &enter);
        require(enter.isAccepted() == accepted, "unexpected drag acceptance");
        if (!accepted)
            return;
        QDragMoveEvent move(point, actions, &mime, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(&window, &move);
        QDropEvent drop(point, actions, &mime, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(&window, &drop);
        require(enter.dropAction() == Qt::CopyAction && move.isAccepted() && move.dropAction() == Qt::CopyAction &&
                drop.isAccepted() && drop.dropAction() == Qt::CopyAction, "the recording drag must never move the file");
    };

    const auto original = QFileInfo(trace).absoluteFilePath();
    QTemporaryDir files;
    require(files.isValid(), "could not prepare the drop fixtures");
    const auto replacement = files.filePath(QStringLiteral("新 trace without suffix"));
    require(QFile::copy(original, replacement), "could not prepare the replacement trace");
    const auto invalid = files.filePath(QStringLiteral("not a trace.dat"));
    QFile bad(invalid);
    require(bad.open(QIODevice::WriteOnly) && bad.write("not a recording\n") > 0, "could not prepare invalid trace");
    bad.close();

    auto *start = window.findChild<QWidget *>(QStringLiteral("trace-start-page"));
    auto *recent = window.findChild<QListWidget *>(QStringLiteral("trace-start-recent"));
    const auto *data = window.traceDataStore();
    require(window.acceptDrops() && start && start->isVisible() && recent && data->size() == 0,
            "the start page does not accept file drops");
    QMimeData mime;
    mime.setText(original);
    sendDrop(mime, false);
    mime.setUrls({QUrl(QStringLiteral("https://example.invalid/trace.dat"))});
    sendDrop(mime, false);
    mime.setUrls({QUrl::fromLocalFile(files.path())});
    sendDrop(mime, false);
    mime.setUrls({QUrl::fromLocalFile(original), QUrl::fromLocalFile(replacement)});
    sendDrop(mime, false);
    mime.setUrls({QUrl::fromLocalFile(original)});
    sendDrop(mime, false, Qt::MoveAction);
    sendDrop(mime, true);
    waitFor([&] { return !start->isVisible() && data->size() > 0 && window.windowTitle().contains(original); },
            "dropping a local recording did not open it from the start page");
    require(recent->count() == 1 && recent->item(0)->toolTip() == original, "drop did not update recent recordings");

    const auto count = data->size();
    const auto *rows = data->rows();
    window.markEntry(ssize_t(0), DualMarkerState::A);
    bool showedError = false;
    QTimer dismiss;
    QObject::connect(&dismiss, &QTimer::timeout, &window, [&] {
        for (auto *error : window.findChildren<QErrorMessage *>()) {
            if (error->isVisible()) {
                showedError = true;
                error->reject();
            }
        }
    });
    mime.setUrls({QUrl::fromLocalFile(invalid)});
    sendDrop(mime, true);
    dismiss.start(5);
    waitFor([&] { return showedError; }, "an invalid dropped file did not show a read error");
    dismiss.stop();
    require(data->size() == count && data->rows() == rows && window.traceMarkers()->markerAPos() == 0 &&
                recent->count() == 1 && window.windowTitle().contains(original),
            "an invalid drop replaced the workspace or changed its history");

    mime.setUrls({QUrl::fromLocalFile(replacement)});
    sendDrop(mime, true);
    waitFor([&] { return window.windowTitle().contains(replacement); }, "drop did not switch to the suffixless recording");
    require(data->size() == count && recent->count() == 2 && recent->item(0)->toolTip() == replacement &&
                QFileInfo(original).isFile() && QFileInfo(replacement).isFile(),
            "a drop should replace, not append or move files, and keep recent traces in order");
    qInfo("PASS drop opens and replaces local recordings, preserves the workspace on errors, and never moves files");
}

int main(int argc, char **argv)
{
    if (argc == 2 && QByteArray(argv[1]) == "--native-intervals") {
        verifyNativeIntervals();
        return 0;
    }
    require(argc == 4, "usage: calltree-smoke PLUGIN TRACE.dat SCHED-ONLY.dat|--event-table-keys|--inspect-event|--inspect-wait|--inspect-tree|--find-calls|--compact-toolbar|--dense-search|--dense-tree|--task-picker|--large-catalog|--task-first-switch=PID|--task-revisit[=PID]|--task-revisit-baseline=PID|--task-revisit-oversized=PID|--time-ruler|--cursor-time|--zoom-precision|--clone-label|--cramped-labels|--tied-calls|--dense-calls|--dense-waits|--deep-paint|--pointer-hover|--all-levels=N|--stack-reading|--direct-calls|--late-task|--latest-args|--details-sizing|--function-details=recorded|missing|preset|scheduling|no-scheduling|--reschedule-markers=recorded|unmarked|grouped|--wait-pixel|--wait-details=recorded|missing");
    QTemporaryDir settings;
    require(settings.isValid(), "failed to create temporary settings directory");
    const auto optionArg = QByteArray(argv[3]);
    const auto displayChild = optionArg.startsWith("--display-preferences=");
    const auto recentChild = optionArg.startsWith("--recent-traces=");
    const auto settingsPath = displayChild ? qgetenv("FG_TEST_DISPLAY_ROOT") : settings.path().toLocal8Bit();
    require(!settingsPath.isEmpty(), "display preference subprocess needs an isolated settings directory");
    qputenv("XDG_CACHE_HOME", settings.path().toLocal8Bit());
    qputenv("XDG_CONFIG_HOME", settingsPath);
    if (recentChild) {
        const auto recentDir = qgetenv("FG_TEST_RECENT_ROOT");
        require(!recentDir.isEmpty(), "recent traces subprocess needs an isolated cache directory");
        qputenv("KS_USER_CACHE_DIR", recentDir);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    }
    const bool testPreset = QByteArray(argv[3]) == "--function-details=preset";
    const bool testSessionPreset = recentChild && optionArg.endsWith("-funcgraph-session");
    if (testPreset || testSessionPreset) {
        const auto configPath = settings.filePath(QStringLiteral("metadata-config"));
        QFile config(configPath);
        require(config.open(QIODevice::WriteOnly) && config.write("initial\n") == 8, "failed to create fixture config");
        config.close();
        qputenv("FG_CONFIG", configPath.toLocal8Bit());
        const auto helperPath = settings.filePath(QStringLiteral("metadata-helper"));
        QFile helper(helperPath);
        require(helper.open(QIODevice::WriteOnly), "failed to create fixture metadata helper");
        helper.write(R"SCRIPT(#!/bin/sh
while IFS= read -r request; do
    id=${request#*\"id\":}
    id=${id%%,*}
    case "$request" in
        *'"op":"presets"'*)
            names='"alpha","slow","beta","blocked","compact"'
            if [ "$FG_TEST_SESSION_PRESET" = missing ] && [ "$FG_TEST_SESSION_PHASE" != write ]; then
                names='"alpha"'
            fi
            printf '{"id":0,"presets":[%s],"default":"alpha","config_path":"%s"}\n' "$names" "$FG_CONFIG" ;;
        *'"preset":"slow"'*) sleep 0.1; printf '{"id":%s,"source":[{"location":"child at slow.c:8","line":8,"url":"https://github.com/torvalds/linux/blob/v6.18/slow.c#L8"}]}\n' "$id" ;;
        *'"preset":"beta"'*)
            IFS= read -r config < "$FG_CONFIG"
            if [ "$config" = revised ]; then
                file=revised; line=43; url=https://opengrok.example.org/xref/linux/revised.c#43
            else
                file=beta; line=42; url=https://github.com/torvalds/linux/blob/v6.18/beta.c#L42
            fi
            printf '{"id":%s,"source":[{"location":"child at %s.c:%s","line":%s,"url":"%s","code":[[%s,"int child(int fd) {"],[%s,"<span class=\"c-keyword\">return</span> fd &lt; 1;"]]}],"caller_source":[{"location":"root at root.c:18","url":"https://elixir.bootlin.com/linux/v6.18/source/root.c#L18"}],"prototype":"int child(int fd)","argument_names":["fd"]}\n' "$id" "$file" "$line" "$line" "$url" "$((line - 1))" "$line" ;;
        *'"preset":"blocked"'*) : > "$FG_CONFIG.busy"; sleep 0.4; printf '{"id":%s,"error":"obsolete fixture request"}\n' "$id" ;;
        *'"preset":"compact"'*'"function":"root"'*|*'"function":"root"'*'"preset":"compact"'*)
            printf '{"id":%s,"source":[{"location":"root at compact-root.c:21"}],"prototype":"int root(void)"}\n' "$id" ;;
        *'"preset":"compact"'*)
            printf '{"id":%s,"source":[{"location":"child at compact-child.c:22"}],"prototype":"int child(int compact_fd)","argument_names":["compact_fd"]}\n' "$id" ;;
        *'"preset":""'*) printf '{"id":%s}\n' "$id" ;;
        *'"call_site":"root+0x7/0x100"'*) printf '{"id":%s,"source":[{"location":"child at alpha.c:8"}],"caller_source":[{"location":"root at root.c:17"}]}\n' "$id" ;;
        *) printf '{"id":%s,"source":[{"location":"child at alpha.c:8"}]}\n' "$id" ;;
    esac
done
)SCRIPT");
        helper.close();
        require(helper.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner),
                "failed to make fixture metadata helper executable");
        qputenv("FUNCGRAPH_FGREPORT", helperPath.toLocal8Bit());
        qunsetenv(noStartupPreset);
        qunsetenv(startupPresetOverride);
        if (testSessionPreset && qgetenv("FG_TEST_SESSION_PHASE") == "restore") {
            if (qgetenv("FG_TEST_SESSION_PRESET") == "launch-none")
                qputenv(noStartupPreset, "1");
            else if (qgetenv("FG_TEST_SESSION_PRESET") == "launch-named")
                qputenv(startupPresetOverride, "1");
        }
    }
    SmokeApplication app(argc, argv);
#ifdef KS_HAS_SESSION_EXTENSIONS
    if (optionArg == "--funcgraph-append" || optionArg == "--funcgraph-wait-append" || optionArg == "--funcgraph-stack-append" ||
        optionArg == "--funcgraph-callees-append") {
        verifyFuncGraphSession(QString::fromLocal8Bit(optionArg), QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[1]));
        return 0;
    }
#endif
    if (recentChild) {
#ifdef KS_HAS_SESSION_EXTENSIONS
        if (optionArg.endsWith("-funcgraph-session") || optionArg.endsWith("-wait-session") || optionArg.endsWith("-stack-session") ||
            optionArg.endsWith("-callees-session")) {
            verifyFuncGraphSession(QString::fromLocal8Bit(optionArg.mid(sizeof("--recent-traces=") - 1)),
                                   QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[1]));
            return 0;
        }
#endif
        verifyRecentTraces(QString::fromLocal8Bit(optionArg.mid(sizeof("--recent-traces=") - 1)),
                           QString::fromLocal8Bit(argv[2]));
        return 0;
    }
    if (optionArg == "--recent-traces" || optionArg == "--funcgraph-session" || optionArg == "--funcgraph-wait-session" ||
        optionArg == "--funcgraph-stack-session" || optionArg == "--funcgraph-callees-session") {
        const auto suffix = optionArg == "--funcgraph-session" ? QStringLiteral("-funcgraph-session")
            : QString::fromLatin1(optionArg.mid(sizeof("--funcgraph") - 1));
        const QStringList modes = optionArg != "--recent-traces"
            ? QStringList{QStringLiteral("write") + suffix, QStringLiteral("resave") + suffix, QStringLiteral("restore") + suffix}
            : QStringList{QStringLiteral("write"),
#ifdef KS_HAS_START_PAGE_SESSION_RESTORE
                          QStringLiteral("blank-exit"), QStringLiteral("restore"), QStringLiteral("open-saved"),
#endif
#ifdef KS_HAS_STARTUP_MODES
                          QStringLiteral("direct-restore"),
#endif
                          QStringLiteral("read-clear"), QStringLiteral("empty")};
        const auto presetCases = optionArg == "--funcgraph-session"
            ? QStringList{QStringLiteral("named"), QStringLiteral("none"), QStringLiteral("default"), QStringLiteral("missing"),
                          QStringLiteral("launch-none"), QStringLiteral("launch-named")}
            : QStringList{QString()};
        for (const auto &presetCase : presetCases) {
            QTemporaryDir state;
            require(state.isValid(), "failed to create isolated session state");
            for (const auto &mode : modes) {
                QProcess child;
                auto env = QProcessEnvironment::systemEnvironment();
                env.insert(QStringLiteral("FG_TEST_RECENT_ROOT"), state.path());
                env.insert(QStringLiteral("FG_TEST_SESSION_PRESET"), presetCase);
                env.insert(QStringLiteral("FG_TEST_SESSION_PHASE"), mode.section(QLatin1Char('-'), 0, 0));
                child.setProcessEnvironment(env);
                child.setProcessChannelMode(QProcess::ForwardedChannels);
                child.start(app.applicationFilePath(), {QString::fromLocal8Bit(argv[1]), QString::fromLocal8Bit(argv[2]),
                    QStringLiteral("--recent-traces=") + mode});
                require(child.waitForStarted(5000) && child.waitForFinished(15000) &&
                        child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0, "recent trace subprocess failed");
            }
        }
        return 0;
    }
#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
    if (optionArg == "--display-preferences") {
        for (const auto *mode : {"write", "read-reset", "defaults"}) {
            QProcess child;
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("FG_TEST_DISPLAY_ROOT"), settings.path());
            child.setProcessEnvironment(env);
            child.setProcessChannelMode(QProcess::ForwardedChannels);
            child.start(app.applicationFilePath(), {QString::fromLocal8Bit(argv[1]), QString::fromLocal8Bit(argv[2]),
                QStringLiteral("--display-preferences=") + QString::fromLatin1(mode)});
            require(child.waitForStarted(5000) && child.waitForFinished(15000) &&
                    child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0, "display preference subprocess failed");
        }
        return 0;
    }
#endif
    KsMainWindow window;
    window.registerPlugins(QString::fromLocal8Bit(argv[1]));
#ifdef KS_HAS_TRACE_DETAILS
    window.resize(1440, 880);
#endif
    window.show();
    QTimer::singleShot(0, &window, [&] {
        if (optionArg == "--trace-drop") {
            verifyTraceDrop(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        QElapsedTimer loadTimer;
        const bool cpuMerge = optionArg.startsWith("--cpu-merge=");
        if (optionArg == "--dense-local-event-filters" || cpuMerge)
            loadTimer.start();
        window.loadDataFile(QString::fromLocal8Bit(argv[2]));
        if (cpuMerge) {
            const double elapsed = loadTimer.nsecsElapsed() / 1.e6;
            const int activeCpus = optionArg.mid(sizeof("--cpu-merge=") - 1).toInt();
            verifyCpuMerge(window.traceDataStore(), activeCpus);
            qInfo("PASS CPU merge: %zd rows on %d active CPUs; %.1f ms to open", window.traceDataStore()->size(), activeCpus, elapsed);
            window.close();
            return;
        }
#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
        if (optionArg == "--append-discovery") {
            verifyAppendDiscovery(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
#endif
        if (optionArg == "--dense-local-event-filters")
            qInfo("Dense local Events trace open: %.1f ms", loadTimer.nsecsElapsed() / 1.e6);
        if (optionArg == "--trace-loading" || optionArg == "--trace-loading-truncated") {
            verifyTraceLoading(window, QString::fromLocal8Bit(argv[2]), optionArg == "--trace-loading-truncated");
            window.close();
            return;
        }
        if (optionArg == "--slow-trace-loading") {
            verifySlowTraceLoading(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        if (optionArg == "--session-projection") {
            verifySessionProjection(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
#ifdef KS_HAS_TIMELINE_KEYS
        if (QByteArray(argv[3]) == "--event-table-keys") {
            verifyEventTableNavigation(window);
            window.close();
            return;
        }
#endif
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        const auto option = QString::fromLocal8Bit(argv[3]);
#ifdef KS_HAS_TRACE_DETAILS
        if (displayChild) {
            verifyDisplayPreferences(window, option.section(QLatin1Char('='), 1));
            window.close();
            return;
        }
#endif
        if (option == QStringLiteral("--time-ruler")) {
            verifyTimeRuler(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--cursor-time")) {
            verifyCursorTime(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        if (option == QStringLiteral("--dense-calls")) {
            verifyDenseCalls(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--pointer-hover")) {
            verifyPointerHover(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--zoom-precision") || option == QStringLiteral("--clone-label")) {
            verifyZoomPrecision(window, option == QStringLiteral("--clone-label"));
            window.close();
            return;
        }
        if (option == QStringLiteral("--cramped-labels")) {
            verifyCrampedLabels(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--dense-waits")) {
            verifyDenseWaits(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--native-scheduling")) {
            verifyNativeScheduling(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        if (option.startsWith(QStringLiteral("--measure-task-expansion="))) {
            const auto *data = window.traceDataStore();
            const int pid = option.section(QLatin1Char('='), 1).toInt();
            require(data->size() > 0 && pid > 0, "expected a recording and a positive PID");
            const auto timing = measureTaskExpansion(window, data->rows()[0]->stream_id, pid);
            qInfo("PASS task expansion PID %d in %zd records: first frame %.1f ms, longest UI heartbeat gap %.1f ms",
                  pid, data->size(), timing.firstFrameMs, timing.longestGapMs);
            if (const auto path = qEnvironmentVariable("FG_TEST_EXPANSION_FRAME"); !path.isEmpty()) {
                auto *graph = window.graphPtr()->glPtr();
                const auto frame = graph->grabFramebuffer();
                const auto plot = graph->taskExtensionRect();
                const auto ratio = graph->devicePixelRatioF();
                const auto region = QRectF(plot.topLeft() * ratio, QSizeF(plot.size()) * ratio).toAlignedRect();
                require(!region.isEmpty() && frame.copy(region.intersected(frame.rect())).save(path),
                        "could not save the expanded task lanes");
            }
            window.close();
            return;
        }
        if (option == QStringLiteral("--tied-calls")) {
            verifyTiedCalls(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--stack-reading")) {
            verifyAllLevels(window, 31, true);
            window.close();
            return;
        }
        if (option == QStringLiteral("--tall-timeline")) {
            verifyTallTimeline(window);
            window.close();
            return;
        }
#ifdef KS_HAS_CPU_TRACK_COLLAPSE
        if (option == QStringLiteral("--timeline-interaction")) {
            verifyTimelineInteraction(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--cpu-track-collapse")) {
            verifyCpuTrackCollapse(window);
            window.close();
            return;
        }
#endif
        if (option == QStringLiteral("--deep-paint") || option == QStringLiteral("--peer-event-paint")) {
            verifyDeepPaint(window, option == QStringLiteral("--peer-event-paint"));
            window.close();
            return;
        }
        if (option.startsWith(QStringLiteral("--reschedule-markers="))) {
            const auto mode = option.section(QLatin1Char('='), 1);
            require(mode == QStringLiteral("recorded") || mode == QStringLiteral("unmarked") || mode == QStringLiteral("grouped"),
                    "expected --reschedule-markers=recorded|unmarked|grouped");
            verifyRescheduleMarkers(window, mode);
            window.close();
            return;
        }
        if (option == QStringLiteral("--dense-search") || option == QStringLiteral("--dense-search=reschedule")) {
            verifyDenseSearch(window, option.endsWith(QStringLiteral("=reschedule")));
            window.close();
            return;
        }
        if (option == QStringLiteral("--dense-tree")) {
            verifyDenseTree(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--find-calls")) {
            verifyFunctionSearch(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
#ifdef KS_HAS_TRACE_DETAILS
        if (option == QStringLiteral("--find-exact")) {
            verifyFunctionMenuSearch(window);
            window.close();
            return;
        }
#endif
        if (option == QStringLiteral("--find-waits") || option == QStringLiteral("--find-waits=dense")) {
            verifyWaitSearch(window, option.endsWith(QStringLiteral("=dense")));
            window.close();
            return;
        }
        if (option == QStringLiteral("--find-reschedule") || option == QStringLiteral("--find-reschedule=missing")) {
            verifyRescheduleSearch(window, !option.endsWith(QStringLiteral("=missing")));
            window.close();
            return;
        }
        if (option == QStringLiteral("--compact-toolbar")) {
            verifyCompactToolbar(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--timeline-notice=progress") || option == QStringLiteral("--timeline-notice=empty")) {
            verifyTimelineNotice(window, option.endsWith(QStringLiteral("=progress")));
            window.close();
            return;
        }
        if (option == QStringLiteral("--initial-timeline-task")) {
            verifyInitialTimelineTask(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--task-picker")) {
            verifyTaskPicker(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
        if (option == QStringLiteral("--task-picker-streams")) {
            verifyTaskPickerStreams(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
#endif
        if (option == QStringLiteral("--large-catalog")) {
            verifyLargeCatalog(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        if (option == QStringLiteral("--event-column-resize")) {
            verifyEventColumnResize(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--event-column-fit")) {
            verifyEventColumnFit(window);
            window.close();
            return;
        }
#ifdef KS_HAS_TRANSIENT_TASK_PLOT
        if (option == QStringLiteral("--plugin-reload")) {
            verifyPluginReload(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        if (option == QStringLiteral("--task-preview")) {
            verifyTaskPreview(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
#endif
        if (option.startsWith(QStringLiteral("--task-first-switch=")) ||
            option == QStringLiteral("--task-revisit") || option.startsWith(QStringLiteral("--task-revisit=")) ||
            option.startsWith(QStringLiteral("--task-revisit-baseline=")) || option.startsWith(QStringLiteral("--task-revisit-oversized="))) {
            const auto equals = option.indexOf(QLatin1Char('='));
            const auto terms = option.mid(equals + 1).split(QLatin1Char(','));
            const int pid = equals < 0 ? 0 : terms.first().toInt();
            require(equals < 0 || pid > 0, "task-revisit expects a positive PID");
            const auto mode = option.startsWith(QStringLiteral("--task-first-switch=")) ? RevisitMode::FirstSwitch
                : option.startsWith(QStringLiteral("--task-revisit-baseline=")) ? RevisitMode::Baseline
                : option.startsWith(QStringLiteral("--task-revisit-oversized=")) ? RevisitMode::Oversized : RevisitMode::Cached;
            const int peerPid = terms.size() == 2 ? terms.back().toInt() : 0;
            require(terms.size() == 1 || (terms.size() == 2 && pid > 0 && peerPid > 0 && peerPid != pid && mode != RevisitMode::FirstSwitch),
                    "task-revisit expects one PID or two distinct task PIDs");
            verifyTaskRevisit(window, QString::fromLocal8Bit(argv[2]), pid, mode, peerPid);
            window.close();
            return;
        }
        if (option == QStringLiteral("--late-task")) {
            verifyLateTask(window);
            window.close();
            return;
        }
        if (option.startsWith(QStringLiteral("--all-levels="))) {
            const int expected = option.mid(option.indexOf(QLatin1Char('=')) + 1).toInt();
            require(expected > 12, "all-levels test requires a fixture deeper than 12 levels");
            verifyAllLevels(window, expected);
            window.close();
            return;
        }
#ifdef KS_HAS_TRACE_DETAILS
        if (option == QStringLiteral("--wait-pixel")) {
            verifyWaitPixel(window);
            window.close();
            return;
        }
        if (option.startsWith(QStringLiteral("--wait-details="))) {
            const auto evidence = option.mid(option.indexOf(QLatin1Char('=')) + 1);
            const bool lost = evidence == QStringLiteral("gapped-lost");
            const bool prefixLoss = evidence == QStringLiteral("gapped-prefix-loss");
            const bool gapped = evidence == QStringLiteral("gapped") || lost || prefixLoss;
            require(gapped || evidence == QStringLiteral("recorded") || evidence == QStringLiteral("missing"),
                    "wait-details expects recorded, missing, gapped, gapped-lost or gapped-prefix-loss");
            verifyWaitDetails(window, evidence != QStringLiteral("missing"), gapped, lost, prefixLoss);
            window.close();
            return;
        }
        if (option == QStringLiteral("--details-sizing")) {
            verifyDetailsSizing(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--inspect-tree")) {
            verifyTreeInspection(window);
            window.close();
            return;
        }
#ifdef KS_HAS_EVENT_MENU_EXTENSION
        if (option == QStringLiteral("--deep-stack-pages") || option == QStringLiteral("--deep-stack-pages=partial")) {
            verifyStackPages(window, QString::fromLocal8Bit(argv[2]), option.endsWith(QStringLiteral("=partial")));
            window.close();
            return;
        }
        if (option == QStringLiteral("--deep-stack-revisit")) {
            verifyStackTaskRevisit(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--selection-header")) {
            verifySelectionHeader(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--direct-calls") || option == QStringLiteral("--direct-calls=sparse")) {
            verifyDirectCalls(window, QString::fromLocal8Bit(argv[2]), option.endsWith(QStringLiteral("=sparse")));
            window.close();
            return;
        }
        if (option == QStringLiteral("--host-filters")) {
            verifyHostFilters(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--dense-event-filters")) {
            verifyDenseEventFilters(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--native-filter-visibility")) {
            verifyNativeFilterVisibility(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        if (option == QStringLiteral("--dense-local-event-filters")) {
            verifyDenseLocalEventFilters(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--dense-native-cpu-filters")) {
            verifyDenseNativeCpuFilters(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--event-cpu-filter")) {
            verifyEventCpuFilter(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        if (option == QStringLiteral("--event-type-filter")) {
            verifyEventTypeFilter(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        if (option == QStringLiteral("--dense-event-search") || option == QStringLiteral("--compact-event-search")) {
            verifyDenseEventSearch(window, option == QStringLiteral("--compact-event-search"));
            window.close();
            return;
        }
        if (option == QStringLiteral("--filtered-original-event")) {
            verifyFilteredOriginalEvent(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        if (option == QStringLiteral("--inspect-event")) {
            verifyEventInspection(window, QString::fromLocal8Bit(argv[2]));
            window.close();
            return;
        }
        if (option == QStringLiteral("--event-follow")) {
            verifyEventFollow(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--event-copy")) {
            verifyEventCopy(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--inspect-wait")) {
            verifyWaitInspection(window);
            window.close();
            return;
        }
        if (option == QStringLiteral("--inspect-wait-call=child") || option == QStringLiteral("--inspect-wait-call=root")) {
            verifyWaitCallNavigation(window, QString::fromLocal8Bit(argv[2]), option.endsWith(QStringLiteral("=child")));
            window.close();
            return;
        }
#endif
        if (option == QStringLiteral("--latest-args")) {
            verifyLatestArgs(window);
            window.close();
            return;
        }
        const bool testScheduling = option.endsWith(QStringLiteral("=scheduling")) || option.endsWith(QStringLiteral("=no-scheduling"));
        if (testPreset || testScheduling || option == QStringLiteral("--function-details=recorded") || option == QStringLiteral("--function-details=missing")) {
            const bool recorded = !option.endsWith(QStringLiteral("=missing")) && !option.endsWith(QStringLiteral("=no-scheduling"));
            verifyFunctionDetails(window, QString::fromLocal8Bit(argv[2]), recorded, testPreset, testScheduling);
            window.close();
            return;
        }
#endif
#endif
#ifdef KS_HAS_TRACE_DETAILS
        auto *tabs = window.findChild<QTabBar *>(QStringLiteral("trace-details-tabs"));
        auto *toggle = window.findChild<QToolButton *>(QStringLiteral("trace-details-toggle"));
        auto *details = window.findChild<QWidget *>(QStringLiteral("trace-details"));
        auto *splitter = qobject_cast<QSplitter *>(window.graphPtr()->parentWidget());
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
        waitFor([&] { return summary->text().startsWith(QStringLiteral("Visible time range")); },
                "call-tree summary did not finish loading");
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
        waitFor([&] { return graph->taskExtensionHeight() > 0; }, "scheduling-only task indexing did not finish");
        require(!depth->isEnabled() && graph->taskExtensionHeight() > 0, "scheduling-only trace did not leave an off-CPU track");
        bool clickedReason = false;
        const auto *data = window.traceDataStore();
        for (ssize_t row = 0; row < data->size() && !clickedReason; ++row) {
            const auto *event = data->rows()[row];
            if (event->event_id < 0)
                continue;
            char *name = kshark_get_event_name(event);
            const bool reason = QString::fromLatin1(name).endsWith(QStringLiteral("sched_blocked_reason"));
            std::free(name);
            if (!reason)
                continue;
            auto *task = window.findChild<QComboBox *>(QStringLiteral("funcgraph-timeline-task"));
            int64_t target;
            if (kshark_read_event_field_int(event, "pid", &target) < 0 || target <= 0)
                continue;
            const int taskIndex = task->findData(QVariantList{int(event->stream_id), int(target)});
            if (taskIndex < 0)
                continue;
            task->setCurrentIndex(taskIndex);
            waitFor([&] { return graph->taskExtensionHeight() > 0; }, "blocked task indexing did not finish");
            require(graph->zoomToTimeRange(event->ts, event->ts), "could not focus the blocked-reason timestamp");
            graph->grabFramebuffer();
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
#ifdef KS_HAS_TRACE_DETAILS
            auto *waitText = window.findChild<QTextBrowser *>(QStringLiteral("funcgraph-wait-details-text"));
            require(waitText && waitText->toPlainText().contains(QStringLiteral("Blocked at")),
                    "selecting a wait did not update the details after reloading the trace");
            require(!waitText->isHidden(), "the wait summary did not replace the function details");
            tabs->setCurrentIndex(2);
            require(waitText->isVisible(),
                    "blocked reason is not visible in Selection Details");
#endif
#ifdef KS_HAS_TIMELINE_KEYS
            graph->setFocus();
            keyPress(Qt::Key_0);
            const auto *histo = graph->model()->histo();
            const auto full = histo->max - histo->min;
            const bool alreadyAtLimit = histo->bin_size == 1;
            keyPress(Qt::Key_F);
            const auto fitted = histo->max - histo->min;
            require((alreadyAtLimit ? fitted == full : fitted < full) && histo->min <= event->ts && histo->max >= event->ts,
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

#include "calltree_smoke.moc"
