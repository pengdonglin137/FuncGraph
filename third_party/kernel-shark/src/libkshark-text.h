#ifndef _LIB_KSHARK_TEXT_H
#define _LIB_KSHARK_TEXT_H

#include "libkshark.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KS_FTRACE_TEXT_FORMAT "ftrace text"
#define KS_HAS_FTRACE_TEXT_CLOCK 1
#define KS_HAS_FTRACE_TEXT_LOSS_SUMMARY 1

static inline bool kshark_is_ftrace_text(const struct kshark_data_stream *stream)
{
	return stream && strcmp(stream->data_format, KS_FTRACE_TEXT_FORMAT) == 0;
}

enum kshark_text_call_kind {
	KS_TEXT_CALL_NONE,
	KS_TEXT_CALL_ENTRY,
	KS_TEXT_CALL_RETURN,
	KS_TEXT_CALL_LEAF,
};

enum kshark_text_call_context {
	KS_TEXT_CONTEXT_UNKNOWN,
	KS_TEXT_CONTEXT_TASK,
	KS_TEXT_CONTEXT_SOFTIRQ,
	KS_TEXT_CONTEXT_HARDIRQ,
	KS_TEXT_CONTEXT_NMI,
};

enum kshark_text_latency_format {
	KS_TEXT_LATENCY_UNSPECIFIED,
	KS_TEXT_LATENCY_FTRACE,
	KS_TEXT_LATENCY_TRACE_CMD,
};

struct kshark_text_call {
	enum kshark_text_call_kind kind;
	unsigned int symbol_id;
	int depth;
	enum kshark_text_call_context context;
	int64_t duration_ns;
	char latency[5];
	enum kshark_text_latency_format latency_format;
	bool context_inferred;
	unsigned int return_site_id;
};

/* A zero symbol or return site ID, or negative duration, means the value was not printed. IDs are stream-local. */
bool kshark_text_read_call(struct kshark_data_stream *stream,
			   const struct kshark_entry *entry, struct kshark_text_call *call);
struct kshark_text_span {
	const char *data;
	size_t size;
};

struct kshark_text_call_details {
	struct kshark_text_span arguments, return_site, return_value;
};

bool kshark_text_read_call_details(struct kshark_data_stream *stream,
				   const struct kshark_entry *entry, struct kshark_text_call_details *details);
const char *kshark_text_function_name(struct kshark_data_stream *stream, unsigned long long symbol_id);
const char *kshark_text_return_site(struct kshark_data_stream *stream, unsigned long long return_site_id);
const char *kshark_text_trace_clock(struct kshark_data_stream *stream, bool *conflicting);
struct kshark_text_loss_summary {
	uint64_t buffer_overwrites;
	size_t unplaced_markers, unplaced_cpus;
};
bool kshark_text_read_loss_summary(struct kshark_data_stream *stream, struct kshark_text_loss_summary *summary);
bool kshark_text_has_graph_columns(struct kshark_data_stream *stream);
int64_t kshark_text_leaf_end(struct kshark_data_stream *stream);

struct kshark_text_sched {
	int prev_pid, next_pid, target_pid, io_wait;
	char prev_state[16];
	enum kshark_text_call_context context;
	const char *caller;
	size_t caller_size;
};

bool kshark_text_read_sched(struct kshark_data_stream *stream,
			    const struct kshark_entry *entry, struct kshark_text_sched *sched);

struct kshark_text_sched_fields {
	struct kshark_text_sched route;
	struct kshark_text_span prev_comm, next_comm, target_comm;
	int target_cpu;
	struct kshark_text_span prev_prio, next_prio, target_prio;
};

bool kshark_text_read_sched_fields(struct kshark_data_stream *stream,
				  const struct kshark_entry *entry, struct kshark_text_sched_fields *fields);

int kshark_text_open(struct kshark_data_stream *stream);
int kshark_text_close(struct kshark_data_stream *stream);

#ifdef __cplusplus
}
#endif

#endif
