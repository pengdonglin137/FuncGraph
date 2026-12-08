#include "../range_analysis.hpp"

#include <algorithm>
#include <array>
#include <tuple>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>

namespace {

void require(bool condition, const char *message)
{
    if (!condition)
        qFatal("%s", message);
}

void waitFor(const std::function<bool()> &condition, const char *message)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (!condition() && elapsed.elapsed() < 5000)
        QTest::qWait(1);
    require(condition(), message);
}

struct Reads {
    size_t scans = 0, samples = 0;
};

void verifyAnalysisVisibility()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    constexpr size_t total = 768;
    Reads reads;
    QStackedWidget tabs;
    auto *events = new QWidget(&tabs);
    auto *analysis = new Analysis(&tabs, [&](Metric, Analysis::Scope, std::optional<Analysis::Selection>, int, QString &) {
        return std::optional<Analysis::Query>{{0, total - 1, QStringLiteral("Visibility fixture"), false, [&] {
            ++reads.scans;
            return Analysis::Scan{{{total, [&](size_t index) {
                if (++reads.samples == 5)
                    QTimer::singleShot(0, &tabs, [&] { tabs.setCurrentWidget(events); });
                if (index % 512 == 0)
                    QThread::msleep(8);
                const auto ts = int64_t(index);
                return Analysis::Sample{QStringLiteral("sched:sched_switch"), ts, ts, ts};
            }}}};
        }}};
    }, [](auto, auto, auto, auto, auto) {}, [](auto) {});
    tabs.addWidget(analysis);
    tabs.addWidget(events);
    tabs.resize(840, 560);
    tabs.show();
    auto *table = analysis->findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    require(table && analysis->isVisible(), "could not open the analysis tab");
    analysis->analyzeViewport(Metric::Events);
    waitFor([&] { return tabs.currentWidget() == events; }, "did not leave Analysis during scanning");
    const auto paused = reads.samples;
    require(paused >= 5 && paused < total, "the test did not catch Analysis during a scan");
    QTest::qWait(50);
    require(reads.scans == 1 && reads.samples == paused && table->rowCount() == 0, "hidden Analysis kept scanning or publishing results");
    tabs.setCurrentWidget(analysis);
    waitFor([&] { return table->rowCount() == 1 && table->isEnabled(); }, "Analysis did not resume on return");
    require(reads.scans == 1 && reads.samples == total && table->item(0, 1)->text().toULongLong() == total,
            "resuming lost samples or restarted the query");
    tabs.setCurrentWidget(events);
    analysis->clearTask(QStringLiteral("New trace"));
    analysis->analyzeViewport(Metric::Events);
    QTest::qWait(30);
    require(reads.samples == total, "a query queued for a hidden Analysis scanned before being shown");
    analysis->clearTask(QStringLiteral("Trace closed"));
    tabs.setCurrentWidget(analysis);
    QTest::qWait(30);
    require(reads.samples == total && table->rowCount() == 0, "reopening Analysis revived cancelled work");
    qInfo("PASS Analysis visibility: paused off-tab, resumed the same scan, deferred and cancelled hidden work");
}

void verifyComparisonGroupPages()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    bool current = false;
    Reads reads;
    int64_t located = -1;
    Analysis::Ranges ranges;
    const auto name = [](size_t number) { return QStringLiteral("trace:event_%1").arg(number, 4, 10, QLatin1Char('0')); };
    Analysis panel(nullptr, [&](Metric mode, Analysis::Scope, std::optional<Analysis::Selection>, int, QString &) {
        require(mode == Metric::Events, "unexpected pagination metric");
        const size_t begin = current ? 251 : 0, count = current ? 480 : 450;
        const int64_t start = current ? 2000 : 0, end = current ? 4000 : 1000;
        return std::optional<Analysis::Query>{{start, end, QStringLiteral("Event counts"), false, [&, begin, count, start] {
            ++reads.scans;
            return Analysis::Scan{{{count, [&, begin, start](size_t index) {
                ++reads.samples;
                const auto number = begin + index;
                const auto timestamp = start + int64_t(index);
                return Analysis::Sample{name(number), timestamp, timestamp, int64_t(number) + start,
                    2, 7, number % 2 ? QStringLiteral("Odd") : QStringLiteral("Even")};
            }}}};
        }}};
    }, [&](Metric mode, int64_t row, Analysis::Interval, Analysis::Destination destination, std::optional<Analysis::Selection>) {
        require(mode == Metric::Events && destination == Analysis::Destination::Events, "page group used the wrong destination");
        located = row;
    }, [&](Analysis::Ranges value) { ranges = value; });
    panel.resize(580, 430);
    panel.show();
    const auto button = [&](const QString &name) { return panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-") + name); };
    auto *table = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *pagination = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-group-page-status"));
    auto *category = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-category"));
    auto *units = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-comparison-units"));
    auto *locate = panel.findChild<QToolButton *>(QStringLiteral("funcgraph-analysis-locate"));
    auto *previous = button(QStringLiteral("previous-groups")), *next = button(QStringLiteral("next-groups"));
    require(table && pagination && category && units && locate && previous && next, "missing grouped pagination controls");
    const auto checkPage = [&](int count, size_t first, size_t last, const QString &label) {
        waitFor([&] { return table->isEnabled() && table->rowCount() == count && pagination->text() == label; },
                "group page did not settle at the expected position");
        require(table->item(0, 0)->text() == name(first) && table->item(count - 1, 0)->text() == name(last),
                "group page lost exact sort boundaries");
    };
    panel.analyzeViewport(Metric::Events);
    checkPage(300, 0, 299, QStringLiteral("1–300 of 450"));
    button(QStringLiteral("baseline"))->click();
    waitFor([&] { return table->isEnabled(); }, "comparison baseline did not settle");
    current = true;
    panel.analyzeViewport(Metric::Events);
    checkPage(300, 450, 269, QStringLiteral("1–300 of 731"));
    require(!previous->isEnabled() && next->isEnabled(), "first group page offered the wrong navigation");
    require(!table->item(0, 1)->data(Qt::UserRole).toULongLong() && table->item(0, 2)->data(Qt::UserRole).toULongLong() == 1,
            "current-only group was not represented exactly");
    const auto shared = [table, &name] {
        for (int row = 0; row < table->rowCount(); ++row)
            if (table->item(row, 0)->text() == name(260))
                return row;
        return -1;
    }();
    require(shared >= 0, "no shared event type on the first page");
    table->setCurrentCell(shared, 1);
    QTest::keyClick(table, Qt::Key_Return);
    require(located == 260, "Baseline event cell did not open its first recorded event");
    table->setCurrentCell(shared, 2);
    locate->click();
    require(located == 2260, "Current event cell did not open its first recorded event");
    table->setCurrentCell(0, 1);
    QTest::keyClick(table, Qt::Key_Return);
    require(located == 2260 && !locate->isEnabled(), "the empty Baseline event cell opened Current");
    const auto firstPageRanges = ranges;
    next->setFocus(Qt::OtherFocusReason);
    QTest::keyClick(next, Qt::Key_Space);
    checkPage(300, 270, 119, QStringLiteral("301–600 of 731"));
    require(table->currentRow() == 0 && table->verticalScrollBar()->value() == 0, "new group page did not start at its first row");
    next->click();
    checkPage(131, 120, 250, QStringLiteral("601–731 of 731"));
    require(previous->isEnabled() && !next->isEnabled(), "last group page offered the wrong navigation");
    require(table->item(0, 2)->text() == QStringLiteral("—"), "baseline-only group lost its absent current side");
    locate->click();
    require(located == 120, "baseline-only group lost its original event");
    previous->click();
    checkPage(300, 270, 119, QStringLiteral("301–600 of 731"));
    previous->click();
    checkPage(300, 450, 269, QStringLiteral("1–300 of 731"));

    next->click();
    checkPage(300, 270, 119, QStringLiteral("301–600 of 731"));
    units->setCurrentText(QStringLiteral("Per elapsed time"));
    checkPage(300, 450, 269, QStringLiteral("1–300 of 731"));
    next->click();
    checkPage(300, 270, 119, QStringLiteral("301–600 of 731"));
    category->setCurrentText(QStringLiteral("Even"));
    checkPage(300, 450, 118, QStringLiteral("1–300 of 366"));
    next->click();
    checkPage(66, 120, 250, QStringLiteral("301–366 of 366"));
    require(reads.scans == 2 && reads.samples == 930 && ranges.current == firstPageRanges.current &&
            ranges.baseline == firstPageRanges.baseline, "paging or changing rank also scanned the trace or changed the time ranges");
    qInfo("PASS comparison group pages: exact union, reverse traversal, normalization, category filtering and no trace reads");
}

void verifyComparisonUnitRefresh()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    constexpr int groupCount = 36000;
    constexpr int64_t baseSpan = 1000000;
    int64_t start = 0, elapsed = baseSpan;
    Reads reads;
    const auto name = [](int index) { return QStringLiteral("call_%1").arg(index, 5, 10, QLatin1Char('0')); };
    Analysis panel(nullptr, [&](Metric, Analysis::Scope, std::optional<Analysis::Selection>, int, QString &) {
        return std::optional<Analysis::Query>{{start, start + elapsed, QStringLiteral("Calls"), false, [&, from = start] {
            ++reads.scans;
            return Analysis::Scan{{{groupCount, [&, from](size_t index) {
                ++reads.samples;
                const auto duration = 10 + int64_t(index) * (from ? 2 : 1);
                return Analysis::Sample{name(int(index)), from, from + duration, from + int64_t(index)};
            }}}};
        }}};
    }, [](auto, auto, auto, auto, auto) {}, [](auto) {});
    panel.resize(820, 420);
    panel.show();
    auto *table = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *units = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-comparison-units"));
    auto *pin = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-baseline"));
    auto *next = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-next-groups"));
    auto *page = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-group-page-status"));
    require(table && units && pin && next && page, "missing comparison unit refresh controls");
    const auto settle = [&] { waitFor([&] { return table->isEnabled() && pin->isEnabled(); }, "comparison ranking did not finish"); };
    panel.analyzeViewport(Metric::Calls);
    settle();
    pin->click();
    settle();
    start = 3 * baseSpan;
    elapsed = 2 * baseSpan;
    panel.analyzeViewport(Metric::Calls);
    settle();
    table->horizontalHeader()->sectionClicked(1);
    settle();
    next->click();
    settle();
    require(page->text().startsWith(QStringLiteral("301–600")), "did not reach the second page");
    const auto pageLabel = page->text();
    table->setCurrentCell(56, 1);
    table->scrollToItem(table->item(56, 1), QAbstractItemView::PositionAtCenter);
    const int scroll = table->verticalScrollBar()->value();
    require(scroll > 0, "comparison fixture did not scroll");
    constexpr int markerRole = Qt::UserRole + 20;
    table->item(56, 0)->setData(markerRole, true);
    const auto raw = table->item(56, 1)->data(Qt::UserRole).toDouble();
    const auto change = table->item(56, 3)->text();
    QElapsedTimer stopwatch;
    std::vector<qint64> times;
    for (int index = 0; index < 12; ++index) {
        const bool normalized = index % 2 == 0;
        stopwatch.start();
        units->setCurrentIndex(normalized ? 1 : 0);
        times.push_back(stopwatch.nsecsElapsed());
        require(table->isEnabled() && page->text() == pageLabel && table->currentRow() == 56 && table->currentColumn() == 1 &&
                table->item(56, 0)->data(markerRole).toBool() && table->verticalScrollBar()->value() == scroll,
                "a formatting-only switch reranked or lost the page, selected cell or scroll position");
        require(qAbs(table->item(56, 1)->data(Qt::UserRole).toDouble() - (normalized ? 100 * raw / baseSpan : raw)) < 1e-10 &&
                (normalized ? table->item(56, 3)->text().endsWith(QStringLiteral(" pp")) &&
                              table->item(56, 3)->data(Qt::UserRole).toDouble() < 0 : table->item(56, 3)->text() == change),
                "same-page unit switch displayed an incorrect total or signed delta");
    }
    std::sort(times.begin(), times.end());
    qInfo("Comparison unit refresh: %d groups, 300 visible results, %.2f ms median", groupCount, times[times.size() / 2] / 1e6);
    next->click();
    require(table->isEnabled() && page->text().startsWith(QStringLiteral("601–900")), "unit switches invalidated a reusable page");

    table->horizontalHeader()->sectionClicked(3);
    settle();
    require(table->item(0, 0)->text() == name(groupCount - 1), "raw Change was not ranked by its largest positive delta");
    units->setCurrentIndex(1);
    settle();
    require(table->item(0, 0)->text() == name(0) && reads.scans == 2 && reads.samples == 2 * groupCount,
            "unequal-span Change did not rerank accurately without reading trace samples");

    elapsed = baseSpan;
    panel.analyzeViewport(Metric::Calls);
    settle();
    next->click();
    settle();
    const auto sameSpanFirst = table->item(0, 0)->text();
    units->setCurrentIndex(0);
    require(table->isEnabled() && page->text().startsWith(QStringLiteral("301–600")) && table->item(0, 0)->text() == sameSpanFirst &&
            reads.scans == 3 && reads.samples == 3 * groupCount,
            "equal-span Change reranked unnecessarily or lost its page");
    qInfo("PASS comparison units: in-place formatting, exact rerank only when required, preserved selection and cached pages");
}

void verifyGroupPageWindows()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    constexpr int count = 12000;
    const auto name = [](int number) { return QStringLiteral("call-%1").arg(number, 5, 10, QLatin1Char('0')); };
    Reads reads;
    bool reversed = false;
    Analysis panel(nullptr, [&](Metric metric, Analysis::Scope, std::optional<Analysis::Selection>, int, QString &) {
        require(metric == Metric::Calls, "unexpected group window metric");
        return std::optional<Analysis::Query>{{0, 2 * count, QStringLiteral("Calls"), false, [&] {
            ++reads.scans;
            return Analysis::Scan{{{count, [&](size_t index) {
                ++reads.samples;
                const int position = int(index);
                return Analysis::Sample{name(position), 0, reversed ? position + 1 : count - position, position};
            }}}};
        }}};
    }, [](auto, auto, auto, auto, auto) {}, [](auto) {});
    panel.resize(800, 420);
    panel.show();
    auto *table = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *status = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-group-page-status"));
    auto *next = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-next-groups"));
    auto *previous = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-previous-groups"));
    auto *duration = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-group-duration"));
    require(table && status && next && previous && duration, "missing group window controls");
    const auto checkPage = [&](int offset, int matches, bool descendingNames = false) {
        const auto label = QStringLiteral("%1–%2 of %3").arg(offset + 1).arg(std::min(offset + 300, matches)).arg(matches);
        waitFor([&] { return table->isEnabled() && status->text() == label; }, "group window did not settle");
        const int shown = std::min(300, matches - offset);
        const auto number = [descendingNames](int rank) { return descendingNames ? count - rank - 1 : rank; };
        require(table->rowCount() == shown && table->item(0, 0)->text() == name(number(offset)) &&
            table->item(shown - 1, 0)->text() == name(number(offset + shown - 1)), "group window returned the wrong rank bounds");
    };
    panel.analyzeViewport(Metric::Calls);
    checkPage(0, count);
    int immediate = 0, turns = 0;
    QElapsedTimer browseTime;
    browseTime.start();
    for (int offset = 300; offset <= 3900; offset += 300) {
        next->click();
        immediate += table->isEnabled();
        ++turns;
        checkPage(offset, count);
    }
    for (int offset = 3600; offset >= 0; offset -= 300) {
        previous->click();
        immediate += table->isEnabled();
        ++turns;
        checkPage(offset, count);
    }
    qInfo("Group browsing, %d groups: %d of %d page turns without reranking in %.1f ms", count, immediate, turns, browseTime.nsecsElapsed() / 1e6);
    require(immediate >= 18, "nearby pages repeatedly ranked the same result set");
    auto *header = table->horizontalHeader();
    header->sectionClicked(0);
    checkPage(0, count);
    header->sectionClicked(0);
    checkPage(0, count, true);
    next->click();
    checkPage(300, count, true);
    header->sectionClicked(2);
    checkPage(0, count);
    duration->setCurrentIndex(duration->findData(10000));
    checkPage(0, 2001);
    next->click();
    checkPage(300, 2001);
    next->click();
    require(table->isEnabled(), "filtered page did not use its own ranking window");
    checkPage(600, 2001);
    reversed = true;
    panel.analyzeViewport(Metric::Calls);
    checkPage(0, 2001, true);
    next->click();
    checkPage(300, 2001, true);
    require(reads.scans == 2 && reads.samples == 2 * count, "paging or filtering read trace samples again");
    qInfo("PASS ranked group windows: forward and reverse pages, bounded reuse, sort, duration filter and recapture isolation");
}

void verifyGroupColumnWidths()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    constexpr int count = 901;
    static constexpr int64_t longest = 12345678900000LL;
    bool recaptured = false;
    Analysis panel(nullptr, [&](Metric metric, Analysis::Scope, std::optional<Analysis::Selection>, int, QString &) {
        require(metric == Metric::Calls, "unexpected column width fixture metric");
        return std::optional<Analysis::Query>{{0, longest + 1 + int(recaptured), QStringLiteral("Calls"), false, [] {
            return Analysis::Scan{{{count, [](size_t index) {
                const auto name = QStringLiteral("fn-%1").arg(index, 4, 10, QLatin1Char('0'));
                return Analysis::Sample{name, 0, index == 399 ? longest : 2, int64_t(index)};
            }}}};
        }}};
    }, [](auto, auto, auto, auto, auto) {}, [](auto) {});
    panel.resize(800, 420);
    panel.show();
    auto *table = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *status = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-group-page-status"));
    auto *next = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-next-groups"));
    auto *previous = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-previous-groups"));
    auto *pin = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-baseline"));
    auto *units = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-comparison-units"));
    require(table && status && next && previous && pin && units, "missing column width fixture controls");
    auto *header = table->horizontalHeader();
    struct FitProbe : QStyledItemDelegate {
        using QStyledItemDelegate::QStyledItemDelegate;
        mutable int probes = 0;
        QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
        {
            ++probes;
            return QStyledItemDelegate::sizeHint(option, index);
        }
    };
    auto *probe = new FitProbe(table);
    table->setItemDelegateForColumn(2, probe);
    const auto at = [&](const QString &page) {
        waitFor([&] { return table->isEnabled() && status->text().startsWith(page); }, "column width fixture did not settle");
    };
    header->sectionClicked(0);
    panel.analyzeViewport(Metric::Calls);
    at(QStringLiteral("1–300"));
    const int firstWidth = table->columnWidth(2);
    next->click();
    at(QStringLiteral("301–600"));
    const int wideValue = table->columnWidth(2);
    const auto index = table->model()->index(99, 2);
    QStyleOptionViewItem style;
    style.initFrom(table);
    const int required = probe->sizeHint(style, index).width();
    qInfo("Analysis Total column: %d px on first page, %d px on second, %d px for %s", firstWidth, wideValue, required,
          qPrintable(index.data(Qt::DisplayRole).toString()));
    require(index.data(Qt::UserRole).toLongLong() == longest && wideValue > firstWidth && wideValue >= required,
            "automatic sizing clipped an unusually wide value on a later page");
    require(index.data(Qt::ToolTipRole).toString().contains(index.data(Qt::DisplayRole).toString()),
            "the full numeric value was unavailable on hover");
    probe->probes = 0;
    next->click();
    at(QStringLiteral("601–900"));
    require(table->columnWidth(2) == wideValue && probe->probes == 0, "narrower values caused another fit and shrank the column");
    const int manualWidth = wideValue + 19;
    header->resizeSection(2, manualWidth);
    previous->click();
    at(QStringLiteral("301–600"));
    require(header->sectionResizeMode(2) == QHeaderView::Interactive && table->columnWidth(2) == manualWidth,
            "paging overrode the user-adjusted column width");
    pin->click();
    recaptured = true;
    panel.analyzeViewport(Metric::Calls);
    at(QStringLiteral("1–300"));
    require(units->isVisible() && units->isEnabled(), "fixture did not enter range comparison");
    const int totalsWidth = table->columnWidth(2) + 37;
    header->resizeSection(2, totalsWidth);
    units->setCurrentText(QStringLiteral("Per elapsed time"));
    at(QStringLiteral("1–300"));
    require(table->columnWidth(2) != totalsWidth, "per-time units reused the manual raw-total width");
    units->setCurrentText(QStringLiteral("Totals"));
    at(QStringLiteral("1–300"));
    require(table->columnWidth(2) == totalsWidth, "totals did not restore the manual width");
    pin->click();
    at(QStringLiteral("1–300"));
    require(table->columnWidth(2) == manualWidth, "leaving the comparison lost the interval column width");
    probe->probes = 0;
    require(QMetaObject::invokeMethod(header, "sectionHandleDoubleClicked", Qt::DirectConnection, Q_ARG(int, 2)) &&
            table->columnWidth(2) < manualWidth, "double-click did not fit the displayed page");
    qInfo("Analysis Total column: no delegate sizing on a shorter page, %d probes on explicit fit", probe->probes);
    qInfo("PASS analysis column widths: late wide values, no page-by-page fit, manual sizing and independent comparison units");
}

void verifyAnalysisRowActions()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    using Destination = Analysis::Destination;
    size_t scans = 0;
    int64_t located = -1;
    QWidget *locateFocus = nullptr;
    Analysis::Ranges ranges;
    const auto group = QStringLiteral("a\t\"sample\"");
    Analysis panel(nullptr, [&](Metric metric, Analysis::Scope, std::optional<Analysis::Selection>, int, QString &) {
        require(metric == Metric::Events, "unexpected row actions metric");
        return std::optional<Analysis::Query>{{100, 1000, QStringLiteral("Recorded events"), false, [&] {
            ++scans;
            return Analysis::Scan{{{305, [&](size_t index) {
                const auto name = index < 2 ? group : QStringLiteral("event-%1").arg(index, 3, 10, QLatin1Char('0'));
                const auto time = 100 + int64_t(index);
                return Analysis::Sample{name, time, time, 50 + int64_t(index), 7, 42, QStringLiteral("fixture")};
            }}}};
        }}};
    }, [&](Metric metric, int64_t row, Analysis::Interval interval, Destination destination, std::optional<Analysis::Selection>) {
        require(metric == Metric::Events && destination == Destination::Events && interval == Analysis::Interval{101, 101},
                "right-click did not use the original event destination and timestamp");
        located = row;
        locateFocus = panel.focusWidget();
    }, [&](Analysis::Ranges seen) { ranges = seen; });
    panel.resize(850, 440);
    panel.show();
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *filter = panel.findChild<QLineEdit *>(QStringLiteral("funcgraph-analysis-filter"));
    require(groups && instances && filter, "missing analysis action tables");
    const auto context = [](QTableWidget *table, int row, bool keyboard = false) {
        const auto index = table->model()->index(row, 0);
        table->scrollTo(index);
        const auto position = table->visualRect(index).intersected(table->viewport()->rect()).center();
        require(table->indexAt(position) == index, "analysis menu fixture row is not visible");
        QContextMenuEvent event(keyboard ? QContextMenuEvent::Keyboard : QContextMenuEvent::Mouse,
                                position, table->viewport()->mapToGlobal(position));
        QApplication::sendEvent(table->viewport(), &event);
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        require(menu && menu->objectName() == QStringLiteral("funcgraph-analysis-row-menu"), "analysis row menu did not open");
        return menu;
    };
    const auto choose = [](QMenu *menu, const QString &label) {
        for (auto *action : menu->actions()) {
            if (action->text() == label && action->isEnabled()) {
                QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
                return;
            }
        }
        require(false, "expected analysis row action is unavailable");
    };
    panel.analyzeViewport(Metric::Events);
    waitFor([&] { return groups->isEnabled() && groups->rowCount() == 300; }, "group actions fixture did not settle");
    const auto bounds = ranges.current;
    choose(context(groups, 1), QStringLiteral("Copy row"));
    require(groups->currentRow() == 1 && QApplication::clipboard()->text() == QStringLiteral("Event type\tCount\nevent-002\t1"),
            "right-click copied the previously selected group or exported hidden columns");
    choose(context(groups, 0), QStringLiteral("Copy page"));
    const auto page = QApplication::clipboard()->text();
    require(page.startsWith(QStringLiteral("Event type\tCount\n\"a\t\"\"sample\"\"\"\t2\n")) && page.count(QLatin1Char('\n')) == 300 &&
            page.endsWith(QStringLiteral("event-300\t1")) && scans == 1 && ranges.current == bounds,
            "copy page exported the wrong results, lost TSV quoting, or reread the trace");
    QTest::keyClick(groups, Qt::Key_C, Qt::ControlModifier);
    require(QApplication::clipboard()->text() == page.section(QLatin1Char('\n'), 0, 1), "Ctrl+C did not copy just the selected result");
    filter->setText(QStringLiteral("search text"));
    filter->selectAll();
    QTest::keyClick(filter, Qt::Key_C, Qt::ControlModifier);
    require(QApplication::clipboard()->text() == QStringLiteral("search text"), "result copy intercepted text-field Ctrl+C");
    filter->clear();
    waitFor([&] { return groups->isEnabled() && groups->rowCount() == 300; }, "clearing the filter did not restore the groups");
    choose(context(groups, 0, true), QStringLiteral("Instances…"));
    waitFor([&] { return instances->isVisible() && instances->isEnabled() && instances->rowCount() == 2; }, "row menu did not open instances");
    choose(context(instances, 1), QStringLiteral("Copy row"));
    require(QApplication::clipboard()->text() == QStringLiteral("Timestamp (s)\tCPU\tPID\n0.000000101\t7\t42"),
            "instance copy lost the timestamp or accompanying event columns");
    choose(context(instances, 1), QStringLiteral("Open in Events"));
    waitFor([&] { return located >= 0; }, "instance row menu did not open its destination");
    qInfo("Analysis context navigation: row %lld, focus %s, range unchanged %d", static_cast<long long>(located),
          locateFocus ? qPrintable(locateFocus->objectName()) : "<none>", int(ranges.current == bounds));
    require(located == 51 && locateFocus == instances && ranges.current == bounds,
            "instance navigation selected the wrong row, moved the bounds, or lost table focus");
    qInfo("PASS analysis row actions: mouse and keyboard menus, bounded displayed TSV, exact event destination and table focus");
}

void verifyLongestGroupFilter()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    using Phase = Analysis::WaitPhase;
    const Analysis::Interval base{100, 500}, current{1000, 1500};
    const auto baseSpike = QStringLiteral("Baseline spike"), currentSpike = QStringLiteral("Current spike"), clipped = QStringLiteral("Clipped");
    const std::array<std::vector<Analysis::Sample>, 2> data{{
        {{baseSpike, 50, 200, 1, 2, 42, Phase::Blocked}, {baseSpike, 210, 220, 2, 2, 42, Phase::Blocked},
         {clipped, 0, 170, 3, 2, 42, Phase::Blocked}},
        {{baseSpike, 1000, 1020, 10, 2, 42, Phase::Blocked}, {currentSpike, 1030, 1130, 11, 2, 42, Phase::Runnable},
         {clipped, 1450, 1800, 12, 2, 42, Phase::Blocked}}
    }};
    Analysis::Ranges guides;
    int scans = 0;
    int64_t located = -1;
    Analysis panel(nullptr, [&](Metric metric, Analysis::Scope, std::optional<Analysis::Selection> selected, int, QString &) {
        require(metric == Metric::Waits && selected, "duration filter used a different analysis scope");
        const auto interval = selected->interval;
        const auto *samples = &data[interval == current];
        return std::optional<Analysis::Query>{{interval.first, interval.second, QStringLiteral("Wait phases"), false, [&, samples] {
            ++scans;
            return Analysis::Scan{{{samples->size(), [samples](size_t index) { return (*samples)[index]; }}}};
        }}};
    }, [&](auto, int64_t row, auto, auto, auto) { located = row; }, [&](auto ranges) { guides = ranges; });
    panel.resize(550, 430);
    panel.show();
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *duration = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-group-duration"));
    auto *category = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-category"));
    auto *search = panel.findChild<QLineEdit *>(QStringLiteral("funcgraph-analysis-filter"));
    auto *status = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-status"));
    auto *pin = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-baseline"));
    auto *browse = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-browse"));
    auto *back = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-back-to-groups"));
    auto *side = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-instance-side"));
    auto *locate = panel.findChild<QToolButton *>(QStringLiteral("funcgraph-analysis-locate"));
    auto *toolbar = panel.findChild<QWidget *>(QStringLiteral("funcgraph-analysis-toolbar"));
    require(groups && instances && duration && category && search && status && pin && browse && back && side && locate && toolbar,
            "duration filter controls were not available");
    const auto settle = [&](int rows) {
        waitFor([&] { return groups->isEnabled() && groups->rowCount() == rows && duration->isEnabled(); }, "duration filter did not settle");
    };
    panel.analyzeSelection(base, QStringLiteral("Baseline"), Metric::Waits);
    settle(2);
    pin->click();
    panel.analyzeSelection(current, QStringLiteral("Current"), Metric::Waits);
    settle(3);
    duration->setCurrentIndex(duration->findData(100));
    settle(2);
    require(status->text().contains(QStringLiteral("2 of 3 groups match")) && groups->findItems(clipped, Qt::MatchExactly).isEmpty(),
            "duration filter used full instead of clipped time, or lost a threshold tie");
    category->setCurrentText(QStringLiteral("Blocked"));
    settle(1);
    const auto rect = [toolbar](const QWidget *control) { return QRect(control->mapTo(toolbar, QPoint()), control->size()); };
    const auto controlsFit = [&] {
        for (auto *control : {static_cast<QWidget *>(duration), static_cast<QWidget *>(category), static_cast<QWidget *>(search),
                              static_cast<QWidget *>(browse), static_cast<QWidget *>(locate)})
            if (!control->isVisible() || !toolbar->rect().contains(rect(control)))
                return false;
        return true;
    };
    panel.resize(470, 430);
    waitFor([&] { return controlsFit() && rect(browse).top() > rect(duration).bottom(); },
            "narrow wait analysis clipped result controls instead of wrapping the actions");
    require(rect(search).top() <= rect(duration).center().y() && rect(category).bottom() >= rect(duration).center().y(),
            "narrow wait analysis separated its filters");
    panel.resize(1150, 430);
    waitFor([&] { return controlsFit() && rect(browse).top() <= rect(duration).center().y(); },
            "widening the analysis did not restore the result actions beside the filters");
    require(groups->item(0, 0)->text() == baseSpike && groups->item(0, 1)->data(Qt::UserRole).toULongLong() == 110 &&
            groups->item(0, 2)->data(Qt::UserRole).toULongLong() == 20, "duration filter edited totals or ignored the phase filter");
    locate->click();
    require(located == 1, "only-baseline match did not locate the qualifying row");
    browse->click();
    require(side->currentText() == QStringLiteral("Baseline") && instances->rowCount() == 2 &&
            instances->item(0, 0)->data(Qt::UserRole + 1).toLongLong() == 1,
            "duration filter opened the wrong side or removed short instances from the group");
    instances->selectRow(1);
    require(instances->isVisible() && instances->currentRow() == 1 && instances->rowCount() == 2 &&
            guides.baseline == base && guides.current == current && scans == 2,
            "selecting a wait instance changed the baseline, captured range or scans");
    back->click();
    search->setText(QStringLiteral("Current"));
    settle(0);
    require(!locate->isEnabled() && status->text().contains(QStringLiteral("No groups match")), "text and duration filters did not combine");
    search->clear();
    settle(1);
    duration->setCurrentIndex(0);
    settle(2);
    require(scans == 2 && guides.baseline == base && guides.current == current, "filtering groups rescanned or recaptured the trace");
    qInfo("PASS duration filter: responsive controls, inclusive clipped threshold, phase and text, unaltered totals, and preferred comparison side");
}

void verifyCompactCallGroups()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    const auto base = QStringLiteral("worker");
    const auto constprop = QStringLiteral("worker.constprop.0");
    const auto isra = QStringLiteral("worker.isra.7.llvm.deadbeef.cold");
    const auto distinct = QStringLiteral("worker.aux");
    const std::array names{base, constprop, isra, distinct, isra};
    const Analysis::Interval first{0, 250}, second{300, 550};
    Reads reads;
    int64_t originalRow = -1;
    Analysis panel(nullptr, [&](Metric metric, Analysis::Scope, std::optional<Analysis::Selection> selection,
                                int, QString &) -> std::optional<Analysis::Query> {
        require(metric == Metric::Calls && selection, "expected a captured call range");
        const auto [start, end] = selection->interval;
        return Analysis::Query{start, end, QStringLiteral("Task calls"), false, [&, start] {
            ++reads.scans;
            return Analysis::Scan{{{299 + names.size(), [&, start](size_t index) {
                ++reads.samples;
                const auto symbol = index < 299 ? QStringLiteral("aaa-%1").arg(index, 3, 10, QLatin1Char('0')) : names[index - 299];
                return Analysis::Sample{symbol, start, start + 20 + int64_t(index % 100), int64_t(index)};
            }}}};
        }, -1, {}, {}, Analysis::TaskScope{0, 42, -1, -1}};
    }, [&](Metric, int64_t row, Analysis::Interval, Analysis::Destination, std::optional<Analysis::Selection>) {
        originalRow = row;
    }, [](auto) {});
    panel.resize(900, 440);
    panel.show();
    auto *table = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *page = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-group-page-status"));
    auto *run = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-run"));
    auto *next = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-next-groups"));
    auto *search = panel.findChild<QLineEdit *>(QStringLiteral("funcgraph-analysis-filter"));
    auto *browse = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-browse"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *locate = panel.findChild<QToolButton *>(QStringLiteral("funcgraph-analysis-instance-locate"));
    require(table && page && run && next && search && browse && instances && locate, "missing compact name controls");
    const auto settle = [&] {
        waitFor([&] { return table->isEnabled() && run->text() == QStringLiteral("Analyze"); }, "compact labels did not settle");
    };
    const auto open = [&](Analysis::Interval interval) {
        panel.analyzeSelection(interval, QStringLiteral("Selected interval"), Metric::Calls);
        settle();
    };
    const auto secondPage = [&] {
        require(page->text() == QStringLiteral("301–303 of 303") && table->rowCount() == 3 &&
                table->item(0, 0)->text() == base && table->item(0, 0)->toolTip() == constprop &&
                table->item(1, 0)->text() == base && table->item(1, 0)->toolTip() == isra &&
                table->item(1, 1)->text() == QStringLiteral("2") && table->item(2, 0)->text() == distinct,
                "compact labels changed the group totals, sort, or page boundary");
    };
    open(first);
    table->horizontalHeader()->sectionClicked(0);
    settle();
    require(table->rowCount() == 300 && table->item(299, 0)->text() == base && table->item(299, 0)->toolTip() == base,
            "function order should use the visible name and a recorded-symbol tie-break");
    next->click();
    settle();
    secondPage();
    table->selectRow(1);
    open(second);
    const auto samples = reads.samples;
    open(first);
    secondPage();
    require(table->currentRow() == 1 && reads.scans == 2 && reads.samples == samples,
            "identical labels confused the restored selection or reread its samples");

    QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
    require(QApplication::clipboard()->text().contains(QLatin1Char('\n') + isra + QStringLiteral("\t2\t")),
            "clipboard replaced the recorded symbol with its compact label");
    browse->click();
    waitFor([&] { return instances->isVisible() && instances->isEnabled() && instances->rowCount() == 2; },
            "drill-down used another group with the same label");
    locate->click();
    require(originalRow == 303, "compact name drill-down navigated to another recorded variant");

    const auto readsAfterBrowse = reads;
    open(first);
    search->setText(QLatin1Char('=') + isra.toUpper());
    settle();
    require(table->rowCount() == 0, "exact symbol filter ignored case");
    search->setText(QLatin1Char('=') + isra);
    settle();
    require(table->rowCount() == 1 && table->item(0, 0)->text() == base && table->item(0, 0)->toolTip() == isra,
            "exact symbol filter matched a different variant");
    search->setText(base);
    settle();
    require(table->rowCount() == 4 && reads.scans == readsAfterBrowse.scans && reads.samples == readsAfterBrowse.samples,
            "compacted name search missed a variant or rescanned the recording");
    qInfo("PASS compact call groups: visible-name order, exact symbol identity, paging, cached selection, clipboard and original instances");
}

void verifyAnalysisSummaryReflow()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    Analysis::Interval interval{8100000000000000123, 8100000030000000456};
    int scans = 0;
    Analysis panel(nullptr, [&](Metric metric, Analysis::Scope, std::optional<Analysis::Selection>,
                               int, QString &) -> std::optional<Analysis::Query> {
        require(metric == Metric::Calls, "unexpected summary fixture metric");
        const auto [start, end] = interval;
        return Analysis::Query{start, end, QStringLiteral("Kernel calls"), true, [&, start, end] {
            ++scans;
            return Analysis::Scan{{{2, [start, end](size_t index) {
                return Analysis::Sample{index ? QStringLiteral("enqueue_task") : QStringLiteral("schedule"),
                                        start + int64_t(index), end, int64_t(index)};
            }}}};
        }};
    }, [](auto, auto, auto, auto, auto) {}, [](auto) {});
    auto *status = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-status"));
    auto *pin = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-baseline"));
    auto *units = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-comparison-units"));
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *scope = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-scope"));
    auto *analyze = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-run"));
    auto *duration = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-group-duration"));
    auto *search = panel.findChild<QLineEdit *>(QStringLiteral("funcgraph-analysis-filter"));
    require(status && pin && units && groups && scope && analyze && duration && search, "missing summary comparison controls");
    panel.resize(1000, 320);
    panel.show();
    const auto settled = [&] { return pin->isEnabled() && groups->isEnabled() && groups->rowCount() == 2; };
    panel.analyzeViewport(Metric::Calls);
    waitFor(settled, "summary baseline did not settle");
    pin->click();
    waitFor(settled, "summary baseline could not be pinned");
    interval = {8990000000000000123, 8990000031000000456};
    panel.analyzeViewport(Metric::Calls);
    waitFor(settled, "summary comparison did not settle");
    groups->selectRow(1);
    const auto selected = groups->currentItem()->text();
    const auto top = [&](const QWidget *control) { return control->mapTo(&panel, QPoint()).y(); };
    require(units->isVisible() && top(units) < top(status) + status->height(), "wide analysis separated controls unnecessarily");

    panel.resize(550, 400);
    units->setCurrentText(QStringLiteral("Per elapsed time"));
    waitFor(settled, "normalized summary comparison did not settle");
    QApplication::processEvents();
    const auto occupied = std::max({top(status) + status->height(), top(units) + units->height(), top(pin) + pin->height()}) - top(status);
    const auto packedHeight = status->heightForWidth(groups->width() - units->sizeHint().width() - pin->sizeHint().width() - 12);
    qInfo("Analysis summary at %d px: occupied %d px, side-by-side text needs %d px, results %d px",
          panel.width(), occupied, packedHeight, groups->height());
    if (const auto screenshot = qEnvironmentVariable("FG_ANALYSIS_SUMMARY_SCREENSHOT"); !screenshot.isEmpty())
        require(panel.grab().save(screenshot), "could not save the narrow summary screenshot");
    require(top(units) >= top(status) + status->height() && top(pin) >= top(status) + status->height() && occupied < packedHeight &&
            status->height() >= status->heightForWidth(status->width()) && groups->height() > occupied,
            "narrow comparison still crams its text beside the controls or takes more height");
    const auto sharesRow = [&](const QWidget *left, const QWidget *right) {
        return top(left) < top(right) + right->height() && top(right) < top(left) + left->height();
    };
    require(sharesRow(scope, analyze) && sharesRow(duration, search) && top(duration) >= top(analyze) + analyze->height(),
            "narrow call comparison split the capture row or moved duration out of the result filters");
    require(status->text().contains(QStringLiteral("partial data")) && status->text().contains(QStringLiteral("not CPU usage")) &&
            status->text().contains(QStringLiteral("8990000000.000000123")) && scans == 2 && groups->currentItem() &&
            groups->currentItem()->text() == selected, "summary reflow hid evidence, reread trace records, or lost the result selection");

    panel.resize(1000, 400);
    waitFor([&] { return top(units) < top(status) + status->height(); }, "wide layout did not restore the adjacent comparison controls");
    qInfo("PASS analysis summary reflow: compact narrow comparison, complete bounds and warnings, stable selection and scans");
}

void verifyEventEntryFocus()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    const Analysis::Interval interval{100, 200};
    int scans = 0;
    Analysis panel(nullptr, [&](Metric, Analysis::Scope, std::optional<Analysis::Selection>, int cpu, QString &) {
        return Analysis::Query{interval.first, interval.second, QStringLiteral("Recorded events"), false, [&, cpu] {
            ++scans;
            return Analysis::Scan{{{cpu == 2 ? 0u : 1u, [&, cpu](size_t) {
                return Analysis::Sample{QStringLiteral("sched:sched_switch"), interval.first, interval.first, 0, cpu};
            }}}};
        }, cpu};
    }, {}, {});
    panel.setEventsOnly(true);
    panel.setEventCpus(0, {0, 1, 2});
    panel.resize(640, 460);
    panel.show();
    panel.activateWindow();
    waitFor([&] { return panel.isActiveWindow(); }, "test window did not become active");
    auto *cpu = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-event-cpu"));
    auto *run = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-run"));
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    require(cpu && run && groups, "missing event entry focus controls");
    const auto settled = [&] { return groups->isEnabled() && run->text() == QStringLiteral("Analyze"); };
    panel.analyzeEventCpu(0, Analysis::Scope::Viewport);
    require(run->hasFocus() && run->text() == QStringLiteral("Cancel"), "entry did not focus Cancel while scanning");
    waitFor([&] { return settled() && groups->hasFocus() && groups->currentRow() == 0; }, "first result did not receive keyboard focus");
    panel.analyzeSelection(interval, QStringLiteral("Events time range"), Metric::Events, 1);
    cpu->setFocus(Qt::OtherFocusReason);
    waitFor(settled, "captured range did not finish");
    require(cpu->hasFocus() && groups->rowCount() == 1 && scans == 2, "completion stole the intentionally changed focus");
    panel.analyzeEventCpu(0, Analysis::Scope::Viewport);
    waitFor([&] { return settled() && groups->hasFocus(); }, "cached result did not receive keyboard focus");
    require(scans == 2, "preparing to focus a cached result reread the recording");
    panel.analyzeEventCpu(2, Analysis::Scope::Viewport);
    waitFor(settled, "empty event analysis did not finish");
    require(groups->rowCount() == 0 && run->hasFocus(), "empty results took focus away from Analyze");
    qInfo("PASS Events analysis entry focus: first result, cached result, intentional focus change and empty result");
}

void verifyEventCpuRefresh()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    using Scope = Analysis::Scope;
    const Analysis::Interval original{100, 200};
    auto view = original;
    Analysis::Ranges guides;
    std::vector<std::pair<Analysis::Interval, int>> prepared;
    std::vector<int> scanned;
    Analysis panel(nullptr, [&](Metric metric, Scope scope, std::optional<Analysis::Selection> selection,
                               int cpu, QString &) -> std::optional<Analysis::Query> {
        require(metric == Metric::Events && (scope == Scope::Viewport || (scope == Scope::Selection && selection)),
                "unexpected event CPU refresh request");
        const auto interval = selection ? selection->interval : view;
        prepared.emplace_back(interval, cpu);
        return Analysis::Query{interval.first, interval.second, QStringLiteral("CPU %1").arg(cpu), false,
            [&, interval, cpu] {
                return Analysis::Scan{{{1, [&, interval, cpu](size_t) {
                    scanned.push_back(cpu);
                    return Analysis::Sample{QStringLiteral("sched:sched_switch"), interval.first, interval.first, 0, cpu};
                }}}};
            }, cpu};
    }, [](auto, auto, auto, auto, auto) {}, [&](Analysis::Ranges ranges) { guides = ranges; });
    panel.setEventsOnly(true);
    panel.setEventCpus(0, {0, 3, 6});
    panel.show();
    auto *cpu = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-event-cpu"));
    auto *scope = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-scope"));
    auto *run = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-run"));
    auto *pin = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-baseline"));
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    require(cpu && scope && run && pin && groups, "missing event CPU refresh controls");
    const auto settled = [&] { return groups->isEnabled() && groups->rowCount() == 1 && run->text() == QStringLiteral("Analyze"); };
    panel.analyzeEventCpu(3, Scope::Viewport);
    waitFor(settled, "initial event range did not settle");
    pin->click();
    waitFor([&] { return settled() && guides.baseline == original; }, "could not pin the old CPU baseline");
    view = {500, 700};
    cpu->setCurrentIndex(cpu->findData(0));
    cpu->setCurrentIndex(cpu->findData(6));
    waitFor(settled, "automatic CPU recount did not settle");
    require(prepared == std::vector{std::pair{original, 3}, std::pair{original, 0}, std::pair{original, 6}} &&
            scanned == std::vector{3, 6} && guides.current == original && !guides.baseline &&
            scope->currentData().toInt() == int(Scope::Viewport),
            "changing CPU moved the captured range, scanned an obsolete choice, or retained an incompatible baseline");
    run->click();
    waitFor(settled, "explicit viewport recapture did not settle");
    require(prepared.back() == std::pair{view, 6} && guides.current == view && scanned == std::vector{3, 6, 6},
            "explicit Analyze did not capture the new viewport");
    qInfo("PASS event CPU refresh: same captured range, rapid replacement, baseline isolation, explicit recapture");

    view = original;
    const auto analyzeCpu = [&](int cpuId) {
        panel.analyzeEventCpu(cpuId, Scope::Viewport);
        waitFor(settled, "event result revisit did not settle");
    };
    analyzeCpu(3);
    cpu->setCurrentIndex(cpu->findData(6));
    waitFor(settled, "cached CPU result did not reopen");
    require(guides.current == original && scanned == std::vector{3, 6, 6}, "identical ranges reread cached CPU results");
    panel.setEventCpus(1, {0, 3, 6});
    analyzeCpu(6);
    require(scanned.size() == 4, "cache reused an equal CPU and timestamp from another stream");
    panel.setEventCpus(0, {0, 3, 6});
    view = {800, 900};
    analyzeCpu(6);
    view = original;
    analyzeCpu(6);
    require(scanned.size() == 5, "bounded cache evicted the most recently viewed matching result");
    view = {500, 700};
    analyzeCpu(6);
    require(scanned.size() == 6, "bounded cache did not evict its oldest result");
    panel.clearTask(QStringLiteral("Recording changed"));
    analyzeCpu(6);
    require(scanned.size() == 7, "trace invalidation exposed a cached result from prior rows");
    qInfo("PASS event query cache: exact range and stream keys, bounded eviction, and row invalidation");
}

void verifyTaskQueryReuse()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    constexpr size_t sampleCount = 120000;
    const Analysis::Interval interval{10, 100}, shifted{20, 120};
    Analysis::TaskScope task{0, 42, -1, 0};
    const auto originalTask = task;
    Analysis::Ranges guides;
    int scans = 0;
    size_t records = 0;
    Analysis panel(nullptr, [&](Metric metric, Analysis::Scope scope, std::optional<Analysis::Selection> selection,
                               int, QString &) -> std::optional<Analysis::Query> {
        require(scope == Analysis::Scope::Selection && selection, "task cache test did not capture an interval");
        const auto [first, last] = selection->interval;
        const auto name = metric == Metric::Calls ? QStringLiteral("child") : QStringLiteral("Woken");
        return Analysis::Query{first, last, name, false, [&, first, last, name, metric] {
            ++scans;
            return Analysis::Scan{{{sampleCount, [&, first, last, name, metric](size_t index) {
                ++records;
                return Analysis::Sample{name, first, last, int64_t(index), -1, -1,
                    metric == Metric::Waits ? Analysis::Category{Analysis::WaitPhase::Woken} : Analysis::Category{}};
            }}}, [] { return Analysis::Coverage{QStringLiteral("partial test data"), true}; }};
        }, -1, {}, {}, task};
    }, [](auto, auto, auto, auto, auto) {}, [&](Analysis::Ranges ranges) { guides = ranges; });
    panel.show();
    auto *run = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-run"));
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *status = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-status"));
    require(run && groups && status, "missing task analysis controls");
    const auto open = [&](Analysis::Interval bounds, Metric metric, int expectedScans) {
        QElapsedTimer elapsed;
        elapsed.start();
        panel.analyzeSelection(bounds, QStringLiteral("Selected interval"), metric);
        waitFor([&] { return groups->rowCount() == 1 && run->text() == QStringLiteral("Analyze"); },
                "task analysis did not finish");
        require(scans == expectedScans && records == size_t(expectedScans) * sampleCount && guides.current == bounds &&
                groups->item(0, 1)->data(Qt::UserRole).toULongLong() == sampleCount &&
                status->text().contains(QStringLiteral("partial test data")),
                "task query cache reused an incompatible result, reread records, or lost coverage");
        return elapsed.nsecsElapsed() / 1.e6;
    };
    const auto coldMs = open(interval, Metric::Calls, 1);
    const auto warmMs = open(interval, Metric::Calls, 1);
    open(interval, Metric::Waits, 2);
    open(interval, Metric::Waits, 2);
    open(shifted, Metric::Calls, 3);
    open(interval, Metric::Calls, 3);
    task.cpu = 1;
    open(interval, Metric::Calls, 4);
    task.depth = 2;
    open(interval, Metric::Calls, 5);
    task.stream = 1;
    open(interval, Metric::Calls, 6);
    task.pid = 43;
    open(interval, Metric::Calls, 7);
    task = originalTask;
    open(interval, Metric::Calls, 8);
    panel.clearTask(QStringLiteral("Recording changed"));
    open(interval, Metric::Calls, 9);
    qInfo("PASS task query cache: %zu samples, %.2f ms cold / %.2f ms revisit, metric, interval, task and filter keys; eviction and invalidation",
          sampleCount, coldMs, warmMs);
}

void verifyTaskQueryReadingPosition()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    constexpr int count = 900;
    const Analysis::Interval first{0, 250}, second{300, 550};
    const auto name = [](int index) {
        return (index < 800 ? QStringLiteral("call-") : QStringLiteral("other-")) +
            QString::number(index).rightJustified(3, QLatin1Char('0'));
    };
    Reads reads;
    Analysis panel(nullptr, [&](Metric metric, Analysis::Scope scope, std::optional<Analysis::Selection> selection,
                               int, QString &) -> std::optional<Analysis::Query> {
        require(metric == Metric::Calls && scope == Analysis::Scope::Selection && selection, "unexpected task range");
        const auto [start, end] = selection->interval;
        return Analysis::Query{start, end, QStringLiteral("Task calls"), false, [&, start] {
            ++reads.scans;
            return Analysis::Scan{{{count, [&, start](size_t index) {
                ++reads.samples;
                return Analysis::Sample{name(int(index)), start, start + (index < 100 ? 50 : 200), int64_t(index)};
            }}}};
        }, -1, {}, {}, Analysis::TaskScope{0, 42, -1, -1}};
    }, [](auto, auto, auto, auto, auto) {}, [](auto) {});
    panel.resize(1000, 450);
    panel.show();
    auto *table = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *status = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-group-page-status"));
    auto *next = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-next-groups"));
    auto *filter = panel.findChild<QLineEdit *>(QStringLiteral("funcgraph-analysis-filter"));
    auto *duration = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-group-duration"));
    auto *baseline = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-baseline"));
    auto *run = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-run"));
    require(table && status && next && filter && duration && baseline && run, "missing task reading position controls");
    auto *header = table->horizontalHeader();
    const auto settle = [&] {
        waitFor([&] { return table->isEnabled() && run->text() == QStringLiteral("Analyze"); }, "task ranking did not settle");
    };
    const auto open = [&](Analysis::Interval interval, size_t expectedScans) {
        panel.analyzeSelection(interval, QStringLiteral("Selected interval"), Metric::Calls);
        settle();
        require(reads.scans == expectedScans && reads.samples == expectedScans * count, "reopening task read unexpected samples");
    };
    const auto restoreFirst = [&](const char *stage) {
        const auto *firstItem = table->item(0, 0);
        if (status->text() != QStringLiteral("301–600 of 700") || !firstItem || firstItem->text() != name(499))
            qFatal("%s: expected page 301–600 of 700 starting with call-499, saw %s starting with %s",
                   stage, qPrintable(status->text()), firstItem ? qPrintable(firstItem->text()) : "no group");
        require(table->currentRow() == 33 && table->item(33, 0)->text() == name(466) && table->item(33, 0)->isSelected(),
                "reopening a task interval did not restore the selected group");
        require(filter->text() == QStringLiteral("call-") && duration->currentData().toInt() == 100 &&
                header->sortIndicatorSection() == 0 && header->sortIndicatorOrder() == Qt::DescendingOrder,
                "reopening a task interval did not restore the filter and sort controls");
        if (table->verticalScrollBar()->value() != 18)
            qFatal("task interval scroll: expected 18, saw %d", table->verticalScrollBar()->value());
    };

    open(first, 1);
    filter->setText(QStringLiteral("call-"));
    duration->setCurrentIndex(duration->findData(100));
    header->sectionClicked(0);
    header->sectionClicked(0);
    settle();
    next->click();
    settle();
    require(table->rowCount() == 300, "expected two full pages for task filter");
    table->selectRow(33);
    table->verticalScrollBar()->setValue(18);
    restoreFirst("initial setup");

    open(second, 2);
    filter->setText(QStringLiteral("other-"));
    duration->setCurrentIndex(0);
    settle();
    open(first, 2);
    restoreFirst("after switching ranges");

    filter->setText(QStringLiteral("unfinished ranking"));
    require(!table->isEnabled(), "expected a pending filter before switching ranges");
    open(second, 2);
    require(filter->text() == QStringLiteral("other-") && duration->currentIndex() == 0 && table->rowCount() == 100,
            "the other interval lost its own filter");
    baseline->click();
    settle();
    open(first, 2);
    require(table->horizontalHeaderItem(3)->text() == QStringLiteral("Change") &&
            filter->text() == QStringLiteral("other-") && table->rowCount() == 100,
            "comparison restored an incompatible single-range view");
    filter->setText(QStringLiteral("call-"));
    settle();
    baseline->click();
    settle();
    restoreFirst("after clearing the comparison");
    open(first, 2);
    restoreFirst("after reopening the earlier comparison target");

    panel.clearTask(QStringLiteral("Recording changed"));
    open(first, 3);
    require(status->text() == QStringLiteral("1–300 of 900") && filter->text().isEmpty() && duration->currentIndex() == 0,
            "trace replacement restored a stale task ranking");
    qInfo("PASS task query reading position: exact filters, sort, page, selection and scroll, no sample rereads, comparison and invalidation");
}

void verifyOrderedEventInstances()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    using Order = Analysis::EventOrder;
    constexpr int64_t traceRows = 1400, firstWake = 1007, lastWake = 1029;
    const auto switchName = QStringLiteral("sched:sched_switch"), wakeName = QStringLiteral("sched:sched_wakeup");
    Reads full, ordered;
    Analysis::Ranges visibleRanges;
    std::optional<Analysis::Interval> fittedInterval;
    std::vector<std::pair<Metric, Analysis::Interval>> scopedRequests;
    std::vector<std::pair<int64_t, Order>> starts;
    std::function<void()> onBinSample;
    const auto scan = [&](int64_t start, Reads &reads, Order order = Order::EarliestFirst, bool binScan = false) {
        const bool reverse = order == Order::LatestFirst;
        ++reads.scans;
        return Analysis::Scan{{{size_t(reverse ? start + 1 : traceRows - start), [&, start, reverse, binScan](size_t index) {
            ++reads.samples;
            if (binScan && onBinSample) {
                auto ready = std::exchange(onBinSample, {});
                ready();
            }
            const auto row = reverse ? start - int64_t(index) : start + int64_t(index);
            const auto timestamp = row / 3;
            return Analysis::Sample{row == firstWake || row == lastWake ? wakeName : switchName, timestamp, timestamp, row};
        }}}};
    };
    Analysis panel(nullptr, [&](Metric metric, Analysis::Scope scope, std::optional<Analysis::Selection> selection,
                               int, QString &) -> std::optional<Analysis::Query> {
        const auto interval = scope == Analysis::Scope::Selection && selection ? selection->interval : Analysis::Interval{0, traceRows / 3};
        if (scope == Analysis::Scope::Selection && selection)
            scopedRequests.emplace_back(metric, interval);
        if (metric != Metric::Events)
            return {};
        const bool binScan = scope == Analysis::Scope::Selection && selection;
        return Analysis::Query{interval.first, interval.second, QStringLiteral("Event fixture"), false,
            [&, binScan] { return scan(0, full, Order::EarliestFirst, binScan); }, -1,
            [&](int64_t start, Order order) {
                starts.emplace_back(start, order);
                return scan(start, ordered, order);
            }};
    }, [](Metric, int64_t, Analysis::Interval, Analysis::Destination, std::optional<Analysis::Selection>) {}, [&](Analysis::Ranges ranges) { visibleRanges = ranges; },
    [&](Analysis::Interval interval) { fittedInterval = interval; });
    panel.resize(900, 600);
    panel.show();
    panel.activateWindow();
    waitFor([&] { return panel.isActiveWindow(); }, "the event distribution test window did not become active");
    auto *open = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-overview-open-3"));
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *browse = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-browse"));
    auto *back = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-back-to-groups"));
    auto *order = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-instance-order"));
    auto *locate = panel.findChild<QToolButton *>(QStringLiteral("funcgraph-analysis-instance-locate"));
    require(open && groups && instances && browse && back && order && locate, "missing event instance controls");
    panel.analyzeViewport(Metric::Overview);
    waitFor([&] { return open->isEnabled(); }, "event overview did not finish");
    open->click();
    waitFor([&] { return groups->isVisible() && groups->isEnabled() && groups->rowCount() == 2; }, "event groups did not open");
    const auto openGroup = [&](int group, const QString &name, int limit) {
        require(groups->item(group, 0)->text() == name, "wrong event group order");
        groups->selectRow(group);
        browse->click();
        waitFor([&] { return instances->isVisible() && instances->rowCount() == limit; }, "event instances did not finish");
    };
    const auto rowAt = [&](int row) { return instances->item(row, 0)->data(Qt::UserRole + 1).toLongLong(); };
    openGroup(0, switchName, 300);
    for (int row = 0; row < 300; ++row)
        require(rowAt(row) == row, "first 300 events were lost or timestamp ties were reordered");
    require(starts == std::vector{std::pair{int64_t{0}, Order::EarliestFirst}} && ordered.samples == 300,
            "dense event drill-down did not stop at its display limit");
    auto *pendingStatus = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-instance-status"));
    auto *pendingNext = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-next-instances"));
    require(pendingStatus && pendingNext && pendingNext->isEnabled(), "missing paged event preview controls");
    order->setCurrentText(QStringLiteral("Latest first"));
    require(!locate->isEnabled() && !instances->isEnabled() && instances->rowCount() == 300 && rowAt(0) == 0 &&
            pendingStatus->text().contains(QStringLiteral("read-only")) && pendingNext->isVisible() && !pendingNext->isEnabled(),
            "pending event order did not keep the previous page visible and read-only");
    waitFor([&] { return instances->isEnabled() && instances->rowCount() == 300; }, "reverse event preview did not finish");
    for (int row = 0; row < 300; ++row)
        require(rowAt(row) == traceRows - 1 - row, "latest 300 events were lost or timestamp ties were reordered");
    require(starts.size() == 2 && starts.back() == std::pair{traceRows - 1, Order::LatestFirst} && ordered.samples == 600,
            "reverse event preview did not stop at its display limit");
    order->setCurrentText(QStringLiteral("Earliest first"));
    require(rowAt(0) == 0 && ordered.scans == 2, "switching back to the first events lost its preview cache");
    back->click();
    openGroup(1, wakeName, 2);
    require(rowAt(0) == firstWake && rowAt(1) == lastWake && starts.size() == 3 && starts.back() == std::pair{firstWake, Order::EarliestFirst} &&
            ordered.samples == 600 + lastWake - firstWake + 1, "rare event drill-down reread the prefix or tail");
    instances->selectRow(1);
    order->setCurrentText(QStringLiteral("Latest first"));
    waitFor([&] { return instances->isEnabled() && instances->rowCount() == 2; }, "last rare events did not open");
    require(rowAt(0) == lastWake && rowAt(1) == firstWake && instances->currentRow() == 0 && starts.size() == 4 &&
            starts.back() == std::pair{lastWake, Order::LatestFirst} && ordered.samples == 600 + 2 * (lastWake - firstWake + 1),
            "reverse rare event preview lost selection or read past its match count");
    back->click();
    openGroup(1, wakeName, 2);
    order->setCurrentText(QStringLiteral("Earliest first"));
    require(rowAt(instances->currentRow()) == lastWake && ordered.scans == 4 && full.scans == 1 && full.samples == traceRows,
            "reopening an event group rescanned the trace or lost the selected original row");
    qInfo("PASS chronological event drill-down: bounded forward and reverse reads, stable ties, selection and cache");

    auto *nextPage = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-next-instances"));
    auto *previousPage = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-previous-instances"));
    auto *pageStatus = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-instance-page-status"));
    require(nextPage && previousPage && pageStatus && !nextPage->isVisible(), "small event group showed an instance pager");
    back->click();
    openGroup(0, switchName, 300);
    std::vector<int64_t> expectedRows;
    for (int64_t row = 0; row < traceRows; ++row)
        if (row != firstWake && row != lastWake)
            expectedRows.push_back(row);
    const auto checkPage = [&](int offset) {
        const auto count = std::min(300, int(expectedRows.size()) - offset);
        waitFor([&] { return instances->isEnabled() && instances->rowCount() == count &&
            pageStatus->text() == QStringLiteral("%1–%2 of 1398").arg(offset + 1).arg(offset + count); }, "event page did not finish");
        for (int row = 0; row < count; ++row)
            require(rowAt(row) == expectedRows[offset + row], "event page duplicated, omitted or reordered an original row");
    };
    checkPage(0);
    const auto beforeForward = ordered.samples;
    QTest::keyClick(nextPage, Qt::Key_Space);
    require(!locate->isEnabled(), "loading an uncached page left a stale event link");
    checkPage(300);
    require(starts.back() == std::pair{int64_t{300}, Order::EarliestFirst} && ordered.samples == beforeForward + 300,
            "advancing an event page replayed the prefix or scanned past its last match");
    for (int offset = 600; offset <= 1200; offset += 300) {
        nextPage->click();
        checkPage(offset);
    }
    require(!nextPage->isEnabled() && previousPage->isEnabled() && ordered.samples == beforeForward + traceRows - 300 &&
            visibleRanges.current == Analysis::Interval{0, 466}, "last event page read excess rows or changed the range");
    const auto completedPages = ordered.samples;
    previousPage->click();
    checkPage(900);
    nextPage->click();
    checkPage(1200);
    require(ordered.samples == completedPages, "adjacent cached pages reread the trace");
    order->setCurrentText(QStringLiteral("Latest first"));
    std::reverse(expectedRows.begin(), expectedRows.end());
    checkPage(0);
    nextPage->click();
    checkPage(300);
    require(starts.back() == std::pair{int64_t{1099}, Order::LatestFirst} && ordered.samples == completedPages + 302,
            "reverse paging did not begin just before the last raw row");
    order->setCurrentText(QStringLiteral("Earliest first"));
    std::reverse(expectedRows.begin(), expectedRows.end());
    checkPage(0);
    qInfo("PASS event instance pages: complete forward order, tied timestamps, reverse seek and cached revisit");

    auto *distribution = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-distribution"));
    auto *bars = panel.findChild<QWidget *>(QStringLiteral("funcgraph-analysis-event-bars"));
    auto *bins = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-distribution-bin"));
    auto *peak = panel.findChild<QToolButton *>(QStringLiteral("funcgraph-analysis-peak-bin"));
    auto *zoom = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-zoom-event-bin"));
    auto *analyzeBin = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-analyze-event-bin"));
    require(distribution && bars && bins && peak && zoom && analyzeBin, "missing event distribution controls");
    back->click();
    openGroup(0, switchName, 300);
    const auto readsBeforeDistribution = ordered.samples;
    distribution->click();
    require(bars->isVisible() && peak->isEnabled() && bins->count() == 33 && ordered.samples == readsBeforeDistribution,
            "opening a chart from counted event groups did not use their exact distribution");
    distribution->click();
    QTest::qWait(20);
    require(!bars->isVisible() && ordered.samples == readsBeforeDistribution, "closing the chart changed the cached preview");
    distribution->click();
    waitFor([&] { return bars->isVisible() && bins->count() == 33; }, "event distribution did not finish");
    require(ordered.samples == readsBeforeDistribution && bins->currentData().toInt() == -1 && rowAt(0) == 0,
            "opening the histogram reread records or changed the full preview");
    const int middle = 11;
    bins->setCurrentIndex(bins->findData(middle + 1));
    require(!instances->isEnabled() && !locate->isEnabled() && instances->rowCount() == 300 && rowAt(0) == 0 &&
            pendingStatus->text().contains(QStringLiteral("read-only")), "a cold bin did not retain the old table safely");
    bins->setCurrentIndex(0);
    require(instances->isEnabled() && locate->isEnabled() && rowAt(0) == 0 && pendingNext->isEnabled(),
            "returning to the cached full range did not unlock its page immediately");
    QTest::qWait(20);
    require(ordered.samples == readsBeforeDistribution && !visibleRanges.eventBin && rowAt(0) == 0 &&
            !pendingStatus->text().contains(QStringLiteral("read-only")), "a superseded bin scan read or replaced the cached page");
    qInfo("PASS pending instances: previous page stays visible and locked, cached return cancels the superseded scan");
    const auto middlePosition = QPoint((2 * middle + 1) * bars->width() / 64, bars->height() / 2);
    QTest::mouseClick(bars, Qt::LeftButton, Qt::NoModifier, middlePosition);
    waitFor([&] { return instances->rowCount() == 45; }, "clicking a bar did not show its events");
    require(bins->currentData().toInt() == middle && rowAt(0) == 495 && rowAt(44) == 539 &&
            ordered.samples == readsBeforeDistribution + 45, "bar scope did not honor exact bin boundaries");
    require(visibleRanges.eventBin == Analysis::Interval{165, 179} && visibleRanges.current == Analysis::Interval{0, 466} &&
            zoom->isEnabled() && !fittedInterval, "selecting a distribution bin changed the captured range or requested implicit zoom");
    const auto readsBeforeFit = ordered.samples;
    zoom->click();
    require(fittedInterval == visibleRanges.eventBin && ordered.samples == readsBeforeFit && rowAt(0) == 495,
            "zooming a bin did not forward the exact interval or changed the result preview");
    instances->selectRow(19);
    const QPersistentModelIndex preparedBinRow(instances->model()->index(19, 0));
    back->click();
    require(groups->isVisible() && !visibleRanges.eventBin && visibleRanges.current == Analysis::Interval{0, 466},
            "returning to groups left the bin on the ruler or changed the captured range");
    browse->click();
    require(instances->isVisible() && instances->isEnabled() && bars->isVisible() && bins->currentData().toInt() == middle &&
            preparedBinRow.isValid() && rowAt(instances->currentRow()) == 514 && instances->hasFocus() &&
            visibleRanges.eventBin == Analysis::Interval{165, 179} && ordered.samples == readsBeforeFit,
            "reopening a completed event group reset or reread its selected bin and instance");
    scopedRequests.clear();
    analyzeBin->click();
    auto *scoped = panel.findChild<QWidget *>(QStringLiteral("funcgraph-analysis-event-bin-overview"));
    require(scoped && scoped->isVisible() && !instances->isVisible() && visibleRanges.eventBin == Analysis::Interval{165, 179} &&
            visibleRanges.current == Analysis::Interval{0, 466}, "analyzing a bin replaced the saved chart or its ruler ranges");
    require(scopedRequests == std::vector<std::pair<Metric, Analysis::Interval>>{{Metric::Events, {165, 179}}, {Metric::Calls, {165, 179}},
            {Metric::Waits, {165, 179}}, {Metric::CpuActivity, {165, 179}}}, "bin overview did not request the exact event interval for every metric");
    auto *backToDistribution = scoped->findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-back-to-distribution"));
    auto *scope = scoped->findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-scope"));
    auto *binEvents = scoped->findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-overview-open-3"));
    auto *binGroups = scoped->findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *binSearch = scoped->findChild<QLineEdit *>(QStringLiteral("funcgraph-analysis-filter"));
    require(backToDistribution && scope && !scope->isVisible() && binEvents && binGroups && binSearch,
            "bin overview exposed a different time scope or has no detail navigation");
    const auto binStarted = full;
    onBinSample = [&] {
        QTimer::singleShot(0, backToDistribution, [=] { backToDistribution->click(); });
        QThread::msleep(8);
    };
    waitFor([&] { return !scoped->isVisible(); }, "bin overview could not be left during scanning");
    const auto binPaused = full;
    QTest::qWait(20);
    require(instances->isVisible() && bins->currentData().toInt() == middle && rowAt(instances->currentRow()) == 514 &&
            binPaused.samples > binStarted.samples && binPaused.samples < binStarted.samples + traceRows && full.samples == binPaused.samples,
            "returning from the bin overview left a background scan or lost chart selection");
    analyzeBin->click();
    waitFor([&] { return binEvents->isEnabled(); }, "paused bin did not finish on revisit");
    require(scopedRequests.size() == 4 && full.scans == binStarted.scans && full.samples == binStarted.samples + traceRows,
            "reopening the same bin restarted its query or replayed scanned records");
    binEvents->click();
    waitFor([&] { return binGroups->rowCount() == 1; }, "bin event groups did not open");
    binSearch->setText(QStringLiteral("sched_switch"));
    waitFor([&] { return binGroups->isEnabled(); }, "bin event filter did not finish");
    binGroups->selectRow(0);
    binSearch->setFocus();
    require(binSearch->hasFocus(), "the bin search did not receive focus before leaving the bin");
    const auto binCompleted = full;
    for (const bool mouse : {false, true}) {
        if (mouse) {
            QTest::mouseClick(backToDistribution, Qt::LeftButton);
            QTest::mouseClick(analyzeBin, Qt::LeftButton);
        } else {
            backToDistribution->click();
            analyzeBin->click();
        }
        require(binGroups->isVisible() && binGroups->currentRow() == 0 &&
                binSearch->text() == QStringLiteral("sched_switch"), "reopening a completed bin reset its group reading position");
        require(full.scans == binCompleted.scans && full.samples == binCompleted.samples,
                "reopening a completed bin reread the trace");
        require(binSearch->hasFocus(), mouse ? "mouse revisit did not restore focus to the bin search" :
                "reopening a completed bin did not restore focus to its search");
    }
    backToDistribution->click();
    QTest::mouseClick(bars, Qt::LeftButton, Qt::NoModifier, middlePosition);
    require(bins->currentData().toInt() == -1 && instances->rowCount() == 300 && rowAt(0) == 0, "selecting the same bar did not restore the full preview");
    require(!visibleRanges.eventBin && !zoom->isEnabled(), "clearing a bin left a stale time guide or zoom action");
    QTest::mouseClick(bars, Qt::LeftButton, Qt::NoModifier, QPoint(bars->width() - 1, bars->height() / 2));
    waitFor([&] { return instances->rowCount() == 5; }, "final partial-width bin did not open");
    require(rowAt(0) == 1395 && rowAt(4) == 1399, "final bin excluded the end of the interval");
    analyzeBin->click();
    require(scopedRequests.size() == 8 && scopedRequests[4] == std::make_pair(Metric::Events, Analysis::Interval{465, 466}) &&
            !binGroups->isVisible(), "a different bin reused the previous interval or its detail page");
    backToDistribution->click();
    order->setCurrentText(QStringLiteral("Latest first"));
    waitFor([&] { return instances->isEnabled() && instances->rowCount() == 5; }, "latest order lost the selected bin");
    require(rowAt(0) == 1399 && rowAt(4) == 1395 && rowAt(instances->currentRow()) == 1395,
            "latest order lost the selected original row or bin scope");
    const auto readsAfterBins = ordered.samples;
    back->click();
    require(!visibleRanges.eventBin, "leaving the instance list left a stale time guide");
    openGroup(0, switchName, 5);
    require(bars->isVisible() && bins->currentData().toInt() == 31 && rowAt(instances->currentRow()) == 1395 &&
            visibleRanges.eventBin == Analysis::Interval{465, 466} && ordered.samples == readsAfterBins,
            "reopening the group lost its latest-first bin or selected event");
    bins->setCurrentIndex(0);
    require(bars->isVisible() && bins->currentData().toInt() == -1 && ordered.samples == readsAfterBins,
            "clearing the restored bin did not return to the cached full preview");
    const auto beforePeakFit = fittedInterval;
    const auto beforePeakReads = ordered.samples;
    require(peak->isVisible() && peak->isEnabled(), "nonempty chart did not offer a peak");
    QTest::keyClick(peak, Qt::Key_Space);
    waitFor([&] { return instances->rowCount() == 45; }, "peak did not load the winning event bin");
    require(bins->currentData().toInt() == 0 && visibleRanges.eventBin == Analysis::Interval{0, 14},
            "equal counts did not pick the earliest bin");
    require(visibleRanges.current == Analysis::Interval{0, 466} && fittedInterval == beforePeakFit,
            "Peak moved the range or zoomed the timeline");
    require(order->currentText() == QStringLiteral("Latest first") && rowAt(0) == 44 && rowAt(44) == 0 &&
            ordered.samples == beforePeakReads + 45, "Peak changed the reading order, opened the wrong rows, or reread the chart");
    bins->setCurrentIndex(bins->findData(31));
    analyzeBin->click();
    require(scopedRequests.size() == 12 && scopedRequests[8] == std::make_pair(Metric::Events, Analysis::Interval{465, 466}),
            "leaving the parent analysis kept an obsolete bin query");
    qInfo("PASS event distribution: exact interactive bins, no rescan, bounded previews and cached reopen");
    qInfo("PASS bin analysis revisit: exact pause and resume, retained group reading position, and bounded invalidation");
}

void verifyPendingOrderedEventPages()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    using Order = Analysis::EventOrder;
    constexpr int64_t eventCount = 920, rowCount = eventCount + 2;
    constexpr Analysis::Interval range{0, rowCount};
    std::array<int, rowCount> identities{};
    const auto indexedRows = [](bool reordered) {
        std::vector<int64_t> rows;
        for (int64_t event = 0; event < eventCount; ++event) {
            if (event == (reordered ? 600 : 300))
                rows.push_back(eventCount + reordered);
            rows.push_back(event);
        }
        rows.push_back(eventCount + !reordered);
        return rows;
    };
    auto rows = indexedRows(false);
    const auto entryAt = [&](int64_t row) -> const kshark_entry * {
        return row >= 0 && row < rowCount ? reinterpret_cast<const kshark_entry *>(&identities[rows[row]]) : nullptr;
    };
    const auto reboundRow = [&](const kshark_entry *entry) -> int64_t {
        for (int64_t row = 0; row < rowCount; ++row)
            if (entryAt(row) == entry)
                return row;
        return -1;
    };
    const auto clock = [](int stream) -> std::optional<int64_t> { return stream == 0 ? std::optional<int64_t>{0} : std::nullopt; };
    int reads = 0;
    const auto scan = [&](int64_t start, Order order) {
        const auto backwards = order == Order::LatestFirst;
        return Analysis::Scan{{{size_t(backwards ? start + 1 : rowCount - start), [&, start, backwards](size_t index) {
            ++reads;
            const auto row = backwards ? start - int64_t(index) : start + int64_t(index);
            if (rows[row] >= eventCount)
                return Analysis::Sample{};
            const auto time = rows[row] / 2;
            return Analysis::Sample{QStringLiteral("sched:sched_switch"), time, time, row};
        }}}};
    };
    Analysis panel(nullptr, [&](auto, auto, auto, int, QString &) -> std::optional<Analysis::Query> {
        return Analysis::Query{range.first, range.second, QStringLiteral("Reordered event pages"), false,
            [&] { return scan(0, Order::EarliestFirst); }, -1, scan};
    }, [](auto, auto, auto, auto, auto) {}, [](auto) {});
    panel.setEventCpus(0, {0});
    panel.resize(900, 600);
    panel.show();
    const auto button = [&](const QString &name) { return panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-") + name); };
    auto *browse = button(QStringLiteral("browse")), *next = button(QStringLiteral("next-instances")),
         *previous = button(QStringLiteral("previous-instances"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *page = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-instance-page-status"));
    auto *order = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-instance-order"));
    require(browse && next && previous && instances && page && order, "missing reordered event page controls");
    const auto originalId = [&](int row) {
        const auto original = instances->item(row, 0)->data(Qt::UserRole + 1).toLongLong();
        require(original >= 0 && original < rowCount, "instance has an invalid source row");
        return rows[original];
    };
    const auto verifyPage = [&](int first, const char *failure, bool latest = false) {
        const auto label = QStringLiteral("%1–%2 of %3").arg(first + 1).arg(first + 300).arg(eventCount);
        waitFor([&] { return instances->isVisible() && instances->isEnabled() && instances->rowCount() == 300 && page->text() == label; }, failure);
        for (int row = 0; row < 300; ++row)
            require(originalId(row) == (latest ? eventCount - 1 - first - row : first + row),
                    "reordering duplicated, skipped or reversed an event on the pending page");
    };
    const auto reorder = [&](bool moved) {
        require(!instances->isEnabled(), "the event page had already published before reordering");
        require(panel.prepareReorder(clock, entryAt), "the pending event page could not be captured");
        rows = indexedRows(moved);
        panel.restoreReorder(clock, reboundRow);
    };
    panel.analyzeViewport(Metric::Events);
    waitFor([&] { return browse->isEnabled(); }, "the reordered event fixture did not finish counting");
    browse->click();
    verifyPage(0, "the first page did not settle");
    next->click();
    reorder(true);
    verifyPage(300, "reordering lost a forward turn after an unrelated row moved");
    next->click();
    verifyPage(600, "the forward turn broke subsequent paging");

    require(panel.prepareReorder(clock, entryAt), "could not capture the third event page");
    panel.restoreReorder(clock, reboundRow);
    verifyPage(600, "reindexing did not restore the third event page");
    previous->click();
    reorder(false);
    verifyPage(300, "reordering lost a reverse turn after an unrelated row moved");
    qInfo("PASS event page turns during reordering: exact forward and reverse boundaries across moved foreign rows");

    auto *scroll = instances->verticalScrollBar();
    instances->selectRow(50);
    scroll->setValue(42);
    const auto readingScroll = scroll->value();
    const auto beforeCancel = reads;
    order->setCurrentText(QStringLiteral("Latest first"));
    require(!instances->isEnabled(), "the uncached order switch did not leave a pending page");
    order->setCurrentText(QStringLiteral("Earliest first"));
    require(instances->isEnabled() && page->text() == QStringLiteral("301–600 of 920") &&
            originalId(instances->currentRow()) == 350 && scroll->value() == readingScroll,
            "cancelling an order switch did not immediately restore its original page, event and scroll");
    QTest::qWait(20);
    require(reads == beforeCancel && page->text() == QStringLiteral("301–600 of 920"),
            "the cancelled order switch read records or replaced the restored page");

    for (const int selected : {10, 50}) {
        instances->selectRow(selected);
        const auto identity = originalId(selected);
        const auto offset = (eventCount - 1 - identity) / 300 * 300;
        const auto before = reads;
        order->setCurrentText(QStringLiteral("Latest first"));
        verifyPage(offset, "switching to latest-first did not follow the selected event", true);
        require(originalId(instances->currentRow()) == identity &&
                instances->viewport()->rect().intersects(instances->visualItemRect(instances->item(instances->currentRow(), 0))) &&
                reads > before && reads - before <= 302,
                "latest-first lost the event, left it offscreen or read past one page");
        const auto cached = reads;
        order->setCurrentText(QStringLiteral("Earliest first"));
        verifyPage(300, "switching back did not restore the page containing the selected event");
        require(originalId(instances->currentRow()) == identity && reads == cached,
                "switching back lost the exact event or rescanned the cached page");
    }
    previous->click();
    verifyPage(0, "could not return to the first chronological page");
    require(instances->currentRow() == 0, "a page turn unexpectedly carried the previous selection");
    QTest::mouseClick(instances->viewport(), Qt::LeftButton, Qt::NoModifier,
                      instances->visualItemRect(instances->item(0, 0)).center());
    const auto beforeLast = reads;
    order->setCurrentText(QStringLiteral("Latest first"));
    waitFor([&] { return instances->isEnabled() && instances->rowCount() == 20 &&
        page->text() == QStringLiteral("901–920 of 920"); }, "clicking the already highlighted row did not anchor the partial last page");
    for (int row = 0; row < 20; ++row)
        require(originalId(row) == 19 - row, "the partial last page lost or reordered a matching record");
    require(instances->currentRow() == 19 && reads == beforeLast + 20,
            "the partial last page lost the selected row or read extra records");
    qInfo("PASS instance order: selected event stays visible across page boundaries, ties and cached order switches");
}

void verifyPendingPageAfterRangeChange(fg::RangeAnalysis::Metric metric)
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    using Order = Analysis::EventOrder;
    constexpr int64_t count = 940;
    const bool events = metric == Metric::Events;
    int64_t clockOffset = 0;
    std::array<int, count> identities{};
    const auto anchor = [&](int64_t row) -> const kshark_entry * {
        return row >= 0 && row < count ? reinterpret_cast<const kshark_entry *>(&identities[row]) : nullptr;
    };
    const auto reboundRow = [&](const kshark_entry *entry) -> int64_t {
        for (int64_t row = 0; row < count; ++row)
            if (anchor(row) == entry)
                return row;
        return -1;
    };
    const auto clock = [&](int stream) -> std::optional<int64_t> { return stream == 0 ? std::optional{clockOffset} : std::nullopt; };
    const auto scan = [&](int64_t from, Order order) {
        const bool reverse = order == Order::LatestFirst;
        return Analysis::Scan{{{size_t(reverse ? from + 1 : count - from), [&, from, reverse, shift = clockOffset](size_t index) {
            const auto row = reverse ? from - int64_t(index) : from + int64_t(index);
            const auto start = row * 10 + shift;
            return Analysis::Sample{events ? QStringLiteral("sched:sched_switch") : QStringLiteral("root"), start, start + !events, row};
        }}}};
    };
    Analysis panel(nullptr, [&](auto, auto, auto, int, QString &) -> std::optional<Analysis::Query> {
        Analysis::Query query{0, count * 10, QStringLiteral("Fixed-range page fixture"), false, [&] { return scan(0, Order::EarliestFirst); }};
        if (events)
            query.makeOrderedEventScanFrom = scan;
        return query;
    }, [](auto, auto, auto, auto, auto) {}, [](auto) {});
    panel.setEventCpus(0, {0});
    panel.resize(900, 600);
    panel.show();
    const auto button = [&](const QString &name) { return panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-") + name); };
    auto *browse = button(QStringLiteral("browse")), *next = button(QStringLiteral("next-instances")),
         *previous = button(QStringLiteral("previous-instances"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *page = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-instance-page-status"));
    require(browse && next && previous && instances && page, "missing fixed-range paging controls");
    const auto verifyPage = [&](int offset, int first, int total, const char *failure) {
        const auto label = QStringLiteral("%1–%2 of %3").arg(offset + 1).arg(offset + 300).arg(total);
        waitFor([&] { return instances->isVisible() && instances->isEnabled() && instances->rowCount() == 300 && page->text() == label; }, failure);
        for (int row = 0; row < 300; ++row)
            require(instances->item(row, 0)->data(Qt::UserRole + 1).toLongLong() == first + row,
                    "the recalculated page did not contain consecutive original records");
    };
    const auto calibrate = [&](int64_t shift) {
        require(panel.prepareReorder(clock, anchor), "could not capture the pending fixed-range page");
        clockOffset = shift;
        panel.restoreReorder(clock, reboundRow);
    };
    panel.analyzeViewport(metric);
    waitFor([&] { return browse->isEnabled(); }, "the fixed-range analysis did not finish");
    browse->click();
    verifyPage(0, 0, count, "the first fixed-range page did not settle");
    next->click();
    require(!instances->isEnabled(), "the fixed-range page published before calibration could interrupt it");
    calibrate(20);
    calibrate(-100);
    verifyPage(300, 310, count - 10, "changing the analyzed membership lost the pending next-page request");
    if (events) {
        next->click();
        verifyPage(600, 610, count - 10, "could not open the third fixed-range event page");
        calibrate(-100);
        verifyPage(600, 610, count - 10, "same-range reindex did not recover the third page");
        previous->click();
        require(!instances->isEnabled(), "the previous page published before calibration could interrupt it");
        calibrate(-80);
        verifyPage(300, 308, count - 8, "the reverse request did not follow the updated event ranks");

        next->click();
        verifyPage(600, 608, count - 8, "could not return to the third event page");
        instances->selectRow(40);
        auto *scroll = instances->verticalScrollBar();
        scroll->setValue(30);
        const auto readingScroll = scroll->value();
        next->click();
        require(!instances->isEnabled(), "the last page published before calibration could remove it");
        calibrate(410);
        verifyPage(600, 600, 900, "removing the pending destination did not restore the source page");
        require(instances->currentRow() == 48 && scroll->value() == readingScroll,
                "removing the pending destination lost the selected event or scroll position");
        require(!next->isEnabled(), "the removed page remained available after recalibration");

        calibrate(-80);
        verifyPage(600, 608, count - 8, "could not restore the third page before testing its new rank");
        next->click();
        require(!instances->isEnabled(), "the last page published before calibration could move the source page");
        calibrate(3410);
        verifyPage(300, 300, 600, "a pending turn beyond the new range did not stay on its last full page");
        require(!next->isEnabled(), "the removed page remained available after recalibration");
    }
    qInfo("PASS pending instance page after range change (metric %d): consecutive calibration and recounted ranks", int(metric));
}

void verifyBoundedEventDistributions()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    const auto name = [](int type) { return QStringLiteral("events:type_%1").arg(type); };
    Reads reads;
    Analysis panel(nullptr, [&](auto, auto, auto, int, QString &) -> std::optional<Analysis::Query> {
        return Analysis::Query{0, 95, QStringLiteral("Ten event types"), false, [&] {
            ++reads.scans;
            return Analysis::Scan{{{100, [&](size_t index) {
                ++reads.samples;
                const auto timestamp = int64_t(index / 2);
                return Analysis::Sample{name(int(index % 10)), timestamp, timestamp, int64_t(index), 0, 42};
            }}}};
        }};
    }, {}, {});
    panel.resize(840, 540);
    panel.show();
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *browse = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-browse"));
    auto *back = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-back-to-groups"));
    auto *chart = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-distribution"));
    auto *bars = panel.findChild<QWidget *>(QStringLiteral("funcgraph-analysis-event-bars"));
    auto *bins = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-distribution-bin"));
    require(groups && instances && browse && back && chart && bars && bins, "missing distribution cache controls");
    panel.analyzeViewport(Metric::Events);
    waitFor([&] { return groups->isEnabled() && groups->rowCount() == 10; }, "wide event grouping did not finish");
    const auto open = [&](int type) {
        const auto matches = groups->findItems(name(type), Qt::MatchExactly);
        require(matches.size() == 1, "could not find a counted event type");
        groups->selectRow(matches.front()->row());
        browse->click();
        waitFor([&] { return instances->isEnabled() && instances->rowCount() == 10; }, "could not open type instances");
    };
    open(0);
    const auto counted = reads;
    chart->click();
    require(bars->isVisible() && bins->count() == 11 && reads.scans == counted.scans && reads.samples == counted.samples,
            "a retained distribution reread instances or used the wrong bins");
    back->click();
    open(9);
    const auto beforeMiss = reads;
    chart->click();
    require(!bars->isVisible() && reads.samples == beforeMiss.samples, "an uncached chart blocked or published a stale result");
    chart->click();
    QTest::qWait(20);
    require(!bars->isVisible() && reads.samples == beforeMiss.samples, "closing an uncached chart left its scan running");
    chart->click();
    waitFor([&] { return bars->isVisible() && bins->count() == 11; }, "uncached event distribution did not finish");
    require(reads.samples == beforeMiss.samples + 100, "on-demand distribution scanned the wrong event range");
    const auto complete = reads;
    chart->click();
    chart->click();
    require(bars->isVisible() && reads.scans == complete.scans && reads.samples == complete.samples,
            "reopening a recovered distribution reread the range");
    qInfo("PASS bounded event distributions: cached exact bins, cancellable overflow and cached revisit");
}

void verifySparseOrderedEventDrilldown()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    using Order = Analysis::EventOrder;
    constexpr int64_t earlyCount = 450, lateCount = 170, lateStart = 32000;
    constexpr int64_t rowCount = lateStart + lateCount, matches = earlyCount + lateCount;
    const auto target = QStringLiteral("sched:sched_switch");
    const auto sample = [&](int64_t row) {
        return Analysis::Sample{row < earlyCount || row >= lateStart ? target : QStringLiteral("events:other"), row, row, row};
    };
    int reads = 0;
    const auto scan = [&](int64_t anchor, Order order, std::vector<Analysis::EventRowRange> ranges) {
        Analysis::Scan result;
        if (ranges.empty())
            ranges.push_back({0, rowCount - 1});
        const bool reverse = order == Order::LatestFirst;
        if (reverse)
            std::reverse(ranges.begin(), ranges.end());
        for (auto range : ranges) {
            if (reverse)
                range.last = std::min(range.last, anchor);
            else
                range.first = std::max(range.first, anchor);
            if (range.first <= range.last) {
                result.sources.push_back({size_t(range.last - range.first + 1), [&, range, reverse](size_t index) {
                    ++reads;
                    return sample(reverse ? range.last - int64_t(index) : range.first + int64_t(index));
                }});
            }
        }
        return result;
    };
    Analysis panel(nullptr, [&](auto, auto, auto, int, QString &) -> std::optional<Analysis::Query> {
        Analysis::Query query{0, rowCount - 1, QStringLiteral("Sparse events"), false,
            [&] { return scan(0, Order::EarliestFirst, {}); }, -1,
            [&](int64_t anchor, Order order) { return scan(anchor, order, {}); }};
        query.makeOrderedEventScanInRows = scan;
        return query;
    }, {}, {});
    panel.resize(900, 600);
    panel.show();
    const auto button = [&](const char *name) { return panel.findChild<QPushButton *>(QLatin1String(name)); };
    auto *browse = button("funcgraph-analysis-browse"), *next = button("funcgraph-analysis-next-instances");
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *order = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-instance-order"));
    auto *status = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-instance-page-status"));
    require(browse && next && groups && instances && order && status, "missing sparse event controls");
    panel.analyzeViewport(Metric::Events);
    waitFor([&] { return groups->isEnabled() && groups->rowCount() == 2; }, "sparse event counts did not finish");
    const auto group = groups->findItems(target, Qt::MatchExactly);
    require(group.size() == 1, "could not locate the counted sparse group");
    groups->selectRow(group.front()->row());
    browse->click();
    const auto verifyPage = [&](int first, bool reverse) {
        const auto label = QStringLiteral("%1–%2 of %3").arg(first + 1).arg(first + 300).arg(matches);
        waitFor([&] { return instances->isEnabled() && instances->rowCount() == 300 && status->text() == label; },
                "the sparse event page did not finish");
        for (int index = 0; index < 300; ++index) {
            const auto rank = reverse ? matches - 1 - first - index : first + index;
            const auto expected = rank < earlyCount ? rank : lateStart + rank - earlyCount;
            require(instances->item(index, 0)->data(Qt::UserRole + 1).toLongLong() == expected,
                    "the sparse event page lost an original record or changed its order");
        }
    };
    verifyPage(0, false);
    const auto beforeForward = reads;
    next->click();
    verifyPage(300, false);
    require(reads == beforeForward + 300, "forward drill-down scanned the empty gap between populated bins");
    const auto beforeReverse = reads;
    order->setCurrentText(QStringLiteral("Latest first"));
    verifyPage(0, true);
    require(reads == beforeReverse + 300, "reverse drill-down scanned the empty gap between populated bins");
    qInfo("PASS sparse event drill-down: exact pages in both orders with 300 reads each across a 31550-row gap");
}

void verifyIntervalInstancePages(fg::RangeAnalysis::Metric metric)
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    const Analysis::Interval range{100, 4200};
    const auto primary = QStringLiteral("Group"), other = QStringLiteral("Other");
    const Analysis::Category category = metric == Metric::Waits ? Analysis::Category{Analysis::WaitPhase::Blocked} :
        metric == Metric::CpuActivity ? Analysis::Category{2} : Analysis::Category{};
    std::vector<Analysis::Sample> data;
    for (int64_t index = 0; index < 3650; ++index) {
        const auto start = index % 7 ? 96 + index % 17 : 4190 + index % 11;
        data.push_back({index % 9 ? primary : other, start, start + 15 + index % 41, index, 2, 42, category});
    }
    std::reverse(data.begin(), data.end());
    Reads reads, scoped;
    Analysis::Ranges guides;
    int64_t located = -1;
    Analysis panel(nullptr, [&](auto, auto, auto, int, QString &) -> std::optional<Analysis::Query> {
        return Analysis::Query{range.first, range.second, QStringLiteral("Interval pages"), false, [&] {
            ++reads.scans;
            return Analysis::Scan{{{data.size(), [&](size_t index) { ++reads.samples; return data[index]; }}}};
        }, -1, {}, [&](Analysis::Interval bin, const Analysis::Category &requested) {
            require(requested == category, "scoped interval page lost its category");
            ++scoped.scans;
            auto items = std::make_shared<std::vector<Analysis::Sample>>();
            for (const auto &sample : data)
                if (bin.first <= sample.start && sample.start <= bin.second)
                    items->push_back(sample);
            return Analysis::Scan{{{items->size(), [&, items](size_t index) { ++scoped.samples; return (*items)[index]; }}}};
        }};
    }, [&](auto, int64_t row, auto, auto, auto) { located = row; }, [&](auto ranges) { guides = ranges; });
    panel.resize(580, 490);
    panel.show();
    const auto button = [&](const QString &name) { return panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-") + name); };
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *order = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-instance-order"));
    auto *status = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-instance-page-status"));
    auto *locate = panel.findChild<QToolButton *>(QStringLiteral("funcgraph-analysis-instance-locate"));
    auto *bins = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-distribution-bin"));
    auto *browse = button(QStringLiteral("browse")), *next = button(QStringLiteral("next-instances")),
         *previous = button(QStringLiteral("previous-instances")), *distribution = button(QStringLiteral("distribution"));
    require(groups && instances && order && status && locate && bins && browse && next && previous && distribution,
            "interval paging controls are incomplete");
    const auto duration = [&](const auto &sample) { return std::min(sample.end, range.second) - std::max(sample.start, range.first); };
    const auto oracle = [&](bool earliest, std::optional<Analysis::Interval> bin = {}) {
        std::vector<Analysis::Sample> result;
        for (const auto &sample : data)
            if (sample.group == primary && duration(sample) > 0 && (!bin || (bin->first <= sample.start && sample.start <= bin->second)))
                result.push_back(sample);
        std::sort(result.begin(), result.end(), [&](const auto &left, const auto &right) {
            if (!earliest && duration(left) != duration(right))
                return duration(left) > duration(right);
            if (left.start != right.start)
                return left.start < right.start;
            return left.row < right.row;
        });
        return result;
    };
    const auto check = [&](const auto &expected, int offset) {
        const auto visible = std::min(300, int(expected.size()) - offset);
        waitFor([&] { return instances->isEnabled() && instances->rowCount() == visible &&
            status->text() == QStringLiteral("%1–%2 of %3").arg(offset + 1).arg(offset + visible).arg(expected.size()); },
            "interval page did not finish");
        for (int row = 0; row < visible; ++row) {
            const auto &sample = expected[offset + row];
            require(instances->item(row, 0)->data(Qt::UserRole + 1).toLongLong() == sample.row &&
                    instances->item(row, 2)->data(Qt::UserRole).toLongLong() == duration(sample),
                    "interval page changed original order or clipped duration");
        }
    };
    panel.analyzeViewport(metric);
    waitFor([&] { return browse->isEnabled(); }, "interval groups did not finish");
    require(groups->item(0, 0)->text() == primary, "interval fixture selected the wrong group");
    browse->click();
    const auto longest = oracle(false), earliest = oracle(true);
    check(longest, 0);
    next->click();
    require(!locate->isEnabled(), "cold interval page kept a stale locate action");
    order->setCurrentText(QStringLiteral("Earliest first"));
    check(earliest, 0);
    order->setCurrentText(QStringLiteral("Longest first"));
    check(longest, 0);
    const int last = ((int(longest.size()) - 1) / 300) * 300;
    const auto scansBeforeForward = reads.scans;
    const auto samplesBeforeForward = reads.samples;
    for (int offset = 300; offset <= last; offset += 300) {
        next->click();
        check(longest, offset);
    }
    const int pages = last / 300;
    qInfo("Interval pages (metric %d): %d forward pages, %zu scans, %zu sample reads", int(metric), pages,
          reads.scans - scansBeforeForward, reads.samples - samplesBeforeForward);
    const size_t expectedScans = (pages + 3) / 4;
    require(reads.scans == scansBeforeForward + expectedScans && reads.samples == samplesBeforeForward + expectedScans * data.size(),
            "sequential interval pages did not share their source scan");
    require(!next->isEnabled() && guides.current == range, "interval pagination passed the end or recaptured the range");
    instances->selectRow(7);
    locate->click();
    require(located == longest[last + 7].row, "later page located the wrong row");
    const auto beforeReverse = reads.samples;
    for (int offset = last - 300; offset >= 300; offset -= 300) {
        previous->click();
        check(longest, offset);
    }
    require(reads.samples == beforeReverse + data.size(), "reverse traversal did not refill its evicted adjacent pages in one scan");
    previous->click();
    check(longest, 0);
    const auto beforeCached = reads.samples;
    next->click();
    check(longest, 300);
    require(reads.samples == beforeCached, "cached interval page rescanned its range");
    distribution->click();
    waitFor([&] { return bins->isVisible() && bins->count() > 1; }, "interval histogram did not open");
    bins->setCurrentIndex(1);
    require(guides.eventBin.has_value(), "interval histogram did not select its first nonempty bin");
    const auto withinBin = oracle(false, guides.eventBin);
    require(withinBin.size() > 600, "interval bin was too small for paged verification");
    check(withinBin, 0);
    const auto fullBeforeBin = reads.samples, scopedBeforeBin = scoped.scans;
    next->click();
    check(withinBin, 300);
    require(scoped.scans == scopedBeforeBin + 1 && reads.samples == fullBeforeBin, "paging a bin rescanned the full range");
    next->click();
    check(withinBin, 600);
    require(scoped.scans == scopedBeforeBin + 1 && reads.samples == fullBeforeBin, "the neighboring bin page rescanned its intervals");
    order->setCurrentText(QStringLiteral("Earliest first"));
    const auto earliestInBin = oracle(true, guides.eventBin);
    check(earliestInBin, 0);
    const auto beforeEarliestBin = scoped.scans;
    next->click();
    check(earliestInBin, 300);
    next->click();
    check(earliestInBin, 600);
    require(scoped.scans == beforeEarliestBin + 1 && reads.samples == fullBeforeBin, "earliest pages did not share their scoped scan");
    distribution->click();
    check(earliest, 0);
    require(!guides.eventBin && guides.current == range, "closing the distribution carried a scoped page into the full range");
}

void verifyIntervalStartDistribution(fg::RangeAnalysis::Metric metric)
{
    using Analysis = fg::RangeAnalysis;
    const auto primary = QStringLiteral("Group"), running = QStringLiteral("Already running");
    const std::vector<Analysis::Sample> samples{
        {primary, 99, 700, 0}, {primary, 100, 195, 1}, {primary, 109, 700, 2},
        {primary, 110, 179, 3}, {running, 90, 120, 4}, {primary, 419, 460, 5},
    };
    const Analysis::Interval range{100, 419}, firstBin{100, 109};
    Reads reads, scoped;
    Analysis::Ranges shown;
    std::optional<std::tuple<Analysis::Metric, int64_t, Analysis::Interval, Analysis::Destination>> opened;
    Analysis panel(nullptr, [&](auto, auto, auto, int, QString &) -> std::optional<Analysis::Query> {
        return Analysis::Query{range.first, range.second, QStringLiteral("Interval fixture"), true, [&] {
            ++reads.scans;
            return Analysis::Scan{{{samples.size(), [&](size_t index) { ++reads.samples; return samples[index]; }}}};
        }, -1, {}, [&](Analysis::Interval bin, const Analysis::Category &) {
            ++scoped.scans;
            if (bin != firstBin)
                return Analysis::Scan{};
            return Analysis::Scan{{{2, [&](size_t index) { ++scoped.samples; return samples[index + 1]; }}}};
        }};
    }, [&](auto kind, auto row, auto interval, auto destination, auto) {
        opened.emplace(kind, row, interval, destination);
    }, [&](Analysis::Ranges ranges) { shown = ranges; });
    panel.resize(900, 600);
    panel.show();
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *browse = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-browse"));
    auto *distribution = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-distribution"));
    auto *status = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-distribution-status"));
    auto *bins = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-distribution-bin"));
    auto *peak = panel.findChild<QToolButton *>(QStringLiteral("funcgraph-analysis-peak-bin"));
    auto *back = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-back-to-groups"));
    auto *bars = panel.findChild<QWidget *>(QStringLiteral("funcgraph-analysis-event-bars"));
    require(groups && instances && browse && distribution && status && bins && peak && back && bars, "missing start distribution controls");
    panel.analyzeViewport(metric);
    waitFor([&] { return groups->isEnabled() && groups->rowCount() == 2; }, "interval groups did not load");
    const auto openGroup = [&](const QString &name, int total) {
        const auto matches = groups->findItems(name, Qt::MatchExactly);
        require(matches.size() == 1, "wrong interval group");
        groups->selectRow(matches.front()->row());
        browse->click();
        waitFor([&] { return instances->isVisible() && instances->rowCount() == total; }, "interval instances did not open");
        require(distribution->isVisible(), "start distribution was not available for interval metric");
    };
    openGroup(primary, 4);
    distribution->click();
    waitFor([&] { return bins->count() == 3; }, "start distribution did not finish");
    require(bins->itemText(1).endsWith(QStringLiteral("2 starts")) && bins->findData(1) == 2 && bins->findData(31) == -1 &&
            status->text().contains(QStringLiteral("1 already in progress")) && status->text().contains(QStringLiteral("partial data")),
            "start distribution counted running intervals or mishandled adjacent bin bounds");
    const auto fullReads = reads.samples;
    const QPoint firstPoint(bars->width() / 64, bars->height() / 2);
    QContextMenuEvent context(QContextMenuEvent::Mouse, firstPoint, bars->mapToGlobal(firstPoint));
    QApplication::sendEvent(bars, &context);
    auto *binMenu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    auto *raw = binMenu ? binMenu->findChild<QAction *>(QStringLiteral("funcgraph-analysis-bin-record")) : nullptr;
    require(raw && binMenu->findChild<QAction *>(QStringLiteral("funcgraph-analysis-bin-timeline")),
            "right-click did not offer interval actions on an unselected bin");
    const auto actions = binMenu->actions();
    require(std::any_of(actions.cbegin(), actions.cend(), [](const QAction *action) {
        return action->text().contains(QStringLiteral("Longest in analysis range: 310 ns"));
    }), "the bin did not show the metric clipped to the original analysis range");
    binMenu->setActiveAction(raw);
    QTest::keyClick(binMenu, Qt::Key_Return);
    require(opened == std::make_tuple(metric, int64_t{2}, Analysis::Interval{109, 700}, Analysis::Destination::Events) &&
            !shown.eventBin && reads.samples == fullReads && scoped.samples == 0,
            "direct bin navigation rescanned, changed scope or chose a different interval");

    peak->click();
    waitFor([&] { return instances->rowCount() == 2; }, "start bin instances did not load");
    require(shown.eventBin == firstBin && instances->item(0, 0)->data(Qt::UserRole + 1).toLongLong() == 2 &&
            instances->item(1, 0)->data(Qt::UserRole + 1).toLongLong() == 1 &&
            instances->item(0, 2)->text() == QStringLiteral("310 ns") && reads.samples == fullReads && scoped.samples == 2,
            "start bin included overlapping starts or recut the original analysis durations");
    QTest::keyClick(bars, Qt::Key_Return);
    binMenu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    auto *inspect = binMenu ? binMenu->findChild<QAction *>(QStringLiteral("funcgraph-analysis-bin-inspect")) : nullptr;
    const bool cpu = metric == Analysis::Metric::CpuActivity;
    require(binMenu && (cpu ? !inspect : bool(inspect)), "wrong inspect actions for the active metric");
    auto *target = cpu ? binMenu->findChild<QAction *>(QStringLiteral("funcgraph-analysis-bin-timeline")) : inspect;
    require(target, "the selected bin did not expose keyboard navigation");
    binMenu->setActiveAction(target);
    QTest::keyClick(binMenu, Qt::Key_Return);
    require(opened == std::make_tuple(metric, int64_t{2}, Analysis::Interval{109, 700},
                cpu ? Analysis::Destination::Timeline : Analysis::Destination::Inspection) &&
            shown.eventBin == firstBin && reads.samples == fullReads && scoped.samples == 2,
            "keyboard navigation did not use the longest instance on the active bin");
    bins->setCurrentIndex(2);
    waitFor([&] { return instances->rowCount() == 1; }, "second start bin instances did not load");
    require(instances->item(0, 0)->data(Qt::UserRole + 1).toLongLong() == 3 && reads.samples > fullReads && scoped.scans == 2,
            "incomplete bounded scan did not recover the exact instance through the full scan");
    const auto before = reads.samples;
    bins->setCurrentIndex(1);
    require(instances->rowCount() == 2 && reads.samples == before, "revisiting a start bin rescanned instances");
    back->click();
    require(!shown.eventBin, "closing intervals left a stale guide");
    openGroup(running, 1);
    distribution->click();
    waitFor([&] { return status->text().startsWith(QStringLiteral("No starts in this range")); }, "missing empty start distribution explanation");
    require(!bins->isVisible() && !peak->isEnabled() && !peak->isVisible() && !shown.eventBin && instances->rowCount() == 1 &&
            status->text().contains(QStringLiteral("1 already in progress")), "empty chart exposed a peak or hid an interval that started earlier");
}

void verifyComparisonInstanceReading()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    using Order = Analysis::EventOrder;
    const Analysis::Interval baselineRange{0, 3170}, currentRange{10000, 16399};
    static constexpr int64_t rowsPerRange = 960;
    Reads ordered;
    std::array<Reads, 2> binReads;
    Analysis::Ranges guides;
    std::vector<std::optional<Analysis::Interval>> previews;
    std::optional<Analysis::Selection> binScope;
    int64_t openedEvent = -1;
    const auto group = QStringLiteral("sched:sched_switch");
    const auto sample = [group](int64_t row) {
        const auto timestamp = row >= rowsPerRange ? 10000 + (row - rowsPerRange) / 4 * 20 :
            row >= 928 ? 3100 + (row - 928) / 4 * 8 : row / 4 * 10;
        return Analysis::Sample{group, timestamp, timestamp, row};
    };
    Analysis panel(nullptr, [&](Metric metric, Analysis::Scope, std::optional<Analysis::Selection> selection,
                               int, QString &) -> std::optional<Analysis::Query> {
        require(selection.has_value(), "comparison query did not have a captured range");
        const auto range = selection->interval;
        const bool scoped = range != baselineRange && range != currentRange;
        if (metric != Metric::Events) {
            require(scoped, "unexpected top-level comparison metric");
            return {};
        }
        const bool isBaseline = range.first < currentRange.first;
        const auto first = isBaseline ? 0 : rowsPerRange;
        auto *reads = scoped ? &binReads[isBaseline] : nullptr;
        return Analysis::Query{range.first, range.second, QStringLiteral("Comparison fixture"), false,
            [sample, first, reads] {
                if (reads)
                    ++reads->scans;
                return Analysis::Scan{{{rowsPerRange, [sample, first, reads](size_t index) {
                    if (reads)
                        ++reads->samples;
                    return sample(first + index);
                }}}};
            }, -1,
            [sample, first, &ordered](int64_t row, Order order) {
                ++ordered.scans;
                const bool reverse = order == Order::LatestFirst;
                const auto size = reverse ? row - first + 1 : first + rowsPerRange - row;
                return Analysis::Scan{{{size_t(size), [sample, row, reverse, &ordered](size_t index) {
                    ++ordered.samples;
                    return sample(row + (reverse ? -int64_t(index) : int64_t(index)));
                }}}};
            }};
    }, [&](Metric metric, int64_t row, Analysis::Interval interval, Analysis::Destination destination,
           std::optional<Analysis::Selection> scope) {
        require(metric == Metric::Events && interval == Analysis::Interval{1000, 1099} &&
                destination == Analysis::Destination::MatchingEvents, "chart forwarded the wrong comparison bin");
        binScope = scope;
        openedEvent = row;
    }, [&](Analysis::Ranges ranges) { guides = ranges; });
    panel.setDistributionHover([&](auto interval) { previews.push_back(interval); });
    panel.setEventCpus(4, {0, 3, 6});
    panel.resize(580, 480);
    panel.show();
    auto *groups = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *browse = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-browse"));
    auto *baseline = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-baseline"));
    auto *distribution = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-distribution"));
    auto *bins = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-distribution-bin"));
    auto *peak = panel.findChild<QToolButton *>(QStringLiteral("funcgraph-analysis-peak-bin"));
    auto *side = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-instance-side"));
    auto *order = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-instance-order"));
    auto *fit = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-analyze-event-bin"));
    auto *rates = panel.findChild<QCheckBox *>(QStringLiteral("funcgraph-analysis-compare-rates"));
    auto *legend = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-rate-status"));
    auto *bars = panel.findChild<QWidget *>(QStringLiteral("funcgraph-analysis-event-bars"));
    auto *nextPage = panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-next-instances"));
    auto *pageStatus = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-instance-page-status"));
    require(groups && instances && browse && baseline && distribution && bins && peak && order && side && fit && rates && legend && bars && nextPage && pageStatus,
            "missing comparison reading controls");
    panel.analyzeSelection(baselineRange, QStringLiteral("Baseline fixture"), Metric::Events);
    waitFor([&] { return baseline->isEnabled() && groups->rowCount() == 1; }, "baseline did not load");
    baseline->click();
    panel.analyzeSelection(currentRange, QStringLiteral("Current fixture"), Metric::Events);
    waitFor([&] { return baseline->isEnabled() && guides.baseline == baselineRange && guides.current == currentRange; }, "current range did not load");
    groups->selectRow(0);
    browse->click();
    waitFor([&] { return side->isVisible() && instances->rowCount() == 300; }, "comparison instances did not open");
    nextPage->click();
    waitFor([&] { return pageStatus->text() == QStringLiteral("301–600 of 960"); }, "current comparison page did not load");
    instances->selectRow(19);
    const auto currentPageRow = instances->item(19, 0)->data(Qt::UserRole + 1).toLongLong();
    side->setCurrentText(QStringLiteral("Baseline"));
    waitFor([&] { return pageStatus->text() == QStringLiteral("1–300 of 960"); }, "baseline did not start with its own page");
    side->setCurrentText(QStringLiteral("Current"));
    require(pageStatus->text() == QStringLiteral("301–600 of 960") && instances->currentRow() == 19 && currentPageRow == 1279,
            "returning to a comparison side lost its event page or selection");
    distribution->click();
    waitFor([&] { return bins->isVisible() && bins->count() > 11; }, "current distribution did not load");
    bins->setCurrentIndex(bins->findData(10));
    waitFor([&] { return instances->rowCount() == 40; }, "current bin did not load");
    instances->selectRow(18);
    auto *scroll = instances->verticalScrollBar();
    scroll->setValue(9);
    const auto selectedRow = [&] { return instances->item(instances->currentRow(), 0)->data(Qt::UserRole + 1).toLongLong(); };
    const auto currentRow = selectedRow();
    const auto currentScroll = scroll->value();
    const Analysis::Interval currentBin{12000, 12199}, baselineBin{300, 399};
    require(guides.eventBin == currentBin && currentScroll > 0, "current fixture did not expose a bin and scroll position");

    const auto beforeSwitch = ordered.samples;
    side->setCurrentText(QStringLiteral("Baseline"));
    require(bins->isVisible() && bins->currentData().toInt() == -1 && !guides.eventBin,
            "opening the cached baseline inherited the current bin");
    side->setCurrentText(QStringLiteral("Current"));
    QTest::qWait(20);
    require(guides.eventBin == currentBin && fit->isEnabled() && selectedRow() == currentRow && scroll->value() == currentScroll &&
            ordered.samples == beforeSwitch, "switching sides lost the cached current reading position or reread the trace");

    require(rates->isVisible() && !rates->isChecked(), "comparison rates were not available on demand");
    rates->click();
    require(legend->text().contains(QStringLiteral("Events/s · Relative time")) && ordered.samples == beforeSwitch &&
            peak->isVisible() && peak->isEnabled(), "cached comparison reread the trace, lost the active plot or hid the peak");
    rates->click();
    QTest::qWait(20);
    require(!legend->isVisible() && ordered.samples == beforeSwitch, "disabling comparison changed the cached active plot");
    rates->click();
    waitFor([&] { return legend->text().contains(QStringLiteral("Events/s · Relative time")); }, "rate comparison did not finish");
    require(ordered.samples == beforeSwitch && guides.eventBin == currentBin && selectedRow() == currentRow &&
            scroll->value() == currentScroll && side->currentText() == QStringLiteral("Current"),
            "opening the paired plot reread records or moved its instance selection");
    const auto barPoint = [&](bool baselineSide, int bin) {
        const auto metrics = bars->fontMetrics();
        const auto label = std::min(bars->width() / 3, 12 + std::max(metrics.horizontalAdvance(QStringLiteral("Current")),
                                                                   metrics.horizontalAdvance(QStringLiteral("Baseline"))));
        return QPoint(label + (2 * bin + 1) * (bars->width() - label) / 64,
            (baselineSide ? 3 : 1) * bars->height() / 4);
    };
    const auto point = barPoint(false, 10);
    const auto baselinePoint = barPoint(true, 10);
    const auto hoverBar = [&](const QPoint &position) {
        QMouseEvent motion(QEvent::MouseMove, position, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(bars, &motion);
    };
    hoverBar(baselinePoint);
    for (int repeat = 0; repeat < 128; ++repeat)
        hoverBar(baselinePoint + QPoint(repeat % 2, 0));
    require(previews.size() == 1 && previews.back() == Analysis::Interval{1000, 1099} &&
            side->currentText() == QStringLiteral("Current") && selectedRow() == currentRow &&
            guides.eventBin == currentBin && ordered.samples == beforeSwitch,
            "hover did not use the peer bin, coalesce pointer motion or preserve the current side");
    hoverBar(point);
    require(previews.size() == 2 && previews.back() == currentBin, "cross-lane hover did not use the current lane's absolute range");
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(bars, &leave);
    require(previews.size() == 3 && !previews.back() && guides.eventBin == currentBin,
            "leaving the chart cleared the chosen bin or left a hover guide");
    hoverBar(baselinePoint);
    panel.hide();
    require(previews.size() == 5 && !previews.back() && guides.eventBin == currentBin,
            "hiding the analysis left a preview or cleared the durable guide");
    panel.show();
    waitFor([&] { return bars->isVisible(); }, "distribution did not return after showing Analysis");
    QContextMenuEvent binMenuEvent(QContextMenuEvent::Mouse, baselinePoint, bars->mapToGlobal(baselinePoint));
    QApplication::sendEvent(bars, &binMenuEvent);
    auto *binMenu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    auto *matching = binMenu ? binMenu->findChild<QAction *>(QStringLiteral("funcgraph-analysis-bin-matching")) : nullptr;
    require(matching && matching->isEnabled(), "right-clicking a non-active lane did not offer its original events");
    binMenu->setActiveAction(matching);
    QTest::keyClick(binMenu, Qt::Key_Return);
    require(binScope && binScope->interval == Analysis::Interval{1000, 1099} && openedEvent == 400 &&
            side->currentText() == QStringLiteral("Current") && guides.eventBin == currentBin &&
            ordered.samples == beforeSwitch && selectedRow() == currentRow,
            "browsing the Baseline bar selected the wrong side, rescanned or replaced the Current result");
    panel.activateWindow();
    bars->setFocus(Qt::OtherFocusReason);
    waitFor([&] { return bars->hasFocus(); }, "test window did not regain focus after the chart popup");
    QHelpEvent hover(QEvent::ToolTip, point, bars->mapToGlobal(point));
    QApplication::sendEvent(bars, &hover);
    const auto tooltip = QToolTip::text();
    require(tooltip.contains(QStringLiteral("Current: 40 events · 0.000012000 → 0.000012199 s · %1/s").arg(QString::number(2e8, 'g', 5))) &&
            tooltip.contains(QStringLiteral("Baseline: 40 events · 0.000001000 → 0.000001099 s · %1/s").arg(QString::number(4e8, 'g', 5))),
            "paired hover did not align by relative time or normalize using each bin width");
    QToolTip::hideText();
    const auto chart = bars->grab().toImage();
    const bool dark = bars->palette().color(QPalette::Base).lightness() < 128;
    const auto purple = dark ? QColor(203, 169, 255) : QColor(113, 66, 168);
    const auto teal = dark ? QColor(103, 220, 208) : QColor(17, 117, 116);
    const int pixel = int(point.x() * chart.devicePixelRatio());
    const auto top = [&](const QColor &color) {
        for (int row = 0; row < chart.height(); ++row)
            if (chart.pixelColor(pixel, row) == color)
                return row;
        return -1;
    };
    const int split = chart.height() / 2;
    require(top(purple) >= split && top(teal) >= 0 && top(teal) < split &&
            std::abs((chart.height() - top(purple)) - 2 * (split - top(teal))) <= 3,
            "aligned lanes did not draw equal counts in unequal bins on the same rate scale");

    const auto pick = [&](bool baselineSide, int bin) {
        QTest::mouseClick(bars, Qt::LeftButton, Qt::NoModifier, barPoint(baselineSide, bin));
    };
    const auto beforePick = ordered;
    pick(true, 3);
    require(bars->hasFocus(), "a cross-side click took focus off the distribution chart");
    waitFor([&] { return instances->isEnabled() && instances->rowCount() == 40; }, "clicking the baseline lane did not load its bin");
    require(side->currentText() == QStringLiteral("Baseline") && bins->currentData().toInt() == 3 && guides.eventBin == baselineBin &&
            instances->item(0, 0)->data(Qt::UserRole + 1).toLongLong() == 120 && ordered.scans == beforePick.scans + 1 &&
            ordered.samples == beforePick.samples + 40, "cross-side click scanned the whole list or opened the wrong bin");
    order->setCurrentText(QStringLiteral("Latest first"));
    waitFor([&] { return instances->isEnabled() && instances->rowCount() == 40; }, "baseline bin did not load");
    instances->selectRow(23);
    scroll->setValue(13);
    const auto baselineRow = selectedRow();
    const auto baselineScroll = scroll->value();
    require(guides.eventBin == baselineBin && baselineScroll > 0, "baseline fixture did not expose a bin and scroll position");

    const auto warm = ordered;
    pick(false, 10);
    require(guides.eventBin == currentBin && bins->currentData().toInt() == 10 && selectedRow() == currentRow &&
            scroll->value() == currentScroll && order->currentText() == QStringLiteral("Earliest first"), "current reading position was not restored");
    pick(true, 3);
    require(guides.eventBin == baselineBin && bins->currentData().toInt() == 3 && selectedRow() == baselineRow &&
            scroll->value() == baselineScroll && order->currentText() == QStringLiteral("Latest first") && guides.baseline == baselineRange &&
            guides.current == currentRange && ordered.scans == warm.scans && ordered.samples == warm.samples,
            "switching sides lost the baseline reading position, changed the comparison, or rescanned cached bins");

    const auto activeBinPanel = [&]() -> QWidget * {
        for (auto *candidate : panel.findChildren<QWidget *>(QStringLiteral("funcgraph-analysis-event-bin-overview")))
            if (candidate->isVisible())
                return candidate;
        return nullptr;
    };
    struct BinControls { QLabel *title; QPushButton *back, *peer, *events; QLineEdit *filter; QTableWidget *groups; };
    const auto openBin = [&](const QString &label, const QString &text) {
        fit->click();
        auto *page = activeBinPanel();
        require(page, "comparison did not open a bin panel");
        const BinControls controls{page->findChild<QLabel *>(QStringLiteral("funcgraph-analysis-event-bin-title")),
            page->findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-back-to-distribution")),
            page->findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-peer-bin")),
            page->findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-overview-open-3")),
            page->findChild<QLineEdit *>(QStringLiteral("funcgraph-analysis-filter")),
            page->findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"))};
        require(controls.title && controls.back && controls.peer && controls.events && controls.filter && controls.groups &&
                controls.title->text().startsWith(label + QStringLiteral(" · ")), "bin title did not identify the side or controls were missing");
        waitFor([&] { return controls.events->isEnabled(); }, "comparison bin event summary did not complete");
        controls.events->click();
        waitFor([&] { return controls.groups->isEnabled() && controls.groups->rowCount() == 1; }, "comparison bin event groups did not open");
        const auto *cpu = page->findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-event-cpu"));
        require(cpu && cpu->count() == 4 && cpu->currentData().toInt() == -1 && cpu->findData(1) < 0 &&
                cpu->itemData(2).toInt() == 3 && cpu->itemData(3).toInt() == 6,
                "comparison bin did not inherit the sparse recorded CPU list");
        controls.filter->setText(text);
        waitFor([&] { return controls.groups->isEnabled() && controls.groups->rowCount() == 1; }, "comparison bin filter did not settle");
        controls.groups->selectRow(0);
        controls.filter->setFocus();
        return controls;
    };
    const auto baseBinView = openBin(QStringLiteral("Baseline"), QStringLiteral("sched:"));
    require(!baseBinView.peer->isVisible(), "unvisited comparison bin offered an invalid shortcut");
    QTest::mouseClick(baseBinView.back, Qt::LeftButton);
    pick(false, 10);
    const auto currentBinView = openBin(QStringLiteral("Current"), QStringLiteral("sched_switch"));
    require(currentBinView.peer->isVisible() && currentBinView.peer->text() == QStringLiteral("Baseline bin"),
            "current bin did not offer the saved baseline page");
    QTest::mouseClick(currentBinView.peer, Qt::LeftButton);
    require(baseBinView.groups->isVisible() && baseBinView.groups->currentRow() == 0 && baseBinView.filter->hasFocus() &&
            baseBinView.filter->text() == QStringLiteral("sched:") && guides.eventBin == baselineBin &&
            baseBinView.peer->isVisible() && baseBinView.peer->text() == QStringLiteral("Current bin"),
            "peer jump did not restore the baseline's independent filter, selection, focus or time bin");
    QTest::mouseClick(baseBinView.peer, Qt::LeftButton);
    require(currentBinView.groups->isVisible() && currentBinView.groups->currentRow() == 0 && currentBinView.filter->hasFocus() &&
            currentBinView.filter->text() == QStringLiteral("sched_switch") && guides.eventBin == currentBin &&
            guides.baseline == baselineRange && guides.current == currentRange, "peer jump altered the current page or comparison bounds");
    QTest::qWait(20);
    require(binReads[0].scans == 1 && binReads[1].scans == 1 && binReads[0].samples == rowsPerRange && binReads[1].samples == rowsPerRange &&
            ordered.scans == warm.scans && ordered.samples == warm.samples,
            "comparing the two saved bins replayed a summary or instance scan");
    QTest::mouseClick(currentBinView.peer, Qt::LeftButton);
    QTest::mouseClick(baseBinView.back, Qt::LeftButton);
    require(instances->isVisible() && selectedRow() == baselineRow && guides.eventBin == baselineBin,
            "return from peer jump did not restore the active side's distribution");
    distribution->click();
    waitFor([&] { return instances->rowCount() == 300; }, "closing the chart did not restore the full baseline list");
    side->setCurrentText(QStringLiteral("Current"));
    distribution->click();
    require(bins->isVisible() && bins->currentData().toInt() == -1 && !guides.eventBin && instances->rowCount() == 300,
            "explicitly closing the chart left a saved bin on the other side");
    const auto beforePeak = ordered;
    require(rates->isChecked() && peak->isEnabled(), "cached comparison did not offer a peak");
    QTest::mouseClick(peak, Qt::LeftButton);
    waitFor([&] { return instances->rowCount() == 32; }, "comparison peak did not load the shorter baseline bin");
    require(side->currentText() == QStringLiteral("Baseline") && bins->currentData().toInt() == 31 &&
            guides.eventBin == Analysis::Interval{3100, 3170} && guides.baseline == baselineRange && guides.current == currentRange &&
            ordered.scans == beforePeak.scans + 1 && ordered.samples == beforePeak.samples + 32,
            "Peak did not normalize the shorter tail, preserved a stale side, or repeated the distribution scan");
    QTest::mouseClick(peak, Qt::LeftButton);
    require(bins->currentData().toInt() == 31 && ordered.samples == beforePeak.samples + 32,
            "clicking an already selected peak cleared the bin or replayed the scan");
    bars->setFocus(Qt::OtherFocusReason);
    QTest::keyClick(bars, Qt::Key_Up);
    waitFor([&] { return instances->rowCount() == 40; }, "keyboard did not open the closest populated Current bin");
    require(bars->hasFocus() && side->currentText() == QStringLiteral("Current") && bins->currentData().toInt() == 23 &&
            guides.eventBin == Analysis::Interval{14600, 14799} && selectedRow() == 1880,
            "switching lanes did not skip the empty tail or selected the wrong Current record");
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Down);
    waitFor([&] { return instances->rowCount() == 8; }, "keyboard did not open the aligned Baseline bin");
    require(bars->hasFocus() && side->currentText() == QStringLiteral("Baseline") && bins->currentData().toInt() == 23 &&
            guides.eventBin == Analysis::Interval{2300, 2399} && selectedRow() == 927,
            "keyboard lane switching did not retain focus or the other side's Latest first order");
    const auto afterKeys = ordered;
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Up);
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Down);
    require(bars->hasFocus() && selectedRow() == 927 && afterKeys.scans == ordered.scans && afterKeys.samples == ordered.samples,
            "revisiting the same bins by keyboard lost focus or reread records");
    qInfo("PASS comparison instance reading: per-side bin, exact row, order, scroll, cache reuse and cancellation");
    qInfo("PASS rate comparison: aligned lanes, shared scale, relative hover, and bounded cross-side clicks");
    qInfo("PASS comparison chart keyboard: nearest populated bin, exact rows, focus and no reads on cached lane changes");
    qInfo("PASS bin comparison: direct peer navigation, separate reading positions and no repeated scans");
    qInfo("PASS distribution peak: disabled while loading, exact shorter-bin rates, cross-side navigation and no repeated scans");
}

void verifyInterruptedOverviewReorder()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    constexpr Analysis::Interval range{0, 319};
    constexpr std::array<int64_t, 3> starts{21, 27, 120};
    std::array<int64_t, starts.size()> identities{};
    int64_t clockOffset = 0;
    std::function<void()> onWaitScan;
    const auto offset = [&](int stream) -> std::optional<int64_t> { return stream == 0 ? std::optional{clockOffset} : std::nullopt; };
    const auto anchor = [&](int64_t row) -> const kshark_entry * {
        return row >= 0 && size_t(row) < identities.size() ? reinterpret_cast<const kshark_entry *>(&identities[row]) : nullptr;
    };
    const auto originalRow = [&](const kshark_entry *entry) -> int64_t {
        for (size_t row = 0; row < identities.size(); ++row)
            if (entry == anchor(row))
                return row;
        return -1;
    };
    Analysis panel(nullptr, [&](Metric mode, Analysis::Scope scope, std::optional<Analysis::Selection> captured,
                               int, QString &) -> std::optional<Analysis::Query> {
        const auto bounds = scope == Analysis::Scope::Selection ? captured->interval : range;
        if (mode == Metric::CpuActivity)
            return {};
        return Analysis::Query{bounds.first, bounds.second, QStringLiteral("Reorder fixture"), false, [&, mode, bounds] {
            if (mode == Metric::Waits && bounds == range && onWaitScan)
                QTimer::singleShot(0, &panel, std::exchange(onWaitScan, {}));
            return Analysis::Scan{{{starts.size(), [&, mode, shift = clockOffset](size_t index) {
                const auto ts = starts[index] + shift;
                return Analysis::Sample{mode == Metric::Events ? QStringLiteral("ftrace:funcgraph_entry") : QStringLiteral("root"),
                    ts, ts + (mode == Metric::Events ? 0 : 1), int64_t(index)};
            }}}};
        }};
    }, [](auto, auto, auto, auto, auto) {}, [](auto) {});
    panel.setEventCpus(0, {0});
    panel.resize(900, 600);
    panel.show();
    const auto button = [](QWidget &root, const QString &name) {
        return root.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-") + name);
    };
    auto *openCalls = button(panel, QStringLiteral("overview-open-0"));
    auto *openEvents = button(panel, QStringLiteral("overview-open-3"));
    auto *browse = button(panel, QStringLiteral("browse"));
    auto *distribution = button(panel, QStringLiteral("distribution"));
    auto *analyzeBin = button(panel, QStringLiteral("analyze-event-bin"));
    auto *bins = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-distribution-bin"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    require(openCalls && openEvents && browse && distribution && analyzeBin && bins && instances, "missing interrupted reorder controls");
    panel.analyzeViewport(Metric::Overview);
    waitFor([&] { return openEvents->isEnabled(); }, "the original overview did not finish");
    openCalls->click();
    waitFor([&] { return browse->isEnabled(); }, "the original overview did not open call groups");
    browse->click();
    distribution->click();
    waitFor([&] { return bins->count() == 3; }, "the original overview did not fill both bins");
    bins->setCurrentIndex(1);
    waitFor([&] { return instances->isEnabled() && instances->rowCount() == 2; }, "the first bin did not show both calls");
    instances->selectRow(1);
    const auto selected = instances->item(1, 0)->data(Qt::UserRole + 1);
    const auto bin = bins->currentData();
    analyzeBin->click();
    auto *binPanel = panel.findChild<QWidget *>(QStringLiteral("funcgraph-analysis-event-bin-overview"));
    require(binPanel && binPanel->isVisible(), "the original bin overview did not open");
    auto *binEvents = button(*binPanel, QStringLiteral("overview-open-3"));
    auto *returnToDistribution = button(*binPanel, QStringLiteral("back-to-distribution"));
    auto *binFilter = binPanel->findChild<QLineEdit *>(QStringLiteral("funcgraph-analysis-filter"));
    require(binEvents && returnToDistribution && binFilter, "missing interrupted bin controls");
    waitFor([&] { return binEvents->isEnabled(); }, "the first bin did not scan events");
    binEvents->click();
    waitFor([&] { return binFilter->isVisible() && binFilter->isEnabled(); }, "the first bin's groups did not finish");
    binFilter->setText(QStringLiteral("funcgraph_entry"));

    const auto calibrate = [&](int64_t nextOffset) {
        require(panel.prepareReorder(offset, anchor), "the overview did not capture its reading state");
        clockOffset = nextOffset;
        panel.restoreReorder(offset, originalRow);
    };
    bool interrupted = false;
    onWaitScan = [&] {
        require(openCalls->isEnabled() && !openEvents->isEnabled() && !binPanel->isVisible(),
                "the test did not interrupt between the call scan and overview publication");
        interrupted = true;
        calibrate(0);
    };
    calibrate(11);
    waitFor([&] { return interrupted && binPanel->isVisible() && binFilter->isVisible() && binFilter->isEnabled(); },
            "undoing an offset during an unpublished recount lost the original bin page");
    require(binFilter->text() == QStringLiteral("funcgraph_entry"), "an interrupted recount lost the bin filter");
    returnToDistribution->click();
    waitFor([&] { return instances->isVisible() && instances->isEnabled(); }, "could not return to the restored distribution");
    require(bins->currentData() == bin && instances->currentRow() == 1 && instances->item(1, 0)->data(Qt::UserRole + 1) == selected,
            "an interrupted recount lost the original bucket or selected call");
    qInfo("PASS interrupted overview reorder: restored the original bin, filter and exact call after undoing an unpublished calibration");
}

void verifyOverviewGroupPositionAfterReorder()
{
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    constexpr Analysis::Interval range{50, 500};
    constexpr size_t groupCount = 4500, missingGroup = 300, selectedGroup = 465;
    constexpr int64_t selectedRow = selectedGroup;
    int64_t clockOffset = 0, locatedRow = -1;
    const auto name = [](size_t index) { return QStringLiteral("function %1").arg(index, 4, 10, QLatin1Char('0')); };
    const auto *selectedEntry = reinterpret_cast<const kshark_entry *>(&clockOffset);
    Analysis panel(nullptr, [&](Metric mode, Analysis::Scope scope, std::optional<Analysis::Selection> captured,
                               int, QString &) -> std::optional<Analysis::Query> {
        const auto bounds = scope == Analysis::Scope::Selection ? captured->interval : range;
        if (mode != Metric::Calls && mode != Metric::Events)
            return {};
        return Analysis::Query{bounds.first, bounds.second, QStringLiteral("Large overview fixture"), false, [&, mode] {
            const auto count = mode == Metric::Calls ? groupCount : size_t{1};
            return Analysis::Scan{{{count, [&, mode, shift = clockOffset](size_t index) {
                const int64_t ts = (index == missingGroup ? 60 : index == 42 ? 100 : index == 43 ? 120 : index == selectedGroup ? 140 : 200) + shift;
                return Analysis::Sample{mode == Metric::Calls ? name(index) : QStringLiteral("ftrace:funcgraph_entry"),
                    ts, ts + (mode == Metric::Calls ? 10 : 0), int64_t(index)};
            }}}};
        }};
    }, [&](auto, int64_t row, auto, auto, auto) { locatedRow = row; }, [](auto) {});
    panel.setEventCpus(0, {0});
    panel.resize(900, 600);
    panel.show();
    const auto button = [&](const QString &name) { return panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-") + name); };
    auto *openCalls = button(QStringLiteral("overview-open-0"));
    auto *openEvents = button(QStringLiteral("overview-open-3"));
    auto *browse = button(QStringLiteral("browse"));
    auto *next = button(QStringLiteral("next-groups"));
    auto *previous = button(QStringLiteral("previous-groups"));
    auto *back = button(QStringLiteral("back-to-groups"));
    auto *table = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *instances = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-instances"));
    auto *locate = panel.findChild<QToolButton *>(QStringLiteral("funcgraph-analysis-instance-locate"));
    auto *page = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-group-page-status"));
    require(openCalls && openEvents && browse && next && previous && back && table && instances && locate && page, "missing overview paging controls");
    const auto atPage = [&](const QString &label) { return table->isVisible() && table->isEnabled() && page->text() == label; };
    const auto originalInstance = [&] {
        return instances->isVisible() && instances->isEnabled() && locate->isEnabled() && instances->rowCount() == 1 &&
            instances->currentRow() == 0 && instances->item(0, 0)->data(Qt::UserRole + 1).toLongLong() == selectedRow;
    };
    panel.analyzeViewport(Metric::Overview);
    waitFor([&] { return openEvents->isEnabled(); }, "the large overview did not finish");
    openCalls->click();
    waitFor([&] { return atPage(QStringLiteral("1–300 of 4500")); }, "the oversized call summary did not open its first group page");
    next->click();
    waitFor([&] { return atPage(QStringLiteral("301–600 of 4500")); }, "the original second call page did not open");
    require(table->item(0, 0)->text() == name(missingGroup) && table->item(165, 0)->text() == name(selectedGroup),
            "the original group order did not put the selected call on the expected page");
    table->selectRow(165);
    browse->click();
    waitFor([&] { return instances->isVisible() && locate->isEnabled(); }, "could not open the original call instance");
    instances->selectRow(0);
    require(originalInstance(), "the original call did not have its exact instance selected");

    const auto offset = [&](int stream) -> std::optional<int64_t> { return stream == 0 ? std::optional{clockOffset} : std::nullopt; };
    const auto recalibrate = [&](int64_t shift) {
        require(panel.prepareReorder(offset, [=](int64_t row) { return row == selectedRow ? selectedEntry : nullptr; }),
                "the paged overview did not capture its reading state");
        clockOffset = shift;
        panel.restoreReorder(offset, [=](const kshark_entry *entry) { return entry == selectedEntry ? selectedRow : -1; });
    };
    recalibrate(-40);
    waitFor(originalInstance, "the group page lost its selected instance after the original page boundary disappeared");
    locate->click();
    require(locatedRow == selectedRow, "the restored call linked to the wrong original record");
    back->click();
    require(atPage(QStringLiteral("301–600 of 4499")) && table->currentRow() == 164 && table->item(0, 0)->text() == name(missingGroup + 1),
            "the selected group did not return to its new page and correct rank");
    previous->click();
    waitFor([&] { return atPage(QStringLiteral("1–300 of 4499")); }, "the rebuilt page did not link back to its predecessor");
    next->click();
    waitFor([&] { return atPage(QStringLiteral("301–600 of 4499")); }, "could not revisit the rebuilt page");
    require(table->item(0, 0)->text() == name(missingGroup + 1), "revisiting the rebuilt page skipped a group");

    table->selectRow(164);
    browse->click();
    waitFor([&] { return instances->isVisible() && locate->isEnabled(); }, "could not reopen the selected call before shifting the page boundary");
    instances->selectRow(0);
    recalibrate(-60);
    waitFor(originalInstance, "the group page lost its selected instance after an earlier group disappeared");
    back->click();
    require(atPage(QStringLiteral("301–600 of 4498")) && table->currentRow() == 163 && table->item(0, 0)->text() == name(missingGroup + 2),
            "the surviving page boundary did not align to the new ranking");

    table->selectRow(0);
    table->scrollToTop();
    recalibrate(-80);
    waitFor([&] { return atPage(QStringLiteral("1–300 of 4497")); }, "selection did not follow its group to the previous page");
    require(table->currentRow() == 299 && table->item(299, 0)->text() == name(missingGroup + 2) &&
            table->viewport()->rect().intersects(table->visualItemRect(table->item(299, 0))),
            "a group that moved across pages was not selected and visible");

    next->click();
    waitFor([&] { return atPage(QStringLiteral("301–600 of 4497")); }, "could not return to the second page after the selection moved");
    table->selectRow(162);
    require(table->item(162, 0)->text() == name(selectedGroup), "the test did not reselect the original group");
    browse->click();
    waitFor([&] { return instances->isVisible() && locate->isEnabled(); }, "could not reopen the group that will leave the range");
    instances->selectRow(0);
    recalibrate(-100);
    waitFor([&] { return atPage(QStringLiteral("301–600 of 4496")); }, "a missing selection did not fall back to its surviving page");
    require(!instances->isVisible() && table->item(0, 0)->text() == name(missingGroup + 3),
            "the missing selection reopened a different group's instances or changed pages");
    qInfo("PASS oversized overview reorder: exact instance, fixed page boundaries, cross-page selection and missing-group fallback");

    next->click();
    require(!table->isEnabled(), "the test did not interrupt a pending group page turn");
    recalibrate(-80);
    recalibrate(-100);
    waitFor([&] { return atPage(QStringLiteral("601–900 of 4496")); }, "consecutive calibrations lost a pending next-page request");
    require(table->currentRow() == 0 && table->item(0, 0)->text() == name(604),
            "an interrupted next-page request skipped a group or restored the old selection");

    previous->click();
    require(!table->isEnabled(), "the test did not interrupt a pending previous-page turn");
    recalibrate(-80);
    waitFor([&] { return atPage(QStringLiteral("301–600 of 4497")); }, "calibration lost the pending previous-page request");
    require(table->currentRow() == 0 && table->item(299, 0)->text() == name(602),
            "an interrupted previous-page request skipped a group or restored the old selection");
    qInfo("PASS overview paging during calibration: pending next/previous page and continuous result ranks");
}

}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    using Analysis = fg::RangeAnalysis;
    using Metric = Analysis::Metric;
    constexpr size_t cpuRows = 320, largeGroups = 4500;
    std::array<Reads, 4> reads;
    bool large = false;
    int64_t selected = -1;
    Analysis panel(nullptr, [&](Metric mode, Analysis::Scope scope, std::optional<Analysis::Selection> selection, int, QString &) {
        require(mode != Metric::Overview, "overview was passed to a single-metric query");
        const Analysis::Interval range{0, 10000};
        require(scope != Analysis::Scope::Selection || (selection && selection->interval == range), "metric changed captured range");
        return std::optional<Analysis::Query>{{range.first, range.second, QStringLiteral("Fixture query"), false, [&, mode] {
            auto &counters = reads[size_t(mode)];
            ++counters.scans;
            const auto size = mode == Metric::CpuActivity ? cpuRows : mode == Metric::Calls && large ? largeGroups : size_t(2);
            const auto sample = [&, mode, size](size_t index) {
                auto &probe = reads[size_t(mode)];
                require(index == probe.samples % size, "scan repeated or skipped a sample");
                ++probe.samples;
                if (mode == Metric::CpuActivity)
                    QThread::msleep(1);
                const auto name = mode == Metric::Calls && large ? QStringLiteral("call %1").arg(index, 4, 10, QLatin1Char('0')) :
                    mode == Metric::CpuActivity ? QStringLiteral("CPU 2 · Task") : mode != Metric::Events ? QStringLiteral("Group") :
                    index == 0 ? QStringLiteral("sched:sched_switch") : QStringLiteral("ftrace:funcgraph_entry");
                const auto ts = int64_t(index * 2);
                const auto category = mode == Metric::CpuActivity ? Analysis::Category{2} : mode == Metric::Events ?
                    Analysis::Category{name.section(QLatin1Char(':'), 0, 0)} : Analysis::Category{};
                return Analysis::Sample{name, ts, ts + (mode == Metric::Events ? 0 : mode == Metric::Calls && large ? 100 : 1), int64_t(index), 2, 7,
                    category};
            };
            Analysis::Scan scan;
            for (size_t offset = 0; offset < size; offset += 4)
                scan.sources.push_back({std::min(size_t(4), size - offset), [sample, offset](size_t index) { return sample(offset + index); }});
            return scan;
        }}};
    }, [&](Metric, int64_t row, Analysis::Interval, Analysis::Destination destination, std::optional<Analysis::Selection>) {
        require(destination == Analysis::Destination::Timeline, "default locate did not focus the timeline");
        selected = row;
    }, [](Analysis::Ranges) {});
    panel.resize(580, 400);
    panel.show();
    const auto button = [&](const QString &name) { return panel.findChild<QPushButton *>(QStringLiteral("funcgraph-analysis-") + name); };
    auto *run = button(QStringLiteral("run"));
    auto *locate = panel.findChild<QToolButton *>(QStringLiteral("funcgraph-analysis-locate"));
    auto *openCalls = button(QStringLiteral("overview-open-0"));
    auto *openCpu = button(QStringLiteral("overview-open-2"));
    auto *openEvents = button(QStringLiteral("overview-open-3"));
    auto *back = button(QStringLiteral("overview-back"));
    auto *status = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-status"));
    auto *table = panel.findChild<QTableWidget *>(QStringLiteral("funcgraph-analysis-results"));
    auto *metric = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-metric"));
    auto *filter = panel.findChild<QLineEdit *>(QStringLiteral("funcgraph-analysis-filter"));
    auto *category = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-category"));
    const auto done = [run] { return run->text() == QStringLiteral("Analyze"); };
    const auto switchTo = [&](Metric mode) { metric->setCurrentIndex(metric->findData(int(mode))); };

    panel.analyzeViewport(Metric::Overview);
    auto &cpu = reads[size_t(Metric::CpuActivity)];
    auto *cpuProgress = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-overview-result-2"));
    require(cpuProgress, "missing CPU overview status");
    waitFor([&] { return cpuProgress->text().startsWith(QStringLiteral("Scanning… ")) && cpuProgress->text().endsWith(QLatin1Char('%')); },
            "long overview did not report progress");
    require(cpu.samples > 0 && cpu.samples < cpuRows && openCalls->isEnabled() && !openCpu->isEnabled(),
            "long overview did not keep completed groups available before the scan finished");
    openCalls->click();
    const auto before = cpu.samples;
    waitFor(done, "opening cached calls did not finish");
    const auto *metrics = static_cast<QStandardItemModel *>(metric->model());
    require(!metrics->item(metric->findData(int(Metric::CpuActivity)))->isEnabled(), "unfinished metric was offered in the group picker");
    switchTo(Metric::Waits);
    waitFor(done, "could not switch directly to finished waits");
    require(metric->currentData().toInt() == int(Metric::Waits), "direct switch did not open the wait metric");
    QTest::qWait(20);
    require(cpu.samples == before && cpu.scans == 1 && reads[size_t(Metric::Calls)].scans == 1,
            "drill-down did not pause the scan or replayed a completed metric");
    back->click();
    waitFor(done, "returning from the groups did not resume the summary");
    require(cpu.scans == 1 && cpu.samples == cpuRows && openCpu->isEnabled(), "CPU scan did not resume its original cursor exactly once");
    require(!cpuProgress->text().startsWith(QStringLiteral("Scanning…")), "finished overview still shows scan progress");
    openCpu->click();
    waitFor(done, "cached CPU groups did not finish");
    require(cpu.scans == 1 && cpu.samples == cpuRows && table->item(0, 1)->data(Qt::UserRole).toULongLong() == cpuRows &&
            category->findText(QStringLiteral("CPU 2")) > 0, "cached groups lost count or category metadata or re-read the trace");
    locate->click();
    require(selected == 0, "cached group lost the original event");
    filter->setText(QStringLiteral("Task"));
    category->setCurrentText(QStringLiteral("CPU 2"));
    switchTo(Metric::Events);
    waitFor(done, "could not switch directly to completed event types");
    require(filter->text().isEmpty() && category->currentText() == QStringLiteral("All subsystems") && table->rowCount() == 2,
            "CPU group filter leaked into event groups");
    filter->setText(QStringLiteral("entry"));
    category->setCurrentText(QStringLiteral("ftrace"));
    waitFor([&] { return table->isEnabled() && table->rowCount() == 1; }, "event settings did not take effect");
    switchTo(Metric::CpuActivity);
    waitFor(done, "could not return directly to cached CPU groups");
    require(filter->text() == QStringLiteral("Task") && category->currentText() == QStringLiteral("CPU 2") && table->rowCount() == 1 &&
            cpu.scans == 1 && cpu.samples == cpuRows, "revisiting CPU groups lost its filter or rescanned");
    back->click();
    openEvents->click();
    waitFor(done, "could not reopen event groups from overview");
    require(filter->text() == QStringLiteral("entry") && category->currentText() == QStringLiteral("ftrace") && table->rowCount() == 1 &&
            table->item(0, 0)->text() == QStringLiteral("ftrace:funcgraph_entry") && reads[size_t(Metric::Events)].scans == 1,
            "reopening event groups lost its saved view or rescanned");
    qInfo("PASS progressive overview: exact pause and resume, no replay of cached groups");
    qInfo("PASS direct metric navigation: ready metrics only, independent text and category filters, return without scan");

    large = true;
    reads = {};
    panel.analyzeViewport(Metric::Overview);
    waitFor(done, "large overview did not finish");
    openCalls->click();
    require(status->text().startsWith(QStringLiteral("Analyzing")), "oversized metric was retained past the cache limit");
    waitFor(done, "opening non-cached results did not finish");
    require(reads[size_t(Metric::Calls)].scans == 2 && table->rowCount() == 300, "oversized metric did not fall back to full detail scan");
    require(filter->text().isEmpty(), "filters from the previous snapshot leaked into the new one");
    filter->setText(QStringLiteral("call 4"));
    auto *duration = panel.findChild<QComboBox *>(QStringLiteral("funcgraph-analysis-group-duration"));
    duration->setCurrentIndex(duration->findData(100));
    auto *next = button(QStringLiteral("next-groups"));
    auto *previous = button(QStringLiteral("previous-groups"));
    auto *page = panel.findChild<QLabel *>(QStringLiteral("funcgraph-analysis-group-page-status"));
    waitFor([&] { return table->isEnabled() && page->text() == QStringLiteral("1–300 of 500"); }, "oversized metric lost groups beyond the first page");
    auto *header = table->horizontalHeader();
    QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(20, header->height() / 2));
    waitFor([&] { return table->isEnabled() && header->sortIndicatorSection() == 0; }, "could not sort the large metric by name");
    next->click();
    waitFor([&] { return table->isEnabled() && table->rowCount() == 200 && page->text() == QStringLiteral("301–500 of 500"); },
            "could not reach the last page of filtered groups");
    require(previous->isEnabled() && !next->isEnabled() && reads[size_t(Metric::Calls)].scans == 2,
            "paging filtered groups rescanned the trace or enabled invalid navigation");
    table->selectRow(180);
    table->scrollToItem(table->item(180, 0), QAbstractItemView::PositionAtTop);
    const auto rowName = table->item(180, 0)->text();
    const auto scroll = table->verticalScrollBar()->value();
    require(scroll > 0 && rowName == QStringLiteral("call 4480"), "fixture did not move away from the first group");
    switchTo(Metric::Events);
    waitFor(done, "cached event groups did not finish");
    require(!duration->isVisible(), "duration filter was shown for instantaneous trace events");
    switchTo(Metric::Calls);
    waitFor(done, "reopening non-cached calls did not finish");
    require(filter->text() == QStringLiteral("call 4") && duration->currentData().toInt() == 100 && duration->isVisible() &&
            table->rowCount() == 200 && table->currentRow() == 180 &&
            page->text() == QStringLiteral("301–500 of 500") && table->item(180, 0)->text() == rowName && table->verticalScrollBar()->value() == scroll &&
            header->sortIndicatorSection() == 0 && header->sortIndicatorOrder() == Qt::AscendingOrder,
            "reopening a metric did not restore its sort, filter, selected group and scroll position");
    locate->click();
    require(selected == 4480, "oversized metric lost exact drill-down");
    back->click();
    openEvents->click();
    waitFor(done, "cached event groups did not finish");
    require(reads[size_t(Metric::Events)].scans == 1, "oversized metric consumed the cache budget for smaller metrics");
    qInfo("PASS bounded overview groups: full oversized fallback, cache preserved for smaller metrics");
    qInfo("PASS metric revisit: retained page, sort, selected group and scroll position after a full reread");
    panel.clearTask(QStringLiteral("Ready"));
    cpu = {};
    panel.analyzeViewport(Metric::CpuActivity);
    waitFor([&] { return status->text().endsWith(QLatin1Char('%')); }, "long single-metric scan did not report progress");
    require(cpu.samples > 0 && cpu.samples < cpuRows && !done(), "single-metric progress outlived the scan");
    run->click();
    const auto cancelledAt = cpu.samples;
    QTest::qWait(25);
    require(done() && status->text() == QStringLiteral("Analysis cancelled.") && cpu.samples == cancelledAt,
            "cancelling left stale progress or kept scanning");
    qInfo("PASS scan progress: long summary and single-metric scans, pause and resume, cancel without stale updates");
    verifyAnalysisVisibility();
    verifyComparisonGroupPages();
    verifyComparisonUnitRefresh();
    verifyGroupPageWindows();
    verifyGroupColumnWidths();
    verifyAnalysisRowActions();
    verifyLongestGroupFilter();
    verifyAnalysisSummaryReflow();
    verifyEventEntryFocus();
    verifyEventCpuRefresh();
    verifyTaskQueryReuse();
    verifyTaskQueryReadingPosition();
    verifyCompactCallGroups();
    verifyOrderedEventInstances();
    verifyPendingOrderedEventPages();
    verifyPendingPageAfterRangeChange(Metric::Events);
    verifyPendingPageAfterRangeChange(Metric::Calls);
    verifyBoundedEventDistributions();
    verifySparseOrderedEventDrilldown();
    for (const auto metric : {Metric::Calls, Metric::Waits, Metric::CpuActivity}) {
        verifyIntervalStartDistribution(metric);
        verifyIntervalInstancePages(metric);
    }
    qInfo("PASS interval start distributions: Calls, Waits and CPU activity, clipped ranges, exact bin boundaries and cached revisit");
    qInfo("PASS interval instance pages: Calls, Waits and CPU activity, clipped ranks, eviction, cached revisit and bin scope");
    verifyComparisonInstanceReading();
    verifyInterruptedOverviewReorder();
    verifyOverviewGroupPositionAfterReorder();
}
