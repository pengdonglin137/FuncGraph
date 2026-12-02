#pragma once

#include <QString>

#include <cstdint>

namespace fg {

inline QString traceSeconds(int64_t nanoseconds)
{
    const auto magnitude = nanoseconds < 0 ? uint64_t(-(nanoseconds + 1)) + 1 : uint64_t(nanoseconds);
    constexpr uint64_t nsPerSecond = 1000000000;
    return QStringLiteral("%1%2.%3").arg(nanoseconds < 0 ? QStringLiteral("−") : QString())
        .arg(magnitude / nsPerSecond).arg(magnitude % nsPerSecond, 9, 10, QLatin1Char('0'));
}

}
