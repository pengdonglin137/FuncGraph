#include <cstdio>
#include <cstdlib>
#include <vector>

#include "libkshark-model.h"

namespace {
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
            bin = ts == model.max ? model.n_bins - 1 : int((ts - model.min) / model.bin_size);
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
    ksmodel_clear(&model);
}
}

int main()
{
    std::vector<int64_t> timestamps{0, 0, 4, 10, 10, 11, 17};
    timestamps.insert(timestamps.end(), 5000, 20);
    const std::vector<int64_t> tail{57, 60, 60, 63, 69, 70, 100, 100, 102, 104, 107, 110, 111, 180, 182, 1000};
    timestamps.insert(timestamps.end(), tail.cbegin(), tail.cend());
    checkTrace(timestamps);
    checkTrace({0});
    std::puts("PASS timeline bins: exact first and last edges, tied events, empty windows and panning");
}
