#pragma once

#include <algorithm>
#include <iterator>
#include <utility>

namespace fg {

template<typename Iterator, typename Columns>
std::pair<Iterator, Iterator> disjointInlineVisibleFrames(Iterator first, Iterator last, int left, int right, Columns columns)
{
    last = std::partition_point(first, last, [&](const auto &frame) { return columns(frame).first < right; });
    first = std::partition_point(first, last, [&](const auto &frame) { return columns(frame).second <= left; });
    return {first, last};
}

template<typename Iterator, typename Columns>
Iterator endOfInlineThinPixel(Iterator next, Iterator last, int pixel, Columns columns)
{
    if (next == last)
        return next;
    const auto [left, right] = columns(*next);
    if (left != pixel || right - left != 1)
        return next;
    using Distance = typename std::iterator_traits<Iterator>::difference_type;
    const Distance remaining = last - next;
    Distance step = 1;
    const auto belongs = [&](const auto &frame) { return columns(frame).first == pixel; };
    while (step < remaining && belongs(next[step]))
        step += std::min(step, remaining - step);
    auto after = std::partition_point(next + step / 2 + 1, next + step, belongs);
    const auto [tailLeft, tailRight] = columns(*std::prev(after));
    return tailRight - tailLeft > 1 ? std::prev(after) : after;
}

template<typename Iterator, typename Columns>
std::pair<Iterator, Iterator> disjointInlinePixelHits(Iterator first, Iterator last, int pixel, Columns columns)
{
    const auto [begin, end] = disjointInlineVisibleFrames(first, last, pixel, pixel + 1, columns);
    if (begin != end) {
        const auto top = std::prev(end);
        const auto [left, right] = columns(*top);
        if (right - left > 1)
            return {top, end};
    }
    return {begin, end};
}

}
