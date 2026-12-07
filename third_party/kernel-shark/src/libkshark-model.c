// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov (VMware) <y.karadz@gmail.com>
 */

/**
 *  @file    libkshark-model.c
 *  @brief   Time series visualization model for tracing data.
 */

// C
#include <stdlib.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>

// KernelShark
#include "libkshark-model.h"

/** The index of the Upper Overflow bin. */
#define UOB(histo) (histo->n_bins)

/** The index of the Lower Overflow bin. */
#define LOB(histo) (histo->n_bins + 1)

/** For all bins. */
# define ALLB(histo) LOB(histo)

/**
 * @brief Initialize the Visualization model.
 *
 * @param histo: Input location for the model descriptor.
 */
void ksmodel_init(struct kshark_trace_histo *histo)
{
	/*
	 * Initialize an empty histo. The histo will have no bins and will
	 * contain no data.
	 */
	memset(histo, 0, sizeof(*histo));
	histo->data_end = INT64_MIN;
}

/**
 * @brief Clear (reset) the Visualization model.
 *
 * @param histo: Input location for the model descriptor.
 */
void ksmodel_clear(struct kshark_trace_histo *histo)
{
	/* Reset the histo. It will have no bins and will contain no data. */
	free(histo->map);
	free(histo->bin_count);
	ksmodel_init(histo);
}

static void ksmodel_reset_bins(struct kshark_trace_histo *histo,
			       size_t first, size_t last)
{
	/*
	 * Reset the content of the bins.
	 * Be careful here! Resetting the entire array of signed integers with
	 * memset() will work only for values of "0" and "-1". Hence
	 * KS_EMPTY_BIN is expected to be "-1".
	 */
	memset(&histo->map[first], KS_EMPTY_BIN,
	       (last - first + 1) * sizeof(histo->map[0]));

	memset(&histo->bin_count[first], 0,
	       (last - first + 1) * sizeof(histo->bin_count[0]));
}

static bool ksmodel_histo_alloc(struct kshark_trace_histo *histo, size_t n)
{
	free(histo->bin_count);
	free(histo->map);

	/* Create bins. Two overflow bins are added. */
	histo->map = calloc(n + 2, sizeof(*histo->map));
	histo->bin_count = calloc(n + 2, sizeof(*histo->bin_count));

	if (!histo->map || !histo->bin_count) {
		ksmodel_clear(histo);
		fprintf(stderr, "Failed to allocate memory for a histo.\n");
		return false;
	}

	histo->n_bins = n;

	return true;
}

enum ksmodel_binning {
	KS_BINNING_ROUND,
	KS_BINNING_IN_RANGE,
	KS_BINNING_EXACT,
};

static void ksmodel_binning_geometry(struct kshark_trace_histo *histo,
				      int64_t min, int64_t max,
				      enum ksmodel_binning mode)
{
	const int64_t bins = histo->n_bins;
	int64_t corrected_range, delta_range, range = max - min;
	struct kshark_entry *last;

	if (range <= 0) {
		range = 1;
		max = min + 1;
	}

	if (range < bins) {
		histo->min = min;
		histo->max = max;
		histo->bin_size = 1;
	} else if (mode == KS_BINNING_EXACT || range % bins == 0) {
		/*
		 * With exact bounds the bins may have different integer widths.
		 */
		histo->min = min;
		histo->max = max;
		histo->bin_size = range / bins;
	} else {
		/*
		 * The range needs adjustment. The new range will be slightly
		 * bigger, compared to the requested one.
		 */
		histo->bin_size = range / bins + 1;
		corrected_range = histo->bin_size * bins;
		delta_range = corrected_range - range;
		histo->min = min - delta_range / 2;
		histo->max = histo->min + corrected_range;

		if (mode != KS_BINNING_IN_RANGE)
			return;

		/*
		 * Make sure that the new range doesn't go outside of the time
		 * interval of the dataset.
		 */
		last = histo->data[histo->data_size - 1];
		if (histo->min < histo->data[0]->ts) {
			histo->min = histo->data[0]->ts;
			histo->max = histo->min + corrected_range;
		} else if (histo->max > last->ts) {
			histo->max = last->ts;
			histo->min = histo->max - corrected_range;
		}
	}
}

static void ksmodel_prepare_binning(struct kshark_trace_histo *histo,
				    size_t n, int64_t min, int64_t max,
				    enum ksmodel_binning mode)
{
	if (n <= 0) {
		histo->n_bins = histo->bin_size = 0;
		histo->min = min;
		histo->max = max;
		free(histo->bin_count);
		free(histo->map);
		return;
	}
	if (n != histo->n_bins && !ksmodel_histo_alloc(histo, n))
		return;
	ksmodel_reset_bins(histo, 0, ALLB(histo));
	ksmodel_binning_geometry(histo, min, max, mode);
}

static bool ksmodel_same_geometry(const struct kshark_trace_histo *first,
				  const struct kshark_trace_histo *second)
{
	return first->min == second->min && first->max == second->max &&
	       first->bin_size == second->bin_size;
}

bool ksmodel_has_full_range(const struct kshark_trace_histo *histo)
{
	if (!histo->data_size || !histo->n_bins)
		return false;
	struct kshark_trace_histo full = *histo;
	ksmodel_binning_geometry(&full, histo->data[0]->ts,
				 ksmodel_data_end(histo),
				 ksmodel_has_extended_end(histo) ? KS_BINNING_EXACT : KS_BINNING_ROUND);
	return ksmodel_same_geometry(histo, &full);
}

void ksmodel_set_full_binning(struct kshark_trace_histo *histo,
			      size_t bins, int64_t first, int64_t last_row)
{
	const bool extended = histo->data_end > last_row;
	ksmodel_prepare_binning(histo, bins, first, extended ? histo->data_end : last_row,
				extended ? KS_BINNING_EXACT : KS_BINNING_ROUND);
}

/**
 * @brief Prepare the bining of the Visualization model.
 *
 * @param histo: Input location for the model descriptor.
 * @param n: Number of bins.
 * @param min: Lower edge of the time-window to be visualized.
 * @param max: Upper edge of the time-window to be visualized.
 */
void ksmodel_set_bining(struct kshark_trace_histo *histo,
			size_t n, int64_t min, int64_t max)
{
	ksmodel_prepare_binning(histo, n, min, max, KS_BINNING_ROUND);
}

/** Prepare bins without widening a non-divisible time window. */
void ksmodel_set_exact_binning(struct kshark_trace_histo *histo,
			      size_t bins, int64_t min, int64_t max)
{
	ksmodel_prepare_binning(histo, bins, min, max, KS_BINNING_EXACT);
}

static size_t ksmodel_find_next_bin_row(int64_t time,
					struct kshark_entry **data,
					size_t lower, size_t size)
{
	const size_t last = size - 1;
	size_t upper, step = 1, mid;

	if (lower == size || data[lower]->ts >= time)
		return lower;
	if (data[last]->ts < time)
		return size;

	while (true) {
		upper = lower + (step < last - lower ? step : last - lower);
		if (data[upper]->ts >= time)
			break;
		lower = upper;
		step = step <= (last - lower) / 4 ? step * 4 : last - lower;
	}

	BSEARCH(upper, lower, data[mid]->ts < time);
	return upper;
}

static size_t ksmodel_set_bin_edge(struct kshark_trace_histo *histo,
				  int bin, size_t last_row)
{
	const int64_t start = ksmodel_bin_ts(histo, bin);
	const size_t row = ksmodel_find_next_bin_row(start, histo->data, last_row,
						    histo->data_size);

	histo->map[bin] = KS_EMPTY_BIN;
	if (row < histo->data_size &&
	    (bin == histo->n_bins - 1 ? histo->data[row]->ts <= histo->max
				     : histo->data[row]->ts < ksmodel_bin_ts(histo, bin + 1)))
		histo->map[bin] = row;
	return row;
}

static size_t ksmodel_set_lower_edge(struct kshark_trace_histo *histo)
{
	const size_t first = ksmodel_set_bin_edge(histo, 0, 0);
	histo->map[LOB(histo)] = first ? 0 : KS_EMPTY_BIN;
	histo->bin_count[LOB(histo)] = first;
	return first;
}

static size_t ksmodel_previous_bin_row(struct kshark_trace_histo *histo, int bin)
{
	while (bin > 0) {
		const ssize_t row = histo->map[--bin];
		if (row != KS_EMPTY_BIN)
			return row;
	}
	return histo->bin_count[LOB(histo)];
}

static void ksmodel_set_bin_counts(struct kshark_trace_histo *histo)
{
	size_t end = histo->max == INT64_MAX ? histo->data_size :
		ksmodel_find_next_bin_row(histo->max + 1, histo->data,
					 ksmodel_previous_bin_row(histo, histo->n_bins),
					 histo->data_size);
	int bin;

	histo->map[UOB(histo)] = end == histo->data_size ? KS_EMPTY_BIN : (ssize_t) end;
	histo->bin_count[UOB(histo)] = histo->data_size - end;
	histo->tot_count = end - histo->bin_count[LOB(histo)];
	for (bin = histo->n_bins - 1; bin >= 0; --bin) {
		const ssize_t first = histo->map[bin];
		if (first == KS_EMPTY_BIN) {
			histo->bin_count[bin] = 0;
		} else {
			assert((size_t) first < end);
			histo->bin_count[bin] = end - first;
			end = first;
		}
	}
}

/**
 * @brief Provide the Visualization model with data. Calculate the current
 *	  state of the model.
 *
 * @param histo: Input location for the model descriptor.
 * @param data: Input location for the trace data.
 * @param n: Number of bins.
 */
void ksmodel_fill(struct kshark_trace_histo *histo,
		  struct kshark_entry **data, size_t n)
{
	size_t last_row;
	int bin;

	histo->data_size = n;
	histo->data = data;

	if (histo->n_bins == 0 ||
	    histo->bin_size == 0 ||
	    histo->data_size == 0) {
		/*
		 * Something is wrong with this histo.
		 * Most likely the binning is not set.
		 */
		ksmodel_clear(histo);
		fprintf(stderr,
			"Unable to fill the model with data.\n");
		fprintf(stderr,
			"Try to set the bining of the model first.\n");

		return;
	}

	/* Set the Lower Overflow bin */
	last_row = ksmodel_set_lower_edge(histo);

	/*
	 * Loop over the dataset and set the beginning of all individual bins.
	 */
	for (bin = 1; bin < histo->n_bins; ++bin)
		last_row = ksmodel_set_bin_edge(histo, bin, last_row);

	/* Calculate the number of entries in each bin. */
	ksmodel_set_bin_counts(histo);
}

/**
 * @brief Get the total number of entries in a given bin.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 *
 * @returns The number of entries in this bin.
 */
size_t ksmodel_bin_count(struct kshark_trace_histo *histo, int bin)
{
	if (bin >= 0 && bin < histo->n_bins)
		return histo->bin_count[bin];

	if (bin == UPPER_OVERFLOW_BIN)
		return histo->bin_count[UOB(histo)];

	if (bin == LOWER_OVERFLOW_BIN)
		return histo->bin_count[LOB(histo)];

	return 0;
}

static void ksmodel_shift_variable(struct kshark_trace_histo *histo,
				   size_t bins, bool forward)
{
	const __int128 offset = ksmodel_scaled_bin_offset(histo->max - histo->min,
							histo->n_bins, bins);
	const bool extended = ksmodel_has_extended_end(histo);
	const int64_t first = extended ? histo->data[0]->ts : INT64_MIN;
	const int64_t last = extended ? histo->data_end : INT64_MAX;
	const __int128 limit = forward ? (__int128) last - histo->max : (__int128) histo->min - first;
	const __int128 shift = limit < 0 ? 0 : offset < limit ? offset : limit;
	histo->min += forward ? shift : -shift;
	histo->max += forward ? shift : -shift;
	ksmodel_fill(histo, histo->data, histo->data_size);
}

/**
 * @brief Shift the time-window of the model forward. Recalculate the current
 *	  state of the model.
 *
 * @param histo: Input location for the model descriptor.
 * @param n: Number of bins to shift.
 */
void ksmodel_shift_forward(struct kshark_trace_histo *histo, size_t n)
{
	size_t last_row;
	int bin;

	if (!n || !ksmodel_can_shift(histo, true))
		return;

	if (ksmodel_has_variable_bins(histo) || (ksmodel_has_extended_end(histo) &&
	    (__int128) histo->max + (__int128) n * histo->bin_size > histo->data_end)) {
		ksmodel_shift_variable(histo, n, true);
		return;
	}

	histo->min += n * histo->bin_size;
	histo->max += n * histo->bin_size;
	if (n >= (size_t) histo->n_bins) {
		ksmodel_fill(histo, histo->data, histo->data_size);
		return;
	}

	const int interior_overlap = histo->n_bins - n - 1;
	memmove(&histo->map[0], &histo->map[n],
		sizeof(histo->map[0]) * interior_overlap);
	ksmodel_set_lower_edge(histo);
	bin = interior_overlap ? interior_overlap : 1;
	last_row = ksmodel_previous_bin_row(histo, bin);
	for (; bin < histo->n_bins; ++bin)
		last_row = ksmodel_set_bin_edge(histo, bin, last_row);
	ksmodel_set_bin_counts(histo);
}

/**
 * @brief Shift the time-window of the model backward. Recalculate the current
 *	  state of the model.
 *
 * @param histo: Input location for the model descriptor.
 * @param n: Number of bins to shift.
 */
void ksmodel_shift_backward(struct kshark_trace_histo *histo, size_t n)
{
	size_t last_row;
	int bin;

	if (!n || !ksmodel_can_shift(histo, false))
		return;

	if (ksmodel_has_variable_bins(histo) || (ksmodel_has_extended_end(histo) &&
	    (__int128) histo->min - (__int128) n * histo->bin_size < histo->data[0]->ts)) {
		ksmodel_shift_variable(histo, n, false);
		return;
	}

	histo->min -= n * histo->bin_size;
	histo->max -= n * histo->bin_size;
	if (n >= (size_t) histo->n_bins) {
		ksmodel_fill(histo, histo->data, histo->data_size);
		return;
	}

	const int interior_overlap = histo->n_bins - n - 1;
	memmove(&histo->map[n], &histo->map[0],
		sizeof(histo->map[0]) * interior_overlap);
	last_row = ksmodel_set_lower_edge(histo);
	for (bin = 1; bin < (int) n; ++bin)
		last_row = ksmodel_set_bin_edge(histo, bin, last_row);
	bin = histo->n_bins - 1;
	ksmodel_set_bin_edge(histo, bin, ksmodel_previous_bin_row(histo, bin));
	ksmodel_set_bin_counts(histo);
}

/**
 * @brief Move the time-window of the model to a given location. Recalculate
 *	  the current state of the model.
 *
 * @param histo: Input location for the model descriptor.
 * @param ts: position in time to be visualized.
 */
void ksmodel_jump_to(struct kshark_trace_histo *histo, int64_t ts)
{
	const int64_t span = histo->max - histo->min;
	int64_t min, max, range_min;

	if (!histo->data_size || !histo->n_bins ||
	    (ts >= histo->min && ts <= histo->max))
		return;

	/*
	 * Calculate the new range without changing the size and the number
	 * of bins.
	 */
	min = ts - span / 2;

	/* Make sure that the range does not go outside of the dataset. */
	if (min < histo->data[0]->ts) {
		min = histo->data[0]->ts;
	} else {
		range_min = ksmodel_data_end(histo) - span;

		if (min > range_min)
			min = range_min;
	}

	max = min + span;

	/* Use the new range to recalculate all bins from scratch. */
	ksmodel_set_exact_binning(histo, histo->n_bins, min, max);
	ksmodel_fill(histo, histo->data, histo->data_size);
}

static int64_t ksmodel_zoom_start(const struct kshark_trace_histo *histo,
				  int64_t span, int mark)
{
	const int64_t bins = histo->n_bins;
	const int64_t first = histo->data[0]->ts;
	const int64_t last = ksmodel_data_end(histo);
	const int64_t offset = ksmodel_scaled_bin_offset(span, bins, mark);
	int64_t min = ksmodel_bin_ts(histo, mark) - offset;
	if (min > last - span)
		min = last - span;
	if (min < first)
		min = first;

	return min;
}

void ksmodel_zoom_to_span(struct kshark_trace_histo *histo,
			  int64_t span, int mark)
{
	const int64_t min = ksmodel_zoom_start(histo, span, mark);
	ksmodel_set_exact_binning(histo, histo->n_bins, min, min + span);
	ksmodel_fill(histo, histo->data, histo->data_size);
}

static bool ksmodel_zoom_out_geometry(const struct kshark_trace_histo *histo,
				      struct kshark_trace_histo *next,
				      double ratio, int mark)
{
	int64_t range, min, max, delta_min;
	double delta_tot;

	if (!histo->data_size || !histo->n_bins || !(ratio > 0.))
		return false;
	const int64_t first = histo->data[0]->ts;
	const int64_t last = ksmodel_data_end(histo);
	if (histo->min <= first && histo->max >= last)
		return false;

	/*
	 * If the marker is not set, assume that the focal point of the zoom
	 * is the center of the range.
	 */
	if (mark < 0)
		mark = histo->n_bins / 2;
	else if (mark >= (int)histo->n_bins)
		mark = histo->n_bins - 1;

	range = histo->max - histo->min;
	*next = *histo;
	if (ksmodel_magnified(histo)) {
		const int64_t limit = last - first < histo->n_bins ? last - first : histo->n_bins;
		const int64_t step = range * ratio >= limit ? limit : (int64_t)(range * ratio);
		const int64_t expanded = range + (step > 0 ? step : 1);
		const int64_t span = expanded < limit ? expanded : limit;
		const int64_t start = ksmodel_zoom_start(histo, span, mark);
		ksmodel_binning_geometry(next, start, start + span, KS_BINNING_EXACT);
		return !ksmodel_same_geometry(histo, next);
	}

	/*
	 * Now calculate the new range of the histo. Use the bin of the marker
	 * as a focal point for the zoomout. With this the maker will stay
	 * inside the same bin in the new histo.
	 *
	 * First we set delta_tot to increase by the percentage requested (r).
	 * Then we make delta_min equal to a percentage of delta_tot based on
	 * where the position of the mark is. After this we add / subtract the
	 * original min by the delta_min and subtract / add the max by
	 * delta_tot - delta_min.
	 */
	delta_tot = range * ratio;

	if (mark == (int)histo->n_bins - 1)
		delta_min = delta_tot;
	else
		delta_min = delta_tot * mark / histo->n_bins;

	const __int128 proposed_min = (__int128) histo->min - delta_min;
	const __int128 proposed_max = (__int128) histo->max + (int64_t) delta_tot - delta_min;


	/* Make sure the new range doesn't go outside of the dataset. */
	min = proposed_min < first ? first : (int64_t) proposed_min;
	max = proposed_max > last ? last : (int64_t) proposed_max;

	/*
	 * Use the new range to recalculate all bins from scratch. Enforce
	 * "In Range" adjustment of the range of the model, in order to avoid
	 * slowly drifting outside of the data-set in the case when the very
	 * first or the very last entry is used as a focal point.
	 */
	ksmodel_binning_geometry(next, min, max,
		ksmodel_has_variable_bins(histo) || ksmodel_has_extended_end(histo) ? KS_BINNING_EXACT : KS_BINNING_IN_RANGE);
	return !ksmodel_same_geometry(histo, next);
}

bool ksmodel_can_zoom_out(const struct kshark_trace_histo *histo, double ratio, int mark)
{
	struct kshark_trace_histo next;
	return ksmodel_zoom_out_geometry(histo, &next, ratio, mark);
}

void ksmodel_zoom_out(struct kshark_trace_histo *histo, double ratio, int mark)
{
	struct kshark_trace_histo next;
	if (!ksmodel_zoom_out_geometry(histo, &next, ratio, mark))
		return;
	*histo = next;
	ksmodel_fill(histo, histo->data, histo->data_size);
}

/**
 * @brief Shrink the time-window of the model. Recalculate the current state
 *	  of the model.
 *
 * @param histo: Input location for the model descriptor.
 * @param r: Scale factor of the zoom-in.
 * @param mark: Focus point of the zoom-in.
 */
void ksmodel_zoom_in(struct kshark_trace_histo *histo,
		     double r, int mark)
{
	int64_t step, span;

	if (!histo->data_size || !ksmodel_can_zoom_in(histo) || !(r > 0.))
		return;

	if (mark < 0)
		mark = histo->n_bins / 2;
	else if (mark >= (int)histo->n_bins)
		mark = histo->n_bins - 1;

	const bool per_bin = histo->bin_size > 1 && !ksmodel_has_variable_bins(histo);
	const int64_t units = per_bin ? histo->bin_size : histo->max - histo->min;
	step = r >= 1. ? units - 1 : (int64_t)(r * units);
	span = units - (step > 0 ? step : 1);
	if (per_bin)
		span *= histo->n_bins;
	ksmodel_zoom_to_span(histo, span, mark);
}

/**
 * @brief Get the index of the first entry in a given bin.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 *
 * @returns Index of the first entry in this bin. If the bin is empty the
 *	    function returns negative error identifier (KS_EMPTY_BIN).
 */
ssize_t ksmodel_first_index_at_bin(struct kshark_trace_histo *histo, int bin)
{
	if (bin >= 0 && bin < (int) histo->n_bins)
		return histo->map[bin];

	if (bin == UPPER_OVERFLOW_BIN)
		return histo->map[UOB(histo)];

	if (bin == LOWER_OVERFLOW_BIN)
		return histo->map[LOB(histo)];

	return KS_EMPTY_BIN;
}

/**
 * @brief Get the index of the last entry in a given bin.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 *
 * @returns Index of the last entry in this bin. If the bin is empty the
 *	    function returns negative error identifier (KS_EMPTY_BIN).
 */
ssize_t ksmodel_last_index_at_bin(struct kshark_trace_histo *histo, int bin)
{
	ssize_t index = ksmodel_first_index_at_bin(histo, bin);
	size_t count = ksmodel_bin_count(histo, bin);

	if (index >= 0 && count)
		index += count - 1;

	return index;
}

static bool ksmodel_is_visible(struct kshark_entry *e)
{
	if ((e->visible & KS_GRAPH_VIEW_FILTER_MASK) &&
	    (e->visible & KS_EVENT_VIEW_FILTER_MASK))
		return true;

	return false;
}

static const struct kshark_entry *
ksmodel_search_bin(struct kshark_trace_histo *histo, int bin, bool forward,
		   bool vis_only, uint8_t vis_mask, matching_condition_func func,
		   int sd, int *values, struct kshark_entry_collection *col,
		   ssize_t *index)
{
	size_t count = ksmodel_bin_count(histo, bin);
	struct kshark_entry_request req;
	const struct kshark_entry *entry;

	if (index)
		*index = KS_EMPTY_BIN;
	if (!count)
		return NULL;

	req = (struct kshark_entry_request) {
		.first = ksmodel_first_index_at_bin(histo, bin) + (forward ? 0 : count - 1),
		.n = count,
		.cond = func,
		.sd = sd,
		.values = values,
		.vis_only = vis_only,
		.vis_mask = vis_mask,
	};
	if (col && col->size) {
		entry = forward ? kshark_get_collection_entry_front(&req, histo->data, col, index) :
				  kshark_get_collection_entry_back(&req, histo->data, col, index);
		kshark_free_entry_request(req.next);
	} else {
		entry = forward ? kshark_get_entry_front(&req, histo->data, index) :
				  kshark_get_entry_back(&req, histo->data, index);
	}
	return entry;
}

/**
 * @brief Get the index of the first entry from a given Cpu in a given bin.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param sd: Data stream identifier.
 * @param cpu: Cpu Id.
 *
 * @returns Index of the first entry from a given Cpu in this bin.
 */
ssize_t ksmodel_first_index_at_cpu(struct kshark_trace_histo *histo,
				   int bin, int sd, int cpu)
{
	size_t i, n, first, not_found = KS_EMPTY_BIN;

	n = ksmodel_bin_count(histo, bin);
	if (!n)
		return not_found;

	first = ksmodel_first_index_at_bin(histo, bin);

	for (i = first; i < first + n; ++i) {
		if (histo->data[i]->cpu == cpu &&
		    histo->data[i]->stream_id == sd) {
			if (ksmodel_is_visible(histo->data[i]))
				return i;
			else
				not_found = KS_FILTERED_BIN;
		}
	}

	return not_found;
}

/**
 * @brief Get the index of the first entry from a given Task in a given bin.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param sd: Data stream identifier.
 * @param pid: Process Id of a task.
 *
 * @returns Index of the first entry from a given Task in this bin.
 */
ssize_t ksmodel_first_index_at_pid(struct kshark_trace_histo *histo,
				   int bin, int sd, int pid)
{
	size_t i, n, first, not_found = KS_EMPTY_BIN;

	n = ksmodel_bin_count(histo, bin);
	if (!n)
		return not_found;

	first = ksmodel_first_index_at_bin(histo, bin);

	for (i = first; i < first + n; ++i) {
		if (histo->data[i]->pid == pid &&
		    histo->data[i]->stream_id == sd) {
			if (ksmodel_is_visible(histo->data[i]))
				return i;
			else
				not_found = KS_FILTERED_BIN;
		}
	}

	return not_found;
}

/**
 * @brief In a given bin, start from the front end of the bin and go towards
 *	  the back end, searching for an entry satisfying the Matching
 *	  condition defined by a Matching condition function.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param vis_only: If true, a visible entry is requested.
 * @param func: Matching condition function.
 * @param sd: Data stream identifier.
 * @param values: Matching condition values, used by the Matching condition
 *                function.
 * @param col: Optional input location for Data collection.
 * @param index: Optional output location for the index of the requested
 *		 entry inside the array.
 *
 * @returns Pointer ot a kshark_entry, if an entry has been found. Else NULL.
 */
const struct kshark_entry *
ksmodel_get_entry_front(struct kshark_trace_histo *histo,
			int bin, bool vis_only,
			matching_condition_func func, int sd, int *values,
			struct kshark_entry_collection *col,
			ssize_t *index)
{
	return ksmodel_search_bin(histo, bin, true, vis_only, KS_GRAPH_VIEW_FILTER_MASK,
				  func, sd, values, col, index);
}

/**
 * @brief In a given bin, start from the back end of the bin and go towards
 *	  the front end, searching for an entry satisfying the Matching
 *	  condition defined by a Matching condition function.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param vis_only: If true, a visible entry is requested.
 * @param func: Matching condition function.
 * @param sd: Data stream identifier.
 * @param values: Matching condition values, used by the Matching condition
 *                function.
 * @param col: Optional input location for Data collection.
 * @param index: Optional output location for the index of the requested
 *		 entry inside the array.
 *
 * @returns Pointer ot a kshark_entry, if an entry has been found. Else NULL.
 */
const struct kshark_entry *
ksmodel_get_entry_back(struct kshark_trace_histo *histo,
		       int bin, bool vis_only,
		       matching_condition_func func, int sd, int *values,
		       struct kshark_entry_collection *col,
		       ssize_t *index)
{
	return ksmodel_search_bin(histo, bin, false, vis_only, KS_GRAPH_VIEW_FILTER_MASK,
				  func, sd, values, col, index);
}

static int ksmodel_get_entry_pid(const struct kshark_entry *entry)
{
	if (!entry) {
		/* No data has been found. */
		return KS_EMPTY_BIN;
	}

	/*
	 * Note that if some data has been found, but this data is
	 * filtered-outa, the Dummy entry is returned. The PID of the Dummy
	 * entry is KS_FILTERED_BIN.
	 */

	return entry->pid;
}

/**
 * @brief In a given bin, start from the front end of the bin and go towards
 *	  the back end, searching for an entry from a given CPU. Return
 *	  the Process Id of the task of the entry found.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param sd: Data stream identifier.
 * @param cpu: CPU Id.
 * @param vis_only: If true, a visible entry is requested.
 * @param col: Optional input location for Data collection.
 * @param index: Optional output location for the index of the requested
 *		 entry inside the array.
 *
 * @returns Process Id of the task if an entry has been found. Else a negative
 *	    Identifier (KS_EMPTY_BIN or KS_FILTERED_BIN).
 */
int ksmodel_get_pid_front(struct kshark_trace_histo *histo,
			  int bin, int sd, int cpu, bool vis_only,
			  struct kshark_entry_collection *col,
			  ssize_t *index)
{
	const struct kshark_entry *entry;

	if (cpu < 0)
		return KS_EMPTY_BIN;

	entry = ksmodel_get_entry_front(histo, bin, vis_only,
					       kshark_match_cpu, sd, &cpu,
					       col, index);

	return ksmodel_get_entry_pid(entry);
}

/**
 * @brief In a given bin, start from the back end of the bin and go towards
 *	  the front end, searching for an entry from a given CPU. Return
 *	  the Process Id of the task of the entry found.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param sd: Data stream identifier.
 * @param cpu: CPU Id.
 * @param vis_only: If true, a visible entry is requested.
 * @param col: Optional input location for Data collection.
 * @param index: Optional output location for the index of the requested
 *		 entry inside the array.
 *
 * @returns Process Id of the task if an entry has been found. Else a negative
 *	    Identifier (KS_EMPTY_BIN or KS_FILTERED_BIN).
 */
int ksmodel_get_pid_back(struct kshark_trace_histo *histo,
			 int bin, int sd, int cpu, bool vis_only,
			 struct kshark_entry_collection *col,
			 ssize_t *index)
{
	const struct kshark_entry *entry;

	if (cpu < 0)
		return KS_EMPTY_BIN;

	entry = ksmodel_get_entry_back(histo, bin, vis_only,
					      kshark_match_cpu, sd, &cpu,
					      col, index);

	return ksmodel_get_entry_pid(entry);
}

static int ksmodel_get_entry_cpu(const struct kshark_entry *entry)
{
	if (!entry) {
		/* No data has been found. */
		return KS_EMPTY_BIN;
	}

	/*
	 * Note that if some data has been found, but this data is
	 * filtered-outa, the Dummy entry is returned. The CPU Id of the Dummy
	 * entry is KS_FILTERED_BIN.
	 */

	return entry->cpu;
}

/**
 * @brief In a given bin, start from the front end of the bin and go towards
 *	  the back end, searching for an entry from a given PID. Return
 *	  the CPU Id of the entry found.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param sd: Data stream identifier.
 * @param pid: Process Id.
 * @param vis_only: If true, a visible entry is requested.
 * @param col: Optional input location for Data collection.
 * @param index: Optional output location for the index of the requested
 *		 entry inside the array.
 *
 * @returns The CPU Id of the task if an entry has been found. Else a negative
 *	    Identifier (KS_EMPTY_BIN or KS_FILTERED_BIN).
 */
int ksmodel_get_cpu_front(struct kshark_trace_histo *histo,
			  int bin, int sd, int pid, bool vis_only,
			  struct kshark_entry_collection *col,
			  ssize_t *index)
{
	const struct kshark_entry *entry;

	if (pid < 0)
		return KS_EMPTY_BIN;

	entry = ksmodel_get_entry_front(histo, bin, vis_only,
					       kshark_match_pid, sd, &pid,
					       col,
					       index);
	return ksmodel_get_entry_cpu(entry);
}

/**
 * @brief In a given bin, start from the back end of the bin and go towards
 *	  the front end, searching for an entry from a given PID. Return
 *	  the CPU Id of the entry found.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param sd: Data stream identifier.
 * @param pid: Process Id.
 * @param vis_only: If true, a visible entry is requested.
 * @param col: Optional input location for Data collection.
 * @param index: Optional output location for the index of the requested
 *		 entry inside the array.
 *
 * @returns The CPU Id of the task if an entry has been found. Else a negative
 *	    Identifier (KS_EMPTY_BIN or KS_FILTERED_BIN).
 */
int ksmodel_get_cpu_back(struct kshark_trace_histo *histo,
			 int bin, int sd, int pid, bool vis_only,
			 struct kshark_entry_collection *col,
			 ssize_t *index)
{
	const struct kshark_entry *entry;

	if (pid < 0)
		return KS_EMPTY_BIN;

	entry = ksmodel_get_entry_back(histo, bin, vis_only,
					      kshark_match_pid, sd, &pid,
					      col,
					      index);

	return ksmodel_get_entry_cpu(entry);
}

/**
 * @brief Check if a visible trace event from a given Cpu exists in this bin.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param sd: Data stream identifier.
 * @param cpu: Cpu Id.
 * @param col: Optional input location for Data collection.
 * @param index: Optional output location for the index of the requested
 *		 entry inside the array.
 *
 * @returns True, if a visible entry exists in this bin. Else false.
 */
bool ksmodel_cpu_visible_event_exist(struct kshark_trace_histo *histo,
				     int bin, int sd, int cpu,
				     struct kshark_entry_collection *col,
				     ssize_t *index)
{
	const struct kshark_entry *entry =
		ksmodel_search_bin(histo, bin, true, true, KS_EVENT_VIEW_FILTER_MASK,
				   kshark_match_cpu, sd, &cpu, col, index);

	return entry && entry->visible;
}

/**
 * @brief Check if a visible trace event from a given Task exists in this bin.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param sd: Data stream identifier.
 * @param pid: Process Id of the task.
 * @param col: Optional input location for Data collection.
 * @param index: Optional output location for the index of the requested
 *		 entry inside the array.
 *
 * @returns True, if a visible entry exists in this bin. Else false.
 */
bool ksmodel_task_visible_event_exist(struct kshark_trace_histo *histo,
				      int bin, int sd, int pid,
				      struct kshark_entry_collection *col,
				      ssize_t *index)
{
	const struct kshark_entry *entry =
		ksmodel_search_bin(histo, bin, true, true, KS_EVENT_VIEW_FILTER_MASK,
				   kshark_match_pid, sd, &pid, col, index);

	return entry && entry->visible;
}

static bool match_cpu_missed_events(struct kshark_context *kshark_ctx,
				    struct kshark_entry *e, int sd, int *cpu)
{
	return e->event_id == KS_EVENT_OVERFLOW &&
	       e->cpu == *cpu && e->stream_id == sd;
}

static bool match_pid_missed_events(struct kshark_context *kshark_ctx,
				    struct kshark_entry *e, int sd, int *pid)
{
	return e->event_id == KS_EVENT_OVERFLOW &&
	       e->pid == *pid && e->stream_id == sd;
}

/**
 * @brief In a given CPU and bin, start from the front end of the bin and go towards
 *	  the back end, searching for a Missed Events entry.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param sd: Data stream identifier.
 * @param cpu: CPU Id.
 * @param col: Optional input location for Data collection.
 * @param index: Optional output location for the index of the requested
 *		 entry inside the array.
 *
 * @returns Pointer ot a kshark_entry, if an entry has been found. Else NULL.
 */
const struct kshark_entry *
ksmodel_get_cpu_missed_events(struct kshark_trace_histo *histo,
			      int bin, int sd, int cpu,
			      struct kshark_entry_collection *col,
			      ssize_t *index)
{
	return ksmodel_get_entry_front(histo, bin, true,
				       match_cpu_missed_events, sd, &cpu,
				       col, index);
}

/**
 * @brief In a given task and bin, start from the front end of the bin and go towards
 *	  the back end, searching for a Missed Events entry.
 *
 * @param histo: Input location for the model descriptor.
 * @param bin: Bin id.
 * @param sd: Data stream identifier.
 * @param pid: Process Id of the task.
 * @param col: Optional input location for Data collection.
 * @param index: Optional output location for the index of the requested
 *		 entry inside the array.
 *
 * @returns Pointer ot a kshark_entry, if an entry has been found. Else NULL.
 */
const struct kshark_entry *
ksmodel_get_task_missed_events(struct kshark_trace_histo *histo,
			       int bin, int sd, int pid,
			       struct kshark_entry_collection *col,
			       ssize_t *index)
{
	return ksmodel_get_entry_front(histo, bin, true,
				       match_pid_missed_events, sd, &pid,
				       col, index);
}

/**
 * @brief Find the bin Id of a give entry.
 *
 * @param histo: Input location for the model descriptor.
 * @param entry: Input location for entry.
 *
 * @returns If the timestamp of the entry is inside the range of the model the
 * 	    function returns the Id of the bin it belongs to.
 * 	    If the timestamp of the entry is outside of the range of the model
 * 	    the function returns UPPER_OVERFLOW_BIN or LOWER_OVERFLOW_BIN
 * 	    (negative values).
 */
int ksmodel_get_bin(struct kshark_trace_histo *histo,
		    const struct kshark_entry *entry)
{
	if (entry->ts < histo->min)
		return UPPER_OVERFLOW_BIN;

	if (entry->ts > histo->max)
		return LOWER_OVERFLOW_BIN;

	if (entry->ts == histo->max)
		return histo->n_bins - 1;

	return ksmodel_time_to_bin(histo, entry->ts);
}
