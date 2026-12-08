#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include <QVector>
#include <QWidget>

class QAction;
struct kshark_entry;

namespace fg {

class RangeAnalysis : public QWidget {
public:
    enum class Metric { Calls, Waits, CpuActivity, Events, Overview };
    enum class Scope { Viewport, Markers, Task, Selection };
    enum class Destination { Timeline, Inspection, Events, FilteredEvents, MatchingEvents, FindFunction };
    enum class EventOrder { EarliestFirst, LatestFirst };
    static constexpr int FollowTimelineCpu = -2;
    enum class WaitPhase { Blocked, Preempted, Runnable, Woken };
    using Category = std::variant<std::monostate, int, WaitPhase, QString>;
    using Interval = std::pair<int64_t, int64_t>;
    struct EventRowRange { int64_t first, last; };
    struct TaskScope {
        int stream, pid, cpu, depth;
    };
    struct Selection {
        Interval interval;
        std::optional<int> cpu;
        std::optional<int> clockStream = {};
        std::optional<TaskScope> taskScope = {};
    };
    struct Ranges {
        std::optional<Interval> baseline, current;
        std::optional<Interval> eventBin;
    };
    struct EventSource {
        int stream;
        QVector<int> cpus;
        QString label, tooltip;
    };

    struct Sample {
        QString group;
        int64_t start = 0, end = 0, row = -1;
        int cpu = -1, pid = -1;
        Category category = {};
    };
    struct Series {
        size_t size;
        std::function<Sample(size_t)> sample;
        std::function<bool()> finished = {};
    };
    struct Coverage {
        QString description;
        bool partial = false;
    };
    struct Scan {
        std::vector<Series> sources;
        std::function<Coverage()> coverage = {};
    };
    struct Query {
        int64_t start, end;
        QString description;
        bool partial;
        std::function<Scan()> makeScan;
        int comparisonCpu = -1;
        std::function<Scan(int64_t, EventOrder)> makeOrderedEventScanFrom = {};
        std::function<Scan(Interval, const Category &)> makeStartScan = {};
        std::optional<TaskScope> taskScope = {};
        std::optional<int> clockStream = {};
        bool wholeTask = false;
        bool resumeCpu = false;
        std::function<Scan(int64_t, EventOrder, const std::vector<EventRowRange> &)> makeOrderedEventScanInRows = {};
    };
    using Prepare = std::function<std::optional<Query>(Metric, Scope, std::optional<Selection>, int, QString &)>;
    using Locate = std::function<void(Metric, int64_t, Interval, Destination, std::optional<Selection>)>;
    using RangesChanged = std::function<void(Ranges)>;
    using DistributionHover = std::function<void(std::optional<Interval>)>;
    using ZoomInterval = std::function<void(Interval)>;
    using BrowseInterval = std::function<void(Interval, std::optional<int>)>;
    using ClockOffset = std::function<std::optional<int64_t>(int)>;
    using EventAnchor = std::function<const kshark_entry *(int64_t)>;
    using EventRow = std::function<int64_t(const kshark_entry *)>;
    using CanOpenCallTree = std::function<bool(const TaskScope &)>;
    using OpenCallTree = std::function<void(Interval, std::optional<int>, QWidget *)>;

    RangeAnalysis(QWidget *parent, Prepare prepare, Locate locate, RangesChanged rangesChanged, ZoomInterval zoomInterval = {},
                  BrowseInterval browseInterval = {});
    ~RangeAnalysis() override;
    QAction *localBackAction() const;
    void setDistributionHover(DistributionHover hover);
    void setCallTreeNavigation(CanOpenCallTree available, OpenCallTree open);
    void clearTask(const QString &message);
    void setEventsOnly(bool enabled);
    bool prepareReorder(const ClockOffset &offset, const EventAnchor &anchor);
    void restoreReorder(const ClockOffset &offset, const EventRow &row);
    void setEventSources(const std::vector<EventSource> &sources, int selected, std::function<void(int)> select);
    void setEventCpus(int stream, const QVector<int> &cpus);
    void setActivityCpus(int stream, std::vector<int> cpus);
    void analyzeViewport(std::optional<Metric> preferredMetric = {});
    void analyzeEventCpu(int cpu, Scope scope);
    void analyzeSelection(Interval interval, const QString &label, std::optional<Metric> preferredMetric = {},
                          std::optional<int> cpu = {}, std::optional<int> clockStream = {});

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    enum class PanelKind { Workspace, EventBin };
    RangeAnalysis(QWidget *parent, Prepare prepare, Locate locate, RangesChanged rangesChanged, ZoomInterval zoomInterval,
                  BrowseInterval browseInterval, PanelKind kind);
    struct State;
    std::unique_ptr<State> state;
};

} // namespace fg
