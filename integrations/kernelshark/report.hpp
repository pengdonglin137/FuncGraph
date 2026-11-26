#pragma once

#include <cstdint>
#include <optional>
#include <utility>

#include <QString>

class KsMainWindow;

struct TimelineReportScope {
    using Range = std::pair<int64_t, int64_t>;
    struct Entry { int cpu; int64_t offset; };
    int stream, pid;
    Range view;
    std::optional<Range> markers;
    std::optional<Entry> call;
    QString color;
    int cpu;
    int depth;
};

void analyzeTimeline(KsMainWindow *window, const TimelineReportScope &scope);
