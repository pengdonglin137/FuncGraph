#pragma once

#include <cstdint>
#include <optional>
#include <utility>

class KsMainWindow;

struct TimelineReportScope {
    using Range = std::pair<int64_t, int64_t>;
    int stream, pid;
    Range view;
    std::optional<Range> markers;
};

void analyzeTimeline(KsMainWindow *window, const TimelineReportScope &scope);
