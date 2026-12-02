#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

#include "libkshark-model.h"

namespace {
void checkTraceReader(const char *path)
{
    using Context = std::unique_ptr<kshark_context, decltype(&kshark_free)>;
    Context context(kshark_context_alloc(), kshark_free);
    const int streamId = context ? kshark_open(context.get(), path) : -1;
    if (streamId < 0)
        std::abort();
    auto *stream = kshark_get_data_stream(context.get(), streamId);
    context->filter_mask = KS_TEXT_VIEW_FILTER_MASK | KS_GRAPH_VIEW_FILTER_MASK | KS_EVENT_VIEW_FILTER_MASK;
    const auto read = [&] {
        kshark_entry **rows = nullptr;
        const auto count = kshark_load_entries(context.get(), streamId, &rows);
        if (count <= 0)
            std::abort();
        std::vector<kshark_entry> entries;
        entries.reserve(count);
        for (ssize_t row = 0; row < count; ++row) {
            entries.push_back(*rows[row]);
            if (!kshark_hash_id_find(stream->tasks, rows[row]->pid))
                std::abort();
            std::free(rows[row]);
        }
        std::free(rows);
        return entries;
    };
    const auto original = read();
    const auto first = original.front();
    if (std::none_of(original.begin(), original.end(), [&](const auto &entry) { return entry.pid != first.pid; }))
        std::abort();
    const auto verify = [&](const std::vector<kshark_entry> &entries, bool hasCallback) {
        if (entries.size() != original.size())
            std::abort();
        for (size_t row = 0; row < entries.size(); ++row) {
            auto expected = original[row];
            const auto &actual = entries[row];
            if (hasCallback && expected.event_id == first.event_id)
                expected.visible &= ~KS_PLUGIN_UNTOUCHED_MASK;
            kshark_apply_filters(context.get(), stream, &expected);
            if (actual.visible != expected.visible || actual.ts != expected.ts || actual.pid != expected.pid ||
                actual.cpu != expected.cpu || actual.offset != expected.offset || actual.event_id != expected.event_id ||
                actual.stream_id != expected.stream_id) {
                std::fprintf(stderr, "trace read changed entry identity or visibility at row %zu\n", row);
                std::abort();
            }
        }
    };
    kshark_filter_add_id(context.get(), streamId, KS_HIDE_TASK_FILTER, first.pid);
    verify(read(), false);
    kshark_filter_clear(context.get(), streamId, KS_HIDE_TASK_FILTER);

    const auto hideEvent = [](kshark_data_stream *source, void *, kshark_entry *entry) {
        kshark_hash_id_add(source->hide_event_filter, entry->event_id);
    };
    if (kshark_register_event_handler(stream, first.event_id, hideEvent) < 0)
        std::abort();
    const auto processed = read();
    if (!kshark_hash_id_find(stream->hide_event_filter, first.event_id))
        std::abort();
    verify(processed, true);
    std::puts("PASS trace reader: task catalog, existing ID filter and filter changed by a callback during read");
}

void checkContainerOrder(const std::vector<int64_t> &timestamps, bool stable = true)
{
    std::vector<kshark_entry> entries(timestamps.size());
    std::vector<kshark_data_field_int64 *> expected;
    using Data = std::unique_ptr<kshark_data_container, decltype(&kshark_free_data_container)>;
    Data data(kshark_init_data_container(), kshark_free_data_container);
    if (!data)
        std::abort();
    for (size_t index = 0; index < timestamps.size(); ++index) {
        entries[index].ts = timestamps[index];
        if (kshark_data_container_append(data.get(), &entries[index], index) < 0)
            std::abort();
        expected.push_back(data->data[index]);
    }
    std::stable_sort(expected.begin(), expected.end(), [](const auto *left, const auto *right) {
        return left->entry->ts < right->entry->ts;
    });
    kshark_data_container_sort(data.get());
    if (!data->sorted || data->size != ssize_t(timestamps.size()) || data->capacity < data->size)
        std::abort();
    std::vector<bool> seen(timestamps.size());
    for (size_t index = 0; index < expected.size(); ++index) {
        const auto *actual = data->data[index];
        if (actual->field < 0 || static_cast<size_t>(actual->field) >= entries.size() || seen[actual->field] ||
            actual->entry != &entries[actual->field] || actual->entry->ts != expected[index]->entry->ts ||
            (stable && actual != expected[index])) {
            std::fprintf(stderr, "plugin data sort changed an event, timestamp or stable order at index %zu\n", index);
            std::exit(1);
        }
        seen[actual->field] = true;
    }
}

void checkContainerSort()
{
    checkContainerOrder({});
    checkContainerOrder({14});
    checkContainerOrder({-90, -80, 10, 10, 20});
    for (const int runs : {2, 3, 32, 63, 64, 65}) {
        std::vector<int64_t> grouped;
        for (int run = 0; run < runs; ++run) {
            for (int index = 0; index < 4096 - run; ++index)
                grouped.push_back(-3000 + (index + run % 4) / 2);
        }
        checkContainerOrder(grouped, runs <= 64);
    }
    checkContainerOrder({1, 0, 0, -1, -3, -4, -7, -15, -22});
}

void checkBins(kshark_trace_histo &model)
{
    std::vector<ssize_t> first(model.n_bins + 2, KS_EMPTY_BIN);
    std::vector<size_t> count(first.size());
    size_t visible = 0;
    for (size_t row = 0; row < model.data_size; ++row) {
        const auto ts = model.data[row]->ts;
        int bin;
        if (ts < model.min) {
            bin = model.n_bins + 1;
        } else if (ts > model.max) {
            bin = model.n_bins;
        } else {
            const auto span = model.max - model.min;
            bin = ts == model.max ? model.n_bins - 1 : int(__int128(ts - model.min) * model.n_bins / span);
            if (ksmodel_get_bin(&model, model.data[row]) != bin) {
                std::fprintf(stderr, "row %zu did not map to its histogram bin %d\n", row, bin);
                std::exit(1);
            }
            ++visible;
        }
        if (first[bin] == KS_EMPTY_BIN)
            first[bin] = row;
        ++count[bin];
    }
    for (size_t bin = 0; bin < first.size(); ++bin) {
        if (model.map[bin] != first[bin] || model.bin_count[bin] != count[bin]) {
            std::fprintf(stderr, "bin %zu: expected first row %zd and %zu rows, got %zd and %zu\n",
                         bin, first[bin], count[bin], model.map[bin], model.bin_count[bin]);
            std::exit(1);
        }
    }
    if (static_cast<size_t>(model.tot_count) != visible) {
        std::fprintf(stderr, "expected %zu visible events, got %d\n", visible, model.tot_count);
        std::exit(1);
    }
}
void checkTrace(const std::vector<int64_t> &timestamps)
{
    std::vector<kshark_entry> entries(timestamps.size());
    std::vector<kshark_entry *> rows;
    rows.reserve(entries.size());
    for (size_t row = 0; row < entries.size(); ++row) {
        entries[row].ts = timestamps[row];
        rows.push_back(&entries[row]);
    }

    kshark_trace_histo model;
    ksmodel_init(&model);
    const auto checkWindow = [&](int bins, int64_t start, int64_t width) {
        ksmodel_set_bining(&model, bins, start, start + width);
        ksmodel_fill(&model, rows.data(), rows.size());
        checkBins(model);
    };
    const auto checkShift = [&](int bins, int64_t expectedStart) {
        if (bins > 0)
            ksmodel_shift_forward(&model, bins);
        else
            ksmodel_shift_backward(&model, -bins);
        if (model.min != expectedStart) {
            std::fprintf(stderr, "unexpected window start after shifting by %d bins\n", bins);
            std::exit(1);
        }
        checkBins(model);
    };
    checkWindow(10, 0, 100);
    if (timestamps.back() > 100) {
        checkShift(1, 10);
        checkShift(-1, 0);
        checkShift(9, 90);
        checkShift(-9, 0);
        checkShift(10, 100);
        checkShift(0, 100);
        checkShift(-10, 0);
    }
    checkWindow(1, 0, 10);
    checkWindow(10, -40, 100);
    checkWindow(10, -200, 100);
    checkWindow(10, 810, 100);
    checkWindow(10, 1100, 100);
    checkWindow(3, 100, 3);
    if (timestamps.back() > 110) {
        checkWindow(13, 100, 7);
        checkShift(4, 103);
        checkShift(-4, 100);
        checkWindow(13, 100, 1);
        ksmodel_zoom_out(&model, .05, 4);
        if (model.max - model.min != 2)
            std::abort();
        checkBins(model);
        ksmodel_zoom_in(&model, .05, 4);
        if (model.max - model.min != 1)
            std::abort();
        checkBins(model);
        ksmodel_jump_to(&model, 110);
        checkBins(model);
    }
#ifdef KS_HAS_EXACT_TIME_BINNING
    const auto checkExact = [&](int bins, int64_t first, int64_t last) {
        ksmodel_set_exact_binning(&model, bins, first, last);
        ksmodel_fill(&model, rows.data(), rows.size());
        if (model.min != first || model.max != last || model.n_bins != bins ||
            ksmodel_bin_ts(&model, bins) != last)
            std::abort();
        checkBins(model);
    };
    checkExact(7, 100, 123);
    checkExact(11, 100, 123);
    checkExact(7, 100, 123);
    for (const auto endpoint : {int64_t(100), int64_t(123)}) {
        ksmodel_jump_to(&model, endpoint);
        if (model.min != 100 || model.max != 123)
            std::abort();
        checkBins(model);
    }
    if (timestamps.back() > 192) {
        checkShift(2, 107);
        checkShift(-2, 100);
        const auto anchor = ksmodel_bin_ts(&model, 4);
        ksmodel_zoom_in(&model, .25, 4);
        if (model.max - model.min != 18 || ksmodel_bin_ts(&model, 4) != anchor)
            std::abort();
        checkBins(model);
        ksmodel_zoom_out(&model, .25, 4);
        if (model.max - model.min != 22 || ksmodel_bin_ts(&model, 4) != anchor)
            std::abort();
        checkBins(model);
        ksmodel_jump_to(&model, 180);
        if (model.min != 169 || model.max != 191)
            std::abort();
        checkBins(model);
    }
    checkExact(13, 100, 101);
    checkExact(127, -INT64_MAX / 2, INT64_MAX / 2);
#endif
    for (const int bins : {1, 7, 2048}) {
        checkWindow(bins, timestamps.front(), timestamps.back() - timestamps.front());
        if (!ksmodel_has_full_range(&model) || ksmodel_can_zoom_out(&model, .25, -1) ||
            ksmodel_can_shift(&model, true) || ksmodel_can_shift(&model, false))
            std::abort();
        const auto first = model.min, last = model.max;
        ksmodel_zoom_out(&model, .25, -1);
        ksmodel_shift_backward(&model, 1);
        ksmodel_shift_forward(&model, 1);
        if (model.min != first || model.max != last)
            std::abort();
        checkBins(model);
    }
    ksmodel_clear(&model);
}
}

int main(int argc, char *argv[])
{
    if (argc > 1)
        checkTraceReader(argv[1]);
    checkContainerSort();
    std::puts("PASS plugin event sorting: empty, ordered, tied, uneven, CPU-grouped and fallback inputs");
    std::vector<int64_t> timestamps{0, 0, 4, 10, 10, 11, 17};
    timestamps.insert(timestamps.end(), 5000, 20);
    const std::vector<int64_t> tail{57, 60, 60, 63, 69, 70, 100, 100, 102, 104, 107, 110, 111, 180, 182, 1000};
    timestamps.insert(timestamps.end(), tail.cbegin(), tail.cend());
    checkTrace(timestamps);
    std::vector<int64_t> uneven;
    for (const auto ts : {-200, -40, 100, 103, 119, 123, 810, 1100, 10000000}) {
        uneven.insert(uneven.end(), 65537, ts);
        uneven.push_back(ts + 1);
    }
    checkTrace(uneven);
    checkTrace({0});
    checkTrace({42, 42, 44, 45, 50});
    std::puts("PASS timeline bins: exact first and last edges, dense timestamp ties, empty windows and panning");
}
