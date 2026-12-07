#include "libkshark-text.h"

#include <algorithm>
#include <charconv>
#include <climits>
#include <deque>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <limits>
#include <memory>
#include <numeric>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unordered_map>
#include <unistd.h>
#include <vector>

namespace {

using Text = std::string_view;
constexpr size_t graphCommWidth = 7;

struct Record {
	kshark_entry entry{};
	std::string line;
	kshark_text_call call{};
	size_t payloadOffset = 0, payloadSize = 0;
	size_t latencyOffset = Text::npos;
};

struct Input {
	std::vector<Record> records;
	std::vector<std::string> events;
	std::unordered_map<std::string, int> eventIds;
	std::unordered_map<int, std::string> tasks;
	std::vector<std::string> symbols;
	std::unordered_map<std::string, unsigned int> symbolIds;
	std::deque<std::string> returnSites;
	std::string clock;
	kshark_text_loss_summary loss{};
	__int128 leafEnd = INT64_MIN;
	bool hasGraphColumns = false;
	bool conflictingClocks = false;
};

struct Header {
	int64_t ts;
	int32_t pid;
	int cpu;
	Text task;
	Text graphComm;
	Text event;
	Text symbol;
	Text payload;
	Text arguments, returnSite, returnValue, latency;
	kshark_text_call call{};
	int irqBoundary = 0;
};

Text trim(Text text)
{
	const auto first = text.find_first_not_of(" \t\r");
	if (first == Text::npos)
		return {};
	return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

bool takeColumn(Text &text, Text &column, char delimiter)
{
	const auto pos = text.find(delimiter);
	if (pos == Text::npos)
		return false;
	column = trim(text.substr(0, pos));
	text.remove_prefix(pos + 1);
	return true;
}

template <typename Number>
bool unsignedNumber(Text text, Number &value)
{
	if (text.empty() || text.front() < '0' || text.front() > '9')
		return false;
	const auto end = text.data() + text.size();
	const auto result = std::from_chars(text.data(), end, value);
	return result.ec == std::errc{} && result.ptr == end;
}

bool timestamp(Text text, int64_t &time)
{
	constexpr int64_t scale = 1000000000;
	Text seconds;
	int64_t whole, fraction;
	if (!takeColumn(text, seconds, '.') ||
	    text.size() > 9 || !unsignedNumber(seconds, whole) || !unsignedNumber(text, fraction))
		return false;
	for (size_t digits = text.size(); digits < 9; ++digits)
		fraction *= 10;
	if (whole > (INT64_MAX - 1 - fraction) / scale)
		return false;
	time = whole * scale + fraction;
	return true;
}

bool taskPid(Text text, Header &header, Text *printedComm = nullptr)
{
	const auto dash = text.rfind('-');
	if (dash == Text::npos || !unsignedNumber(text.substr(dash + 1), header.pid))
		return false;
	if (printedComm)
		*printedComm = text.substr(0, dash);
	header.task = trim(text.substr(0, dash));
	return !header.task.empty();
}

bool eventToken(Text name)
{
	return !name.empty() && name.find_first_not_of(
		"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-") == Text::npos;
}

bool eventName(Text body, Text &name)
{
	if (!takeColumn(body, name, ':') || !eventToken(name))
		return false;
	if (!body.empty() && body.front() != ' ' && body.front() != '\t') {
		Text event;
		if (takeColumn(body, event, ':') && eventToken(event))
			name = Text(name.data(), event.data() + event.size() - name.data());
	}
	return true;
}

bool eventPayload(Text body, Header &header)
{
	if (!eventName(body, header.event))
		return false;
	const auto prefix = size_t(header.event.data() - body.data()) + header.event.size() + 1;
	header.payload = body.substr(prefix);
	return true;
}

int64_t durationNs(Text column)
{
	if (column.size() <= 3 || column.substr(column.size() - 3) != " us")
		return -1;
	column = trim(column.substr(0, column.size() - 3));
	if (!column.empty() && Text("+!#*@$ ").find(column.front()) != Text::npos)
		column = trim(column.substr(1));
	const auto dot = column.find('.');
	int64_t whole, fraction = 0;
	if (!unsignedNumber(column.substr(0, dot), whole))
		return -1;
	if (dot != Text::npos) {
		const auto decimal = column.substr(dot + 1);
		if (decimal.size() > 3 || !unsignedNumber(decimal, fraction))
			return -1;
		for (size_t digits = decimal.size(); digits < 3; ++digits)
			fraction *= 10;
	}
	return whole <= (INT64_MAX - fraction) / 1000 ? whole * 1000 + fraction : -1;
}

Text graphSymbol(Text text)
{
	const auto end = text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.$");
	if (end == 0 || end == Text::npos)
		return text.substr(0, end);
	const auto module = text.find_first_not_of(' ', end);
	if (module != Text::npos && text[module] == '[') {
		const auto close = text.find(']', module + 1);
		if (close != Text::npos)
			return text.substr(0, close + 1);
	}
	return text.substr(0, end);
}

bool readLatency(Text flags, Header &header)
{
	if (flags.size() < 4 ||
	    Text(".dDbX").find(flags[0]) == Text::npos ||
	    Text(".BNLbnpl").find(flags[1]) == Text::npos ||
	    Text(".shHzZ?").find(flags[2]) == Text::npos ||
	    flags.substr(3).find_first_not_of(".0123456789abcdef") != Text::npos)
		return false;
	header.latency = flags;
	auto &call = header.call;
	std::copy_n(flags.begin(), 4, call.latency);
	switch (flags[2]) {
	case '.': call.context = KS_TEXT_CONTEXT_TASK; break;
	case 's': call.context = KS_TEXT_CONTEXT_SOFTIRQ; break;
	case 'h': case 'H': call.context = KS_TEXT_CONTEXT_HARDIRQ; break;
	case 'z': case 'Z': call.context = KS_TEXT_CONTEXT_NMI; break;
	default: call.context = KS_TEXT_CONTEXT_UNKNOWN; break;
	}
	return true;
}

void graphDetails(Text tail, Header &header)
{
	if (tail.size() >= 4 && tail.substr(0, 2) == "/*" && tail.substr(tail.size() - 2) == "*/") {
		tail = trim(tail.substr(2, tail.size() - 4));
		const auto pos = tail.find(" ret=");
		if (tail.substr(0, 2) == "<-")
			header.returnSite = trim(tail.substr(2, pos == Text::npos ? pos : pos - 2));
		if (pos != Text::npos)
			tail.remove_prefix(pos + 1);
	} else if (tail.substr(0, 5) == "(ret=" && tail.back() == ')') {
		tail = tail.substr(1, tail.size() - 2);
	}
	if (tail.substr(0, 4) == "ret=")
		header.returnValue = trim(tail.substr(4));
}

Text graphBody(Text text, Header &header)
{
	Text column;
	header.call.duration_ns = -1;
	for (auto separator = text.find('|'); separator != Text::npos; separator = text.find('|')) {
		column = trim(text.substr(0, separator));
		const auto duration = durationNs(column);
		if (duration >= 0)
			header.call.duration_ns = duration;
		else if (!column.empty() && !readLatency(column, header))
			break;
		text.remove_prefix(separator + 1);
	}
	const auto body = trim(text);
	if (!body.empty()) {
		const auto spaces = size_t(body.data() - text.data());
		if (spaces >= 2 && spaces <= 2048 && spaces % 2 == 0) {
			header.call.depth = int(spaces / 2 - 1);
			if (body.front() == '}') {
				header.call.kind = KS_TEXT_CALL_RETURN;
				const auto comment = body.find("/*");
				if (comment != Text::npos) {
					const auto tail = trim(body.substr(comment + 2));
					if (tail.substr(0, 4) != "ret=" && tail.substr(0, 2) != "<-")
						header.symbol = graphSymbol(tail);
				}
				graphDetails(trim(body.substr(1)), header);
			} else {
				const auto symbol = graphSymbol(body);
				const auto rest = trim(body.substr(symbol.size()));
				if (!symbol.empty() && !rest.empty() && rest.front() == '(') {
					const auto call = rest.substr(0, rest.find("/*"));
					const auto close = call.find_last_of(";{");
					const auto signature = trim(call.substr(0, close));
					if (close != Text::npos && signature.size() >= 2 && signature.back() == ')') {
						header.call.kind = call[close] == '{' ? KS_TEXT_CALL_ENTRY : KS_TEXT_CALL_LEAF;
						header.symbol = symbol;
						header.arguments = signature.substr(1, signature.size() - 2);
						graphDetails(trim(rest.substr(close + 1)), header);
					}
				}
			}
		}
	}
	return body;
}

bool graphHeader(Text text, Header &header)
{
	Text time, cpu, task;
	if (!takeColumn(text, time, '|') || !timestamp(time, header.ts) ||
	    !takeColumn(text, cpu, ')') || !unsignedNumber(cpu, header.cpu) ||
	    !takeColumn(text, task, '|') || !taskPid(task, header, &header.graphComm))
		return false;
	text = graphBody(text, header);
	if (text.size() >= 4 && text.substr(0, 2) == "/*" && text.substr(text.size() - 2) == "*/") {
		if (!eventPayload(trim(text.substr(2, text.size() - 4)), header))
			header.event = "funcgraph_comment";
	} else if (!text.empty() && text.front() == '}') {
		header.event = "funcgraph_exit";
	} else if (text.substr(0, 2) == "==" || text.substr(0, 2) == "<=") {
		header.event = "funcgraph_irq";
		if (text.substr(0, 11) == "==========>")
			header.irqBoundary = 1;
		else if (text.substr(0, 11) == "<==========")
			header.irqBoundary = -1;
	} else if (const auto args = text.find('('); args != Text::npos && args > 0) {
		header.event = "funcgraph_entry";
	} else {
		return false;
	}
	return true;
}

bool eventHeader(Text text, Header &header)
{
	for (size_t open = text.find('['); open != Text::npos; open = text.find('[', open + 1)) {
		const auto close = text.find_first_not_of("0123456789", open + 1);
		if (close == Text::npos || text[close] != ']' ||
		    !unsignedNumber(text.substr(open + 1, close - open - 1), header.cpu))
			continue;
		auto task = trim(text.substr(0, open));
		const auto instance = task.find(':');
		if (instance != Text::npos && task.substr(instance + 1, 1) == " ")
			task = trim(task.substr(instance + 1));
		if (!taskPid(task, header))
			continue;
		Text fields = trim(text.substr(close + 1)), prefix;
		if (!takeColumn(fields, prefix, ':'))
			return false;
		const auto separator = prefix.find_last_of(" \t");
		if (!timestamp(prefix.substr(separator == Text::npos ? 0 : separator + 1), header.ts) ||
		    !eventPayload(trim(fields), header))
			return false;
		if (separator != Text::npos)
			readLatency(trim(prefix.substr(0, separator)), header);
		const auto event = header.event.substr(header.event.substr(0, 7) == "ftrace:" ? 7 : 0);
		if (event == "funcgraph_entry" || event == "funcgraph_exit" || event == "fgraph_retaddr_entry")
			graphBody(header.payload, header);
		return true;
	}
	return false;
}

kshark_text_call_context irqRootContext(Text symbol)
{
	const auto base = symbol.substr(0, symbol.find_first_of(". "));
	const auto startsWith = [base](Text prefix) { return base.substr(0, prefix.size()) == prefix; };
	if (base == "exc_nmi" || base == "default_do_nmi" || base == "arm64_enter_nmi" ||
	    base == "do_nmi" || base == "nmi_handle")
		return KS_TEXT_CONTEXT_NMI;
	if (base == "handle_softirqs" || base == "__do_softirq" || base == "do_softirq" ||
	    base == "__irq_exit_rcu_softirq")
		return KS_TEXT_CONTEXT_SOFTIRQ;
	if (startsWith("sysvec_") || startsWith("__sysvec_") ||
	    startsWith("handle_arch_irq") || startsWith("handle_domain_irq") ||
	    startsWith("generic_handle_irq") || startsWith("generic_handle_domain_irq") ||
	    base == "gic_handle_irq" || base == "gic_v3_handle_irq" || base == "gicv3_handle_irq" ||
	    base == "aic_handle_irq" || base == "plic_handle_irq" || base == "riscv_intc_handle_irq" ||
	    base == "do_interrupt_handler" || base == "common_interrupt" || base == "__common_interrupt" ||
	    base == "el0_interrupt" || base == "el1_interrupt" || base == "handle_irq_event" || base == "do_IRQ")
		return KS_TEXT_CONTEXT_HARDIRQ;
	return KS_TEXT_CONTEXT_UNKNOWN;
}

class ContextInference {
	struct Frame {
		int depth;
		kshark_text_call_context context;
	};
	std::unordered_map<int, std::vector<Frame>> tasks;
	std::unordered_map<int, unsigned int> irqDepth;

public:
	void lost(int cpu)
	{
		tasks.clear();
		irqDepth.erase(cpu);
	}

	void observe(Header &header)
	{
		if (header.irqBoundary) {
			auto &depth = irqDepth[header.cpu];
			if (header.irqBoundary > 0)
				++depth;
			else if (depth)
				--depth;
		}
		auto &call = header.call;
		if (call.kind == KS_TEXT_CALL_NONE)
			return;
		auto &stack = tasks[header.pid ? header.pid : -1 - header.cpu];
		while (!stack.empty() && stack.back().depth >= call.depth)
			stack.pop_back();
		if (call.kind == KS_TEXT_CALL_RETURN)
			return;
		if (call.context == KS_TEXT_CONTEXT_UNKNOWN) {
			if (!stack.empty())
				call.context = stack.back().context;
			call.context = std::max(call.context, irqRootContext(header.symbol));
			const auto irq = irqDepth.find(header.cpu);
			if (irq != irqDepth.end() && irq->second)
				call.context = std::max(call.context, KS_TEXT_CONTEXT_HARDIRQ);
			call.context_inferred = call.context != KS_TEXT_CONTEXT_UNKNOWN;
		}
		if (call.kind == KS_TEXT_CALL_ENTRY)
			stack.push_back({call.depth, call.context});
	}
};

FILE *openText(const char *file)
{
	const int fd = open(file, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return nullptr;
	struct stat status;
	if (fstat(fd, &status) == 0 && S_ISREG(status.st_mode))
		if (auto *input = fdopen(fd, "r"))
			return input;
	close(fd);
	return nullptr;
}

struct Line {
	char *data = nullptr;
	size_t capacity = 0;
	~Line() { free(data); }
};

Text schedulerEvent(Text event)
{
	if (event.substr(0, 6) == "sched:" || event.substr(0, 6) == "sched/")
		event.remove_prefix(6);
	return event;
}

bool isWakeEvent(Text event)
{
	return event == "sched_waking" || event == "sched_wakeup" || event == "sched_wakeup_new";
}

struct TaskNameEvidence {
	std::string prefix;
	Text fullName{};
	bool ambiguous = false;
};

void restoreTaskNames(Input &input, std::unordered_map<int, TaskNameEvidence> &evidence);

void observeClock(Text text, Input &input)
{
	for (const Text prefix : {"# fgcapture: clock=", "# raw: trace-cmd container; timestamps in ns; clock="}) {
		if (text.substr(0, prefix.size()) != prefix)
			continue;
		const auto clock = text.substr(prefix.size());
		if (clock.empty() || clock.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != Text::npos)
			return;
		if (input.clock.empty())
			input.clock = clock;
		else if (input.clock != clock)
			input.conflictingClocks = true;
		return;
	}
}

uint64_t bufferOverwrites(Text text)
{
	constexpr Text counterPrefix = "# entries-in-buffer/entries-written:";
	constexpr Text latencyPrefix = "# latency:";
	Text counters;
	if (text.substr(0, counterPrefix.size()) == counterPrefix) {
		const auto values = trim(text.substr(counterPrefix.size()));
		counters = values.substr(0, values.find_first_of(" \t"));
	} else if (text.substr(0, latencyPrefix.size()) == latencyPrefix) {
		Text latency;
		auto rest = trim(text.substr(latencyPrefix.size()));
		uint64_t value;
		if (!takeColumn(rest, latency, ',') || latency.size() <= 3 || latency.substr(latency.size() - 3) != " us" ||
		    !unsignedNumber(latency.substr(0, latency.size() - 3), value))
			return 0;
		rest = trim(rest);
		if (rest.empty() || rest.front() != '#')
			return 0;
		rest.remove_prefix(1);
		if (!takeColumn(rest, counters, ',') || trim(rest).substr(0, 4) != "CPU#")
			return 0;
	} else {
		return 0;
	}
	uint64_t retained, written;
	Text inBuffer;
	return takeColumn(counters, inBuffer, '/') && unsignedNumber(inBuffer, retained) &&
	       unsignedNumber(counters, written) && written > retained ? written - retained : 0;
}

int lossMarkerCpu(Text text)
{
	if (text.substr(0, 4) != "CPU:" || text.back() != ']')
		return -1;
	const auto bracket = text.find(" [", 4);
	int cpu;
	if (bracket == Text::npos || !unsignedNumber(text.substr(4, bracket - 4), cpu) || cpu > INT16_MAX)
		return -1;
	const auto body = text.substr(bracket + 2, text.size() - bracket - 3);
	if (body == "LOST EVENTS" || body == "LOST ? EVENTS" || body == "EVENTS DROPPED")
		return cpu;
	const bool kernel = body.substr(0, 5) == "LOST ";
	const Text count = kernel ? body.substr(5) : body;
	const Text suffix = kernel ? " EVENTS" : " EVENTS DROPPED";
	uint64_t dropped;
	return count.size() > suffix.size() && count.substr(count.size() - suffix.size()) == suffix &&
	       unsignedNumber(count.substr(0, count.size() - suffix.size()), dropped) && dropped > 0 ? cpu : -1;
}

int readText(kshark_data_stream *stream, Input &input)
{
	std::unique_ptr<FILE, decltype(&fclose)> file(openText(stream->file), fclose);
	if (!file)
		return -ENODATA;
	Line buffer;
	std::vector<bool> cpus;
	std::unordered_map<Text, unsigned int> returnSiteIds;
	std::unordered_map<int, TaskNameEvidence> taskNames;
	std::unordered_map<int, std::vector<size_t>> pendingLosses;
	ssize_t size;
	int64_t offset = 0;
	auto eventLatencyFormat = KS_TEXT_LATENCY_UNSPECIFIED;
	ContextInference context;
	while ((size = getline(&buffer.data, &buffer.capacity, file.get())) >= 0) {
		Text line(buffer.data, size);
		if (line.find('\0') != Text::npos)
			return -ENODATA;
		if (!line.empty() && line.back() == '\n')
			line.remove_suffix(1);
		if (!line.empty() && line.back() == '\r')
			line.remove_suffix(1);
		const auto text = trim(line);
		if (!text.empty() && text.front() == '#') {
			observeClock(text, input);
			input.loss.buffer_overwrites = std::max(input.loss.buffer_overwrites, bufferOverwrites(text));
		}
		unsigned int reportCpus;
		if (text.substr(0, 5) == "cpus=" && unsignedNumber(text.substr(5), reportCpus))
			eventLatencyFormat = KS_TEXT_LATENCY_TRACE_CMD;
		else if (text.substr(0, 9) == "# tracer:")
			eventLatencyFormat = KS_TEXT_LATENCY_FTRACE;
		Header header{};
		const bool graph = !text.empty() && text.front() >= '0' && text.front() <= '9' && graphHeader(text, header);
		if ((graph || (!text.empty() && text.front() != '#' && eventHeader(text, header))) && header.cpu <= INT16_MAX) {
			if (!pendingLosses.empty()) {
				const auto losses = pendingLosses.find(header.cpu);
				if (losses != pendingLosses.end()) {
					for (const auto index : losses->second) {
						auto &marker = input.records[index].entry;
						marker.ts = header.ts;
						marker.pid = header.pid;
#ifdef __LP64__
						marker.raw_pid = header.pid;
#endif
					}
					context.lost(header.cpu);
					pendingLosses.erase(losses);
				}
			}
			header.call.latency_format = graph ? KS_TEXT_LATENCY_FTRACE : eventLatencyFormat;
			context.observe(header);
			input.hasGraphColumns |= graph && header.call.kind != KS_TEXT_CALL_NONE;
			const auto [event, inserted] = input.eventIds.try_emplace(std::string(header.event), input.events.size());
			if (inserted) {
				if (event->second > INT16_MAX)
					return -EOVERFLOW;
				input.events.push_back(event->first);
			}
			if (input.tasks.try_emplace(header.pid, header.task).second) {
				if (kshark_hash_id_add(stream->tasks, header.pid) < 0)
					return -ENOMEM;
				if (header.pid > 0 && header.graphComm.size() == graphCommWidth)
					taskNames.emplace(header.pid, TaskNameEvidence{std::string(header.graphComm)});
			}
			if (size_t(header.cpu) >= cpus.size())
				cpus.resize(header.cpu + 1);
			cpus[header.cpu] = true;
			kshark_entry entry{};
			entry.visible = 0xff;
			entry.stream_id = stream->stream_id;
			entry.event_id = event->second;
			entry.cpu = header.cpu;
			entry.pid = header.pid;
#ifdef __LP64__
			entry.raw_pid = header.pid;
#endif
			entry.offset = offset;
			entry.ts = header.ts;
			if (header.call.kind == KS_TEXT_CALL_LEAF && header.call.duration_ns > 0)
				input.leafEnd = std::max(input.leafEnd, __int128(entry.ts) + header.call.duration_ns);
			if (!header.symbol.empty()) {
				const auto [symbol, added] = input.symbolIds.try_emplace(std::string(header.symbol), input.symbols.size() + 1);
				if (added)
					input.symbols.push_back(symbol->first);
				header.call.symbol_id = symbol->second;
			}
			if (!header.returnSite.empty() &&
			    (header.call.kind == KS_TEXT_CALL_ENTRY || header.call.kind == KS_TEXT_CALL_LEAF)) {
				const auto site = returnSiteIds.find(header.returnSite);
				if (site != returnSiteIds.end()) {
					header.call.return_site_id = site->second;
				} else {
					if (input.returnSites.size() == UINT_MAX)
						return -EOVERFLOW;
					input.returnSites.emplace_back(header.returnSite);
					header.call.return_site_id = input.returnSites.size();
					returnSiteIds.emplace(input.returnSites.back(), header.call.return_site_id);
				}
			}
			const auto payloadOffset = header.payload.empty() ? 0 : size_t(header.payload.data() - line.data());
			const auto latencyOffset = header.latency.empty() ? Text::npos : size_t(header.latency.data() - line.data());
			input.records.push_back({entry, std::string(line), header.call, payloadOffset, header.payload.size(), latencyOffset});
		} else if (const auto cpu = lossMarkerCpu(text); cpu >= 0) {
			kshark_entry marker{};
			marker.visible = 0xff;
			marker.stream_id = stream->stream_id;
			marker.event_id = KS_EVENT_OVERFLOW;
			marker.cpu = cpu;
			marker.offset = offset;
			marker.ts = INT64_MIN;
			pendingLosses[cpu].push_back(input.records.size());
			input.records.push_back({marker, std::string(line), {}});
		}
		if (offset > INT64_MAX - size)
			return -EOVERFLOW;
		offset += size;
	}
	if (!feof(file.get()) || ferror(file.get()))
		return -EIO;
	if (!pendingLosses.empty()) {
		input.loss.unplaced_cpus = pendingLosses.size();
		for (const auto &pending : pendingLosses)
			input.loss.unplaced_markers += pending.second.size();
		input.records.erase(std::remove_if(input.records.begin(), input.records.end(),
			[](const Record &record) { return record.entry.ts == INT64_MIN; }), input.records.end());
	}
	stream->n_cpus = cpus.size();
	for (int cpu = 0; cpu < stream->n_cpus; ++cpu)
		if (!cpus[cpu] && kshark_hash_id_add(stream->idle_cpus, cpu) < 0)
			return -ENOMEM;
	restoreTaskNames(input, taskNames);
	return input.records.empty() ? -ENODATA : 0;
}

Input &data(kshark_data_stream *stream)
{
	return *static_cast<Input *>(static_cast<kshark_generic_stream_interface *>(stream->interface)->handle);
}

const Record *recordAt(kshark_data_stream *stream, const kshark_entry *entry)
{
	const auto &records = data(stream).records;
	const auto record = std::lower_bound(records.begin(), records.end(), entry->offset,
		[](const Record &record, int64_t offset) { return record.entry.offset < offset; });
	return record != records.end() && record->entry.offset == entry->offset ? &*record : nullptr;
}

Text payloadField(Text payload, Text name, size_t *fieldStart = nullptr)
{
	for (auto pos = payload.rfind(name); pos != Text::npos; pos = pos ? payload.rfind(name, pos - 1) : Text::npos) {
		const auto end = pos + name.size();
		if ((pos && payload[pos - 1] != ' ' && payload[pos - 1] != '\t') || end == payload.size() || payload[end] != '=')
			continue;
		if (fieldStart)
			*fieldStart = pos;
		const auto value = payload.substr(end + 1);
		return value.substr(0, value.find_first_of(" \t"));
	}
	return {};
}

int printedPid(Text token)
{
	int pid;
	return unsignedNumber(token, pid) ? pid : -1;
}

Text printedPriority(Text value)
{
	if (value.empty())
		return {};
	int priority;
	const auto end = value.data() + value.size();
	const auto result = std::from_chars(value.data(), end, priority);
	return result.ec == std::errc{} && result.ptr == end ? value : Text{};
}

struct PrintedTask { Text comm, priority; };

int compactPid(Text payload, PrintedTask *task = nullptr)
{
	const auto prio = payload.rfind(" [");
	if (prio == Text::npos)
		return -1;
	const auto name = payload.substr(0, prio);
	const auto colon = name.rfind(':');
	if (colon == Text::npos)
		return -1;
	if (task) {
		task->comm = name.substr(0, colon);
		const auto end = payload.find(']', prio + 2);
		if (end != Text::npos)
			task->priority = printedPriority(payload.substr(prio + 2, end - prio - 2));
	}
	return printedPid(name.substr(colon + 1));
}

Text commBeforePid(Text payload, Text commField, Text pidField, int pid)
{
	if (pid < 0 || payload.substr(0, commField.size()) != commField)
		return {};
	const auto field = payload.rfind(pidField);
	if (field == Text::npos || field <= commField.size() ||
	    (payload[field - 1] != ' ' && payload[field - 1] != '\t') ||
	    printedPid(trim(payload.substr(field + pidField.size()))) != pid)
		return {};
	return payload.substr(commField.size(), field - 1 - commField.size());
}

struct SwitchTasks { PrintedTask prev, next; };

Text switchRoute(Text payload, kshark_text_sched &sched, SwitchTasks *tasks = nullptr)
{
	const auto separator = payload.find(" ==> ");
	if (separator == Text::npos)
		return {};
	const auto before = payload.substr(0, separator), after = payload.substr(separator + 5);
	size_t prevPrio = before.size(), nextPrio = after.size();
	const auto prevPriority = payloadField(before, "prev_prio", &prevPrio);
	if (!prevPriority.empty() && (before.substr(0, 10) == "prev_comm=" || before.substr(0, 9) == "prev_pid=")) {
		const auto nextPriority = payloadField(after, "next_prio", &nextPrio);
		const auto prevFields = before.substr(0, prevPrio), nextFields = after.substr(0, nextPrio);
		sched.prev_pid = printedPid(payloadField(prevFields, "prev_pid"));
		sched.next_pid = printedPid(payloadField(nextFields, "next_pid"));
		if (tasks) {
			tasks->prev = {commBeforePid(prevFields, "prev_comm=", "prev_pid=", sched.prev_pid), printedPriority(prevPriority)};
			tasks->next = {commBeforePid(nextFields, "next_comm=", "next_pid=", sched.next_pid), printedPriority(nextPriority)};
		}
		return payloadField(before.substr(prevPrio), "prev_state");
	}
	sched.prev_pid = compactPid(before, tasks ? &tasks->prev : nullptr);
	sched.next_pid = compactPid(after, tasks ? &tasks->next : nullptr);
	const auto end = before.rfind(']');
	return end == Text::npos ? Text{} : trim(before.substr(end + 1));
}

int wakeTarget(Text payload, PrintedTask *task = nullptr, int *cpu = nullptr)
{
	size_t prio = payload.size();
	const auto priority = payloadField(payload, "prio", &prio);
	const auto cpuPosition = payload.rfind(" CPU:");
	if ((payload.substr(0, 5) != "comm=" || priority.empty()) && cpuPosition != Text::npos) {
		const auto pid = compactPid(payload.substr(0, cpuPosition), task);
		if (pid >= 0) {
			if (cpu)
				*cpu = printedPid(trim(payload.substr(cpuPosition + 5)));
			return pid;
		}
	}
	const auto taskFields = payload.substr(0, prio);
	size_t pidPosition = taskFields.size();
	const auto pid = printedPid(payloadField(taskFields, "pid", &pidPosition));
	if (task)
		*task = {commBeforePid(taskFields, "comm=", "pid=", pid), printedPriority(priority)};
	if (cpu)
		*cpu = printedPid(payloadField(payload.substr(pidPosition), "target_cpu"));
	return pid;
}

void restoreTaskNames(Input &input, std::unordered_map<int, TaskNameEvidence> &evidence)
{
	if (evidence.empty())
		return;
	enum class NameEvent : unsigned char { Other, Switch, Wake };
	std::vector<NameEvent> kinds;
	kinds.reserve(input.events.size());
	for (const auto &label : input.events) {
		const auto event = schedulerEvent(label);
		kinds.push_back(event == "sched_switch" ? NameEvent::Switch : isWakeEvent(event) ? NameEvent::Wake : NameEvent::Other);
	}
	if (std::none_of(kinds.begin(), kinds.end(), [](NameEvent kind) { return kind != NameEvent::Other; }))
		return;

	const auto observe = [&](int pid, Text comm) {
		if (comm.size() <= graphCommWidth)
			return;
		const auto task = evidence.find(pid);
		if (task == evidence.end() || comm.substr(0, graphCommWidth) != task->second.prefix)
			return;
		auto &name = task->second;
		name.ambiguous |= !name.fullName.empty() && name.fullName != comm;
		name.fullName = comm;
	};
	for (const auto &record : input.records) {
		if (!record.payloadSize || record.entry.event_id < 0)
			continue;
		const auto kind = kinds[record.entry.event_id];
		if (kind == NameEvent::Other)
			continue;
		const auto payload = trim(Text(record.line).substr(record.payloadOffset, record.payloadSize));
		if (kind == NameEvent::Switch) {
			kshark_text_sched sched{-1, -1, -1, -1, {}, record.call.context, nullptr, 0};
			SwitchTasks tasks{};
			switchRoute(payload, sched, &tasks);
			if (sched.prev_pid >= 0 && sched.next_pid >= 0) {
				observe(sched.prev_pid, tasks.prev.comm);
				observe(sched.next_pid, tasks.next.comm);
			}
		} else {
			PrintedTask task{};
			const auto pid = wakeTarget(payload, &task);
			observe(pid, task.comm);
		}
	}
	for (const auto &[pid, name] : evidence)
		if (!name.ambiguous && !name.fullName.empty())
			input.tasks.at(pid) = name.fullName;
}

char *lineInfo(kshark_data_stream *stream, const kshark_entry *entry)
{
	const auto *record = recordAt(stream, entry);
	return record ? strdup(record->line.c_str()) : nullptr;
}

char *lineLatency(kshark_data_stream *stream, const kshark_entry *entry)
{
	const auto *record = recordAt(stream, entry);
	if (!record || record->latencyOffset == Text::npos)
		return nullptr;
	const auto flags = Text(record->line).substr(record->latencyOffset);
	return strndup(flags.data(), std::min(flags.size(), flags.find_first_of(" \t|")));
}

ssize_t loadEntries(kshark_data_stream *stream, kshark_context *context, kshark_entry ***output)
{
	const auto &records = data(stream).records;
	if (records.size() > std::numeric_limits<ssize_t>::max())
		return -EOVERFLOW;
	try {
		std::vector<kshark_entry *> lastOnCpu(stream->n_cpus);
		auto **rows = static_cast<kshark_entry **>(calloc(records.size(), sizeof(kshark_entry *)));
		if (!rows)
			return -ENOMEM;
		for (size_t index = 0; index < records.size(); ++index) {
			rows[index] = static_cast<kshark_entry *>(malloc(sizeof(kshark_entry)));
			if (!rows[index]) {
				while (index > 0)
					free(rows[--index]);
				free(rows);
				return -ENOMEM;
			}
			*rows[index] = records[index].entry;
			kshark_calib_entry(stream, rows[index]);
		}
		std::sort(rows, rows + records.size(), [](const auto *left, const auto *right) {
			return left->ts == right->ts ? left->offset < right->offset : left->ts < right->ts;
		});
		for (size_t index = 0; index < records.size(); ++index) {
			auto *row = rows[index];
			auto *&prior = lastOnCpu[row->cpu];
			if (prior)
				prior->next = row;
			prior = row;
		}
		kshark_filter_stream_entries(context, stream->stream_id, rows, records.size());
		*output = rows;
		return records.size();
	} catch (const std::bad_alloc &) {
		return -ENOMEM;
	}
}

} // namespace

bool kshark_text_read_call(kshark_data_stream *stream, const kshark_entry *entry, kshark_text_call *call)
{
	const auto *record = kshark_is_ftrace_text(stream) ? recordAt(stream, entry) : nullptr;
	if (!record || record->call.kind == KS_TEXT_CALL_NONE)
		return false;
	*call = record->call;
	return true;
}

bool kshark_text_read_call_details(kshark_data_stream *stream, const kshark_entry *entry, kshark_text_call_details *details)
{
	const auto *record = kshark_is_ftrace_text(stream) ? recordAt(stream, entry) : nullptr;
	if (!record || record->call.kind == KS_TEXT_CALL_NONE)
		return false;
	Header header{};
	const auto line = trim(record->line);
	if (!graphHeader(line, header) && !eventHeader(line, header))
		return false;
	*details = {{header.arguments.data(), header.arguments.size()},
		    {header.returnSite.data(), header.returnSite.size()},
		    {header.returnValue.data(), header.returnValue.size()}};
	return true;
}

const char *kshark_text_function_name(kshark_data_stream *stream, unsigned long long symbol_id)
{
	if (!symbol_id || !kshark_is_ftrace_text(stream))
		return nullptr;
	const auto &symbols = data(stream).symbols;
	return symbol_id <= symbols.size() ? symbols[symbol_id - 1].c_str() : nullptr;
}

const char *kshark_text_return_site(kshark_data_stream *stream, unsigned long long return_site_id)
{
	if (!return_site_id || !kshark_is_ftrace_text(stream))
		return nullptr;
	const auto &sites = data(stream).returnSites;
	return return_site_id <= sites.size() ? sites[return_site_id - 1].c_str() : nullptr;
}

const char *kshark_text_trace_clock(kshark_data_stream *stream, bool *conflicting)
{
	const auto *input = kshark_is_ftrace_text(stream) ? &data(stream) : nullptr;
	if (conflicting)
		*conflicting = input && input->conflictingClocks;
	return input && !input->conflictingClocks && !input->clock.empty() ? input->clock.c_str() : nullptr;
}

bool kshark_text_read_loss_summary(kshark_data_stream *stream, kshark_text_loss_summary *summary)
{
	if (!kshark_is_ftrace_text(stream) || !summary)
		return false;
	*summary = data(stream).loss;
	return true;
}

bool kshark_text_has_graph_columns(kshark_data_stream *stream)
{
	return kshark_is_ftrace_text(stream) && data(stream).hasGraphColumns;
}

int64_t kshark_text_leaf_end(kshark_data_stream *stream)
{
	if (!kshark_is_ftrace_text(stream))
		return INT64_MIN;
	const auto &input = data(stream);
	if (input.leafEnd == INT64_MIN)
		return INT64_MIN;
	const auto offset = stream->calib == kshark_offset_calib && stream->calib_array ? stream->calib_array[0] : 0;
	const auto end = input.leafEnd + offset;
	if (end <= INT64_MAX)
		return int64_t(end);
	int64_t validEnd = INT64_MIN;
	for (const auto &record : input.records) {
		if (record.call.kind != KS_TEXT_CALL_LEAF || record.call.duration_ns <= 0)
			continue;
		const auto candidate = __int128(record.entry.ts) + offset + record.call.duration_ns;
		if (candidate <= INT64_MAX)
			validEnd = std::max(validEnd, int64_t(candidate));
	}
	return validEnd;
}

static bool readScheduling(kshark_data_stream *stream, const kshark_entry *entry, kshark_text_sched *sched,
			   kshark_text_sched_fields *fields)
{
	const auto *record = kshark_is_ftrace_text(stream) ? recordAt(stream, entry) : nullptr;
	if (!record || !record->payloadSize || entry->event_id != record->entry.event_id)
		return false;
	const auto event = schedulerEvent(data(stream).events[record->entry.event_id]);
	const auto payload = trim(Text(record->line).substr(record->payloadOffset, record->payloadSize));
	*sched = {-1, -1, -1, -1, {}, record->call.context, nullptr, 0};
	const auto span = [](Text value) { return kshark_text_span{value.data(), value.size()}; };
	if (event == "sched_switch") {
		SwitchTasks tasks{};
		const auto state = switchRoute(payload, *sched, fields ? &tasks : nullptr);
		if (!state.empty() && state.size() < sizeof(sched->prev_state) &&
		    state.find_first_not_of("RSDTtZXxPKWNI+|") == Text::npos)
			std::copy(state.begin(), state.end(), sched->prev_state);
		if (fields) {
			fields->prev_comm = span(tasks.prev.comm);
			fields->next_comm = span(tasks.next.comm);
			fields->prev_prio = span(tasks.prev.priority);
			fields->next_prio = span(tasks.next.priority);
		}
		return sched->prev_pid >= 0 && sched->next_pid >= 0;
	}
	if (!isWakeEvent(event) && event != "sched_blocked_reason")
		return false;
	if (event == "sched_blocked_reason") {
		sched->target_pid = printedPid(payloadField(payload, "pid"));
		const auto caller = payloadField(payload, "caller");
		sched->caller = caller.data();
		sched->caller_size = caller.size();
		const auto io = payloadField(payload, "io_wait");
		sched->io_wait = printedPid(io.empty() ? payloadField(payload, "iowait") : io);
	} else {
		PrintedTask task{};
		int cpu = -1;
		sched->target_pid = wakeTarget(payload, fields ? &task : nullptr, fields ? &cpu : nullptr);
		if (fields) {
			fields->target_comm = span(task.comm);
			fields->target_prio = span(task.priority);
			if (cpu >= 0 && cpu <= INT16_MAX)
				fields->target_cpu = cpu;
		}
	}
	return sched->target_pid >= 0;
}

bool kshark_text_read_sched(kshark_data_stream *stream, const kshark_entry *entry, kshark_text_sched *sched)
{
	return readScheduling(stream, entry, sched, nullptr);
}

bool kshark_text_read_sched_fields(kshark_data_stream *stream, const kshark_entry *entry, kshark_text_sched_fields *fields)
{
	*fields = {};
	fields->target_cpu = -1;
	return readScheduling(stream, entry, &fields->route, fields);
}

int kshark_text_open(kshark_data_stream *stream)
{
	try {
		auto input = std::make_unique<Input>();
		const int result = readText(stream, *input);
		if (result < 0)
			return result;
		auto *methods = static_cast<kshark_generic_stream_interface *>(calloc(1, sizeof(kshark_generic_stream_interface)));
		if (!methods)
			return -ENOMEM;
		methods->type = KS_GENERIC_DATA_INTERFACE;
		methods->get_pid = [](kshark_data_stream *, const kshark_entry *entry) -> const int { return entry->pid; };
		methods->get_event_id = [](kshark_data_stream *, const kshark_entry *entry) -> const int { return entry->event_id; };
		methods->get_event_name = [](kshark_data_stream *source, const kshark_entry *entry) -> char * {
			if (entry->event_id == KS_EVENT_OVERFLOW)
				return strdup("missed_events");
			const auto &events = data(source).events;
			const size_t index = entry->event_id;
			return index < events.size() ? strdup(events[index].c_str()) : nullptr;
		};
		methods->find_event_id = [](kshark_data_stream *source, const char *name) {
			const auto &ids = data(source).eventIds;
			const auto event = ids.find(name);
			return event == ids.end() ? -ENOENT : event->second;
		};
		methods->get_all_event_ids = [](kshark_data_stream *source) -> int * {
			auto *ids = static_cast<int *>(calloc(source->n_events, sizeof(int)));
			if (ids)
				std::iota(ids, ids + source->n_events, 0);
			return ids;
		};
		methods->get_task = [](kshark_data_stream *source, const kshark_entry *entry) -> char * {
			const auto &tasks = data(source).tasks;
			const auto task = tasks.find(entry->pid);
			return task == tasks.end() ? nullptr : strdup(task->second.c_str());
		};
		methods->get_info = lineInfo;
		methods->aux_info = lineLatency;
		methods->dump_entry = lineInfo;
		methods->load_entries = loadEntries;
		stream->idle_pid = 0;
		stream->n_events = input->events.size();
		methods->handle = input.release();
		stream->interface = methods;
		kshark_set_data_format(stream->data_format, KS_FTRACE_TEXT_FORMAT);
		return 0;
	} catch (const std::bad_alloc &) {
		return -ENOMEM;
	}
}

int kshark_text_close(kshark_data_stream *stream)
{
	delete &data(stream);
	return 0;
}
