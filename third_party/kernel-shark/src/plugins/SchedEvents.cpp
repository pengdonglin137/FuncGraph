// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2018 VMware Inc, Yordan Karadzhov (VMware) <y.karadz@gmail.com>
 */

/**
 *  @file    SchedEvents.cpp
 *  @brief   Defines a callback function for Sched events used to plot in green
 *	     the wake up latency of the task and in red the time the task was
 *	     preempted by another task.
 */

#include <cstdlib>

// KernelShark
#include "libkshark.h"
#include "libkshark-plugin.h"
#include "plugins/sched_events.h"
#include "KsPlotTools.hpp"
#include "KsPlugins.hpp"
#include "KsMainWindow.hpp"

using namespace KsPlot;

static KsMainWindow *ks4sched_ptr;

/**
 * @brief Provide the plugin with a pointer to the KsMainWindow object (the GUI
 * itself) such that the plugin can manipulate the GUI.
 */
__hidden void *plugin_set_gui_ptr(void *gui_ptr)
{
	ks4sched_ptr = static_cast<KsMainWindow *>(gui_ptr);
	return nullptr;
}

/**
 * This child class represents the graphical element visualizing the latency
 * between sched_waking and sched_switch events. It is defined to re-implement
 * the handler for double-click.
 */
class SchedLatencyBox : public LatencyBox
{
	/** On double click do. */
	void _doubleClick() const override
	{
		ks4sched_ptr->markEntry(_data[1]->entry, DualMarkerState::B);
		ks4sched_ptr->markEntry(_data[0]->entry, DualMarkerState::A);
	}

};

static bool mayHaveTrailingEvents(const kshark_data_field_int64 *data)
{
	const auto *entry = data->entry;
	return entry->next && entry->pid != 0 &&
	       entry->event_id != entry->next->event_id &&
	       plugin_sched_get_pid(data->field) == entry->next->pid;
}

static ssize_t plotBlockCount(const kshark_data_container *events)
{
	return events->size / EventBlockFilter::blockSize +
	       (events->size % EventBlockFilter::blockSize != 0);
}

static uint64_t plotPidMask(int pid)
{
	return uint64_t{1} << (unsigned(pid) & 63);
}

static void preparePlotBlocks(plugin_sched_context *context)
{
	constexpr size_t budget = 256 * 1024;
	auto *switches = context->ss_data;
	auto *wakes = context->sw_data;
	const auto switchCount = plotBlockCount(switches);
	const auto count = 2 * switchCount + plotBlockCount(wakes);
	if (count < 32 || size_t(count) > budget / sizeof(uint64_t))
		return;

	if (!switches->sorted)
		kshark_data_container_sort(switches);
	if (wakes->size && !wakes->sorted)
		kshark_data_container_sort(wakes);

	auto *blocks = static_cast<uint64_t *>(std::calloc(count, sizeof(uint64_t)));
	if (!blocks)
		return;
	for (ssize_t row = 0; row < switches->size; ++row) {
		const auto block = row / EventBlockFilter::blockSize;
		const auto *event = switches->data[row];
		blocks[block] |= plotPidMask(event->entry->pid);
		if (plugin_sched_runnable(event->field))
			blocks[switchCount + block] |= plotPidMask(plugin_sched_get_pid(event->field));
	}
	for (ssize_t row = 0; row < wakes->size; ++row)
		blocks[2 * switchCount + row / EventBlockFilter::blockSize] |= plotPidMask(wakes->data[row]->field);
	context->plot_blocks = blocks;
}

/*
 * Ideally, the sched_switch has to be the last trace event recorded before the
 * task is preempted. Because of this, when the data is loaded (the first pass),
 * the "pid" field of the sched_switch entries gets edited by this plugin to be
 * equal to the "next pid" of the sched_switch event. However, in reality the
 * sched_switch event may be followed by some trailing events from the same task
 * (printk events for example). This has the effect of extending the graph of
 * the task outside of the actual duration of the task. The "second pass" over
 * the data is used to fix this problem. It takes advantage of the "next" field
 * of the entry (this field is set during the first pass) to search for trailing
 * events after the "sched_switch".
 */
static void secondPass(plugin_sched_context *plugin_ctx)
{
	kshark_data_container *cSS;
	kshark_entry *e;

	cSS = plugin_ctx->ss_data;
	for (ssize_t i = 0; i < cSS->size; ++i) {
		if (!mayHaveTrailingEvents(cSS->data[i]))
			continue;
		e = cSS->data[i]->entry;

		/* Find the very last trailing event. */
		for (; e->next; e = e->next) {
			if (e->next->pid != plugin_sched_get_pid(cSS->data[i]->field)) {
				/*
				 * This is the last trailing event. Change the
				 * "pid" to be equal to the "next pid" of the
				 * sched_switch event and leave a sign that you
				 * edited this entry.
				 */
				e->pid = cSS->data[i]->entry->pid;
				e->visible &= ~KS_PLUGIN_UNTOUCHED_MASK;
				break;
			}
		}
	}
}

extern "C" void KSHARK_PLOT_PLUGIN_PREPARE(kshark_data_stream *stream)
{
	auto *context = __get_context(stream->stream_id);
	if (!context || context->second_pass_done)
		return;
	if (!context->sw_data->size && context->runnable_pids && !context->runnable_pids->count)
		return;

	if (context->sw_data->size)
		kshark_data_container_sort(context->sw_data);

	auto *switches = context->ss_data;
	for (ssize_t index = 0; index < switches->size; ++index)
		if (mayHaveTrailingEvents(switches->data[index]))
			return;

	context->second_pass_done = true;
	kshark_data_container_sort(switches);
	preparePlotBlocks(context);
}

/**
 * @brief Plugin's draw function.
 *
 * @param argv_c: A C pointer to be converted to KsCppArgV (C++ struct).
 * @param sd: Data stream identifier.
 * @param pid: Process Id.
 * @param draw_action: Draw action identifier.
 */
__hidden void plugin_draw(kshark_cpp_argv *argv_c,
			  int sd, int pid, int draw_action)
{
	plugin_sched_context *plugin_ctx;

	if (!(draw_action & KSHARK_TASK_DRAW) || pid == 0)
		return;

	plugin_ctx = __get_context(sd);
	if (!plugin_ctx)
		return;

	KsCppArgV *argvCpp = KS_ARGV_TO_CPP(argv_c);

	if (!plugin_ctx->second_pass_done) {
		/* The second pass is not done yet. */
		secondPass(plugin_ctx);
		plugin_ctx->second_pass_done = true;
		preparePlotBlocks(plugin_ctx);
	}

	IsApplicableFunc checkFieldSW = [=] (kshark_data_container *d,
					     ssize_t i) {
		return d->data[i]->field == pid;
	};

	IsApplicableFunc checkFieldSS = [=] (kshark_data_container *d,
					     ssize_t i) {
		return plugin_sched_runnable(d->data[i]->field) &&
		       plugin_sched_get_pid(d->data[i]->field) == pid;
	};

	IsApplicableFunc checkEntryPid = [=] (kshark_data_container *d,
					      ssize_t i) {
		return d->data[i]->entry->pid == pid;
	};

	const auto blockFilter = [=](ssize_t offset) -> EventBlockFilter {
		if (pid < 0 || !plugin_ctx->plot_blocks)
			return {};
		return {plugin_ctx->plot_blocks + offset, plotPidMask(pid)};
	};
	const auto switchCount = plotBlockCount(plugin_ctx->ss_data);
	if (pid < 0 || !plugin_ctx->wake_pids || kshark_hash_id_find(plugin_ctx->wake_pids, pid))
		eventFieldIntervalPlotIndexed(argvCpp,
			       plugin_ctx->sw_data, checkFieldSW,
			       plugin_ctx->ss_data, checkEntryPid,
			       makeLatencyBox<SchedLatencyBox>,
			       {0, 255, 0}, // Green
			       -1, blockFilter(2 * switchCount), blockFilter(0));

	if (pid < 0 || !plugin_ctx->runnable_pids || kshark_hash_id_find(plugin_ctx->runnable_pids, pid))
		eventFieldIntervalPlotIndexed(argvCpp,
			       plugin_ctx->ss_data, checkFieldSS,
			       plugin_ctx->ss_data, checkEntryPid,
			       makeLatencyBox<SchedLatencyBox>,
			       {255, 0, 0}, // Red
			       -1, blockFilter(switchCount), blockFilter(0));
}
