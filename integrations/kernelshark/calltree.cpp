#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <sys/stat.h>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include <QAbstractListModel>
#include <QAbstractProxyModel>
#include <QAbstractTableModel>
#include <QAction>
#include <QCache>
#include <QCheckBox>
#include <QComboBox>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCryptographicHash>
#include <QCursor>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QHash>
#include <QHeaderView>
#include <QHelpEvent>
#include <QItemSelectionModel>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QShortcut>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPaintEngine>
#include <QPaintEvent>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QRubberBand>
#include <QResizeEvent>
#include <QScreen>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QSettings>
#include <QSplitter>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QStyleOptionToolButton>
#include <QStringList>
#include <QTabBar>
#include <QTableView>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextDocument>
#include <QTextOption>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QVarLengthArray>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUrl>
#include <QVBoxLayout>
#include <QVector>
#include <QtEndian>
#include <QtMath>

#include "KsMainWindow.hpp"
#include "libkshark-tepdata.h"
#if __has_include("libkshark-text.h")
#include "libkshark-text.h"
#endif
#include "inline_pixel_hits.hpp"
#include "preset.hpp"
#include "process.hpp"
#include "range_analysis.hpp"
#include "report.hpp"
#include "symbol_label.hpp"
#include "trace_time.hpp"

extern "C" {
#include <event-parse.h>
#include <trace-cmd.h>
}

namespace {
constexpr auto dockName = "funcgraph-call-tree";
constexpr ssize_t rowLimit = 50000;
constexpr ssize_t contextRows = 4096;
constexpr int itemLimit = 5000;
constexpr int treeBudgetMs = 4;
constexpr int treeBatchRows = 64;
constexpr ssize_t treeScanRowsPerTick = 16384;
constexpr size_t callRangeBlock = 256;
constexpr int entryRole = Qt::UserRole;
constexpr int exitRole = Qt::UserRole + 1;
constexpr int completeCallRole = Qt::UserRole + 2;
enum CallTreeColumn { functionColumn, durationColumn, pidColumn, entryCpuColumn, entryTimeColumn };
enum Scope { Task, Cpu, All };
struct CallTreeTarget { int stream, pid, cpu; };
using TraceRange = std::pair<int64_t, int64_t>;
enum class FunctionEndpoint { None, Entry, Return };
enum CallContext : uint8_t { TaskContext, SoftIrq, HardIrq, Nmi, UnknownContext };
enum RescheduleEndpoint : uint8_t { EntryReschedule = 1, ReturnReschedule = 2 };
constexpr unsigned int irqsOffFlag = 0x01, hardIrqFlag = 0x08, softIrqFlag = 0x10, nmiFlag = 0x40;
constexpr unsigned int ambiguousReschedFlag = 0x02, needReschedFlag = 0x04, preemptReschedFlag = 0x20;

QString traceTimestamp(int64_t time)
{
    return fg::traceSeconds(time) + QStringLiteral(" s");
}

int64_t streamClockOffset(const kshark_data_stream &recording)
{
    return recording.calib_array && recording.calib_array_size > 0 ? recording.calib_array[0] : 0;
}

TraceRange shiftViewRange(TraceRange range, __int128 offset)
{
    const auto delta = std::clamp(offset, __int128(INT64_MIN) - range.first, __int128(INT64_MAX) - range.second);
    return {int64_t(range.first + delta), int64_t(range.second + delta)};
}

int64_t timelineColumn(const kshark_trace_histo *histo, int64_t width, int64_t time)
{
    if (time <= histo->min)
        return 0;
    if (time >= histo->max)
        return width - 1;
    return std::min(ksmodel_time_to_bin(histo, time), width - 1);
}

QString traceDuration(int64_t duration)
{
    if (duration < 1000)
        return QStringLiteral("%1 ns").arg(duration);
    if (duration < 1000000)
        return QStringLiteral("%1 µs").arg(duration / 1000.0, 0, 'f', 3);
    if (duration < 1000000000)
        return QStringLiteral("%1 ms").arg(duration / 1000000.0, 0, 'f', 3);
    return QStringLiteral("%1 s").arg(duration / 1000000000.0, 0, 'f', 3);
}

bool hasRescheduleRequest(unsigned long long flags)
{
    return flags <= 0xff && (flags & (needReschedFlag | preemptReschedFlag));
}

struct SchedulingSample {
    std::optional<unsigned int> flags, preemptDepth;
    unsigned int printedFlags = 0, printedMask = 0;
};

#ifdef KS_FTRACE_TEXT_FORMAT
SchedulingSample schedulingSample(const kshark_text_call &call)
{
    SchedulingSample sample;
    const auto *marks = call.latency;
    if (!marks[0])
        return sample;
    const bool kernel = call.latency_format == KS_TEXT_LATENCY_FTRACE;
    const auto set = [&](unsigned int flag, bool value) {
        sample.printedMask |= flag;
        if (value)
            sample.printedFlags |= flag;
    };
    if (marks[0] != 'X')
        set(irqsOffFlag, marks[0] == 'd' || marks[0] == 'D');
    if (marks[2] != '?') {
        const bool nmi = marks[2] == 'z' || marks[2] == 'Z';
        set(hardIrqFlag, marks[2] == 'h' || marks[2] == 'H' || marks[2] == 'Z');
        if (!nmi)
            set(softIrqFlag, marks[2] == 's' || marks[2] == 'H');
        if (nmi || kernel)
            set(nmiFlag, nmi);
    }
    set(needReschedFlag, std::strchr("BNbn", marks[1]) != nullptr);
    if (kernel || std::strchr("Bbnpl", marks[1]))
        set(preemptReschedFlag, std::strchr("BNLp", marks[1]) != nullptr);
    const char depth = marks[3];
    sample.preemptDepth = depth == '.' ? 0 : depth <= '9' ? depth - '0' : depth - 'a' + 10;
    return sample;
}
#endif

struct CallNumberField {
    int offset = -1, size = 0;

    static CallNumberField from(const tep_format_field *field)
    {
        if (!field || field->offset < 0)
            return {};
        switch (field->size) {
        case 1: case 2: case 4: case 8:
            return {field->offset, field->size};
        default:
            return {};
        }
    }

    template <typename Word, bool BigEndian>
    static Word number(const void *bytes)
    {
        if constexpr (BigEndian)
            return qFromBigEndian<Word>(bytes);
        else
            return qFromLittleEndian<Word>(bytes);
    }

    template <bool BigEndian>
    bool read(const tep_record *record, unsigned long long &value) const
    {
        if (offset < 0 || record->size < size || offset > record->size - size)
            return false;
        const auto *bytes = static_cast<const unsigned char *>(record->data) + offset;
        switch (size) {
        case 1: value = *bytes; return true;
        case 2: value = number<quint16, BigEndian>(bytes); return true;
        case 4: value = number<quint32, BigEndian>(bytes); return true;
        case 8: value = number<quint64, BigEndian>(bytes); return true;
        default: return false;
        }
    }
};

struct CallFields {
    CallNumberField func, depth, flags, overrun, calltime, rettime, retaddr;
};

struct StreamEvents {
    kshark_data_stream *stream = nullptr;
    tep_handle *tep = nullptr;
    bool bigEndian = false, text = false;
    int entry = -1, retaddrEntry = -1, exit = -1;
    CallFields entryFields, retaddrFields, exitFields;

    FunctionEndpoint functionEndpoint(int eventId) const
    {
        if (eventId < 0)
            return FunctionEndpoint::None;
        if (eventId == entry || eventId == retaddrEntry)
            return FunctionEndpoint::Entry;
        return eventId == exit ? FunctionEndpoint::Return : FunctionEndpoint::None;
    }
};

struct Call {
    ssize_t entry, exit = -1;
    unsigned long long address, duration = 0;
    int depth, parent, recordedRootDepth;
    bool hasDuration = false;
    CallContext context = UnknownContext;
    uint8_t rescheduleSamples = 0;
    bool contextInferred = false;
};

struct RescheduleReference {
    uint32_t callIndex : 31;
    uint32_t returning : 1;
};

struct CallBlock {
    ssize_t lastReturn = -1;
    int64_t lastFoldedEnd = INT64_MIN;
    uint64_t symbolLow = 0, symbolHigh = 0;

    bool endsBefore(ssize_t row, int64_t time) const
    {
        return lastReturn < row && lastFoldedEnd < time;
    }

    void addSymbol(uint32_t hash)
    {
        symbolLow |= uint64_t(1) << (hash & 63);
        symbolHigh |= uint64_t(1) << ((hash >> 16) & 63);
    }

    bool mayContainSymbol(uint32_t hash) const
    {
        return ((symbolLow >> (hash & 63)) & (symbolHigh >> ((hash >> 16) & 63)) & 1) != 0;
    }
};

struct Scan {
    std::vector<Call> calls;
    std::vector<unsigned long long> inlineReturnSites;
    std::vector<CallBlock> blocks;
    std::vector<int> returnOrder;
    std::vector<int> completeRoots;
    std::vector<RescheduleReference> rescheduleOrder;
    QHash<int, StreamEvents> streams;
    int incomplete = 0;
    bool lost = false;
    bool callRecordsMaterialized = true;
};

#ifdef KS_HAS_TASK_TRACK_EXTENSION
const Scan *indexedTaskCalls(KsMainWindow *window, int stream, int pid);
std::optional<CallTreeTarget> timelineCallTreeTarget(KsMainWindow *window);
void previewTimelineCall(KsMainWindow *window, ssize_t entry);
const Call *callAt(const Scan &scan, ssize_t row);

const Call *callReturningAt(const Scan &scan, ssize_t row)
{
    const auto found = std::lower_bound(scan.returnOrder.cbegin(), scan.returnOrder.cend(), row,
        [&scan](int index, ssize_t target) { return scan.calls[index].exit < target; });
    if (found == scan.returnOrder.cend())
        return nullptr;
    const auto &call = scan.calls[*found];
    return call.exit == row ? &call : nullptr;
}

struct PageReading {
    size_t page;
    int scroll;
};

struct SourcePosition {
    int character, top, horizontal;
};

struct SourceExcerpt {
    bool definition = false;
    int inlineFrame = -1;
};

struct SourceReading {
    SourcePosition position;
    SourceExcerpt excerpt;
    QByteArray digest;
    QVariant preset;
    quint64 generation;
};

struct WaitReading {
    std::optional<int> summary, events;
};

struct WakeRequestReading {
    struct OriginTabs { QString page, overviewPage; };
    std::vector<ssize_t> pageStarts;
    int scroll = 0;
    std::optional<std::pair<ssize_t, int>> followed;
    std::optional<OriginTabs> originTabs;
};

struct DetailsReading {
    QString page, overviewPage;
    std::optional<PageReading> stack, callees;
    std::optional<SourceReading> source;
    WaitReading wait;
    WakeRequestReading wakeRequests;
};

#ifdef KS_HAS_TRACE_DETAILS
void inspectTimelineCall(KsMainWindow *window, ssize_t entry, ssize_t row, QWidget *origin, QWidget *focus);
void followTimelineCall(KsMainWindow *window, ssize_t row, bool revealLane);
#endif
#endif

ssize_t originalSelectedEvent(KsMainWindow *window)
{
#ifdef KS_HAS_TRACE_DETAILS_NAVIGATION
    return window->viewPtr()->originalSelectedRow();
#else
    return window->viewPtr()->selectedRow();
#endif
}

#ifdef KS_HAS_RETURN_TO_EVENT
class EventReturn {
public:
    EventReturn() = default;
    EventReturn(KsMainWindow *window, ssize_t row, [[maybe_unused]] QDialog *reader = nullptr) : row(row)
    {
#ifdef KS_HAS_EVENT_RETURN_SCROLL
        if (row >= 0 && window->viewPtr()->isVisible())
            scroll = window->eventScroll();
#endif
#ifdef KS_HAS_EVENT_FIELDS_RETURN
        if (scroll && reader)
            fields = window->viewPtr()->eventFieldsReading(reader);
#endif
    }

    void offer(KsMainWindow *window, QWidget *destination) const
    {
        if (row < 0)
            return;
#ifdef KS_HAS_EVENT_FIELDS_RETURN
        if (fields && scroll) {
            window->offerReturnToEventFields(row, destination, *scroll, *fields);
            return;
        }
#endif
#ifdef KS_HAS_EVENT_RETURN_SCROLL
        if (scroll) {
            window->offerReturnToEvent(row, destination, *scroll);
            return;
        }
#endif
        window->offerReturnToEvent(row, destination);
    }

    template <typename MapRow>
    void remapRows(MapRow mapRow)
    {
        if (row >= 0)
            row = mapRow(row);
#ifdef KS_HAS_EVENT_RETURN_SCROLL
        if (scroll && scroll->top >= 0)
            scroll->top = mapRow(scroll->top);
#endif
    }

private:
    ssize_t row = -1;
#ifdef KS_HAS_EVENT_RETURN_SCROLL
    std::optional<KsMainWindow::EventScroll> scroll;
#endif
#ifdef KS_HAS_EVENT_FIELDS_RETURN
    std::optional<KsTraceViewer::EventFieldsReading> fields;
#endif
};
#endif

ssize_t activeMarkerRow(KsDualMarkerSM *markers)
{
    return markers->getState() == DualMarkerState::A ? markers->markerAPos() : markers->markerBPos();
}

template <typename Select>
void watchMarkerSelection(KsDualMarkerSM *markers, QObject *owner, ssize_t &observed, Select select)
{
    observed = activeMarkerRow(markers);
    const auto follow = [markers, &observed, select](bool activate) {
        const auto row = activeMarkerRow(markers);
        const bool changed = std::exchange(observed, row) != row;
        if (activate || (changed && row >= 0))
            select(row);
    };
    QObject::connect(markers, &KsDualMarkerSM::markersChanged, owner, [follow] { follow(false); });
    QObject::connect(markers, &KsDualMarkerSM::markSwitchForView, owner, [follow] { follow(true); });
    QObject::connect(markers, &KsDualMarkerSM::updateView, owner, [follow](size_t, bool mark) {
        if (mark)
            follow(true);
    });
}

void selectOriginalEvent(KsMainWindow *window, ssize_t row)
{
#ifdef KS_HAS_VIEWPORT_NEUTRAL_SELECTION
    window->selectTraceRow(row);
#else
    window->revealTraceRow(row);
#endif
}

struct TraceStreamLabel {
    QString title, tooltip;
};

TraceStreamLabel traceStreamLabel(int id, kshark_data_stream *stream)
{
    auto label = QStringLiteral("Stream %1").arg(id);
    if (!stream || !stream->file)
        return {label, label};
    const auto path = QFile::decodeName(stream->file);
    label += QStringLiteral(" · ") + QFileInfo(path).fileName();
    auto tooltip = path;
    if (kshark_is_tep(stream) && !kshark_tep_is_top_stream(stream) && stream->name) {
        const auto buffer = QString::fromLocal8Bit(stream->name);
        label += QStringLiteral(" / ") + buffer;
        tooltip += QStringLiteral(" / ") + buffer;
    }
    return {label, tooltip};
}

bool supportsEventCounts(kshark_data_stream *stream)
{
#ifdef KS_FTRACE_TEXT_FORMAT
    if (kshark_is_ftrace_text(stream))
        return true;
#endif
    return stream && kshark_is_tep(stream);
}

#ifdef KS_HAS_TASK_TRACK_EXTENSION
struct TextTraceClock {
    QString label, crossCpuWarning;
};

TextTraceClock recordedTextClock([[maybe_unused]] int streamId)
{
#ifdef KS_HAS_FTRACE_TEXT_CLOCK
    kshark_context *context = nullptr;
    auto *stream = kshark_instance(&context) ? kshark_get_data_stream(context, streamId) : nullptr;
    if (kshark_is_ftrace_text(stream)) {
        bool conflicting = false;
        const auto *clock = kshark_text_trace_clock(stream, &conflicting);
        if (conflicting)
            return {QStringLiteral("conflicting headers"), QStringLiteral("Conflicting trace clock headers make cross-CPU timestamp differences unverified.")};
        if (!clock)
            return {QStringLiteral("not declared in text"), {}};
        if (strcmp(clock, "local") == 0)
            return {QStringLiteral("local"), QStringLiteral("The local trace clock may not be synchronized across CPUs.")};
        return {QString::fromLatin1(clock), {}};
    }
#endif
    return {};
}

QStringList unpositionedTextLoss([[maybe_unused]] int streamId)
{
    QStringList warnings;
#ifdef KS_HAS_FTRACE_TEXT_LOSS_SUMMARY
    kshark_context *context = nullptr;
    auto *stream = kshark_instance(&context) ? kshark_get_data_stream(context, streamId) : nullptr;
    kshark_text_loss_summary loss{};
    if (kshark_text_read_loss_summary(stream, &loss)) {
        if (loss.buffer_overwrites)
            warnings << QStringLiteral("Ring buffer overwrites reported by the recording header: at least %1. Their position is unknown.")
                .arg(qulonglong(loss.buffer_overwrites));
        if (loss.unplaced_markers)
            warnings << QStringLiteral("Unplaced loss markers: %1 across %2 CPU(s). No later timestamped record on those CPUs.")
                .arg(qulonglong(loss.unplaced_markers)).arg(qulonglong(loss.unplaced_cpus));
    }
#endif
    return warnings;
}
#endif

StreamEvents streamEvents(kshark_context *context, int id)
{
    StreamEvents result;
    auto *stream = kshark_get_data_stream(context, id);
    if (!stream)
        return result;
#ifdef KS_FTRACE_TEXT_FORMAT
    if (kshark_is_ftrace_text(stream)) {
        result.stream = stream;
        result.text = true;
        const auto idOf = [stream](const char *name) {
            const int id = kshark_find_event_id(stream, name);
            return id >= 0 ? id : kshark_find_event_id(stream, (QByteArray("ftrace:") + name).constData());
        };
        result.entry = idOf("funcgraph_entry");
        result.retaddrEntry = idOf("fgraph_retaddr_entry");
        result.exit = idOf("funcgraph_exit");
        return result;
    }
#endif
    if (!kshark_is_tep(stream))
        return result;
    result.stream = stream;
    result.tep = kshark_get_tep(stream);
    if (!result.tep)
        return result;
    result.bigEndian = tep_is_file_bigendian(result.tep);
    auto load = [&result](const char *name, int &id, CallFields &layout, bool returning) {
        auto *event = tep_find_event_by_name(result.tep, "ftrace", name);
        if (!event)
            return;
        id = event->id;
        layout.func = CallNumberField::from(tep_find_field(event, "func"));
        layout.depth = CallNumberField::from(tep_find_field(event, "depth"));
        layout.flags = CallNumberField::from(tep_find_common_field(event, "common_flags"));
        if (returning) {
            layout.overrun = CallNumberField::from(tep_find_field(event, "overrun"));
            layout.calltime = CallNumberField::from(tep_find_field(event, "calltime"));
            layout.rettime = CallNumberField::from(tep_find_field(event, "rettime"));
        } else
            layout.retaddr = CallNumberField::from(tep_find_field(event, "retaddr"));
    };
    load("funcgraph_entry", result.entry, result.entryFields, false);
    load("fgraph_retaddr_entry", result.retaddrEntry, result.retaddrFields, false);
    load("funcgraph_exit", result.exit, result.exitFields, true);
    return result;
}

bool field(tep_format_field *format, const tep_record *record, unsigned long long &value)
{
    return format && format->offset >= 0 && format->size > 0 && format->size <= 8 &&
           format->offset <= record->size - format->size &&
           tep_read_number_field(format, record->data, &value) == 0;
}

bool field(tep_event *event, const tep_record *record, const char *name, unsigned long long &value)
{
    return field(tep_find_field(event, name), record, value);
}

SchedulingSample schedulingSample(tep_event *event, const tep_record *record)
{
    SchedulingSample sample;
    unsigned long long value;
    if (field(tep_find_common_field(event, "common_flags"), record, value) && value <= 0xff)
        sample.flags = value;
    if (field(tep_find_common_field(event, "common_preempt_count"), record, value) && value <= 0xff)
        sample.preemptDepth = value & 0xf;
    return sample;
}

QString functionName(tep_handle *tep, unsigned long long address)
{
    const char *symbol = tep ? tep_find_function(tep, address) : nullptr;
    return symbol ? QString::fromLocal8Bit(symbol) : QStringLiteral("0x%1").arg(address, 0, 16);
}

QString functionName(const StreamEvents &stream, unsigned long long address)
{
#ifdef KS_FTRACE_TEXT_FORMAT
    if (stream.text) {
        const auto *name = kshark_text_function_name(stream.stream, address);
        return name ? QString::fromLocal8Bit(name) : QStringLiteral("Unknown function");
    }
#endif
    return functionName(stream.tep, address);
}

int64_t callEndTime(const Call &call, kshark_entry *const *rows)
{
    const auto timestamp = rows[call.exit]->ts;
    if (call.entry == call.exit && call.hasDuration && __int128(timestamp) + call.duration <= INT64_MAX)
        return timestamp + int64_t(call.duration);
    return timestamp;
}

bool completedCallEndsBefore(const Call &call, kshark_entry *const *rows, ssize_t row, int64_t time)
{
    return call.exit >= 0 && call.exit < row &&
        (call.entry != call.exit || !call.hasDuration || callEndTime(call, rows) < time);
}

class InputLock {
public:
    explicit InputLock(pthread_mutex_t &mutex) : mutex(mutex) { pthread_mutex_lock(&mutex); }
    ~InputLock() { pthread_mutex_unlock(&mutex); }
    InputLock(const InputLock &) = delete;
    InputLock &operator=(const InputLock &) = delete;
private:
    pthread_mutex_t &mutex;
};

using TraceRecord = std::unique_ptr<tep_record, decltype(&tracecmd_free_record)>;

TraceRecord readExactRecordLocked(kshark_data_stream *stream, const kshark_entry *entry)
{
    auto *input = kshark_get_tep_input(stream);
    TraceRecord record(nullptr, &tracecmd_free_record);
    if (!input)
        return record;
    const auto matches = [&] {
        return record && record->offset == entry->offset && record->cpu == entry->cpu;
    };
    if (entry->cpu >= 0 && entry->cpu < stream->n_cpus) {
        constexpr int maxSequentialRecords = 8;
        constexpr unsigned maxSequentialBytes = 256;
        for (int attempt = 0; attempt < maxSequentialRecords; ++attempt) {
            record.reset(tracecmd_read_data(input, entry->cpu));
            if (matches())
                return record;
            if (!record || record->cpu != entry->cpu || record->offset >= entry->offset ||
                entry->offset - record->offset > maxSequentialBytes)
                break;
        }
        record.reset();
    }
    record.reset(tracecmd_read_at(input, entry->offset, nullptr));
    if (!matches())
        record.reset();
    return record;
}

QPair<int, int> callTaskKey(const kshark_entry *entry)
{
    return qMakePair(int(entry->stream_id), entry->pid ? entry->pid : -1 - entry->cpu);
}

struct DecodedCallRecord {
    static constexpr uint16_t missingFlags = 0x100;
    unsigned long long address = 0, duration = 0, returnSite = 0;
    int depth = -1;
    uint16_t flags = missingFlags;
    CallContext textContext = UnknownContext;
    bool overrun = false, hasDuration = false, leaf = false, textReschedule = false, contextInferred = false;

    bool rescheduleRequested() const { return textReschedule || hasRescheduleRequest(flags); }
};

template <bool BigEndian>
DecodedCallRecord decodeCallFields(const CallFields &layout, const tep_record *record, bool returning)
{
    DecodedCallRecord decoded;
    unsigned long long depth;
    if (!layout.func.read<BigEndian>(record, decoded.address) || !layout.depth.read<BigEndian>(record, depth) ||
        depth > std::numeric_limits<int>::max())
        return decoded;
    decoded.depth = int(depth);
    unsigned long long flags;
    if (layout.flags.read<BigEndian>(record, flags) && flags <= 0xff)
        decoded.flags = uint16_t(flags);
    if (returning) {
        unsigned long long overrun, start, finish;
        decoded.overrun = layout.overrun.read<BigEndian>(record, overrun) && overrun;
        if (layout.calltime.read<BigEndian>(record, start) && layout.rettime.read<BigEndian>(record, finish) && finish >= start) {
            decoded.hasDuration = true;
            decoded.duration = finish - start;
        }
    } else
        layout.retaddr.read<BigEndian>(record, decoded.returnSite);
    return decoded;
}

DecodedCallRecord decodeCallRecordLocked(const StreamEvents &stream, const CallFields &layout, const kshark_entry *entry, bool returning)
{
#ifdef KS_FTRACE_TEXT_FORMAT
    if (stream.text) {
        kshark_text_call call{};
        if (!kshark_text_read_call(stream.stream, entry, &call) || returning != (call.kind == KS_TEXT_CALL_RETURN))
            return {};
        DecodedCallRecord decoded;
        decoded.address = call.symbol_id;
        decoded.returnSite = call.return_site_id;
        decoded.depth = call.depth;
        switch (call.context) {
        case KS_TEXT_CONTEXT_TASK: decoded.textContext = TaskContext; break;
        case KS_TEXT_CONTEXT_SOFTIRQ: decoded.textContext = SoftIrq; break;
        case KS_TEXT_CONTEXT_HARDIRQ: decoded.textContext = HardIrq; break;
        case KS_TEXT_CONTEXT_NMI: decoded.textContext = Nmi; break;
        case KS_TEXT_CONTEXT_UNKNOWN: break;
        }
        decoded.leaf = call.kind == KS_TEXT_CALL_LEAF;
        decoded.contextInferred = call.context_inferred;
        decoded.textReschedule = hasRescheduleRequest(schedulingSample(call).printedFlags);
        decoded.hasDuration = call.duration_ns >= 0;
        if (decoded.hasDuration)
            decoded.duration = call.duration_ns;
        return decoded;
    }
#endif
    const auto record = readExactRecordLocked(stream.stream, entry);
    if (!record || tep_data_type(stream.tep, record.get()) != entry->event_id)
        return {};
    return stream.bigEndian ? decodeCallFields<true>(layout, record.get(), returning)
                            : decodeCallFields<false>(layout, record.get(), returning);
}

DecodedCallRecord decodeCallRecord(const StreamEvents &stream, const CallFields &layout, const kshark_entry *entry, bool returning)
{
    if (stream.text)
        return decodeCallRecordLocked(stream, layout, entry, returning);
    InputLock lock(stream.stream->input_mutex);
    return decodeCallRecordLocked(stream, layout, entry, returning);
}

#ifdef KS_HAS_TASK_TRACK_EXTENSION
struct CallEndpointLookup {
    ssize_t row, next;
    StreamEvents events;
    bool returning;
    DecodedCallRecord selected;
    std::optional<Call> call;

    static std::optional<CallEndpointLookup> begin(ssize_t row, const kshark_entry *target)
    {
        kshark_context *context = nullptr;
        if (target->pid <= 0 || !kshark_instance(&context))
            return {};
        const auto events = streamEvents(context, target->stream_id);
        const auto endpoint = events.functionEndpoint(target->event_id);
        if (!events.stream || endpoint == FunctionEndpoint::None)
            return {};
        const bool returning = endpoint == FunctionEndpoint::Return;
        const auto record = endpointRecord(events, target, returning);
        if (record.depth < 0)
            return {};
        auto lookup = CallEndpointLookup{row, row + (returning ? -1 : 1), events, returning, record, {}};
        if (record.leaf) {
            lookup.next = -1;
            lookup.call = Call{row, row, record.address, record.duration, record.depth, -1, record.depth, record.hasDuration};
        }
        return lookup;
    }

    bool advance(kshark_entry **rows, ssize_t size, std::optional<int64_t> boundary = {}, bool before = false)
    {
        const auto *target = rows[row];
        QElapsedTimer budget;
        budget.start();
        for (ssize_t scanned = 0; next >= 0 && next < size && scanned < treeScanRowsPerTick; ++scanned) {
            if (scanned % treeBatchRows == 0 && budget.hasExpired(treeBudgetMs))
                break;
            const auto other = next;
            next += returning ? -1 : 1;
            const auto *candidate = rows[other];
            if ((boundary && (before ? candidate->ts >= *boundary : candidate->ts <= *boundary)) ||
                (candidate->stream_id == target->stream_id && candidate->event_id == KS_EVENT_OVERFLOW)) {
                next = -1;
                break;
            }
            if (candidate->stream_id != target->stream_id || candidate->pid != target->pid)
                continue;
            const auto endpoint = events.functionEndpoint(candidate->event_id);
            if (endpoint == FunctionEndpoint::None)
                continue;
            const bool candidateReturns = endpoint == FunctionEndpoint::Return;
            const auto record = endpointRecord(events, candidate, candidateReturns);
            if (record.depth > selected.depth)
                continue;
            next = -1;
            if (record.depth == selected.depth && candidateReturns != returning && !record.leaf &&
                (record.address == selected.address || (events.text && (!record.address || !selected.address)))) {
                const auto &exit = candidateReturns ? record : selected;
                call = Call{returning ? other : row, returning ? row : other,
                            candidateReturns ? selected.address : record.address,
                            exit.duration, record.depth, -1, record.depth, exit.hasDuration};
            }
            break;
        }
        return next >= 0 && next < size;
    }

private:
    static DecodedCallRecord endpointRecord(const StreamEvents &events, const kshark_entry *entry, bool returning)
    {
        const auto &fields = returning ? events.exitFields :
                             entry->event_id == events.entry ? events.entryFields : events.retaddrFields;
        return decodeCallRecord(events, fields, entry, returning);
    }
};
#endif

class CallRecordCache {
public:
    bool prepare(ssize_t rows)
    {
        if (records.empty() && rows >= treeScanRowsPerTick)
            records.resize(capacity);
        return !records.empty();
    }

    DecodedCallRecord read(const StreamEvents &stream, const CallFields &layout, const kshark_entry *entry,
                           ssize_t row, bool returning)
    {
        auto &slot = records[size_t(row) % capacity];
        if (slot.row == row)
            return slot.record;
        const auto record = decodeCallRecord(stream, layout, entry, returning);
        if (record.depth >= 0)
            slot = {row, record};
        return record;
    }

private:
    static constexpr size_t capacity = rowLimit + 2 * contextRows;
    struct Slot {
        ssize_t row = -1;
        DecodedCallRecord record;
    };
    std::vector<Slot> records;
};

class CallScanner {
public:
    explicit CallScanner(CallRecordCache *records = nullptr) : records(records) { kshark_instance(&context); }
#ifdef KS_HAS_TASK_TRACK_EXTENSION
    CallScanner(int streamId, int pid) : CallScanner()
    {
        taskPid = pid;
        if (context) {
            taskStream = streamEvents(context, streamId);
            result.streams.insert(streamId, taskStream);
        }
    }

    void readTask(const kshark_entry *entry, ssize_t row, bool inputLocked = false)
    {
        if (entry->event_id == KS_EVENT_OVERFLOW) {
            result.lost = true;
            taskStack.clear();
        } else if (result.callRecordsMaterialized && entry->pid == taskPid && entry->event_id >= 0 && taskStream.stream) {
            decode(taskStream, taskStack, entry, row, true, true, inputLocked);
        }
    }

    void readTaskBatch(kshark_entry *const *rows, ssize_t begin, ssize_t end, int streamId)
    {
        const auto readRows = [&](bool inputLocked) {
            for (auto row = begin; row < end; ++row) {
                if (rows[row]->stream_id == streamId)
                    readTask(rows[row], row, inputLocked);
            }
        };
        if (taskStream.tep && result.callRecordsMaterialized) {
            InputLock lock(taskStream.stream->input_mutex);
            readRows(true);
        } else {
            readRows(false);
        }
    }

#endif
    void read(const kshark_entry *entry, ssize_t row, bool inRange, Scope scope, const std::optional<CallTreeTarget> &target,
              std::optional<int64_t> foldedMinEnd = {});
    Scan result;

private:
    void decode(const StreamEvents &stream, QVector<int> &stack, const kshark_entry *entry, ssize_t row,
                bool inRange, bool indexTask = false, bool inputLocked = false, std::optional<int64_t> foldedMinEnd = {});
    CallRecordCache *records;
    kshark_context *context = nullptr;
    QHash<QPair<int, int>, QVector<int>> stacks;
#ifdef KS_HAS_TASK_TRACK_EXTENSION
    int taskPid = -1;
    StreamEvents taskStream;
    QVector<int> taskStack;
#endif
};

void CallScanner::read(const kshark_entry *entry, ssize_t row, bool inRange, Scope scope, const std::optional<CallTreeTarget> &target,
                       std::optional<int64_t> foldedMinEnd)
{
    if (!context || (target && entry->stream_id != target->stream))
        return;
    if (entry->event_id == KS_EVENT_OVERFLOW) {
        if (foldedMinEnd)
            return;
        result.lost = true;
        for (auto stack = stacks.begin(); stack != stacks.end(); ++stack)
            if (stack.key().first == entry->stream_id)
                stack.value().clear();
        return;
    }
    if (entry->event_id < 0 || (target && scope == Task &&
        (entry->pid != target->pid || (entry->pid == 0 && entry->cpu != target->cpu))))
        return;
    auto stream = result.streams.find(entry->stream_id);
    if (stream == result.streams.end())
        stream = result.streams.insert(entry->stream_id, streamEvents(context, entry->stream_id));
    if (!stream->stream || (foldedMinEnd && !stream->text) || (entry->event_id != stream->exit && entry->event_id != stream->entry &&
                         entry->event_id != stream->retaddrEntry))
        return;
    decode(*stream, stacks[callTaskKey(entry)], entry, row, inRange, false, false, foldedMinEnd);
}

void CallScanner::decode(const StreamEvents &stream, QVector<int> &stack, const kshark_entry *entry, ssize_t row,
                         bool inRange, bool indexTask, bool inputLocked, std::optional<int64_t> foldedMinEnd)
{
    const bool returning = entry->event_id == stream.exit;
    const auto *layout = returning ? &stream.exitFields : entry->event_id == stream.entry ? &stream.entryFields
        : entry->event_id == stream.retaddrEntry ? &stream.retaddrFields : nullptr;
    if (!layout)
        return;
    const auto record = inputLocked ? decodeCallRecordLocked(stream, *layout, entry, returning)
        : records ? records->read(stream, *layout, entry, row, returning)
                  : decodeCallRecord(stream, *layout, entry, returning);
    if (foldedMinEnd) {
        const auto end = __int128(entry->ts) + record.duration;
        if (!record.leaf || !record.hasDuration || record.duration == 0 || end > INT64_MAX || end < *foldedMinEnd)
            return;
    }
    const int depth = record.depth;
    if (depth < 0) {
        stack.clear();
        result.incomplete += inRange;
        return;
    }
    while (!stack.isEmpty() && (result.calls[stack.last()].depth > depth ||
           (!returning && result.calls[stack.last()].depth == depth)))
        stack.removeLast();
    if (!returning) {
        const int parent = !stack.isEmpty() && result.calls[stack.last()].depth == depth - 1 ? stack.last() : -1;
        const auto callIndex = int(result.calls.size());
        if (!record.leaf)
            stack.append(callIndex);
        const auto flags = record.flags;
        const auto context = flags == DecodedCallRecord::missingFlags
            ? record.textContext : flags & nmiFlag ? Nmi : flags & hardIrqFlag ? HardIrq : flags & softIrqFlag ? SoftIrq : TaskContext;
        const uint8_t sample = record.rescheduleRequested() ? EntryReschedule : 0;
        const int recordedRootDepth = parent >= 0 ? result.calls[parent].recordedRootDepth : depth;
        result.calls.push_back({row, record.leaf ? row : -1, record.address, record.leaf ? record.duration : 0,
                                depth, parent, recordedRootDepth, record.leaf && record.hasDuration, context, sample,
                                record.contextInferred});
        if (indexTask && (record.returnSite || !result.inlineReturnSites.empty())) {
            if (result.inlineReturnSites.empty())
                result.inlineReturnSites.resize(result.calls.size() - 1);
            result.inlineReturnSites.push_back(record.returnSite);
        }
        if (indexTask && sample)
            result.rescheduleOrder.push_back({uint32_t(callIndex), 0});
        return;
    }
    if (stack.isEmpty() || result.calls[stack.last()].depth != depth) {
        result.incomplete += inRange;
        return;
    }
    const int callIndex = stack.takeLast();
    auto &call = result.calls[callIndex];
    if (call.address != record.address && !(stream.text && !record.address)) {
        result.incomplete += inRange;
        return;
    }
    call.exit = row;
    if (indexTask)
        result.returnOrder.push_back(callIndex);
    if (record.rescheduleRequested()) {
        call.rescheduleSamples |= ReturnReschedule;
        if (indexTask)
            result.rescheduleOrder.push_back({uint32_t(callIndex), 1});
    }
    if (inRange && record.overrun)
        ++result.incomplete;
    call.hasDuration = record.hasDuration;
    call.duration = record.duration;
}

#ifdef KS_HAS_TRACE_DETAILS
using CallTreePanel = QWidget;
#else
using CallTreePanel = QDockWidget;
#endif

class CallTreeItem final : public QTreeWidgetItem {
public:
    CallTreeItem(const Call &call, const kshark_entry &event, QString name)
        : name(std::move(name)), entry(call.entry), exit(call.exit),
          timestamp(event.ts), duration(call.duration), pid(event.pid), cpu(event.cpu), hasDuration(call.hasDuration)
    {}

    QVariant data(int column, int role) const override
    {
        if (column == functionColumn && role == entryRole)
            return QVariant::fromValue(qlonglong(entry));
        if (column == functionColumn && role == exitRole)
            return exit >= 0 && exit != entry ? QVariant::fromValue(qlonglong(exit)) : QVariant();
        if (column == functionColumn && role == completeCallRole)
            return exit >= 0;
        if (role != Qt::DisplayRole && role != Qt::EditRole)
            return QTreeWidgetItem::data(column, role);
        if (column == functionColumn)
            return name;
        if (column < durationColumn || column > entryTimeColumn)
            return {};
        auto &text = metadata[column - durationColumn];
        if (text.isNull()) {
            switch (column) {
            case durationColumn:
                text = hasDuration ? QStringLiteral("%1.%2 µs").arg(duration / 1000).arg(duration % 1000, 3, 10, QLatin1Char('0'))
                                   : (exit < 0 ? QStringLiteral("Incomplete") : QStringLiteral("—"));
                break;
            case pidColumn:
                text = QString::number(pid);
                break;
            case entryCpuColumn:
                text = QString::number(cpu);
                break;
            case entryTimeColumn:
                text = fg::traceSeconds(timestamp);
                break;
            }
        }
        return text;
    }

private:
    QString name;
    ssize_t entry, exit;
    int64_t timestamp;
    uint64_t duration;
    int pid, cpu;
    bool hasDuration;
    mutable std::array<QString, entryTimeColumn - durationColumn + 1> metadata;
};

class CallTreeWidget : public QTreeWidget {
public:
    explicit CallTreeWidget(QWidget *parent) : QTreeWidget(parent)
    {
        viewport()->setMouseTracking(true);
        connect(this, &QTreeWidget::itemCollapsed, this, &CallTreeWidget::queueHoverRefresh);
        connect(this, &QTreeWidget::itemExpanded, this, &CallTreeWidget::queueHoverRefresh);
    }
    std::function<void()> rowNavigated;
    std::function<void()> inspectCurrent;
    std::function<void()> focusCurrentBranch;
    std::function<bool()> goToParentBranch;
    std::function<void(bool)> browseRecordedPage;
    std::function<void(ssize_t)> callHovered;
#ifdef KS_HAS_CALL_TREE_SHORTCUTS
    std::function<bool(QKeyEvent *)> timelineKey;
#endif

    void scrollTo(const QModelIndex &index, ScrollHint hint = EnsureVisible) override
    {
        auto *scroll = horizontalScrollBar();
        const int columnOffset = scroll->value();
        QTreeWidget::scrollTo(index, hint);
        scroll->setValue(columnOffset);
    }

    void revealItem(QTreeWidgetItem *item, ScrollHint hint = EnsureVisible)
    {
        scrollTo(indexFromItem(item), hint);
    }

    void setLinkedHoverItem(QTreeWidgetItem *item)
    {
        const auto index = item ? indexFromItem(item) : QModelIndex{};
        if (linkedHoverIndex == index)
            return;
        if (!hoverIndex.isValid())
            viewport()->update(hoverRowRect());
        linkedHoverIndex = index;
        if (!hoverIndex.isValid())
            viewport()->update(hoverRowRect());
    }

    void showBranch(QTreeWidgetItem *root)
    {
        clearCallHover();
        for (const auto &index : hiddenBranchSiblings)
            if (index.isValid())
                setRowHidden(index.row(), index.parent(), false);
        hiddenBranchSiblings.clear();

        auto *parent = root ? root->parent() : nullptr;
        const auto parentIndex = parent ? indexFromItem(parent) : QModelIndex{};
        setRootIndex(parentIndex);
        if (!root)
            return;
        auto *siblings = parent ? parent : invisibleRootItem();
        for (int index = 0; index < siblings->childCount(); ++index) {
            auto *item = siblings->child(index);
            if (item != root && !item->isHidden()) {
                setRowHidden(index, parentIndex, true);
                hiddenBranchSiblings.emplace_back(model()->index(index, 0, parentIndex));
            }
        }
    }

    void discardItems()
    {
        clearCallHover();
        hiddenBranchSiblings.clear();
        clear();
    }

protected:
    bool viewportEvent(QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::Enter:
            if (QApplication::mouseButtons() == Qt::NoButton) {
                const auto point = viewport()->mapFromGlobal(QCursor::pos());
                if (viewport()->rect().contains(point))
                    noteHoverPosition(point);
            }
            break;
        case QEvent::MouseMove:
        case QEvent::MouseButtonRelease: {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->buttons() == Qt::NoButton) {
                noteHoverPosition(mouse->pos());
                if (event->type() == QEvent::MouseMove)
                    return true;
            }
            break;
        }
        case QEvent::HoverEnter:
        case QEvent::HoverMove:
            return true;
        case QEvent::Leave:
        case QEvent::Hide:
        case QEvent::MouseButtonPress:
        case QEvent::ContextMenu:
            clearCallHover();
            break;
        case QEvent::Resize:
        case QEvent::Move:
            queueHoverRefresh();
            break;
        default:
            break;
        }
        return QTreeWidget::viewportEvent(event);
    }

    void moveEvent(QMoveEvent *event) override
    {
        QTreeWidget::moveEvent(event);
        queueHoverRefresh();
    }

    void changeEvent(QEvent *event) override
    {
        QTreeWidget::changeEvent(event);
        if (event->type() == QEvent::EnabledChange && !isEnabled())
            clearCallHover();
    }

    void scrollContentsBy(int dx, int dy) override
    {
        QTreeWidget::scrollContentsBy(dx, dy);
        if (dx)
            viewport()->update(hoverRowRect());
        if (hoverScreenPoint)
            refreshCallHover(viewport()->mapFromGlobal(*hoverScreenPoint));
    }

    void paintEvent(QPaintEvent *event) override
    {
        QTreeWidget::paintEvent(event);
        const auto row = hoverRowRect();
        if (row.isEmpty() || !event->region().intersects(row))
            return;

        QPainter painter(viewport());
        auto accent = palette().color(QPalette::Active, QPalette::Highlight);
        if (selectionModel()->isSelected(paintedHoverIndex())) {
            const auto background = palette().color(QPalette::Highlight);
            accent = qGray(background.rgb()) < 128 ? Qt::white : Qt::black;
        } else {
            auto tint = accent;
            tint.setAlphaF(0.16);
            painter.fillRect(row, tint);
        }
        accent.setAlphaF(0.85);
        const int edge = layoutDirection() == Qt::RightToLeft ? row.right() - 1 : row.left();
        painter.fillRect(edge, row.top(), 2, row.height(), accent);
    }

    void drawBranches(QPainter *painter, const QRect &gutter, const QModelIndex &index) const override
    {
        QTreeWidget::drawBranches(painter, gutter, index);
        const int start = header()->sectionViewportPosition(functionColumn);
        const int width = header()->sectionSize(functionColumn);
        const QRect column(start, gutter.top(), width, gutter.height());
        if (width <= 0 || !gutter.contains(column) || !index.data(entryRole).isValid())
            return;

        const bool rtl = layoutDirection() == Qt::RightToLeft;
        const int offset = width / 3;
        const auto area = column.adjusted(rtl ? 4 : offset, 0, rtl ? -offset : -4, 0).intersected(viewport()->rect());
        const auto prefix = QStringLiteral("…  ");
        const auto metrics = fontMetrics();
        const int textWidth = area.width() - metrics.horizontalAdvance(prefix);
        if (textWidth < metrics.horizontalAdvance(QStringLiteral("…a")))
            return;

        const auto name = metrics.elidedText(index.data().toString(), Qt::ElideMiddle, textWidth);
        const auto role = selectionModel()->isSelected(index) ? QPalette::HighlightedText : QPalette::Text;
        painter->save();
        painter->setClipRect(area, Qt::IntersectClip);
        painter->setFont(font());
        style()->drawItemText(painter, area, Qt::AlignVCenter | (rtl ? Qt::AlignRight : Qt::AlignLeft),
                              palette(), isEnabled(), prefix + name, role);
        painter->restore();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (browseRecordedPage && (event->key() == Qt::Key_PageUp || event->key() == Qt::Key_PageDown) &&
            (event->modifiers() & ~Qt::KeypadModifier) == Qt::AltModifier) {
            event->accept();
            if (!event->isAutoRepeat())
                browseRecordedPage(event->key() == Qt::Key_PageDown);
            return;
        }
        if (goToParentBranch && event->key() == Qt::Key_Up && event->modifiers() == Qt::AltModifier &&
            (event->isAutoRepeat() || goToParentBranch())) {
            event->accept();
            return;
        }
        if (focusCurrentBranch && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
            (event->modifiers() & ~Qt::KeypadModifier) == (Qt::ControlModifier | Qt::ShiftModifier)) {
            event->accept();
            if (!event->isAutoRepeat())
                focusCurrentBranch();
            return;
        }
        if (inspectCurrent && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
            (event->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier) {
            event->accept();
            if (!event->isAutoRepeat())
                inspectCurrent();
            return;
        }
#ifdef KS_HAS_CALL_TREE_SHORTCUTS
        if (timelineKey && timelineKey(event)) {
            event->accept();
            return;
        }
#endif
        const auto previous = currentItem();
        QTreeWidget::keyPressEvent(event);
        if (currentItem() != previous && rowNavigated)
            rowNavigated();
    }

private:
    const QPersistentModelIndex &paintedHoverIndex() const
    {
        return hoverIndex.isValid() ? hoverIndex : linkedHoverIndex;
    }

    QRect hoverRowRect() const
    {
        const auto &index = paintedHoverIndex();
        const auto cell = index.isValid() ? visualRect(index) : QRect{};
        return cell.height() > 0 ? QRect(0, cell.top(), viewport()->width(), cell.height()) : QRect{};
    }

    void setHoverIndex(const QModelIndex &index)
    {
        if (index == hoverIndex && (index.isValid() || hoverEntry < 0))
            return;
        viewport()->update(hoverRowRect());
        hoverIndex = index;
        viewport()->update(hoverRowRect());
        const auto entry = index.data(entryRole);
        const ssize_t row = entry.isValid() ? entry.toLongLong() : -1;
        if (std::exchange(hoverEntry, row) != row && callHovered)
            callHovered(row);
    }

    void refreshCallHover(const QPoint &point)
    {
        const auto cell = isVisible() && isEnabled() && viewport()->rect().contains(point) ? indexAt(point) : QModelIndex{};
        setHoverIndex(cell.siblingAtColumn(functionColumn));
    }

    void noteHoverPosition(const QPoint &point)
    {
        hoverScreenPoint = viewport()->mapToGlobal(point);
        refreshCallHover(point);
    }

    void queueHoverRefresh()
    {
        if (!hoverScreenPoint || hoverRefreshQueued)
            return;
        hoverRefreshQueued = true;
        QTimer::singleShot(0, this, [this] {
            hoverRefreshQueued = false;
            if (hoverScreenPoint)
                refreshCallHover(viewport()->mapFromGlobal(*hoverScreenPoint));
        });
    }

    void clearCallHover()
    {
        hoverScreenPoint.reset();
        setHoverIndex({});
    }

    std::optional<QPoint> hoverScreenPoint;
    QPersistentModelIndex hoverIndex, linkedHoverIndex;
    ssize_t hoverEntry = -1;
    bool hoverRefreshQueued = false;
    std::vector<QPersistentModelIndex> hiddenBranchSiblings;
};

class CallTree : public CallTreePanel {
public:
    explicit CallTree(KsMainWindow *window) : CallTreePanel(window), window(window)
    {
        setObjectName(QString::fromLatin1(dockName));
#ifdef KS_HAS_TRACE_DETAILS
        auto *body = this;
        auto *layout = new QVBoxLayout(body);
#else
        setWindowTitle(QStringLiteral("FuncGraph Call Tree"));
        auto *body = new QWidget(this);
        auto *layout = new QVBoxLayout(body);
        setWidget(body);
#endif
        toolbar = new QWidget(body);
        toolbar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        toolbarLayout = new QBoxLayout(QBoxLayout::LeftToRight, toolbar);
        toolbarLayout->setContentsMargins(0, 0, 0, 0);
        toolbarLayout->setSizeConstraint(QLayout::SetNoConstraint);
        toolbarActions = new QWidget(toolbar);
        toolbarActionsLayout = new QBoxLayout(QBoxLayout::LeftToRight, toolbarActions);
        toolbarActionsLayout->setContentsMargins(0, 0, 0, 0);
        scope = new QComboBox(toolbar);
        scope->setObjectName(QStringLiteral("funcgraph-call-tree-scope"));
        scope->setAccessibleName(QStringLiteral("Call Tree scope"));
        scope->addItems({QStringLiteral("Selected task"), QStringLiteral("Selected CPU"), QStringLiteral("All tasks")});
        scope->setItemData(Task, QStringLiteral("Follow the selected event or active marker, otherwise use the expanded Timeline task."),
                           Qt::ToolTipRole);
        scope->setItemData(Cpu, QStringLiteral("Use the selected call's entry CPU, even if its return was recorded on another CPU."),
                           Qt::ToolTipRole);
        toolbarLayout->addWidget(scope, 0, Qt::AlignLeft);
        rangeButton = new QToolButton(toolbar);
        rangeButton->setObjectName(QStringLiteral("funcgraph-call-tree-range"));
        rangeButton->setText(QStringLiteral("Captured range"));
        rangeButton->setFocusPolicy(Qt::StrongFocus);
        rangeButton->setPopupMode(QToolButton::InstantPopup);
        auto *rangeMenu = new QMenu(rangeButton);
        rangeButton->setMenu(rangeMenu);
#ifdef KS_HAS_TRACE_RANGE_EVENTS
        rangeMenu->addAction(QStringLiteral("Browse range in Events"), this, [this] {
            if (capturedRange)
                this->window->visitTraceRangeEvents(capturedRange->interval.first, capturedRange->interval.second, this
#ifdef KS_HAS_CLOCK_BOUND_EVENTS_RANGE
                    , capturedRange->clockStream.value_or(-1)
#endif
                );
        });
#endif
        auto *waitRange = rangeMenu->addAction(QStringLiteral("Analyze Off-CPU waits"), this, [this] {
            if (capturedRange && capturedRange->openWaits)
                capturedRange->openWaits(rangeButton, capturedRange->interval);
        });
        connect(rangeMenu, &QMenu::aboutToShow, this, [this, waitRange] {
            waitRange->setVisible(capturedRange && capturedRange->waitsAvailable && capturedRange->waitsAvailable());
        });
        rangeMenu->addSeparator();
        rangeMenu->addAction(QStringLiteral("Use timeline or A/B range"), this, [this] { clearCapturedRange(true); });
        toolbarLayout->addWidget(rangeButton, 0, Qt::AlignLeft);
        rangeButton->hide();
        toolbarLayout->addWidget(toolbarActions, 1, Qt::AlignRight);
#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        inspectButton = new QPushButton(QStringLiteral("Inspect call"), toolbarActions);
        inspectButton->setObjectName(QStringLiteral("funcgraph-call-tree-inspect"));
        inspectButton->setToolTip(QStringLiteral("Show this complete call in the task timeline and Selection Details (Enter in Call Tree)"));
        toolbarActionsLayout->addWidget(inspectButton);
#endif
        entryButton = new QPushButton(QStringLiteral("Go to entry"), toolbarActions);
        exitButton = new QPushButton(QStringLiteral("Go to return"), toolbarActions);
        toolbarActionsLayout->addWidget(entryButton);
        toolbarActionsLayout->addWidget(exitButton);
        navigate = new QToolButton(toolbarActions);
        navigate->setObjectName(QStringLiteral("funcgraph-call-tree-navigate"));
        navigate->setText(QStringLiteral("Go to"));
        navigate->setAccessibleName(QStringLiteral("Go to original event"));
        navigate->setToolTip(QStringLiteral("Jump to the selected call's original entry or return"));
        navigate->setToolButtonStyle(Qt::ToolButtonTextOnly);
        navigate->setPopupMode(QToolButton::InstantPopup);
        auto *menu = new QMenu(navigate);
        entryAction = menu->addAction(entryButton->text());
        exitAction = menu->addAction(exitButton->text());
        navigate->setMenu(menu);
        navigate->hide();
        toolbarActionsLayout->addWidget(navigate);
#ifdef KS_HAS_CALL_TREE_SHORTCUTS
        auto *shortcuts = new QToolButton(toolbarActions);
        shortcuts->setObjectName(QStringLiteral("funcgraph-call-tree-shortcuts"));
        shortcuts->setText(QStringLiteral("?"));
        shortcuts->setAccessibleName(QStringLiteral("Call Tree shortcuts"));
        shortcuts->setToolTip(QStringLiteral("Call Tree shortcuts (? in the call list)"));
        shortcuts->setFocusPolicy(Qt::StrongFocus);
        toolbarActionsLayout->addWidget(shortcuts);
#endif
        layout->addWidget(toolbar);
        statusArea = new QWidget(body);
        statusLayout = new QBoxLayout(QBoxLayout::LeftToRight, statusArea);
        statusLayout->setContentsMargins(0, 0, 0, 0);
        summary = new QLabel(statusArea);
        summary->setObjectName(QStringLiteral("funcgraph-call-tree-summary"));
        summary->setWordWrap(true);
        statusLayout->addWidget(summary, 1);
        statusActions = new QWidget(statusArea);
        auto *statusControls = new QHBoxLayout(statusActions);
        statusControls->setContentsMargins(0, 0, 0, 0);
        readProgress = new QProgressBar(statusActions);
        readProgress->setObjectName(QStringLiteral("funcgraph-call-tree-read-progress"));
        readProgress->setAccessibleName(QStringLiteral("Call Tree event scan progress"));
        readProgress->setToolTip(QStringLiteral("Reading events for this Call Tree page. Switching tabs pauses the scan."));
        readProgress->setFixedWidth(74);
        readProgress->hide();
        statusControls->addWidget(readProgress, 0, Qt::AlignVCenter);
        earlierPage = new QPushButton(QStringLiteral("Earlier"), body);
        earlierPage->setObjectName(QStringLiteral("funcgraph-call-tree-earlier"));
        earlierPage->setAccessibleName(QStringLiteral("Earlier Call Tree page"));
        earlierPage->setToolTip(QStringLiteral("Browse the previous Call Tree page without changing the range (Alt+Page Up in Call Tree)"));
        laterPage = new QPushButton(QStringLiteral("Later"), body);
        laterPage->setObjectName(QStringLiteral("funcgraph-call-tree-later"));
        laterPage->setAccessibleName(QStringLiteral("Later Call Tree page"));
        laterPage->setToolTip(QStringLiteral("Browse the next Call Tree page without changing the range (Alt+Page Down in Call Tree)"));
        pagePosition = new QLabel(body);
        pagePosition->setObjectName(QStringLiteral("funcgraph-call-tree-page"));
        pager = new QWidget(statusActions);
        auto *pageLayout = new QHBoxLayout(pager);
        pageLayout->setContentsMargins(0, 0, 0, 0);
        pageLayout->addWidget(earlierPage);
        pageLayout->addWidget(pagePosition, 0, Qt::AlignVCenter);
        pageLayout->addWidget(laterPage);
        pager->hide();
        statusControls->addWidget(pager, 0, Qt::AlignVCenter);
        statusLayout->addWidget(statusActions, 0, Qt::AlignTop);
        layout->addWidget(statusArea);
        statusActions->hide();
        branchBar = new QWidget(body);
        branchBar->setObjectName(QStringLiteral("funcgraph-call-tree-branch"));
        branchBar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        branchLayout = new QBoxLayout(QBoxLayout::LeftToRight, branchBar);
        branchLayout->setSizeConstraint(QLayout::SetNoConstraint);
        branchLayout->setContentsMargins(0, 0, 0, 0);
        branchLabel = new QLabel(branchBar);
        branchLabel->setObjectName(QStringLiteral("funcgraph-call-tree-branch-caption"));
        branchLabel->setTextFormat(Qt::PlainText);
        branchLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        branchLayout->addWidget(branchLabel, 1);
        branchActions = new QWidget(branchBar);
        branchActionsLayout = new QBoxLayout(QBoxLayout::LeftToRight, branchActions);
        branchActionsLayout->setContentsMargins(0, 0, 0, 0);
        focusBranchButton = new QPushButton(QStringLiteral("Focus branch"), branchActions);
        focusBranchButton->setObjectName(QStringLiteral("funcgraph-call-tree-focus-button"));
        focusBranchButton->setToolTip(QStringLiteral("Show the selected branch without outer indentation (Ctrl+Shift+Enter)"));
        branchActionsLayout->addWidget(focusBranchButton, 0, Qt::AlignRight);
        branchNavigation = new QWidget(branchActions);
        branchNavigationLayout = new QBoxLayout(QBoxLayout::LeftToRight, branchNavigation);
        branchNavigationLayout->setContentsMargins(0, 0, 0, 0);
        parentBranchButton = new QPushButton(QStringLiteral("Parent branch"), branchNavigation);
        parentBranchButton->setObjectName(QStringLiteral("funcgraph-call-tree-parent-branch"));
        parentBranchButton->setToolTip(QStringLiteral("Show one more level of callers without changing the selected event (Alt+Up)"));
        branchNavigationLayout->addWidget(parentBranchButton, 0, Qt::AlignRight);
        fullTree = new QPushButton(QStringLiteral("Show full tree"), branchNavigation);
        fullTree->setObjectName(QStringLiteral("funcgraph-call-tree-full-tree"));
        branchNavigationLayout->addWidget(fullTree, 0, Qt::AlignRight);
        branchActionsLayout->addWidget(branchNavigation, 0, Qt::AlignRight);
        branchLayout->addWidget(branchActions, 0, Qt::AlignRight);
        branchBar->hide();
        layout->addWidget(branchBar);
        tree = new CallTreeWidget(body);
#ifdef KS_HAS_TRACE_WORKSPACE_FOCUS
        setFocusProxy(tree);
#endif
#ifdef KS_HAS_CALL_TREE_SHORTCUTS
        tree->timelineKey = [window](QKeyEvent *event) {
            auto *host = window->graphPtr();
            return (event->key() == Qt::Key_Question || (host->isVisible() && !host->isBusy())) &&
                   host->glPtr()->handleTimelineKey(event, KsGLWidget::KeyArea::CallTree);
        };
        connect(shortcuts, &QToolButton::clicked, this, [window] {
            window->graphPtr()->glPtr()->showShortcuts(KsGLWidget::KeyArea::CallTree);
        });
#endif
        tree->setUniformRowHeights(true);
        tree->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        tree->setTextElideMode(Qt::ElideMiddle);
        tree->setHeaderLabels({QStringLiteral("Function"), QStringLiteral("Duration"),
                              QStringLiteral("PID"), QStringLiteral("Entry CPU"), QStringLiteral("Entry time (s)")});
        tree->headerItem()->setToolTip(durationColumn, QStringLiteral("Recorded duration reported by the tracer"));
        tree->header()->setStretchLastSection(false);
        tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        fullColumns = new QAction(QStringLiteral("Show all columns"), tree->header());
        fullColumns->setObjectName(QStringLiteral("funcgraph-call-tree-full-columns"));
        fullColumns->setCheckable(true);
        tree->header()->setContextMenuPolicy(Qt::ActionsContextMenu);
        tree->header()->addAction(fullColumns);
        connect(fullColumns, &QAction::toggled, this, [this] { adaptLayout(); });
        int column = durationColumn;
        for (const auto &sample : {QStringLiteral("00000.000 µs"), QStringLiteral("0000000"),
                                  QStringLiteral("0000"), QStringLiteral("−0000000000.000000000")}) {
            const auto heading = tree->headerItem()->text(column);
            const int section = std::max(tree->fontMetrics().horizontalAdvance(sample),
                                         tree->header()->fontMetrics().horizontalAdvance(heading)) + 14;
            tree->header()->resizeSection(column, section);
            metadataWidths[column++] = section;
        }
        tree->viewport()->installEventFilter(this);
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        tree->callHovered = [window](ssize_t row) { previewTimelineCall(window, row); };
#endif
        statusArea->installEventFilter(this);
        readProgress->installEventFilter(this);
        pager->installEventFilter(this);
        returnToCall = new QPushButton(QStringLiteral("Bring selected call into view"), tree);
        returnToCall->setObjectName(QStringLiteral("funcgraph-call-tree-return-selection"));
        returnToCall->hide();
        returnToCallRefresh.setSingleShot(true);
        connect(&returnToCallRefresh, &QTimer::timeout, this, [this] { updateReturnToCall(); });
        const auto queueReturnToCall = [this] { queueReturnToCallUpdate(); };
        connect(tree->verticalScrollBar(), &QScrollBar::valueChanged, this, queueReturnToCall);
        connect(tree->verticalScrollBar(), &QScrollBar::rangeChanged, this, queueReturnToCall);
        connect(tree, &QTreeWidget::itemCollapsed, this, queueReturnToCall);
        connect(tree, &QTreeWidget::itemExpanded, this, queueReturnToCall);
        connect(returnToCall, &QPushButton::clicked, this, &CallTree::revealSelectedCall);
        tree->focusCurrentBranch = [this] { focusBranch(tree->currentItem()); };
        tree->goToParentBranch = [this] {
            if (!cached || loading || !branchRoot)
                return false;
            widenBranch(parentOfBranch());
            return true;
        };
        connect(focusBranchButton, &QPushButton::clicked, this, [this] { tree->focusCurrentBranch(); });
        connect(parentBranchButton, &QPushButton::clicked, this, [this] { tree->goToParentBranch(); });
        connect(fullTree, &QPushButton::clicked, this, [this] { widenBranch(nullptr); });
        connect(tree->header(), &QHeaderView::sectionResized, this, [this](int column) {
            if (column == functionColumn)
                updateBranchBar();
        });
        connect(tree->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { updateBranchBar(); });
        branchBar->installEventFilter(this);
#if defined(KS_HAS_TRACE_DETAILS_ROW_RETURN) && defined(KS_HAS_VIEWPORT_NEUTRAL_SELECTION)
        tree->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(tree, &QWidget::customContextMenuRequested, this, [this](const QPoint &point) {
            showEventMenu(tree->itemAt(point), tree->indexAt(point), point);
        });
        for (const auto &key : {QKeySequence(Qt::SHIFT | Qt::Key_F10), QKeySequence(Qt::Key_Menu)}) {
            auto *shortcut = new QShortcut(key, tree, this, &CallTree::showSelectedEventMenu, Qt::WidgetShortcut);
            shortcut->setAutoRepeat(false);
        }
#endif
        layout->addWidget(tree);

        timer.setSingleShot(true);
        timer.setTimerType(Qt::PreciseTimer);
        auto schedule = [this] { scheduleRefresh(quickRange ? 24 : 75); };
        auto invalidate = [this](int delay) { invalidatePage(delay); };
        connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
        connect(scope, qOverload<int>(&QComboBox::currentIndexChanged), this, [invalidate] { invalidate(0); });
        auto *markers = window->traceMarkers();
        watchMarkerSelection(markers, this, observedMarker, [this, markers, schedule](ssize_t row) {
            if (reorderingReading())
                return;
#ifdef KS_HAS_EVENT_BROWSE_MARKER_SCOPE
            if (this->window->viewPtr()->followingEventBrowse())
                return;
#endif
            selectedRow = linkedEvent = -1;
            cpuFocusRow = -1;
            cpuFocusEntry = -1;
            selectionCleared = row < 0;
            followPending = true;
            if (cached && scope->currentIndex() != Cpu &&
                (markers->markerAPos() < 0 || markers->markerBPos() < 0) && endpoints.contains(row))
                scheduleRefresh(0);
            else
                schedule();
        });
        connect(markers, &KsDualMarkerSM::markersChanged, this, [this, schedule] {
            if (reorderingReading())
                return;
            followPending = true;
            schedule();
        });
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        auto select = [this](size_t row) { focusRow(row); };
#ifdef KS_HAS_EVENT_BROWSE_SELECTION
        connect(window->viewPtr(), &KsTraceViewer::eventBrowsed, this, select);
#else
        connect(window->viewPtr(), &KsTraceViewer::select, this, select);
#endif
#ifdef KS_HAS_EVENT_CLEAR_SELECTION
        connect(window->viewPtr(), &KsTraceViewer::eventSelectionCleared, this, [this] { focusRow(-1); });
#endif
        connect(window, &KsMainWindow::traceRowRevealed, this, select);
#ifdef KS_HAS_TRACE_DETAILS_ROW_RETURN
        connect(window, &KsMainWindow::traceRowRestored, this, select);
#endif
#endif
        auto *graphModel = window->graphPtr()->glPtr()->model();
        const auto timelineBounds = [graphModel] {
            const auto *histo = graphModel->histo();
            return std::make_pair(histo->min, histo->max);
        };
        lastTimelineBounds = timelineBounds();
        connect(graphModel, &QAbstractItemModel::modelReset, this, [this, markers, schedule, timelineBounds] {
            const auto bounds = timelineBounds();
            if (std::exchange(lastTimelineBounds, bounds) != bounds &&
                !capturedRange &&
                !hasMarkerRange(markers->markerAPos(), markers->markerBPos(), this->window->traceDataStore()->size()))
                schedule();
        });
        const auto resetReading = [this] {
            readingState.reset();
            publishedPage.reset();
            cpuScan.reset();
            rawScans = {};
            recordCache = {};
#ifdef KS_HAS_TASK_TRACK_EXTENSION
            outsideLookup.reset();
#endif
            selectedRow = linkedEvent = -1;
            cpuFocusRow = -1;
            cpuFocusEntry = -1;
            selectionCleared = false;
            followPending = true;
            clearTree();
            releaseTree(false);
        };
#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
        connect(window, &KsMainWindow::traceRowsAppending, this, &CallTree::captureReorderedReading);
#endif
#ifdef KS_HAS_ROW_REORDER_NOTIFICATION
        connect(window->traceDataStore(), &KsDataStore::rowsAboutToReorder, this, &CallTree::captureReorderedReading);
#endif
        connect(window->traceDataStore(), &KsDataStore::updateWidgets, this, [this, resetReading, invalidate](KsDataStore *
#ifdef KS_HAS_DATA_UPDATE_KIND
                , KsDataStore::UpdateKind kind
#endif
                ) {
#ifdef KS_HAS_DATA_UPDATE_KIND
            if (kind == KsDataStore::UpdateKind::Visibility)
                return;
#endif
            resetReading();
            invalidate(75);
#ifdef KS_HAS_ROW_REORDER_NOTIFICATION
            if (!loading)
                restoreReorderedReading();
#endif
        });
        connect(window, &KsMainWindow::traceRowsLoading, this, [this, resetReading, invalidate] {
            loading = true;
            timer.stop();
            if (!reorderingReading())
                clearCapturedRange();
            resetReading();
            invalidate(75);
            pager->hide();
            summary->setText(QStringLiteral("Loading KernelShark trace…"));
        });
        connect(window, &KsMainWindow::traceRowsLoaded, this, [this, invalidate] {
            loading = false;
            invalidate(75);
#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
            restoreReorderedReading();
#endif
        });
        connect(window, &KsMainWindow::traceWindowClosing, this, [this] { delete this; });
        connect(tree, &QTreeWidget::currentItemChanged, this, [this] { updateButtons(); });
#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        connect(tree, &QTreeWidget::itemClicked, this, [this](const QTreeWidgetItem *item) {
            if (item == tree->currentItem())
                jump(entryRole, false);
        });
        tree->rowNavigated = [this] { jump(entryRole, false); };
#endif
        connect(tree, &QTreeWidget::itemDoubleClicked, this, [this](const QTreeWidgetItem *item) {
            if (item == tree->currentItem())
                jump(entryRole);
        });
#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        tree->inspectCurrent = [this] { inspectCurrentCall(); };
        connect(inspectButton, &QPushButton::clicked, this, &CallTree::inspectCurrentCall);
#endif
        connect(entryButton, &QPushButton::clicked, this, [this] { jump(entryRole); });
        connect(exitButton, &QPushButton::clicked, this, [this] { jump(exitRole); });
        connect(entryAction, &QAction::triggered, this, [this] { jump(entryRole); });
        connect(exitAction, &QAction::triggered, this, [this] { jump(exitRole); });
        connect(earlierPage, &QPushButton::clicked, this, [this] { browsePage(false); });
        connect(laterPage, &QPushButton::clicked, this, [this] { browsePage(true); });
        tree->browseRecordedPage = [this](bool forward) { browsePage(forward); };
        for (auto *scope : std::array<QWidget *, 3>{tree, earlierPage, laterPage}) {
            auto *shortcut = new QShortcut(QKeySequence(Qt::Key_C), scope, this, &CallTree::revealSelectedCall, Qt::WidgetShortcut);
            shortcut->setAutoRepeat(false);
        }
        updateButtons();
    }

    void focusRow(ssize_t row, ssize_t eventRow = -1)
    {
        if (reorderingReading())
            return;
        selectedRow = row;
        linkedEvent = eventRow;
        selectionCleared = row < 0;
        followPending = true;
        scheduleRefresh(0);
    }

    void setTimelineHoveredCall(ssize_t entry)
    {
        if (std::exchange(timelineHoveredCall, entry) != entry)
            syncTimelineHover();
    }

    void setCapturedRange(TraceRange interval, CallTreeTarget target, const QString &taskName, std::optional<int> clockStream,
                          std::function<bool()> waitsAvailable, std::function<void(QWidget *, TraceRange)> openWaits)
    {
        const bool same = capturedRange && capturedRange->interval == interval &&
                          capturedRange->target.stream == target.stream && capturedRange->target.pid == target.pid;
        capturedRange = CapturedRange{interval, target, taskName, clockStream, std::move(waitsAvailable), std::move(openWaits)};
        updateCapturedRangeLabel();
        scope->hide();
        rangeButton->show();
        if (!same) {
            adaptLayout();
            invalidatePage(0);
        }
    }

    void clearCapturedRange(bool focusScope = false)
    {
        if (!capturedRange)
            return;
        capturedRange.reset();
        rangeButton->hide();
        scope->show();
        adaptLayout();
        invalidatePage(0);
        if (focusScope)
            scope->setFocus(Qt::OtherFocusReason);
    }

    void timelineContextChanged()
    {
        if (!capturedRange && scope->currentIndex() == Task)
            scheduleRefresh(0);
    }

    void preserveSelectionForMarkerRange(ssize_t active)
    {
        observedMarker = active;
    }

    QAction *columnsAction() const { return fullColumns; }

    void activate(bool focusTree = false)
    {
#ifdef KS_HAS_TRACE_DETAILS
        window->showTraceDetailsTab(this);
#else
        show();
        raise();
#endif
        scheduleRefresh(0);
        if (focusTree)
            tree->setFocus(Qt::OtherFocusReason);
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        CallTreePanel::showEvent(event);
        syncTimelineHover();
        adaptLayout();
        updateBranchBar();
        queueReturnToCallUpdate();
        scheduleRefresh(0);
    }

    void hideEvent(QHideEvent *event) override
    {
        tree->setLinkedHoverItem(nullptr);
        timer.stop();
        returnToCallRefresh.stop();
        restoreTreeFocus = false;
        pagingFocus.reset();
        CallTreePanel::hideEvent(event);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        CallTreePanel::resizeEvent(event);
        adaptLayout();
        updateBranchBar();
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == statusArea && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest))
            adaptStatusLayout();
        if ((watched == readProgress || watched == pager) &&
                (event->type() == QEvent::ShowToParent || event->type() == QEvent::HideToParent))
            adaptStatusLayout();
        if (watched == branchBar && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest))
            fitBranchCaption();
        if (watched == tree->viewport() && event->type() == QEvent::Resize) {
            const auto *resize = static_cast<QResizeEvent *>(event);
            if (auto *item = treeSelectionForReturn(); item && resize->oldSize().height() > resize->size().height()) {
                const auto row = tree->visualItemRect(item);
                if (row.isValid() && row.bottom() >= 0 && row.top() < resize->oldSize().height() && row.bottom() >= resize->size().height()) {
                    const QPersistentModelIndex selection(tree->currentIndex());
                    const int scroll = tree->verticalScrollBar()->value();
                    QTimer::singleShot(0, this, [this, selection, scroll] {
                        if (selection.isValid() && selection == tree->currentIndex() && tree->verticalScrollBar()->value() == scroll)
                            if (auto *selected = treeSelectionForReturn())
                                tree->revealItem(selected);
                    });
                }
            }
            queueReturnToCallUpdate();
        }
        if (event->type() != QEvent::ToolTip || watched != tree->viewport())
            return CallTreePanel::eventFilter(watched, event);
        const auto *help = static_cast<QHelpEvent *>(event);
        const auto *item = tree->itemAt(help->pos());
        const auto *data = window->traceDataStore();
        const auto row = item ? item->data(0, entryRole).toLongLong() : -1;
        if (!cached || loading || row < 0 || row >= data->size()) {
            QToolTip::hideText();
            return true;
        }
        const auto *entry = data->rows()[row];
        const auto text = QStringLiteral("<b>%1</b><br>PID %2 · Entry CPU %3 · Stream %4<br>Entry %5 · Original row %6<br>Recorded duration: %7")
            .arg(item->text(0).toHtmlEscaped()).arg(entry->pid).arg(entry->cpu).arg(entry->stream_id)
            .arg(traceTimestamp(entry->ts)).arg(row).arg(item->text(durationColumn).toHtmlEscaped());
        QToolTip::showText(help->globalPos(), text, tree->viewport(), tree->visualItemRect(item));
        return true;
    }

private:

    struct ReadingState {
        QSet<ssize_t> expanded;
        ssize_t selected = -1, top = -1, branch = -1;
        int horizontal = 0;
        bool outsideSelection = false;
    };

    bool reorderingReading() const
    {
#if defined(KS_HAS_TRACE_APPEND_NOTIFICATION) || defined(KS_HAS_ROW_REORDER_NOTIFICATION)
        return reorderedReading.has_value();
#else
        return false;
#endif
    }

    void updateCapturedRangeLabel()
    {
        const auto &range = *capturedRange;
        const auto title = QStringLiteral("%1\n%2 – %3").arg(range.taskName,
            traceTimestamp(range.interval.first), traceTimestamp(range.interval.second));
        rangeButton->setToolTip(title);
        rangeButton->setAccessibleName(QStringLiteral("Captured Call Tree range: %1").arg(title));
    }

    using Endpoints = QHash<ssize_t, QTreeWidgetItem *>;

    class CallSpans {
    public:
        void append(kshark_entry *const *rows, const Call &call, QTreeWidgetItem *item)
        {
            const auto *entry = rows[call.entry];
            if (call.exit == call.entry) {
                const auto end = callEndTime(call, rows);
                if (end > entry->ts) {
                    auto &folded = tasks[callTaskKey(entry)].folded[entry->cpu];
                    const auto prefixEnd = folded.empty() ? end : std::max(end, folded.back().prefixEnd);
                    folded.push_back({call.entry, end, prefixEnd, call.depth, item});
                }
                return;
            }
            auto &spans = tasks[callTaskKey(entry)].paired;
            auto parent = int(spans.size()) - 1;
            while (parent >= 0 && spans[parent].exit <= call.entry)
                parent = spans[parent].parent;
            spans.push_back({call.entry, call.exit, parent, call.depth, item});
        }

        QTreeWidgetItem *containing(const kshark_entry *entry, ssize_t row) const
        {
            const auto task = tasks.constFind(callTaskKey(entry));
            if (task == tasks.cend())
                return nullptr;
            const auto &spans = task->paired;
            const auto after = std::lower_bound(spans.cbegin(), spans.cend(), row,
                [](const Span &span, ssize_t target) { return span.entry < target; });
            const Span *paired = nullptr;
            for (auto index = int(after - spans.cbegin()) - 1; index >= 0; index = spans[index].parent) {
                if (row < spans[index].exit) {
                    paired = &spans[index];
                    break;
                }
            }
            auto *best = paired ? paired->item : nullptr;
            int depth = paired ? paired->depth : -1;
            const auto folded = task->folded.constFind(entry->cpu);
            if (folded != task->folded.cend()) {
                auto upper = std::lower_bound(folded->cbegin(), folded->cend(), row,
                    [](const FoldedSpan &span, ssize_t target) { return span.entry < target; });
                while (upper != folded->cbegin()) {
                    const auto &span = *--upper;
                    if (span.prefixEnd <= entry->ts)
                        break;
                    if (span.end > entry->ts && span.depth > depth) {
                        best = span.item;
                        depth = span.depth;
                    }
                }
            }
            return best;
        }

    private:
        struct Span {
            ssize_t entry, exit;
            int parent, depth;
            QTreeWidgetItem *item;
        };
        struct FoldedSpan {
            ssize_t entry;
            int64_t end, prefixEnd;
            int depth;
            QTreeWidgetItem *item;
        };
        struct TaskSpans {
            std::vector<Span> paired;
            QHash<int, std::vector<FoldedSpan>> folded;
        };
        QHash<QPair<int, int>, TaskSpans> tasks;
    };

    using RequestedView = std::tuple<bool, Scope, int, int, int, ssize_t, ssize_t, int64_t>;
    struct FocusPage {
        RequestedView view;
        ssize_t start;
        ssize_t entryFloor = -1;

        bool operator==(const FocusPage &other) const
        {
            return view == other.view && start == other.start && entryFloor == other.entryFloor;
        }
    };

    struct PublishedPage {
        FocusPage location;
        ssize_t first, next;
        int cpu;
    };

    using PageKey = std::tuple<bool, Scope, int, int, int, ssize_t, ssize_t, bool, bool, bool, ssize_t, int64_t>;

    struct PageSummary {
        PageKey key;
        int count;
        bool limited, incomplete;
    };

    struct PageRows {
        PageSummary summary;
        Endpoints endpoints;
        CallSpans spans;
        std::vector<std::unique_ptr<QTreeWidgetItem>> roots;
    };

    struct RecentPageRows {
        PublishedPage page;
        PageRows rows;
    };

    struct PageReading {
        FocusPage location;
        int cpu;
        ReadingState state;
    };

#if defined(KS_HAS_TRACE_APPEND_NOTIFICATION) || defined(KS_HAS_ROW_REORDER_NOTIFICATION)
    struct PageBookmark {
        std::optional<ssize_t> start;
        ssize_t entryFloor;
    };

    struct BookmarkedReading {
        PageBookmark page;
        int cpu;
        ReadingState layout;
    };

    struct BookmarkedSelection {
        PageBookmark page;
        std::vector<PageBookmark> history;
        ssize_t linkedRow, entry;
        QString name;
        bool reveal;
    };

    struct BookmarkedPaging {
        RequestedView view;
        PageBookmark current;
        std::vector<PageBookmark> history;
        std::deque<BookmarkedReading> readings;
        std::optional<BookmarkedSelection> selection = {};
    };

    struct ReorderedReading {
        ReadingState layout;
        QHash<ssize_t, const kshark_entry *> anchors;
        ssize_t selected, linked;
        bool cleared, follow;
        std::optional<BookmarkedPaging> paging = {};
        std::optional<int64_t> rangeClock = {};
    };
#endif

    struct SelectedPage {
        FocusPage location;
        std::vector<FocusPage> history;
        ssize_t linkedRow, entry;
        QString name;
    };

    using ScanWindow = std::tuple<int, ssize_t, ssize_t>;
    struct CpuScan {
        ScanWindow window;
        Scan result;
        QHash<ssize_t, int> migratedReturns;
    };

    using RawScanKey = std::tuple<Scope, int, int, int, ssize_t, ssize_t>;
    struct RawScan {
        RawScanKey key;
        Scan result;
    };

    const Scan *findRawScan(const RawScanKey &key)
    {
        if (rawScans[0] && rawScans[0]->key == key)
            return &rawScans[0]->result;
        if (rawScans[1] && rawScans[1]->key == key) {
            std::swap(rawScans[0], rawScans[1]);
            return &rawScans[0]->result;
        }
        return nullptr;
    }

    const Scan *rememberRawScan(const RawScanKey &key, Scan &result)
    {
        if (result.calls.capacity() > size_t(rowLimit + 2 * contextRows) || result.streams.size() > 64)
            return nullptr;
        rawScans[1] = std::move(rawScans[0]);
        rawScans[0].emplace(RawScan{key, std::move(result)});
        return &rawScans[0]->result;
    }

    struct PendingTree {
        std::unique_ptr<CallScanner> scanner;
        ssize_t foldedRow = 0;
        ssize_t scanBegin = 0, scanRow = 0, scanEnd = 0;
        size_t cursor = 0;
        ssize_t firstOmitted = -1;
        int open = 0;
        bool limited = false;
        QHash<int, QTreeWidgetItem *> items;
        QHash<QPair<int, qulonglong>, QString> functionNames;
        Endpoints endpoints;
        CallSpans spans;
        std::vector<std::unique_ptr<QTreeWidgetItem>> roots;
    };

#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
    static bool canInspect(const QTreeWidgetItem *item)
    {
        return item && item->text(2).toInt() > 0 && item->data(0, completeCallRole).toBool();
    }

    void inspectCurrentCall()
    {
        const auto *item = cached && !loading ? tree->currentItem() : nullptr;
        if (!canInspect(item)) {
            if (item) {
                const auto message = item->data(0, completeCallRole).toBool()
                    ? QStringLiteral("FuncGraph Timeline inspection is not available for this task.")
                    : QStringLiteral("This event has no complete recorded call.");
                window->statusBar()->showMessage(message, 5000);
            }
            return;
        }
        const auto entry = item->data(0, entryRole).toLongLong();
        auto *focus = focusWidget();
        inspectTimelineCall(window, entry, eventForCall(item, originalSelectedEvent(window)), this, focus ? focus : tree);
    }
#endif

    void scheduleRefresh(int delay)
    {
        if (isVisible() && !loading && (!timer.isActive() || delay == 0 || timer.interval() != 0))
            timer.start(delay);
    }

    void adaptStatusLayout()
    {
        const bool hasControls = !readProgress->isHidden() || !pager->isHidden();
        if (statusActions->isHidden() == hasControls)
            statusActions->setVisible(hasControls);
        const int width = statusArea->contentsRect().width();
        const auto controls = statusActions->sizeHint();
        const int spacing = statusLayout->spacing();
        const int beside = std::max(1, width - controls.width() - spacing);
        const bool stacked = hasControls && summary->heightForWidth(beside) >
            summary->heightForWidth(width) + controls.height() + spacing;
        const auto direction = stacked ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (statusLayout->direction() == direction)
            return;
        statusLayout->setStretch(0, stacked ? 0 : 1);
        statusLayout->setDirection(direction);
        statusLayout->setAlignment(statusActions, stacked ? Qt::AlignRight : Qt::AlignTop);
    }

    void adaptLayout()
    {
        const auto *body = tree->parentWidget();
        const auto margins = body->layout()->contentsMargins();
        const int scrollbar = tree->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, tree);
        const int toolbarWidth = body->contentsRect().width() - margins.left() - margins.right();
        const int available = toolbarWidth - 2 * tree->frameWidth() - scrollbar;
        int metadataWidth = 0;
        for (int column = durationColumn; column <= entryTimeColumn; ++column) {
            if (!tree->isColumnHidden(column))
                metadataWidths[column] = tree->columnWidth(column);
            metadataWidth += metadataWidths[column];
        }
        const int readableNameWidth = tree->fontMetrics().horizontalAdvance(QString(20, QLatin1Char('m')));
        const bool allColumnsFit = available - metadataWidth >= std::max(available / 2 + 1, readableNameWidth);
        const int functionWidth = std::max(allColumnsFit ? available / 2 + 1 : available * 3 / 5, readableNameWidth);
        const bool compact = available - functionWidth < metadataWidth;
        const bool overflow = fullColumns->isChecked() && compact;
        const auto mode = overflow ? QHeaderView::Fixed : QHeaderView::Stretch;
        if (tree->header()->sectionResizeMode(functionColumn) != mode)
            tree->header()->setSectionResizeMode(functionColumn, mode);
        if (overflow && tree->columnWidth(functionColumn) != functionWidth)
            tree->header()->resizeSection(functionColumn, functionWidth);
        int remaining = available - functionWidth - metadataWidths[durationColumn];
        for (int column = durationColumn + 1; column <= entryTimeColumn; ++column) {
            remaining -= metadataWidths[column];
            tree->setColumnHidden(column, remaining < 0 && !fullColumns->isChecked());
        }
        adaptToolbar(toolbarWidth, compact);
    }

    void adaptToolbar(int width, bool compactColumns)
    {
        const auto actionWidth = [this](bool compact) {
            int total = 0;
            for (int index = 0; index < toolbarActionsLayout->count(); ++index) {
                const auto *control = toolbarActionsLayout->itemAt(index)->widget();
                if ((compact && (control == entryButton || control == exitButton)) || (!compact && control == navigate))
                    continue;
                total += (total ? toolbarActionsLayout->spacing() : 0) + control->sizeHint().width();
            }
            return total;
        };
        const int scopeWidth = (capturedRange ? rangeButton->sizeHint() : scope->sizeHint()).width() + toolbarLayout->spacing();
        const bool compact = compactColumns || width < scopeWidth + actionWidth(false);
        const int actionsWidth = actionWidth(compact);
        toolbarLayout->setDirection(width < scopeWidth + actionsWidth ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        toolbarActionsLayout->setDirection(width < actionsWidth ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        if (compact == !navigate->isHidden())
            return;
        const bool focusJump = compact ? entryButton->hasFocus() || exitButton->hasFocus() :
            navigate->hasFocus() || navigate->menu()->isVisible();
        if (compact && focusJump)
            preferReturnJump = exitButton->hasFocus();
        if (!compact)
            navigate->menu()->hide();
        entryButton->setVisible(!compact);
        exitButton->setVisible(!compact);
        navigate->setVisible(compact);
        if (focusJump) {
            auto *endpoint = preferReturnJump && exitButton->isEnabled() ? exitButton : entryButton;
            (compact ? static_cast<QWidget *>(navigate) : endpoint)->setFocus(Qt::OtherFocusReason);
        }
    }

    void updateButtons()
    {
        const auto *item = cached && !loading ? tree->currentItem() : nullptr;
#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        inspectButton->setEnabled(canInspect(item));
#endif
        const bool entry = item && item->data(0, entryRole).isValid();
        const bool exit = item && item->data(0, exitRole).isValid();
        entryButton->setEnabled(entry);
        exitButton->setEnabled(exit);
        entryAction->setEnabled(entry);
        exitAction->setEnabled(exit);
        navigate->setEnabled(entry || exit);
        earlierPage->setEnabled(cached && !loading && canBrowseEarlier());
        laterPage->setEnabled(cached && !loading && publishedPage && publishedPage->next >= 0);
        updateBranchBar();
        queueReturnToCallUpdate();
    }

    bool canBrowseEarlier() const
    {
        return publishedPage && (!pageHistory.empty() || publishedPage->location.start > publishedPage->first ||
                                 publishedPage->location.entryFloor >= 0);
    }

    void showPagePosition(kshark_entry **rows, ssize_t size, int64_t rangeStart)
    {
        const auto &page = *publishedPage;
        const auto start = page.location.start;
        const bool earlier = canBrowseEarlier();
        const bool later = page.next >= 0;
        pager->setVisible(earlier || later);
        if (!earlier && !later)
            return;

        const auto &earliest = pageHistory.empty() ? page.location : pageHistory.front();
        const bool fromStart = earliest.start == page.first && earliest.entryFloor < 0;
        const auto label = fromStart ? QStringLiteral("Page %1").arg(pageHistory.size() + 1) : QStringLiteral("Mid-range");
        pagePosition->setText(later ? label : label + QStringLiteral(" (end)"));
        const auto rowLabel = [rows](ssize_t row) { return QStringLiteral("%1 (event #%2)").arg(traceTimestamp(rows[row]->ts)).arg(row); };
        const auto entryStart = page.location.entryFloor >= 0 ? page.location.entryFloor : start;
        auto description = QStringLiteral("Page starts at %1").arg(entryStart < size ? rowLabel(entryStart) : traceTimestamp(rangeStart));
        if (later)
            description += QStringLiteral("\nNext page starts at %1").arg(rowLabel(page.next));
        else
            description += QStringLiteral("\nEnd of the selected range");
        pagePosition->setToolTip(description);
        earlierPage->setText(pageHistory.empty() && earlier ? QStringLiteral("First page") : QStringLiteral("Earlier"));
    }

    void browsePage(bool forward)
    {
        if (!cached || loading || !publishedPage || (forward ? publishedPage->next < 0 : !canBrowseEarlier()))
            return;
        if (const auto *item = treeSelectionForReturn()) {
            const auto row = linkedSelectionRow();
            if (row >= 0 && (!outsideSelection || item->parent() != outsideSelection) && eventForCall(item, row) == row) {
                selectedPage = SelectedPage{publishedPage->location, pageHistory, row,
                    item->data(0, entryRole).toLongLong(), item->text(functionColumn)};
            }
        }
        if (forward) {
            pageHistory.push_back(publishedPage->location);
            focusPage = FocusPage{publishedPage->location.view, std::max(publishedPage->location.start, publishedPage->next),
                                  publishedPage->next};
        } else if (pageHistory.empty()) {
            focusPage = FocusPage{publishedPage->location.view, publishedPage->first};
        } else {
            focusPage = pageHistory.back();
            pageHistory.pop_back();
        }
        if (earlierPage->hasFocus() || laterPage->hasFocus())
            pagingFocus = forward;
        beginPageBrowse();
    }

    void beginPageBrowse()
    {
        followPending = false;
        rememberPageReading(*publishedPage);
        browsingPage = true;
        cached = false;
        updateButtons();
        scheduleRefresh(0);
    }

    ssize_t eventForCall(const QTreeWidgetItem *item, ssize_t original) const
    {
        const auto entry = item->data(0, entryRole).toLongLong();
        const auto returned = item->data(0, exitRole);
        if (original < 0 || original == entry)
            return entry;
        if ((returned.isValid() && returned.toLongLong() == original) ||
            (selectedRow == entry && linkedEvent == original))
            return original;
        const auto *data = window->traceDataStore();
        if (linkedEvent < 0 && selectedRow == original && original < data->size()) {
            const auto *event = data->rows()[original];
            if (functionEndpoint(event) == FunctionEndpoint::None && callSpans.containing(event, original) == item)
                return original;
        }
        return entry;
    }

#if defined(KS_HAS_TRACE_DETAILS_ROW_RETURN) && defined(KS_HAS_VIEWPORT_NEUTRAL_SELECTION)
    void showSelectedEventMenu()
    {
        auto *item = tree->currentItem();
        const auto index = tree->currentIndex();
        if (!cached || loading || !item || !item->isSelected() || !item->data(0, entryRole).isValid())
            return;
        const auto bounds = tree->viewport()->rect();
        auto row = tree->visualItemRect(item);
        if (row.height() <= 0)
            return;
        if (row.bottom() < bounds.top() || row.top() > bounds.bottom()) {
            tree->revealItem(item);
            row = tree->visualItemRect(item);
        }
        const auto visible = bounds.intersected(QRect(bounds.left(), row.top(), bounds.width(), row.height()));
        if (visible.isEmpty())
            return;
        const auto cell = visible.intersected(tree->visualRect(index));
        showEventMenu(item, index, QPoint(cell.isEmpty() ? visible.left() : cell.center().x(), visible.center().y()));
    }

    void showEventMenu(QTreeWidgetItem *item, const QModelIndex &index, const QPoint &point)
    {
        if (!cached || loading || !item || !index.isValid() || !item->data(0, entryRole).isValid())
            return;
        const QPersistentModelIndex source(index.siblingAtColumn(0));
        const auto origin = eventForCall(item, originalSelectedEvent(window));
        auto *menu = new QMenu(tree);
        menu->setObjectName(QStringLiteral("funcgraph-call-tree-event-menu"));
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        const auto addEndpoint = [&](const QString &title, int role) {
            if (!item->data(0, role).isValid())
                return;
            menu->addAction(title, this, [this, source, role, origin] {
                if (!source.isValid() || !cached || loading)
                    return;
                const auto endpoint = source.data(role);
                if (!endpoint.isValid())
                    return;
                const auto row = endpoint.toLongLong();
                auto *events = window->viewPtr();
                window->showLinkedTraceDetailsTab(this, events, tree, origin);
                window->selectTraceRow(row);
                events->eventTable()->setFocus(Qt::OtherFocusReason);
            });
        };
        addEndpoint(QStringLiteral("Open entry in Events"), entryRole);
        addEndpoint(QStringLiteral("Open return in Events"), exitRole);
        if (auto *root = focusTarget(item); root && root != branchRoot) {
            auto *action = menu->addAction(QStringLiteral("Focus branch"), this, [this, source, item] {
                if (source.isValid())
                    focusBranch(item);
            });
            action->setObjectName(QStringLiteral("funcgraph-call-tree-focus-branch"));
        }
        menu->popup(tree->viewport()->mapToGlobal(point));
    }
#endif

    void jump(int role, bool explicitJump = true)
    {
        const auto *item = tree->currentItem();
        const auto *data = window->traceDataStore();
        if (!cached || loading || !item || !item->data(0, role).isValid())
            return;
        const auto original = originalSelectedEvent(window);
        const auto row = explicitJump ? item->data(0, role).toLongLong() : eventForCall(item, original);
        if (row < 0 || row >= data->size())
            return;
        if (explicitJump)
            window->revealTraceRow(row);
        else
            selectOriginalEvent(window, row);
#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        followTimelineCall(window, row, explicitJump || original != row);
#endif
        if (!(data->rows()[row]->visible & KS_TEXT_VIEW_FILTER_MASK))
            window->statusBar()->showMessage(QString::fromLatin1("The event list filter hides this row."), 5000);
    }

    ReadingState captureReadingState() const
    {
        ReadingState state;
        state.horizontal = tree->horizontalScrollBar()->value();
        if (branchRoot)
            state.branch = branchRoot->data(0, entryRole).toLongLong();
        if (const auto *item = tree->currentItem(); item && item->data(0, entryRole).isValid()) {
            state.selected = item->data(0, entryRole).toLongLong();
            state.outsideSelection = outsideSelection && item->parent() == outsideSelection;
        }
        if (const auto *item = tree->itemAt(QPoint(4, 1)); item && item->data(0, entryRole).isValid())
            state.top = item->data(0, entryRole).toLongLong();
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            if ((*it)->isExpanded() && (*it)->data(0, entryRole).isValid())
                state.expanded.insert((*it)->data(0, entryRole).toLongLong());
        return state;
    }

#if defined(KS_HAS_TRACE_APPEND_NOTIFICATION) || defined(KS_HAS_ROW_REORDER_NOTIFICATION)
    static PageBookmark bookmarkPage(const FocusPage &page)
    {
        return {page.start == std::get<5>(page.view) ? std::nullopt : std::optional(page.start), page.entryFloor};
    }

    std::optional<int64_t> capturedRangeClock() const
    {
        kshark_context *context = nullptr;
        if (capturedRange && capturedRange->clockStream && kshark_instance(&context))
            if (const auto *recording = kshark_get_data_stream(context, *capturedRange->clockStream))
                return streamClockOffset(*recording);
        return {};
    }

    void captureReorderedReading()
    {
        auto &saved = reorderedReading.emplace(ReorderedReading{
            readingState ? *readingState : captureReadingState(), {}, selectedRow, linkedEvent, selectionCleared, followPending});
        saved.rangeClock = capturedRangeClock();
        if (pagingAfterReorder) {
            saved.paging = std::exchange(pagingAfterReorder, {});
        } else if (focusPage || publishedPage) {
            const auto &current = focusPage ? *focusPage : publishedPage->location;
            auto &paging = saved.paging.emplace(BookmarkedPaging{current.view, bookmarkPage(current), {}, {}});
            for (const auto &page : pageHistory)
                if (page.view == current.view)
                    paging.history.push_back(bookmarkPage(page));
            for (const auto &reading : pageReadings) {
                if (reading.location.view != current.view)
                    continue;
                paging.readings.push_back({bookmarkPage(reading.location), reading.cpu, reading.state});
            }
            if (selectedPage && selectedPage->location.view == current.view && selectedPage->linkedRow == linkedSelectionRow()) {
                auto &selection = paging.selection.emplace(BookmarkedSelection{bookmarkPage(selectedPage->location), {},
                    selectedPage->linkedRow, selectedPage->entry, selectedPage->name, revealAfterPaging});
                for (const auto &page : selectedPage->history)
                    if (page.view == current.view)
                        selection.history.push_back(bookmarkPage(page));
            }
            if (browsingPage && publishedPage && !(current == publishedPage->location)) {
                const auto reading = findPageReading(current, publishedPage->cpu);
                saved.layout = reading == pageReadings.end() ? ReadingState{} : reading->state;
            }
        }
        const auto *data = window->traceDataStore();
        const auto keep = [&saved, data](ssize_t row) {
            if (row >= 0 && row < data->size())
                saved.anchors.insert(row, data->rows()[row]);
        };
        const auto keepLayout = [&keep](const ReadingState &layout) {
            for (const auto row : layout.expanded)
                keep(row);
            for (const auto row : {layout.selected, layout.top, layout.branch})
                keep(row);
        };
        keepLayout(saved.layout);
        keep(saved.selected);
        keep(saved.linked);
        if (saved.paging) {
            const auto keepPage = [&keep](const PageBookmark &page) {
                keep(page.start.value_or(-1));
                keep(page.entryFloor);
            };
            keepPage(saved.paging->current);
            for (const auto &page : saved.paging->history)
                keepPage(page);
            for (const auto &reading : saved.paging->readings) {
                keepPage(reading.page);
                keepLayout(reading.layout);
            }
            if (const auto &selection = saved.paging->selection) {
                keepPage(selection->page);
                for (const auto &page : selection->history)
                    keepPage(page);
                keep(selection->linkedRow);
                keep(selection->entry);
            }
        }
    }

    void restoreReorderedReading()
    {
        auto saved = std::exchange(reorderedReading, {});
        if (!saved)
            return;
        if (saved->rangeClock && capturedRange) {
            if (const auto clock = capturedRangeClock(); clock && clock != saved->rangeClock) {
                capturedRange->interval = shiftViewRange(capturedRange->interval, __int128(*clock) - *saved->rangeClock);
                updateCapturedRangeLabel();
            }
        }
        observedMarker = activeMarkerRow(window->traceMarkers());
        const auto *data = window->traceDataStore();
        QHash<ssize_t, ssize_t> relocated;
        for (auto anchor = saved->anchors.cbegin(); anchor != saved->anchors.cend(); ++anchor) {
            const auto row = data->rowOf(anchor.value());
            if (row >= 0)
                relocated.insert(anchor.key(), row);
        }
        const auto relocate = [&relocated](ssize_t row) { return relocated.value(row, -1); };
        selectedRow = relocate(saved->selected);
        linkedEvent = relocate(saved->linked);
        selectionCleared = saved->cleared;
        followPending = saved->follow;
        const auto relocateLayout = [&relocate](ReadingState &layout) {
            layout.selected = relocate(layout.selected);
            layout.top = relocate(layout.top);
            layout.branch = relocate(layout.branch);
            QSet<ssize_t> expanded;
            for (const auto row : layout.expanded) {
                const auto actual = relocate(row);
                if (actual >= 0)
                    expanded.insert(actual);
            }
            layout.expanded = std::move(expanded);
        };
        relocateLayout(saved->layout);
        readingState = std::move(saved->layout);
        if (saved->paging) {
            const auto relocatePage = [&relocate](PageBookmark &page) {
                if (page.start) {
                    *page.start = relocate(*page.start);
                    if (*page.start < 0)
                        return false;
                }
                if (page.entryFloor >= 0) {
                    page.entryFloor = relocate(page.entryFloor);
                    if (page.entryFloor < 0)
                        return false;
                }
                return true;
            };
            auto &paging = *saved->paging;
            if (relocatePage(paging.current)) {
                auto &restored = pagingAfterReorder.emplace(BookmarkedPaging{paging.view, paging.current, {}, {}});
                const auto relocateHistory = [&relocatePage](std::vector<PageBookmark> &previous, std::vector<PageBookmark> &next) {
                    for (auto &page : previous)
                        if (relocatePage(page))
                            next.push_back(page);
                };
                relocateHistory(paging.history, restored.history);
                for (auto &reading : paging.readings) {
                    if (!relocatePage(reading.page))
                        continue;
                    relocateLayout(reading.layout);
                    restored.readings.push_back(std::move(reading));
                }
                if (auto &selection = paging.selection; selection && relocatePage(selection->page)) {
                    const auto row = relocate(selection->linkedRow);
                    const auto entry = relocate(selection->entry);
                    if (row >= 0 && entry >= 0) {
                        auto &target = restored.selection.emplace(BookmarkedSelection{selection->page, {}, row, entry,
                            std::move(selection->name), selection->reveal});
                        relocateHistory(selection->history, target.history);
                    }
                }
            }
        }
    }

    void restoreReorderedPaging(const RequestedView &requested, ssize_t selectionRow)
    {
        auto saved = std::exchange(pagingAfterReorder, {});
        if (!saved)
            return;
        const auto first = std::get<5>(requested), last = std::get<6>(requested);
        const auto foldedStart = std::get<7>(requested);
        auto view = saved->view;
        std::tie(std::get<5>(view), std::get<6>(view), std::get<7>(view)) = std::make_tuple(first, last, foldedStart);
        if (view != requested)
            return;
        const auto rebind = [&](const PageBookmark &page) -> std::optional<FocusPage> {
            const auto start = page.start.value_or(first);
            if ((page.start && (start < first || start >= last)) || page.entryFloor >= last ||
                (page.entryFloor >= 0 && page.entryFloor < first && foldedStart == INT64_MAX))
                return {};
            return FocusPage{requested, start, page.entryFloor};
        };
        const auto rebindHistory = [&rebind](const std::vector<PageBookmark> &history, const FocusPage &destination) {
            std::vector<FocusPage> previous;
            const auto order = [](const FocusPage &page) { return std::make_pair(page.start, page.entryFloor); };
            for (const auto &bookmark : history) {
                if (const auto page = rebind(bookmark); page && order(*page) < order(destination) &&
                    (previous.empty() || order(previous.back()) < order(*page)))
                    previous.push_back(*page);
            }
            return previous;
        };
        if (const auto current = rebind(saved->current)) {
            focusPage = current;
            pageHistory = rebindHistory(saved->history, *current);
            for (auto &reading : saved->readings)
                if (const auto page = rebind(reading.page))
                    pageReadings.push_back({*page, reading.cpu, std::move(reading.layout)});
            if (auto &selection = saved->selection; selection && selection->linkedRow == selectionRow && selection->entry < last) {
                if (const auto target = rebind(selection->page)) {
                    selectedPage = SelectedPage{*target, rebindHistory(selection->history, *target), selection->linkedRow,
                        selection->entry, std::move(selection->name)};
                    if (selection->reveal && *current == *target) {
                        revealAfterPaging = true;
                        browsingPage = true;
                    }
                }
            }
        }
    }
#endif

    std::deque<PageReading>::iterator findPageReading(const FocusPage &page, int cpu)
    {
        return std::find_if(pageReadings.begin(), pageReadings.end(), [&](const PageReading &reading) {
            return reading.cpu == cpu && reading.location == page;
        });
    }

    void rememberPageReading(const PublishedPage &page)
    {
        constexpr size_t pageReadingLimit = 8;
        if (const auto existing = findPageReading(page.location, page.cpu); existing != pageReadings.end())
            pageReadings.erase(existing);
        else if (pageReadings.size() == pageReadingLimit)
            pageReadings.pop_front();
        pageReadings.push_back({page.location, page.cpu, captureReadingState()});
    }

    void restoreTreeLayout(const ReadingState &state)
    {
        for (const auto row : state.expanded)
            if (auto *item = endpoints.value(row))
                item->setExpanded(true);
        if (auto *root = endpoints.value(state.branch); root && root->childCount())
            setBranch(root);
    }

    void restoreTreeScroll(const ReadingState &state)
    {
        if (auto *anchor = endpoints.value(state.top); inBranch(anchor, branchRoot))
            tree->revealItem(visibleTreeAncestor(anchor), QAbstractItemView::PositionAtTop);
        tree->horizontalScrollBar()->setValue(state.horizontal);
    }

    void restoreReadingState(bool follow)
    {
        if (!readingState)
            return;
        restoreTreeLayout(*readingState);
        if (!follow) {
            auto *selection = endpoints.value(readingState->selected);
            tree->setCurrentItem(inBranch(selection, branchRoot) ? visibleTreeAncestor(selection) : nullptr);
            restoreTreeScroll(*readingState);
        }
        readingState.reset();
    }

    QTreeWidgetItem *visibleTreeAncestor(QTreeWidgetItem *item) const
    {
        const auto *viewParent = branchRoot ? branchRoot->parent() : nullptr;
        for (auto *parent = item ? item->parent() : nullptr; parent && parent != viewParent; parent = parent->parent())
            if (!parent->isExpanded())
                item = parent;
        return item;
    }

    static QTreeWidgetItem *branchFor(QTreeWidgetItem *item)
    {
        return item && item->childCount() && item->data(0, entryRole).isValid() ? item : nullptr;
    }

    static QTreeWidgetItem *focusTarget(QTreeWidgetItem *item)
    {
        return branchFor(item && !item->childCount() ? item->parent() : item);
    }

    QTreeWidgetItem *parentOfBranch() const
    {
        return branchRoot ? branchFor(branchRoot->parent()) : nullptr;
    }

    bool needsFocusShortcut(QTreeWidgetItem *item) const
    {
        const auto *target = focusTarget(item);
        if (!target || target == branchRoot)
            return false;
        int levels = tree->rootIsDecorated() ? 1 : 0;
        const auto *viewParent = branchRoot ? branchRoot->parent() : nullptr;
        for (auto *parent = item->parent(); parent && parent != viewParent; parent = parent->parent())
            ++levels;
        if (levels < 3)
            return false;
        const int start = tree->header()->sectionViewportPosition(functionColumn);
        const int end = std::min(start + tree->columnWidth(functionColumn), tree->viewport()->width());
        const int available = end - std::max(0, start + levels * tree->indentation());
        const auto metrics = tree->fontMetrics();
        const int readable = std::min(metrics.horizontalAdvance(item->text(functionColumn)) + 8,
                                      metrics.horizontalAdvance(QStringLiteral("function")));
        return available < readable;
    }

    void fitBranchCaption()
    {
        if (branchBar->isHidden())
            return;
        const auto metrics = branchLabel->fontMetrics();
        const int available = branchBar->contentsRect().width();
        const int gap = std::max(0, branchBar->style()->pixelMetric(QStyle::PM_LayoutHorizontalSpacing, nullptr, branchBar));
        const auto width = [](const QPushButton *button) {
            return button->isHidden() ? 0 : button->sizeHint().width();
        };
        const int parentWidth = width(parentBranchButton), fullWidth = width(fullTree), focusWidth = width(focusBranchButton);
        const int navigationWidth = parentWidth + fullWidth + (parentWidth && fullWidth ? gap : 0);
        const int actionsWidth = focusWidth + navigationWidth + (focusWidth && navigationWidth ? gap : 0);
        branchNavigationLayout->setDirection(navigationWidth > available ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        branchActionsLayout->setDirection(actionsWidth > available ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        const int inlineCaptionWidth = available - actionsWidth - gap;
        const bool stacked = metrics.horizontalAdvance(branchCaption) > inlineCaptionWidth;
        if (branchLayout->stretch(0) != (stacked ? 0 : 1))
            branchLayout->setStretch(0, stacked ? 0 : 1);
        branchLayout->setDirection(stacked ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        const auto visible = metrics.elidedText(branchCaption, Qt::ElideMiddle, std::max(0, stacked ? available : inlineCaptionWidth));
        if (visible != branchLabel->text())
            branchLabel->setText(visible);
    }

    void updateBranchBar()
    {
        auto *item = cached && !loading ? tree->currentItem() : nullptr;
        const bool suggest = item && needsFocusShortcut(item);
        const bool scoped = cached && !loading && branchRoot;
        if (suggest || scoped) {
            branchCaption = suggest ? QStringLiteral("Selected: %1").arg(item->text(functionColumn))
                                    : QStringLiteral("Focused branch: %1").arg(branchRoot->text(functionColumn));
            branchLabel->setAccessibleName(branchCaption);
            branchLabel->setToolTip(suggest && scoped ? QStringLiteral("%1\nFocused branch: %2").arg(branchCaption, branchRoot->text(functionColumn)) : branchCaption);
        }
        focusBranchButton->setVisible(suggest);
        parentBranchButton->setVisible(scoped && parentOfBranch());
        fullTree->setVisible(scoped);
        branchNavigation->setVisible(scoped);
        branchBar->setVisible(suggest || scoped);
        fitBranchCaption();
    }

    static bool inBranch(const QTreeWidgetItem *item, const QTreeWidgetItem *root)
    {
        if (!root)
            return item != nullptr;
        for (; item; item = item->parent())
            if (item == root)
                return true;
        return false;
    }

    QTreeWidgetItem *treeSelectionForReturn() const
    {
        auto *item = cached && !loading ? tree->currentItem() : nullptr;
        return item && item->isSelected() && item->data(0, entryRole).isValid() && inBranch(item, branchRoot) ? item : nullptr;
    }

    ssize_t linkedSelectionRow() const
    {
        if (selectionCleared || selectedRow >= 0)
            return selectionCleared ? -1 : selectedRow;
        auto *markers = window->traceMarkers();
        return markers->getState() == DualMarkerState::A ? markers->markerAPos() : markers->markerBPos();
    }

    bool canReturnToSelectedPage() const
    {
        return cached && !loading && selectedPage && publishedPage && selectedPage->linkedRow == linkedSelectionRow() &&
               selectedPage->location.view == publishedPage->location.view &&
               !(selectedPage->location == publishedPage->location);
    }

    void revealSelectedCall()
    {
        if (auto *item = treeSelectionForReturn()) {
            const auto row = tree->visualItemRect(item);
            if (!row.isValid() || row.top() < 0 || row.bottom() >= tree->viewport()->height()) {
                const int horizontal = tree->horizontalScrollBar()->value();
                revealBranchItem(item, QAbstractItemView::PositionAtCenter);
                tree->horizontalScrollBar()->setValue(horizontal);
                queueReturnToCallUpdate();
            }
            tree->setFocus(Qt::OtherFocusReason);
        } else if (canReturnToSelectedPage()) {
            focusPage = selectedPage->location;
            pageHistory = selectedPage->history;
            revealAfterPaging = true;
            tree->setFocus(Qt::OtherFocusReason);
            beginPageBrowse();
        }
    }

    void queueReturnToCallUpdate()
    {
        if (isVisible() && !returnToCallRefresh.isActive())
            returnToCallRefresh.start(0);
    }

    void updateReturnToCall()
    {
        const auto *item = treeSelectionForReturn();
        const auto *viewport = tree->viewport();
        const auto row = item ? tree->visualItemRect(item) : QRect();
        const auto bounds = viewport->rect();
        const bool returnToPage = !item && canReturnToSelectedPage();
        const bool rowVisible = row.isValid() && row.bottom() >= bounds.top() && row.top() <= bounds.bottom();
        if ((!item && !returnToPage) || rowVisible) {
            returnToCall->hide();
            return;
        }
        const auto label = returnToPage ? QStringLiteral("Return to selected call") : QStringLiteral("Bring selected call into view");
        if (returnToCall->text() != label)
            returnToCall->setText(label);
        const auto size = returnToCall->sizeHint();
        constexpr int margin = 6;
        if (size.width() + 2 * margin > bounds.width() || size.height() + 2 * margin > bounds.height()) {
            returnToCall->hide();
            return;
        }
        const auto tooltip = returnToPage ?
            QStringLiteral("Return to the Call Tree page containing %1 without moving the timeline (C).").arg(selectedPage->name) :
            QStringLiteral("Show %1 in Call Tree without changing the selected event or timeline (C).").arg(item->text(functionColumn));
        if (returnToCall->toolTip() != tooltip)
            returnToCall->setToolTip(tooltip);
        const auto corner = viewport->mapTo(tree, bounds.bottomRight());
        const QRect target(corner - QPoint(size.width() + margin - 1, size.height() + margin - 1), size);
        if (target != returnToCall->geometry())
            returnToCall->setGeometry(target);
        if (returnToCall->isHidden()) {
            returnToCall->show();
            returnToCall->raise();
        }
    }

    void setBranch(QTreeWidgetItem *root)
    {
        if (root == branchRoot)
            return;
        branchRoot = root;
        tree->showBranch(root);
        updateBranchBar();
        queueReturnToCallUpdate();
    }

    void revealBranchItem(QTreeWidgetItem *item, QAbstractItemView::ScrollHint hint = QAbstractItemView::EnsureVisible)
    {
        if (!inBranch(item, branchRoot))
            return;
        const auto *viewParent = branchRoot ? branchRoot->parent() : nullptr;
        for (auto *parent = item->parent(); parent && parent != viewParent; parent = parent->parent())
            parent->setExpanded(true);
        tree->revealItem(item, hint);
    }

    void focusBranch(QTreeWidgetItem *item)
    {
        auto *root = cached && !loading ? focusTarget(item) : nullptr;
        if (!root || root == branchRoot)
            return;
        auto *current = tree->currentItem();
        setBranch(root);
        root->setExpanded(true);
        const bool keepCurrent = inBranch(current, root);
        tree->setCurrentItem(keepCurrent ? current : nullptr);
        revealBranchItem(keepCurrent ? current : item);
        updateBranchBar();
        tree->setFocus(Qt::OtherFocusReason);
    }

    void widenBranch(QTreeWidgetItem *root)
    {
        if (!cached || loading || !branchRoot || root == branchRoot)
            return;
        auto *current = tree->currentItem();
        auto *anchor = current ? current : branchRoot;
        setBranch(root);
        if (current && tree->currentItem() != current)
            tree->setCurrentItem(current);
        revealBranchItem(anchor);
        tree->setFocus(Qt::OtherFocusReason);
    }

    void highlight(ssize_t row, kshark_entry **rows, bool reveal = true)
    {
        auto *match = endpoints.value(row);
        if (!match && row >= 0 && outsideSelection && row == selectedRow)
            match = outsideSelection->child(0);
        if (!match && row >= 0 && linkedEvent < 0 && functionEndpoint(rows[row]) == FunctionEndpoint::None)
            match = callSpans.containing(rows[row], row);
        if (!reveal) {
            tree->setCurrentItem(inBranch(match, branchRoot) ? visibleTreeAncestor(match) : nullptr);
            return;
        }
        if (!match) {
            tree->clearSelection();
            tree->setCurrentItem(nullptr);
            return;
        }
        auto *previousBranch = branchRoot;
        if (!inBranch(match, branchRoot))
            setBranch(nullptr);
        if (previousBranch == branchRoot && tree->currentItem() == match && match->isSelected())
            return;
        tree->setCurrentItem(match);
        revealBranchItem(match);
    }

#ifdef KS_HAS_TASK_TRACK_EXTENSION
    struct OutsideLookup {
        int64_t boundary;
        CallEndpointLookup scan;
    };

    const Call *lookupOutsideCall(ssize_t row, kshark_entry **rows, ssize_t size, int64_t boundary, bool before)
    {
        if (!outsideLookup || outsideLookup->scan.row != row || outsideLookup->boundary != boundary) {
            outsideLookup.reset();
            auto scan = CallEndpointLookup::begin(row, rows[row]);
            if (!scan)
                return nullptr;
            outsideLookup = OutsideLookup{boundary, std::move(*scan)};
        }
        auto &lookup = outsideLookup->scan;
        if (lookup.advance(rows, size, boundary, before))
            scheduleRefresh(0);
        return lookup.call ? &*lookup.call : nullptr;
    }
#endif

    bool updateOutsideSelection(ssize_t row, kshark_entry **rows, ssize_t size, int64_t low, int64_t high)
    {
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        if (row >= 0 && !endpoints.contains(row)) {
            const auto *entry = rows[row];
            if (entry->ts < low || entry->ts > high) {
                const Call *call = nullptr;
                StreamEvents source;
                if (const auto *index = indexedTaskCalls(window, entry->stream_id, entry->pid)) {
                    outsideLookup.reset();
                    call = callAt(*index, row);
                    if (!call)
                        call = callReturningAt(*index, row);
                    source = index->streams.value(entry->stream_id);
                } else {
                    const bool before = entry->ts < low;
                    call = lookupOutsideCall(row, rows, size, before ? low : high, before);
                    if (call)
                        source = outsideLookup->scan.events;
                }
                if (call && call->exit >= 0 && (callEndTime(*call, rows) < low || rows[call->entry]->ts > high)) {
                    if (outsideSelection && outsideSelection->child(0)->data(0, entryRole).toLongLong() == call->entry)
                        return true;
                    delete std::exchange(outsideSelection, nullptr);
                    auto *group = new QTreeWidgetItem(QStringList{QStringLiteral("Selection outside time range")});
                    group->setFlags(Qt::ItemIsEnabled);
                    group->addChild(new CallTreeItem(*call, *rows[call->entry], functionName(source, call->address)));
                    outsideSelection = group;
                    tree->insertTopLevelItem(0, group);
                    group->setFirstColumnSpanned(true);
                    group->setExpanded(true);
                    return true;
                }
            } else {
                outsideLookup.reset();
            }
        } else {
            outsideLookup.reset();
        }
#endif
        delete std::exchange(outsideSelection, nullptr);
        return false;
    }

    void clearTree()
    {
        branchRoot = nullptr;
        endpoints.clear();
        callSpans = {};
        outsideSelection = nullptr;
        tree->discardItems();
    }

    void syncTimelineHover()
    {
        tree->setLinkedHoverItem(!treeRetained && isVisible() && timelineHoveredCall >= 0
                                 ? endpoints.value(timelineHoveredCall) : nullptr);
    }

    auto findRecentPage(const PageKey &key)
    {
        return std::find_if(recentPages.begin(), recentPages.end(), [&](const RecentPageRows &recent) {
            return recent.rows.summary.key == key;
        });
    }

    void replacePageRows(const PublishedPage &page, PageRows &incoming)
    {
        if (browsingPage && publishedPage && publishedSummary.count > 0 &&
            publishedPage->location.view == page.location.view) {
            branchRoot = nullptr;
            tree->showBranch(nullptr);
            delete std::exchange(outsideSelection, nullptr);
            const auto detached = tree->invisibleRootItem()->takeChildren();
            PageRows outgoing{publishedSummary, std::move(endpoints), std::move(callSpans), {}};
            outgoing.roots.reserve(detached.size());
            for (auto *root : detached)
                outgoing.roots.emplace_back(root);
            constexpr size_t detachedPageLimit = 2;
            if (const auto previous = findRecentPage(outgoing.summary.key); previous != recentPages.end())
                recentPages.erase(previous);
            else if (recentPages.size() == detachedPageLimit)
                recentPages.pop_front();
            recentPages.push_back({*publishedPage, std::move(outgoing)});
        } else {
            clearTree();
        }

        QList<QTreeWidgetItem *> roots;
        roots.reserve(int(incoming.roots.size()));
        for (auto &root : incoming.roots)
            roots.append(root.release());
        endpoints = std::move(incoming.endpoints);
        callSpans = std::move(incoming.spans);
        tree->addTopLevelItems(roots);
        publishedSummary = incoming.summary;
        publishedPage = page;
    }

    void retainTreeDuringBuild()
    {
        if (treeRetained)
            return;
        treeRetained = true;
        syncTimelineHover();
        const auto *focus = window->focusWidget();
        restoreTreeFocus = focus && (focus == tree || tree->isAncestorOf(focus));
        if (auto *menu = tree->findChild<QMenu *>(QStringLiteral("funcgraph-call-tree-event-menu")))
            menu->hide();
        tree->setEnabled(false);
        retainedFocus = window->focusWidget();
    }

    void releaseTree(bool restoreFocus)
    {
        if (!std::exchange(treeRetained, false))
            return;
        tree->setEnabled(true);
        syncTimelineHover();
        if (restoreFocus && restoreTreeFocus && isVisible() && window->focusWidget() == retainedFocus)
            tree->setFocus(Qt::OtherFocusReason);
        restoreTreeFocus = false;
        retainedFocus.clear();
    }

    void showBuildStatus(const QString &phase)
    {
        auto text = QStringLiteral("Building call tree… · ") + phase;
        if (tree->topLevelItemCount() > 0)
            text += QStringLiteral(" · Previous page shown");
        if (summary->text() != text)
            summary->setText(text);
    }

    static FunctionEndpoint functionEndpoint(const kshark_entry *entry)
    {
        kshark_context *context = nullptr;
        if (!entry || entry->event_id < 0 || !kshark_instance(&context))
            return FunctionEndpoint::None;
        return streamEvents(context, entry->stream_id).functionEndpoint(entry->event_id);
    }

    static bool hasMarkerRange(ssize_t markA, ssize_t markB, ssize_t size)
    {
        return markA >= 0 && markA < size && markB >= 0 && markB < size;
    }

    void invalidatePage(int delay)
    {
        pending.reset();
#if defined(KS_HAS_TRACE_APPEND_NOTIFICATION) || defined(KS_HAS_ROW_REORDER_NOTIFICATION)
        pagingAfterReorder.reset();
#endif
        readProgress->hide();
        focusPage.reset();
        pageHistory.clear();
        pageReadings.clear();
        selectedPage.reset();
        recentPages.clear();
        browsingPage = false;
        revealAfterPaging = false;
        pagingFocus.reset();
        cached = quickRange = false;
        updateButtons();
        scheduleRefresh(delay);
    }

    void refresh()
    {
        if (loading || !isVisible())
            return;
        const auto *data = window->traceDataStore();
        const auto size = data->size();
        auto **rows = data->rows();
        if (size <= 0 || !rows) {
            cached = false;
            pending.reset();
            readProgress->hide();
            readingState.reset();
#if defined(KS_HAS_TRACE_APPEND_NOTIFICATION) || defined(KS_HAS_ROW_REORDER_NOTIFICATION)
            pagingAfterReorder.reset();
#endif
            cpuScan.reset();
            rawScans = {};
            focusPage.reset();
            pageHistory.clear();
            pageReadings.clear();
            selectedPage.reset();
            recentPages.clear();
            browsingPage = false;
            revealAfterPaging = false;
            publishedPage.reset();
            clearTree();
            releaseTree(false);
            pager->hide();
            updateButtons();
            summary->setText(QStringLiteral("Open a trace-cmd file with function_graph events."));
            return;
        }
        auto *markers = window->traceMarkers();
        const auto markA = markers->markerAPos(), markB = markers->markerBPos();
        const bool between = !capturedRange && hasMarkerRange(markA, markB, size);
        const auto pos = markers->getState() == DualMarkerState::A ? markA : markB;
        const auto activeRow = pos >= 0 && pos < size ? pos : -1;
        const auto *active = activeRow >= 0 ? rows[activeRow] : nullptr;
        const auto candidate = selectedRow >= 0 && selectedRow < size ? selectedRow : activeRow;
        const auto focusRow = capturedRange && (candidate < 0 || rows[candidate]->stream_id != capturedRange->target.stream ||
                              rows[candidate]->pid != capturedRange->target.pid || rows[candidate]->ts < capturedRange->interval.first ||
                              rows[candidate]->ts > capturedRange->interval.second) ? -1 : candidate;
        const auto highlightRow = selectionCleared ? -1 : focusRow;
        const auto *histo = window->graphPtr()->glPtr()->model()->histo();
        const auto low = capturedRange ? capturedRange->interval.first : between ? std::min(rows[markA]->ts, rows[markB]->ts) : histo->min;
        const auto high = capturedRange ? capturedRange->interval.second : between ? std::max(rows[markA]->ts, rows[markB]->ts) : histo->max;
        const auto selection = capturedRange ? Task : static_cast<Scope>(scope->currentIndex());
        const auto *target = focusRow >= 0 ? rows[focusRow] : nullptr;
        std::optional<CallTreeTarget> scopeTarget;
        if (capturedRange)
            scopeTarget = capturedRange->target;
        else if (target && selection != All)
            scopeTarget = CallTreeTarget{target->stream_id, target->pid, target->cpu};
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        else if (selection == Task)
            scopeTarget = timelineCallTreeTarget(window);
#endif
        const int stream = scopeTarget ? scopeTarget->stream : -1;
        const int task = scopeTarget && selection == Task ? scopeTarget->pid : -1;
        int cpu = scopeTarget && (selection == Cpu || task == 0) ? scopeTarget->cpu : -1;
        if (selection == Cpu) {
            if (cpuFocusRow != focusRow) {
                cpuFocusRow = focusRow;
                cpuFocusEntry = cpu;
            }
            if (cpuScan)
                cpuFocusEntry = cpuScan->migratedReturns.value(focusRow, cpuFocusEntry);
            cpu = cpuFocusEntry;
        }
        const ssize_t first = std::lower_bound(rows, rows + size, low,
            [](const kshark_entry *entry, int64_t time) { return entry->ts < time; }) - rows;
        const ssize_t last = std::upper_bound(rows + first, rows + size, high,
            [](int64_t time, const kshark_entry *entry) { return time < entry->ts; }) - rows;
        int64_t foldedViewStart = INT64_MAX;
#ifdef KS_FTRACE_TEXT_FORMAT
        if (first > 0 && low <= data->latestTextLeafEnd())
            foldedViewStart = low;
#endif
        const auto pageStartTime = [&](ssize_t begin) { return begin > first && begin < size ? rows[begin]->ts : low; };
        const RequestedView requested{between, selection, stream, task, selection == Cpu ? -1 : cpu, first, last,
                                      foldedViewStart};
#if defined(KS_HAS_TRACE_APPEND_NOTIFICATION) || defined(KS_HAS_ROW_REORDER_NOTIFICATION)
        restoreReorderedPaging(requested, highlightRow);
#endif
        if (!recentPages.empty() && recentPages.back().page.location.view != requested)
            recentPages.clear();
        if (selectedPage && (selectedPage->location.view != requested || selectedPage->linkedRow != highlightRow)) {
            selectedPage.reset();
            revealAfterPaging = false;
        }
        if (!pageReadings.empty() && pageReadings.back().location.view != requested)
            pageReadings.clear();
        if (focusPage && focusPage->view != requested) {
            focusPage.reset();
            pageHistory.clear();
            browsingPage = false;
            pagingFocus.reset();
        }
        ssize_t viewBegin = focusPage ? focusPage->start : first;
        ssize_t viewEnd = std::min(last, viewBegin + rowLimit);
        ssize_t entryFloor = focusPage ? focusPage->entryFloor : -1;
        const bool followInRange = followPending && !selectionCleared && focusRow >= first && focusRow < last;
        const auto planFocusPage = [&](ssize_t anchor) {
            const auto start = std::max(first, anchor - itemLimit / 2);
            if (start == viewBegin && entryFloor < 0)
                return false;
            pageHistory.clear();
            browsingPage = false;
            focusPage = FocusPage{requested, start};
            return true;
        };
        const Scan *index = nullptr;
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        if (selection == Task && task > 0)
            index = indexedTaskCalls(window, stream, task);
#endif
        if (followInRange && (focusRow < viewBegin || focusRow >= viewEnd)) {
            const auto endpoint = functionEndpoint(target);
            auto anchor = focusRow;
            bool absent = endpoint == FunctionEndpoint::None && selectedRow < 0;
            if (!index) {
                if (endpoint == FunctionEndpoint::Entry)
                    absent = focusRow < viewBegin - contextRows || focusRow >= viewEnd;
                else if (endpoint == FunctionEndpoint::Return)
                    absent = focusRow < viewBegin || focusRow >= viewEnd + contextRows;
            }
#ifdef KS_HAS_TASK_TRACK_EXTENSION
            else if (endpoint != FunctionEndpoint::None) {
                const auto *call = endpoint == FunctionEndpoint::Entry ? callAt(*index, focusRow) : callReturningAt(*index, focusRow);
                if (call) {
                    absent = call->entry >= viewEnd || call->exit < 0 ||
                        completedCallEndsBefore(*call, rows, viewBegin, pageStartTime(viewBegin));
                    anchor = std::max(first, call->entry);
                }
            }
#endif
            if (absent && planFocusPage(anchor)) {
                viewBegin = focusPage->start;
                viewEnd = std::min(last, viewBegin + rowLimit);
                entryFloor = -1;
            }
        }
        const bool rangeLimited = viewBegin != first || viewEnd != last || entryFloor >= 0;
        const auto repageForSelection = [&](const Endpoints &items, bool limited) {
            if (!limited || !followInRange || items.contains(focusRow) || functionEndpoint(target) == FunctionEndpoint::None ||
                !planFocusPage(focusRow))
                return false;
            timer.start(0);
            return true;
        };
        const ScanWindow scanWindow{stream, viewBegin, viewEnd};
        const bool scanCpu = selection == Cpu && scopeTarget.has_value();
        const bool reuseCpuScan = scanCpu && cpuScan && cpuScan->window == scanWindow;
        const auto *scan = reuseCpuScan ? &cpuScan->result : index;
        const RawScanKey rawKey{selection, stream, task, cpu, viewBegin, viewEnd};
        const bool cacheRawScan = !scanCpu && !index && viewEnd - viewBegin >= treeScanRowsPerTick;
        const auto key = std::make_tuple(between, selection, stream, task, cpu, viewBegin, viewEnd, viewBegin > first, viewEnd < last,
                                         index != nullptr, entryFloor, foldedViewStart);
        if (cached && key == lastKey) {
            publishedPage->location.view = requested;
            publishedPage->first = first;
            if (repageForSelection(endpoints, publishedSummary.limited))
                return;
            const bool outside = updateOutsideSelection(selectedRow == focusRow ? focusRow : -1, rows, size, low, high);
            if (std::exchange(followPending, false) || outside)
                highlight(highlightRow, rows);
            return;
        }
        if (browsingPage) {
            if (const auto found = findRecentPage(key); found != recentPages.end()) {
                if (repageForSelection(found->rows.endpoints, found->rows.summary.limited))
                    return;
                auto recent = std::move(*found);
                recentPages.erase(found);
                publishPage(recent.page, std::move(recent.rows), focusRow, highlightRow, low, high);
                return;
            }
        }
        if (cacheRawScan)
            scan = findRawScan(rawKey);
        if (!pending || key != lastKey) {
            cached = false;
            lastKey = key;
            readProgress->hide();
            if (!browsingPage && !readingState)
                readingState = captureReadingState();
            retainTreeDuringBuild();
            updateButtons();
            showBuildStatus(scan ? QStringLiteral("Preparing rows") : QStringLiteral("Reading events"));
            pagePosition->setText(QStringLiteral("Loading…"));
            pagePosition->setToolTip({});
            pending.emplace();
            pending->limited = rangeLimited;
            if (!scan) {
                pending->scanBegin = pending->scanRow = std::max<ssize_t>(0, viewBegin - contextRows);
                pending->scanEnd = std::min(size, viewEnd + contextRows);
                readProgress->setRange(0, int(pending->scanEnd - pending->scanBegin));
                readProgress->setValue(0);
                const bool reuseRecords = recordCache.prepare(pending->scanEnd - pending->scanRow);
                pending->scanner = std::make_unique<CallScanner>(reuseRecords ? &recordCache : nullptr);
            }
            quickRange = scan && viewEnd - viewBegin <= 1000;
        }

        QElapsedTimer budget;
        budget.start();
        auto &job = *pending;
#ifdef KS_FTRACE_TEXT_FORMAT
        if (job.foldedRow < job.scanBegin && viewBegin > 0) {
            const auto foldedMinEnd = rows[viewBegin - 1]->ts;
            if (data->latestTextLeafEnd() < foldedMinEnd)
                job.foldedRow = job.scanBegin;
            while (job.foldedRow < job.scanBegin && !budget.hasExpired(treeBudgetMs)) {
                const auto end = std::min(job.scanBegin, job.foldedRow + KsDataStore::textLeafBlockRows);
                if (data->textLeafBlockEnd(job.foldedRow) < foldedMinEnd) {
                    job.foldedRow = end;
                    continue;
                }
                for (; job.foldedRow < end; ++job.foldedRow)
                    job.scanner->read(rows[job.foldedRow], job.foldedRow, false, selection, scopeTarget, foldedMinEnd);
            }
            if (job.foldedRow < job.scanBegin) {
                timer.start(1);
                return;
            }
        }
#endif
        const auto tickEnd = std::min(job.scanEnd, job.scanRow + treeScanRowsPerTick);
        while (job.scanRow < tickEnd && !budget.hasExpired(treeBudgetMs)) {
            const auto end = std::min(tickEnd, job.scanRow + treeBatchRows);
            for (; job.scanRow < end; ++job.scanRow)
                job.scanner->read(rows[job.scanRow], job.scanRow, job.scanRow >= viewBegin && job.scanRow < viewEnd, selection, scopeTarget);
        }
        if (job.scanRow < job.scanEnd) {
            readProgress->setValue(int(job.scanRow - job.scanBegin));
            readProgress->show();
            timer.start(1);
            return;
        }
        if (job.scanEnd > job.scanBegin) {
            if (!readProgress->isHidden())
                showBuildStatus(QStringLiteral("Preparing rows"));
            readProgress->setValue(readProgress->maximum());
            readProgress->hide();
        }
        if (scanCpu && job.scanner && job.scanRow == job.scanEnd) {
            auto &snapshot = cpuScan.emplace(CpuScan{scanWindow, std::move(job.scanner->result), {}});
            for (const auto &call : snapshot.result.calls)
                if (call.exit >= 0 && rows[call.entry]->cpu != rows[call.exit]->cpu)
                    snapshot.migratedReturns.insert(call.exit, rows[call.entry]->cpu);
            job.scanner.reset();
            timer.start(0);
            return;
        }
        if (cacheRawScan && job.scanner && job.scanRow == job.scanEnd && !scan) {
            scan = rememberRawScan(rawKey, job.scanner->result);
            if (scan)
                job.scanner.reset();
        }
        const auto &result = scan ? *scan : job.scanner->result;
        if (!appendTreeItems(job, result, rows, viewBegin, viewEnd, pageStartTime(viewBegin), selection == Cpu ? cpu : -1,
                             index != nullptr, entryFloor, budget)) {
            showBuildStatus(QStringLiteral("Preparing rows"));
            timer.start(1);
            return;
        }
        if (repageForSelection(job.endpoints, job.limited)) {
            pending.reset();
            return;
        }

        const auto next = job.firstOmitted >= 0 ? job.firstOmitted : viewEnd < last ? viewEnd : -1;
        const PublishedPage page{{requested, viewBegin, entryFloor}, first, next, cpu};
        PageRows prepared{{key, job.items.size(), job.limited, result.lost || job.open || result.incomplete},
                          std::move(job.endpoints), std::move(job.spans), std::move(job.roots)};
        publishPage(page, std::move(prepared), focusRow, highlightRow, low, high);
    }

    void publishPage(const PublishedPage &page, PageRows prepared, ssize_t focusRow, ssize_t highlightRow, int64_t low, int64_t high)
    {
        const auto *data = window->traceDataStore();
        auto **rows = data->rows();
        const auto [between, selection, stream, task, cpu, begin, end, hasEarlier, hasLater, indexed, entryFloor, foldedViewStart] =
            prepared.summary.key;
        const bool repaint = tree->updatesEnabled();
        if (repaint)
            tree->setUpdatesEnabled(false);
        replacePageRows(page, prepared);
        const auto count = prepared.summary.count;
        QString text = capturedRange ? QStringLiteral("Captured range") : between ? QStringLiteral("A–B range") : QStringLiteral("Visible time range");
        if (stream < 0)
            text += QStringLiteral(" · All tasks");
        if (task >= 0)
            text += QStringLiteral(" · PID %1").arg(task);
        if (cpu >= 0)
            text += QStringLiteral(" · CPU %1").arg(cpu);
        if (stream >= 0)
            text += QStringLiteral(" · Stream %1").arg(stream);
        if (canBrowseEarlier() || page.next >= 0)
            text += count ? QStringLiteral(" · %1 calls on this page").arg(count) : QStringLiteral(" · No calls on this page");
        else
            text += count ? QStringLiteral(" · %1 calls").arg(count) : QStringLiteral(" · No function calls found");
        if (page.location.entryFloor >= 0 || page.location.start > page.first) {
            const auto start = page.location.entryFloor >= 0 ? page.location.entryFloor : page.location.start;
            text += QStringLiteral(" · From %1").arg(traceTimestamp(rows[start]->ts));
        }
        if (prepared.summary.incomplete)
            text += QStringLiteral(" · Incomplete calls or missing events");
        if (selection == Task && stream < 0)
            text += QStringLiteral(" · Pick a Timeline task or select an event to narrow");
        else if (selection == Cpu && stream < 0)
            text += QStringLiteral(" · Select an event to focus a CPU");
        lastKey = prepared.summary.key;
        readProgress->hide();
        pending.reset();
        cached = true;
        const bool outside = updateOutsideSelection(selectedRow == focusRow ? focusRow : -1, rows, data->size(), low, high);
        const bool wasOutside = readingState && readingState->outsideSelection;
        const bool follow = std::exchange(followPending, false);
        const bool revealCall = std::exchange(revealAfterPaging, false);
        if (std::exchange(browsingPage, false)) {
            readingState.reset();
            const auto pageReading = findPageReading(page.location, page.cpu);
            if (!follow && pageReading != pageReadings.end())
                restoreTreeLayout(pageReading->state);
            highlight(highlightRow, rows, follow);
            if (!follow) {
                tree->scrollToTop();
                if (pageReading != pageReadings.end())
                    restoreTreeScroll(pageReading->state);
            }
            if (revealCall && selectedPage && selectedPage->location == publishedPage->location) {
                highlight(selectedPage->entry, rows);
                if (auto *item = treeSelectionForReturn())
                    revealBranchItem(item);
            }
        } else {
            const bool followSelection = follow || outside || wasOutside || selectionCleared;
            restoreReadingState(followSelection && highlightRow >= 0);
            if (followSelection)
                highlight(highlightRow, rows);
        }
        showPagePosition(rows, data->size(), low);
        releaseTree(true);
        syncTimelineHover();
        updateButtons();
        if (repaint)
            tree->setUpdatesEnabled(true);
        const auto pageFocus = std::exchange(pagingFocus, std::nullopt);
        if (pageFocus && (!window->focusWidget() || window->focusWidget() == tree ||
                          window->focusWidget() == earlierPage || window->focusWidget() == laterPage)) {
            auto *preferred = *pageFocus ? laterPage : earlierPage;
            auto *alternative = *pageFocus ? earlierPage : laterPage;
            auto *button = preferred->isEnabled() ? preferred : alternative;
            if (button->isEnabled())
                button->setFocus(Qt::OtherFocusReason);
        }
        summary->setText(text);
    }

    static bool appendTreeItems(PendingTree &job, const Scan &result, kshark_entry **rows, ssize_t viewBegin,
                                ssize_t viewEnd, int64_t viewStartTime, int cpu, bool indexed, ssize_t entryFloor,
                                const QElapsedTimer &budget)
    {
        if (entryFloor >= 0 && job.cursor == 0)
            job.cursor = std::lower_bound(result.calls.cbegin(), result.calls.cend(), entryFloor,
                [](const Call &call, ssize_t row) { return call.entry < row; }) - result.calls.cbegin();
        while (job.cursor < result.calls.size() && !budget.hasExpired(treeBudgetMs)) {
            const auto end = std::min(job.cursor + treeBatchRows, result.calls.size());
            while (job.cursor < end) {
                if (result.calls[job.cursor].entry >= viewEnd)
                    return true;
                if (indexed && !result.blocks.empty() && job.cursor % callRangeBlock == 0 &&
                    result.blocks[job.cursor / callRangeBlock].endsBefore(viewBegin, viewStartTime)) {
                    const auto nextBlock = std::min(job.cursor + callRangeBlock, result.calls.size());
                    if (result.calls[nextBlock - 1].entry < viewBegin) {
                        job.cursor = nextBlock;
                        continue;
                    }
                }
                const auto callIndex = job.cursor++;
                const auto &call = result.calls[callIndex];
                const auto *entry = rows[call.entry];
                if (completedCallEndsBefore(call, rows, viewBegin, viewStartTime) || (cpu >= 0 && entry->cpu != cpu) ||
                    (indexed && call.exit < 0 && call.entry < viewBegin))
                    continue;
                if (job.items.size() == itemLimit) {
                    job.limited = true;
                    job.firstOmitted = call.entry;
                    return true;
                }
                job.open += call.exit < 0;
                auto *parent = call.parent >= 0 ? job.items.value(call.parent) : nullptr;
                auto &name = job.functionNames[qMakePair(int(entry->stream_id), call.address)];
                if (name.isNull())
                    name = functionName(result.streams.value(entry->stream_id), call.address);
                auto ownedItem = std::make_unique<CallTreeItem>(call, *entry, name);
                auto *item = ownedItem.get();
                if (parent)
                    parent->addChild(ownedItem.release());
                else
                    job.roots.emplace_back(std::move(ownedItem));
                job.items.insert(int(callIndex), item);
                job.endpoints.insert(call.entry, item);
                if (call.exit >= 0) {
                    job.endpoints.insert(call.exit, item);
                    job.spans.append(rows, call, item);
                }
            }
        }
        return job.cursor == result.calls.size();
    }

    KsMainWindow *window;
    struct CapturedRange {
        TraceRange interval;
        CallTreeTarget target;
        QString taskName;
        std::optional<int> clockStream;
        std::function<bool()> waitsAvailable;
        std::function<void(QWidget *, TraceRange)> openWaits;
    };
    std::optional<CapturedRange> capturedRange;
    QWidget *toolbar, *toolbarActions;
    QBoxLayout *toolbarLayout, *toolbarActionsLayout;
    QComboBox *scope;
    QToolButton *rangeButton;
    QLabel *summary;
    QLabel *branchLabel;
    QLabel *pagePosition;
    QProgressBar *readProgress;
    QWidget *statusArea;
    QWidget *statusActions;
    QBoxLayout *statusLayout;
    QWidget *pager;
    QWidget *branchBar;
    QWidget *branchActions;
    QWidget *branchNavigation;
    QBoxLayout *branchLayout, *branchActionsLayout, *branchNavigationLayout;
    QString branchCaption;
    CallTreeWidget *tree;
#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
    QPushButton *inspectButton;
#endif
    QPushButton *entryButton, *exitButton, *earlierPage, *laterPage;
    QPushButton *focusBranchButton, *parentBranchButton, *fullTree;
    QPushButton *returnToCall;
    QToolButton *navigate;
    QAction *entryAction, *exitAction, *fullColumns;
    QTimer timer, returnToCallRefresh;
    QPointer<QWidget> retainedFocus;
    bool treeRetained = false, restoreTreeFocus = false;
    std::optional<PendingTree> pending;
    std::optional<ReadingState> readingState;
#if defined(KS_HAS_TRACE_APPEND_NOTIFICATION) || defined(KS_HAS_ROW_REORDER_NOTIFICATION)
    std::optional<ReorderedReading> reorderedReading;
    std::optional<BookmarkedPaging> pagingAfterReorder;
#endif
    std::optional<FocusPage> focusPage;
    std::optional<PublishedPage> publishedPage;
    PageSummary publishedSummary{};
    std::deque<RecentPageRows> recentPages;
    std::vector<FocusPage> pageHistory;
    std::deque<PageReading> pageReadings;
    std::optional<SelectedPage> selectedPage;
    bool browsingPage = false;
    bool revealAfterPaging = false;
    std::optional<bool> pagingFocus;
    std::optional<CpuScan> cpuScan;
    std::array<std::optional<RawScan>, 2> rawScans;
    CallRecordCache recordCache;
    Endpoints endpoints;
    ssize_t timelineHoveredCall = -1;
    QTreeWidgetItem *branchRoot = nullptr;
    QTreeWidgetItem *outsideSelection = nullptr;
#ifdef KS_HAS_TASK_TRACK_EXTENSION
    std::optional<OutsideLookup> outsideLookup;
#endif
    CallSpans callSpans;
    bool loading = false, cached = false, quickRange = false;
    bool followPending = true, selectionCleared = false;
    std::array<int, entryTimeColumn + 1> metadataWidths{};
    bool preferReturnJump = false;
    ssize_t selectedRow = -1, linkedEvent = -1, observedMarker = -1, cpuFocusRow = -1;
    int cpuFocusEntry = -1;
    std::pair<int64_t, int64_t> lastTimelineBounds{};
    PageKey lastKey;
};

#ifdef KS_HAS_TASK_TRACK_EXTENSION
constexpr auto timelineName = "funcgraph-timeline-controls";
constexpr int laneHeight = 23;
constexpr int allLevels = 0;
constexpr int indexBudgetMs = 6;
constexpr int indexBatchRows = 64;
constexpr size_t groupPageSize = 12;
constexpr size_t groupMenuLimit = 2 * groupPageSize;
constexpr size_t recentTaskLimit = 3;
constexpr size_t recentTaskBytesLimit = 64 * 1024 * 1024;
constexpr qint64 maxRasterPixels = 4 * 1024 * 1024;
constexpr int maxRasterPhases = 4;
enum WaitState { Blocked, Preempted, Runnable };

struct Wait {
    ssize_t out = -1, in = -1, wake = -1, reason = -1, waking = -1;
    QString where;
    WaitState state = Blocked;
    int ioWait = -1, wakingPid = -1;

    bool containsEvent(ssize_t row) const
    {
        return row >= 0 && (row == out || row == in || row == wake || row == reason || row == waking);
    }
};

static bool isWokenPhase(const Wait &wait, ssize_t row)
{
    return wait.wake >= 0 && (row == wait.wake || row == wait.in);
}

static std::pair<ssize_t, ssize_t> waitPhaseRows(const Wait &wait, bool woken)
{
    return {woken ? wait.wake : wait.out, woken || wait.wake < 0 ? wait.in : wait.wake};
}

static bool waitEndpointsComparable(ssize_t first, ssize_t last, kshark_entry *const *rows, bool crossCpuClock)
{
    return crossCpuClock || rows[first]->cpu == rows[last]->cpu;
}

static bool waitPhaseDurationVerified(const Wait &wait, bool woken, kshark_entry *const *rows, bool crossCpuClock)
{
    if (crossCpuClock)
        return true;
    const auto [first, last] = waitPhaseRows(wait, woken);
    return waitEndpointsComparable(first, last, rows, crossCpuClock);
}

static fg::RangeAnalysis::Interval waitPhaseInterval(const Wait &wait, bool woken, kshark_entry *const *rows)
{
    const auto [first, last] = waitPhaseRows(wait, woken);
    return {rows[first]->ts, rows[last]->ts};
}

struct ResumeCpuPhase {
    fg::RangeAnalysis::Interval interval;
    int cpu;
};

static std::optional<ResumeCpuPhase> resumeCpuPhase(const Wait &wait, bool woken, kshark_entry *const *rows,
                                                   bool *unverifiedClock = nullptr)
{
    if (woken ? wait.wake < 0 : wait.state == Blocked)
        return {};
    const auto [first, last] = waitPhaseRows(wait, woken);
    const fg::RangeAnalysis::Interval range{rows[first]->ts, rows[last]->ts};
    const int cpu = rows[wait.in]->cpu;
    if (cpu < 0 || range.first >= range.second)
        return {};
    if ((rows[first]->cpu != cpu || rows[last]->cpu != cpu) && !recordedTextClock(rows[first]->stream_id).crossCpuWarning.isEmpty()) {
        if (unverifiedClock)
            *unverifiedClock = true;
        return {};
    }
    return ResumeCpuPhase{range, cpu};
}

struct WaitLane {
    std::vector<size_t> phasesThrough;
    std::vector<size_t> subset;

    size_t size() const { return phasesThrough.size(); }
    size_t spanAt(size_t position) const { return subset.empty() ? position : subset[position]; }
    size_t phasesBefore(size_t position) const { return position ? phasesThrough[position - 1] : 0; }
    size_t spanForPhase(size_t ordinal) const
    {
        return size_t(std::upper_bound(phasesThrough.cbegin(), phasesThrough.cend(), ordinal) - phasesThrough.cbegin());
    }
    size_t nextPhaseSpan(size_t ordinal, size_t hint) const
    {
        if (hint < size() && ordinal >= phasesBefore(hint)) {
            if (ordinal < phasesThrough[hint])
                return hint;
            if (hint + 1 < size() && ordinal < phasesThrough[hint + 1])
                return hint + 1;
        }
        return spanForPhase(ordinal);
    }
    void append(size_t count)
    {
        phasesThrough.push_back((phasesThrough.empty() ? 0 : phasesThrough.back()) + count);
    }
    size_t bytes() const { return (phasesThrough.capacity() + subset.capacity()) * sizeof(size_t); }
};

struct WaitIndex {
    std::vector<Wait> spans;
    WaitLane all;
    QHash<int, WaitLane> byCpu;
    bool partial = false;

    const WaitLane &laneForCpu(int cpu) const
    {
        if (cpu < 0)
            return all;
        const auto lane = byCpu.constFind(cpu);
        if (lane != byCpu.cend())
            return *lane;
        static const WaitLane empty;
        return empty;
    }

    void indexSpan(size_t index, int cpu)
    {
        const size_t count = spans[index].wake >= 0 ? 2 : 1;
        all.append(count);
        auto &lane = byCpu[cpu];
        lane.subset.push_back(index);
        lane.append(count);
    }

    size_t bytes() const
    {
        size_t size = spans.capacity() * sizeof(Wait) + all.bytes() + size_t(byCpu.capacity()) * sizeof(void *);
        for (const auto &lane : byCpu)
            size += sizeof(lane) + 4 * sizeof(void *) + lane.bytes();
        return size;
    }
};

QString waitStateName(WaitState state)
{
    switch (state) {
    case Blocked: return QString::fromLatin1("Blocked");
    case Preempted: return QString::fromLatin1("Preempted");
    case Runnable: return QString::fromLatin1("Runnable");
    }
    return {};
}

class WaitEventText {
public:
    WaitEventText() { trace_seq_init(&sequence); }
    ~WaitEventText() { trace_seq_destroy(&sequence); }
    WaitEventText(const WaitEventText &) = delete;
    WaitEventText &operator=(const WaitEventText &) = delete;

    std::string_view format(tep_event *event, tep_record *record)
    {
        if (sequence.state != TRACE_SEQ__GOOD)
            return {};
        trace_seq_reset(&sequence);
        const auto flags = event->flags;
        event->flags |= TEP_EVENT_FL_NOHANDLE;
        tep_print_event(event->tep, &sequence, record, "%s", TEP_PRINT_INFO);
        event->flags = flags;
        if (sequence.state != TRACE_SEQ__GOOD || !sequence.len)
            return {};
        return {sequence.buffer, sequence.len};
    }

private:
    trace_seq sequence;
};

enum class SwitchState { Missing, Exited, Blocking, Preemption, Running };

class SwitchStateReader {
public:
    void configure(tep_event *event)
    {
        if (!event || !event->print_fmt.format ||
            (event->flags & (TEP_EVENT_FL_FAILED | TEP_EVENT_FL_PRINTRAW | TEP_EVENT_FL_ISBPRINT)))
            return;
        constexpr std::string_view formatPrefix = "prev_comm=%s prev_pid=%d prev_prio=%d prev_state=";
        constexpr std::string_view formatSuffix = " ==> next_comm=%s next_pid=%d next_prio=%d";
        const std::string_view format = event->print_fmt.format;
        if (format.size() < formatPrefix.size() + formatSuffix.size() ||
            format.substr(0, formatPrefix.size()) != formatPrefix ||
            format.substr(format.size() - formatSuffix.size()) != formatSuffix)
            return;
        const auto conversion = format.substr(formatPrefix.size(), format.size() - formatPrefix.size() - formatSuffix.size());
        if (conversion != "%s" && conversion != "%s%s")
            return;

        const auto *argument = event->print_fmt.args;
        const auto takeField = [&](const char *name, bool text = false) -> tep_format_field * {
            if (!fieldArgument(argument, name))
                return nullptr;
            argument = argument->next;
            auto *layout = tep_find_field(event, name);
            if (!layout || layout->offset < 0 || layout->size < 1 ||
                layout->offset > std::numeric_limits<int>::max() - layout->size ||
                (layout->flags & (TEP_FIELD_IS_DYNAMIC | TEP_FIELD_IS_RELATIVE | TEP_FIELD_IS_POINTER)) ||
                (text ? !(layout->flags & TEP_FIELD_IS_STRING) :
                    (layout->flags & TEP_FIELD_IS_ARRAY) || layout->size > 8))
                return nullptr;
            minBytes = std::max(minBytes, layout->offset + layout->size);
            return layout;
        };
        previousComm = takeField("prev_comm", true);
        if (!previousComm || !takeField("prev_pid") || !takeField("prev_prio") || !stateOnly(argument))
            return;
        argument = argument->next;
        if (conversion == "%s%s") {
            if (!stateOnly(argument))
                return;
            argument = argument->next;
        }
        nextComm = takeField("next_comm", true);
        if (!nextComm || !takeField("next_pid") || !takeField("next_prio") || argument)
            return;
        auto *layout = tep_find_field(event, "prev_state");
        if (layout && !(layout->flags & (TEP_FIELD_IS_DYNAMIC | TEP_FIELD_IS_RELATIVE | TEP_FIELD_IS_ARRAY | TEP_FIELD_IS_POINTER)))
            stateField = layout;
    }

    SwitchState read(tep_event *event, tep_record *record, WaitEventText &formatter)
    {
        unsigned long long raw;
        if (!stateField || record->size < minBytes || !field(stateField, record, raw) ||
            !cacheableText(record, previousComm, true) || !cacheableText(record, nextComm, false))
            return classify(formatter.format(event, record));
        auto &entry = cache[(raw ^ (raw >> 8) ^ (raw >> 16)) % cache.size()];
        if (entry.state != SwitchState::Missing && entry.raw == raw)
            return entry.state;
        entry = {raw, classify(formatter.format(event, record))};
        return entry.state;
    }

private:
    static bool fieldArgument(const tep_print_arg *argument, const char *name)
    {
        return argument && argument->type == TEP_PRINT_FIELD && argument->field.name &&
            std::strcmp(argument->field.name, name) == 0;
    }

    static bool stateOnly(const tep_print_arg *argument, int depth = 0)
    {
        if (!argument || depth >= 16)
            return false;
        switch (argument->type) {
        case TEP_PRINT_FIELD:
            return fieldArgument(argument, "prev_state");
        case TEP_PRINT_ATOM:
            return argument->atom.atom;
        case TEP_PRINT_FLAGS:
            return stateOnly(argument->flags.field, depth + 1);
        case TEP_PRINT_SYMBOL:
            return stateOnly(argument->symbol.field, depth + 1);
        case TEP_PRINT_OP: {
            if (!argument->op.op)
                return false;
            constexpr std::array<std::string_view, 10> operations{"?", ":", "&", "|", "^", "==", "!=", "&&", "||", ">"};
            return std::find(operations.begin(), operations.end(), argument->op.op) != operations.end() &&
                stateOnly(argument->op.left, depth + 1) && stateOnly(argument->op.right, depth + 1);
        }
        default:
            return false;
        }
    }

    static bool cacheableText(const tep_record *record, const tep_format_field *layout, bool beforeState)
    {
        const auto *text = static_cast<const char *>(record->data) + layout->offset;
        const auto *end = static_cast<const char *>(std::memchr(text, '\0', size_t(layout->size)));
        return end && (!beforeState || !std::memchr(text, '=', size_t(end - text)));
    }

    static SwitchState classify(std::string_view text)
    {
        constexpr std::string_view fieldName = "prev_state=";
        const auto statePos = text.find(fieldName);
        if (statePos == text.npos)
            return SwitchState::Missing;
        auto state = text.substr(statePos + fieldName.size());
        state = state.substr(0, state.find(' '));
        state = state.substr(0, state.find(fieldName));
        return classifyState(state);
    }

public:
    static SwitchState classifyState(std::string_view state)
    {
        if (state.empty())
            return SwitchState::Missing;
        if (state == "R+")
            return SwitchState::Preemption;
        if (state == "R")
            return SwitchState::Running;
        return state.find_first_of("ZX") == state.npos ? SwitchState::Blocking : SwitchState::Exited;
    }

private:
    struct CachedState { unsigned long long raw = 0; SwitchState state = SwitchState::Missing; };
    std::array<CachedState, 16> cache;
    tep_format_field *stateField = nullptr, *previousComm = nullptr, *nextComm = nullptr;
    int minBytes = 0;
};

struct SchedulingEventIds {
    int id = -1, bareId = -1, slashId = -1;

    bool available() const { return id >= 0 || bareId >= 0 || slashId >= 0; }
    bool matches(int candidate) const { return candidate >= 0 && (candidate == id || candidate == bareId || candidate == slashId); }
};

struct SchedulingEvents {
    SchedulingEventIds sw, waking, wakeup, wakeNew, reason;

    bool isWake(int id) const { return waking.matches(id) || wakeup.matches(id) || wakeNew.matches(id); }
    bool canAffectWait(int id) const { return sw.available() && (sw.matches(id) || reason.matches(id) || isWake(id)); }
};

SchedulingEvents schedulingEvents(const StreamEvents &stream)
{
    const auto tep = stream.tep;
#ifdef KS_FTRACE_TEXT_FORMAT
    if (stream.text) {
        const auto idOf = [&stream](const char *name) {
            const auto qualified = QByteArray("sched:") + name;
            const auto slash = QByteArray("sched/") + name;
            return SchedulingEventIds{kshark_find_event_id(stream.stream, qualified.constData()),
                kshark_find_event_id(stream.stream, name), kshark_find_event_id(stream.stream, slash.constData())};
        };
        return {idOf("sched_switch"), idOf("sched_waking"), idOf("sched_wakeup"),
                idOf("sched_wakeup_new"), idOf("sched_blocked_reason")};
    }
#endif
    if (!tep)
        return {};
    const auto idOf = [tep](const char *name) {
        const auto *event = tep_find_event_by_name(tep, "sched", name);
        return SchedulingEventIds{event ? event->id : -1};
    };
    return {idOf("sched_switch"), idOf("sched_waking"), idOf("sched_wakeup"),
            idOf("sched_wakeup_new"), idOf("sched_blocked_reason")};
}

struct SwitchRoute {
    int previous, next;

    bool switchesOut(int pid) const { return previous == pid && next != pid; }
};

struct SwitchPosition {
    ssize_t row = 0;
    size_t ordinal = 0;
};

struct SwitchPrefix {
    static constexpr size_t switchesPerBlock = 256;
    std::deque<SwitchRoute> routes;
    std::deque<uint64_t> participants;
    QHash<int, SwitchPosition> firstOut;
    size_t covered = 0;
    ssize_t afterRow = 0;
    bool allTasksTracked = true;

    static uint64_t participantBit(int pid) { return uint64_t{1} << (unsigned(pid) % 64); }

    bool excludes(size_t ordinal, int pid) const
    {
        return ordinal >= routes.size() && ordinal < covered &&
            !(participants[(ordinal - routes.size()) / switchesPerBlock] & participantBit(pid));
    }
};

struct SwitchRouting {
    static constexpr size_t maxRoutes = (8 * 1024 * 1024) / sizeof(SwitchRoute);
    static constexpr size_t maxBlocks = (128 * 1024) / sizeof(uint64_t);
    static constexpr size_t maxTasks = 8192;
    std::map<int, SwitchPrefix> prefixes;
    size_t count = 0, blockCount = 0, taskCount = 0;

    void append(SwitchPrefix &prefix, SwitchRoute route, ssize_t row)
    {
        if (count < maxRoutes) {
            prefix.routes.push_back(route);
            ++count;
        } else {
            if ((prefix.covered - prefix.routes.size()) % SwitchPrefix::switchesPerBlock == 0) {
                if (blockCount == maxBlocks)
                    return;
                prefix.participants.push_back(0);
                ++blockCount;
            }
            prefix.participants.back() |= SwitchPrefix::participantBit(route.previous) |
                SwitchPrefix::participantBit(route.next);
        }
        if (prefix.allTasksTracked && route.previous > 0 && route.next != route.previous &&
            !prefix.firstOut.contains(route.previous)) {
            if (taskCount < maxTasks) {
                prefix.firstOut.insert(route.previous, {row, prefix.covered});
                ++taskCount;
            } else {
                prefix.allTasksTracked = false;
            }
        }
        ++prefix.covered;
        prefix.afterRow = row + 1;
    }
};

class WaitScanner {
public:
    WaitScanner(int streamId, int pid, SwitchRouting &routing);
    bool hasSwitchFormat() const { return events.sw.available(); }
    ssize_t firstScheduledRow() const { return firstRow; }
    void read(kshark_entry **rows, ssize_t row, int pid);
    WaitIndex finish() { result.partial |= waiting.out >= 0; return std::move(result); }

private:
    void completeWait(kshark_entry **rows, ssize_t row);
    void readSwitch(kshark_entry **rows, ssize_t row, int pid, tep_record *record, size_t ordinal, const SwitchRoute *known);
    void applySwitch(kshark_entry **rows, ssize_t row, int pid, SwitchRoute route, SwitchState state);
    void setBlockedReason(ssize_t row, QString caller, int ioWait);
#ifdef KS_FTRACE_TEXT_FORMAT
    void readText(kshark_entry **rows, ssize_t row, int pid, size_t ordinal, const SwitchRoute *known);
#endif

    SwitchRouting &routing;
    SwitchPrefix &prefix;
    ssize_t firstRow = 0;
    size_t nextSwitchOrdinal = 0;
    StreamEvents stream;
    SchedulingEvents events;
    tep_event *switchEvent = nullptr;
    tep_format_field *previousPid = nullptr, *nextPid = nullptr;
    SwitchStateReader stateReader;
    WaitEventText eventText;
    WaitIndex result;
    Wait waiting;
};

WaitScanner::WaitScanner(int streamId, int pid, SwitchRouting &routing)
    : routing(routing), prefix(routing.prefixes[streamId])
{
    const auto first = prefix.firstOut.constFind(pid);
    if (first != prefix.firstOut.cend()) {
        firstRow = first->row;
        nextSwitchOrdinal = first->ordinal;
    } else if (prefix.allTasksTracked) {
        firstRow = prefix.afterRow;
        nextSwitchOrdinal = prefix.covered;
    }
    kshark_context *context = nullptr;
    if (!kshark_instance(&context))
        return;
    stream = streamEvents(context, streamId);
    events = schedulingEvents(stream);
    if (events.sw.id >= 0 && stream.tep) {
        switchEvent = tep_find_event(stream.tep, events.sw.id);
        if (switchEvent) {
            previousPid = tep_find_field(switchEvent, "prev_pid");
            nextPid = tep_find_field(switchEvent, "next_pid");
            stateReader.configure(switchEvent);
        }
    }
}

void WaitScanner::completeWait(kshark_entry **rows, ssize_t row)
{
    if (waiting.out < 0)
        return;
    waiting.in = row;
    if (rows[waiting.out]->ts < rows[row]->ts)
        result.spans.push_back(std::move(waiting));
    waiting = {};
}

void WaitScanner::readSwitch(kshark_entry **rows, ssize_t row, int pid, tep_record *record, size_t ordinal, const SwitchRoute *known)
{
    SwitchRoute route{-1, -1};
    if (known) {
        route = *known;
    } else {
        unsigned long long previous, next;
        if (!field(previousPid, record, previous) || !field(nextPid, record, next)) {
            waiting = {};
            result.partial = true;
            return;
        }
        const auto taskId = [](unsigned long long value) {
            return value <= unsigned(std::numeric_limits<int>::max()) ? int(value) : -1;
        };
        route.previous = taskId(previous);
        route.next = taskId(next);
        if (ordinal == prefix.covered)
            routing.append(prefix, route, row);
    }
    applySwitch(rows, row, pid, route, route.switchesOut(pid) ? stateReader.read(switchEvent, record, eventText) : SwitchState::Missing);
}

void WaitScanner::applySwitch(kshark_entry **rows, ssize_t row, int pid, SwitchRoute route, SwitchState state)
{
    if (!route.switchesOut(pid)) {
        if (route.next == pid)
            completeWait(rows, row);
        return;
    }
    if (waiting.out >= 0)
        result.partial = true;
    waiting = {};
    waiting.out = row;
    switch (state) {
    case SwitchState::Missing:
        waiting = {};
        result.partial = true;
        break;
    case SwitchState::Preemption:
        waiting.state = Preempted;
        break;
    case SwitchState::Running:
        waiting.state = Runnable;
        break;
    case SwitchState::Exited:
        waiting = {};
        break;
    case SwitchState::Blocking:
        break;
    }
}

void WaitScanner::setBlockedReason(ssize_t row, QString caller, int ioWait)
{
    waiting.reason = row;
    if (caller != QStringLiteral("0x0") && caller != QStringLiteral("(null)") &&
        caller != QStringLiteral("(nil)") && caller != QStringLiteral("0"))
        waiting.where = std::move(caller);
    if (ioWait == 0 || ioWait == 1)
        waiting.ioWait = ioWait;
}

#ifdef KS_FTRACE_TEXT_FORMAT
void WaitScanner::readText(kshark_entry **rows, ssize_t row, int pid, size_t ordinal, const SwitchRoute *known)
{
    const auto *entry = rows[row];
    const auto id = entry->event_id;
    kshark_text_sched sched{};
    if (!kshark_text_read_sched(stream.stream, entry, &sched)) {
        if (events.sw.matches(id)) {
            result.partial = true;
            waiting = {};
        }
        return;
    }
    if (events.sw.matches(id)) {
        const SwitchRoute route{sched.prev_pid, sched.next_pid};
        if (!known && ordinal == prefix.covered)
            routing.append(prefix, route, row);
        applySwitch(rows, row, pid, route, SwitchStateReader::classifyState(sched.prev_state));
    } else if (waiting.state == Blocked && sched.target_pid == pid) {
        if (events.reason.matches(id) && waiting.reason < 0 && waiting.wake < 0 && waiting.waking < 0) {
            setBlockedReason(row, QString::fromLocal8Bit(sched.caller, int(sched.caller_size)), sched.io_wait);
        } else if (events.waking.matches(id) && waiting.waking < 0 && waiting.wake < 0) {
            waiting.waking = row;
            if (sched.context == KS_TEXT_CONTEXT_TASK && entry->pid > 0)
                waiting.wakingPid = entry->pid;
        } else if (events.wakeup.matches(id) && waiting.wake < 0) {
            waiting.wake = row;
        }
    }
}
#endif

void WaitScanner::read(kshark_entry **rows, ssize_t row, int pid)
{
    if (!events.sw.available())
        return;
    const auto *entry = rows[row];
    const int id = entry->event_id;
    if (id == KS_EVENT_OVERFLOW) {
        result.partial = true;
        waiting = {};
        return;
    }
    if (row < firstRow)
        return;
    if (!events.sw.matches(id) && (waiting.out < 0 || !events.canAffectWait(id)))
        return;
    size_t ordinal = 0;
    const SwitchRoute *route = nullptr;
    if (events.sw.matches(id)) {
        ordinal = nextSwitchOrdinal++;
        if (ordinal < prefix.routes.size()) {
            route = &prefix.routes[ordinal];
            if (!route->switchesOut(pid)) {
                if (route->next == pid)
                    completeWait(rows, row);
                return;
            }
        } else if (prefix.excludes(ordinal, pid)) {
            return;
        }
    }
#ifdef KS_FTRACE_TEXT_FORMAT
    if (stream.text) {
        readText(rows, row, pid, ordinal, route);
        return;
    }
#endif
    InputLock lock(stream.stream->input_mutex);
    const auto record = readExactRecordLocked(stream.stream, entry);
    if (!record || tep_data_type(stream.tep, record.get()) != id) {
        result.partial = true;
        waiting = {};
        return;
    }
    if (events.sw.matches(id)) {
        readSwitch(rows, row, pid, record.get(), ordinal, route);
        return;
    }
    auto *event = tep_find_event(stream.tep, id);
    unsigned long long target;
    if (!event) {
        result.partial = true;
        waiting = {};
        return;
    }
    if (waiting.state != Blocked || !field(event, record.get(), "pid", target) || target != unsigned(pid))
        return;
    if (events.reason.matches(id) && waiting.reason < 0 && waiting.wake < 0 && waiting.waking < 0) {
        const auto text = eventText.format(event, record.get());
        const auto details = QString::fromLocal8Bit(text.data(), int(text.size()));
        const auto caller = details.section(QStringLiteral("caller="), 1).trimmed().section(QLatin1Char(' '), 0, 0);
        unsigned long long io = 2;
        const bool hasIo = field(event, record.get(), "io_wait", io) || field(event, record.get(), "iowait", io);
        setBlockedReason(row, caller, hasIo && io <= 1 ? int(io) : -1);
    } else if (events.waking.matches(id) && waiting.waking < 0 && waiting.wake < 0) {
        waiting.waking = row;
        unsigned long long flags, emitter;
        if (field(tep_find_common_field(event, "common_flags"), record.get(), flags) && flags <= 0xff &&
            !(flags & (nmiFlag | hardIrqFlag | softIrqFlag)) &&
            field(tep_find_common_field(event, "common_pid"), record.get(), emitter) &&
            emitter > 0 && emitter <= unsigned(std::numeric_limits<int>::max()))
            waiting.wakingPid = int(emitter);
    } else if (events.wakeup.matches(id) && waiting.wake < 0) {
        waiting.wake = row;
    }
}

#ifdef KS_HAS_TRACE_DETAILS
struct CpuActivityBounds {
    ssize_t first = -1, last = -1;
};

class CpuActivityScan {
public:
    using Analysis = fg::RangeAnalysis;

    CpuActivityScan(kshark_entry *const *rows, int streamId, StreamEvents stream, SchedulingEventIds switchIds,
                    ssize_t firstRow, Analysis::Interval interval)
        : rows(rows), streamId(streamId), stream(stream), switchIds(switchIds), firstRow(firstRow), interval(interval)
    {
        if (auto *event = stream.tep ? tep_find_event(stream.tep, switchIds.id) : nullptr) {
            previousPid = tep_find_field(event, "prev_pid");
            nextPid = tep_find_field(event, "next_pid");
        }
    }

    bool supported() const { return stream.text || (previousPid && nextPid); }

    void addCpu(int cpu, CpuActivityBounds bounds, bool includeEarlierStart = true)
    {
        auto &state = cpus[cpu];
        state.last = bounds.last;
        state.done = bounds.last < firstRow || rows[bounds.first]->ts >= interval.second;
        state.seek = includeEarlierStart && bounds.first < firstRow && !state.done;
        seeking += state.seek;
        scanning += !state.done;
    }

    bool finished(bool backward) const { return backward ? !seeking : !scanning; }

    Analysis::Sample sample(ssize_t row, bool backward)
    {
        const auto *entry = rows[row];
        if (entry->stream_id != streamId || (!switchIds.matches(entry->event_id) && entry->event_id != KS_EVENT_OVERFLOW))
            return {};
        auto found = cpus.find(entry->cpu);
        if (found == cpus.end())
            return {};
        auto &state = found.value();
        if (backward) {
            if (state.seek) {
                state.seek = false;
                --seeking;
                if (const auto route = read(entry)) {
                    state.start = row;
                    state.pid = route->task.next;
                }
            }
            return {};
        }
        if (state.done)
            return {};
        if (entry->ts >= interval.second || row == state.last) {
            state.done = true;
            --scanning;
        }
        const auto route = read(entry);
        const auto start = std::exchange(state.start, route ? row : -1);
        const auto pid = std::exchange(state.pid, route ? route->task.next : -1);
        if (!route || route->lostBefore || start < 0 || pid != route->task.previous)
            return {};
        const auto first = std::max(rows[start]->ts, interval.first);
        const auto last = std::min(entry->ts, interval.second);
        if (first >= last)
            return {};
        state.covered += quint64(last) - quint64(first);
        auto label = state.labels.constFind(pid);
        if (label == state.labels.cend())
            label = state.labels.insert(pid, groupLabel(entry->cpu, pid));
        return {*label, rows[start]->ts, entry->ts, start, entry->cpu, pid, int(entry->cpu)};
    }

    Analysis::Coverage coverage() const
    {
        const auto duration = quint64(interval.second) - quint64(interval.first);
        int complete = 0;
        for (const auto &state : cpus)
            complete += state.covered == duration;
        const auto summary = complete == cpus.size() ? QStringLiteral("Complete switch coverage on %1 recorded CPU(s). ").arg(complete) :
            QStringLiteral("Partial switch coverage: %1 of %2 recorded CPU(s) have no gaps. ").arg(complete).arg(cpus.size());
        return {summary + QStringLiteral("Scheduled time between matching switches; gaps and unbounded edges are not estimated."),
                complete != cpus.size()};
    }

private:
    struct CpuState {
        ssize_t last = -1, start = -1;
        int pid = -1;
        quint64 covered = 0;
        bool seek = false, done = false;
        QHash<int, QString> labels;
    };

    struct SwitchRecord {
        SwitchRoute task;
        bool lostBefore;
    };

    std::optional<SwitchRecord> read(const kshark_entry *entry) const
    {
        if (!switchIds.matches(entry->event_id))
            return {};
#ifdef KS_FTRACE_TEXT_FORMAT
        if (stream.text) {
            kshark_text_sched sched{};
            if (!kshark_text_read_sched(stream.stream, entry, &sched))
                return {};
            return SwitchRecord{{sched.prev_pid, sched.next_pid}, false};
        }
#endif
        InputLock lock(stream.stream->input_mutex);
        const auto record = readExactRecordLocked(stream.stream, entry);
        unsigned long long previous, next;
        if (!record || tep_data_type(stream.tep, record.get()) != switchIds.id ||
            !field(previousPid, record.get(), previous) || !field(nextPid, record.get(), next) ||
            previous > unsigned(std::numeric_limits<int>::max()) || next > unsigned(std::numeric_limits<int>::max()))
            return {};
        return SwitchRecord{{int(previous), int(next)}, record->missed_events != 0};
    }

    QString groupLabel(int cpu, int pid) const
    {
        if (!pid)
            return QStringLiteral("CPU %1 · Idle").arg(cpu);
        kshark_entry task{};
        task.stream_id = streamId;
        task.pid = pid;
        const std::unique_ptr<char, decltype(&std::free)> textName(stream.text ? kshark_get_task(&task) : nullptr, std::free);
        const auto *name = stream.text ? textName.get() : tep_data_comm_from_pid(stream.tep, pid);
        return QStringLiteral("CPU %1 · %2 (PID %3)").arg(cpu)
            .arg(name && *name ? QString::fromLocal8Bit(name) : QStringLiteral("Unknown task")).arg(pid);
    }

    kshark_entry *const *rows;
    int streamId;
    StreamEvents stream;
    SchedulingEventIds switchIds;
    ssize_t firstRow;
    Analysis::Interval interval;
    tep_format_field *previousPid = nullptr, *nextPid = nullptr;
    QHash<int, CpuState> cpus;
    int seeking = 0, scanning = 0;
};
#endif

enum ColorMode { ByContext = 0, ByName = 1, ByCpu = 2 };

class DisplayPreferences {
public:
    DisplayPreferences()
    {
        settings.setFallbacksEnabled(false);
        settings.beginGroup(QStringLiteral("display"));
        saveTimer.setSingleShot(true);
        QObject::connect(&saveTimer, &QTimer::timeout, &saveTimer, [this] { flush(); });
    }

    ~DisplayPreferences() { flush(); }

    QVariant value(const QString &key, const QVariant &fallback) const
    {
        return settings.value(key, fallback);
    }

    void schedule(const QString &key, const QVariant &value)
    {
        pending.insert(key, value);
        saveTimer.start(250);
    }

    void reset()
    {
        saveTimer.stop();
        pending.clear();
        settings.remove(QString());
    }

private:
    void flush()
    {
        for (auto entry = pending.cbegin(); entry != pending.cend(); ++entry)
            settings.setValue(entry.key(), entry.value());
        pending.clear();
    }

    QSettings settings{QSettings::IniFormat, QSettings::UserScope, QStringLiteral("funcgraph"), QStringLiteral("kernelshark")};
    QTimer saveTimer;
    QHash<QString, QVariant> pending;
};

QString contextName(CallContext context, bool inferred = false)
{
    static const char *names[] = {"Task", "SoftIRQ", "HardIRQ", "NMI", "Unknown context"};
    const auto name = QString::fromLatin1(names[context]);
    return inferred ? QStringLiteral("%1 (inferred)").arg(name) : name;
}

QColor hslColor(int hue, int saturation, int lightness)
{
    return QColor::fromHsl(hue % 360, qRound(saturation / 100.0 * 255), qRound(lightness / 100.0 * 255));
}

uint32_t sliceNameHash(const QString &name)
{
    uint32_t hash = 2166136261u;
    for (const auto unit : name)
        hash = (hash ^ unit.unicode()) * 16777619u;
    return (hash >> 1) & 0x3fffffffu;
}

QColor sliceColor(uint32_t hash, CallContext context, int cpu, ColorMode mode)
{
    if (mode == ByCpu)
        return cpu < 0 ? hslColor(210, 8, 70) : hslColor(qRound(cpu * 137.508), 52, 70);
    if (mode == ByName)
        return hslColor(hash % 360, 48 + hash % 20, 68 + (hash >> 9) % 12);
    if (context == UnknownContext)
        return hslColor(214, 14, 76);
    static constexpr int contextHue[] = {214, 152, 30, 282};
    return hslColor(qRound(contextHue[context] + (int(hash % 13) - 6) * 2.4),
                    (context == TaskContext ? 46 : 58) + hash % 16, 67 + (hash >> 7) % 13);
}

#ifdef KS_HAS_TRACE_DETAILS
QString hexValue(unsigned long long value)
{
    return QStringLiteral("0x%1").arg(value, 0, 16);
}

QString recordedCallSite(tep_handle *tep, unsigned long long address)
{
    if (!tep || !address)
        return {};
    unsigned long long base;
    unsigned long size;
    const char *symbol = nullptr;
    const auto site = address - 1;
    if (!tep_find_function_info(tep, site, &symbol, &base, &size) || !symbol || site < base || site - base >= size)
        return {};
    return QStringLiteral("%1+%2/%3").arg(QString::fromLocal8Bit(symbol), hexValue(site - base), hexValue(size));
}

#ifdef KS_FTRACE_TEXT_FORMAT
QString recordedTextCallSite(const QString &returnSite)
{
    static const QRegularExpression pattern(QStringLiteral(
        "\\A([A-Za-z0-9_.$]+)\\+0x([0-9a-fA-F]+)/0x([0-9a-fA-F]+)(?: <(?:0x)?[0-9a-fA-F]+>)?\\z"));
    const auto match = pattern.match(returnSite);
    if (!match.hasMatch())
        return {};
    bool validOffset, validSize;
    const auto offset = match.captured(2).toULongLong(&validOffset, 16);
    const auto size = match.captured(3).toULongLong(&validSize, 16);
    if (!validOffset || !validSize || offset == 0 || offset > size)
        return {};
    return QStringLiteral("%1+%2/%3").arg(match.captured(1), hexValue(offset - 1), hexValue(size));
}
#endif

QString recordedCallSite(const StreamEvents &source, unsigned long long site)
{
#ifdef KS_FTRACE_TEXT_FORMAT
    if (source.text) {
        const auto *printed = kshark_text_return_site(source.stream, site);
        return printed ? recordedTextCallSite(QString::fromLocal8Bit(printed)) : QString{};
    }
#endif
    return recordedCallSite(source.tep, site);
}

QStringList argumentWords(tep_handle *tep, tep_event *event, const tep_record *record)
{
    const auto *format = tep_find_field(event, "args");
    if (!format)
        return {};
    const int width = tep_get_long_size(tep);
    qint64 offset = format->offset;
    qint64 length = format->size ? format->size : record->size - offset;
    if (format->flags & TEP_FIELD_IS_DYNAMIC) {
        unsigned long long location;
        if (!field(event, record, "args", location) || location > std::numeric_limits<uint32_t>::max())
            return {};
        offset = location & 0xffff;
        length = location >> 16;
        if (format->flags & TEP_FIELD_IS_RELATIVE)
            offset += qint64(format->offset) + format->size;
    }
    if ((width != 4 && width != 8) || offset < 0 || length <= 0 || length % width ||
        length / width > 64 || offset > record->size - length)
        return {};
    QStringList words;
    for (int index = 0; index < length / width; ++index)
        words.append(hexValue(tep_read_number(tep, static_cast<const char *>(record->data) + offset + index * width, width)));
    return words;
}

class WaitPhases : public QWidget {
public:
    explicit WaitPhases(QWidget *parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("funcgraph-wait-phase-bar"));
        setAccessibleName(QStringLiteral("Observed off-CPU phases"));
        setFixedHeight(7);
    }

    void setPhases(double beforeWake, const QColor &beforeColor, const QColor &afterColor, const QString &description)
    {
        fraction = qBound(0.0, beforeWake, 1.0);
        before = beforeColor;
        after = afterColor;
        setToolTip(description);
        setAccessibleDescription(description);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const int split = qRound(width() * fraction);
        painter.fillRect(0, 0, split, height(), before);
        painter.fillRect(split, 0, width() - split, height(), after);
    }

private:
    QColor before, after;
    double fraction = 0.0;
};

const Call *callAt(const Scan &scan, ssize_t row)
{
    const auto call = std::lower_bound(scan.calls.cbegin(), scan.calls.cend(), row,
        [](const Call &candidate, ssize_t target) { return candidate.entry < target; });
    return call != scan.calls.cend() && call->entry == row ? &*call : nullptr;
}

struct WaitCallLinks {
    ssize_t switchOut = -1;
    QString switchOutName;
    ssize_t wakeRequest = -1;
};

struct WakeRequestLinks {
    std::vector<std::pair<ssize_t, int>> rows;
    ssize_t nextAfter = -1;
};

class SelectionTitleLabel : public QLabel {
public:
    explicit SelectionTitleLabel(QWidget *parent) : QLabel(parent) {}

    std::function<void(const QString &)> findSymbol;

    QString functionSymbol() const { return copySymbol ? fullTitle : QString(); }

    void setHeading(const QString &heading, bool function = false)
    {
        fullTitle = heading;
        copySymbol = function;
        setAccessibleName(heading);
        setToolTip(function ? QStringLiteral("<qt>%1</qt>").arg(heading.toHtmlEscaped()) : QString());
        updateLabel();
        updateGeometry();
    }

    QSize sizeHint() const override
    {
        return {preferredWidth(font()), QLabel::sizeHint().height()};
    }

    int preferredWidth(const QFont &font) const
    {
        return QFontMetrics(font).horizontalAdvance(fullTitle.left(48));
    }

    int shortenedWidth(const QFont &font) const
    {
        constexpr int edgeCharacters = 6;
        const auto label = fullTitle.size() <= 2 * edgeCharacters + 1 ? fullTitle
            : fullTitle.left(edgeCharacters) + QChar(0x2026) + fullTitle.right(edgeCharacters);
        return QFontMetrics(font).horizontalAdvance(label);
    }

    QSize minimumSizeHint() const override { return {0, QLabel::minimumSizeHint().height()}; }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        if (event->size().width() != event->oldSize().width())
            updateLabel();
    }

    void changeEvent(QEvent *event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange)
            updateLabel();
    }

    void contextMenuEvent(QContextMenuEvent *event) override
    {
        if (!copySymbol) {
            QLabel::contextMenuEvent(event);
            return;
        }
        if (!menu) {
            menu = new QMenu(this);
            menu->setObjectName(QStringLiteral("funcgraph-selection-title-menu"));
        }
        menu->clear();
        if (findSymbol)
            menu->addAction(QStringLiteral("Find this function"), this, [this, symbol = fullTitle] { findSymbol(symbol); });
        menu->addAction(QStringLiteral("Copy full function name"), this, [symbol = fullTitle] {
            QApplication::clipboard()->setText(symbol);
        });
        if (hasSelectedText()) {
            menu->addAction(QStringLiteral("Copy selected text"), this, [selection = selectedText()] {
                QApplication::clipboard()->setText(selection);
            });
        }
        menu->popup(event->globalPos());
        event->accept();
    }

private:
    void updateLabel()
    {
        const auto visible = copySymbol ? fontMetrics().elidedText(fullTitle, Qt::ElideMiddle, contentsRect().width()) : fullTitle;
        if (text() != visible)
            setText(visible);
    }

    QString fullTitle;
    bool copySymbol = false;
    QMenu *menu = nullptr;
};

class SourceLocationLabel : public QLabel {
public:
    explicit SourceLocationLabel(QWidget *parent) : QLabel(parent)
    {
        setAccessibleName(QStringLiteral("Resolved source location"));
        setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setTextFormat(Qt::RichText);
        setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
        setFocusPolicy(Qt::NoFocus);
    }

    void setLocation(const QString &location, const QUrl &link)
    {
        fullLocation = location;
        url = link;
        setAccessibleDescription(location);
        setToolTip(location.isEmpty() ? QString() : QStringLiteral("<qt>%1%2</qt>")
            .arg(location.toHtmlEscaped(), url.isEmpty() ? QString() : QStringLiteral("<br>Open in browser")));
        setFocusPolicy(url.isEmpty() ? Qt::NoFocus : Qt::StrongFocus);
        updateLabel();
    }

    const QString &location() const { return fullLocation; }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        updateLabel();
    }

    void changeEvent(QEvent *event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange)
            updateLabel();
    }

private:
    void updateLabel()
    {
        const auto metrics = fontMetrics();
        const int width = contentsRect().width();
        const auto prefix = QStringLiteral("(inlined by) ");
        const auto caption = fullLocation.startsWith(prefix) && metrics.horizontalAdvance(fullLocation) > width
            ? fullLocation.mid(prefix.size()) : fullLocation;
        auto visible = metrics.elidedText(caption, Qt::ElideMiddle, width);
        const auto separator = caption.indexOf(QStringLiteral(" at "));
        if (separator >= 0 && visible != caption) {
            const auto filename = caption.mid(std::max(separator + 4, caption.lastIndexOf(QLatin1Char('/')) + 1));
            if (!visible.endsWith(filename))
                visible = metrics.elidedText(caption.mid(separator + 4), Qt::ElideLeft, width);
        }
        const auto escaped = visible.toHtmlEscaped();
        const auto label = url.isEmpty() ? escaped : QStringLiteral("<a href='%1' style='color:%2;text-decoration:none'>%3</a>")
            .arg(url.toString(QUrl::FullyEncoded).toHtmlEscaped(), palette().color(foregroundRole()).name(), escaped);
        if (text() != label)
            setText(label);
    }

    QString fullLocation;
    QUrl url;
};

class SourceToolbar : public QWidget {
public:
    SourceToolbar(const QString &key, QWidget *parent) : QWidget(parent)
    {
        setObjectName(key + QStringLiteral("-bar"));
        row = new QBoxLayout(QBoxLayout::LeftToRight, this);
        row->setContentsMargins(8, 2, 7, 2);
        row->setSpacing(4);
        location = new SourceLocationLabel(this);
        location->setObjectName(key + QStringLiteral("-location"));
        row->addWidget(location, 1);
        actions = new QHBoxLayout;
        actions->setSpacing(4);
        row->addLayout(actions);
        row->setAlignment(actions, Qt::AlignLeft);

        jumpCallSite = new QAction(QStringLiteral("Call Site"), this);
        jumpDefinition = new QAction(QStringLiteral("Definition"), this);
        jumpInlineChain = new QAction(QStringLiteral("Inline chain"), this);
        jumpInlineChain->setToolTip(QStringLiteral("Browse the inline frames at this call site"));
        jumpInlineChain->setVisible(false);
        jumpInlineTracks = new QAction(QStringLiteral("Inline tracks"), this);
        jumpInlineTracks->setToolTip(QStringLiteral("Show this call's inline frames in the timeline without changing the time window"));
        jumpInlineTracks->setVisible(false);
        jumpSeparator = new QAction(this);
        jumpSeparator->setSeparator(true);
        callSite = addButton(key + QStringLiteral("-jump-call-site"));
        callSite->setDefaultAction(jumpCallSite);
        definition = addButton(key + QStringLiteral("-jump-definition"));
        definition->setDefaultAction(jumpDefinition);
        inlineChain = addButton(key + QStringLiteral("-jump-inline-chain"));
        inlineChain->setDefaultAction(jumpInlineChain);
        inlineChain->hide();
        inlineTracks = addButton(key + QStringLiteral("-jump-inline-tracks"));
        inlineTracks->setDefaultAction(jumpInlineTracks);
        inlineTracks->hide();
        copy = new QAction(style()->standardIcon(QStyle::SP_FileIcon), QStringLiteral("Copy"), this);
        copy->setToolTip(QStringLiteral("Copy the resolved source location"));
        copy->setEnabled(false);
        copyButton = addButton(key + QStringLiteral("-copy"));
        copyButton->setDefaultAction(copy);
        copyButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        copyButton->setAccessibleName(QStringLiteral("Copy source location"));
        connect(copy, &QAction::triggered, location, [this] { QApplication::clipboard()->setText(location->location()); });

        openOnline = new QAction(QStringLiteral("Open Online"), this);
        openOnline->setEnabled(false);
        onlineButton = addButton(key + QStringLiteral("-open-online"));
        onlineButton->setDefaultAction(openOnline);

        more = addButton(key + QStringLiteral("-more"), QStringLiteral("More"));
        more->setAccessibleName(QStringLiteral("More source actions"));
        more->setToolTip(QStringLiteral("Source location and reading options"));
        more->setPopupMode(QToolButton::InstantPopup);
        auto *menu = new QMenu(more);
        menu->addAction(jumpInlineChain);
        menu->addAction(jumpInlineTracks);
        menu->addAction(copy);
        menu->addAction(openOnline);
        more->setMenu(menu);
        connect(menu, &QMenu::aboutToShow, this, [this] { sourceMenuOpen = true; });
        connect(menu, &QMenu::aboutToHide, this, [this] {
            sourceMenuOpen = false;
            QTimer::singleShot(0, this, [this] { adaptLayout(); });
        });
        more->hide();
        parent->installEventFilter(this);
    }

    void setLocation(const QString &path, const QUrl &url, const QString &onlineLabel)
    {
        location->setLocation(path, url);
        copy->setEnabled(!path.isEmpty());
        openOnline->setEnabled(!url.isEmpty());
        openOnline->setText(onlineLabel);
        openOnline->setToolTip(url.isEmpty() ? QStringLiteral("No online link for this source location.") : url.toDisplayString());
        adaptLayout();
    }

    void addPreviewActions(const QList<QAction *> &previewActions)
    {
        more->menu()->addSeparator();
        more->menu()->addActions(previewActions);
    }

    void setInlineChainAvailable(bool available)
    {
        jumpInlineChain->setVisible(available);
        jumpInlineTracks->setVisible(available);
        adaptLayout();
    }

    SourceLocationLabel *location;
    QAction *jumpCallSite, *jumpDefinition, *jumpInlineChain, *jumpInlineTracks, *openOnline;

protected:
    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)
            adaptLayout();
        return QWidget::event(event);
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == parentWidget() && event->type() == QEvent::Resize)
            adaptLayout();
        return QWidget::eventFilter(object, event);
    }

private:
    enum class Layout { Full, Compact, CompactWithTracks, Stacked, Condensed };

    QToolButton *addButton(const QString &name, const QString &label = {})
    {
        auto *button = new QToolButton(this);
        button->setObjectName(name);
        button->setText(label);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setAutoRaise(true);
        actions->addWidget(button);
        return button;
    }

    void adaptLayout()
    {
        if (!more || !more->menu() || sourceMenuOpen)
            return;
        const auto margins = row->contentsMargins();
        const int available = width() - margins.left() - margins.right() - row->spacing();
        const auto metrics = location->fontMetrics();
        const int pathWidth = metrics.horizontalAdvance(location->location());
        const int character = metrics.horizontalAdvance(QLatin1Char('M'));
        const int navigation = callSite->sizeHint().width() + definition->sizeHint().width();
        const bool hasInlineChain = jumpInlineChain->isVisible();
        const int chainWidth = hasInlineChain ? inlineChain->sizeHint().width() + inlineTracks->sizeHint().width() + 2 * actions->spacing() : 0;
        const int fullActions = navigation + chainWidth + copyButton->sizeHint().width() + onlineButton->sizeHint().width() + 3 * actions->spacing();
        const int compactActions = navigation + more->sizeHint().width() + 2 * actions->spacing();
        const int compactWidth = compactActions + std::min(pathWidth, 14 * character);
        const bool needsOverflow = fullActions + std::min(pathWidth, 24 * character) > available;
        const bool needsTwoRows = needsOverflow && compactWidth > available;
        const bool fitsTracks = hasInlineChain && compactWidth + inlineTracks->sizeHint().width() + actions->spacing() <= available;
        const int stackedHeight = margins.top() + margins.bottom() + row->spacing() + location->sizeHint().height() +
            std::max({callSite->sizeHint().height(), definition->sizeHint().height(), more->sizeHint().height()});
        const bool shortPage = parentWidget()->contentsRect().height() < stackedHeight + 5 * metrics.lineSpacing();
        const auto next = needsTwoRows ? (shortPage ? Layout::Condensed : Layout::Stacked)
                                      : needsOverflow ? (fitsTracks ? Layout::CompactWithTracks : Layout::Compact) : Layout::Full;
        const bool showTracks = hasInlineChain && (next == Layout::Full || next == Layout::CompactWithTracks);
        if (next == presentation) {
            inlineChain->setVisible(hasInlineChain && next == Layout::Full);
            inlineTracks->setVisible(showTracks);
            return;
        }

        auto *menu = more->menu();
        const bool full = next == Layout::Full;
        const bool condensed = next == Layout::Condensed;
        auto *focused = QApplication::focusWidget();
        const bool overflowFocused = focused == more || menu->isVisible();
        const bool moveToOverflow = (!full && (focused == copyButton || focused == onlineButton || focused == inlineChain)) ||
            (!showTracks && focused == inlineTracks) ||
            (condensed && (focused == callSite || focused == definition));
        if (moveToOverflow)
            overflowOrigin = static_cast<QToolButton *>(focused);
        const bool moveFromOverflow = overflowFocused && (full || (showTracks && overflowOrigin == inlineTracks) ||
            (presentation == Layout::Condensed && (overflowOrigin == callSite || overflowOrigin == definition)));
        const bool moveTracks = (presentation == Layout::CompactWithTracks) != (next == Layout::CompactWithTracks);
        if (full || moveTracks || condensed != (presentation == Layout::Condensed))
            menu->hide();
        if (next == Layout::CompactWithTracks)
            menu->removeAction(jumpInlineTracks);
        else if (presentation == Layout::CompactWithTracks)
            menu->insertAction(copy, jumpInlineTracks);
        if (condensed) {
            menu->insertActions(jumpInlineChain, {jumpCallSite, jumpDefinition, jumpSeparator});
        } else if (presentation == Layout::Condensed) {
            for (auto *action : {jumpCallSite, jumpDefinition, jumpSeparator})
                menu->removeAction(action);
        }
        presentation = next;
        row->setDirection(next == Layout::Stacked ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        more->setVisible(!full);
        callSite->setVisible(!condensed);
        definition->setVisible(!condensed);
        inlineChain->setVisible(hasInlineChain && full);
        inlineTracks->setVisible(showTracks);
        copyButton->setVisible(full);
        onlineButton->setVisible(full);
        if (moveToOverflow) {
            more->setFocus(Qt::OtherFocusReason);
        } else if (moveFromOverflow) {
            auto *target = overflowOrigin ? overflowOrigin : copyButton;
            overflowOrigin = nullptr;
            (target->isVisible() && target->isEnabled() ? target : callSite)->setFocus(Qt::OtherFocusReason);
        }
    }

    QBoxLayout *row;
    QHBoxLayout *actions;
    QAction *copy, *jumpSeparator;
    QToolButton *callSite, *definition, *inlineChain, *inlineTracks, *copyButton, *onlineButton, *more = nullptr;
    QToolButton *overflowOrigin = nullptr;
    Layout presentation = Layout::Full;
    bool sourceMenuOpen = false;
};

class SourceCodeBrowser : public QTextBrowser {
public:
    explicit SourceCodeBrowser(QWidget *parent) : QTextBrowser(parent)
    {
        wrap = new QAction(QStringLiteral("Wrap long lines"), this);
        wrap->setObjectName(QStringLiteral("funcgraph-source-wrap"));
        wrap->setCheckable(true);
        setLineWrapMode(QTextEdit::NoWrap);
        setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        connect(wrap, &QAction::toggled, this, [this](bool enabled) {
            const auto anchor = readingAnchor();
            auto *horizontal = horizontalScrollBar();
            if (enabled) {
                unwrappedHorizontal = horizontal->value();
                allowLineWrapping();
            }
            setLineWrapMode(enabled ? QTextEdit::WidgetWidth : QTextEdit::NoWrap);
            restoreAnchor(anchor);
            if (!enabled)
                horizontal->setValue(unwrappedHorizontal);
        });
    }

    QAction *wrapAction() const { return wrap; }
    void setFindAction(QAction *action) { findInSource = action; }

    void setExcerptHighlights(const QList<QTextEdit::ExtraSelection> &highlights)
    {
        excerptHighlights = highlights;
        setExtraSelections(excerptHighlights);
    }

    void showSearchMatch(const QTextCursor &match, bool reveal)
    {
        auto highlights = excerptHighlights;
        if (!match.isNull()) {
            QTextEdit::ExtraSelection highlight;
            highlight.cursor = match;
            highlight.format.setBackground(palette().brush(QPalette::Active, QPalette::Highlight));
            highlight.format.setForeground(palette().brush(QPalette::Active, QPalette::HighlightedText));
            highlights.append(highlight);
        }
        setExtraSelections(highlights);
        if (!reveal || match.isNull())
            return;

        auto start = match;
        start.setPosition(match.selectionStart());
        const auto bounds = viewport()->rect().adjusted(4, 3, -4, -3);
        const auto first = cursorRect(start);
        const auto last = cursorRect(match);
        const auto scrollIntoView = [](QScrollBar *scroll, int low, int high, int first, int last) {
            if (first < low || last - first > high - low)
                scroll->setValue(scroll->value() + first - low);
            else if (last > high)
                scroll->setValue(scroll->value() + last - high);
        };
        scrollIntoView(verticalScrollBar(), bounds.top(), bounds.bottom(), first.top(), last.bottom());
        scrollIntoView(horizontalScrollBar(), bounds.left(), bounds.right(), first.left(), last.right());
    }

    void setSourceHtml(const QString &html)
    {
        unwrappedHorizontal = 0;
        setHtml(html);
        if (wrap->isChecked())
            allowLineWrapping();
    }

    void showStart()
    {
        readingLine = {};
        verticalScrollBar()->setValue(0);
    }

    void revealExcerpt(const QString &heading, bool fromTop = false)
    {
        trackAnchor(heading + QStringLiteral("-line"));
        auto *scroll = verticalScrollBar();
        if (fromTop)
            scroll->setValue(0);
        else
            scrollToAnchor(heading);
        if (readingLine.isNull())
            return;
        const int context = std::min(viewport()->height() / 3, fontMetrics().height() * 4);
        const int top = cursorRect(readingLine).top();
        if (top > context)
            scroll->setValue(scroll->value() + top - context);
    }

protected:
    void contextMenuEvent(QContextMenuEvent *event) override
    {
        const auto position = event->pos() + QPoint(horizontalScrollBar()->value(), verticalScrollBar()->value());
        std::unique_ptr<QMenu> menu(createStandardContextMenu(position));
        menu->addSeparator();
        if (findInSource)
            menu->addAction(findInSource);
        menu->addAction(wrap);
        menu->exec(event->globalPos());
    }

    void resizeEvent(QResizeEvent *event) override
    {
        if (wrap->isChecked() && event->oldSize().width() > 0 && event->size().width() != event->oldSize().width()) {
            const auto anchor = readingAnchor();
            QTextBrowser::resizeEvent(event);
            restoreAnchor(anchor);
            return;
        }
        const auto previous = readingLine.isNull() ? QRect() : cursorRect(readingLine);
        const bool follow = !previous.isEmpty() && previous.top() >= 0 && previous.bottom() < event->oldSize().height() &&
                            event->size().height() < event->oldSize().height();
        QTextBrowser::resizeEvent(event);
        if (!follow)
            return;
        const auto line = cursorRect(readingLine);
        const int height = viewport()->height();
        if (line.bottom() >= height && height >= line.height()) {
            auto *scroll = verticalScrollBar();
            scroll->setValue(scroll->value() + line.bottom() + 1 - height);
        }
    }

public:
    struct ReadingAnchor {
        QTextCursor cursor;
        int top = 0;
    };

    ReadingAnchor readingAnchor() const
    {
        if (verticalScrollBar()->value() == 0)
            return {};
        const auto cursor = cursorForPosition(QPoint(0, 0));
        return {cursor, cursorRect(cursor).top()};
    }

    void restoreAnchor(const ReadingAnchor &anchor)
    {
        auto *scroll = verticalScrollBar();
        scroll->setValue(anchor.cursor.isNull() ? 0 : scroll->value() + cursorRect(anchor.cursor).top() - anchor.top);
    }

    SourcePosition readingPosition() const
    {
        const auto anchor = readingAnchor();
        const int horizontal = wrap->isChecked() ? unwrappedHorizontal : horizontalScrollBar()->value();
        return {anchor.cursor.position(), anchor.top, horizontal};
    }

    void restorePosition(const SourcePosition &position)
    {
        ReadingAnchor anchor;
        if (position.character >= 0 && position.character < document()->characterCount()) {
            anchor = {QTextCursor(document()), position.top};
            anchor.cursor.setPosition(position.character);
        }
        restoreAnchor(anchor);
        if (wrap->isChecked())
            unwrappedHorizontal = position.horizontal;
        else
            horizontalScrollBar()->setValue(position.horizontal);
    }

private:
    void allowLineWrapping()
    {
        QTextCursor edit(document());
        edit.beginEditBlock();
        for (auto block = document()->begin(); block.isValid(); block = block.next()) {
            auto format = block.blockFormat();
            if (!format.nonBreakableLines())
                continue;
            format.setNonBreakableLines(false);
            edit.setPosition(block.position());
            edit.setBlockFormat(format);
        }
        edit.endEditBlock();
    }

    void trackAnchor(const QString &name)
    {
        readingLine = {};
        for (const auto &selection : excerptHighlights) {
            const auto block = selection.cursor.block();
            for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
                if (fragment.fragment().charFormat().anchorNames().contains(name)) {
                    readingLine = selection.cursor;
                    return;
                }
            }
        }
    }

    QAction *wrap;
    QAction *findInSource = nullptr;
    QTextCursor readingLine;
    QList<QTextEdit::ExtraSelection> excerptHighlights;
    int unwrappedHorizontal = 0;
};

class SourceFindBar : public QWidget {
public:
    SourceFindBar(SourceCodeBrowser *code, const QString &key, QWidget *page) : QWidget(page), code(code)
    {
        setObjectName(key + QStringLiteral("-find-bar"));
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(7, 2, 7, 2);
        layout->setSpacing(4);
        query = new QLineEdit(this);
        query->setObjectName(key + QStringLiteral("-find-query"));
        query->setPlaceholderText(QStringLiteral("Find in source…"));
        query->setAccessibleName(QStringLiteral("Find in source"));
        query->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        layout->addWidget(query, 1);
        status = new QLabel(this);
        status->setObjectName(key + QStringLiteral("-find-status"));
        layout->addWidget(status);
        const auto button = [&](QStyle::StandardPixmap icon, const QString &name, const QString &tooltip) {
            auto *control = new QToolButton(this);
            control->setAutoRaise(true);
            control->setIcon(style()->standardIcon(icon));
            control->setAccessibleName(name);
            control->setToolTip(tooltip);
            layout->addWidget(control);
            return control;
        };
        previous = button(QStyle::SP_ArrowUp, QStringLiteral("Previous source match"), QStringLiteral("Previous match (Shift+F3)"));
        next = button(QStyle::SP_ArrowDown, QStringLiteral("Next source match"), QStringLiteral("Next match (F3)"));
        auto *close = button(QStyle::SP_DialogCloseButton, QStringLiteral("Close source search"), QStringLiteral("Close search (Esc)"));
        connect(previous, &QToolButton::clicked, this, [this] { step(-1); });
        connect(next, &QToolButton::clicked, this, [this] { step(1); });
        connect(close, &QToolButton::clicked, this, &SourceFindBar::dismiss);
        connect(query, &QLineEdit::textChanged, this, [this] { refresh(true); });
        connect(query, &QLineEdit::returnPressed, this, [this] { step(1); });

        find = new QAction(QStringLiteral("Find in source…"), this);
        find->setObjectName(key + QStringLiteral("-find"));
        find->setShortcut(QKeySequence::Find);
        find->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        page->addAction(find);
        code->setFindAction(find);
        connect(find, &QAction::triggered, this, &SourceFindBar::reveal);
        for (const int direction : {-1, 1}) {
            navigation.append(new QShortcut(QKeySequence(direction < 0 ? Qt::SHIFT | Qt::Key_F3 : int(Qt::Key_F3)),
                page, this, [this, direction] { step(direction); }, Qt::WidgetWithChildrenShortcut));
        }
        navigation.append(new QShortcut(QKeySequence(Qt::Key_Escape), page, this, &SourceFindBar::dismiss, Qt::WidgetWithChildrenShortcut));
        for (auto *shortcut : navigation)
            shortcut->setEnabled(false);
        hide();
    }

    QAction *findAction() const { return find; }

    void documentChanged() { refresh(false); }

private:
    void reveal()
    {
        if (isHidden()) {
            show();
            for (auto *shortcut : navigation)
                shortcut->setEnabled(true);
            refresh(false);
        }
        query->setFocus(Qt::ShortcutFocusReason);
        query->selectAll();
    }

    void dismiss()
    {
        if (isHidden())
            return;
        hide();
        for (auto *shortcut : navigation)
            shortcut->setEnabled(false);
        matches.clear();
        code->showSearchMatch({}, false);
        code->setFocus(Qt::ShortcutFocusReason);
    }

    void refresh(bool revealMatch)
    {
        if (isHidden())
            return;
        matches.clear();
        const auto text = query->text();
        if (!text.isEmpty()) {
            auto *document = code->document();
            for (auto match = document->find(text); !match.isNull(); match = document->find(text, match.selectionEnd()))
                matches.append(match);
        }
        current = -1;
        if (!matches.isEmpty()) {
            const int visible = code->cursorForPosition(QPoint(0, 0)).position();
            const auto first = std::lower_bound(matches.cbegin(), matches.cend(), visible,
                [](const QTextCursor &match, int position) { return match.selectionStart() < position; });
            current = first == matches.cend() ? 0 : int(first - matches.cbegin());
        }
        previous->setEnabled(current >= 0);
        next->setEnabled(current >= 0);
        updateMatch(revealMatch);
    }

    void step(int direction)
    {
        if (isHidden() || matches.isEmpty())
            return;
        current = (current + direction + matches.size()) % matches.size();
        updateMatch(true);
    }

    void updateMatch(bool revealMatch)
    {
        if (current < 0) {
            status->setText(query->text().isEmpty() ? QString() : QStringLiteral("No matches"));
            code->showSearchMatch({}, false);
            return;
        }
        status->setText(QStringLiteral("%1/%2").arg(current + 1).arg(matches.size()));
        code->showSearchMatch(matches.at(current), revealMatch);
    }

    SourceCodeBrowser *code;
    QAction *find;
    QLineEdit *query;
    QLabel *status;
    QToolButton *previous, *next;
    QVector<QShortcut *> navigation;
    QVector<QTextCursor> matches;
    int current = -1;
};

class DetailsActionButton : public QToolButton {
public:
    using QToolButton::QToolButton;

    int widthForStyle(Qt::ToolButtonStyle buttonStyle) const
    {
        if (toolButtonStyle() == buttonStyle)
            return sizeHint().width();
        QStyleOptionToolButton option;
        initStyleOption(&option);
        option.toolButtonStyle = buttonStyle;
        auto content = option.iconSize;
        if (buttonStyle == Qt::ToolButtonTextOnly) {
            const auto font = fontMetrics();
            content = font.size(Qt::TextShowMnemonic, text());
            content.rwidth() += 2 * font.horizontalAdvance(QLatin1Char(' '));
        }
        option.rect.setSize(content);
        if (popupMode() == QToolButton::MenuButtonPopup)
            content.rwidth() += style()->pixelMetric(QStyle::PM_MenuButtonIndicator, &option, this);
        return style()->sizeFromContents(QStyle::CT_ToolButton, &option, content, this).width();
    }
};

class FunctionDetails : public QWidget {
public:
    struct CallTrailEntry {
        ssize_t entry, event;
        QWidget *page;
        QTextBrowser *pane;
        int scroll;
        DetailsReading reading;
    };

    explicit FunctionDetails(KsMainWindow *window, DisplayPreferences &display, std::function<bool(ssize_t, ssize_t)> selectFrame,
                             std::function<void()> locateSelection, std::function<void()> showFilteredSelection,
                             std::function<void(ssize_t, bool)> inspectWaitCall, std::function<void(bool)> returnFromDetour,
                             std::function<WakeRequestLinks(ssize_t, ssize_t)> wakeRequests, std::function<void(ssize_t)> inspectWakeWait,
                             std::function<void()> fitSelection, std::function<bool(bool)> selectWaitPhase,
                             std::function<void(QWidget *)> analyzeInterval, std::function<void(QWidget *)> analyzeResume,
                             std::function<void(ssize_t, bool, QWidget *)> visitEvent, std::function<void(QWidget *)> showInCallTree,
                             std::function<void(const QString &)> findSymbol,
                             std::function<void(const QString &)> findBlockedLocation)
        : QWidget(window), window(window), selectFrame(std::move(selectFrame)), fitSelection(std::move(fitSelection)),
          visitEvent(std::move(visitEvent)), wakeRequests(std::move(wakeRequests)), inspectWakeWait(std::move(inspectWakeWait))
    {
        setObjectName(QStringLiteral("funcgraph-function-details"));
        setSizePolicy(QSizePolicy::Ignored, sizePolicy().verticalPolicy());
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(12, 6, 12, 8);
        layout->setSpacing(8);
        header = new QFrame(this);
        header->setObjectName(QStringLiteral("funcgraph-function-details-header"));
        header->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
        header->setStyleSheet(QStringLiteral("QFrame#funcgraph-function-details-header {"
            "background: palette(base); border: 1px solid palette(mid); border-radius: 7px; }"));
        auto *headerLayout = new QVBoxLayout(header);
        headerLayout->setContentsMargins(0, 0, 0, 0);
        headerLayout->setSpacing(0);
        headerBar = new QBoxLayout(QBoxLayout::LeftToRight);
        headerBar->setContentsMargins(11, 5, 9, 5);
        headerBar->setSpacing(7);
        headerIdentity = new QHBoxLayout;
        headerActions = new QHBoxLayout;
        headerIdentity->setSpacing(headerBar->spacing());
        headerActions->setSpacing(headerBar->spacing());
        headerBar->addLayout(headerIdentity, 1);
        headerBar->addLayout(headerActions);
        headerBar->setAlignment(headerActions, Qt::AlignLeft);
        title = new SelectionTitleLabel(header);
        title->setObjectName(QStringLiteral("funcgraph-function-details-title"));
        title->findSymbol = std::move(findSymbol);
        title->setTextFormat(Qt::PlainText);
        title->setTextInteractionFlags(Qt::TextSelectableByMouse);
        compactTitleFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        compactTitleFont.setBold(true);
        headingFont = compactTitleFont;
        if (headingFont.pointSizeF() > 0)
            headingFont.setPointSizeF(headingFont.pointSizeF() * 1.26);
        title->setFont(headingFont);
        title->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        title->setMinimumWidth(1);
        contextBadge = new QLabel(header);
        contextBadge->setObjectName(QStringLiteral("funcgraph-function-details-badge"));
        contextBadge->setTextFormat(Qt::PlainText);
        contextBadge->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        stackBack = new QToolButton(header);
        stackBack->setObjectName(QStringLiteral("funcgraph-call-stack-back"));
        stackBack->setIcon(style()->standardIcon(QStyle::SP_ArrowBack));
        stackBack->setAutoRaise(true);
        headerIdentity->addWidget(stackBack);
        headerIdentity->addWidget(contextBadge);
        headerIdentity->addWidget(title, 1);
        preset = new QComboBox(this);
        preset->setObjectName(QStringLiteral("funcgraph-timeline-preset"));
        preset->setAccessibleName(QStringLiteral("Timeline preset"));
        preset->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        preset->setMinimumContentsLength(10);
        preset->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        preset->setToolTip(QStringLiteral("The preset supplies source locations and prototypes; it does not filter or change the trace."));
        preset->addItem(QStringLiteral("Configured default"));
        preset->addItem(QStringLiteral("No preset"), QStringLiteral(""));
        if (qEnvironmentVariableIntValue(noStartupPreset))
            preset->setCurrentIndex(1);
        window->setProperty(timelinePresetProperty, preset->currentData());
        presetLabel = new QLabel(QStringLiteral("&Preset"), header);
        presetLabel->setBuddy(preset);
        presetLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        headerActions->addWidget(presetLabel);
        headerActions->addWidget(preset);
        compactPreset = new QToolButton(header);
        compactPreset->setObjectName(QStringLiteral("funcgraph-compact-preset"));
        compactPreset->setText(QStringLiteral("&Preset"));
        compactPreset->setAccessibleName(preset->accessibleName());
        compactPreset->setToolTip(preset->toolTip());
        compactPreset->setFocusPolicy(Qt::StrongFocus);
        compactPreset->setPopupMode(QToolButton::InstantPopup);
        auto *presetMenu = new QMenu(compactPreset);
        compactPreset->setMenu(presetMenu);
        connect(presetMenu, &QMenu::aboutToShow, this, [this, presetMenu] {
            presetMenu->clear();
            for (int index = 0; index < preset->count(); ++index) {
                auto *choice = presetMenu->addAction(preset->itemText(index));
                choice->setCheckable(true);
                choice->setChecked(index == preset->currentIndex());
                const QPersistentModelIndex item(preset->model()->index(index, preset->modelColumn(), preset->rootModelIndex()));
                connect(choice, &QAction::triggered, preset, [this, item] {
                    if (item.isValid())
                        preset->setCurrentIndex(item.row());
                });
            }
        });
        compactPreset->hide();
        headerActions->addWidget(compactPreset);
        locateButton = new DetailsActionButton(header);
        locateButton->setObjectName(QStringLiteral("funcgraph-selection-locate"));
        locateButton->setText(QStringLiteral("Locate"));
        locateButton->setIcon(style()->standardIcon(QStyle::SP_ArrowUp));
        locateButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        locateButton->setAccessibleName(QStringLiteral("Locate selection on timeline"));
#ifdef KS_HAS_TIMELINE_KEYS
        locateButton->setToolTip(QStringLiteral("Locate the inspected call or wait on the timeline. Press F in the details text to fit it without leaving the pane."));
#else
        locateButton->setToolTip(QStringLiteral("Locate the inspected call or wait on the timeline"));
#endif
        connect(locateButton, &QToolButton::clicked, this, std::move(locateSelection));
        headerActions->addWidget(locateButton);
        eventButton = new DetailsActionButton(header);
        eventButton->setObjectName(QStringLiteral("funcgraph-selection-events"));
#ifdef KS_HAS_TRACE_SLICE_EVENTS
        eventButton->setText(QStringLiteral("Events"));
        eventButton->setAccessibleName(QStringLiteral("Selection events"));
        eventButton->setToolTip(QStringLiteral("Open a recorded event or browse the interval without moving the timeline. Use Show in timeline in Events to locate a row."));
#else
        eventButton->setText(QStringLiteral("Original events"));
        eventButton->setAccessibleName(QStringLiteral("Original events"));
        eventButton->setToolTip(QStringLiteral("Original events: reveal the recorded rows without moving the markers"));
#endif
        eventButton->setIcon(style()->standardIcon(QStyle::SP_FileDialogListView));
        eventButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        eventButton->setPopupMode(QToolButton::InstantPopup);
        eventButton->setAutoRaise(false);
        auto *eventMenu = new QMenu(eventButton);
        eventButton->setMenu(eventMenu);
        entryAction = eventMenu->addAction(QString());
        returnAction = eventMenu->addAction(QString());
#ifdef KS_HAS_TRACE_SLICE_EVENTS
        eventMenu->addSection(QStringLiteral("Browse interval"));
#ifdef KS_HAS_TRACE_TASK_SLICE_EVENTS
        auto *taskEvents = eventMenu->addAction(QStringLiteral("This task only"), this, [this] { browseEventInterval(true); });
        taskEvents->setObjectName(QStringLiteral("funcgraph-details-task-events"));
        connect(eventMenu, &QMenu::aboutToShow, this, [this, taskEvents] {
            const auto *data = this->window->traceDataStore();
            taskEvents->setVisible(entryRow >= 0 && entryRow < data->size() && kshark_get_pid(data->rows()[entryRow]) > 0);
        });
#endif
        auto *allEvents = eventMenu->addAction(QStringLiteral("All tasks"), this, [this] { browseEventInterval(false); });
        allEvents->setObjectName(QStringLiteral("funcgraph-details-all-events"));
#endif
        headerActions->addWidget(eventButton);
        callTreeButton = new DetailsActionButton(header);
        callTreeButton->setObjectName(QStringLiteral("funcgraph-selection-call-tree"));
        callTreeButton->setText(QStringLiteral("Call Tree"));
        callTreeButton->setAccessibleName(QStringLiteral("Show in Call Tree"));
        callTreeButton->setToolTip(QStringLiteral("Show this exact call in Call Tree without moving the timeline or A/B markers"));
        callTreeButton->setIcon(QIcon::fromTheme(QStringLiteral("view-list-tree"), style()->standardIcon(QStyle::SP_FileDialogDetailedView)));
        callTreeButton->setFocusPolicy(Qt::StrongFocus);
        callTreeButton->hide();
        connect(callTreeButton, &QToolButton::clicked, this, [this, showInCallTree = std::move(showInCallTree)] {
            showInCallTree(callTreeButton);
        });
        headerActions->addWidget(callTreeButton);
        wakeRequestsButton = new DetailsActionButton(header);
        wakeRequestsButton->setObjectName(QStringLiteral("funcgraph-selection-wake-requests"));
        wakeRequestsButton->setText(QStringLiteral("Wake requests"));
        wakeRequestsButton->setAccessibleName(wakeRequestsButton->text());
        wakeRequestsButton->setToolTip(QStringLiteral("Inspect waits or open recorded wake requests from this call"));
        wakeRequestsButton->setIcon(style()->standardIcon(QStyle::SP_ArrowForward));
        wakeRequestsButton->setPopupMode(QToolButton::InstantPopup);
        wakeRequestsButton->setFocusPolicy(Qt::StrongFocus);
        wakeRequestsButton->hide();
        auto *wakeMenu = new QMenu(wakeRequestsButton);
        wakeRequestsButton->setMenu(wakeMenu);
        connect(wakeMenu, &QMenu::aboutToShow, this, [this, wakeMenu] { populateWakeRequests(wakeMenu); });
        headerActions->addWidget(wakeRequestsButton);
        analyzeButton = new DetailsActionButton(header);
        analyzeButton->setObjectName(QStringLiteral("funcgraph-selection-analyze"));
        analyzeButton->setText(QStringLiteral("Analyze"));
        analyzeButton->setIcon(QIcon::fromTheme(QStringLiteral("office-chart-bar"), style()->standardIcon(QStyle::SP_FileDialogContentsView)));
        analyzeButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        analyzeButton->setAccessibleName(QStringLiteral("Analyze selected interval"));
        analyzeButton->setToolTip(QStringLiteral("Analyze the selected call or wait phase without changing the timeline or A/B markers"));
        analyzeButton->setFocusPolicy(Qt::StrongFocus);
        analyzeButton->hide();
        const auto runAnalysis = [this, analyzeInterval = std::move(analyzeInterval)] { analyzeInterval(analyzeButton); };
        connect(analyzeButton, &QToolButton::clicked, this, runAnalysis);
        functionActions = new QMenu(analyzeButton);
        functionActions->setObjectName(QStringLiteral("funcgraph-selection-function-menu"));
        functionActions->addAction(QStringLiteral("Analyze this interval"), this, runAnalysis);
        functionActions->addAction(QStringLiteral("Find this function"), this, [this] {
            if (const auto symbol = title->functionSymbol(); !symbol.isEmpty())
                title->findSymbol(symbol);
        });
        waitActions = new QMenu(analyzeButton);
        waitActions->setObjectName(QStringLiteral("funcgraph-selection-wait-menu"));
        waitActions->addAction(QStringLiteral("Analyze this interval"), this, runAnalysis);
        waitActions->addAction(QStringLiteral("Find waits at this location"), this,
                               [this, findBlockedLocation = std::move(findBlockedLocation)] {
            if (showingWait && !blockedLocation.isEmpty())
                findBlockedLocation(blockedLocation);
        });
        headerActions->addWidget(analyzeButton);
        resumeCpuButton = new QToolButton(header);
        resumeCpuButton->setObjectName(QStringLiteral("funcgraph-wait-analyze-resume-cpu"));
        resumeCpuButton->setText(QStringLiteral("Analyze resume CPU"));
        resumeCpuButton->setAccessibleName(resumeCpuButton->text());
        resumeCpuButton->setMinimumWidth(1);
        resumeCpuButton->setFocusPolicy(Qt::StrongFocus);
        resumeCpuButton->hide();
        connect(resumeCpuButton, &QToolButton::clicked, this, [this, analyzeResume = std::move(analyzeResume)] {
            analyzeResume(resumeCpuButton);
        });
        headerActions->addWidget(resumeCpuButton);
        headerLayout->addLayout(headerBar);
        summary = new QWidget(header);
        summary->setObjectName(QStringLiteral("funcgraph-function-details-summary"));
        summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
        summary->setStyleSheet(QStringLiteral("QWidget#funcgraph-function-details-summary {"
            "background: palette(alternate-base); border-top: 1px solid palette(midlight);"
            "border-bottom-left-radius: 7px; border-bottom-right-radius: 7px; }"));
        metrics = new QBoxLayout(QBoxLayout::LeftToRight, summary);
        metrics->setContentsMargins(11, 4, 11, 5);
        metrics->setSpacing(0);
        auto *timingMetrics = new QHBoxLayout;
        auto *contextMetrics = new QHBoxLayout;
        timingMetrics->setSpacing(0);
        contextMetrics->setSpacing(0);
        metrics->addLayout(timingMetrics);
        metrics->addLayout(contextMetrics, 1);
        elapsedMetric = addMetric(timingMetrics, "Elapsed", "elapsed");
        returnValue = addMetric(timingMetrics, "Return value (raw)", "return");
        regularReturnWidth = returnValue->minimumWidth();
        cpuMetric = addMetric(contextMetrics, "CPU", "cpu");
        depthMetric = addMetric(contextMetrics, "Depth", "depth");
        taskMetric = addMetric(contextMetrics, "Task / PID", "task", true);
        headerLayout->addWidget(summary);
        phaseControls = new QWidget(header);
        phaseStrip = new QVBoxLayout(phaseControls);
        phaseStrip->setContentsMargins(10, 0, 10, 6);
        phaseStrip->setSpacing(3);
        waitPhases = new WaitPhases(phaseControls);
        phaseStrip->addWidget(waitPhases);
        auto *phaseLayout = new QHBoxLayout;
        phaseLayout->setSpacing(5);
        beforeWake = new QPushButton(phaseControls);
        afterWake = new QPushButton(phaseControls);
        beforeWake->setObjectName(QStringLiteral("funcgraph-wait-before-wake"));
        afterWake->setObjectName(QStringLiteral("funcgraph-wait-after-wake"));
        for (auto *button : {beforeWake, afterWake}) {
            button->setCheckable(true);
            button->setAutoExclusive(true);
            button->setFocusPolicy(Qt::StrongFocus);
            button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            button->installEventFilter(this);
            phaseLayout->addWidget(button, 1);
        }
        phaseStrip->addLayout(phaseLayout);
        headerLayout->addWidget(phaseControls);
        phaseControls->hide();
        const auto choosePhase = [this, selectWaitPhase = std::move(selectWaitPhase)](bool woken) {
            if (!selectWaitPhase(woken))
                (showingWokenPhase ? afterWake : beforeWake)->setChecked(true);
        };
        connect(beforeWake, &QPushButton::clicked, this, [choosePhase] { choosePhase(false); });
        connect(afterWake, &QPushButton::clicked, this, [choosePhase] { choosePhase(true); });
        emptyHint = new QLabel(QStringLiteral("Select a function or an off-CPU interval to inspect its recorded details."), header);
        emptyHint->setObjectName(QStringLiteral("funcgraph-selection-empty"));
        emptyHint->setWordWrap(true);
        emptyHint->setContentsMargins(11, 0, 11, 9);
        headerLayout->addWidget(emptyHint);
        filterBanner = new QWidget(header);
        filterBanner->setObjectName(QStringLiteral("funcgraph-selection-filter-banner"));
        filterBanner->setStyleSheet(QStringLiteral("QWidget#funcgraph-selection-filter-banner {"
            "background: palette(alternate-base); border-top: 1px solid palette(midlight);"
            "border-bottom-left-radius: 7px; border-bottom-right-radius: 7px; }"));
        filterLayout = new QBoxLayout(QBoxLayout::LeftToRight, filterBanner);
        filterLayout->setContentsMargins(11, 3, 9, 4);
        filterLayout->setSpacing(7);
        filterHint = new QLabel(filterBanner);
        filterHint->setObjectName(QStringLiteral("funcgraph-selection-filter-hint"));
        filterHint->setTextFormat(Qt::PlainText);
        filterHint->setWordWrap(true);
        filterLayout->addWidget(filterHint, 1);
        showFiltered = new QToolButton(filterBanner);
        showFiltered->setObjectName(QStringLiteral("funcgraph-selection-show-filtered"));
        showFiltered->setText(QStringLiteral("Show on timeline"));
        showFiltered->setToolTip(QStringLiteral("Adjust only the filters hiding this selection, then locate it"));
        connect(showFiltered, &QToolButton::clicked, this, std::move(showFilteredSelection));
        filterLayout->addWidget(showFiltered);
        filterBanner->installEventFilter(this);
        filterBanner->hide();
        headerLayout->addWidget(filterBanner);
        layout->addWidget(header);
        columns = makeColumns("funcgraph-function-details-columns");
        overviewTabs = new QTabWidget(columns);
        overviewTabs->setObjectName(QStringLiteral("funcgraph-function-details-overview-tabs"));
        auto *argumentsPage = new QWidget(overviewTabs);
        argumentsPage->setObjectName(QStringLiteral("funcgraph-function-details-arguments"));
        auto *argumentsLayout = new QVBoxLayout(argumentsPage);
        argumentsLayout->setContentsMargins(0, 0, 0, 0);
        argumentsLayout->setSpacing(0);
        text = makePane(argumentsPage, "Function arguments", "funcgraph-function-details-text");
        argumentsLayout->addWidget(text, 1);
        argumentsPage->setFocusProxy(text);
        overviewTabs->addTab(argumentsPage, QString::fromLatin1(overviewTabLabels[0].first));
        context = addPane(overviewTabs, overviewTabLabels[1].first, "funcgraph-function-details-context");
        stackPage = new QWidget(overviewTabs);
        stackPage->setObjectName(QStringLiteral("funcgraph-call-stack-page"));
        auto *stackLayout = new QVBoxLayout(stackPage);
        stackLayout->setContentsMargins(0, 0, 0, 0);
        stackLayout->setSpacing(0);
        stack = makePane(stackPage, "Call Stack", "funcgraph-function-details-stack");
        stackLayout->addWidget(stack, 1);
        stackPage->setFocusProxy(stack);
        stackNavigation = new QWidget(stackPage);
        stackNavigation->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        stackNav = new QBoxLayout(QBoxLayout::LeftToRight, stackNavigation);
        stackNav->setContentsMargins(7, 2, 7, 4);
        stackRange = new QToolButton(stackNavigation);
        stackRange->setObjectName(QStringLiteral("funcgraph-call-stack-range"));
        stackRange->setToolButtonStyle(Qt::ToolButtonTextOnly);
        stackRange->setPopupMode(QToolButton::InstantPopup);
        stackRange->setToolTip(QStringLiteral("Jump to either end of the recorded call stack"));
        auto *stackJump = new QMenu(stackRange);
        stackRange->setMenu(stackJump);
        outermostStack = stackJump->addAction(QStringLiteral("Outermost recorded frames"), this, [this] {
            if (stackPages)
                goToStackPage((stackFrameCount(*stackPages) - 1) / stackPageSize);
        });
        selectedStack = stackJump->addAction(QStringLiteral("Selected frame"), this, [this] { goToStackPage(0); });
        stackNav->addWidget(stackRange, 0, Qt::AlignLeading);
        auto *stackButtons = new QHBoxLayout;
        stackButtons->setSpacing(stackNav->spacing());
        stackButtons->addStretch(1);
        olderStack = new QPushButton(QStringLiteral("Older frames"), stackNavigation);
        olderStack->setObjectName(QStringLiteral("funcgraph-call-stack-older"));
        newerStack = new QPushButton(QStringLiteral("Newer frames"), stackNavigation);
        newerStack->setObjectName(QStringLiteral("funcgraph-call-stack-newer"));
        stackButtons->addWidget(olderStack);
        stackButtons->addWidget(newerStack);
        stackNav->addLayout(stackButtons);
        stackNavigation->installEventFilter(this);
        stackLayout->addWidget(stackNavigation);
        overviewTabs->addTab(stackPage, QString::fromLatin1(overviewTabLabels[2].first));
        connect(olderStack, &QPushButton::clicked, this, [this] { changeStackPage(true); });
        connect(newerStack, &QPushButton::clicked, this, [this] { changeStackPage(false); });
        calleesPage = new QWidget(overviewTabs);
        calleesPage->setObjectName(QStringLiteral("funcgraph-direct-calls-page"));
        auto *calleesLayout = new QVBoxLayout(calleesPage);
        calleesLayout->setContentsMargins(0, 0, 0, 0);
        calleesLayout->setSpacing(0);
        callees = makePane(calleesPage, "Recorded call graph", "funcgraph-direct-calls");
        callees->installEventFilter(this);
        calleesLayout->addWidget(callees, 1);
        calleesPage->setFocusProxy(callees);
        calleeNavigation = new QWidget(calleesPage);
        auto *calleeNav = new QHBoxLayout(calleeNavigation);
        calleeNav->setContentsMargins(7, 2, 7, 4);
        calleePageLabel = new QLabel(calleeNavigation);
        calleeNav->addWidget(calleePageLabel, 1);
        previousCallees = new QPushButton(QStringLiteral("Previous"), calleeNavigation);
        previousCallees->setObjectName(QStringLiteral("funcgraph-direct-calls-previous"));
        previousCallees->setAccessibleName(QStringLiteral("Previous page of direct calls"));
        nextCallees = new QPushButton(QStringLiteral("Next"), calleeNavigation);
        nextCallees->setObjectName(QStringLiteral("funcgraph-direct-calls-next"));
        nextCallees->setAccessibleName(QStringLiteral("Next page of direct calls"));
        calleeNav->addWidget(previousCallees);
        calleeNav->addWidget(nextCallees);
        calleesLayout->addWidget(calleeNavigation);
        calleeNavigation->hide();
        overviewTabs->addTab(calleesPage, QString::fromLatin1(overviewTabLabels[3].first));
        connect(previousCallees, &QPushButton::clicked, this, [this] { changeCalleePage(false); });
        connect(nextCallees, &QPushButton::clicked, this, [this] { changeCalleePage(true); });
        calleeTimer.setSingleShot(true);
        connect(&calleeTimer, &QTimer::timeout, this, [this] { renderCalleePage(); });
        sourceTabs = new QTabWidget(columns);
        sourceTabs->setObjectName(QStringLiteral("funcgraph-function-details-source-tabs"));
        source = addSource(sourceTabs, sourceTab, "funcgraph-function-details-source");
        setupColumnPreference(columns, wideSizes, display, QStringLiteral("call-left"), defaultCallLeft);
        layout->addWidget(columns, 1);
        waitPane = makeColumns("funcgraph-wait-details-columns");
        waitSummaryTabs = new QTabWidget(waitPane);
        waitSummaryTabs->setObjectName(QStringLiteral("funcgraph-wait-summary-tabs"));
        waitEventTabs = new QTabWidget(waitPane);
        waitEventTabs->setObjectName(QStringLiteral("funcgraph-wait-event-tabs"));
        auto *waitSummary = new QWidget(waitSummaryTabs);
        waitSummary->setObjectName(QStringLiteral("funcgraph-wait-summary-page"));
        auto *waitSummaryLayout = new QVBoxLayout(waitSummary);
        waitSummaryLayout->setContentsMargins(0, 0, 0, 0);
        waitSummaryLayout->setSpacing(0);
        waitText = makePane(waitSummary, "Wait summary", "funcgraph-wait-details-text");
        waitSummaryLayout->addWidget(waitText, 1);
        waitSummaryTabs->addTab(waitSummary, QStringLiteral("Wait summary"));
        waitEvents = addPane(waitEventTabs, waitEventsTab, "funcgraph-wait-details-events");
#ifndef KS_HAS_TIMELINE_KEYS
        waitText->installEventFilter(this);
        waitEvents->installEventFilter(this);
#endif
        waitEvents->document()->setDocumentMargin(4);
        setupColumnPreference(waitPane, wideWaitSizes, display, QStringLiteral("wait-left"), defaultWaitLeft);
        for (auto *tabs : {overviewTabs, sourceTabs, waitSummaryTabs, waitEventTabs}) {
            tabs->setMinimumSize(0, 0);
            tabs->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
            tabs->tabBar()->setUsesScrollButtons(true);
            tabs->tabBar()->setElideMode(Qt::ElideNone);
            tabs->setStyleSheet(QStringLiteral(
                "QTabWidget::pane { background: palette(base); border: 1px solid palette(mid); border-radius: 5px; }"
                "QTabBar::tab { background: transparent; color: palette(window-text); padding: 4px %1px;"
                "border: 0; border-bottom: 2px solid transparent; margin-right: %2px; }"
                "QTabBar::tab:hover { background: palette(alternate-base); }"
                "QTabBar::tab:selected { background: palette(base); color: palette(text);"
                "border-bottom-color: palette(highlight); }"
                "QTabBar::tab:focus { background: palette(midlight); }").arg(tabPadding).arg(tabMargin));
        }
        overviewTabs->tabBar()->installEventFilter(this);
        layout->addWidget(waitPane, 1);
        connect(waitText, &QTextBrowser::anchorClicked, this, [this, inspectWaitCall = std::move(inspectWaitCall)](const QUrl &link) {
            const bool wakeRequest = link.scheme() == QStringLiteral("trace-wake-call");
            const bool originalEvent = link.scheme() == QStringLiteral("trace-event");
            if (!showingWait || (!originalEvent && !wakeRequest && link.scheme() != QStringLiteral("trace-call")))
                return;
            bool valid = false;
            const auto row = link.path().toLongLong(&valid);
            if (!valid)
                return;
            if (originalEvent)
                goTo(row, true, waitText);
            else
                inspectWaitCall(row, wakeRequest);
        });
        connect(waitEvents, &QTextBrowser::anchorClicked, this, [this](const QUrl &link) {
            if (!showingWait || link.scheme() != QStringLiteral("trace-event"))
                return;
            bool valid = false;
            const auto row = link.path().toLongLong(&valid);
            if (valid)
                goTo(row, true);
        });
        connect(entryAction, &QAction::triggered, this, [this] { goTo(entryRow); });
        connect(returnAction, &QAction::triggered, this, [this] { goTo(returnRow); });
        connect(text, &QTextBrowser::anchorClicked, this, [this](const QUrl &link) {
            if (link != QUrl(QStringLiteral("trace-arguments:extra")) || !argumentContent ||
                argumentContent->count < 0 || argumentContent->count >= arguments.size())
                return;
            extraArgumentsExpanded = !extraArgumentsExpanded;
            const int scroll = text->verticalScrollBar()->value();
            renderArgumentTable();
            text->verticalScrollBar()->setValue(scroll);
        });
        connect(context, &QTextBrowser::anchorClicked, this, [this](const QUrl &link) {
            const auto scheme = link.scheme();
            if (!showingWait && scheme == QStringLiteral("trace-wake-page")) {
                changeWakeRequestPage(link.path() == QStringLiteral("1"));
            } else if (!showingWait && (scheme == QStringLiteral("trace-wake-wait") || scheme == QStringLiteral("trace-event"))) {
                bool valid = false;
                const auto row = link.path().toLongLong(&valid);
                if (!valid)
                    return;
                if (scheme == QStringLiteral("trace-event"))
                    goTo(row, true);
                else
                    this->inspectWakeWait(row);
            } else {
                followFrame(link, context);
            }
        });
        connect(stack, &QTextBrowser::anchorClicked, this, [this](const QUrl &link) { followFrame(link, stack); });
        connect(callees, &QTextBrowser::anchorClicked, this, [this](const QUrl &link) { followFrame(link, callees); });
        for (auto *tabs : {overviewTabs, sourceTabs, waitSummaryTabs, waitEventTabs}) {
            const auto remember = [this, tabs](int index) { rememberDetailsPage(tabs, tabs->widget(index)); };
            connect(tabs, &QTabWidget::currentChanged, this, remember);
            connect(tabs->tabBar(), &QTabBar::tabBarClicked, this, remember);
        }
        connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *focused) {
            if (!focused || adaptingLayout)
                return;
            for (auto *tabs : {overviewTabs, sourceTabs, waitSummaryTabs, waitEventTabs})
                if (tabs == focused || tabs->isAncestorOf(focused)) {
                    rememberDetailsPage(tabs, tabs->currentWidget());
                    break;
                }
        });
        connect(stackBack, &QToolButton::clicked, this, [this, returnFromDetour = std::move(returnFromDetour)] {
            if (stackTrail.empty()) {
                if (detourReturn)
                    returnFromDetour(stackBack->hasFocus());
            } else {
                returnToPreviousCall();
            }
        });
        connect(preset, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
            pendingSourceReading.reset();
            inlineSourceTarget.reset();
            invalidateInlineDiscovery();
            clearKnownInlineFrames();
            this->window->setProperty(timelinePresetProperty, preset->currentData());
            refresh();
        });
        connect(&worker, &QProcess::started, this, [this] { sendNext(); });
        connect(&worker, &QProcess::readyReadStandardOutput, this, [this] { readMetadata(); });
        connect(&worker, &QProcess::readyReadStandardError, this, [this] { worker.readAllStandardError(); });
        connect(&worker, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                workerFailed(worker.errorString());
        });
        connect(&worker, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this] {
            if (std::exchange(stoppingWorker, false)) {
                if (pending)
                    ensureWorker();
                return;
            }
            if (inFlight || inlineLookup || pending)
                workerFailed(QStringLiteral("The metadata helper stopped."));
        });
        connect(window, &KsMainWindow::traceRowsLoading, this, [this] { invalidateMetadataCache(); });
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, this, [this] {
            workerFailed(QStringLiteral("Source lookup timed out."));
        });
        replaceLookupTimer.setSingleShot(true);
        connect(&replaceLookupTimer, &QTimer::timeout, this, [this] {
            if (pending && (inlineLookup || (inFlight && inFlight->id != 0))) {
                cancelLookup();
                ensureWorker();
            }
        });
        clear();
        header->installEventFilter(this);
        text->installEventFilter(this);
        context->installEventFilter(this);
        source.page->installEventFilter(this);
    }

    ~FunctionDetails() override
    {
        worker.disconnect(this);
        if (worker.state() != QProcess::NotRunning) {
            worker.stopProcess();
            worker.waitForFinished(1000);
        }
    }

    void loadPresets()
    {
        if (!havePresets)
            ensureWorker();
    }

    void resetColumnLayout()
    {
        wideSizes = columnSizes(defaultCallLeft);
        wideWaitSizes = columnSizes(defaultWaitLeft);
        if (!compactLayout) {
            columns->setSizes(wideSizes);
            waitPane->setSizes(wideWaitSizes);
        }
    }

    void setFilterHint(const QString &hint)
    {
        if (filterHint->text() == hint)
            return;
        filterHint->setText(hint);
        if (!hint.isEmpty())
            adaptFilterBanner();
        filterBanner->setVisible(!hint.isEmpty());
    }

    void setDetourReturn(std::optional<bool> toWait)
    {
        detourReturn = toWait;
        updateBackButton();
    }

    void restoreWaitSummary(int scroll, bool focus)
    {
        waitSummaryTabs->setCurrentIndex(0);
        if (focus)
            waitText->setFocus(Qt::OtherFocusReason);
        waitText->verticalScrollBar()->setValue(scroll);
    }

    void focusInspection()
    {
        QWidget *page = nullptr;
        if (showingWait)
            page = (preferWaitEvents && waitEvents->isVisible()) || !waitText->isVisible() ? waitEvents : waitText;
        else
            page = lastFunctionPage && lastFunctionPage->isVisible() ? lastFunctionPage : overviewTabs->currentWidget();
        if (page && page->isVisible())
            page->setFocus(Qt::OtherFocusReason);
    }

    void showFollowedWakeRequest(ssize_t row, int target)
    {
        if (showingWait || entryRow < 0)
            return;
        if (lastFunctionPage && lastFunctionPage != context) {
            const auto *overview = overviewTabs->widget(wideOverviewTab);
            followedWakeOriginTabs = WakeRequestReading::OriginTabs{lastFunctionPage->objectName(),
                overview ? overview->objectName() : QString()};
        }
        followedWakeRequest = std::make_pair(row, target);
        pendingContextScroll = 0;
        const bool rendered = !callContextHtml.isEmpty();
        restoreReadingPage(context->objectName(), false);
        if (rendered)
            renderWakeRequestPage();
    }

#ifdef KS_HAS_SESSION_EXTENSIONS
    QJsonValue sessionPreset() const
    {
        return QJsonValue::fromVariant(preset->currentData());
    }

    void restorePreset(const QJsonValue &choice)
    {
        if ((!choice.isNull() && !choice.isString()) || qEnvironmentVariableIntValue(noStartupPreset) ||
            qEnvironmentVariableIntValue(startupPresetOverride))
            return;
        const auto previous = preset->currentData();
        const auto name = choice.toString();
        {
            const QSignalBlocker blocker(preset);
            if (!havePresets && preset->count() > 2)
                preset->removeItem(2);
            int index = choice.isNull() ? 0 : preset->findData(name);
            if (index < 0 && !havePresets) {
                preset->addItem(name, name);
                index = preset->count() - 1;
            }
            preset->setCurrentIndex(std::max(0, index));
            if (index < 0)
                showMissingPreset(name);
        }
        window->setProperty(timelinePresetProperty, preset->currentData());
        if (previous != preset->currentData())
            refresh();
        if (!name.isEmpty())
            loadPresets();
    }
#endif

    QString readingPage(bool wait) const
    {
        if (wait)
            return preferWaitEvents ? waitEvents->objectName() : waitSummaryTabs->widget(0)->objectName();
        return lastFunctionPage ? lastFunctionPage->objectName() : QString();
    }

    DetailsReading readingPosition(bool wait) const
    {
        DetailsReading reading;
        reading.page = readingPage(wait);
        if (wait) {
            if (const auto *selection = std::get_if<DeferredWait>(&deferred)) {
                reading.wait = selection->reading;
            } else if (showingWait && entryRow >= 0) {
                reading.wait.summary = pendingWaitReading.summary.value_or(waitText->verticalScrollBar()->value());
                reading.wait.events = pendingWaitReading.events.value_or(waitEvents->verticalScrollBar()->value());
            }
            return reading;
        }
        if (reading.page == source.page->objectName()) {
            if (const auto *overview = overviewTabs->widget(wideOverviewTab))
                reading.overviewPage = overview->objectName();
        }
        if (const auto *call = std::get_if<DeferredCall>(&deferred)) {
            reading.stack = call->reading.stack;
            reading.callees = call->reading.callees;
            reading.source = call->reading.source;
            reading.wakeRequests = call->reading.wakeRequests;
            return reading;
        }
        if (stackPages) {
            if (stackPages->reading)
                reading.stack = stackPages->reading;
            else if (!stackPages->dirty)
                reading.stack = PageReading{stackPages->position.page, stack->verticalScrollBar()->value()};
        }
        if (directCalls)
            reading.callees = directCalls->reading.value_or(PageReading{directCalls->offsets.size() - 1,
                directCalls->dirty ? 0 : callees->verticalScrollBar()->value()});
        reading.source = sourceReadingPosition();
        reading.wakeRequests = wakeRequestReading();
        return reading;
    }

    DetailsReading taskReadingPosition(bool wait) const
    {
        auto reading = readingPosition(wait);
        auto &requests = reading.wakeRequests;
        if (requests.originTabs && reading.page == context->objectName()) {
            reading.page = requests.originTabs->page;
            reading.overviewPage = requests.originTabs->overviewPage;
        }
        if (requests.followed) {
            requests.followed.reset();
            requests.originTabs.reset();
            requests.scroll = 0;
        }
        return reading;
    }

    std::vector<CallTrailEntry> callTrail() const
    {
        std::vector<CallTrailEntry> trail;
        trail.reserve(stackTrail.size());
        for (const auto &step : stackTrail)
            trail.push_back(step.origin);
        return trail;
    }

    void restoreCallTrail(std::vector<CallTrailEntry> trail)
    {
        stackTrail.clear();
        stackTrail.reserve(trail.size());
        for (auto &step : trail)
            stackTrail.push_back({std::move(step), {}, {}, true});
        updateBackButton();
    }

    void restoreReadingPage(const QString &name, bool wait)
    {
        if (name.isEmpty())
            return;
        auto *tabs = wait ? (compactLayout || name != waitEvents->objectName() ? waitSummaryTabs : waitEventTabs)
                          : (!compactLayout && name == source.page->objectName() ? sourceTabs : overviewTabs);
        for (int index = 0; index < tabs->count(); ++index) {
            auto *page = tabs->widget(index);
            if (page->objectName() != name)
                continue;
            {
                QScopedValueRollback<bool> adapting(adaptingLayout, true);
                tabs->setCurrentWidget(page);
            }
            rememberDetailsPage(tabs, page);
            return;
        }
    }

    void restoreReadingTabs(const DetailsReading &reading, bool wait)
    {
        if (!wait && reading.page == source.page->objectName() && !reading.overviewPage.isEmpty()) {
            for (int index = 0; index < overviewTabs->count(); ++index) {
                const auto *page = overviewTabs->widget(index);
                if (page == source.page || page->objectName() != reading.overviewPage)
                    continue;
                wideOverviewTab = index;
                if (!compactLayout)
                    overviewTabs->setCurrentIndex(index);
                break;
            }
        }
        restoreReadingPage(reading.page, wait);
    }

    void clear()
    {
#ifdef KS_HAS_TRACE_DETAILS_RETURN
        window->clearTraceDetailsReturn(this);
#endif
        deferred = {};
        resetSelection();
        setWaitMode(false);
        waitSummaryTabs->setCurrentIndex(0);
        waitText->clear();
        waitEvents->setExtraSelections({});
        waitEvents->setAccessibleDescription({});
        waitEvents->clear();
        locateButton->hide();
        setFilterHint({});
        eventButton->hide();
        callTreeButton->hide();
        analyzeButton->setMenu(nullptr);
        analyzeButton->hide();
        title->setHeading(QStringLiteral("Selection details"));
        contextBadge->hide();
        summary->hide();
        returnValue->clear();
        extraArgumentsExpanded = false;
        emptyHint->show();
        wideOverviewTab = 0;
        overviewTabs->setCurrentIndex(0);
        sourceTabs->setCurrentIndex(0);
        lastFunctionPage = overviewTabs->widget(0);
        preferWaitEvents = false;
        columns->hide();
        for (auto *pane : {text, context, callees})
            pane->clear();
        renderSource({});
#ifdef KS_HAS_CAPPED_TRACE_DETAILS
        window->setTraceDetailsFillSpace(this, 0);
#endif
    }

    void inspect(const Scan &scan, ssize_t row, bool fromStack = false, bool activate = true,
                 const DetailsReading &reading = {}, bool forInlineTracks = false)
    {
#ifdef KS_HAS_TRACE_DETAILS_RETURN
        if (activate)
            window->clearTraceDetailsReturn(this);
#endif
        const bool parentVisible = parentWidget()->isVisible();
        if (!forInlineTracks && (!parentVisible || (!activate && !isVisible()))) {
            resetSelection();
            deferred = DeferredCall{&scan, row, reading};
            return;
        }
        deferred = {};
        renderCall(scan, row, fromStack, reading);
        if (activate && parentVisible)
            window->showTraceDetailsTab(this);
    }

    void inspectWait(const Wait &wait, ssize_t row, const QString &taskLabel, const WaitCallLinks &links,
                     bool activate = true, const WaitReading &reading = {})
    {
        const bool sameWait = inspectAdjacentWaitPhase(wait, row);
#ifdef KS_HAS_TRACE_DETAILS_RETURN
        if (activate || !sameWait)
            window->clearTraceDetailsReturn(this);
#endif
        const bool parentVisible = parentWidget()->isVisible();
        if (!sameWait) {
            if (!parentVisible || (!activate && !isVisible())) {
                if (!std::holds_alternative<DeferredWait>(deferred))
                    resetSelection();
                deferred = DeferredWait{wait, row, taskLabel, links, reading};
                return;
            }
            deferred = {};
            renderWait(wait, row, taskLabel, links, reading);
        } else if (reading.summary || reading.events) {
            pendingWaitReading = reading;
            scheduleWaitReading();
        }
        if (activate && parentVisible)
            window->showTraceDetailsTab(this);
    }

    bool inspectAdjacentWaitPhase(const Wait &wait, ssize_t row)
    {
        if (!showingWait || entryRow != wait.out || returnRow != wait.in)
            return false;
        showWaitPhase(wait, row);
        return true;
    }

    void watchInlineFrames(std::function<void()> changed)
    {
        inlineFramesChanged = std::move(changed);
    }

    void watchInlineSelection(std::function<void()> changed)
    {
        inlineSelectionChanged = std::move(changed);
    }

    int selectedInlineFrame(ssize_t row) const
    {
        if (activeSourceExcerpt.inlineFrame < 0 || displayedSourceRevision != revision ||
            row != entryRow || row != resolvedInlineFrames.first || inlineSourceFrames != resolvedInlineFrames.second)
            return -1;
        return activeSourceExcerpt.inlineFrame;
    }

    void onRevealInlineTracks(std::function<void()> reveal)
    {
        connect(source.locationBar->jumpInlineTracks, &QAction::triggered, this, std::move(reveal));
    }

    std::pair<ssize_t, QJsonArray> inlineFrames() const { return resolvedInlineFrames; }
    const QList<QPair<ssize_t, QJsonArray>> &knownInlineSites() const { return knownInlineFrames; }

    quint64 inlineDiscoveryVersion()
    {
        syncMetadataConfig();
        return inlineConfigVersion;
    }

    bool canDiscoverInlineSites() const { return !havePresets || supportsInlineSites; }

    QJsonArray discoveredInlineSite(const QString &site) const
    {
        const auto *chain = inlineSiteCache.object(site);
        return chain ? *chain : QJsonArray{};
    }

    void setInlineDiscoverySites(QStringList sites)
    {
        if (sites == inlineDiscoverySites)
            return;
        inlineDiscoverySites = std::move(sites);
        inlineDiscoveryOffset = 0;
        ++inlineViewRevision;
        if (!inlineDiscoverySites.isEmpty() && (!havePresets || supportsInlineSites))
            ensureWorker();
    }

    void setInlineFramesRequested(bool checked)
    {
        inlineFramesRequested = checked;
        if (!checked)
            return;
        if (!havePresets && (entryRow >= 0 || std::holds_alternative<DeferredCall>(deferred)))
            ensureWorker();
        else if (havePresets && !supportsInlineSites && !renderDeferredCall())
            requestSource();
    }

    void inspectInlineFrame(ssize_t row, int index, const QJsonValue &frame)
    {
        const auto generation = metadataGeneration;
        syncMetadataConfig();
        if (generation != metadataGeneration) {
            refresh();
            return;
        }
        if (showingWait || row != entryRow || index < 0)
            return;
        inlineSourceTarget = InlineSourceTarget{index, frame.toObject()};
        restoreReadingPage(source.page->objectName(), false);
        window->showTraceDetailsTab(this);
        showPendingSource();
        revealInlineSourceTarget();
        requestSource();
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        if (!renderDeferredCall()) {
            const auto selection = std::exchange(deferred, {});
            if (const auto *wait = std::get_if<DeferredWait>(&selection))
                renderWait(wait->wait, wait->row, wait->taskLabel, wait->links, wait->reading);
            else
                refreshMetadataIfChanged();
        }
        showStackPage();
        renderCalleePage();
    }

private:
    struct DeferredCall { const Scan *scan; ssize_t row; DetailsReading reading; };
    struct DeferredWait { Wait wait; ssize_t row; QString taskLabel; WaitCallLinks links; WaitReading reading; };
    struct InlineSourceTarget { int index; QJsonObject frame; };

    bool renderDeferredCall()
    {
        if (!std::holds_alternative<DeferredCall>(deferred))
            return false;
        const auto call = std::get<DeferredCall>(std::exchange(deferred, {}));
        renderCall(*call.scan, call.row, !stackTrail.empty(), call.reading);
        return true;
    }

    struct ArgumentContent {
        QJsonArray names;
        QString prototype, notice;
        int count;

        bool operator==(const ArgumentContent &other) const
        {
            return count == other.count && names == other.names && prototype == other.prototype && notice == other.notice;
        }
    };
    struct CallContextDetails {
        QString parentName;
        ssize_t parentRow;
        int entryCpu, returnCpu;
        int64_t entryTime;
        std::optional<int64_t> returnTime;
        std::optional<unsigned long long> tracerDuration;
        SchedulingSample atEntry, atReturn;
        QString printedReturnSite;
    };
    struct StackPosition {
        std::vector<int> olderStarts;
        size_t page = 0;
    };
    struct CallNavigation {
        CallTrailEntry origin;
        StackPosition stackPosition;
        std::vector<size_t> calleeOffsets;
        bool replayPages = false;
    };
    struct StackPages {
        const Scan *scan;
        int selected;
        StackPosition position;
        std::optional<PageReading> reading;
        bool dirty = true;
    };
    struct DirectCalls {
        const Scan *scan;
        size_t parent;
        std::vector<size_t> offsets;
        std::optional<size_t> next;
        std::optional<PageReading> reading;
        bool dirty = true;
    };
    static constexpr size_t calleePageSize = 32;
    struct CalleePageBuild {
        size_t position;
        size_t count = 0;
        std::array<size_t, calleePageSize> children{};
    };

    void resetCalleeBuild()
    {
        calleeTimer.stop();
        calleeBuild.reset();
    }

    void resetSelection()
    {
        ++revision;
        pending.reset();
        argumentContent.reset();
        pendingContext.reset();
        clearWakeRequests();
        pendingSource.reset();
        pendingSourceReading.reset();
        inlineSourceTarget.reset();
        pendingWaitReading = {};
        publishInlineFrames(-1, {});
        entryRow = returnRow = -1;
        resetStackPages();
        resetCalleeBuild();
        directCalls.reset();
        calleeNavigation->hide();
        clearStackTrail();
    }

    void renderCall(const Scan &scan, ssize_t row, bool fromStack, const DetailsReading &reading)
    {
        const auto *call = callAt(scan, row);
        if (!call || call->exit < 0) {
            clear();
            return;
        }
        if (!fromStack)
            clearStackTrail();
        if (!showingWait && entryRow == row && directCalls && directCalls->scan == &scan) {
            if (followedWakeRequest != reading.wakeRequests.followed) {
                setWakeRequestReading(reading.wakeRequests);
                if (!callContextHtml.isEmpty())
                    renderWakeRequestPage();
            }
            refreshMetadataIfChanged();
            return;
        }
        argumentContent.reset();
        pendingSourceReading = reading.source;
        inlineSourceTarget.reset();
        pendingWaitReading = {};
        extraArgumentsExpanded = false;
        setWaitMode(false);
        auto **rows = window->traceDataStore()->rows();
        const auto *entry = rows[row];
        const auto *returned = rows[call->exit];
        const auto stream = scan.streams.value(entry->stream_id);
        arguments.clear();
        printedArguments.clear();
        callSite.clear();
        QString retaddr, retval, printedReturnSite;
        SchedulingSample atEntry, atReturn;
#ifdef KS_FTRACE_TEXT_FORMAT
        if (stream.text) {
            const auto printed = [](kshark_text_span span) {
                return span.size ? QString::fromLocal8Bit(span.data, int(span.size)) : QString();
            };
            kshark_text_call sample{};
            if (kshark_text_read_call(stream.stream, entry, &sample))
                atEntry = schedulingSample(sample);
            if (returned != entry && kshark_text_read_call(stream.stream, returned, &sample))
                atReturn = schedulingSample(sample);
            kshark_text_call_details details{};
            if (kshark_text_read_call_details(stream.stream, entry, &details)) {
                printedArguments = printed(details.arguments);
                printedReturnSite = printed(details.return_site);
                callSite = recordedTextCallSite(printedReturnSite);
            }
            if (kshark_text_read_call_details(stream.stream, returned, &details))
                retval = printed(details.return_value);
        }
#endif
        if (stream.stream && stream.tep) {
            InputLock lock(stream.stream->input_mutex);
            auto read = [&](const kshark_entry *traceRow, auto decode) {
                auto *input = kshark_get_tep_input(stream.stream);
                const std::unique_ptr<tep_record, decltype(&tracecmd_free_record)> record(
                    input ? tracecmd_read_at(input, traceRow->offset, nullptr) : nullptr, &tracecmd_free_record);
                auto *event = tep_find_event(stream.tep, traceRow->event_id);
                if (record && event && tep_data_type(stream.tep, record.get()) == traceRow->event_id)
                    decode(event, record.get());
            };
            read(entry, [&](tep_event *event, tep_record *record) {
                atEntry = schedulingSample(event, record);
                arguments = argumentWords(stream.tep, event, record);
                unsigned long long address, base;
                unsigned long size;
                const char *symbol = nullptr;
                if (!field(event, record, "retaddr", address))
                    return;
                retaddr = hexValue(address);
                if (tep_find_function_info(stream.tep, address, &symbol, &base, &size) && symbol && address >= base)
                    retaddr = QStringLiteral("%1+%2 (%3)").arg(QString::fromLocal8Bit(symbol), hexValue(address - base), retaddr);
                callSite = recordedCallSite(stream.tep, address);
            });
            read(returned, [&](tep_event *event, tep_record *record) {
                atReturn = schedulingSample(event, record);
                unsigned long long value;
                if (field(event, record, "retval", value))
                    retval = hexValue(value);
            });
        }
        const std::unique_ptr<char, decltype(&std::free)> task(kshark_get_task(entry), &std::free);
        name = functionName(stream, call->address);
        const auto taskLabel = QStringLiteral("%1 · PID %2 · Stream %3")
            .arg(task ? QString::fromLocal8Bit(task.get()) : QStringLiteral("Unknown"))
            .arg(entry->pid).arg(entry->stream_id);
        const auto contextColor = sliceColor(sliceNameHash(name), call->context, entry->cpu, ByContext);
        const auto elapsed = duration(double(callEndTime(*call, rows) - entry->ts));
        title->setHeading(name, true);
        showBadge(contextName(call->context, call->contextInferred), contextColor,
                  call->contextInferred ? QStringLiteral("Inferred from the text's call stack, IRQ markers, or function names")
                                        : QStringLiteral("Execution context"));
        elapsedMetric->setText(elapsed);
        elapsedMetric->setToolTip({});
        setTaskMetric(taskLabel, QStringLiteral("%1 · S%2").arg(entry->pid).arg(entry->stream_id));
        cpuMetric->setText(entry->cpu == returned->cpu ? QString::number(entry->cpu)
            : QStringLiteral("%1 → %2").arg(entry->cpu).arg(returned->cpu));
        depthMetric->setText(QString::number(call->depth));
        emptyHint->hide();
        summary->show();
        recordedReturnAddress = printedReturnSite == QStringLiteral("0") ? QString()
            : printedReturnSite.isEmpty() ? retaddr : printedReturnSite;
        auto valueFont = retval.isEmpty() ? returnValue->parentWidget()->font()
            : QFontDatabase::systemFont(QFontDatabase::FixedFont);
        valueFont.setItalic(retval.isEmpty());
        valueFont.setBold(!retval.isEmpty());
        returnValue->setFont(valueFont);
        returnValue->setText(retval.isEmpty() ? QStringLiteral("Not recorded") : retval);
        entryRow = row;
        ++wakeMenuGeneration;
        selectedWakeRequests = wakeRequests(row, -1);
        wakeRequestsButton->setVisible(!selectedWakeRequests.rows.empty() || selectedWakeRequests.nextAfter >= 0);
        setWakeRequestReading(reading.wakeRequests);
        const bool leaf = call->entry == call->exit;
        entryAction->setText(leaf ? QStringLiteral("Recorded leaf event") : QStringLiteral("Entry event"));
        returnAction->setVisible(!leaf);
        returnRow = leaf ? -1 : call->exit;
#ifdef KS_HAS_TRACE_SLICE_EVENTS
        eventInterval = {entry->ts, callEndTime(*call, rows)};
#endif
        const auto *parent = call->parent >= 0 ? &scan.calls[call->parent] : nullptr;
        const auto parentRow = parent && parent->exit >= 0 && rows[parent->exit]->ts >= rows[parent->entry]->ts
            ? parent->entry : -1;
        pendingContext = CallContextDetails{parent ? functionName(stream, parent->address) : QString(), parentRow,
            entry->cpu, returned->cpu, entry->ts, leaf ? std::nullopt : std::optional(returned->ts),
            call->hasDuration ? std::optional(call->duration) : std::nullopt, atEntry, atReturn, printedReturnSite};
        showPendingContext();
        resetStackPages();
        const int callIndex = call - scan.calls.data();
        stackPages = StackPages{&scan, callIndex, {}, reading.stack};
        showStackPage();
        const size_t parentIndex = call - scan.calls.data();
        resetCalleeBuild();
        directCalls = DirectCalls{&scan, parentIndex, {parentIndex + 1}, {}, reading.callees};
        renderCalleePage();
        locateButton->show();
        eventButton->show();
        callTreeButton->show();
        analyzeButton->setMenu(functionActions);
        analyzeButton->setPopupMode(QToolButton::MenuButtonPopup);
        analyzeButton->show();
        adaptSummaryLayout();
#ifdef KS_HAS_CAPPED_TRACE_DETAILS
        window->setTraceDetailsFillSpace(this, 50);
#endif
        refresh();
    }

    void showPendingContext()
    {
        if (!pendingContext || !context->isVisible())
            return;
        const auto details = std::exchange(pendingContext, std::nullopt);
        auto contextHtml = detailRow(QStringLiteral("Recorded parent"), details->parentName, true, 40, false, details->parentRow);
        if (details->entryCpu != details->returnCpu)
            contextHtml += detailRow(QStringLiteral("Entry / return CPU"),
                                     QStringLiteral("CPU %1 → %2").arg(details->entryCpu).arg(details->returnCpu));
        if (details->printedReturnSite.isEmpty())
            contextHtml += detailRow(QStringLiteral("Return address"), recordedReturnAddress, true);
        else
            contextHtml += detailRow(QStringLiteral("Printed return site"), details->printedReturnSite, true);
        auto timingHtml = details->returnTime ?
            detailRow(QStringLiteral("Elapsed (event timestamps)"), duration(double(*details->returnTime - details->entryTime))) : QString();
        timingHtml +=
            detailRow(QStringLiteral("Recorded duration (tracer)"),
                      details->tracerDuration ? duration(double(*details->tracerDuration)) : QString()) +
            detailRow(details->returnTime ? QStringLiteral("Entry time") : QStringLiteral("Recorded event time"),
                      traceTimestamp(details->entryTime));
        if (details->returnTime)
            timingHtml += detailRow(QStringLiteral("Return time"), traceTimestamp(*details->returnTime));
        callContextHtml = section(QStringLiteral("Call context"), contextHtml) +
            schedulingDetails(details->atEntry, details->atReturn) + section(QStringLiteral("Timing"), timingHtml);
        renderWakeRequestPage();
    }

    WakeRequestReading wakeRequestReading() const
    {
        return {wakeRequestPageStarts, pendingContextScroll.value_or(context->verticalScrollBar()->value()),
                followedWakeRequest, followedWakeOriginTabs};
    }

    void restoreFollowedWakeTabs()
    {
        const auto origin = std::exchange(followedWakeOriginTabs, std::nullopt);
        if (!origin || lastFunctionPage != context)
            return;
        DetailsReading reading;
        reading.page = origin->page;
        reading.overviewPage = origin->overviewPage;
        restoreReadingTabs(reading, false);
    }

    void setWakeRequestReading(WakeRequestReading reading)
    {
        if (followedWakeRequest != reading.followed)
            restoreFollowedWakeTabs();
        wakeRequestPageStarts = std::move(reading.pageStarts);
        laterWakeRequests.reset();
        if (!wakeRequestPageStarts.empty())
            laterWakeRequests = wakeRequests(entryRow, wakeRequestPageStarts.back());
        pendingContextScroll = reading.scroll;
        followedWakeRequest = reading.followed;
        followedWakeOriginTabs = std::move(reading.originTabs);
    }

    const WakeRequestLinks &wakeRequestPage() const
    {
        return laterWakeRequests ? *laterWakeRequests : selectedWakeRequests;
    }

    void changeWakeRequestPage(bool next)
    {
        if (entryRow < 0 || callContextHtml.isEmpty())
            return;
        auto reading = wakeRequestReading();
        if (next && wakeRequestPage().nextAfter >= 0)
            reading.pageStarts.push_back(wakeRequestPage().nextAfter);
        else if (!next && !reading.pageStarts.empty())
            reading.pageStarts.pop_back();
        else
            return;
        reading.scroll = 0;
        setWakeRequestReading(std::move(reading));
        renderWakeRequestPage();
    }

    void renderWakeRequestPage()
    {
        const auto &page = wakeRequestPage();
        const bool paged = !wakeRequestPageStarts.empty() || page.nextAfter >= 0;
        QString wakeHtml;
        auto **rows = window->traceDataStore()->rows();
        QString followedHtml;
        if (followedWakeRequest) {
            const auto [row, target] = *followedWakeRequest;
            const auto link = detailLink(QStringLiteral("Open in Events"), row, "trace-event");
            const auto content = QStringLiteral("PID %1&nbsp; · ").arg(target) + link;
            followedHtml = section(QStringLiteral("Followed wake request"), detailHtmlRow(traceTimestamp(rows[row]->ts), content, 40, false));
        }
        for (const auto &[row, target] : page.rows) {
            const auto waitLink = detailLink(QStringLiteral("Inspect wait · PID %1").arg(target), row, "trace-wake-wait");
            const auto eventLink = detailLink(QStringLiteral("Open in Events"), row, "trace-event");
            wakeHtml += detailHtmlRow(traceTimestamp(rows[row]->ts), waitLink + QStringLiteral("&nbsp; · ") + eventLink, 40, false);
        }
        if (paged) {
            QString controls;
            const auto linkColor = context->palette().color(QPalette::Link).name();
            if (!wakeRequestPageStarts.empty())
                controls += QStringLiteral("<a style='color:%1' href='trace-wake-page:0'>Previous requests</a>&nbsp; ").arg(linkColor);
            if (page.nextAfter >= 0)
                controls += QStringLiteral("<a style='color:%1' href='trace-wake-page:1'>Next requests</a>").arg(linkColor);
            wakeHtml.prepend(QStringLiteral("<tr><td>Page %1</td><td>%2</td></tr>").arg(wakeRequestPageStarts.size() + 1).arg(controls));
            if (page.rows.empty())
                wakeHtml += detailRow(QStringLiteral("Wake requests"), QStringLiteral("No task-attributed requests on this page."));
        }
        context->setHtml(followedHtml + (wakeHtml.isEmpty() ? QString() : section(QStringLiteral("Wake requests"), wakeHtml)) + callContextHtml);
        if (pendingContextScroll)
            context->verticalScrollBar()->setValue(*std::exchange(pendingContextScroll, std::nullopt));
    }

    void renderWait(const Wait &wait, ssize_t row, const QString &taskLabel, const WaitCallLinks &links,
                    const WaitReading &reading)
    {
        ++revision;
        pending.reset();
        argumentContent.reset();
        pendingContext.reset();
        clearWakeRequests();
        pendingSource.reset();
        pendingSourceReading.reset();
        pendingWaitReading = {};
        publishInlineFrames(-1, {});
        clearStackTrail();
        resetStackPages();
        resetCalleeBuild();
        directCalls.reset();
        setWaitMode(true);
        auto **rows = window->traceDataStore()->rows();
        const auto *out = rows[wait.out], *in = rows[wait.in];
        const auto *wake = wait.wake >= 0 ? rows[wait.wake] : nullptr;
        const auto clock = recordedTextClock(out->stream_id);
        const auto unverified = [&](const kshark_entry *first, const kshark_entry *last) {
            return !clock.crossCpuWarning.isEmpty() && first->cpu != last->cpu;
        };
        const auto displayTime = [&](const kshark_entry *first, const kshark_entry *last) {
            return unverified(first, last) ? QStringLiteral("Unverified") : duration(double(last->ts - first->ts));
        };
        const auto timingNote = [&](const kshark_entry *first, const kshark_entry *last) {
            return unverified(first, last) ? clock.crossCpuWarning + QStringLiteral(" Difference in printed timestamps: %1.")
                .arg(duration(double(last->ts - first->ts))) : QString();
        };
        const bool blocked = wait.state == Blocked;
        const auto state = waitStateName(wait.state);
        const QColor beforeColor(blocked ? "#9aa3ad" : "#f2c14e"), afterColor("#a6ccad");
        title->setHeading(QStringLiteral("Off-CPU"));
        title->setToolTip(QStringLiteral("Off-CPU interval"));
        elapsedMetric->setText(displayTime(out, in));
        elapsedMetric->setToolTip(timingNote(out, in));
        setTaskMetric(taskLabel);
        cpuMetric->setText(out->cpu == in->cpu ? QString::number(out->cpu)
            : QStringLiteral("%1 → %2").arg(out->cpu).arg(in->cpu));
        emptyHint->hide();
        summary->show();
        adaptSummaryLayout();
        entryRow = wait.out;
        returnRow = wait.in;
        locateButton->show();
        eventButton->show();
        blockedLocation = blocked && wait.reason >= 0 ? wait.where : QString();
        analyzeButton->setMenu(blockedLocation.isEmpty() ? nullptr : waitActions);
        analyzeButton->setPopupMode(blockedLocation.isEmpty() ? QToolButton::DelayedPopup : QToolButton::MenuButtonPopup);
        analyzeButton->show();

        auto facts = detailRow(QStringLiteral("State at switch-out"), state);
        if (unverified(out, in) || (wake && (unverified(out, wake) || unverified(wake, in))) ||
            (wait.waking >= 0 && unverified(rows[wait.waking], wake ? wake : in)))
            facts += detailRow(QStringLiteral("Trace clock"), clock.crossCpuWarning);
        if (!clock.crossCpuWarning.isEmpty()) {
            bool unverifiedResumeClock = false;
            resumeCpuPhase(wait, false, rows, &unverifiedResumeClock);
            resumeCpuPhase(wait, true, rows, &unverifiedResumeClock);
            if (unverifiedResumeClock)
                facts += detailRow(QStringLiteral("Resume CPU analysis"),
                                   QStringLiteral("Unavailable for phases whose timestamps cannot be compared with the resume CPU's clock."));
        }
        if (blocked) {
            facts += detailRow(QStringLiteral("Blocked at"), wait.where, true) +
                detailRow(QStringLiteral("I/O wait"), wait.ioWait < 0 ? QStringLiteral("Unknown")
                    : wait.ioWait ? QStringLiteral("Yes") : QStringLiteral("No"));
        }
        if (links.switchOut >= 0)
            facts += detailRow(QStringLiteral("Call at switch-out"), links.switchOutName, true, 40, false, links.switchOut);
        if (wait.waking >= 0) {
            const auto origin = wait.wakingPid >= 0 ? QStringLiteral("PID %1 · CPU %2").arg(wait.wakingPid).arg(rows[wait.waking]->cpu)
                : QStringLiteral("CPU %1 · no task attributed").arg(rows[wait.waking]->cpu);
            facts += detailHtmlRow(QStringLiteral("Wake request from"), origin.toHtmlEscaped() + QStringLiteral("<br>") +
                detailLink(QStringLiteral("Open in Events"), wait.waking, "trace-event"), 40, false);
        }
        if (links.wakeRequest >= 0)
            facts += detailRow(QStringLiteral("Call at wake request"), QStringLiteral("Find enclosing call"),
                               false, 40, false, links.wakeRequest, "trace-wake-call");
        if (wake) {
            const auto before = displayTime(out, wake);
            const auto after = displayTime(wake, in);
            const auto beforeLabel = QStringLiteral("Switch-out → wake-up");
            const auto afterLabel = QStringLiteral("Wake-up → switch-in");
            const auto setupPhase = [](QPushButton *button, const QString &label, const QString &edge,
                                       const QString &length, const QString &note) {
                button->setText(QStringLiteral("%1 · %2").arg(label, length));
                auto tooltip = QStringLiteral("Inspect %1 (%2)").arg(edge, length);
                if (!note.isEmpty())
                    tooltip += QLatin1Char('\n') + note;
                button->setToolTip(tooltip);
                button->setAccessibleName(QStringLiteral("%1: %2").arg(edge, length));
            };
            setupPhase(beforeWake, state, beforeLabel, before, timingNote(out, wake));
            setupPhase(afterWake, QStringLiteral("Woken"), afterLabel, after, timingNote(wake, in));
            waitPhases->setVisible(!unverified(out, wake) && !unverified(wake, in));
            phaseControls->show();
            const auto elapsed = in->ts - out->ts;
            waitPhases->setPhases(elapsed ? double(wake->ts - out->ts) / double(elapsed) : 0, beforeColor, afterColor,
                                  QStringLiteral("%1: %2\n%3: %4").arg(beforeLabel, before, afterLabel, after));
        } else {
            phaseControls->hide();
            if (blocked)
                facts += detailRow(QStringLiteral("Wake-up"), QStringLiteral("Not recorded; the wait cannot be split into phases"));
        }
        const auto events = columnHeadings(waitEvents, {{"Event", 40}, {"Timestamp", 45}, {"CPU", 15}}) +
            waitEvent(QStringLiteral("Switch out"), wait.out, rows) +
            waitEvent(QStringLiteral("Blocked reason"), wait.reason, rows) +
            (wait.waking >= 0 ? waitEvent(QStringLiteral("Wake request"), wait.waking, rows) : QString()) +
            waitEvent(QStringLiteral("Wake-up"), wait.wake, rows) +
            waitEvent(QStringLiteral("Switch in"), wait.in, rows);
        waitText->setHtml(detailTable(facts));
        waitEvents->setHtml(detailTable(events, 1));
        waitText->moveCursor(QTextCursor::Start);
        waitEvents->moveCursor(QTextCursor::Start);
        showWaitPhase(wait, row);
#ifdef KS_HAS_CAPPED_TRACE_DETAILS
        window->setTraceDetailsFillSpace(this, 50);
#endif
        pendingWaitReading = reading;
        scheduleWaitReading();
    }

    void scheduleWaitReading()
    {
        if (!(pendingWaitReading.summary && waitText->isVisible()) &&
            !(pendingWaitReading.events && waitEvents->isVisible()))
            return;
        QTimer::singleShot(0, this, [this, current = revision] {
            if (current != revision || !showingWait)
                return;
            const auto restore = [](QTextBrowser *pane, std::optional<int> &position) {
                if (position && pane->isVisible())
                    pane->verticalScrollBar()->setValue(*std::exchange(position, std::nullopt));
            };
            restore(waitText, pendingWaitReading.summary);
            restore(waitEvents, pendingWaitReading.events);
        });
    }

    void showWaitPhase(const Wait &wait, ssize_t row)
    {
        showingWokenPhase = isWokenPhase(wait, row);
        const QColor color(showingWokenPhase ? "#a6ccad" : wait.state == Blocked ? "#9aa3ad" : "#f2c14e");
        showBadge(showingWokenPhase ? wokenBadge() : waitStateName(wait.state), color,
                  QStringLiteral("Selected phase"));
        if (wait.wake >= 0)
            (showingWokenPhase ? afterWake : beforeWake)->setChecked(true);
        auto **rows = window->traceDataStore()->rows();
#ifdef KS_HAS_TRACE_SLICE_EVENTS
        eventInterval = waitPhaseInterval(wait, showingWokenPhase, rows);
#endif
        const auto resume = resumeCpuPhase(wait, showingWokenPhase, rows);
        hasResumeCpuPhase = resume.has_value() || resumeCpuPhase(wait, !showingWokenPhase, rows).has_value();
        if (resume)
            resumeCpuButton->setToolTip(QStringLiteral("See what ran on CPU %1 during this phase. "
                                                      "This is the CPU at switch-in, not necessarily where the task queued.").arg(resume->cpu));
        resumeCpuButton->setVisible(resume.has_value());
        adaptHeaderLayout();

        const auto href = QStringLiteral("trace-event:%1").arg(row);
        for (auto block = waitEvents->document()->begin(); block.isValid(); block = block.next()) {
            for (auto item = block.begin(); !item.atEnd(); ++item) {
                const auto fragment = item.fragment();
                if (fragment.charFormat().anchorHref() != href)
                    continue;
                QTextEdit::ExtraSelection highlight;
                highlight.cursor = QTextCursor(block);
                highlight.cursor.setPosition(fragment.position());
                highlight.cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
                highlight.format.setBackground(waitEvents->palette().color(QPalette::Highlight));
                highlight.format.setForeground(waitEvents->palette().color(QPalette::HighlightedText));
                waitEvents->setExtraSelections({highlight});
                waitEvents->setAccessibleDescription(QStringLiteral("Inspected event: %1").arg(fragment.text()));
                return;
            }
        }
        waitEvents->setExtraSelections({});
        waitEvents->setAccessibleDescription({});
    }

    static QString wokenBadge() { return QStringLiteral("Woken · runnable"); }
    static constexpr auto sourceTab = "Source";
    static constexpr auto waitEventsTab = "Related events";
    static constexpr int tabPadding = 12, tabMargin = 2;
    static constexpr std::array<std::pair<const char *, const char *>, 4> overviewTabLabels{{
        {"Arguments", "Args"}, {"Context && Timing", "Context"}, {"Call Stack", "Stack"}, {"Call Graph", "Graph"}
    }};

    void resetStackPages()
    {
        stackPages.reset();
        stackNavigation->hide();
        if (!stack->document()->isEmpty())
            stack->clear();
    }

    static constexpr size_t stackPageSize = 64;

    static size_t stackFrameCount(const StackPages &view)
    {
        const auto &selected = view.scan->calls[view.selected];
        return size_t(selected.depth - selected.recordedRootDepth) + 1;
    }

    static void seekStackPage(StackPages &view, size_t target)
    {
        auto &position = view.position;
        const auto &calls = view.scan->calls;
        int ancestor = position.olderStarts.empty() ? view.selected : position.olderStarts.back();
        while (position.olderStarts.size() < target) {
            for (size_t frame = 0; frame < stackPageSize && ancestor >= 0; ++frame)
                ancestor = calls[ancestor].parent;
            if (ancestor < 0)
                break;
            position.olderStarts.push_back(ancestor);
        }
        position.page = std::min(target, position.olderStarts.size());
    }

    void showStackPage()
    {
        if (!stackPages || !stackPages->dirty || overviewTabs->currentWidget() != stackPage || !stack->isVisible())
            return;
        auto &view = *stackPages;
        const auto &scan = *view.scan;
        auto &position = view.position;
        const auto &selected = scan.calls[view.selected];
        const size_t total = stackFrameCount(view);
        const auto reading = std::exchange(view.reading, {});
        if (reading)
            seekStackPage(view, std::min(reading->page, (total - 1) / stackPageSize));
        std::array<int, stackPageSize> frames;
        int ancestor = position.page ? position.olderStarts[position.page - 1] : view.selected;
        size_t count = 0;
        for (; ancestor >= 0 && count < frames.size(); ancestor = scan.calls[ancestor].parent)
            frames[count++] = ancestor;
        if (ancestor >= 0 && position.page == position.olderStarts.size())
            position.olderStarts.push_back(ancestor);

        const auto begin = position.page * stackPageSize;
        auto **rows = window->traceDataStore()->rows();
        const auto source = scan.streams.value(rows[selected.entry]->stream_id);
        QString stackRows;
        for (size_t offset = count; offset > 0;) {
            const auto &frame = scan.calls[frames[--offset]];
            const bool current = frame.entry == selected.entry;
            const auto label = current ? QStringLiteral("▸ %1").arg(frame.depth) : QString::number(frame.depth);
            const auto link = !current && frame.exit >= 0 && rows[frame.exit]->ts >= rows[frame.entry]->ts ? frame.entry : -1;
            stackRows += detailRow(label, functionName(source, frame.address), true, 15, current, link);
        }
        const auto title = selected.recordedRootDepth > 0 ? QStringLiteral("Recorded call stack · earlier frames unavailable")
                                                        : QStringLiteral("Recorded call stack · outermost to selected");
        view.dirty = false;
        stackRange->setText(QStringLiteral("Frames %1–%2 of %3").arg(total - begin - count + 1)
            .arg(total - begin).arg(total));
        olderStack->setEnabled(ancestor >= 0);
        newerStack->setEnabled(begin > 0);
        outermostStack->setEnabled(olderStack->isEnabled());
        selectedStack->setEnabled(newerStack->isEnabled());
        stackNavigation->setVisible(total > stackPageSize);
        adaptStackNavigation();
        stack->setHtml(detailTable(sectionTitle(title) + stackRows));
        auto *scroll = stack->verticalScrollBar();
        if (reading) {
            scroll->setValue(reading->scroll);
        } else {
            stack->moveCursor(QTextCursor::End);
            scroll->setValue(scroll->maximum());
        }
    }

    void changeStackPage(bool older)
    {
        if (!stackPages)
            return;
        const auto &position = stackPages->position;
        if (older && position.page < position.olderStarts.size())
            goToStackPage(position.page + 1);
        else if (!older && position.page > 0)
            goToStackPage(position.page - 1);
    }

    void goToStackPage(size_t page)
    {
        if (!stackPages || page == stackPages->position.page)
            return;
        auto *focused = QApplication::focusWidget();
        seekStackPage(*stackPages, page);
        stackPages->dirty = true;
        showStackPage();
        if ((focused == olderStack && !olderStack->isEnabled()) || (focused == newerStack && !newerStack->isEnabled()))
            stack->setFocus(Qt::OtherFocusReason);
    }

    void rememberDetailsPage(QTabWidget *tabs, QWidget *page)
    {
        if (!page || adaptingLayout)
            return;
        if (tabs == waitSummaryTabs || tabs == waitEventTabs) {
            preferWaitEvents = page == waitEvents;
            return;
        }
        if (page != context)
            followedWakeOriginTabs.reset();
        lastFunctionPage = page;
        if (page != source.page)
            wideOverviewTab = overviewTabs->indexOf(page);
        if (page == stackPage)
            showStackPage();
        if (page == calleesPage)
            renderCalleePage();
    }

    void renderCalleePage()
    {
        if (!directCalls || !directCalls->dirty || calleeTimer.isActive() ||
            overviewTabs->currentWidget() != calleesPage || !callees->isVisible())
            return;
        constexpr size_t scanBudget = 4096;
        auto &page = *directCalls;
        const auto &calls = page.scan->calls;
        const auto &parent = calls[page.parent];
        auto **rows = window->traceDataStore()->rows();
        const bool continuing = calleeBuild.has_value();
        if (!continuing)
            calleeBuild = CalleePageBuild{page.offsets.back()};
        auto &build = *calleeBuild;
        auto position = calls.cbegin() + build.position;
        const auto last = std::lower_bound(position, calls.cend(), parent.exit,
            [](const Call &candidate, ssize_t end) { return candidate.entry < end; });
        const auto limit = size_t(last - calls.cbegin());
        page.next.reset();
        size_t examined = 0;
        while (position != last && examined++ < scanBudget) {
            const auto childIndex = size_t(position - calls.cbegin());
            const auto block = childIndex / callRangeBlock;
            if (page.scan->blocks[block].lastReturn < 0) {
                position = calls.cbegin() + std::min(limit, (block + 1) * callRangeBlock);
                continue;
            }
            const auto &child = *position;
            const bool paired = child.exit >= child.entry && child.exit < parent.exit;
            if (child.parent == static_cast<int>(page.parent) && paired && rows[child.exit]->ts >= rows[child.entry]->ts) {
                if (build.count == calleePageSize) {
                    if (!page.reading || page.reading->page < page.offsets.size()) {
                        page.next = childIndex;
                        break;
                    }
                    page.offsets.push_back(childIndex);
                    build.count = 0;
                }
                build.children[build.count++] = childIndex;
            }
            ++position;
            if (paired && position != last && position->entry < child.exit)
                position = std::lower_bound(position, last, child.exit,
                    [](const Call &candidate, ssize_t end) { return candidate.entry < end; });
        }
        if (position != last && !page.next) {
            build.position = size_t(position - calls.cbegin());
            if (!continuing) {
                showMessage(callees, QStringLiteral("Direct calls"), page.reading && page.reading->page > 0
                    ? QStringLiteral("Restoring page %1…").arg(page.reading->page + 1)
                    : QStringLiteral("Looking for complete direct calls…"));
                previousCallees->setEnabled(!page.reading && page.offsets.size() > 1);
                nextCallees->setEnabled(false);
                calleeNavigation->setVisible(previousCallees->isEnabled());
                calleePageLabel->setText(QStringLiteral("Page %1").arg(page.offsets.size()));
            }
            calleeTimer.start(1);
            return;
        }
        page.dirty = false;
        renderCallGraph(page, build);
        calleeBuild.reset();
        calleePageLabel->setText(QStringLiteral("Page %1").arg(page.offsets.size()));
        previousCallees->setEnabled(page.offsets.size() > 1);
        nextCallees->setEnabled(page.next.has_value());
        calleeNavigation->setVisible(previousCallees->isEnabled() || nextCallees->isEnabled());
        if (const auto reading = std::exchange(page.reading, {}))
            callees->verticalScrollBar()->setValue(reading->scroll);
    }

    void renderCallGraph(const DirectCalls &page, const CalleePageBuild &build)
    {
        const auto &calls = page.scan->calls;
        const auto &selected = calls[page.parent];
        auto **rows = window->traceDataStore()->rows();
        const auto source = page.scan->streams.value(rows[selected.entry]->stream_id);
        const auto palette = callees->palette();
        const auto card = palette.color(QPalette::AlternateBase).name();
        const auto rail = palette.color(QPalette::Mid).name();
        const auto link = palette.color(QPalette::Link).name();
        const auto node = [&](const Call &call, bool interactive) {
            const auto name = QStringLiteral("<tt>%1</tt>").arg(functionName(source, call.address).toHtmlEscaped());
            return interactive ? QStringLiteral("<a style='color:%1' href='trace-call:%2'>%3</a>")
                .arg(link).arg(call.entry).arg(name) : name;
        };
        QString caller = selected.recordedRootDepth > 0 ? QStringLiteral("<i>Caller outside the recorded stack</i>")
                                                        : QStringLiteral("<i>No recorded caller</i>");
        if (selected.parent >= 0) {
            const auto &parent = calls[selected.parent];
            const bool complete = parent.exit >= 0 && rows[parent.exit]->ts >= rows[parent.entry]->ts;
            caller = node(parent, complete);
            if (!complete)
                caller += QStringLiteral(" <small>· incomplete</small>");
        }
        const auto elapsed = [&](const Call &call) { return traceDuration(callEndTime(call, rows) - rows[call.entry]->ts); };
        auto content = QStringLiteral("<tr><td colspan='3' bgcolor='%1'><small>Caller</small> &nbsp;%2</td></tr>"
                                      "<tr><td align='center'><span style='color:%3'>↓</span></td>"
                                      "<td colspan='2' bgcolor='%1'><small>Selected call</small> &nbsp;<b>%4</b></td></tr>")
            .arg(card, caller, rail, node(selected, false));
        if (build.count) {
            content += QStringLiteral("<tr><td align='center'><span style='color:%1'>│</span></td>"
                                      "<td><small>Callees</small></td><td align='right'><small>Elapsed</small></td></tr>").arg(rail);
            for (size_t index = 0; index < build.count; ++index) {
                const auto &child = calls[build.children[index]];
                content += QStringLiteral("<tr><td width='24' align='center'><tt style='color:%1'>%2</tt></td>"
                                          "<td>%3</td><td width='25%' align='right'>%4</td></tr>")
                    .arg(rail, index + 1 == build.count && !page.next ? QStringLiteral("└─") : QStringLiteral("├─"),
                         node(child, true), elapsed(child));
            }
        } else {
            content += QStringLiteral("<tr><td colspan='3'><i>No complete direct calls recorded.</i></td></tr>");
        }
        callees->setHtml(detailTable(content));
        callees->moveCursor(QTextCursor::Start);
    }

    void changeCalleePage(bool forward)
    {
        if (!directCalls)
            return;
        auto &page = *directCalls;
        if (forward && page.next)
            page.offsets.push_back(*page.next);
        else if (!forward && page.offsets.size() > 1)
            page.offsets.pop_back();
        else
            return;
        auto *focused = QApplication::focusWidget();
        resetCalleeBuild();
        page.reading.reset();
        page.dirty = true;
        renderCalleePage();
        if ((focused == previousCallees && !previousCallees->isEnabled()) ||
            (focused == nextCallees && !nextCallees->isEnabled()))
            callees->setFocus(Qt::OtherFocusReason);
    }

    void clearStackTrail()
    {
        stackTrail.clear();
        updateBackButton();
    }

    void updateBackButton()
    {
        const auto label = stackTrail.empty() && detourReturn ?
            (*detourReturn ? QStringLiteral("Back to wait") : QStringLiteral("Back to wake call")) : QStringLiteral("Back to previous call");
        stackBack->setAccessibleName(label);
        stackBack->setToolTip(label);
        stackBack->setVisible(detourReturn.has_value() || !stackTrail.empty());
    }

    void followFrame(const QUrl &link, QTextBrowser *pane)
    {
        if (showingWait || entryRow < 0 || link.scheme() != QStringLiteral("trace-call"))
            return;
        bool valid = false;
        const auto target = link.path().toLongLong(&valid);
        if (!valid || target < 0 || target == entryRow || (pane != callees && target > entryRow))
            return;
        if (pane == callees && target < entryRow) {
            if (!directCalls)
                return;
            const auto &calls = directCalls->scan->calls;
            const auto parent = calls[directCalls->parent].parent;
            if (parent < 0 || calls[parent].entry != target)
                return;
        }
        const auto selected = originalSelectedEvent(window);
        const auto event = returnRow >= 0 && selected == returnRow ? returnRow : entryRow;
        CallNavigation previous{{entryRow, event, overviewTabs->currentWidget(), pane, pane->verticalScrollBar()->value(), readingPosition(false)},
                                stackPages ? stackPages->position : StackPosition{},
                                directCalls ? directCalls->offsets : std::vector<size_t>{}};
        if (selectFrame(target, target)) {
            stackTrail.push_back(std::move(previous));
            updateBackButton();
        }
    }

    void returnToPreviousCall()
    {
        const bool returnFocus = stackBack->hasFocus();
        const auto &target = stackTrail.back().origin;
        if (!selectFrame(target.entry, target.event))
            return;
        auto previous = std::move(stackTrail.back());
        stackTrail.pop_back();
        auto &origin = previous.origin;
        if (stackPages && previous.replayPages && origin.reading.stack) {
            stackPages->reading = origin.reading.stack;
            stackPages->dirty = true;
        } else if (stackPages && !previous.stackPosition.olderStarts.empty()) {
            auto &position = stackPages->position;
            if (position.page != previous.stackPosition.page) {
                stackPages->dirty = true;
                position = std::move(previous.stackPosition);
            } else if (position.olderStarts.size() < previous.stackPosition.olderStarts.size()) {
                position.olderStarts = std::move(previous.stackPosition.olderStarts);
            }
        }
        if (directCalls && previous.replayPages && origin.reading.callees) {
            resetCalleeBuild();
            directCalls->reading = origin.reading.callees;
            directCalls->dirty = true;
        } else if (directCalls && !previous.calleeOffsets.empty() && directCalls->offsets != previous.calleeOffsets) {
            resetCalleeBuild();
            directCalls->offsets = std::move(previous.calleeOffsets);
            directCalls->dirty = true;
        }
        if (!previous.replayPages && origin.pane == callees && directCalls && directCalls->dirty)
            directCalls->reading = PageReading{directCalls->offsets.size() - 1, origin.scroll};
        setWakeRequestReading(std::move(origin.reading.wakeRequests));
        if (context->isVisible() && !pendingContext)
            renderWakeRequestPage();
        if (overviewTabs->currentWidget() != origin.page)
            overviewTabs->setCurrentWidget(origin.page);
        else
            rememberDetailsPage(overviewTabs, origin.page);
        updateBackButton();
        if (returnFocus)
            origin.pane->setFocus(Qt::OtherFocusReason);
        origin.pane->verticalScrollBar()->setValue(origin.scroll);
        pendingSourceReading = std::move(origin.reading.source);
        restoreSourceReading();
    }

    void setWaitMode(bool wait)
    {
        showingWait = wait;
        if (wait)
            callTreeButton->hide();
        columns->setVisible(!wait);
        waitPane->setVisible(wait);
        if (!wait) {
            phaseControls->hide();
            hasResumeCpuPhase = false;
            resumeCpuButton->hide();
        }
        adaptHeaderLayout();
        depthMetric->parentWidget()->setVisible(!wait);
        returnValue->parentWidget()->setVisible(!wait);
        entryAction->setText(wait ? QStringLiteral("Switch-out event") : QStringLiteral("Entry event"));
        returnAction->setText(wait ? QStringLiteral("Switch-in event") : QStringLiteral("Return event"));
        returnAction->setVisible(true);
    }

    void showBadge(const QString &label, const QColor &color, const QString &hint)
    {
        contextBadge->setText(label);
        contextBadge->setToolTip(hint);
        contextBadge->setStyleSheet(QStringLiteral("color:#172338; background:%1; border-radius:4px; padding:2px 7px; font-weight:bold;")
            .arg(color.name()));
        contextBadge->show();
    }

    QString waitEvent(const QString &label, ssize_t row, kshark_entry **rows) const
    {
        if (row < 0)
            return QStringLiteral("<tr><td>%1</td><td colspan='2'><i>Not recorded</i></td></tr>").arg(label);
        return QStringLiteral("<tr><td><a style='color:%1' href='trace-event:%2'>%3</a></td>"
                              "<td><tt>%4</tt></td><td>%5</td></tr>")
            .arg(waitEvents->palette().color(QPalette::Link).name())
            .arg(row).arg(label, traceTimestamp(rows[row]->ts)).arg(rows[row]->cpu);
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == stackNavigation && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest ||
                                          event->type() == QEvent::Show))
            adaptStackNavigation();
        if (event->type() == QEvent::FontChange && object == overviewTabs->tabBar())
            adaptOverviewTabLabels(compactLayout);
        if (object == filterBanner && event->type() == QEvent::Resize && !filterHint->text().isEmpty())
            adaptFilterBanner();
        if (object == callees && event->type() == QEvent::Hide)
            calleeTimer.stop();
        if (event->type() == QEvent::Show) {
            if (object == waitText || object == waitEvents)
                scheduleWaitReading();
            if (object == callees)
                renderCalleePage();
            if (argumentContent && object == text)
                showPendingArguments();
            if (pendingContext && object == context)
                showPendingContext();
            if (object == source.page) {
                showPendingSource();
                QTimer::singleShot(0, this, [this] {
                    if (source.code->isVisible())
                        requestSource();
                });
            }
        }
#ifdef KS_HAS_TIMELINE_KEYS
        if (event->type() == QEvent::KeyPress && (qobject_cast<QTextBrowser *>(object) || object == beforeWake || object == afterWake)) {
            auto *timeline = window->graphPtr();
            auto *key = static_cast<QKeyEvent *>(event);
            if (timeline->isVisible() && !timeline->isBusy()) {
                if (key->key() == Qt::Key_F && !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
                    if (!key->isAutoRepeat())
                        fitSelection();
                    key->accept();
                    return true;
                }
                if (timeline->glPtr()->handleTimelineKey(key, true)) {
                    key->accept();
                    return true;
                }
            }
        }
#endif
        if (object == header && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest))
            adaptHeaderLayout();
        return QWidget::eventFilter(object, event);
    }

    bool shortDetailsPane() const { return height() < 16 * fontMetrics().lineSpacing(); }

    void adaptStackNavigation()
    {
        const auto margins = stackNav->contentsMargins();
        const int required = stackRange->sizeHint().width() + olderStack->sizeHint().width() + newerStack->sizeHint().width() +
                             2 * stackNav->spacing() + margins.left() + margins.right();
        const auto direction = required <= stackNavigation->width() ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
        if (stackNav->direction() != direction)
            stackNav->setDirection(direction);
    }

    void adaptFilterBanner()
    {
        const auto margins = filterLayout->contentsMargins();
        const int labelWidth = filterBanner->width() - margins.left() - margins.right() -
            filterLayout->spacing() - showFiltered->sizeHint().width();
        const bool stacked = labelWidth <= 0 || filterHint->heightForWidth(labelWidth) > 2 * filterHint->fontMetrics().lineSpacing();
        const auto direction = stacked ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (filterLayout->direction() != direction) {
            filterLayout->setDirection(direction);
            filterLayout->setAlignment(showFiltered, stacked ? Qt::AlignLeading : Qt::AlignVCenter);
        }
    }

    void adaptHeaderLayout()
    {
        const auto margins = headerBar->contentsMargins();
        const auto outer = layout()->contentsMargins() + header->contentsMargins() + margins;
        const int available = width() - outer.left() - outer.right();
        const int em = fontMetrics().horizontalAdvance(QLatin1Char('M'));
        const bool narrow = width() < qMax(900, em * 70);
        const bool shortPane = shortDetailsPane();
        const auto buttons = {locateButton, eventButton, callTreeButton, wakeRequestsButton, analyzeButton};
        const int spacing = headerActions->spacing();
        const int titleWidth = title->preferredWidth(headingFont);
        const int compactTitleWidth = title->preferredWidth(compactTitleFont);
        int identityWidth = titleWidth;
        for (const auto *item : {static_cast<QWidget *>(contextBadge), static_cast<QWidget *>(stackBack)}) {
            if (!item->isHidden())
                identityWidth += headerIdentity->spacing() + item->sizeHint().width();
        }
        const int presetButtonWidth = compactPreset->sizeHint().width();
        bool compactCallActions = !showingWait && shortPane &&
            (available < 650 || width() < qMax(680, em * 44));
        if (!showingWait && narrow && !compactCallActions) {
            int labelledRow = presetButtonWidth, iconRow = presetButtonWidth;
            for (const auto *action : buttons) {
                if (action->isHidden())
                    continue;
                labelledRow += spacing + action->widthForStyle(Qt::ToolButtonTextOnly);
                iconRow += spacing + action->widthForStyle(Qt::ToolButtonIconOnly);
            }
            const int identityAndGap = identityWidth + headerBar->spacing();
            compactCallActions = labelledRow > available || (labelledRow + identityAndGap > available &&
                iconRow + identityAndGap - titleWidth + compactTitleWidth <= available);
        }
        const int phaseHeight = phaseControls->isHidden() ? 0 : phaseControls->sizeHint().height();
        const bool compactWaitHeader = showingWait && available < 650 &&
            height() - phaseHeight < 16 * fontMetrics().lineSpacing();
        const bool compactWaitActions = hasResumeCpuPhase && (available < 590 || compactWaitHeader);
        const bool iconActions = compactCallActions || compactWaitHeader;
        const auto locateStyle = iconActions ? Qt::ToolButtonIconOnly
            : narrow ? Qt::ToolButtonTextOnly : Qt::ToolButtonTextBesideIcon;
        const auto eventsStyle = iconActions || compactWaitActions ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextOnly;
        if (locateButton->toolButtonStyle() != locateStyle)
            locateButton->setToolButtonStyle(locateStyle);
        if (eventButton->toolButtonStyle() != eventsStyle)
            eventButton->setToolButtonStyle(eventsStyle);
        const auto treeStyle = compactCallActions ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextOnly;
        if (callTreeButton->toolButtonStyle() != treeStyle)
            callTreeButton->setToolButtonStyle(treeStyle);
        if (wakeRequestsButton->toolButtonStyle() != treeStyle)
            wakeRequestsButton->setToolButtonStyle(treeStyle);
        const auto analyzeStyle = iconActions ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextOnly;
        if (analyzeButton->toolButtonStyle() != analyzeStyle)
            analyzeButton->setToolButtonStyle(analyzeStyle);
        if (showingWait && !phaseControls->isHidden()) {
            const auto font = contextBadge->fontMetrics();
            identityWidth += std::max(0, font.horizontalAdvance(wokenBadge()) - font.horizontalAdvance(contextBadge->text()));
        }
        int actionWidth = 0;
        for (const auto *action : buttons) {
            if (!action->isHidden()) {
                actionWidth += (actionWidth ? spacing : 0) + action->sizeHint().width();
            }
        }
        if (hasResumeCpuPhase) {
            resumeCpuButton->setText(compactWaitActions ? QStringLiteral("CPU") : resumeCpuButton->accessibleName());
            actionWidth += (actionWidth ? spacing : 0) + resumeCpuButton->sizeHint().width();
        }
        const bool hasActions = actionWidth > 0;
        const int sharedWidth = identityWidth + (hasActions ? headerBar->spacing() + actionWidth : 0);
        const int presetWidth = presetLabel->sizeHint().width() + spacing + preset->sizeHint().width();
        const int presetSpacing = hasActions ? spacing : headerBar->spacing();
        int fullWidth = sharedWidth + (showingWait ? 0 : presetSpacing + presetWidth);
        int compactWidth = sharedWidth + presetSpacing + presetButtonWidth;
        int titleSavings = titleWidth - compactTitleWidth;
        const bool shortenTitle = compactCallActions && shortPane && compactWidth - titleSavings > available;
        if (shortenTitle)
            titleSavings = titleWidth - title->shortenedWidth(compactTitleFont);
        const bool useCompactTitle = compactCallActions && compactWidth > available && compactWidth - titleSavings <= available;
        const auto &titleFont = useCompactTitle ? compactTitleFont : headingFont;
        if (title->font() != titleFont)
            title->setFont(titleFont);
        if (useCompactTitle) {
            fullWidth -= titleSavings;
            compactWidth -= titleSavings;
        }
        const int fullActionRow = actionWidth + (hasActions ? spacing : 0) + presetWidth;
        const bool useCompact = (shortenTitle && useCompactTitle) || (!showingWait && fullWidth > available &&
            (compactWidth <= available || fullActionRow > available));
        const bool focusCombo = compactPreset->hasFocus() && !showingWait && !useCompact;
        const bool focusMenu = preset->hasFocus() && useCompact;
        presetLabel->setVisible(!showingWait && !useCompact);
        preset->setVisible(!showingWait && !useCompact);
        compactPreset->setVisible(useCompact);
        if (focusCombo)
            preset->setFocus(Qt::OtherFocusReason);
        if (focusMenu)
            compactPreset->setFocus(Qt::OtherFocusReason);
        const auto direction = (hasActions || !showingWait) && (useCompact ? compactWidth : fullWidth) > available
            ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (direction != headerBar->direction())
            headerBar->setDirection(direction);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        adaptSummaryLayout();
        const bool compact = event->size().width() < qMax(900, fontMetrics().horizontalAdvance(QLatin1Char('M')) * 70);
        adaptOverviewTabLabels(compact);
        if (compact == compactLayout)
            return;
        QScopedValueRollback<bool> adapting(adaptingLayout, true);
        compactLayout = compact;

        const auto sourceAnchor = source.code->wrapAction()->isChecked() && source.code->isVisible()
            ? std::optional(source.code->readingAnchor()) : std::nullopt;
        auto *focused = QApplication::focusWidget();
        if (compact) {
            const auto callSizes = columns->sizes();
            const auto waitSizes = waitPane->sizes();
            if (hasBothColumns(callSizes))
                wideSizes = callSizes;
            if (hasBothColumns(waitSizes))
                wideWaitSizes = waitSizes;
            sourceTabs->removeTab(sourceTabs->indexOf(source.page));
            sourceTabs->hide();
            overviewTabs->addTab(source.page, QString::fromLatin1(sourceTab));
            overviewTabs->setCurrentWidget(lastFunctionPage);
            waitEventTabs->removeTab(0);
            waitEventTabs->hide();
            waitSummaryTabs->addTab(waitEvents, QString::fromLatin1(waitEventsTab));
            if (preferWaitEvents)
                waitSummaryTabs->setCurrentWidget(waitEvents);
        } else {
            overviewTabs->removeTab(overviewTabs->indexOf(source.page));
            sourceTabs->addTab(source.page, QString::fromLatin1(sourceTab));
            overviewTabs->setCurrentIndex(wideOverviewTab);
            sourceTabs->show();
            columns->setSizes(wideSizes);
            waitSummaryTabs->removeTab(waitSummaryTabs->indexOf(waitEvents));
            waitEventTabs->addTab(waitEvents, QString::fromLatin1(waitEventsTab));
            waitEventTabs->show();
            waitPane->setSizes(wideWaitSizes);
        }
        if (focused && isAncestorOf(focused) && focused->isVisible())
            focused->setFocus(Qt::OtherFocusReason);
        if (sourceAnchor)
            source.code->restoreAnchor(*sourceAnchor);
        showStackPage();
    }

    void adaptOverviewTabLabels(bool compact)
    {
        auto *bar = overviewTabs->tabBar();
        const auto font = bar->fontMetrics();
        const auto margins = layout()->contentsMargins();
        const int available = width() - margins.left() - margins.right();
        const int decoration = 2 * tabPadding + tabMargin;
        int required = font.horizontalAdvance(QString::fromLatin1(sourceTab)) + decoration + 4;
        if (compact)
            for (const auto &labels : overviewTabLabels)
                required += font.size(Qt::TextShowMnemonic, QString::fromLatin1(labels.first)).width() + decoration;
        const bool abbreviate = compact && available < required;
        if (abbreviate == shortOverviewTabs)
            return;
        shortOverviewTabs = abbreviate;
        for (int index = 0; index < int(overviewTabLabels.size()); ++index) {
            const auto [full, shortLabel] = overviewTabLabels[index];
            const auto name = QString::fromLatin1(full).replace(QStringLiteral("&&"), QStringLiteral("&"));
            overviewTabs->setTabText(index, QString::fromLatin1(abbreviate ? shortLabel : full));
            overviewTabs->setTabToolTip(index, abbreviate ? name : QString());
#ifndef QT_NO_ACCESSIBILITY
            bar->setAccessibleTabName(index, name);
#endif
        }
    }

    void setTaskMetric(const QString &full, const QString &abbreviated = {})
    {
        fullTaskMetric = full;
        shortTaskMetric = abbreviated;
        taskMetric->setToolTip(full.toHtmlEscaped());
        taskMetric->setAccessibleDescription(full);
    }

    void adaptSummaryLayout()
    {
        const bool shortPane = shortDetailsPane();
        bool reflow = shortPane != compactPadding;
        if (reflow) {
            compactPadding = shortPane;
            layout()->setContentsMargins(12, shortPane ? 4 : 6, 12, shortPane ? 4 : 8);
            layout()->setSpacing(shortPane ? 4 : 8);
            headerBar->setContentsMargins(11, shortPane ? 3 : 5, 9, shortPane ? 3 : 5);
            metrics->setContentsMargins(11, shortPane ? 3 : 4, 11, shortPane ? 3 : 5);
            phaseStrip->setContentsMargins(10, 0, 10, shortPane ? 3 : 6);
            phaseStrip->setSpacing(shortPane ? 2 : 3);
            returnValue->setMinimumWidth(shortPane ? 0 : regularReturnWidth);
        }
        adaptHeaderLayout();
        constexpr int inlineSpacing = 7;
        const auto outer = layout()->contentsMargins();
        const auto inner = metrics->contentsMargins();
        const auto frame = header->contentsMargins();
        const int available = width() - outer.left() - outer.right() - inner.left() - inner.right() - frame.left() - frame.right();
        std::array<int, 2> stacked{}, beside{};
        bool shortenTask = false;
        const auto values = {elapsedMetric, returnValue, cpuMetric, depthMetric, taskMetric};
        for (const auto *value : values) {
            const auto *metric = value->parentWidget();
            if (metric->isHidden())
                continue;
            const size_t group = value == elapsedMetric || value == returnValue ? 0 : 1;
            const auto margins = metric->layout()->contentsMargins() + metric->contentsMargins();
            const int padding = margins.left() + margins.right();
            const int captionWidth = metric->layout()->itemAt(0)->widget()->sizeHint().width();
            int valueWidth = std::max(value->sizeHint().width(), value->minimumWidth());
            if (value == taskMetric) {
                const auto textWidth = [&](const QString &text) { return value->fontMetrics().horizontalAdvance(text); };
                valueWidth = textWidth(fullTaskMetric);
                const int shortWidth = textWidth(shortTaskMetric);
                const int otherBeside = beside[0] + beside[1] + padding + captionWidth + inlineSpacing;
                const int otherStacked = stacked[0] + stacked[1] + padding;
                shortenTask = shortPane && !shortTaskMetric.isEmpty() &&
                    ((otherBeside + valueWidth > available && otherBeside + shortWidth <= available) ||
                     (otherStacked + std::max(captionWidth, valueWidth) > available &&
                      otherStacked + std::max(captionWidth, shortWidth) <= available));
                if (shortenTask)
                    valueWidth = shortWidth;
            }
            stacked[group] += padding + std::max(captionWidth, valueWidth);
            beside[group] += padding + captionWidth + inlineSpacing + valueWidth;
        }
        const auto &taskLabel = shortenTask ? shortTaskMetric : fullTaskMetric;
        if (taskMetric->text() != taskLabel)
            taskMetric->setText(taskLabel);
        auto *taskCaption = taskMetric->parentWidget()->layout()->itemAt(0)->widget();
        const int inlineWidth = beside[0] + beside[1];
        const int withoutTaskCaption = inlineWidth - taskCaption->sizeHint().width() - inlineSpacing;
        const bool compactWait = showingWait && inlineWidth > available && withoutTaskCaption <= available;
        const bool wrap = !compactWait && stacked[0] + stacked[1] > available;
        const auto direction = wrap ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (metrics->direction() != direction) {
            metrics->setDirection(direction);
            metrics->setSpacing(wrap ? 4 : 0);
            reflow = true;
        }
        if (taskCaption->isHidden() != compactWait) {
            taskCaption->setVisible(!compactWait);
            taskMetric->parentWidget()->updateGeometry();
            reflow = true;
        }
        const bool useInline = compactWait ||
            ((shortPane || showingWait) && (wrap ? std::max(beside[0], beside[1]) : inlineWidth) <= available);
        if (useInline != inlineSummary) {
            inlineSummary = useInline;
            for (auto *value : values) {
                auto *metric = value->parentWidget();
                auto *line = static_cast<QBoxLayout *>(metric->layout());
                line->setDirection(useInline ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
                line->setSpacing(useInline ? inlineSpacing : 2);
                metric->updateGeometry();
            }
            reflow = true;
        }
        if (reflow) {
            summary->updateGeometry();
            header->updateGeometry();
            layout()->activate();
        }
    }

    static constexpr int defaultCallLeft = 380, defaultWaitLeft = 460;
    static QList<int> columnSizes(int left) { return {left, 1000 - left}; }

    static bool hasBothColumns(const QList<int> &sizes)
    {
        return sizes.size() == 2 && sizes.at(0) > 0 && sizes.at(1) > 0;
    }

    void setupColumnPreference(QSplitter *splitter, QList<int> &saved, DisplayPreferences &display, const QString &key, int defaultLeft)
    {
        bool valid = false;
        int left = display.value(key, defaultLeft).toInt(&valid);
        if (!valid || left < 1 || left > 999)
            left = defaultLeft;
        saved = columnSizes(left);
        splitter->setSizes(saved);
        connect(splitter, &QSplitter::splitterMoved, this, [this, splitter, &saved, &display, key] {
            const auto sizes = splitter->sizes();
            if (compactLayout || !hasBothColumns(sizes))
                return;
            saved = sizes;
            const auto share = qRound(1000.0 * sizes.at(0) / (double(sizes.at(0)) + sizes.at(1)));
            display.schedule(key, qBound(1, share, 999));
        });
    }

    QSplitter *makeColumns(const char *objectName)
    {
        auto *splitter = new QSplitter(Qt::Horizontal, this);
        splitter->setObjectName(QString::fromLatin1(objectName));
        splitter->setChildrenCollapsible(false);
        splitter->setHandleWidth(9);
        splitter->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        return splitter;
    }

    static QLabel *addMetric(QHBoxLayout *layout, const char *label, const char *key, bool flexible = false)
    {
        auto *metric = new QWidget;
        auto *line = new QBoxLayout(QBoxLayout::TopToBottom, metric);
        const bool first = QLatin1String(key) == QLatin1String("elapsed");
        line->setContentsMargins(first ? 0 : 13, 1, flexible ? 0 : 13, 1);
        line->setSpacing(2);
        if (!first) {
            metric->setObjectName(QStringLiteral("funcgraph-detail-metric"));
            metric->setStyleSheet(QStringLiteral("QWidget#funcgraph-detail-metric { border-left: 1px solid palette(midlight); }"));
        }
        auto *caption = new QLabel(QString::fromLatin1(label), metric);
        auto captionFont = caption->font();
        if (captionFont.pointSizeF() > 0)
            captionFont.setPointSizeF(captionFont.pointSizeF() * 0.9);
        caption->setFont(captionFont);
        line->addWidget(caption);
        auto *value = new QLabel(metric);
        value->setObjectName(QStringLiteral("funcgraph-function-details-%1").arg(QString::fromLatin1(key)));
        value->setAccessibleName(QString::fromLatin1(label));
        value->setTextFormat(Qt::PlainText);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        if (flexible) {
            value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            value->setMinimumWidth(1);
        }
        const bool rawReturn = QLatin1String(key) == QLatin1String("return");
        auto font = rawReturn ? QFontDatabase::systemFont(QFontDatabase::FixedFont) : value->font();
        font.setBold(true);
        if (first && font.pointSizeF() > 0)
            font.setPointSizeF(font.pointSizeF() * 1.12);
        value->setFont(font);
        if (rawReturn)
            value->setMinimumWidth(QFontMetrics(font).horizontalAdvance(QStringLiteral("0xffffffffffffffff")));
        line->addWidget(value, flexible ? 1 : 0);
        layout->addWidget(metric, flexible ? 1 : 0);
        return value;
    }

    static void showMessage(QTextBrowser *pane, const QString &heading, const QString &message)
    {
        pane->setExtraSelections({});
        pane->setHtml(QStringLiteral("<p style='margin-bottom:5px'><b>%1</b></p><p style='margin-top:0'>%2</p>")
            .arg(heading.toHtmlEscaped(), message.toHtmlEscaped()));
    }

    QTextBrowser *makePane(QWidget *parent, const char *label, const char *objectName, bool code = false)
    {
        QTextBrowser *pane = code ? new SourceCodeBrowser(parent) : new QTextBrowser(parent);
        pane->setObjectName(QString::fromLatin1(objectName));
        pane->setAccessibleName(QString::fromLatin1(label));
        pane->setFrameShape(QFrame::NoFrame);
        pane->setOpenLinks(false);
        pane->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        pane->document()->setDocumentMargin(code ? 8 : 7);
#ifdef KS_HAS_TIMELINE_KEYS
        pane->installEventFilter(this);
#endif
        return pane;
    }

    QTextBrowser *addPane(QTabWidget *tabs, const char *label, const char *objectName)
    {
        auto *pane = makePane(tabs, label, objectName);
        tabs->addTab(pane, QString::fromLatin1(label));
        return pane;
    }

    struct SourcePreview {
        QWidget *page;
        SourceToolbar *locationBar;
        SourceCodeBrowser *code;
        SourceFindBar *find;
        QWidget *notice;
        QLabel *message;
        QToolButton *retry;
    };

    struct SourceContent {
        QJsonArray calls, definitions;
        QString noCall, noDefinition, error;
        bool loading = false;

        bool hasLocation() const
        {
            const auto located = [](const QJsonValue &frame) {
                return !frame.toObject().value("location").toString().isEmpty();
            };
            return std::any_of(calls.begin(), calls.end(), located) ||
                   std::any_of(definitions.begin(), definitions.end(), located);
        }

        QByteArray digest() const
        {
            const auto document = QJsonDocument(QJsonArray{calls, definitions, noCall, noDefinition});
            return QCryptographicHash::hash(document.toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
        }
    };

    static void stylePaneBar(QWidget *bar)
    {
        bar->setStyleSheet(QStringLiteral("QWidget#%1 { background: palette(alternate-base);"
            " border-bottom: 1px solid palette(midlight); }").arg(bar->objectName()));
    }

    SourcePreview addSource(QTabWidget *tabs, const char *label, const char *objectName)
    {
        auto *page = new QWidget(tabs);
        const auto key = QString::fromLatin1(objectName);
        page->setObjectName(key + QStringLiteral("-page"));
        auto *layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto *bar = new SourceToolbar(key, page);
        stylePaneBar(bar);
        connect(bar->location, &QLabel::linkActivated, this, [](const QString &href) { openSource(QUrl(href)); });
        connect(bar->jumpCallSite, &QAction::triggered, this, [this] { jumpToSource(false); });
        connect(bar->jumpDefinition, &QAction::triggered, this, [this] { jumpToSource(true); });
        connect(bar->jumpInlineChain, &QAction::triggered, this, [this] { jumpToSource(false, true); });
        connect(bar->openOnline, &QAction::triggered, this, [this] { openSource(activeSourceUrl); });
        layout->addWidget(bar);
        auto *notice = new QWidget(page);
        notice->setObjectName(key + QStringLiteral("-notice"));
        stylePaneBar(notice);
        auto *noticeLayout = new QHBoxLayout(notice);
        noticeLayout->setContentsMargins(8, 2, 7, 2);
        auto *message = new QLabel(notice);
        message->setObjectName(key + QStringLiteral("-message"));
        message->setTextFormat(Qt::PlainText);
        message->setWordWrap(true);
        message->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        noticeLayout->addWidget(message, 1);
        auto *retry = new QToolButton(notice);
        retry->setObjectName(key + QStringLiteral("-retry"));
        retry->setText(QStringLiteral("Retry source"));
        retry->setToolTip(QStringLiteral("Run the source lookup again for this call and preset"));
        noticeLayout->addWidget(retry);
        layout->addWidget(notice);
        notice->hide();
        connect(retry, &QToolButton::clicked, this, [this] {
            if (source.retry->hasFocus())
                source.code->setFocus(Qt::OtherFocusReason);
            refresh(true);
        });
        auto *code = static_cast<SourceCodeBrowser *>(makePane(page, label, objectName, true));
        auto *find = new SourceFindBar(code, key, page);
        stylePaneBar(find);
        bar->addPreviewActions({find->findAction(), code->wrapAction()});
        connect(code, &QTextBrowser::anchorClicked, this, [this](const QUrl &url) {
            if (url.scheme() != QStringLiteral("trace-source-frame")) {
                openSource(url);
                return;
            }
            bool valid = false;
            const auto index = url.path().toInt(&valid);
            if (valid)
                jumpToInlineFrame(index);
        });
        page->setFocusProxy(code);
        layout->addWidget(find);
        layout->addWidget(code, 1);
        tabs->addTab(page, QString::fromLatin1(label));
        return {page, bar, code, find, notice, message, retry};
    }

    static QString detailTable(const QString &rows, int padding = 3)
    {
        return QStringLiteral("<table width='100%' cellspacing='0' cellpadding='%1'>%2</table>").arg(padding).arg(rows);
    }

    static QString columnHeadings(const QTextBrowser *pane, std::initializer_list<std::pair<const char *, int>> columns)
    {
        const auto background = pane->palette().color(QPalette::AlternateBase).name();
        QString header = QStringLiteral("<tr>");
        for (const auto &[label, width] : columns)
            header += QStringLiteral("<td bgcolor='%1' width='%2%'><b>%3</b></td>")
                .arg(background).arg(width).arg(QString::fromLatin1(label));
        return header + QStringLiteral("</tr>");
    }

    QString schedulingDetails(const SchedulingSample &entry, const SchedulingSample &returned) const
    {
        const auto unavailable = QStringLiteral("<i>Not recorded</i>");
        const auto depth = [&](const SchedulingSample &sample) {
            return sample.preemptDepth ? QString::number(*sample.preemptDepth) : unavailable;
        };
        const auto flag = [&](const SchedulingSample &sample, unsigned int mask) {
            if (!sample.flags && !(sample.printedMask & mask))
                return unavailable;
            return (sample.flags.value_or(sample.printedFlags) & mask) ? QStringLiteral("<b>Set</b>") : QStringLiteral("Clear");
        };
        const auto raw = [&](const SchedulingSample &sample) {
            return sample.flags ? QStringLiteral("<tt>0x%1</tt>").arg(*sample.flags, 2, 16, QLatin1Char('0')) : unavailable;
        };
        const auto row = [](const QString &label, const QString &entryValue, const QString &returnValue) {
            return QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td></tr>").arg(label, entryValue, returnValue);
        };
        auto rows = columnHeadings(context, {{"Scheduling samples", 46}, {"Entry", 27}, {"Return", 27}});
        rows += row(QStringLiteral("Raw flags"), raw(entry), raw(returned));
        rows += row(QStringLiteral("Preempt depth"), depth(entry), depth(returned));
        rows += row(QStringLiteral("IRQs off"), flag(entry, irqsOffFlag), flag(returned, irqsOffFlag));
        rows += row(QStringLiteral("HardIRQ"), flag(entry, hardIrqFlag), flag(returned, hardIrqFlag));
        rows += row(QStringLiteral("SoftIRQ"), flag(entry, softIrqFlag), flag(returned, softIrqFlag));
        rows += row(QStringLiteral("NMI"), flag(entry, nmiFlag), flag(returned, nmiFlag));
        rows += row(QStringLiteral("Need resched"), flag(entry, needReschedFlag), flag(returned, needReschedFlag));
        rows += row(QStringLiteral("Preempt resched"), flag(entry, preemptReschedFlag), flag(returned, preemptReschedFlag));
        const bool ambiguous = (entry.flags.value_or(0) | returned.flags.value_or(0)) & ambiguousReschedFlag;
        if (ambiguous)
            rows += row(QStringLiteral("Version-dependent flag 0x02"), flag(entry, ambiguousReschedFlag), flag(returned, ambiguousReschedFlag));
        if ((entry.flags.value_or(0) | returned.flags.value_or(0)) & 0x80)
            rows += row(QStringLiteral("Version-dependent flag 0x80"), flag(entry, 0x80), flag(returned, 0x80));
        auto note = QStringLiteral("Event snapshots, not a continuous state. Recorded depth can include tracer overhead.");
        if (ambiguous)
            note += QStringLiteral(" Bit 0x02 may mean lazy rescheduling or a legacy IRQ flag; its meaning is not inferred here.");
        return detailTable(rows) + QStringLiteral("<p style='margin-top:4px'><small>%1</small></p>").arg(note);
    }

    QString sectionTitle(const QString &label) const
    {
        return QStringLiteral("<tr><td colspan='2' bgcolor='%1'><b>%2</b></td></tr>")
            .arg(text->palette().color(QPalette::AlternateBase).name(), label.toHtmlEscaped());
    }

    QString section(const QString &label, const QString &body) const
    {
        return detailTable(sectionTitle(label) + body) + QStringLiteral("<p></p>");
    }

    static QString duration(double ns) { return QStringLiteral("%1 µs").arg(ns / 1000, 0, 'f', 3); }
    QString detailLink(const QString &contents, ssize_t row, const char *scheme) const
    {
        return QStringLiteral("<a style='color:%1' href='%2:%3'>%4</a>")
            .arg(text->palette().color(QPalette::Link).name(), QString::fromLatin1(scheme)).arg(row).arg(contents);
    }

    QString detailHtmlRow(const QString &label, const QString &contents, int labelWidth, bool shaded) const
    {
        const auto bg = shaded ? QStringLiteral(" bgcolor='%1'").arg(text->palette().color(QPalette::AlternateBase).name()) : QString();
        return QStringLiteral("<tr><td width='%1%' valign='top'%2>%3</td><td%2>%4</td></tr>")
            .arg(labelWidth).arg(bg, label.toHtmlEscaped(), contents);
    }

    QString detailRow(const QString &label, const QString &value, bool code = false, int labelWidth = 40,
                      bool shaded = false, ssize_t callLink = -1, const char *linkScheme = "trace-call") const
    {
        auto contents = value.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
        if (value.isEmpty())
            contents = QStringLiteral("<i>Not recorded</i>");
        else if (code)
            contents = QStringLiteral("<tt>%1</tt>").arg(contents);
        if (callLink >= 0 && !value.isEmpty())
            contents = detailLink(contents, callLink, linkScheme);
        return detailHtmlRow(label, contents, labelWidth, shaded);
    }

    static bool isSourceUrl(const QUrl &url)
    {
        return url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty() &&
               (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("http"));
    }

    static void openSource(const QUrl &url)
    {
        if (isSourceUrl(url))
            QDesktopServices::openUrl(url);
    }

    static QString sourceActionLabel(const QUrl &url)
    {
        if (url.host() == QStringLiteral("github.com"))
            return QStringLiteral("Open on GitHub");
        if (url.host() == QStringLiteral("elixir.bootlin.com"))
            return QStringLiteral("Open in Elixir");
        return QStringLiteral("Open Online");
    }

    void setSourceLocation(const QString &location, const QUrl &url)
    {
        activeSourceUrl = url;
        source.locationBar->setLocation(location, isSourceUrl(url) ? url : QUrl(), sourceActionLabel(url));
    }

    void setSourceExcerpt(SourceExcerpt excerpt)
    {
        const bool changed = activeSourceExcerpt.inlineFrame != excerpt.inlineFrame;
        activeSourceExcerpt = excerpt;
        if (changed && inlineSelectionChanged)
            inlineSelectionChanged();
    }

    void jumpToSource(bool definition, bool showInlineChain = false)
    {
        setSourceExcerpt({definition, -1});
        const auto &location = definition ? definitionLocation : callSiteLocation;
        setSourceLocation(location, definition ? definitionUrl : callSiteUrl);
        if (!definition && !inlineSourceFrames.isEmpty()) {
            if (showInlineChain)
                source.code->showStart();
            else
                source.code->revealExcerpt(inlineSourceAnchor(0), true);
            return;
        }
        source.code->revealExcerpt(definition ? QStringLiteral("definition") : QStringLiteral("call-site"), !definition);
    }

    static QUrl sourceLineUrl(QUrl url, int focusLine, int line)
    {
        if (!isSourceUrl(url) || line <= 0)
            return {};
        const auto focus = QString::number(focusLine);
        const auto fragment = url.fragment();
        if (fragment == focus)
            url.setFragment(QString::number(line));
        else if (fragment == QStringLiteral("L") + focus)
            url.setFragment(QStringLiteral("L") + QString::number(line));
        else if (line != focusLine)
            return {};
        return url;
    }

    static QString inlineSourceAnchor(int index)
    {
        return QStringLiteral("call-site-frame-%1").arg(index);
    }

    void jumpToInlineFrame(int index)
    {
        if (index < 0 || index >= inlineSourceFrames.size())
            return;
        setSourceExcerpt({false, index});
        const auto frame = inlineSourceFrames.at(index).toObject();
        setSourceLocation(frame.value("location").toString(), QUrl(frame.value("url").toString(), QUrl::StrictMode));
        source.code->revealExcerpt(inlineSourceAnchor(index));
    }

    void revealInlineSourceTarget()
    {
        if (!inlineSourceTarget || displayedSourceRevision != revision || !source.code->isVisible())
            return;
        const auto &[index, expected] = *inlineSourceTarget;
        const auto actual = inlineSourceFrames.at(index).toObject();
        if (actual.isEmpty() || actual.value("location") != expected.value("location") ||
            actual.value("function") != expected.value("function"))
            return;
        jumpToInlineFrame(index);
        if (!displayedSource.loading)
            inlineSourceTarget.reset();
    }

    static QJsonArray callSiteInlineFrames(const QJsonArray &frames)
    {
        QJsonArray chain;
        for (const auto &item : frames) {
            const auto frame = item.toObject();
            const auto marker = frame.value("inlined_by");
            if (!marker.isBool() || frame.value("function").toString().isEmpty() ||
                frame.value("location").toString().isEmpty() || frame.value("line").toInt() <= 0)
                return {};
            const bool expectedInlined = !chain.isEmpty();
            if (marker.toBool() != expectedInlined)
                break;
            chain.append(frame);
        }
        return chain.size() > 1 ? chain : QJsonArray();
    }

    static QString inlineSourcePath(const QJsonArray &frames)
    {
        QStringList links;
        if (frames.last().toObject().value("inline_chain_truncated").toBool())
            links.append(QStringLiteral("…"));
        for (int index = frames.size() - 1; index >= 0; --index)
            links.append(QStringLiteral("<a class='source-link' href='trace-source-frame:%1'"
                                        " title='Jump to this inline frame'><tt>%2</tt></a>")
                .arg(index).arg(frames.at(index).toObject().value("function").toString().toHtmlEscaped()));
        return QStringLiteral("<p><b>Inline chain at the call site</b> · from debug info<br>%1</p>")
            .arg(links.join(QStringLiteral(" &#8594; ")));
    }

    static QJsonArray overlappingSourceCode(const QJsonArray &first, const QJsonArray &second)
    {
        std::map<int, QJsonValue> lines;
        bool overlaps = false;
        for (const auto *excerpt : {&first, &second}) {
            int previous = 0;
            for (const auto &value : *excerpt) {
                const auto line = value.toArray();
                if (line.size() != 2 || !line.at(1).isString())
                    return {};
                const int number = line.at(0).toInt();
                if (number <= previous || (previous > 0 && number - previous != 1))
                    return {};
                previous = number;
                const auto [found, inserted] = lines.try_emplace(number, value);
                if (!inserted) {
                    if (found->second != value)
                        return {};
                    overlaps = true;
                }
            }
        }
        QJsonArray combined;
        if (overlaps)
            for (const auto &entry : lines)
                combined.append(entry.second);
        return combined;
    }

    static QString sourceCaption(const QJsonObject &frame, const QString &frameAnchor)
    {
        const auto location = frame.value("location").toString();
        const QUrl url(frame.value("url").toString(), QUrl::StrictMode);
        const auto href = isSourceUrl(url) ? url.toString(QUrl::FullyEncoded).toHtmlEscaped() : QString();
        const auto onlineLink = [&href](const QString &label, bool showIndicator) {
            const auto indicator = showIndicator ? QStringLiteral("<span class='source-external-mark'>&nbsp;↗</span>") : QString();
            return QStringLiteral("<a class='source-link' href='%1' title='Open source location in browser'>%2%3</a>")
                .arg(href, label.toHtmlEscaped(), indicator);
        };
        const bool local = !frame.value("code").toArray().isEmpty();
        auto caption = href.isEmpty() ? location.toHtmlEscaped() : onlineLink(location, local);
        if (!frameAnchor.isEmpty())
            caption.prepend(QStringLiteral("<a name='%1'></a>").arg(frameAnchor));
        auto html = QStringLiteral("<p style='margin-bottom:4px'><tt><b>%1</b></tt></p>").arg(caption);
        if (!local)
            html += href.isEmpty() ? QStringLiteral("<p><i>Source file not available in this preset.</i></p>")
                                   : QStringLiteral("<p>Local source unavailable. %1</p>")
                                         .arg(onlineLink(QStringLiteral("Open this line online"), true));
        return html;
    }

    static QString sourceSection(const QJsonArray &frames, const QString &title, const QString &anchor,
                                 const QString &empty, QString &firstLocation, QUrl &firstUrl,
                                 const QJsonArray &inlineFrames = {})
    {
        QString html = QStringLiteral("<h3><a name='%1'>%2</a></h3>").arg(anchor, title.toHtmlEscaped());
        if (!inlineFrames.isEmpty())
            html += inlineSourcePath(inlineFrames);
        firstLocation.clear();
        firstUrl.clear();
        bool anchoredLine = false;
        for (int index = 0; index < frames.size();) {
            const int first = index++;
            const auto frame = frames.at(first).toObject();
            const auto location = frame.value("location").toString();
            if (location.isEmpty())
                continue;
            const QUrl url(frame.value("url").toString(), QUrl::StrictMode);
            if (firstLocation.isEmpty()) {
                firstLocation = location;
                firstUrl = url;
            }
            auto code = frame.value("code").toArray();
            const auto file = frame.value("file").toString();
            const int focusLine = frame.value("line").toInt();
            const bool inlineFrame = first < inlineFrames.size();
            std::map<int, int> inlineFocus;
            if (inlineFrame)
                inlineFocus.emplace(focusLine, first);
            while (inlineFrame && !file.isEmpty() && index < inlineFrames.size()) {
                const auto next = frames.at(index).toObject();
                const int nextLine = next.value("line").toInt();
                if (next.value("file").toString() != file || inlineFocus.count(nextLine))
                    break;
                auto combined = overlappingSourceCode(code, next.value("code").toArray());
                if (combined.isEmpty())
                    break;
                code = std::move(combined);
                inlineFocus.emplace(nextLine, index++);
            }
            for (int caption = first; caption < index; ++caption)
                html += sourceCaption(frames.at(caption).toObject(), inlineFrame ? inlineSourceAnchor(caption) : QString());
            if (code.isEmpty())
                continue;
            html += QStringLiteral("<pre style='margin-top: 4px'>");
            for (const auto &lineValue : code) {
                const auto line = lineValue.toArray();
                if (line.size() != 2)
                    continue;
                const auto number = line.at(0).toInt();
                const auto focused = inlineFocus.find(number);
                const bool matched = inlineFrame ? focused != inlineFocus.end() : number == focusLine;
                const auto numberText = QStringLiteral("%1").arg(number, 6);
                const auto lineUrl = inlineFrame && matched && focused->second != first
                    ? sourceLineUrl(QUrl(frames.at(focused->second).toObject().value("url").toString(), QUrl::StrictMode), number, number)
                    : sourceLineUrl(url, focusLine, number);
                QString attributes;
                if (matched && (inlineFrame || !anchoredLine)) {
                    const auto frameAnchor = inlineFrame ? inlineSourceAnchor(focused->second) : anchor;
                    attributes += QStringLiteral(" name='%1-line'").arg(frameAnchor);
                    if (!inlineFrame)
                        anchoredLine = true;
                }
                if (!lineUrl.isEmpty())
                    attributes += QStringLiteral(" href='%1' title='Open line %2 in browser'")
                        .arg(lineUrl.toString(QUrl::FullyEncoded).toHtmlEscaped()).arg(number);
                const auto lineNumber = attributes.isEmpty() ? QStringLiteral("<span class='line-number'>%1</span>").arg(numberText)
                    : QStringLiteral("<a class='line-number'%1>%2</a>").arg(attributes, numberText);
                html += (matched ? QStringLiteral("▸ ") : QStringLiteral("  ")) + lineNumber +
                    QStringLiteral("  ") + line.at(1).toString() + QLatin1Char('\n');
            }
            html += QStringLiteral("</pre>");
        }
        if (firstLocation.isEmpty())
            html += QStringLiteral("<p><i>%1</i></p>").arg(empty.toHtmlEscaped());
        return html;
    }

    void showPendingSource()
    {
        if (!pendingSource || !source.code->isVisible())
            return;
        const auto content = std::exchange(pendingSource, std::nullopt);
        renderSource(*content);
    }

    std::optional<SourceReading> sourceReadingPosition() const
    {
        if (pendingSourceReading)
            return pendingSourceReading;
        if (displayedSourceRevision != revision || !displayedSource.hasLocation())
            return {};
        return SourceReading{source.code->readingPosition(), activeSourceExcerpt, displayedSource.digest(),
                             preset->currentData(), metadataGeneration};
    }

    void restoreSourceReading()
    {
        if (!pendingSourceReading)
            return;
        if (pendingSourceReading->generation != metadataGeneration || pendingSourceReading->preset != preset->currentData()) {
            pendingSourceReading.reset();
            return;
        }
        if (displayedSourceRevision != revision || !displayedSource.hasLocation() || !source.code->isVisible())
            return;
        const auto reading = std::exchange(pendingSourceReading, std::nullopt);
        if (reading->digest != displayedSource.digest())
            return;
        if (reading->excerpt.inlineFrame >= 0)
            jumpToInlineFrame(reading->excerpt.inlineFrame);
        else
            jumpToSource(reading->excerpt.definition);
        source.code->restorePosition(reading->position);
    }

    void renderSource(const SourceContent &content)
    {
        displayedSource = content;
        displayedSourceRevision = revision;
        const auto &[calls, definitions, noCall, noDefinition, error, loading] = content;
        showSourceNotice(error, loading);
        auto *pane = source.code;
        inlineSourceFrames = callSiteInlineFrames(calls);
        source.locationBar->setInlineChainAvailable(!inlineSourceFrames.isEmpty());
        const bool show = !calls.isEmpty() || !definitions.isEmpty() || !noCall.isEmpty() || !noDefinition.isEmpty();
        source.locationBar->setVisible(show);
        if (!show) {
            callSiteLocation.clear();
            definitionLocation.clear();
            callSiteUrl.clear();
            definitionUrl.clear();
            pane->clear();
            pane->setExcerptHighlights({});
            jumpToSource(false);
            source.find->documentChanged();
            return;
        }
        const auto background = pane->palette().color(QPalette::Base);
        const auto foreground = pane->palette().color(QPalette::Text);
        const auto gutter = QColor((2 * foreground.red() + background.red()) / 3,
                                   (2 * foreground.green() + background.green()) / 3,
                                   (2 * foreground.blue() + background.blue()) / 3);
        const bool dark = background.lightness() < 128;
        const auto style = dark ? QStringLiteral(".c-keyword,.kernel-attr{color:#c6a0f6} .kernel-type{color:#8bd5ca} "
            ".c-string{color:#a6da95} .c-number,.kernel-macro{color:#f5a97f} .c-comment{color:#a5adcb}")
            : QStringLiteral(".c-keyword,.kernel-attr{color:#7620a3} .kernel-type{color:#005f66} "
                ".c-string{color:#06733c} .c-number,.kernel-macro{color:#9c3e09} .c-comment{color:#596577}");
        pane->document()->setDefaultStyleSheet(style + QStringLiteral(
            " .source-link,.line-number{text-decoration:none} .source-link{color:%1}"
            " .line-number,.source-external-mark{color:%2} .source-external-mark{font-weight:normal}")
            .arg(foreground.name(), gutter.name()));
        pane->setSourceHtml(sourceSection(calls, QStringLiteral("Call Site"), QStringLiteral("call-site"), noCall, callSiteLocation, callSiteUrl,
                                          inlineSourceFrames) +
                            sourceSection(definitions, QStringLiteral("Definition"), QStringLiteral("definition"), noDefinition, definitionLocation, definitionUrl));
        QList<QTextEdit::ExtraSelection> highlights;
        for (auto block = pane->document()->begin(); block.isValid(); block = block.next()) {
            if (!block.text().startsWith(QChar(0x25b8)))
                continue;
            QTextEdit::ExtraSelection highlight;
            highlight.cursor = QTextCursor(block);
            highlight.format.setBackground(dark ? QColor("#353b4e") : QColor("#e9effb"));
            highlight.format.setProperty(QTextFormat::FullWidthSelection, true);
            highlights.append(highlight);
        }
        pane->setExcerptHighlights(highlights);
        jumpToSource(callSiteLocation.isEmpty() && !definitionLocation.isEmpty());
        restoreSourceReading();
        revealInlineSourceTarget();
        source.find->documentChanged();
    }

    void showSourceNotice(const QString &message, bool loading = false)
    {
        source.message->setText(message);
        source.retry->setEnabled(!loading && !message.isEmpty());
        source.notice->setVisible(!message.isEmpty());
    }

    enum class MetadataState { Complete, Loading, ArgumentsReady };

    void render(const QJsonObject &metadata = {}, const QString &error = {}, MetadataState state = MetadataState::Complete)
    {
        if (entryRow < 0 || showingWait)
            return;
        if (state == MetadataState::Complete && metadata.value("source_deferred").toBool() && error.isEmpty()) {
            renderArguments(metadata);
            return;
        }
        const bool loading = state != MetadataState::Complete;
        const auto status = loading ? QStringLiteral("Looking up source and prototype…") : error;
        const bool keepResolved = !error.isEmpty() && retryGeneration == metadataGeneration;
        if (!loading)
            retryGeneration.reset();
        const auto callerEmpty = recordedReturnAddress.isEmpty() ? QStringLiteral("This call has no recorded return address.")
            : QStringLiteral("Recorded return position: %1. %2").arg(recordedReturnAddress,
                loading && !callSite.isEmpty() ? status : QStringLiteral("No call site resolved with the active preset."));
        auto calls = metadata.value(QStringLiteral("caller_source")).toArray();
        auto definitions = metadata.value(QStringLiteral("source")).toArray();
        if (calls.isEmpty() && (loading || !error.isEmpty())) {
            const auto key = callSiteMetadataKey(QJsonValue::fromVariant(preset->currentData()), callSite);
            if (const auto *cached = callerSourceCache.object(key))
                calls = cached->frames;
            else if (const auto known = knownInlineSite(entryRow); known != knownInlineFrames.cend())
                calls = known->second;
        }
        if (keepResolved) {
            if (calls.isEmpty())
                calls = displayedSource.calls;
            if (definitions.isEmpty())
                definitions = displayedSource.definitions;
        }
        pendingSource = SourceContent{std::move(calls), std::move(definitions), callerEmpty,
            loading ? status : QStringLiteral("No function definition resolved with the active preset."), error, loading};
        const auto chain = callSiteInlineFrames(pendingSource->calls);
        rememberInlineSite(chain, !loading && error.isEmpty());
        publishInlineFrames(entryRow, chain);
        showPendingSource();

        if (!keepResolved || !argumentContent || argumentContent->prototype.isEmpty() ||
            !metadata.value(QStringLiteral("prototype")).toString().isEmpty())
            renderArguments(metadata, state == MetadataState::Loading ? QStringLiteral("Looking up parameter names…") : QString());
    }

    void renderArguments(const QJsonObject &metadata, const QString &status = {})
    {
        const auto prototype = metadata.value(QStringLiteral("prototype")).toString().simplified();
        ArgumentContent content{metadata.value(QStringLiteral("argument_names")).toArray(), prototype,
            prototype.isEmpty() ? status : QString{},
            metadata.value(QStringLiteral("argument_count")).toInt(-1)};
        if (!argumentContent || !(*argumentContent == content)) {
            argumentContent = std::move(content);
            argumentsDirty = true;
            showPendingArguments();
        }
    }

    void publishInlineFrames(ssize_t row, QJsonArray frames)
    {
        if (frames.isEmpty())
            row = -1;
        if (resolvedInlineFrames.first == row && resolvedInlineFrames.second == frames)
            return;
        resolvedInlineFrames = {row, std::move(frames)};
        if (inlineFramesChanged)
            inlineFramesChanged();
    }

    void showPendingArguments()
    {
        if (argumentContent && argumentsDirty && text->isVisible())
            renderArgumentTable();
    }

    void renderArgumentTable()
    {
        argumentsDirty = false;
        const auto &[names, prototype, notice, count] = *argumentContent;
        const int captured = arguments.size();
        const int parameters = count < 0 ? captured : std::min(captured, count);
        const int extra = captured - parameters;
        QString fields;
        int named = 0;
        for (int index = 0; index < parameters; ++index) {
            const auto parameter = index < names.size() ? names.at(index).toString() : QString();
            named += !parameter.isEmpty();
            const auto label = parameter.isEmpty() ? QStringLiteral("arg%1").arg(index) : parameter;
            fields += detailRow(label, arguments.at(index), true, 32, index % 2 == 1);
        }
        const auto heading = named == 0 ? "Recorded slot" : named == parameters ? "Parameter" : "Parameter / slot";
        QString html = !printedArguments.isEmpty()
            ? section(QStringLiteral("Printed arguments"), detailRow(QStringLiteral("As recorded"), printedArguments, true))
            : fields.isEmpty()
            ? QStringLiteral("<p>%1</p>").arg(extra ? QStringLiteral("No parameters in the prototype.") : QStringLiteral("No arguments recorded."))
            : detailTable(columnHeadings(text, {{heading, 32}, {"Captured value (raw)", 68}}) + fields, 2);
        if (!prototype.isEmpty())
            html += section(QStringLiteral("Prototype"), QStringLiteral("<tr><td colspan='2'><tt>%1</tt></td></tr>")
                .arg(prototype.toHtmlEscaped()));
        if (named < parameters) {
            const auto hint = !notice.isEmpty() ? notice : prototype.isEmpty()
                ? QStringLiteral("No prototype resolved with the active preset. Showing raw slots (argN).")
                : QStringLiteral("Slots labeled argN could not be matched to named parameters.");
            html += QStringLiteral("<p><i>%1</i></p>").arg(hint.toHtmlEscaped());
        }
        if (extra) {
            auto rows = QStringLiteral("<tr><td colspan='2' bgcolor='%1'>"
                "<a style='color:%2' href='trace-arguments:extra'>%3 Extra slots (not parameters) · %4</a></td></tr>")
                .arg(text->palette().color(QPalette::AlternateBase).name(), text->palette().color(QPalette::Link).name(),
                     extraArgumentsExpanded ? QStringLiteral("▾") : QStringLiteral("▸")).arg(extra);
            if (extraArgumentsExpanded)
                for (int index = parameters; index < captured; ++index)
                    rows += detailRow(QStringLiteral("slot %1").arg(index), arguments.at(index), true, 32, (index - parameters) % 2 == 1);
            html += detailTable(rows);
        }
        text->setHtml(html);
    }

    using ConfigStamp = std::tuple<dev_t, ino_t, off_t, time_t, long, time_t, long>;

    struct CachedCallerSource {
        QJsonArray frames;
        int cost = 0;
    };

    struct MetadataLookup {
        int id;
        int selectionRevision;
        QByteArray key;
        QByteArray fullKey;
        QByteArray argumentsKey;
        QByteArray callerSourceKey;
        quint64 generation;
        QJsonValue preset;
        QJsonObject arguments;
        CachedCallerSource callerSource;
    };

    struct InlineLookup {
        quint64 viewRevision;
        QStringList sites;
        qsizetype nextOffset;
    };

    static constexpr int inlineLookupId = -2;

    static QByteArray metadataKey(QJsonObject request)
    {
        request.remove(QStringLiteral("id"));
        return QJsonDocument(request).toJson(QJsonDocument::Compact);
    }

    static QByteArray fullMetadataKey(QJsonObject request)
    {
        request.remove(QStringLiteral("include_source"));
        return metadataKey(std::move(request));
    }

    static QByteArray callSiteMetadataKey(const QJsonValue &preset, const QString &site)
    {
        return site.isEmpty() ? QByteArray{} : metadataKey({{"preset", preset}, {"call_site", site}});
    }

    static QByteArray argumentMetadataKey(QJsonObject request)
    {
        request.remove(QStringLiteral("call_site"));
        request.insert(QStringLiteral("include_source"), false);
        return metadataKey(std::move(request));
    }

    static QJsonObject argumentMetadata(const QJsonObject &response)
    {
        QJsonObject metadata;
        for (const auto *field : {"prototype", "argument_names", "argument_count"})
            if (response.contains(field))
                metadata.insert(field, response.value(field));
        return metadata;
    }

    void invalidateMetadataCache()
    {
        metadataCache.clear();
        argumentCache.clear();
        callerSourceCache.clear();
        ++metadataGeneration;
        inlineSourceTarget.reset();
        invalidateInlineDiscovery();
        clearKnownInlineFrames();
    }

    void invalidateInlineDiscovery()
    {
        ++inlineConfigVersion;
        inlineSiteCache.clear();
        setInlineDiscoverySites({});
        if (inlineFramesChanged)
            inlineFramesChanged();
    }

    void clearKnownInlineFrames()
    {
        if (knownInlineFrames.isEmpty())
            return;
        knownInlineFrames.clear();
        if (inlineFramesChanged)
            inlineFramesChanged();
    }

    QList<QPair<ssize_t, QJsonArray>>::const_iterator knownInlineSite(ssize_t row) const
    {
        return std::find_if(knownInlineFrames.cbegin(), knownInlineFrames.cend(),
                            [row](const auto &site) { return site.first == row; });
    }

    void rememberInlineSite(const QJsonArray &chain, bool complete)
    {
        const auto known = knownInlineSite(entryRow);
        if (chain.isEmpty()) {
            if (complete && known != knownInlineFrames.cend()) {
                knownInlineFrames.removeAt(known - knownInlineFrames.cbegin());
                if (inlineFramesChanged)
                    inlineFramesChanged();
            }
            return;
        }
        if (known != knownInlineFrames.cend())
            knownInlineFrames.removeAt(known - knownInlineFrames.cbegin());
        constexpr int maxSites = 64;
        if (knownInlineFrames.size() == maxSites)
            knownInlineFrames.removeLast();
        knownInlineFrames.prepend({entryRow, chain});
    }

    void syncMetadataConfig()
    {
        std::optional<ConfigStamp> stamp;
        struct stat info {};
        if (!metadataConfig.isEmpty() && ::stat(metadataConfig.constData(), &info) == 0 && S_ISREG(info.st_mode))
            stamp.emplace(info.st_dev, info.st_ino, info.st_size, info.st_mtim.tv_sec, info.st_mtim.tv_nsec,
                          info.st_ctim.tv_sec, info.st_ctim.tv_nsec);
        if (stamp != metadataStamp) {
            metadataStamp = stamp;
            invalidateMetadataCache();
        }
    }

    void requestSource()
    {
        if (!sourceRequested)
            refresh();
    }

    void refreshMetadataIfChanged()
    {
        if (entryRow < 0 || showingWait)
            return;
        const auto generation = metadataGeneration;
        syncMetadataConfig();
        if (generation != metadataGeneration)
            refresh();
    }

    void refresh(bool retrySource = false)
    {
        if (entryRow < 0 || showingWait)
            return;
        ++revision;
        replaceLookupTimer.stop();
        pending.reset();
        QJsonObject request{{"id", revision}, {"op", "inspect"}, {"function", name}, {"call_site", callSite},
            {"arguments", int(arguments.size())}, {"preset", QJsonValue::fromVariant(preset->currentData())}, {"progress", true}};
        const auto previousGeneration = metadataGeneration;
        syncMetadataConfig();
        retryGeneration = retrySource && metadataGeneration == previousGeneration ? std::optional(metadataGeneration) : std::nullopt;
        if (inFlight && inFlight->id != 0 && inFlight->preset != request.value("preset"))
            cancelLookup();
        const auto fullKey = metadataKey(request);
        if (const auto *cached = metadataCache.object(fullKey)) {
            sourceRequested = true;
            render(*cached);
            return;
        }
        sourceRequested = retrySource || (inlineFramesRequested && havePresets && !supportsInlineSites) || source.code->isVisible() ||
            (inFlight && inFlight->key == fullKey && inFlight->generation == metadataGeneration);
        auto argumentsRequest = request;
        argumentsRequest.insert(QStringLiteral("include_source"), false);
        const auto argumentsKey = argumentMetadataKey(request);
        const auto *cachedArguments = argumentCache.object(argumentsKey);
        if (!sourceRequested && cachedArguments) {
            render(*cachedArguments, {}, MetadataState::ArgumentsReady);
            return;
        }
        if (!sourceRequested)
            request = std::move(argumentsRequest);
        const auto key = sourceRequested ? fullKey : argumentsKey;
        if (inFlight && inFlight->key == key && inFlight->generation == metadataGeneration) {
            inFlight->selectionRevision = revision;
            render(inFlight->arguments, {}, cachedArguments ? MetadataState::ArgumentsReady : MetadataState::Loading);
            return;
        }
        if (retryGeneration)
            showSourceNotice(QStringLiteral("Looking up source…"), true);
        else
            render(cachedArguments ? *cachedArguments : QJsonObject{}, {},
                   cachedArguments ? MetadataState::ArgumentsReady : MetadataState::Loading);
        pending = std::move(request);
        if (inlineLookup || (inFlight && inFlight->id != 0)) {
            if (inlineLookup || inFlight->fullKey != fullKey || inFlight->generation != metadataGeneration)
                replaceLookupTimer.start(60);
        } else {
            ensureWorker();
        }
    }

    void cancelLookup()
    {
        inFlight.reset();
        inlineLookup.reset();
        timeout.stop();
        stopWorker();
    }

    void stopWorker()
    {
        if (worker.state() != QProcess::NotRunning) {
            stoppingWorker = true;
            worker.stopProcess();
        }
    }

    void ensureWorker()
    {
        if (stoppingWorker)
            return;
        if (worker.state() == QProcess::NotRunning) {
            const auto configured = qEnvironmentVariable("FUNCGRAPH_FGREPORT", "fgreport");
            const auto program = QStandardPaths::findExecutable(configured);
            if (program.isEmpty()) {
                workerFailed(QStringLiteral("Install fgreport or set FUNCGRAPH_FGREPORT to enable metadata."));
                return;
            }
            worker.start(program, {QStringLiteral("_kernelshark")});
        } else if (worker.state() == QProcess::Running) {
            sendNext();
        }
    }

    void sendNext()
    {
        if (stoppingWorker || inFlight || inlineLookup)
            return;
        QJsonObject request;
        if (!havePresets) {
            request = {{"id", 0}, {"op", "presets"}, {"capabilities", true}};
        } else if (pending) {
            request = *pending;
            pending.reset();
        } else {
            sendInlineLookup();
            return;
        }
        replaceLookupTimer.stop();
        syncMetadataConfig();
        const auto id = request.value("id").toInt();
        const auto fullKey = fullMetadataKey(request);
        const auto argumentsKey = argumentMetadataKey(request);
        const auto key = request.value("include_source").toBool(true) ? fullKey : argumentsKey;
        const auto *cached = argumentCache.object(argumentsKey);
        const auto callerKey = callSiteMetadataKey(request.value("preset"), request.value("call_site").toString());
        CachedCallerSource callerSource;
        if (key == fullKey && retryGeneration != metadataGeneration) {
            if (const auto *previous = callerSourceCache.object(callerKey)) {
                callerSource = *previous;
                request.insert(QStringLiteral("include_caller_source"), false);
            }
        }
        inFlight = MetadataLookup{id, id, key, fullKey, argumentsKey, callerKey, metadataGeneration, request.value("preset"),
                                  cached ? *cached : QJsonObject{}, std::move(callerSource)};
        timeout.start(30000);
        worker.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    }

    void sendInlineLookup()
    {
        if (!supportsInlineSites || inlineDiscoveryOffset >= inlineDiscoverySites.size())
            return;
        syncMetadataConfig();
        auto next = inlineDiscoveryOffset;
        QStringList sites;
        while (next < inlineDiscoverySites.size() && sites.size() < 16) {
            const auto &site = inlineDiscoverySites.at(next++);
            if (!inlineSiteCache.contains(site))
                sites.append(site);
        }
        if (sites.isEmpty()) {
            inlineDiscoveryOffset = next;
            return;
        }
        inlineLookup = InlineLookup{inlineViewRevision, sites, next};
        const QJsonObject request{{"id", inlineLookupId}, {"op", "inline_sites"},
            {"preset", QJsonValue::fromVariant(preset->currentData())}, {"sites", QJsonArray::fromStringList(sites)}};
        timeout.start(5000);
        worker.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    }

    void readInlineLookup(const QJsonObject &response, int bytes)
    {
        timeout.stop();
        replaceLookupTimer.stop();
        const auto lookup = std::exchange(inlineLookup, std::nullopt);
        syncMetadataConfig();
        if (lookup->viewRevision != inlineViewRevision)
            return;
        const auto results = response.value("sites").toObject();
        inlineDiscoveryOffset = response.contains("error") ? inlineDiscoverySites.size() : lookup->nextOffset;
        const int cost = 1 + bytes / (1024 * lookup->sites.size());
        bool changed = false;
        for (const auto &site : lookup->sites) {
            const auto result = results.value(site);
            if (!result.isArray())
                continue;
            auto chain = callSiteInlineFrames(result.toArray());
            changed |= !chain.isEmpty();
            inlineSiteCache.insert(site, new QJsonArray(std::move(chain)), cost);
        }
        if (changed && inlineFramesChanged)
            inlineFramesChanged();
    }

    void showMissingPreset(const QString &name)
    {
        window->statusBar()->showMessage(QStringLiteral("Preset ‘%1’ is unavailable; using the configured default.").arg(name), 8000);
    }

    void readMetadata()
    {
        while (worker.canReadLine()) {
            const auto line = worker.readLine();
            auto response = QJsonDocument::fromJson(line).object();
            const int id = response.value("id").toInt(-1);
            if (id == inlineLookupId && inlineLookup) {
                readInlineLookup(response, line.size());
                sendNext();
                continue;
            }
            if (!inFlight || id != inFlight->id)
                continue;
            if (id != 0 && response.value("phase") == QStringLiteral("arguments")) {
                syncMetadataConfig();
                if (inFlight->generation == metadataGeneration) {
                    inFlight->arguments = argumentMetadata(response);
                    if (metadataStamp)
                        argumentCache.insert(inFlight->argumentsKey, new QJsonObject(inFlight->arguments));
                    if (inFlight->selectionRevision == revision)
                        renderArguments(response);
                } else if (inFlight->selectionRevision == revision) {
                    refresh();
                }
                continue;
            }
            timeout.stop();
            const auto lookup = std::exchange(inFlight, std::nullopt);
            const auto error = response.value("error").toString();
            if (id == 0) {
                havePresets = true;
                supportsInlineSites = response.value("inline_sites").toBool();
                metadataConfig = QFile::encodeName(response.value("config_path").toString());
                syncMetadataConfig();
                const auto names = response.value("presets");
                if (names.isArray()) {
                    const auto savedName = preset->itemData(2).toString();
                    const auto available = names.toArray();
                    if (!savedName.isEmpty() && !available.contains(QJsonValue(savedName))) {
                        if (preset->currentIndex() == 2) {
                            preset->setCurrentIndex(0);
                            showMissingPreset(savedName);
                        }
                        preset->removeItem(2);
                    }
                    const QSignalBlocker blocker(preset);
                    for (const auto &item : available) {
                        const auto name = item.toString();
                        if (!name.isEmpty() && preset->findData(name) < 0)
                            preset->addItem(name, name);
                    }
                }
                const auto defaultName = response.value("default").toString();
                if (!defaultName.isEmpty())
                    preset->setItemText(0, QStringLiteral("Default (%1)").arg(defaultName));
                if (inlineFramesRequested && !supportsInlineSites && !renderDeferredCall())
                    requestSource();
            } else {
                syncMetadataConfig();
                const bool currentConfig = lookup->generation == metadataGeneration;
                const bool deferredSource = response.value("source_deferred").toBool();
                const bool returnedSource = lookup->key == lookup->fullKey || response.contains("source") || response.contains("caller_source");
                const bool cacheable = currentConfig && metadataStamp && error.isEmpty();
                const int cost = line.size() / 1024 + 4;
                const bool sharedCaller = currentConfig && !response.contains("caller_source") && !lookup->callerSource.frames.isEmpty();
                if (sharedCaller)
                    response.insert(QStringLiteral("caller_source"), lookup->callerSource.frames);
                if (cacheable) {
                    if (deferredSource || returnedSource)
                        argumentCache.insert(lookup->argumentsKey, new QJsonObject(argumentMetadata(response)));
                    if (!sharedCaller && !lookup->callerSourceKey.isEmpty() && response.contains("caller_source")) {
                        auto frames = response.value("caller_source").toArray();
                        if (!callSiteInlineFrames(frames).isEmpty())
                            callerSourceCache.insert(lookup->callerSourceKey, new CachedCallerSource{std::move(frames), cost}, cost);
                        else
                            callerSourceCache.remove(lookup->callerSourceKey);
                    }
                    if (returnedSource && (!response.value("source").toArray().isEmpty() ||
                        !response.value("caller_source").toArray().isEmpty() || !response.value("prototype").toString().isEmpty()))
                        metadataCache.insert(lookup->fullKey, new QJsonObject(response), cost + (sharedCaller ? lookup->callerSource.cost : 0));
                }
                if (lookup->selectionRevision == revision) {
                    if (!currentConfig) {
                        refresh();
                    } else if (!error.isEmpty() && !lookup->arguments.isEmpty() && !response.contains("prototype")) {
                        auto metadata = response;
                        for (auto field = lookup->arguments.begin(); field != lookup->arguments.end(); ++field)
                            metadata.insert(field.key(), field.value());
                        render(metadata, error);
                    } else {
                        sourceRequested |= returnedSource;
                        render(response, error);
                    }
                }
            }
            sendNext();
        }
    }

    void workerFailed(const QString &reason)
    {
        if (inlineLookup && inlineLookup->viewRevision == inlineViewRevision)
            inlineDiscoveryOffset = inlineDiscoverySites.size();
        const bool retryAfterInline = inlineLookup && pending;
        inlineLookup.reset();
        const bool currentCall = inFlight && inFlight->selectionRevision == revision;
        syncMetadataConfig();
        const bool staleConfig = currentCall && inFlight->generation != metadataGeneration;
        const bool retryPending = pending && inFlight && inFlight->id != 0 && !currentCall;
        const bool waiting = pending || currentCall;
        const auto arguments = currentCall && !staleConfig ? inFlight->arguments : QJsonObject{};
        inFlight.reset();
        timeout.stop();
        replaceLookupTimer.stop();
        stopWorker();
        if (staleConfig) {
            refresh();
            return;
        }
        if (retryPending || retryAfterInline) {
            ensureWorker();
            return;
        }
        pending.reset();
        if (waiting)
            render(arguments, reason);
    }

    void goTo(ssize_t row, bool preserveEventOrigin = false, QWidget *returnFocus = nullptr)
    {
        visitEvent(row, preserveEventOrigin, returnFocus);
    }

    void clearWakeRequests()
    {
        ++wakeMenuGeneration;
        restoreFollowedWakeTabs();
        selectedWakeRequests = {};
        laterWakeRequests.reset();
        wakeRequestPageStarts.clear();
        pendingContextScroll.reset();
        followedWakeRequest.reset();
        callContextHtml.clear();
        context->clear();
        wakeRequestsButton->hide();
    }

    void populateWakeRequests(QMenu *menu)
    {
        menu->clear();
        auto **rows = window->traceDataStore()->rows();
        const auto current = [this, entry = entryRow, generation = wakeMenuGeneration] {
            return !showingWait && entryRow == entry && wakeMenuGeneration == generation;
        };
        for (const auto &[row, target] : selectedWakeRequests.rows) {
            menu->addAction(QStringLiteral("Inspect wait · PID %1 · %2").arg(target).arg(traceTimestamp(rows[row]->ts)),
                            this, [this, current, row] {
                if (current())
                    inspectWakeWait(row);
            });
        }
        const bool more = selectedWakeRequests.nextAfter >= 0;
        if (!more && selectedWakeRequests.rows.size() == 1) {
            const auto row = selectedWakeRequests.rows.front().first;
            menu->addAction(QStringLiteral("Open wake request in Events"), this, [this, current, row] {
                if (current())
                    goTo(row, true, wakeRequestsButton);
            });
        } else if (more || !selectedWakeRequests.rows.empty()) {
            const auto label = more ? QStringLiteral("More requests in Context && Timing")
                                    : QStringLiteral("View requests in Context && Timing");
            menu->addAction(label, this, [this, current] {
                if (current()) {
                    overviewTabs->setCurrentWidget(context);
                    QTimer::singleShot(0, this, [this, current] {
                        if (current() && context->isVisible())
                            context->setFocus(Qt::OtherFocusReason);
                    });
                }
            });
        }
    }

#ifdef KS_HAS_TRACE_SLICE_EVENTS
    void browseEventInterval([[maybe_unused]] bool taskOnly)
    {
        const auto *data = window->traceDataStore();
        if (entryRow < 0 || entryRow >= data->size())
            return;
        eventButton->setFocus(Qt::OtherFocusReason);
#ifdef KS_HAS_TRACE_TASK_SLICE_EVENTS
        if (taskOnly) {
            const auto *entry = data->rows()[entryRow];
            window->visitTraceTaskSliceEvents(eventInterval.first, eventInterval.second, entry->stream_id, kshark_get_pid(entry));
            return;
        }
#endif
        window->visitTraceSliceEvents(eventInterval.first, eventInterval.second);
    }
#endif

    KsMainWindow *window;
    std::function<bool(ssize_t, ssize_t)> selectFrame;
    std::function<void()> fitSelection;
    std::function<void(ssize_t, bool, QWidget *)> visitEvent;
    std::function<WakeRequestLinks(ssize_t, ssize_t)> wakeRequests;
    std::function<void(ssize_t)> inspectWakeWait;
    quint64 wakeMenuGeneration = 0;
    WakeRequestLinks selectedWakeRequests;
    std::optional<WakeRequestLinks> laterWakeRequests;
    std::vector<ssize_t> wakeRequestPageStarts;
    std::optional<int> pendingContextScroll;
    std::optional<std::pair<ssize_t, int>> followedWakeRequest;
    std::optional<WakeRequestReading::OriginTabs> followedWakeOriginTabs;
    QString callContextHtml;
    std::vector<CallNavigation> stackTrail;
    std::optional<DirectCalls> directCalls;
    std::optional<CalleePageBuild> calleeBuild;
    QTimer calleeTimer;
    std::optional<StackPages> stackPages;
    std::optional<bool> detourReturn;
    WaitReading pendingWaitReading;
    std::variant<std::monostate, DeferredCall, DeferredWait> deferred;
    QFrame *header;
    QBoxLayout *headerBar, *metrics;
    QHBoxLayout *headerIdentity, *headerActions;
    SelectionTitleLabel *title;
    QLabel *contextBadge, *elapsedMetric, *taskMetric, *cpuMetric, *depthMetric, *emptyHint, *presetLabel, *returnValue;
    QWidget *summary;
    QSplitter *columns, *waitPane;
    QTabWidget *overviewTabs, *sourceTabs, *waitSummaryTabs, *waitEventTabs;
    WaitPhases *waitPhases;
    QWidget *phaseControls;
    QVBoxLayout *phaseStrip;
    QPushButton *beforeWake, *afterWake;
    DetailsActionButton *analyzeButton, *wakeRequestsButton;
    QToolButton *resumeCpuButton;
    QMenu *functionActions, *waitActions;
    QString blockedLocation;
    bool hasResumeCpuPhase = false;
    QTextBrowser *text, *context, *stack, *callees, *waitText, *waitEvents;
    QWidget *calleesPage, *calleeNavigation;
    QWidget *stackPage, *stackNavigation;
    QBoxLayout *stackNav;
    QToolButton *stackRange;
    QAction *outermostStack, *selectedStack;
    QPushButton *olderStack, *newerStack;
    QLabel *calleePageLabel;
    QPushButton *previousCallees, *nextCallees;
    SourcePreview source;
    SourceContent displayedSource;
    std::optional<quint64> retryGeneration;
    bool sourceRequested = false, inlineFramesRequested = false;
    std::optional<ArgumentContent> argumentContent;
    std::optional<CallContextDetails> pendingContext;
    std::optional<SourceContent> pendingSource;
    std::optional<SourceReading> pendingSourceReading;
    std::optional<InlineSourceTarget> inlineSourceTarget;
    SourceExcerpt activeSourceExcerpt;
    int displayedSourceRevision = -1;
    QString callSiteLocation, definitionLocation;
    QUrl callSiteUrl, definitionUrl, activeSourceUrl;
    QJsonArray inlineSourceFrames;
    std::pair<ssize_t, QJsonArray> resolvedInlineFrames{-1, {}};
    QList<QPair<ssize_t, QJsonArray>> knownInlineFrames;
    std::function<void()> inlineFramesChanged;
    std::function<void()> inlineSelectionChanged;
    QList<int> wideSizes, wideWaitSizes;
    int wideOverviewTab = 0;
    QWidget *lastFunctionPage = nullptr;
    bool adaptingLayout = false, preferWaitEvents = false;
    bool shortOverviewTabs = false;
    int regularReturnWidth;
    bool compactPadding = false, inlineSummary = false;
    QString fullTaskMetric, shortTaskMetric;
    QComboBox *preset;
    QToolButton *compactPreset;
    DetailsActionButton *eventButton, *locateButton, *callTreeButton;
    QToolButton *stackBack;
    QFont headingFont, compactTitleFont;
    QWidget *filterBanner = nullptr;
    QBoxLayout *filterLayout;
    QLabel *filterHint;
    QToolButton *showFiltered;
    QAction *entryAction, *returnAction;
    ssize_t entryRow = -1, returnRow = -1;
#ifdef KS_HAS_TRACE_SLICE_EVENTS
    std::pair<int64_t, int64_t> eventInterval{};
#endif
    QString name, recordedReturnAddress, callSite, printedArguments;
    QStringList arguments;
    ProcessGroup worker;
    QTimer timeout, replaceLookupTimer;
    bool stoppingWorker = false;
    bool havePresets = false, compactLayout = false, showingWait = false, showingWokenPhase = false;
    bool extraArgumentsExpanded = false, argumentsDirty = false;
    int revision = 0;
    std::optional<QJsonObject> pending;
    std::optional<MetadataLookup> inFlight;
    std::optional<InlineLookup> inlineLookup;
    QStringList inlineDiscoverySites;
    qsizetype inlineDiscoveryOffset = 0;
    bool supportsInlineSites = false;
    quint64 inlineViewRevision = 0, inlineConfigVersion = 0;
    QCache<QString, QJsonArray> inlineSiteCache{8192};
    QByteArray metadataConfig;
    std::optional<ConfigStamp> metadataStamp;
    quint64 metadataGeneration = 0;
    QCache<QByteArray, QJsonObject> metadataCache{4096};
    QCache<QByteArray, QJsonObject> argumentCache{512};
    QCache<QByteArray, CachedCallerSource> callerSourceCache{2048};
};
#endif

struct TaskChoice {
    QPair<int, int> key;
    QString name;
    bool hasCalls;
};

class TaskListModel : public QAbstractListModel {
public:
    explicit TaskListModel(QObject *parent) : QAbstractListModel(parent) {}

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : tasks.size(); }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || size_t(index.row()) >= tasks.size())
            return {};
        const auto &task = tasks[index.row()];
        switch (role) {
        case Qt::DisplayRole:
            return QStringLiteral("%1 · PID %2 · Stream %3").arg(task.name).arg(task.key.second).arg(task.key.first);
        case Qt::UserRole:
            return QVariantList{task.key.first, task.key.second};
        default:
            return {};
        }
    }

    void replace(std::vector<TaskChoice> choices)
    {
        beginResetModel();
        tasks = std::move(choices);
        endResetModel();
    }

    int rowForTask(const QPair<int, int> &key) const
    {
        const auto found = std::lower_bound(tasks.begin(), tasks.end(), key,
            [](const TaskChoice &task, const QPair<int, int> &candidate) { return task.key < candidate; });
        return found != tasks.end() && found->key == key ? int(found - tasks.begin()) : -1;
    }

    std::pair<int, int> rowsForStream(int stream) const
    {
        if (stream < 0)
            return {0, rowCount()};
        const auto first = std::lower_bound(tasks.cbegin(), tasks.cend(), stream,
            [](const TaskChoice &task, int id) { return task.key.first < id; });
        const auto last = std::upper_bound(first, tasks.cend(), stream,
            [](int id, const TaskChoice &task) { return id < task.key.first; });
        return {int(first - tasks.cbegin()), int(last - tasks.cbegin())};
    }

    const TaskChoice &choiceAt(int row) const { return tasks[row]; }

private:
    std::vector<TaskChoice> tasks;
};

class TaskMatchesModel : public QAbstractListModel {
public:
    TaskMatchesModel(const TaskListModel *tasks, QObject *parent) : QAbstractListModel(parent), tasks(tasks) {}

    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : range ? range->second - range->first : int(matches.size());
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid())
            return {};
        const int row = sourceRow(index.row());
        return row < 0 ? QVariant() : tasks->data(tasks->index(row, 0), role);
    }

    int sourceRow(int row) const
    {
        if (row < 0 || row >= rowCount())
            return -1;
        return range ? range->first + row : matches[row];
    }

    int rowForSource(int row) const
    {
        if (range)
            return row >= range->first && row < range->second ? row - range->first : -1;
        const auto found = std::lower_bound(matches.cbegin(), matches.cend(), row);
        return found != matches.cend() && *found == row ? int(found - matches.cbegin()) : -1;
    }

    void clear()
    {
        if (!configured)
            return;
        beginResetModel();
        configured = false;
        matches.clear();
        range = std::pair{0, 0};
        endResetModel();
    }

    void setQuery(const QString &query, bool functionEventsOnly, int streamId)
    {
        const auto trimmed = query.trimmed();
        if (configured && trimmed == name && functionEventsOnly == callsOnly && streamId == stream)
            return;
        beginResetModel();
        configured = true;
        name = trimmed;
        bool numeric;
        const int value = name.toInt(&numeric);
        pid = numeric && value > 0 ? value : -1;
        callsOnly = functionEventsOnly;
        stream = streamId;
        matches.clear();
        const auto [first, last] = tasks->rowsForStream(stream);
        range = std::pair{first, last};
        if (first != last && (callsOnly || !name.isEmpty())) {
            range.reset();
            const int firstStream = tasks->choiceAt(first).key.first;
            if (pid > 0 && firstStream == tasks->choiceAt(last - 1).key.first) {
                const int row = tasks->rowForTask({firstStream, pid});
                if (row >= 0 && (!callsOnly || tasks->choiceAt(row).hasCalls))
                    range = std::pair{row, row + 1};
            } else {
                for (int row = first; row < last; ++row) {
                    const auto &task = tasks->choiceAt(row);
                    if ((!callsOnly || task.hasCalls) &&
                        (pid > 0 ? task.key.second == pid : name.isEmpty() || task.name.contains(name, Qt::CaseInsensitive)))
                        matches.push_back(row);
                }
            }
        }
        endResetModel();
    }

    bool preferCurrentTask() const { return pid > 0 || name.isEmpty(); }

private:
    const TaskListModel *tasks;
    std::optional<std::pair<int, int>> range;
    std::vector<int> matches;
    QString name;
    int pid = -1, stream = -1;
    bool configured = false, callsOnly = false;
};

class TaskPicker : public QComboBox {
public:
    std::function<void()> choiceAccepted;

    explicit TaskPicker(QWidget *parent) : QComboBox(parent)
    {
        source = new TaskListModel(this);
        setModel(source);
        popup = new QFrame(this, Qt::Popup);
        popup->setObjectName(QStringLiteral("funcgraph-task-picker"));
        popup->setAccessibleName(QStringLiteral("Choose timeline task"));
        popup->setFrameShape(QFrame::StyledPanel);
        auto *layout = new QVBoxLayout(popup);
        layout->setContentsMargins(8, 8, 8, 8);
        search = new QLineEdit(popup);
        search->setObjectName(QStringLiteral("funcgraph-task-picker-query"));
        search->setAccessibleName(QStringLiteral("Filter timeline tasks"));
        search->setPlaceholderText(QStringLiteral("Task name or exact PID…"));
        search->setClearButtonEnabled(true);
        layout->addWidget(search);
        streams = new QComboBox(popup);
        streams->setObjectName(QStringLiteral("funcgraph-task-picker-streams"));
        streams->setAccessibleName(QStringLiteral("Filter tasks by recording stream"));
        streams->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        streams->setMinimumContentsLength(12);
        streams->hide();
        layout->addWidget(streams);
        auto *options = new QHBoxLayout;
        callsOnly = new QCheckBox(QStringLiteral("Function events only"), popup);
        callsOnly->setObjectName(QStringLiteral("funcgraph-task-picker-calls"));
        callsOnly->setToolTip(QStringLiteral("Show tasks with recorded function entry events"));
        summary = new QLabel(popup);
        summary->setObjectName(QStringLiteral("funcgraph-task-picker-summary"));
        summary->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        summary->setMinimumWidth(summary->fontMetrics().horizontalAdvance(QStringLiteral("No matching tasks")));
        options->addWidget(callsOnly);
        options->addStretch();
        options->addWidget(summary);
        layout->addLayout(options);
        list = new QListView(popup);
        list->setObjectName(QStringLiteral("funcgraph-task-picker-results"));
        list->setAccessibleName(QStringLiteral("Matching timeline tasks"));
        list->setEditTriggers(QAbstractItemView::NoEditTriggers);
        list->setUniformItemSizes(true);
        list->setSpacing(2);
        filter = new TaskMatchesModel(source, popup);
        list->setModel(filter);
        layout->addWidget(list, 1);
        for (auto *widget : {static_cast<QWidget *>(popup), static_cast<QWidget *>(search),
                            static_cast<QWidget *>(streams), static_cast<QWidget *>(callsOnly), static_cast<QWidget *>(list)})
            widget->installEventFilter(this);
        connect(search, &QLineEdit::textChanged, this, &TaskPicker::refilter);
        connect(callsOnly, &QCheckBox::toggled, this, &TaskPicker::refilter);
        connect(streams, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
            streams->setToolTip(streams->itemData(index, Qt::ToolTipRole).toString());
            refilter();
        });
        connect(list, &QListView::clicked, this, &TaskPicker::choose);
        connect(this, &QComboBox::currentTextChanged, this, &QWidget::setToolTip);
    }

    void setTasks(std::vector<TaskChoice> choices)
    {
        const QSignalBlocker blocker(streams);
        filter->clear();
        streams->clear();
        streams->addItem(QStringLiteral("All streams"), -1);
        streams->setToolTip({});
        if (!choices.empty() && choices.front().key.first != choices.back().key.first) {
            kshark_context *context = nullptr;
            kshark_instance(&context);
            for (auto entry = choices.cbegin(); entry != choices.cend();) {
                const int id = entry->key.first;
                auto *stream = context ? kshark_get_data_stream(context, id) : nullptr;
                const auto label = traceStreamLabel(id, stream);
                streams->addItem(label.title, id);
                streams->setItemData(streams->count() - 1, label.tooltip, Qt::ToolTipRole);
                entry = std::upper_bound(entry, choices.cend(), id,
                    [](int streamId, const TaskChoice &choice) { return streamId < choice.key.first; });
            }
        }
        streams->setVisible(streams->count() > 1);
        source->replace(std::move(choices));
    }

    int rowForTask(const QPair<int, int> &key) const { return source->rowForTask(key); }

    void resetCatalog()
    {
        hidePopup();
        setTasks({});
        search->clear();
        callsOnly->setChecked(false);
        setToolTip({});
    }

    void showPopup() override
    {
        showPopupNear(this);
    }

    void showPopupNear(QWidget *origin)
    {
        if (!count())
            return;
        const auto anchor = origin->mapToGlobal(QPoint(0, origin->height()));
        auto *display = QGuiApplication::screenAt(origin->mapToGlobal(origin->rect().center()));
        const auto screenBounds = (display ? display : origin->screen())->availableGeometry();
        const int popupWidth = std::min(screenBounds.width(), std::max(origin->width(), 410));
        const int popupHeight = std::min(screenBounds.height(), 350);
        const int left = qBound(screenBounds.left(), anchor.x(), screenBounds.right() - popupWidth + 1);
        const int idealTop = anchor.y() + popupHeight <= screenBounds.bottom() + 1 ? anchor.y()
            : anchor.y() - origin->height() - popupHeight;
        const int top = qBound(screenBounds.top(), idealTop, screenBounds.bottom() - popupHeight + 1);
        popup->setGeometry(left, top, popupWidth, popupHeight);
        {
            const QSignalBlocker blocker(search);
            search->clear();
        }
        refilter();
        popup->show();
        list->scrollTo(list->currentIndex());
        search->setFocus(Qt::PopupFocusReason);
    }

    void hidePopup() override
    {
        if (popup->isVisible())
            popup->hide();
        else
            QComboBox::hidePopup();
    }

    QSize minimumSizeHint() const override
    {
        QStyleOptionComboBox option;
        initStyleOption(&option);
        const QFontMetrics metrics(font());
        const auto field = style()->sizeFromContents(QStyle::CT_ComboBox, &option,
            QSize(metrics.horizontalAdvance(QStringLiteral("000000")), metrics.height()), this);
        const auto preferred = sizeHint();
        return {std::min(preferred.width(), field.width()), preferred.height()};
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QStyleOptionComboBox option;
        initStyleOption(&option);
        const int width = std::max(0, style()->subControlRect(QStyle::CC_ComboBox, &option,
            QStyle::SC_ComboBoxEditField, this).width() - 4);
        const auto metrics = fontMetrics();
        const int row = currentIndex();
        if (row >= 0 && row < source->rowCount() && metrics.horizontalAdvance(option.currentText) > width) {
            const auto &task = source->choiceAt(row);
            const auto stream = streams->count() > 1 ? QStringLiteral(" · S%1").arg(task.key.first) : QString();
            const auto pid = QString::number(task.key.second) + stream;
            auto identity = QStringLiteral("PID ") + pid;
            if (metrics.horizontalAdvance(identity) > width)
                identity = pid;
            const auto ellipsis = QStringLiteral("…");
            if (metrics.horizontalAdvance(identity) > width) {
                option.currentText = metrics.horizontalAdvance(ellipsis) <= width ? ellipsis : QString();
            } else {
                const auto separator = QStringLiteral(" · ");
                const int nameWidth = width - metrics.horizontalAdvance(separator + identity);
                const auto name = metrics.elidedText(task.name, Qt::ElideRight, std::max(0, nameWidth));
                option.currentText = !name.isEmpty() && name != ellipsis ? name + separator + identity : identity;
            }
        }
        QPainter painter(this);
        style()->drawComplexControl(QStyle::CC_ComboBox, &option, &painter, this);
        style()->drawControl(QStyle::CE_ComboBoxLabel, &option, &painter, this);
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == popup && event->type() == QEvent::Hide)
            QComboBox::hidePopup();
        if (event->type() == QEvent::KeyPress && popup->isVisible()) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Escape) {
                hidePopup();
                return true;
            }
            if ((object == search || object == list) && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
                choose(list->currentIndex());
                return true;
            }
            if (object == search && (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) && filter->rowCount()) {
                const int direction = key->key() == Qt::Key_Down ? 1 : -1;
                const int next = qBound(0, list->currentIndex().row() + direction, filter->rowCount() - 1);
                list->setCurrentIndex(filter->index(next, 0));
                return true;
            }
        }
        return QComboBox::eventFilter(object, event);
    }

private:
    void refilter()
    {
        if (!source->rowCount())
            return;
        filter->setQuery(search->text(), callsOnly->isChecked(), streams->currentData().toInt());
        const int matches = filter->rowCount();
        const auto active = filter->index(filter->rowForSource(currentIndex()), 0);
        const auto next = filter->preferCurrentTask() && active.isValid() ? active : filter->index(0, 0);
        list->setCurrentIndex(next);
        if (next.isValid())
            list->scrollTo(next);
        summary->setText(matches == 0 ? QStringLiteral("No matching tasks") : matches == 1 ? QStringLiteral("1 task")
                                                                                         : QStringLiteral("%1 tasks").arg(matches));
    }

    void choose(const QModelIndex &match)
    {
        const int index = filter->sourceRow(match.row());
        if (index < 0)
            return;
        hidePopup();
        setCurrentIndex(index);
        emit activated(index);
        if (choiceAccepted)
            choiceAccepted();
    }

    TaskListModel *source;
    QFrame *popup;
    QLineEdit *search;
    QComboBox *streams;
    QCheckBox *callsOnly;
    QLabel *summary;
    QListView *list;
    TaskMatchesModel *filter;
};

class ToolbarStatus : public QLabel {
public:
    explicit ToolbarStatus(QWidget *parent, Qt::TextElideMode elideMode = Qt::ElideRight)
        : QLabel(parent), elideMode(elideMode)
    {
        setTextFormat(Qt::PlainText);
        setMargin(4);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    }

    void setText(const QString &message, const QString &shortMessage = {})
    {
        compactText = shortMessage;
        QLabel::setText(message);
        setToolTip(message);
        update();
    }

    void setTextPainted(bool visible)
    {
        if (paintText != visible) {
            paintText = visible;
            update();
        }
    }

    QSize sizeHint() const override
    {
        return {fontMetrics().horizontalAdvance(QLatin1Char('M')) * 14, QLabel::sizeHint().height()};
    }

    QSize minimumSizeHint() const override { return {0, sizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (!paintText)
            return;
        QPainter painter(this);
        const auto available = contentsRect().adjusted(margin(), 0, -margin(), 0);
        const auto font = fontMetrics();
        const auto message = !compactText.isEmpty() && font.horizontalAdvance(text()) > available.width() ? compactText : text();
        const auto visible = font.elidedText(message, elideMode, available.width());
        style()->drawItemText(&painter, available, Qt::AlignVCenter | Qt::AlignLeft,
                              palette(), isEnabled(), visible, QPalette::WindowText);
    }

private:
    Qt::TextElideMode elideMode;
    QString compactText;
    bool paintText = true;
};

class SearchResultsModel : public QAbstractTableModel {
public:
    enum Column { Function, Time, Cpu, Depth, Endpoint, Duration, Count };
    using Cell = std::function<QVariant(size_t, int, bool)>;

    SearchResultsModel(Cell cell, QObject *parent) : QAbstractTableModel(parent), cell(std::move(cell)) {}

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : count; }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : Count; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        static constexpr const char *headers[] = {"Function", "Trace time", "CPU", "Depth", "Event", "Duration"};
        if (orientation != Qt::Horizontal || section < 0 || section >= Count)
            return {};
        if (role == Qt::DisplayRole) {
            if (waits && section == Function)
                return QString::fromLatin1("Blocked at");
            if (waits && section == Endpoint)
                return QString::fromLatin1("State at switch-out");
            return QString::fromLatin1(headers[section]);
        }
        if (section == Cpu && role == Qt::ToolTipRole)
            return QString::fromLatin1(waits ? "CPU of the switch-out event. Used by the Timeline CPU filter."
                : "CPU of the matched event. The Timeline CPU filter uses the call's entry CPU.");
        return {};
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= count)
            return {};
        if (role == Qt::DisplayRole)
            return cell(size_t(index.row()), index.column(), false);
        if (role == Qt::ToolTipRole && index.column() == Function) {
            const auto name = cell(size_t(index.row()), Function, true).toString();
            return name.isEmpty() ? QVariant() : QVariant(QStringLiteral("<qt>%1</qt>").arg(name.toHtmlEscaped()));
        }
        if (role == Qt::TextAlignmentRole && (index.column() == Cpu || index.column() == Depth))
            return int(Qt::AlignCenter);
        return {};
    }

    void setCount(size_t total)
    {
        const auto next = int(std::min(total, size_t(std::numeric_limits<int>::max())));
        if (count == next)
            return;
        beginResetModel();
        count = next;
        endResetModel();
    }

    void setWaits(bool enabled)
    {
        if (waits == enabled)
            return;
        waits = enabled;
        emit headerDataChanged(Qt::Horizontal, 0, Count - 1);
    }

    void resetOrder()
    {
        beginResetModel();
        endResetModel();
    }

private:
    Cell cell;
    int count = 0;
    bool waits = false;
};

struct GroupEntry {
    ssize_t row;
    int64_t start, end;
    int cpu;
    QString label;
    std::optional<size_t> wait;
    bool durationVerified = true;
};

class GroupListModel : public QAbstractTableModel {
public:
    enum Column { Label, Time, Duration, Cpu, Count };
    enum class Detail { Interval, Full };
    using Lookup = std::function<std::optional<GroupEntry>(size_t, Detail)>;

    explicit GroupListModel(QObject *parent) : QAbstractTableModel(parent) {}

    void reset(size_t total = 0, bool offCpu = false, Lookup next = {})
    {
        beginResetModel();
        count = int(std::min(total, size_t(std::numeric_limits<int>::max())));
        waits = offCpu;
        lookup = std::move(next);
        cachedRow = -1;
        cachedEntry.reset();
        endResetModel();
    }

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : count; }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : Count; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
            return {};
        switch (section) {
        case Label: return waits ? QStringLiteral("Wait phase") : QStringLiteral("Function");
        case Time: return QStringLiteral("Trace time");
        case Duration: return QStringLiteral("Duration");
        case Cpu: return QStringLiteral("CPU");
        default: return {};
        }
    }

    std::optional<GroupEntry> at(int row) const
    {
        if (row < 0 || row >= count)
            return std::nullopt;
        if (row != cachedRow) {
            cachedRow = row;
            cachedEntry = lookup(size_t(row), Detail::Full);
        }
        return cachedEntry;
    }

    std::optional<int64_t> durationAt(int row) const
    {
        if (row < 0 || row >= count)
            return std::nullopt;
        const auto entry = lookup(size_t(row), Detail::Interval);
        return entry && entry->durationVerified ? std::optional<int64_t>(entry->end - entry->start) : std::nullopt;
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid())
            return {};
        if (role == Qt::TextAlignmentRole && index.column() != Label)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        if (role != Qt::DisplayRole && role != Qt::ToolTipRole)
            return {};
        const auto entry = at(index.row());
        if (!entry)
            return {};
        if (role == Qt::ToolTipRole && index.column() == Duration && !entry->durationVerified)
            return QStringLiteral("This wait phase crosses CPUs without a verified common clock.");
        if (role == Qt::ToolTipRole)
            return index.column() == Label ? QVariant(QStringLiteral("<qt>%1</qt>").arg(entry->label.toHtmlEscaped())) : QVariant();
        switch (index.column()) {
        case Label: return entry->label;
        case Time: return traceTimestamp(entry->start);
        case Duration: return entry->durationVerified ? traceDuration(entry->end - entry->start) : QStringLiteral("Unverified");
        case Cpu: return entry->cpu;
        default: return {};
        }
    }

private:
    Lookup lookup;
    int count = 0;
    bool waits = false;
    mutable int cachedRow = -1;
    mutable std::optional<GroupEntry> cachedEntry;
};

enum class AnalysisRangeMark { Baseline, Current, EventBin };

QColor analysisRangeColor(const QPalette &palette, AnalysisRangeMark mark)
{
    const bool dark = palette.color(QPalette::Base).lightness() < 128;
    switch (mark) {
    case AnalysisRangeMark::Baseline: return dark ? QColor(208, 167, 251) : QColor(127, 79, 172);
    case AnalysisRangeMark::Current: return dark ? QColor(70, 201, 205) : QColor(20, 121, 129);
    case AnalysisRangeMark::EventBin: return dark ? QColor(255, 193, 104) : QColor(180, 92, 14);
    }
    return {};
}

class TraceOverview final : public QWidget {
public:
    using Range = std::pair<int64_t, int64_t>;
    using Navigate = std::function<void(Range)>;

    TraceOverview(KsMainWindow *window, QWidget *parent, Navigate navigate, QAction *pickRange, Navigate analyze)
        : QWidget(parent), window(window), graph(window->graphPtr()->glPtr()), navigate(std::move(navigate)),
          pickRange(pickRange), analyze(std::move(analyze))
    {
        setObjectName(QStringLiteral("funcgraph-trace-overview"));
        setAccessibleName(QStringLiteral("Whole trace overview"));
        setToolTip(QStringLiteral("Bars: recorded event density across all streams, not CPU utilization. Outline: visible time window. "
                                  "Click to center, drag to pan, Shift-drag to zoom, or right-click to select a range for Analysis. "
                                  "Arrow keys step; Home and End jump to either edge."));
        setAccessibleDescription(toolTip());
        setFixedHeight(fontMetrics().height() + 8);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::SizeHorCursor);
        connect(graph->model(), &QAbstractItemModel::modelReset, this, [this] {
            if (gesture)
                cancel();
            else
                update();
        });
        if (pickRange)
            connect(pickRange, &QAction::changed, this, [this] { if (!this->pickRange->isEnabled()) cancel(); });
        connect(window->traceDataStore(), &KsDataStore::updateWidgets, this, [this](KsDataStore *
#ifdef KS_HAS_DATA_UPDATE_KIND
                , KsDataStore::UpdateKind kind
#endif
                ) {
#ifdef KS_HAS_DATA_UPDATE_KIND
            if (kind == KsDataStore::UpdateKind::Visibility)
                return;
#endif
            activity.reset();
            cancel();
        });
        connect(window, &KsMainWindow::traceRowsLoading, this, [this] { activity.reset(); cancel(); });
        connect(window->traceMarkers(), &KsDualMarkerSM::markersChanged, this, qOverload<>(&QWidget::update));
    }

    void armAnalysis()
    {
        if (!isVisible() || !pickRange || !pickRange->isEnabled() || !extent() || window->graphPtr()->isBusy())
            return;
        cancel();
        setFocus(Qt::OtherFocusReason);
        picking = true;
        setCursor(Qt::CrossCursor);
        window->statusBar()->showMessage(pickPrompt());
        update();
    }

    void setAnalysisRanges(std::optional<Range> baseline, std::optional<Range> current)
    {
        if (baseline == this->baseline && current == this->current)
            return;
        this->baseline = baseline;
        this->current = current;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().color(QPalette::Base));
        const auto range = extent();
        const auto bar = ribbon();
        if (!range || bar.width() < 2)
            return;
        const auto accent = palette().color(QPalette::Highlight);
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(QRect(8, 0, std::max(0, bar.left() - 14), height()), Qt::AlignVCenter,
                         fontMetrics().elidedText(picking ? QStringLiteral("Select range") : QStringLiteral("Overview"),
                                                 Qt::ElideRight, std::max(0, bar.left() - 14)));
        painter.setPen(palette().color(QPalette::Mid));
        painter.setBrush(palette().color(QPalette::AlternateBase));
        painter.drawRect(bar.adjusted(0, 0, -1, -1));
        const auto active = windowBox(*range, picking ? view() : preview.value_or(view()), bar).adjusted(0, 0, -1, -1);
        QColor tint = accent;
        tint.setAlpha(55);
        painter.fillRect(active.adjusted(1, 1, 0, 0), tint);
        const auto chart = chartRect(bar);
        paintActivity(painter, chart, *range);
        if (preview && !picking) {
            painter.setPen(QPen(accent, 1, Qt::DashLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(windowBox(*range, view(), bar).adjusted(0, 0, -1, -1));
        }
        painter.setPen(accent);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(active);
        const auto baselineColor = analysisRangeColor(palette(), AnalysisRangeMark::Baseline);
        const auto currentColor = analysisRangeColor(palette(), AnalysisRangeMark::Current);
        const auto drawRange = [&](const Range &interval, int top, const QColor &color) {
            if (interval.second < range->first || interval.first > range->second)
                return;
            const int begin = timeColumn(interval.first, *range, bar), end = timeColumn(interval.second, *range, bar);
            painter.fillRect(begin, top, end - begin + 1, 2, color);
        };
        if (baseline)
            drawRange(*baseline, bar.top() - 3, baselineColor);
        if (current && current != baseline)
            drawRange(*current, bar.bottom() + 2, currentColor);
        if (preview && picking) {
            const int begin = timeColumn(preview->first, *range, bar), end = timeColumn(preview->second, *range, bar);
            auto color = currentColor;
            color.setAlpha(95);
            painter.fillRect(begin, bar.top(), end - begin + 1, bar.height(), color);
            painter.setPen(QPen(currentColor, 1, Qt::DashLine));
            painter.drawRect(QRect(begin, bar.top(), end - begin + 1, bar.height()).adjusted(0, 0, -1, -1));
        }
        const auto *rows = window->traceDataStore()->rows();
        auto *markers = window->traceMarkers();
        for (const auto *marker : {&markers->markerA(), &markers->markerB()}) {
            if (!marker->_isSet || marker->_pos < 0 || marker->_pos >= window->traceDataStore()->size())
                continue;
            const int column = timeColumn(rows[marker->_pos]->ts, *range, bar);
            painter.setPen(QPen(marker->_color.darker(145), 2));
            painter.drawLine(column, bar.top() - 2, column, bar.bottom() + 2);
        }
        if (hasFocus()) {
            painter.setPen(QPen(accent, 1, Qt::DotLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(rect().adjusted(1, 1, -2, -2));
        }
    }

    void contextMenuEvent(QContextMenuEvent *event) override
    {
        if (!pickRange || !extent())
            return QWidget::contextMenuEvent(event);
        cancel();
        QMenu menu(this);
        menu.addAction(pickRange);
        event->accept();
        menu.exec(event->globalPos());
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        const auto range = extent();
        const auto bar = ribbon();
        if (event->button() != Qt::LeftButton || !range || bar.width() < 2 ||
                !bar.adjusted(0, -4, 0, 4).contains(event->pos()) || window->graphPtr()->isBusy())
            return QWidget::mousePressEvent(event);
        const auto visible = view();
        const bool select = picking || event->modifiers() == Qt::ShiftModifier;
        const auto width = viewWidth(visible, *range);
        if (!select && width == range->second - range->first)
            return;
        const int column = event->pos().x();
        const auto offset = columnOffset(column, *range, bar);
        const bool anchored = windowBox(*range, visible, bar).contains(event->pos());
        const auto first = std::clamp(visible.first, range->first, range->second) - range->first;
        QToolTip::hideText();
        gesture = Gesture{column, select ? offset : anchored ? first - offset : -width / 2, select};
        previewAt(column, *range, bar);
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (const auto range = extent(); gesture && range && (event->buttons() & Qt::LeftButton)) {
            previewAt(event->pos().x(), *range, ribbon());
            event->accept();
        }
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (const auto range = extent(); gesture && range && event->button() == Qt::LeftButton) {
            previewAt(event->pos().x(), *range, ribbon());
            const auto bounds = preview;
            const bool submit = picking;
            if (!bounds && submit) {
                gesture.reset();
                event->accept();
                return;
            }
            cancel();
            if (bounds)
                (submit ? analyze : navigate)(*bounds);
            event->accept();
        }
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape && (picking || gesture)) {
            cancel();
            event->accept();
            return;
        }
        const auto range = extent();
        if (picking || !range || event->modifiers() != Qt::NoModifier || window->graphPtr()->isBusy())
            return QWidget::keyPressEvent(event);
        const auto visible = view();
        const auto width = viewWidth(visible, *range);
        const auto maxLeft = range->second - range->first - width;
        if (!maxLeft)
            return;
        const auto first = std::clamp(visible.first, range->first, range->second) - range->first;
        const auto step = std::max<int64_t>(1, width / 4);
        int64_t offset;
        switch (event->key()) {
        case Qt::Key_Home: offset = 0; break;
        case Qt::Key_End: offset = maxLeft; break;
        case Qt::Key_Left: offset = std::max<int64_t>(0, first - step); break;
        case Qt::Key_Right: offset = first + std::min(step, std::max<int64_t>(0, maxLeft - first)); break;
        default: return QWidget::keyPressEvent(event);
        }
        const auto left = range->first + std::min(offset, maxLeft);
        navigate({left, left + width});
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::Hide || ((event->type() == QEvent::Resize || event->type() == QEvent::UngrabMouse) && gesture) ||
                (event->type() == QEvent::FocusOut && picking))
            cancel();
        if (event->type() == QEvent::ToolTip && showActivityTooltip(static_cast<QHelpEvent *>(event)))
            return true;
        return QWidget::event(event);
    }

private:
    struct Gesture {
        int column;
        int64_t offset;
        bool select;
    };

    struct ActivityBucket {
        ssize_t count;
        double height = 0;
    };

    struct Activity {
        Range extent;
        kshark_entry **rows;
        ssize_t rowCount;
        QVector<ActivityBucket> buckets;
    };

    static QRect chartRect(const QRect &bar)
    {
        return bar.adjusted(1, 2, -1, -2);
    }

    static int64_t bucketBoundary(Range range, int index, int bins)
    {
        const auto span = range.second - range.first;
        return range.first + (span / bins * index + (span % bins) * index / bins);
    }

    const QVector<ActivityBucket> &activityBuckets(Range range, int columns)
    {
        const int bins = int(std::min<int64_t>(range.second - range.first, std::clamp(1 + (columns - 1) / 4, 1, 512)));
        const auto *data = window->traceDataStore();
        auto **rows = data->rows();
        const auto rowCount = data->size();
        if (activity && activity->extent == range && activity->rows == rows && activity->rowCount == rowCount &&
                activity->buckets.size() == bins)
            return activity->buckets;
        auto &buckets = activity.emplace(Activity{range, rows, rowCount, {}}).buckets;
        buckets.reserve(bins);
        kshark_entry *const *end = rows + rowCount;
        kshark_entry *const *first = rows;
        ssize_t peak = 0;
        for (int index = 0; index < bins; ++index) {
            const auto *next = index + 1 == bins ? end :
                std::lower_bound(first, end, bucketBoundary(range, index + 1, bins),
                                 [](const kshark_entry *entry, int64_t time) { return entry->ts < time; });
            const ssize_t count = next - first;
            buckets.append(ActivityBucket{count});
            peak = std::max(peak, count);
            first = next;
        }
        const double normalization = std::log1p(double(peak));
        for (auto &bucket : buckets)
            bucket.height = std::log1p(double(bucket.count)) / normalization;
        return buckets;
    }

    static int bucketColumn(const QRect &chart, int index, int bins)
    {
        return chart.left() + int(int64_t(chart.width()) * index / bins);
    }

    void paintActivity(QPainter &painter, const QRect &chart, Range range)
    {
        if (chart.isEmpty())
            return;
        const auto &buckets = activityBuckets(range, chart.width());
        QColor ink = palette().color(QPalette::Text);
        ink.setAlpha(140);
        for (int index = 0; index < buckets.size(); ++index) {
            if (!buckets[index].count)
                continue;
            const int left = bucketColumn(chart, index, buckets.size());
            const int width = bucketColumn(chart, index + 1, buckets.size()) - left;
            const int height = std::max(1, qRound(chart.height() * buckets[index].height));
            painter.fillRect(left, chart.bottom() - height + 1, width >= 3 ? width - 1 : width, height, ink);
        }
    }

    bool showActivityTooltip(QHelpEvent *event)
    {
        const auto range = extent();
        const auto bar = ribbon();
        const auto chart = chartRect(bar);
        if (!range || gesture || chart.isEmpty() || !bar.contains(event->pos()))
            return false;
        const auto &buckets = activityBuckets(*range, chart.width());
        const int bins = buckets.size();
        const auto column = int64_t(std::clamp(event->pos().x(), chart.left(), chart.right()) - chart.left());
        const int index = int(((column + 1) * bins - 1) / chart.width());
        const auto interval = QStringLiteral("%1 – %2").arg(traceTimestamp(bucketBoundary(*range, index, bins)),
                                                           traceTimestamp(bucketBoundary(*range, index + 1, bins)));
        QToolTip::showText(event->globalPos(), QStringLiteral("%L1 recorded events across all streams\n%2\nClick or drag to pan · Shift-drag to zoom")
                           .arg(qlonglong(buckets[index].count)).arg(interval), this, bar);
        return true;
    }

    Range view() const
    {
        const auto *histo = graph->model()->histo();
        return {histo->min, histo->max};
    }

    std::optional<Range> extent() const
    {
        const auto *data = window->traceDataStore();
        const auto *histo = graph->model()->histo();
        if (!data->size() || !histo->n_bins || histo->max <= histo->min)
            return {};
        const auto first = data->rows()[0]->ts, last = data->rows()[data->size() - 1]->ts;
        if (last <= first || uint64_t(last) - uint64_t(first) > uint64_t(std::numeric_limits<int64_t>::max()))
            return {};
        return Range{first, last};
    }

    QRect ribbon() const
    {
        const int left = mapFromGlobal(graph->mapToGlobal(QPoint(graph->timePlotLeft(), 0))).x();
        return QRect(left, 4, int(graph->model()->histo()->n_bins), height() - 8).intersected(rect());
    }

    static int64_t viewWidth(Range window, Range range)
    {
        return std::min<uint64_t>(uint64_t(window.second) - uint64_t(window.first), range.second - range.first);
    }

    static int timeColumn(int64_t time, Range range, const QRect &bar)
    {
        const auto offset = std::clamp(time, range.first, range.second) - range.first;
        return bar.left() + int((static_cast<long double>(offset) / (range.second - range.first)) * (bar.width() - 1) + .5L);
    }

    static int64_t columnOffset(int column, Range range, const QRect &bar)
    {
        if (bar.width() < 2)
            return 0;
        const auto pixel = uint64_t(std::clamp(column, bar.left(), bar.right()) - bar.left());
        const auto pixels = uint64_t(bar.width() - 1);
        const auto span = uint64_t(range.second - range.first);
        return span / pixels * pixel + (span % pixels) * pixel / pixels;
    }

    static QRect windowBox(Range extent, Range visible, const QRect &bar)
    {
        const int start = timeColumn(visible.first, extent, bar), end = timeColumn(visible.second, extent, bar);
        const int width = std::min(bar.width(), std::max(6, end - start + 1));
        const int left = std::clamp(start - (width - (end - start + 1)) / 2, bar.left(), bar.right() - width + 1);
        return {left, bar.top(), width, bar.height()};
    }

    void previewAt(int column, Range extent, const QRect &bar)
    {
        const auto offset = columnOffset(column, extent, bar);
        const auto bias = gesture->offset;
        if (gesture->select) {
            if (qAbs(std::clamp(column, bar.left(), bar.right()) - gesture->column) < QApplication::startDragDistance() || offset == bias)
                preview.reset();
            else
                preview = Range{extent.first + std::min(offset, bias), extent.first + std::max(offset, bias)};
        } else {
            const auto width = viewWidth(view(), extent);
            const auto limit = extent.second - extent.first - width;
            const auto shift = bias > 0 ? offset + std::min(bias, extent.second - extent.first - offset) : offset + bias;
            const auto left = extent.first + std::clamp(shift, int64_t(0), limit);
            preview = Range{left, left + width};
        }
        update();
    }

    void cancel()
    {
        gesture.reset();
        preview.reset();
        if (std::exchange(picking, false)) {
            setCursor(Qt::SizeHorCursor);
            if (window->statusBar()->currentMessage() == pickPrompt())
                window->statusBar()->clearMessage();
        }
        update();
    }

    static QString pickPrompt()
    {
        return QStringLiteral("Drag across the overview to analyze a range without zooming. Press Esc to cancel.");
    }

    KsMainWindow *window;
    KsGLWidget *graph;
    Navigate navigate;
    QAction *pickRange;
    Navigate analyze;
    bool picking = false;
    std::optional<Range> baseline, current;
    std::optional<Activity> activity;
    std::optional<Gesture> gesture;
    std::optional<Range> preview;
};

#ifdef KS_HAS_TRACE_DETAILS
class AnalysisRangeRuler final : public QWidget {
public:
    AnalysisRangeRuler(QWidget *ruler, KsGLWidget *graph) : QWidget(ruler), graph(graph)
    {
        setObjectName(QStringLiteral("funcgraph-analysis-ruler-ranges"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        ruler->installEventFilter(this);
        connect(graph->model(), &QAbstractItemModel::modelReset, this, [this] { update(); });
        reposition();
    }

    void setRanges(fg::RangeAnalysis::Ranges next)
    {
        ranges = next;
        setVisible(ranges.baseline || ranges.current || ranges.eventBin);
        update();
    }

    void setBinPreview(std::optional<fg::RangeAnalysis::Interval> interval)
    {
        if (binPreview == interval)
            return;
        binPreview = interval;
        update(0, 0, width(), 2);
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == parentWidget() && event->type() == QEvent::Resize)
            reposition();
        return QWidget::eventFilter(object, event);
    }

    void paintEvent(QPaintEvent *) override
    {
        const auto *histo = graph->model()->histo();
        if (!histo->n_bins || histo->bin_size <= 0 || graph->isEmpty())
            return;
        const int left = mapFromGlobal(graph->mapToGlobal(QPoint(graph->timePlotLeft(), 0))).x();
        QPainter painter(this);
        const auto paint = [&](const auto &interval, int top, const QColor &color, bool dashed = false) {
            if (!interval || interval->second < histo->min || interval->first > histo->max)
                return;
            const auto pixel = [&](int64_t timestamp) {
                return left + ksmodel_time_to_bin(histo, std::clamp(timestamp, histo->min, histo->max));
            };
            const auto begin = pixel(interval->first), end = pixel(interval->second);
            if (dashed) {
                painter.setPen(QPen(color, 2, Qt::DashLine, Qt::FlatCap));
                painter.drawLine(begin, top + 1, end + 1, top + 1);
            } else {
                painter.fillRect(QRect(begin, top, end - begin + 1, 2), color);
            }
        };
        paint(ranges.baseline, 6, analysisRangeColor(palette(), AnalysisRangeMark::Baseline));
        if (ranges.current != ranges.baseline)
            paint(ranges.current, 9, analysisRangeColor(palette(), AnalysisRangeMark::Current));
        const auto color = analysisRangeColor(palette(), AnalysisRangeMark::EventBin);
        paint(ranges.eventBin, 3, color);
        if (binPreview != ranges.eventBin)
            paint(binPreview, 0, color, true);
    }

private:
    void reposition()
    {
        const auto *ruler = parentWidget();
        const int height = 12;
        setGeometry(0, ruler->height() - height, ruler->width(), height);
    }

    KsGLWidget *graph;
    fg::RangeAnalysis::Ranges ranges;
    std::optional<fg::RangeAnalysis::Interval> binPreview;
};
#endif

class Timeline : public QObject {
    using SearchWindow = TraceRange;
    using ViewPosition = std::pair<SearchWindow, int>;
    struct ViewFilters { std::optional<int> cpuId, depthLimit; };
    struct ViewClock { int stream; int64_t offset; };
    struct ViewReturn {
        ViewPosition position;
        ViewFilters filters;
        QPointer<QWidget> focus;
        std::optional<ViewClock> clock;
    };
    struct Inspection {
        ssize_t eventRow, intervalRow;
        bool wait;
        SearchWindow range;
    };
#ifdef KS_HAS_TRACE_DETAILS
    struct InspectionReturn;
    using InspectionDetour = std::shared_ptr<const InspectionReturn>;
    struct InspectionReturn {
        Inspection inspection;
        ViewPosition view;
        QPair<int, int> task;
        DetailsReading reading;
        std::optional<ViewReturn> viewHistory;
        InspectionDetour previous;
    };
#endif
    enum class EventIntent { Inspect, InspectFromTree, Enclosing, EnclosingTree, Highlight, WakeCall, WakeWait, RestoreDetour };
    struct RowRange {
        ssize_t begin = 0, end = 0;

        void include(ssize_t row)
        {
            if (!end)
                begin = row;
            end = row + 1;
        }
    };
    struct EventInspection {
        ssize_t row;
        int taskPid;
        bool wait, fromEvents = false;
        QPointer<QWidget> origin, focus;
        EventIntent intent = EventIntent::Inspect;
        ssize_t callEntry = -1;
        ssize_t eventsSelectionAtRequest = -1;
#ifdef KS_HAS_RETURN_TO_EVENT
        EventReturn eventReturn;
#endif
#ifdef KS_HAS_EVENT_FIELDS_INSPECTION_STATUS
        QPointer<QDialog> fieldsReader;
        quint64 fieldsRevision = 0;
#endif
#ifdef KS_HAS_TRACE_DETAILS
        InspectionDetour detourOrigin = {};

        bool fromCallTree() const { return intent == EventIntent::InspectFromTree; }
        bool requiresOriginalSelection() const { return detourOrigin || fromCallTree(); }
#endif
    };

public:
    explicit Timeline(KsMainWindow *window) : QObject(window), window(window), graph(window->graphPtr()->glPtr())
    {
        setObjectName(QString::fromLatin1(timelineName));
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
        toolbarToggle = new QAction(QStringLiteral("FuncGraph"), this);
        toolbarToggle->setObjectName(QStringLiteral("funcgraph-timeline-toggle"));
        toolbarToggle->setCheckable(true);
        syncToolbarToggle();
        window->graphPtr()->addTimelineToolbarAction(toolbarToggle);
        connect(toolbarToggle, &QAction::triggered, this, &Timeline::toggle);
#endif
#ifdef KS_HAS_TRACE_DETAILS
        details = new FunctionDetails(window, displayPreferences, [this](ssize_t entry, ssize_t event) { return revealStackFrame(entry, event); },
                                      [this] { focusInspection(InspectionFocus::Locate); }, [this] { showFilteredInspection(); },
                                      [this](ssize_t row, bool wakeRequest) { inspectWaitCall(row, wakeRequest); },
                                      [this](bool focus) { returnFromDetour(focus); },
                                      [this](ssize_t row, ssize_t after) { return callWakeRequests(row, after); },
                                      [this](ssize_t row) { inspectWakeWait(row); },
                                      [this] { focusInspection(InspectionFocus::DetailsFit); },
                                      [this](bool woken) { return selectWaitPhase(woken); },
                                      [this](QWidget *focus) { analyzeInspectedInterval(focus); },
                                      [this](QWidget *focus) { analyzeInspectedResumeCpu(focus); },
                                      [this](ssize_t row, bool preserveEventOrigin, QWidget *returnFocus) {
                                          visitOriginalEvent(row, nullptr, false, preserveEventOrigin, returnFocus);
                                      },
                                      [this](QWidget *focus) { showInspectedCallTree(focus); },
                                      [this](const QString &symbol) { findFunction(symbol); },
                                      [this](const QString &location) { findBlockedLocation(location); });
#ifdef KS_HAS_TRACE_DETAILS_SESSION_PAGE
        window->addTraceDetailsTab(details, QString::fromLatin1("Selection Details"), QStringLiteral("selection"));
#else
        window->addTraceDetailsTab(details, QString::fromLatin1("Selection Details"));
#endif
        revealHiddenSelection = new QToolButton(window->statusBar());
        revealHiddenSelection->setObjectName(QStringLiteral("funcgraph-reveal-hidden-selection"));
        revealHiddenSelection->setText(QStringLiteral("Reveal hidden selection"));
        revealHiddenSelection->setAutoRaise(true);
        revealHiddenSelection->setFocusPolicy(Qt::StrongFocus);
        window->statusBar()->addPermanentWidget(revealHiddenSelection);
        revealHiddenSelection->hide();
        connect(revealHiddenSelection, &QToolButton::clicked, this, [this] {
            if (picked)
                showFilteredInspection();
        });
        centerOffscreenSelection = new QToolButton(window->statusBar());
        centerOffscreenSelection->setObjectName(QStringLiteral("funcgraph-center-offscreen-selection"));
        centerOffscreenSelection->setText(QStringLiteral("Bring selection into view"));
        centerOffscreenSelection->setToolTip(QStringLiteral("Bring the selected call or wait back into view without changing zoom or filters"));
        centerOffscreenSelection->setAutoRaise(true);
        centerOffscreenSelection->setFocusPolicy(Qt::StrongFocus);
        window->statusBar()->addPermanentWidget(centerOffscreenSelection);
        centerOffscreenSelection->hide();
        connect(centerOffscreenSelection, &QToolButton::clicked, this, [this] {
            if (selectionIsOffscreen())
                focusInspection(InspectionFocus::RevealOffscreen);
            updateOffscreenSelection();
        });
#endif
        controls = new QToolBar(QStringLiteral("FuncGraph Timeline"), window);
        controls->setObjectName(QStringLiteral("funcgraph-timeline-toolbar"));
        controls->setMovable(false);
        controls->setIconSize(QSize(16, 16));
        task = new TaskPicker(controls);
        task->choiceAccepted = [this] { focusChosenTask(); };
        task->setObjectName(QStringLiteral("funcgraph-timeline-task"));
        task->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        task->setMinimumContentsLength(22);
        task->setAccessibleName(QStringLiteral("Timeline task"));
        cpu = new QComboBox(controls);
        cpu->setObjectName(QStringLiteral("funcgraph-timeline-cpu"));
        cpu->setAccessibleName(QStringLiteral("Timeline entry CPU"));
        cpu->addItem(QStringLiteral("All CPUs"), -1);
        cpu->setEnabled(false);
        depth = new QComboBox(controls);
        depth->setObjectName(QStringLiteral("funcgraph-timeline-depth"));
        depth->setAccessibleName(QStringLiteral("Timeline call depth"));
        depth->setToolTip(QStringLiteral("Show all recorded call levels, or choose a compact view."));
        depth->addItem(QStringLiteral("All levels"), allLevels);
        for (int count : {1, 2, 4, 8, 12})
            depth->addItem(count == 1 ? QStringLiteral("1 level") : QStringLiteral("%1 levels").arg(count), count);
        color = new QComboBox(controls);
        color->setObjectName(QStringLiteral("funcgraph-timeline-color"));
        color->setAccessibleName(QStringLiteral("Timeline slice color"));
        color->addItem(QStringLiteral("Context"), ByContext);
        color->addItem(QStringLiteral("Function"), ByName);
        color->addItem(QStringLiteral("CPU"), ByCpu);
        color->setCurrentIndex(qMax(0, color->findData(displayPreferences.value(QStringLiteral("color"), ByContext).toInt())));
        color->setToolTip(QStringLiteral("Context colors: Task (blue), SoftIRQ (green), HardIRQ (orange), NMI (purple). "
                                        "Text calls without a context marker use function colors. Gray groups combine calls at this zoom level."));
        status = new ToolbarStatus(controls);
        status->setObjectName(QStringLiteral("funcgraph-timeline-status"));
        status->setMinimumWidth(32);
        taskLabelAction = controls->addWidget(new QLabel(QStringLiteral("Task: "), controls));
        controls->addWidget(task);
        controls->addWidget(cpu);
        auto *display = new QWidget(controls);
        auto *displayLayout = new QHBoxLayout(display);
        displayLayout->setContentsMargins(0, 0, 0, 0);
        displayLayout->setSpacing(0);
        displayCombos = new QWidget(display);
        auto *combos = new QHBoxLayout(displayCombos);
        combos->setContentsMargins(0, 0, 0, 0);
        combos->setSpacing(4);
        combos->addWidget(new QLabel(QStringLiteral("Call depth:"), displayCombos));
        combos->addWidget(depth);
        combos->addWidget(new QLabel(QStringLiteral("Color:"), displayCombos));
        combos->addWidget(color);
        displayLayout->addWidget(displayCombos);
        displayMenuButton = new QToolButton(display);
        displayMenuButton->setObjectName(QStringLiteral("funcgraph-timeline-view"));
        displayMenuButton->setText(QStringLiteral("View"));
        displayMenuButton->setAccessibleName(QStringLiteral("Timeline display settings"));
        displayMenuButton->setToolTip(QStringLiteral("Timeline display options, recording coverage, and HTML report"));
        displayMenuButton->setAutoRaise(true);
        displayMenuButton->setPopupMode(QToolButton::InstantPopup);
        auto *viewMenu = new QMenu(displayMenuButton);
        displayMenuButton->setMenu(viewMenu);
        displayLayout->addWidget(displayMenuButton);
        rescheduleMarkers = new QAction(QStringLiteral("Reschedule samples"), this);
        rescheduleMarkers->setObjectName(QStringLiteral("funcgraph-timeline-reschedule-samples"));
        rescheduleMarkers->setCheckable(true);
        rescheduleMarkers->setChecked(displayPreferences.value(QStringLiteral("reschedule"), false).toString() == QStringLiteral("true"));
        rescheduleMarkers->setToolTip(QStringLiteral("Amber marks: request sampled at entry (top left) or return (bottom right). Zoom into grouped calls to see them."));
#ifdef KS_HAS_TRACE_DETAILS
        showInlineFrames = new QAction(QStringLiteral("Inline frames"), this);
        showInlineFrames->setObjectName(QStringLiteral("funcgraph-timeline-inline-frames"));
        showInlineFrames->setCheckable(true);
        showInlineFrames->setEnabled(false);
        showInlineFrames->setShortcut(QKeySequence(Qt::Key_I));
        showInlineFrames->setShortcutContext(Qt::WidgetShortcut);
        showInlineFrames->setToolTip(QStringLiteral("Show inline frames in the visible timeline when debug info is available (I)."));
        graph->addAction(showInlineFrames);
        jumpInlineTracks = new QAction(QStringLiteral("Jump to inline tracks"), this);
        jumpInlineTracks->setObjectName(QStringLiteral("funcgraph-timeline-jump-inline"));
        jumpInlineTracks->setToolTip(QStringLiteral("Scroll to the selected or first resolved inline track without changing the time range."));
        jumpInlineTracks->setEnabled(false);
        connect(jumpInlineTracks, &QAction::triggered, this, &Timeline::scrollToInlineTracks);
        inlineDiscoveryTimer.setSingleShot(true);
        connect(&inlineDiscoveryTimer, &QTimer::timeout, this, &Timeline::discoverVisibleInlineSites);
        details->watchInlineFrames([this] {
            queueInlineLayout();
            queueInlineDiscovery();
        });
        details->watchInlineSelection([this] {
            if (!inlineSlices.empty())
                graph->QWidget::update();
            if (hoveredInlineFrame)
                inlineHighlight->update();
        });
        details->onRevealInlineTracks([this] { revealInlineTracksFromSource(); });
        connect(showInlineFrames, &QAction::toggled, this, [this](bool checked) {
            details->setInlineFramesRequested(checked);
            if (checked)
                queueInlineDiscovery();
            else
                clearInlineDiscovery();
            refreshInlineTrackLayout(checked);
        });
#endif
        auto *resetDisplay = new QAction(QStringLiteral("Reset display preferences"), this);
        resetDisplay->setObjectName(QStringLiteral("funcgraph-timeline-reset-display"));
        resetDisplay->setToolTip(QStringLiteral("Reset slice colors, reschedule marks and divider widths without changing filters or time range"));
        auto *coverage = new QAction(QStringLiteral("Recording coverage…"), this);
        coverage->setObjectName(QStringLiteral("funcgraph-timeline-coverage"));
        coverage->setToolTip(QStringLiteral("See which events were observed and why a track may be incomplete"));
        const auto showCoverage = [this] {
            if (!enabled || loading || !indexed)
                return;
            QMessageBox dialog(QMessageBox::Information, QStringLiteral("Recording coverage"), recordingCoverage(unpositionedTextLoss(stream)),
                               QMessageBox::Close, this->window);
            dialog.setObjectName(QStringLiteral("funcgraph-recording-coverage"));
            dialog.setTextFormat(Qt::PlainText);
            dialog.setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
            dialog.exec();
        };
        connect(coverage, &QAction::triggered, this, showCoverage);
        auto *goToDepth = new QAction(QStringLiteral("Go to call depth…"), this);
        goToDepth->setObjectName(QStringLiteral("funcgraph-timeline-go-to-depth"));
        goToDepth->setToolTip(QStringLiteral("Scroll to a recorded call depth without changing the time range or filters"));
        connect(goToDepth, &QAction::triggered, this, &Timeline::showDepthPicker);
        overviewAction = new QAction(QStringLiteral("Trace overview"), this);
        overviewAction->setObjectName(QStringLiteral("funcgraph-trace-overview-action"));
        overviewAction->setCheckable(true);
        overviewAction->setChecked(displayPreferences.value(QStringLiteral("traceOverview"), false).toBool());
        overviewAction->setToolTip(QStringLiteral("Show the visible window in the context of the whole trace"));
        connect(overviewAction, &QAction::toggled, this, [this](bool checked) {
            displayPreferences.schedule(QStringLiteral("traceOverview"), checked);
            syncTraceOverview();
        });
#ifdef KS_HAS_TRACE_DETAILS
        auto *centerSelection = new QAction(QStringLiteral("Center selection\tC"), this);
        centerSelection->setObjectName(QStringLiteral("funcgraph-timeline-center-selection"));
        centerSelection->setToolTip(QStringLiteral("Bring the selected call or wait into view without changing zoom or filters"));
        connect(centerSelection, &QAction::triggered, this, [this] { focusInspection(InspectionFocus::Center); });
#endif
        controls->addWidget(display);
        coverageButton = new QToolButton(controls);
        coverageButton->setObjectName(QStringLiteral("funcgraph-timeline-coverage-button"));
        coverageButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        coverageButton->setAutoRaise(true);
        coverageButton->setFocusPolicy(Qt::StrongFocus);
        coverageButtonAction = controls->addWidget(coverageButton);
        coverageButton->setIconSize(controls->iconSize());
        coverageButtonAction->setVisible(false);
        connect(coverageButton, &QToolButton::clicked, this, showCoverage);
        viewMenu->setToolTipsVisible(true);
        connect(viewMenu, &QMenu::aboutToShow, this, [this, viewMenu, resetDisplay, coverage, goToDepth
#ifdef KS_HAS_TRACE_DETAILS
                                                           , centerSelection
#endif
        ] {
            viewMenu->clear();
            if (returnView->isVisible()) {
                viewMenu->addAction(returnView);
                viewMenu->addSeparator();
            }
            const bool depthAvailable = canPickDepth();
#ifdef KS_HAS_TRACE_DETAILS
            const bool canCenter = picked && inspectionTrack() && !this->window->graphPtr()->isBusy();
            if (canCenter)
                viewMenu->addAction(centerSelection);
#else
            constexpr bool canCenter = false;
#endif
            if (depthAvailable)
                viewMenu->addAction(goToDepth);
            if (canCenter || depthAvailable)
                viewMenu->addSeparator();
            if (overview)
                viewMenu->addAction(overviewAction);
            viewMenu->addAction(reportAction);
            viewMenu->addSeparator();
            if (compactToolbar) {
                addViewOptions(viewMenu, QStringLiteral("Call depth"), depth);
                viewMenu->addSeparator();
                addViewOptions(viewMenu, QStringLiteral("Color by"), color);
                viewMenu->addSeparator();
            }
            viewMenu->addSection(QStringLiteral("Overlays"));
            viewMenu->addAction(rescheduleMarkers);
#ifdef KS_HAS_TRACE_DETAILS
            viewMenu->addAction(showInlineFrames);
            viewMenu->addAction(jumpInlineTracks);
#endif
            viewMenu->addSeparator();
            coverage->setEnabled(indexed && enabled && !loading);
            viewMenu->addAction(coverage);
            viewMenu->addAction(resetDisplay);
        });
        connect(resetDisplay, &QAction::triggered, this, [this] {
            displayPreferences.reset();
            const QSignalBlocker blockColor(color), blockOverlay(rescheduleMarkers), blockOverview(overviewAction);
            color->setCurrentIndex(color->findData(ByContext));
            rescheduleMarkers->setChecked(false);
            overviewAction->setChecked(false);
            syncTraceOverview();
#ifdef KS_HAS_TRACE_DETAILS
            showInlineFrames->setChecked(false);
            details->resetColumnLayout();
#endif
            graph->update();
        });
        connect(color, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
            displayPreferences.schedule(QStringLiteral("color"), color->currentData());
        });
        connect(rescheduleMarkers, &QAction::toggled, this, [this](bool checked) {
            displayPreferences.schedule(QStringLiteral("reschedule"), checked);
        });
        connect(rescheduleMarkers, &QAction::toggled, graph, qOverload<>(&QWidget::update));
        controls->addSeparator();
        findAction = controls->addAction(QStringLiteral("Find"));
        findAction->setObjectName(QStringLiteral("funcgraph-timeline-find"));
        window->graphPtr()->addAction(findAction);
        findAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        findAction->setShortcut(QKeySequence::Find);
        findAction->setToolTip(QStringLiteral("Find calls, reschedule events or Off-CPU waits in this task (Ctrl+F)"));
        findAction->setEnabled(false);
#ifdef KS_HAS_COMMAND_PALETTE
        window->registerPaletteCommand(findAction, QStringLiteral("Timeline"),
            QStringLiteral("search function wait off-cpu 查找 函数 等待"), QStringLiteral("Find calls and waits…"));
#endif
#ifdef KS_HAS_TRACE_DETAILS
        analyzeRange = controls->addAction(QStringLiteral("Analyze range"));
        analyzeRange->setObjectName(QStringLiteral("funcgraph-timeline-analyze-range"));
        analyzeRange->setToolTip(QStringLiteral("Summarize the visible time range for this task. Shift-drag on the timeline to choose what to do with a custom range."));
        analyzeRange->setEnabled(false);
#ifdef KS_HAS_COMMAND_PALETTE
        window->registerPaletteCommand(analyzeRange, QStringLiteral("Analysis"),
            QStringLiteral("summarize duration calls waits viewport 区间 统计 分析"), QStringLiteral("Analyze visible timeline range"));
#endif
        auto *rangeMenu = new QMenu(controls);
        auto *pickRange = rangeMenu->addAction(QStringLiteral("Select on timeline…"));
        pickRange->setObjectName(QStringLiteral("funcgraph-timeline-pick-range"));
        pickOverviewRange = rangeMenu->addAction(QStringLiteral("Select on overview…"));
        pickOverviewRange->setObjectName(QStringLiteral("funcgraph-overview-pick-range"));
        pickOverviewRange->setEnabled(false);
        connect(analyzeRange, &QAction::changed, pickOverviewRange, [this] {
            pickOverviewRange->setEnabled(analyzeRange->isEnabled());
        });
        connect(pickOverviewRange, &QAction::triggered, this, [this] {
            if (!this->overview || !enabled || !indexed || loading || this->window->graphPtr()->isBusy())
                return;
            cancelRangeDrag();
            overviewAction->setChecked(true);
            this->overview->armAnalysis();
        });
        auto *eventTypes = rangeMenu->addAction(QStringLiteral("Analyze event types"));
        eventTypes->setObjectName(QStringLiteral("funcgraph-timeline-analyze-events"));
        auto *overview = rangeMenu->addAction(QStringLiteral("Range overview"));
        overview->setObjectName(QStringLiteral("funcgraph-timeline-analyze-overview"));
        rangeMenu->addSeparator();
        zoomCurrentRange = rangeMenu->addAction(QStringLiteral("Zoom to current range"));
        zoomCurrentRange->setObjectName(QStringLiteral("funcgraph-analysis-zoom-current"));
        zoomBaselineRange = rangeMenu->addAction(QStringLiteral("Zoom to baseline"));
        zoomBaselineRange->setObjectName(QStringLiteral("funcgraph-analysis-zoom-baseline"));
        zoomBothRanges = rangeMenu->addAction(QStringLiteral("Zoom to both ranges"));
        zoomBothRanges->setObjectName(QStringLiteral("funcgraph-analysis-zoom-both"));
        for (auto *action : {zoomCurrentRange, zoomBaselineRange, zoomBothRanges})
            action->setEnabled(false);
        connect(zoomCurrentRange, &QAction::triggered, this, [this] { zoomAnalysisRange(analysisRanges.current); });
        connect(zoomBaselineRange, &QAction::triggered, this, [this] { zoomAnalysisRange(analysisRanges.baseline); });
        connect(zoomBothRanges, &QAction::triggered, this, [this] {
            const auto &base = analysisRanges.baseline;
            const auto &current = analysisRanges.current;
            if (base && current)
                zoomAnalysisRange(SearchWindow{std::min(base->first, current->first), std::max(base->second, current->second)});
        });
        analyzeRange->setMenu(rangeMenu);
        if (auto *analyzeButton = qobject_cast<QToolButton *>(controls->widgetForAction(analyzeRange))) {
            analyzeButton->setPopupMode(QToolButton::MenuButtonPopup);
            analyzeButton->setAccessibleName(analyzeRange->text());
        }
        connect(pickRange, &QAction::triggered, this, [this] {
            if (!enabled || !indexed || loading || this->window->graphPtr()->isBusy())
                return;
            graph->setFocus(Qt::OtherFocusReason);
            rangePickArmed = true;
            graph->setCursor(Qt::CrossCursor);
            this->window->statusBar()->showMessage(rangePickPrompt());
        });
        connect(analyzeRange, &QAction::triggered, this, [this] {
            if (!enabled || !indexed || loading || this->window->graphPtr()->isBusy())
                return;
            showRangeAnalysis();
            rangeAnalysis->analyzeViewport(preferredRangeMetric());
        });
        connect(eventTypes, &QAction::triggered, this, [this] {
            if (!enabled || !indexed || loading || this->window->graphPtr()->isBusy())
                return;
            showRangeAnalysis();
            rangeAnalysis->analyzeViewport(fg::RangeAnalysis::Metric::Events);
        });
        connect(overview, &QAction::triggered, this, [this] {
            if (!enabled || !indexed || loading || this->window->graphPtr()->isBusy())
                return;
            showRangeAnalysis();
            rangeAnalysis->analyzeViewport(fg::RangeAnalysis::Metric::Overview);
        });
#endif
        reportAction = new QAction(controls->style()->standardIcon(QStyle::SP_FileDialogDetailedView),
                                   QStringLiteral("HTML report…"), this);
        reportAction->setObjectName(QStringLiteral("funcgraph-timeline-html-report"));
        reportAction->setToolTip(QStringLiteral("Open an HTML report for this task and time window"));
        reportAction->setEnabled(false);
#ifdef KS_HAS_COMMAND_PALETTE
        window->registerPaletteCommand(reportAction, QStringLiteral("Timeline"), QStringLiteral("web export html 网页 报告"));
#endif
        reportButton = new QToolButton(controls);
        reportButton->setObjectName(QStringLiteral("funcgraph-timeline-html-report-button"));
        reportButton->setDefaultAction(reportAction);
        reportButton->setAutoRaise(true);
        reportButton->setFocusPolicy(Qt::StrongFocus);
        reportButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        reportButtonAction = controls->addWidget(reportButton);
        reportButton->setIconSize(controls->iconSize());
        connect(reportAction, &QAction::triggered, this, [this] {
            if (!enabled || loading || !indexed)
                return;
            const auto *histo = graph->model()->histo();
            std::optional<TimelineReportScope::Entry> focus;
            std::optional<TimelineReportScope::Wait> waitFocus;
            const auto *data = this->window->traceDataStore();
            const auto source = catalogStreams.find(stream);
            const bool raw = source != catalogStreams.end() && source->second.events.tep;
            const auto rawIdentity = [&](ssize_t row) -> std::optional<TimelineReportScope::Entry> {
                if (row < 0 || row >= data->size())
                    return {};
                const auto *entry = data->rows()[row];
                if (entry->stream_id != stream || entry->offset < 0)
                    return {};
                return TimelineReportScope::Entry{entry->cpu, entry->offset};
            };
            if (raw && picked && lastInspection && lastInspection->eventRow == selected) {
                const auto row = lastInspection->intervalRow;
                if (lastInspection->wait) {
                    if (const auto *wait = waitAt(row)) {
                        const bool runnable = isWokenPhase(*wait, selected);
                        const auto reportWake = wait->wake >= 0 ? wait->wake : wait->waking;
                        const auto out = rawIdentity(wait->out), resume = rawIdentity(wait->in), wake = rawIdentity(reportWake);
                        if (out && resume && (reportWake < 0 || wake))
                            waitFocus = TimelineReportScope::Wait{*out, *resume, wake, runnable};
                    }
                } else if (callAt(calls, row) && (focus = rawIdentity(row)) && data->rows()[row]->pid != pid) {
                    focus.reset();
                }
            }
            const auto mode = color->currentData().toInt();
            const auto reportColor = mode == ByCpu ? QStringLiteral("cpu") :
                                     mode == ByName ? QStringLiteral("function") : QStringLiteral("context");
            const int visibleLevels = levels();
            const int reportDepth = visibleLevels > 0 && visibleLevels < int(lanes.size())
                ? lanes[visibleLevels - 1].first : -1;
            analyzeTimeline(this->window, {stream, pid, {histo->min, histo->max}, markerSearchWindow(), focus, reportColor,
                                           cpu->currentData().toInt(), reportDepth, waitFocus});
        });
        returnView = new QAction(controls->style()->standardIcon(QStyle::SP_ArrowBack), QStringLiteral("Back to view"), this);
        returnView->setObjectName(QStringLiteral("funcgraph-timeline-return-view"));
        returnView->setShortcut(QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_Left));
        returnView->setShortcutContext(Qt::WindowShortcut);
        updateReturnViewHint();
        returnView->setEnabled(false);
        returnView->setVisible(false);
        window->addAction(returnView);
#ifdef KS_HAS_LABELED_TIMELINE_ACTION
        window->graphPtr()->addLabeledTimelineToolbarAction(returnView);
#elif defined(KS_HAS_TIMELINE_TOOLBAR_EXTENSION)
        window->graphPtr()->addTimelineToolbarAction(returnView);
#else
        controls->addAction(returnView);
        returnViewButton = qobject_cast<QToolButton *>(controls->widgetForAction(returnView));
        if (returnViewButton)
            returnViewButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
#endif
        connect(returnView, &QAction::triggered, this, &Timeline::restoreView);
        indexStatusAction = controls->addWidget(status);
        window->addToolBar(Qt::TopToolBarArea, controls);
        controls->hide();
        controls->toggleViewAction()->setVisible(false);
        controls->installEventFilter(this);
        createSearchBar();

        graph->installEventFilter(this);
#ifdef KS_HAS_TRACE_DETAILS
        for (const auto &key : {QKeySequence(Qt::SHIFT | Qt::Key_F10), QKeySequence(Qt::Key_Menu)}) {
            auto *shortcut = new QShortcut(key, graph, this, &Timeline::showSelectedSliceMenu, Qt::WidgetShortcut);
            shortcut->setAutoRepeat(false);
        }
#endif
        auto *scroll = window->graphPtr()->findChild<QScrollArea *>();
        if (scroll && scroll->widget() && (scroll->widget() == graph || scroll->widget()->isAncestorOf(graph))) {
            timelineScroll = scroll->verticalScrollBar();
            timelineViewport = scroll->viewport();
            timelineViewport->installEventFilter(this);
            connect(timelineScroll, &QScrollBar::valueChanged, this, [this] {
                hideTimelineTooltip();
#ifdef KS_HAS_TRACE_DETAILS
                updateInlineHighlight({});
#endif
                viewportAnchoredLane.reset();
                ++interactionRevision;
                dismissTimelineMenus();
                refreshVisibleTracks();
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
                if (graphHoverPoint)
                    updateTimelineEventHover();
#endif
            });
        }
        {
            indexBanner = new QFrame(timelineViewport ? timelineViewport : graph);
            indexBanner->setObjectName(QStringLiteral("funcgraph-timeline-index-banner"));
            indexBanner->setStyleSheet(QStringLiteral("QFrame#funcgraph-timeline-index-banner {"
                " background: palette(base); border: 1px solid palette(mid); border-radius: 4px; }"));
            auto *bannerLayout = new QHBoxLayout(indexBanner);
            bannerLayout->setContentsMargins(8, 3, 8, 3);
            indexNotice = new QLabel(indexBanner);
            indexNotice->setObjectName(QStringLiteral("funcgraph-timeline-index-notice"));
            indexNotice->setTextFormat(Qt::PlainText);
            indexNotice->setWordWrap(true);
            indexNotice->setAlignment(Qt::AlignCenter);
            indexNotice->setAttribute(Qt::WA_TransparentForMouseEvents);
            bannerLayout->addWidget(indexNotice, 1);
            auto *progressActions = new QHBoxLayout;
            bannerLayout->addLayout(progressActions);
            switchIndexTask = new QPushButton(QStringLiteral("Switch task…"), indexBanner);
            switchIndexTask->setObjectName(QStringLiteral("funcgraph-timeline-switch-index-task"));
            switchIndexTask->setToolTip(QStringLiteral("Choose another timeline task without changing the visible time range"));
            connect(switchIndexTask, &QPushButton::clicked, this, [this] { task->showPopupNear(switchIndexTask); });
            progressActions->addWidget(switchIndexTask);
            cancelIndexing = new QPushButton(QStringLiteral("Cancel"), indexBanner);
            cancelIndexing->setObjectName(QStringLiteral("funcgraph-timeline-cancel-indexing"));
            cancelIndexing->setAccessibleName(QStringLiteral("Cancel FuncGraph timeline preparation"));
            cancelIndexing->setToolTip(QStringLiteral("Stop preparing this task and close the FuncGraph Timeline"));
            progressActions->addWidget(cancelIndexing);
            connect(cancelIndexing, &QPushButton::clicked, this, [this] {
                close();
                graph->setFocus(Qt::OtherFocusReason);
            });
            emptyTaskAction = new QPushButton(indexBanner);
            emptyTaskAction->setObjectName(QStringLiteral("funcgraph-timeline-empty-task-action"));
            bannerLayout->addWidget(emptyTaskAction, 0, Qt::AlignHCenter);
            connect(emptyTaskAction, &QPushButton::clicked, this, [this] {
                const int target = suggestedEmptyTask();
                if (target < 0) {
                    task->showPopupNear(emptyTaskAction);
                    return;
                }
                graph->setFocus(Qt::OtherFocusReason);
                task->setCurrentIndex(target);
            });
            indexBanner->hide();
            indexNoticeDelay.setSingleShot(true);
            indexNoticeDelay.setInterval(120);
            connect(&indexNoticeDelay, &QTimer::timeout, this, &Timeline::showIndexNotice);
#ifdef KS_HAS_TIMELINE_NOTICE_ANCHOR
            connect(window->graphPtr(), &KsTraceGraph::timelineNoticeAnchorChanged, this, [this] {
                if (indexNoticeActive && (noticeUsesPlaceholder() || !indexBanner->isHidden()))
                    showIndexNotice();
            });
#endif
        }
#ifdef KS_HAS_TRACE_DETAILS
        inlineHighlight = new QWidget(timelineViewport ? timelineViewport : graph);
        inlineHighlight->setObjectName(QStringLiteral("funcgraph-inline-highlight"));
        inlineHighlight->setAttribute(Qt::WA_TransparentForMouseEvents);
        inlineHighlight->installEventFilter(this);
        inlineHighlight->hide();
#endif
        eventSliceHighlight = new QFrame(timelineViewport ? timelineViewport : graph);
        eventSliceHighlight->setObjectName(QStringLiteral("funcgraph-event-slice-highlight"));
        eventSliceHighlight->setAttribute(Qt::WA_TransparentForMouseEvents);
        eventSliceHighlight->setStyleSheet(QStringLiteral("QFrame { border: 1px solid #263c54; background: transparent; }"));
        eventSliceHighlight->hide();
        hoverLine = new QWidget(timelineViewport ? timelineViewport : graph);
        hoverLine->setObjectName(QStringLiteral("funcgraph-timeline-hover-line"));
        hoverLine->setAttribute(Qt::WA_TransparentForMouseEvents);
        hoverLine->setStyleSheet(QStringLiteral("background: #526576;"));
        hoverLine->hide();
        hoverRuler = window->graphPtr()->findChild<QWidget *>(QStringLiteral("trace-time-ruler"));
        if (hoverRuler) {
            hoverReadout = new QLabel(hoverRuler);
            hoverReadout->setObjectName(QStringLiteral("funcgraph-timeline-cursor-time"));
            hoverReadout->setAccessibleName(QStringLiteral("Cursor time"));
            hoverReadout->setAttribute(Qt::WA_TransparentForMouseEvents);
            hoverReadout->setStyleSheet(QStringLiteral("background: #43566b; color: white; border-radius: 3px; padding: 1px 6px;"));
            hoverReadout->hide();
            hoverRuler->setMouseTracking(true);
            hoverRuler->installEventFilter(this);
            setupTraceOverview();
        }
        connect(graph, &KsGLWidget::paintTaskExtension, this, [this](QPainter *painter, const QRect &plot) {
            paint(painter, plot);
            if (eventSliceHoverRow >= 0 || callTreeHoverRow >= 0)
                updateListSliceHighlight();
#ifdef KS_HAS_TRACE_DETAILS
            paintInlineTracks(painter, plot);
#endif
            paintWaitFlow(painter, plot);
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
            if (graphHoverPoint) {
#ifndef KS_HAS_DENSE_CPU_EVENT_HOVER
                updateTimelineEventHover();
#endif
#ifdef KS_HAS_TRACE_DETAILS
                updateInlineHighlight(timelineHoverPoint());
#endif
            }
#endif
        });
#if defined(KS_HAS_TIMELINE_EVENT_HOVER) && defined(KS_HAS_DENSE_CPU_EVENT_HOVER)
        connect(graph, &KsGLWidget::timelinePainted, this, [this] {
            if (graphHoverPoint)
                updateTimelineEventHover();
        });
#endif
#ifdef KS_HAS_TIMELINE_OVERLAY
        connect(graph, &KsGLWidget::prepareTimelineOverlay, this, &Timeline::paintWaitCpuLinks);
#endif
        connect(graph->model(), &QAbstractItemModel::modelReset, this, [this] {
            invalidateHits();
#ifdef KS_HAS_TRACE_DETAILS
            if (rangeActions)
                rangeActions->close();
            cancelRangeDrag();
            updateOffscreenSelection();
            queueInlineDiscovery();
#endif
            if (callTreeHoverRow >= 0)
                updateCallTreeHover();
            else if (hasEventPointer())
                updateEventHover();
            else if (hoverColumn >= 0)
                updateHover(hoverColumn);
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
            if (graphHoverPoint)
                updateTimelineEventHover();
#endif
        });
#if defined(KS_HAS_TIMELINE_SELECTION_FIT) && defined(KS_HAS_TRACE_DETAILS)
        connect(graph, &KsGLWidget::fitTimelineSelection, this, [this](bool &handled) {
            if (!handled)
                handled = focusInspection(InspectionFocus::TimelineFit);
        }, Qt::DirectConnection);
#endif
        connect(window->graphPtr(), &KsTraceGraph::prepareTaskContextMenu, this,
            [this](QMenu *menu, int streamId, int pid) {
                menu->addAction(isCurrent(streamId, pid) ? QStringLiteral("Collapse FuncGraph Timeline")
                                                        : QStringLiteral("Expand FuncGraph Timeline"),
                    this, [this, streamId, pid] {
                        if (isCurrent(streamId, pid))
                            close();
                        else
                            open(streamId, pid);
                    });
            });
#ifdef KS_HAS_TASK_FINDER_ANALYSIS
        connect(window->graphPtr(), &KsTraceGraph::openTaskAnalysisRequested, this,
            [this](int streamId, int taskId) {
                auto *host = this->window->graphPtr();
                if (loading || host->isBusy())
                    return;
                if (isCurrent(streamId, taskId)) {
                    if (tracksAvailable())
                        host->scrollToTaskExtension();
                    return;
                }
                if (catalogReady && task->rowForTask(qMakePair(streamId, taskId)) < 0) {
                    showMissingAnalysisTask();
                    return;
                }
                open(streamId, taskId, {}, TaskTarget::Exact);
            });
#endif
        auto select = [this](ssize_t row) {
            if (loading || reorderingRows)
                return;
            viewportAnchoredLane.reset();
#ifdef KS_HAS_TRACE_DETAILS
            pendingFollowRow.reset();
            if (row < 0)
                pendingEvent.reset();
#endif
#ifdef KS_HAS_SESSION_EXTENSIONS
            if (sessionInspection && row != sessionInspection->eventRow)
                sessionInspection->highlighted = false;
#endif
            if (picked && !sameInspectedPhase(row))
                clearPicked();
            selectionCleared = row < 0;
            selected = row;
            resetSearchPosition();
            graph->QWidget::update();
        };
        auto browseEvent = [this, select](size_t row, [[maybe_unused]] bool revealLane) {
            if (loading || reorderingRows)
                return;
#ifdef KS_HAS_TRACE_DETAILS
            if (pendingEvent && ((pendingEvent->fromEvents && pendingEvent->row != ssize_t(row)) ||
                                 (pendingEvent->requiresOriginalSelection() && pendingEvent->eventsSelectionAtRequest != ssize_t(row))))
                pendingEvent.reset();
#endif
            select(row);
#ifdef KS_HAS_TRACE_DETAILS
            followEvent(row, revealLane);
#endif
        };
        connect(window, &KsMainWindow::traceRowRevealed, this, [this, browseEvent, select](size_t row) {
            if (publishingSelection)
                select(row);
            else
                browseEvent(row, false);
        });
#ifdef KS_HAS_EVENT_CLEAR_SELECTION
        connect(window->viewPtr(), &KsTraceViewer::eventSelectionCleared, this, [select] { select(-1); });
#endif
#ifdef KS_HAS_TRACE_DETAILS_ROW_RETURN
        connect(window, &KsMainWindow::traceRowRestored, this, [browseEvent](size_t row) { browseEvent(row, false); });
#endif
#ifdef KS_HAS_EVENT_BROWSE_SELECTION
        connect(window->viewPtr(), &KsTraceViewer::eventBrowsed, this, browseEvent);
#else
        connect(window->viewPtr(), &KsTraceViewer::select, this, [browseEvent](size_t row) { browseEvent(row, true); });
#endif
        auto *eventTable = window->viewPtr()->eventTable();
#ifdef KS_HAS_EVENT_POINTER_HOVER
        connect(eventTable, &KsTableView::pointerHoverChanged, this, [this] {
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
            clearTimelineEventHover();
#endif
            updateEventHover();
        });
#else
        eventViewport = eventTable->viewport();
        eventViewport->setMouseTracking(true);
        eventViewport->installEventFilter(this);
#endif
        const auto refreshEventHover = [this] {
            if (hasEventPointer())
                updateEventHover();
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
            else if (graphHoverPoint)
                updateTimelineEventHover();
#endif
        };
#ifndef KS_HAS_EVENT_POINTER_HOVER
        connect(eventTable->verticalScrollBar(), &QScrollBar::valueChanged, this, refreshEventHover);
#endif
        connect(eventTable->model(), &QAbstractItemModel::modelReset, this, refreshEventHover);
#ifdef KS_HAS_LIVE_EVENT_ROW_CHANGES
        connect(window->viewPtr(), &KsTraceViewer::liveEventRowsChanged, this, [this, refreshEventHover] {
#ifdef KS_HAS_EVENT_POINTER_SOURCE_ROW
            if (hasEventPointer())
                return;
#endif
            refreshEventHover();
        });
#endif
#ifdef KS_HAS_TRACE_DETAILS
        details->installEventFilter(this);
        window->viewPtr()->installEventFilter(this);
#ifdef KS_HAS_EVENT_LOCATE_VIEW_ORIGIN
        connect(window, &KsMainWindow::traceEventLocated, this,
                [this](size_t row, int64_t previousMin, int64_t previousMax, int previousScroll) {
            followEvent(row);
            if (!loading)
                rememberViewJump({{previousMin, previousMax}, previousScroll}, {}, this->window->viewPtr()->eventTable());
        });
#else
        connect(window->viewPtr(), &KsTraceViewer::showInTimeline, this, [this](size_t row) { followEvent(row); });
#endif
#ifdef KS_HAS_EVENT_SCOPE_VIEW_ORIGIN
        connect(window, &KsMainWindow::traceEventScopePanned, this,
                [this, eventTable](int64_t previousMin, int64_t previousMax, int previousScroll) {
            if (!loading)
                rememberViewJump({{previousMin, previousMax}, previousScroll}, {}, eventTable);
        });
#endif
#endif
#ifdef KS_HAS_EVENT_TIME_MENU
        auto *eventTimeMenu = window->viewPtr()->eventTimeMenu();
        auto *zoomEventScope = new QAction(tr("Zoom timeline to this range"), this);
        zoomEventScope->setObjectName(QStringLiteral("funcgraph-zoom-event-scope"));
        zoomEventScope->setVisible(false);
        eventTimeMenu->addAction(zoomEventScope);
        connect(eventTimeMenu, &QMenu::aboutToShow, this, [this, zoomEventScope] {
            const auto *viewer = this->window->viewPtr();
            zoomEventScope->setVisible(viewer->capturedTimeFilter().has_value()
#ifdef KS_HAS_LIVE_EVENTS_TIME_SCOPE
                                       && !viewer->followsTimelineWindow()
#endif
            );
            zoomEventScope->setEnabled(zoomableEventScope().has_value());
        });
        connect(zoomEventScope, &QAction::triggered, this, [this] {
            if (const auto range = zoomableEventScope(); range && fitInterval(*range, this->window->viewPtr()->eventTable()))
                graph->setFocus(Qt::OtherFocusReason);
        });
#ifdef KS_HAS_TRACE_DETAILS
        auto *countEventScope = new QAction(tr("Count event types in this range"), this);
        countEventScope->setObjectName(QStringLiteral("funcgraph-count-event-scope"));
        countEventScope->setVisible(false);
        eventTimeMenu->addAction(countEventScope);
        connect(eventTimeMenu, &QMenu::aboutToShow, this, [this, countEventScope] {
            const auto *viewer = this->window->viewPtr();
            countEventScope->setVisible(viewer->capturedTimeFilter().has_value());
            QString unavailable;
            const auto source = eventScopeCountStream(&unavailable);
            countEventScope->setEnabled(source.has_value());
            countEventScope->setToolTip(source ? tr("Count recorded events in this interval for the recording and CPU shown in Events. Type, task and visibility filters do not apply.") :
                unavailable);
        });
        connect(countEventScope, &QAction::triggered, this, [this] {
            auto *viewer = this->window->viewPtr();
            const auto scope = viewer->capturedTimeFilter();
            const auto source = eventScopeCountStream();
            if (!scope || !source)
                return;
            countEventInterval({scope->range.first, scope->range.second}, tr("Events time range"), *source, eventScopeClockStream());
        });
#ifdef KS_HAS_TRACE_RANGE_EVENTS
        auto *taskAnalysisMenu = eventTimeMenu->addMenu(tr("Analyze expanded task in this range"));
        taskAnalysisMenu->setObjectName(QStringLiteral("funcgraph-events-task-analysis"));
        auto *taskCaption = taskAnalysisMenu->addSection(QString());
        using Metric = fg::RangeAnalysis::Metric;
        const auto addTaskAnalysis = [this, taskAnalysisMenu](const QString &label, Metric metric) {
            return taskAnalysisMenu->addAction(label, this, [this, metric] {
                const auto interval = taskAnalysisEventRange();
                if (!interval || (metric == Metric::Calls ? lanes.empty() : waits.spans.empty()))
                    return;
                auto *viewer = this->window->viewPtr();
                showRangeAnalysis(viewer, viewer->eventTable());
                rangeAnalysis->analyzeSelection(*interval, tr("Events time range"), metric, {}, eventScopeClockStream());
            });
        };
        auto *analyzeCalls = addTaskAnalysis(tr("Function calls"), Metric::Calls);
        auto *analyzeWaits = addTaskAnalysis(tr("Off-CPU waits"), Metric::Waits);
        auto *openTree = taskAnalysisMenu->addAction(tr("Call Tree"), this, [this] {
            if (const auto interval = taskAnalysisEventRange()) {
                auto *viewer = this->window->viewPtr();
                openRangeCallTree(*interval, eventScopeClockStream(), viewer, viewer->eventTable());
            }
        });
        openTree->setObjectName(QStringLiteral("funcgraph-events-range-call-tree"));
        taskAnalysisMenu->menuAction()->setVisible(false);
        connect(eventTimeMenu, &QMenu::aboutToShow, this, [this, taskAnalysisMenu, taskCaption, analyzeCalls, analyzeWaits, openTree] {
            const bool available = taskAnalysisEventRange().has_value();
            taskAnalysisMenu->menuAction()->setVisible(available);
            if (available)
                taskCaption->setText(task->currentText());
            analyzeCalls->setVisible(available && !lanes.empty());
            analyzeWaits->setVisible(available && !waits.spans.empty());
            openTree->setVisible(available && !lanes.empty() && callTreePanel());
        });
#endif
#endif
#endif
#if defined(KS_HAS_EVENT_MENU_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        connect(window->viewPtr(), &KsTraceViewer::prepareEventContextMenu, this, &Timeline::prepareEventInspection);
        connect(window->viewPtr()->eventTable()->model(), &QAbstractItemModel::modelAboutToBeReset,
                this, [this] { pairedEvent.reset(); });
#ifdef KS_HAS_EVENT_FIELDS_INSPECTION
        connect(window->viewPtr(), &KsTraceViewer::prepareEventFieldsInspectionMenu, this, &Timeline::prepareFieldsInspection);
#endif
#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
        auto *viewer = window->viewPtr();
        inspectButton = new QToolButton(viewer);
        inspectButton->setObjectName(QStringLiteral("funcgraph-inspect-selected-event"));
        inspectButton->setText(QStringLiteral("Inspect"));
        inspectButton->setAccessibleName(QStringLiteral("Inspect selected event in FuncGraph"));
        inspectButton->setFocusPolicy(Qt::StrongFocus);
        auto *destinations = new QMenu(inspectButton);
        destinations->setObjectName(QStringLiteral("funcgraph-event-inspection-destinations"));
        inspectButton->setMenu(destinations);
        inspectButton->setPopupMode(QToolButton::MenuButtonPopup);
        connect(destinations, &QMenu::aboutToShow, this, [this, destinations] {
            destinations->clear();
            if (!this->window->graphPtr()->isBusy()) {
                const auto row = this->window->viewPtr()->selectedRow();
                const auto choices = eventInspectionChoices(row);
                addEventDestinationActions(destinations, row, choices,
                    contextEventInspection(row, inspectableEntry(row), choices.kind, ContextLookup::Menu));
            }
            if (destinations->isEmpty())
                destinations->addAction(QStringLiteral("No inspection available for this event"))->setEnabled(false);
        });
        viewer->addEventToolbarWidget(inspectButton);
        connect(inspectButton, &QToolButton::clicked, this, &Timeline::inspectSelectedEvent);
        inspectKey = new QAction(inspectButton);
        inspectKey->setShortcuts({QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Enter)});
        inspectKey->setShortcutContext(Qt::WidgetShortcut);
        inspectKey->setAutoRepeat(false);
        viewer->eventTable()->addAction(inspectKey);
        connect(inspectKey, &QAction::triggered, inspectButton, &QToolButton::click);
        connect(viewer->eventTable()->selectionModel(), &QItemSelectionModel::selectionChanged,
                this, &Timeline::updateEventInspector);
        connect(viewer->eventTable()->model(), &QAbstractItemModel::modelReset,
                this, &Timeline::updateEventInspector);
#ifdef KS_HAS_LIVE_EVENT_ROW_CHANGES
        connect(viewer, &KsTraceViewer::liveEventRowsChanged, this, &Timeline::updateEventInspector);
#endif
        updateEventInspector();
#endif
#endif
        watchMarkerSelection(window->traceMarkers(), this, observedMarker, [this, select](ssize_t row) {
            if (loading || reorderingRows)
                return;
#ifdef KS_HAS_EVENT_BROWSE_MARKER_SCOPE
            if (this->window->viewPtr()->followingEventBrowse())
                return;
#endif
            select(row);
#ifdef KS_HAS_TRACE_DETAILS
            followEvent(row, false);
#endif
        });
        connect(window->traceMarkers(), &KsDualMarkerSM::markersChanged, this, [this] {
#ifdef KS_HAS_TRACE_DETAILS
            if (hoveredInlineFrame)
                inlineHighlight->update();
#endif
            if (!loading && !searchBar->isHidden() && currentSearchScope() == SearchScope::Markers && searchWindow != markerSearchWindow())
                restartSearch();
        });
        connect(controls, &QToolBar::visibilityChanged, this, [this](bool visible) {
            syncTraceOverview();
            if (!visible && controls->isHidden() && enabled)
                close();
        });
        connect(task, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
#ifdef KS_HAS_SESSION_EXTENSIONS
            sessionTask.reset();
            sessionInspection.reset();
#endif
#ifdef KS_HAS_TRACE_DETAILS
            pendingEvent.reset();
#endif
            rebuild();
        });
        connect(cpu, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
            if (viewOrigin) {
                viewOrigin->filters.cpuId.reset();
                updateReturnViewHint();
            }
            restartSearch();
            applyCpuFilter();
        });
        connect(color, qOverload<int>(&QComboBox::currentIndexChanged), graph, qOverload<>(&QWidget::update));
        connect(depth, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
            if (viewOrigin) {
                viewOrigin->filters.depthLimit.reset();
                updateReturnViewHint();
            }
            restartSearch();
            applyLayout();
        });
        indexTimer.setSingleShot(true);
        indexTimer.setTimerType(Qt::PreciseTimer);
        connect(&indexTimer, &QTimer::timeout, this, [this] { indexBatch(); });
#ifdef KS_HAS_SESSION_EXTENSIONS
        connect(window, &KsMainWindow::traceSessionSaving, this, &Timeline::saveSession);
        connect(window, &KsMainWindow::traceSessionRestored, this, &Timeline::restoreSession);
#endif
#if defined(KS_HAS_SESSION_EXTENSIONS) && defined(KS_HAS_TRACE_APPEND_NOTIFICATION)
        connect(window, &KsMainWindow::traceRowsAppending, this, &Timeline::captureReorderedView);
#endif
#if defined(KS_HAS_SESSION_EXTENSIONS) && defined(KS_HAS_ROW_REORDER_NOTIFICATION)
        connect(window->traceDataStore(), &KsDataStore::rowsAboutToReorder, this, &Timeline::captureReorderedView);
#endif
        connect(window, &KsMainWindow::traceRowsLoading, this, [this] {
            loading = true;
            selectionCleared = false;
            syncToolbarToggle();
#ifdef KS_HAS_SESSION_EXTENSIONS
            sessionTask.reset();
            sessionInspection.reset();
#endif
            viewSearchWindow.reset();
#ifdef KS_HAS_EVENT_MENU_EXTENSION
            ++eventRevision;
#endif
#ifdef KS_HAS_TRACE_DETAILS
            resetEventInspector();
#endif
#ifdef KS_HAS_TRACE_DETAILS
            pendingEvent.reset();
#endif
            clearEventPointer();
            hideHover();
#ifdef KS_HAS_TRACE_DETAILS
            if (!reorderingRows) {
                timelineAnalysisTask.reset();
                clearEventAnalysis();
            }
#endif
            clearCatalog();
            clearRecentTasks();
            clearViewOrigin();
            clearIndex();
            graph->setTaskExtension(-1, -1, 0);
        });
        connect(window, &KsMainWindow::traceRowsLoaded, this, [this] {
            loading = false;
            syncToolbarToggle();
#if defined(KS_HAS_SESSION_EXTENSIONS) && defined(KS_HAS_TRACE_APPEND_NOTIFICATION)
            restoreReorderedView();
#endif
#if defined(KS_HAS_EVENT_TOOLBAR_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
            updateEventInspector();
#endif
#ifdef KS_HAS_SESSION_EXTENSIONS
            if (sessionTask) {
                details->loadPresets();
                populate(sessionTask->first, sessionTask->second);
                return;
            }
#endif
            if (enabled)
                populate();
        });
        connect(window->traceDataStore(), &KsDataStore::updateWidgets, this, [this](KsDataStore *
#ifdef KS_HAS_DATA_UPDATE_KIND
                , KsDataStore::UpdateKind kind
#endif
                ) {
#ifdef KS_HAS_DATA_UPDATE_KIND
            if (kind == KsDataStore::UpdateKind::Visibility) {
                if (callTreeHoverRow >= 0)
                    updateCallTreeHover();
                else if (hasEventPointer())
                    updateEventHover();
                else
                    hideHover();
                return;
            }
#endif
#ifdef KS_HAS_EVENT_MENU_EXTENSION
            ++eventRevision;
#endif
#ifdef KS_HAS_TRACE_DETAILS
            resetEventInspector();
            pendingEvent.reset();
            if (!reorderingRows) {
                timelineAnalysisTask.reset();
                clearEventAnalysis();
            }
#endif
            clearCatalog();
            clearRecentTasks();
            clearViewOrigin();
            clearIndex();
            if (loading)
                return;
#ifdef KS_HAS_SESSION_EXTENSIONS
            sessionTask.reset();
            sessionInspection.reset();
#ifdef KS_HAS_ROW_REORDER_NOTIFICATION
            restoreReorderedView();
#endif
            if (sessionTask) {
                populate(sessionTask->first, sessionTask->second);
                return;
            }
#endif
            if (enabled)
                QTimer::singleShot(0, this, [this] { if (!loading && enabled && phase == Phase::Idle) populate(stream, pid); });
        });
        connect(window, &KsMainWindow::traceWindowClosing, this, [this] {
            enabled = false;
            delete groupMenu.data();
            delete groupPopup;
            delete sliceMenu.data();
#ifdef KS_HAS_TRACE_DETAILS
            this->window->setProperty(timelinePresetProperty, QVariant());
            delete revealHiddenSelection;
            delete rangeAnalysis;
            delete analysisRangeRuler.data();
            delete details;
            delete inlineHighlight;
#endif
            delete hoverReadout;
            delete this->overview;
            delete hoverLine;
            delete eventSliceHighlight;
            delete indexBanner;
            delete searchBar;
            delete controls;
            delete this;
        });
    }

    ~Timeline() override
    {
#if defined(KS_HAS_EVENT_TOOLBAR_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        delete inspectButton.data();
#endif
        cancelDurationRanking();
        if (rankWorker) {
            rankWorker->disconnect(this);
            rankWorker->wait();
            delete rankWorker;
        }
    }

    bool isCurrent(int streamId, int taskId) const
    {
        return enabled && (phase == Phase::Discover ? preferredTask == qMakePair(streamId, taskId)
                                                    : stream == streamId && pid == taskId);
    }

#ifdef KS_HAS_TRACE_DETAILS
    std::optional<fg::RangeAnalysis::Metric> preferredRangeMetric() const
    {
        using Metric = fg::RangeAnalysis::Metric;
        if (lanes.empty())
            return !waits.spans.empty() ? Metric::Waits : hasCpuActivity() ? Metric::CpuActivity : Metric::Events;
        return {};
    }

    bool hasCpuActivity() const
    {
        const auto found = catalogStreams.find(stream);
        return found != catalogStreams.end() && found->second.hasSwitches;
    }

    void showRangeAnalysis(QWidget *origin = nullptr, QWidget *focus = nullptr, std::optional<int> eventStream = {})
    {
        if (!rangeAnalysis) {
            rangeAnalysis = new fg::RangeAnalysis(window,
                [this](auto metric, auto scope, auto slice, int cpu, auto &error) {
                    return prepareRangeAnalysis(metric, scope, slice, cpu, error);
                },
                [this](auto metric, auto row, auto interval, auto destination, auto selection) {
                    locateAnalysisResult(metric, row, interval, destination, selection);
                },
                [this](auto ranges) { updateAnalysisRanges(ranges); },
                [this](auto interval) { zoomAnalysisRange(interval); }
#ifdef KS_HAS_TRACE_RANGE_EVENTS
                , [this](auto interval, [[maybe_unused]] auto clockStream) {
                    window->visitTraceRangeEvents(interval.first, interval.second, rangeAnalysis
#ifdef KS_HAS_CLOCK_BOUND_EVENTS_RANGE
                        , clockStream.value_or(-1)
#endif
                    );
                }
#endif
            );
            rangeAnalysis->setDistributionHover([this](auto interval) {
                if (analysisRangeRuler)
                    analysisRangeRuler->setBinPreview(interval);
            });
            window->addTraceDetailsTab(rangeAnalysis, QStringLiteral("Analysis"));
            rangeAnalysis->setCallTreeNavigation([this](const fg::RangeAnalysis::TaskScope &source) {
                return tracksAvailable() && !lanes.empty() && source.stream == stream && source.pid == pid && callTreePanel();
            }, [this](auto interval, auto clockStream, QWidget *focus) { openRangeCallTree(interval, clockStream, rangeAnalysis, focus); });
#ifdef KS_HAS_ADAPTIVE_TRACE_DETAILS
            window->setTraceDetailsFillSpace(rangeAnalysis);
#endif
#ifdef KS_HAS_TRACE_DETAILS_LOCAL_BACK
            window->setTraceDetailsLocalBack(rangeAnalysis, rangeAnalysis->localBackAction());
#endif
        }
        if (eventAnalysisStream != eventStream) {
            timelineAnalysisTask.reset();
            eventAnalysisStream = eventStream;
            rangeAnalysis->setEventsOnly(eventStream.has_value());
        }
        if (!eventStream && !enabled)
            toggle();
        if (eventStream)
            updateAnalysisSources(*eventStream);
        updateAnalysisCpus();
#ifdef KS_HAS_TRACE_DETAILS_LINK_HISTORY
        if (origin) {
            window->showLinkedTraceDetailsTab(origin, rangeAnalysis, focus);
            return;
        }
#endif
        window->showTraceDetailsTab(rangeAnalysis);
#if defined(KS_HAS_TRACE_DETAILS_NAVIGATION) && !defined(KS_HAS_TRACE_DETAILS_LINK_HISTORY)
        if (origin)
            window->offerReturnToTraceDetails(origin, rangeAnalysis, focus);
#endif
    }

    void countEventInterval(fg::RangeAnalysis::Interval interval, const QString &label, int streamId,
                            std::optional<int> clockStream)
    {
        auto *viewer = window->viewPtr();
        const auto cpu = viewer->localFilters().first;
        showRangeAnalysis(viewer, viewer->eventTable(), streamId);
        rangeAnalysis->analyzeSelection(interval, label, fg::RangeAnalysis::Metric::Events, cpu, clockStream);
    }

    void clearEventAnalysis()
    {
        if (!eventAnalysisStream)
            return;
        eventAnalysisStream.reset();
        rangeAnalysis->setEventsOnly(false);
    }

    static std::optional<int64_t> eventRangeClockOffset(int streamId)
    {
        kshark_context *context = nullptr;
        if (kshark_instance(&context))
            if (const auto *recording = kshark_get_data_stream(context, streamId))
                return streamClockOffset(*recording);
        return {};
    }

    void restoreAnalysisRows()
    {
        const auto *data = window->traceDataStore();
        rangeAnalysis->restoreReorder(eventRangeClockOffset, [data](const kshark_entry *entry) {
            return entry ? data->rowOf(entry) : -1;
        });
    }

    void updateAnalysisRanges(fg::RangeAnalysis::Ranges ranges)
    {
        analysisRanges = ranges;
        if (overview)
            overview->setAnalysisRanges(ranges.baseline, ranges.current);
        zoomCurrentRange->setEnabled(ranges.current.has_value());
        zoomBaselineRange->setEnabled(ranges.baseline.has_value());
        zoomBothRanges->setEnabled(ranges.baseline && ranges.current && ranges.baseline != ranges.current);
        if (!analysisRangeRuler && hoverRuler && (ranges.baseline || ranges.current || ranges.eventBin))
            analysisRangeRuler = new AnalysisRangeRuler(hoverRuler, graph);
        if (analysisRangeRuler)
            analysisRangeRuler->setRanges(ranges);
    }

    void zoomAnalysisRange(std::optional<fg::RangeAnalysis::Interval> range)
    {
        const auto *data = window->traceDataStore();
        if (!range || (!eventAnalysisStream && (!enabled || !indexed)) || loading || window->graphPtr()->isBusy() || !data->size())
            return;
        auto **rows = data->rows();
        const auto first = std::max(range->first, rows[0]->ts);
#ifdef KS_HAS_TEXT_TIME_EXTENT
        const auto last = std::min(range->second, data->timelineEnd());
#else
        const auto last = std::min(range->second, rows[data->size() - 1]->ts);
#endif
        if (first <= last && fitInterval({first, last}, analysisFocus()))
            graph->setFocus(Qt::OtherFocusReason);
    }

    QVector<int> recordedEventCpus(int streamId) const
    {
#ifdef KS_HAS_EVENT_STREAM_CPUS
        return window->traceDataStore()->eventStreamCpus(streamId);
#else
        return KsUtils::getCPUList(streamId);
#endif
    }

    void updateAnalysisSources(int selected)
    {
        std::vector<fg::RangeAnalysis::EventSource> sources;
        kshark_context *context = nullptr;
        if (kshark_instance(&context)) {
            for (const int id : KsUtils::getStreamIdList(context)) {
                auto *recording = kshark_get_data_stream(context, id);
                if (!supportsEventCounts(recording))
                    continue;
#ifdef KS_HAS_EVENT_STREAM_BOUNDS
                if (!eventStreamBounds(id, window->traceDataStore()->size()))
                    continue;
#endif
                const auto label = traceStreamLabel(id, recording);
                sources.push_back({id, recordedEventCpus(id), label.title, label.tooltip});
            }
        }
        rangeAnalysis->setEventSources(sources, selected, [this](int id) { eventAnalysisStream = id; });
    }

    void updateAnalysisCpus()
    {
        if (!rangeAnalysis)
            return;
        if (eventAnalysisStream) {
            rangeAnalysis->setEventCpus(*eventAnalysisStream, recordedEventCpus(*eventAnalysisStream));
            return;
        }
        const auto info = catalogStreams.find(stream);
        rangeAnalysis->setEventCpus(stream, recordedEventCpus(stream));
        std::vector<int> activity;
        if (info != catalogStreams.end()) {
        const auto &cpus = info->second.cpuRows;
            for (auto cpu = cpus.cbegin(); cpu != cpus.cend(); ++cpu)
                if (cpu->switches.first >= 0)
                    activity.push_back(cpu.key());
            std::sort(activity.begin(), activity.end());
        }
        rangeAnalysis->setActivityCpus(stream, std::move(activity));
    }

    std::optional<RowRange> eventStreamBounds(int streamId, ssize_t size) const
    {
        const auto info = catalogStreams.find(streamId);
        if (catalogReady && info != catalogStreams.end() && info->second.eventRows.end())
            return RowRange{info->second.eventRows.first.begin, info->second.eventRows.end()};
#ifdef KS_HAS_EVENT_STREAM_BOUNDS
        const auto bounds = window->traceDataStore()->eventStreamRows(streamId);
        if (bounds.first >= 0 && bounds.first < bounds.second && bounds.second <= size)
            return RowRange{bounds.first, bounds.second};
#else
        static_cast<void>(size);
#endif
        return {};
    }

    std::optional<fg::RangeAnalysis::Query> prepareRangeAnalysis(fg::RangeAnalysis::Metric metric,
                                                               fg::RangeAnalysis::Scope scope,
                                                               std::optional<fg::RangeAnalysis::Selection> selection,
                                                               int analysisCpu,
                                                               QString &error) const
    {
        using Analysis = fg::RangeAnalysis;
        if (loading || window->graphPtr()->isBusy() || (!eventAnalysisStream && (!enabled || !indexed))) {
            error = QStringLiteral("Expand a FuncGraph task and wait for indexing, then click Analyze.");
            return {};
        }
        if (eventAnalysisStream && metric != Analysis::Metric::Events) {
            error = QStringLiteral("Choose Trace events to analyze without expanding a task.");
            return {};
        }
        const auto *data = window->traceDataStore();
        if (!data->size()) {
            error = QStringLiteral("Open a trace to analyze recorded events.");
            return {};
        }
        auto **rows = data->rows();
        const int analysisStream = eventAnalysisStream.value_or(stream);
        const auto *histo = graph->model()->histo();
        auto first = histo->min, last = histo->max;
        auto clockStream = scope == Analysis::Scope::Selection && selection ? selection->clockStream : std::nullopt;
        auto *markers = window->traceMarkers();
        if (scope == Analysis::Scope::Selection) {
            if (!selection) {
                error = QStringLiteral("Select a range on the timeline to analyze it.");
                return {};
            }
            std::tie(first, last) = selection->interval;
        } else if (scope == Analysis::Scope::Markers) {
            const auto left = markers->markerAPos(), right = markers->markerBPos();
            if (left < 0 || right < 0 || left >= data->size() || right >= data->size() || rows[left]->ts == rows[right]->ts) {
                error = QStringLiteral("Set A and B to two different timestamps before analyzing between them.");
                return {};
            }
            first = std::min(rows[left]->ts, rows[right]->ts);
            last = std::max(rows[left]->ts, rows[right]->ts);
        } else if (scope == Analysis::Scope::Task) {
            first = rows[0]->ts;
            last = rows[data->size() - 1]->ts;
#ifdef KS_HAS_TEXT_TIME_EXTENT
            if (metric == Analysis::Metric::Calls)
                last = data->timelineEnd();
#endif
            if (metric == Analysis::Metric::CpuActivity || metric == Analysis::Metric::Events) {
                if (const auto bounds = eventStreamBounds(analysisStream, data->size())) {
                    first = rows[bounds->begin]->ts;
                    last = rows[bounds->end - 1]->ts;
                    clockStream = analysisStream;
                } else if (eventAnalysisStream) {
                    error = QStringLiteral("The time bounds for this stream are unavailable. Choose a visible or marked range.");
                    return {};
                }
            }
        }
        const auto taskScope = selection ? selection->taskScope : std::nullopt;
        if (taskScope && (taskScope->stream != stream || taskScope->pid != pid)) {
            error = QStringLiteral("The original FuncGraph task is no longer selected.");
            return {};
        }
        const int cpuFilter = taskScope ? taskScope->cpu : cpu->currentData().toInt();
        if (metric == Analysis::Metric::CpuActivity) {
            const bool follow = analysisCpu == Analysis::FollowTimelineCpu;
            const auto resumeCpu = follow && scope == Analysis::Scope::Selection && selection ? selection->cpu : std::nullopt;
            auto query = prepareCpuActivity(rows, data->size(), {first, last}, follow ? resumeCpu.value_or(cpuFilter) : analysisCpu,
                                            resumeCpu.has_value(), error);
            if (query) {
                query->clockStream = clockStream;
                query->wholeTask = scope == Analysis::Scope::Task;
                query->resumeCpu = resumeCpu.has_value();
            }
            return query;
        }
        if (metric == Analysis::Metric::Events) {
            auto query = prepareEventCounts(rows, data->size(), analysisStream, {first, last}, analysisCpu, error);
            if (query)
                query->clockStream = clockStream;
            return query;
        }
        const bool callMetric = metric == Analysis::Metric::Calls;
        const auto depthLimit = callMetric ? (taskScope ? taskScope->depth : levels()) : -1;
        const auto clockWarning = callMetric ? QString() : recordedTextClock(stream).crossCpuWarning;
        const auto cpuLabel = !taskScope ? cpu->currentText() : cpuFilter < 0 ? QStringLiteral("All CPUs") : QStringLiteral("CPU %1").arg(cpuFilter);
        const auto depthLabel = !taskScope || depthLimit == levels() ? depth->currentText() : QStringLiteral("First %1 levels").arg(depthLimit);
        const auto description = QStringLiteral("%1 · %2 · %3 → %4%5")
            .arg(task->currentText(), cpuLabel, traceTimestamp(first), traceTimestamp(last),
                 callMetric ? QStringLiteral(" · ") + depthLabel : QString());
        auto makeScan = [this, rows, cpuFilter, depthLimit, callMetric, clockWarning](Analysis::Interval range,
                bool startsOnly, const Analysis::Category &category) {
            const auto [start, finish] = range;
            Analysis::Scan scan{};
            if (callMetric) {
                int level = 0;
                for (const auto &[recordedDepth, lane] : lanes) {
                    if (++level > depthLimit)
                        break;
                    const auto &slices = lane.slices;
                    const auto begin = startsOnly ? std::lower_bound(slices.cbegin(), slices.cend(), start,
                        [](const Slice &slice, int64_t time) { return slice.startTime < time; })
                        : lane.ends.firstAtOrAfter(slices.cbegin(), slices.cbegin(), slices.cend(), start,
                            [](const Slice &slice) -> const Slice & { return slice; });
                    const auto end = std::upper_bound(begin, slices.cend(), finish,
                        [](int64_t time, const Slice &slice) { return time < slice.startTime; });
                    if (begin != end) {
                        scan.sources.push_back({size_t(end - begin), [this, rows, cpuFilter, slices = &*begin](size_t index) {
                            const auto &slice = slices[index];
                            if (cpuFilter >= 0 && rows[slice.entry]->cpu != cpuFilter)
                                return Analysis::Sample{};
                            return Analysis::Sample{symbolFor(slice).name, slice.startTime, slice.endTime, slice.entry};
                        }});
                    }
                }
            } else {
                using Phase = Analysis::WaitPhase;
                const auto *phase = startsOnly ? std::get_if<Phase>(&category) : nullptr;
                const bool onlySwitchStarts = phase && *phase != Phase::Woken;
                const auto begin = std::lower_bound(waits.spans.cbegin(), waits.spans.cend(), start,
                    [rows, onlySwitchStarts](const Wait &wait, int64_t time) {
                        return rows[onlySwitchStarts ? wait.out : wait.in]->ts < time;
                    });
                const auto end = std::upper_bound(begin, waits.spans.cend(), finish,
                    [rows](int64_t time, const Wait &wait) { return time < rows[wait.out]->ts; });
                if (begin != end) {
                    const auto count = size_t(end - begin) * (phase ? 1 : 2);
                    const auto excluded = clockWarning.isEmpty() ? nullptr : std::make_shared<size_t>(0);
                    if (excluded) {
                        scan.coverage = [excluded, clockWarning] {
                            auto description = QStringLiteral("Off-CPU phases; totals are clipped to the analysis range.");
                            if (*excluded)
                                description += QStringLiteral(" Excluded %1 cross-CPU wait phase(s). %2").arg(*excluded).arg(clockWarning);
                            return Analysis::Coverage{description, *excluded != 0};
                        };
                    }
                    scan.sources.push_back({count, [rows, cpuFilter, range, excluded, spans = &*begin, onlyPhase = bool(phase),
                                              onlyWakeStarts = phase && !onlySwitchStarts](size_t index) {
                        const auto &wait = spans[onlyPhase ? index : index / 2];
                        const bool woken = onlyPhase ? onlyWakeStarts : index % 2;
                        if ((woken && wait.wake < 0) || (cpuFilter >= 0 && rows[wait.out]->cpu != cpuFilter))
                            return Analysis::Sample{};
                        const auto row = woken ? wait.wake : wait.reason >= 0 ? wait.reason : wait.out;
                        const auto [first, last] = waitPhaseRows(wait, woken);
                        const auto start = rows[first]->ts, end = rows[last]->ts;
                        if (excluded && rows[first]->cpu != rows[last]->cpu) {
                            const auto clippedStart = std::max(range.first, start), clippedEnd = std::min(range.second, end);
                            if (clippedStart < clippedEnd || (start == end && clippedStart == clippedEnd))
                                ++*excluded;
                            return Analysis::Sample{};
                        }
                        const auto name = !woken && wait.state == Blocked && wait.where.isEmpty()
                            ? QStringLiteral("Blocked · unknown location") : waitPhaseTitle(wait, woken);
                        const auto phase = woken ? Phase::Woken : wait.state == Blocked ? Phase::Blocked :
                            wait.state == Preempted ? Phase::Preempted : Phase::Runnable;
                        return Analysis::Sample{name, start, end, row, -1, -1, phase};
                    }});
                }
            }
            return scan;
        };
        return Analysis::Query{first, last, description, callMetric ? bool(calls.lost || calls.incomplete || partialCalls) : waits.partial,
            [makeScan, interval = Analysis::Interval{first, last}] { return makeScan(interval, false, {}); }, -1, {},
            [makeScan](Analysis::Interval bin, const Analysis::Category &category) { return makeScan(bin, true, category); },
            Analysis::TaskScope{stream, pid, cpuFilter, depthLimit}, clockStream, scope == Analysis::Scope::Task};
    }

    std::optional<fg::RangeAnalysis::Query> prepareEventCounts(kshark_entry *const *rows, ssize_t size, int streamId,
            fg::RangeAnalysis::Interval interval, int cpuFilter, QString &error) const
    {
        using Analysis = fg::RangeAnalysis;
        const auto info = catalogStreams.find(streamId);
        const auto *catalog = catalogReady && info != catalogStreams.end() && info->second.eventRows.end() ? &info->second : nullptr;
        kshark_context *context = nullptr;
        const auto events = catalog ? catalog->events : kshark_instance(&context) ? streamEvents(context, streamId) : StreamEvents{};
        if (!events.stream) {
            error = QStringLiteral("This stream has no recorded events.");
            return {};
        }
        const auto &[first, last] = interval;
        const auto [streamBegin, streamEnd] = catalog ? RowRange{catalog->eventRows.first.begin, catalog->eventRows.end()} :
            eventStreamBounds(streamId, size).value_or(RowRange{0, size});
        const auto begin = std::lower_bound(rows + streamBegin, rows + streamEnd, first,
            [](const kshark_entry *entry, int64_t time) { return entry->ts < time; });
        const auto end = std::upper_bound(begin, rows + streamEnd, last,
            [](int64_t time, const kshark_entry *entry) { return time < entry->ts; });
        std::vector<RowRange> candidates;
        if (!catalog) {
            if (begin != end)
                candidates.push_back({begin - rows, end - rows});
        } else if (cpuFilter < 0) {
            catalog->eventRows.appendTo(candidates, begin - rows);
        } else {
            const auto cpu = catalog->cpuRows.constFind(cpuFilter);
            if (cpu != catalog->cpuRows.cend())
                cpu->events.appendTo(candidates, begin - rows);
        }
        for (auto &range : candidates)
            range.end = std::max(range.begin, std::min(range.end, end - rows));
        const auto label = QStringLiteral("Stream %1 · %2 · %3 → %4").arg(streamId)
            .arg(cpuFilter < 0 ? QStringLiteral("All recorded CPUs") : QStringLiteral("CPU %1").arg(cpuFilter),
                 traceTimestamp(first), traceTimestamp(last));
        using EventOrder = Analysis::EventOrder;
        auto scanFrom = [rows, candidates = std::move(candidates), streamId, tep = events.tep, isText = events.text, cpuFilter]
                (int64_t firstRow, EventOrder order, const std::vector<Analysis::EventRowRange> &limits) {
            std::vector<RowRange> bounded;
            for (const auto &candidate : candidates) {
                for (const auto &limit : limits) {
                    if (limit.first >= candidate.end)
                        break;
                    const auto first = std::max<int64_t>(candidate.begin, limit.first);
                    const auto last = std::min<int64_t>(candidate.end - 1, limit.last);
                    if (first <= last)
                        bounded.push_back({ssize_t(first), ssize_t(last + 1)});
                }
            }
            const auto &ranges = limits.empty() ? candidates : bounded;
            struct EventType {
                QString name, subsystem;
            };
            struct ScanState {
                QHash<int, EventType> types;
                int lastId = -1;
                const EventType *lastType = nullptr;
                bool lost = false;
            };
            auto state = std::make_shared<ScanState>();
            const auto sample = [rows, streamId, tep, isText, cpuFilter, state](ssize_t row) {
                const auto *entry = rows[row];
                if (entry->stream_id != streamId || (cpuFilter >= 0 && entry->cpu != cpuFilter))
                    return Analysis::Sample{};
                if (entry->event_id < 0) {
                    state->lost |= entry->event_id == KS_EVENT_OVERFLOW;
                    return Analysis::Sample{};
                }
                if (state->lastId != entry->event_id) {
                    auto type = state->types.constFind(entry->event_id);
                    if (type == state->types.cend()) {
                        const auto *event = tep ? tep_find_event(tep, entry->event_id) : nullptr;
                        QString subsystem, label;
                        if (isText) {
                            const std::unique_ptr<char, decltype(&std::free)> name(kshark_get_event_name(entry), &std::free);
                            if (name) {
                                label = QString::fromUtf8(name.get());
                                const auto separator = label.indexOf(QLatin1Char(':'));
                                if (separator > 0)
                                    subsystem = label.left(separator);
                            }
                        } else if (event && event->system && event->name) {
                            subsystem = QString::fromUtf8(event->system);
                            label = QStringLiteral("%1:%2").arg(subsystem, QString::fromUtf8(event->name));
                        }
                        if (label.isEmpty())
                            label = QStringLiteral("Event ID %1").arg(entry->event_id);
                        type = state->types.insert(entry->event_id, {label, subsystem});
                    }
                    state->lastId = entry->event_id;
                    state->lastType = &type.value();
                }
                return Analysis::Sample{state->lastType->name, entry->ts, entry->ts, row,
                                        entry->cpu, entry->pid, state->lastType->subsystem};
            };
            Analysis::Scan scan{{}, [state] {
                return Analysis::Coverage{state->lost ? QStringLiteral("Partial count: lost events were reported in this range.") :
                    QStringLiteral("Counts recorded events only; Events tab filters do not apply."), state->lost};
            }};
            if (order == EventOrder::LatestFirst) {
                auto range = std::upper_bound(ranges.begin(), ranges.end(), firstRow,
                    [](int64_t row, const RowRange &candidate) { return row < candidate.begin; });
                while (range != ranges.begin()) {
                    --range;
                    const auto last = std::min(range->end - 1, ssize_t(firstRow));
                    scan.sources.push_back({size_t(last - range->begin + 1), [sample, last](size_t index) {
                        return sample(last - ssize_t(index));
                    }});
                }
            } else {
                auto range = std::upper_bound(ranges.begin(), ranges.end(), firstRow,
                    [](int64_t row, const RowRange &candidate) { return row < candidate.end; });
                for (; range != ranges.end(); ++range) {
                    const auto begin = std::max(range->begin, ssize_t(firstRow));
                    scan.sources.push_back({size_t(range->end - begin), [sample, begin](size_t index) {
                        return sample(begin + ssize_t(index));
                    }});
                }
            }
            return scan;
        };
        Analysis::Query query{first, last, label, false, [scanFrom] { return scanFrom(0, EventOrder::EarliestFirst, {}); },
            cpuFilter, [scanFrom](int64_t row, EventOrder order) { return scanFrom(row, order, {}); }};
        query.makeOrderedEventScanInRows = std::move(scanFrom);
        return query;
    }

    std::optional<fg::RangeAnalysis::Query> prepareCpuActivity(kshark_entry *const *rows, ssize_t size,
            fg::RangeAnalysis::Interval interval, int cpuFilter, bool resumeCpu, QString &error) const
    {
        using Analysis = fg::RangeAnalysis;
        const auto info = catalogStreams.find(stream);
        if (!hasCpuActivity() || info == catalogStreams.end()) {
            error = QStringLiteral("This stream has no recorded sched_switch events.");
            return {};
        }
        const auto &[first, last] = interval;
        if (first >= last) {
            error = QStringLiteral("Select a non-empty time range for CPU activity.");
            return {};
        }
        const auto &catalog = info->second;
        const auto selected = catalog.cpuRows.constFind(cpuFilter);
        if (cpuFilter >= 0 && (selected == catalog.cpuRows.cend() || selected->switches.first < 0)) {
            error = QStringLiteral("No scheduler switches recorded for CPU %1 in this stream.").arg(cpuFilter);
            return {};
        }
        const auto at = std::lower_bound(rows, rows + size, first,
            [](const kshark_entry *entry, int64_t time) { return entry->ts < time; }) - rows;
        if (!CpuActivityScan(rows, stream, catalog.events, catalog.sched.sw, at, interval).supported()) {
            error = QStringLiteral("The scheduler switch format lacks the previous or next PID.");
            return {};
        }
        auto cpuLabel = cpuFilter >= 0 ? QStringLiteral("CPU %1").arg(cpuFilter) : QStringLiteral("All recorded CPUs");
        if (resumeCpu)
            cpuLabel += QStringLiteral(" (resume CPU)");
        const auto label = QStringLiteral("Stream %1 · %2 · %3 → %4")
            .arg(stream).arg(cpuLabel, traceTimestamp(first), traceTimestamp(last));
        auto makeScan = [this, rows, size, streamId = stream, cpuFilter](Analysis::Interval range, std::optional<int> startsCpu) {
            const auto catalogIt = catalogStreams.find(streamId);
            if (catalogIt == catalogStreams.end())
                return Analysis::Scan{};
            const auto &catalog = catalogIt->second;
            const auto firstRow = std::lower_bound(rows, rows + size, range.first,
                [](const kshark_entry *entry, int64_t time) { return entry->ts < time; }) - rows;
            const auto selectedCpu = startsCpu.value_or(cpuFilter);
            const auto chosen = catalog.cpuRows.constFind(selectedCpu);
            if (selectedCpu >= 0 && (chosen == catalog.cpuRows.cend() || chosen->switches.first < 0))
                return Analysis::Scan{};
            std::vector<RowRange> candidates;
            (selectedCpu >= 0 ? chosen->activity : catalog.activityRows).appendTo(candidates, startsCpu ? firstRow : 0);
            auto scan = std::make_shared<CpuActivityScan>(rows, streamId, catalog.events, catalog.sched.sw, firstRow, range);
            if (selectedCpu >= 0) {
                scan->addCpu(selectedCpu, chosen->switches, !startsCpu);
            } else {
                for (auto cpu = catalog.cpuRows.cbegin(); cpu != catalog.cpuRows.cend(); ++cpu)
                    if (cpu->switches.first >= 0)
                        scan->addCpu(cpu.key(), cpu->switches);
            }
            Analysis::Scan output{{}, [scan] { return scan->coverage(); }};
            if (!startsCpu) {
                for (auto candidate = candidates.crbegin(); candidate != candidates.crend(); ++candidate) {
                    const auto end = std::min(candidate->end, firstRow);
                    if (candidate->begin < end)
                        output.sources.push_back({size_t(end - candidate->begin), [scan, end](size_t index) {
                            return scan->sample(end - 1 - ssize_t(index), true);
                        }, [scan] { return scan->finished(true); }});
                }
            }
            for (const auto &candidate : candidates) {
                const auto begin = std::max(candidate.begin, firstRow);
                if (begin < candidate.end)
                    output.sources.push_back({size_t(candidate.end - begin), [scan, begin](size_t index) {
                        return scan->sample(begin + ssize_t(index), false);
                    }, [scan] { return scan->finished(false); }});
            }
            return output;
        };
        return Analysis::Query{first, last, label, false, [makeScan, interval] { return makeScan(interval, {}); }, cpuFilter, {},
            [makeScan, interval](Analysis::Interval bin, const Analysis::Category &category) {
                if (const auto *cpu = std::get_if<int>(&category)) {
                    const auto end = bin.second < interval.second ? bin.second + 1 : interval.second;
                    return bin.first < end ? makeScan({bin.first, end}, *cpu) : Analysis::Scan{};
                }
                return makeScan(interval, {});
            }};
    }

    void locateAnalysisResult(fg::RangeAnalysis::Metric metric, ssize_t row, fg::RangeAnalysis::Interval interval,
                              fg::RangeAnalysis::Destination destination, std::optional<fg::RangeAnalysis::Selection> selection)
    {
        const auto *data = window->traceDataStore();
        if ((!eventAnalysisStream && (!enabled || !indexed)) || loading || window->graphPtr()->isBusy() || row < 0 || row >= data->size())
            return;
        auto **rows = data->rows();
        if (rows[row]->stream_id != eventAnalysisStream.value_or(stream))
            return;
        if (destination == fg::RangeAnalysis::Destination::FindFunction) {
            if (metric == fg::RangeAnalysis::Metric::Calls) {
                const auto *call = callAt(calls, row);
                if (const auto *symbol = call ? symbols.find(call->address) : nullptr)
                    findFunction(symbol->name, SearchScope::Task);
            }
            return;
        }
        if (destination == fg::RangeAnalysis::Destination::MatchingEvents) {
            if (selection && window->viewPtr()->filterToAnalysis(row, selection->cpu.value_or(-1), selection->interval.first, selection->interval.second
#ifdef KS_HAS_CLOCK_BOUND_EVENTS_RANGE
                , selection->clockStream.value_or(-1)
#endif
                ))
                visitOriginalEvent(row, rangeAnalysis);
            return;
        }
        if (destination == fg::RangeAnalysis::Destination::Events || destination == fg::RangeAnalysis::Destination::FilteredEvents) {
            if (destination == fg::RangeAnalysis::Destination::FilteredEvents)
                window->viewPtr()->filterToEventType(row);
            visitOriginalEvent(row, rangeAnalysis);
            return;
        }
        const bool inspect = destination == fg::RangeAnalysis::Destination::Inspection;
        auto *focusAtJump = analysisFocus();
        const auto showInterval = [&](ssize_t callRow, fg::RangeAnalysis::Interval range, const Wait *wait, int lane) {
            if (inspect) {
                [[maybe_unused]] auto *focus = QApplication::focusWidget();
                revealCall(row, callRow, range, wait, false, false, false);
#ifdef KS_HAS_TRACE_DETAILS_LINK_HISTORY
                window->showLinkedTraceDetailsTab(rangeAnalysis, details, focus);
#else
                window->showTraceDetailsTab(details);
#ifdef KS_HAS_TRACE_DETAILS_NAVIGATION
                window->offerReturnToTraceDetails(rangeAnalysis, details, focus);
#endif
#endif
                details->focusInspection();
            } else {
                const auto origin = currentViewPosition();
                if (!revealTrackFilters(lane, rows[wait ? wait->out : row]->cpu, focusAtJump))
                    return;
                graph->zoomToTimeRange(range.first, range.second);
                revealCall(row, callRow, range, wait, false, false, false);
                window->graphPtr()->scrollToTaskExtensionLane(displayLane(lane, callRow) * laneHeight + laneHeight / 2);
                rememberViewJump(origin, {}, focusAtJump);
            }
        };
        if (metric == fg::RangeAnalysis::Metric::Events) {
            if (inspect || rows[row]->ts != interval.first)
                return;
            const auto origin = currentViewPosition();
            window->revealTraceRow(row);
            rememberViewJump(origin, {}, focusAtJump);
        } else if (metric == fg::RangeAnalysis::Metric::CpuActivity) {
            if (inspect || rows[row]->ts != interval.first)
                return;
            fitInterval(interval, focusAtJump);
            selectOriginalEvent(window, row);
        } else if (metric == fg::RangeAnalysis::Metric::Waits) {
            if (const auto *wait = waitAtEvent(row))
                showInterval(-1, waitPhaseRange(*wait, row, rows), wait, 0);
        } else if (metric == fg::RangeAnalysis::Metric::Calls) {
            if (const auto *call = callAt(calls, row); call && call->exit >= 0)
                showInterval(row, {rows[row]->ts, callEndTime(*call, rows)}, nullptr, callLane(*call));
        }
        graph->QWidget::update();
    }

    void setCallTreeHover(ssize_t row)
    {
        if (row == callTreeHoverRow)
            return;
        if (row < 0) {
            hideHover();
            return;
        }
        if (callTreeHoverRow < 0) {
            clearEventPointer();
            hideHover();
        }
        callTreeHoverRow = row;
        updateCallTreeHover();
    }

    void followEvent(ssize_t row, bool revealLane = true)
    {
        const auto *data = window->traceDataStore();
        if (!enabled || loading || reorderingRows || window->graphPtr()->isBusy() || row < 0 || row >= data->size())
            return;
        auto **rows = data->rows();
        const auto *entry = rows[row];
        const int taskStream = phase == Phase::Discover ? preferredTask.first : stream;
        if (entry->stream_id != taskStream)
            return;
        const bool taskMatches = isCurrent(entry->stream_id, entry->pid);
        if (!indexed) {
            bool waitEvent = false;
#ifdef KS_HAS_EVENT_MENU_EXTENSION
            if (!taskMatches) {
                const auto kind = inspectionKind(inspectableEntry(row));
                waitEvent = kind == InspectionKind::Wait || kind == InspectionKind::Switch;
            }
#endif
            if (taskMatches || waitEvent)
                pendingFollowRow = PendingFollow{row, revealLane};
            return;
        }
        if (const auto *wait = waitAtEvent(row)) {
            selected = row;
            presentInspection(row, -1, waitPhaseRange(*wait, row, rows), wait, false, false);
            if (revealLane && laneMatchesFilters(0, rows[wait->out]->cpu))
                window->graphPtr()->scrollToTaskExtensionLane(laneHeight / 2);
            graph->QWidget::update();
            return;
        }
        if (!taskMatches)
            return;
        const auto *call = callForEvent(row, entry, EventMatch::Context);
        if (!call || call->exit < 0)
            return;
        const auto lane = callLane(*call);
        const auto start = rows[call->entry]->ts, end = callEndTime(*call, rows);
        if (lane < 0 || end < start)
            return;

        selectCallEndpoint(row, call->entry, {start, end});
        if (revealLane && laneMatchesFilters(lane, rows[call->entry]->cpu))
            window->graphPtr()->scrollToTaskExtensionLane(displayLane(lane, call->entry) * laneHeight + laneHeight / 2);
        graph->QWidget::update();
    }

    void followCurrentEvent()
    {
        if (pendingEvent)
            return;
        const auto row = originalSelectedEvent(window);
        const auto pending = std::exchange(pendingFollowRow, std::nullopt);
        if (!pending && picked && lastInspection && lastInspection->eventRow == row)
            return;
        followEvent(row, pending && pending->row == row && pending->revealLane);
    }
#endif

    void toggle()
    {
        if (loading || window->traceDataStore()->size() <= 0)
            return;
        if (enabled) {
            close();
            return;
        }
#if defined(KS_HAS_EVENT_MENU_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        const auto row = originalSelectedEvent(window);
        const auto choices = eventInspectionChoices(row);
        const int taskId = choices.previous > 0 ? choices.previous : choices.next;
        if (taskId > 0) {
            if (const auto *entry = inspectableEntry(row)) {
                EventInspection selection{row, taskId, false};
                selection.intent = EventIntent::Highlight;
                open(entry->stream_id, taskId, selection);
                return;
            }
        }
#endif
        open(-1, -1);
    }

    enum class TaskTarget { Prefer, Exact };

    void open(int streamId, int taskId, [[maybe_unused]] std::optional<EventInspection> event = {},
              TaskTarget target = TaskTarget::Prefer)
    {
#ifdef KS_HAS_SESSION_EXTENSIONS
        sessionTask.reset();
        sessionInspection.reset();
#endif
#ifdef KS_HAS_TRACE_DETAILS
        pendingEvent = event;
#endif
        enabled = true;
        syncToolbarToggle();
#ifdef KS_HAS_TRACE_DETAILS
        details->loadPresets();
#endif
        controls->show();
        populate(streamId, taskId, target);
#ifdef KS_HAS_TRACE_DETAILS
        finishEventInspection();
#endif
    }

#ifdef KS_HAS_TRACE_DETAILS
    void inspectCall(ssize_t entry, ssize_t row, QWidget *origin, QWidget *focus)
    {
        const auto *data = window->traceDataStore();
        if (!loading && row >= 0 && row < data->size() && data->rows()[row]->pid > 0) {
            if (origin)
                origin->installEventFilter(this);
            requestEventInspection({row, data->rows()[row]->pid, false, false, origin, focus, EventIntent::InspectFromTree, entry});
        }
    }
#endif

    const Scan *callsFor(int streamId, int taskId) const
    {
        return isCurrent(streamId, taskId) && !loading && indexed ? &calls : nullptr;
    }

    std::optional<CallTreeTarget> callTreeTarget() const
    {
        if (!enabled || loading || phase == Phase::Discover || task->currentIndex() < 0 || stream < 0 || pid <= 0)
            return {};
        return CallTreeTarget{stream, pid, -1};
    }

private:
    void syncToolbarToggle()
    {
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
        toolbarToggle->setEnabled(!loading && window->traceDataStore()->size() > 0);
        toolbarToggle->setChecked(enabled);
        toolbarToggle->setToolTip(enabled ? QStringLiteral("Collapse FuncGraph Timeline") : QStringLiteral("Expand FuncGraph Timeline"));
#endif
    }

    enum class Phase { Idle, Discover, Read, Prepare, NativePreview, Present };
    enum class TimelineNotice { Hidden, Progress, Empty };
    enum SearchMode { SearchCalls, SearchReschedule, SearchEntry, SearchReturn,
                      SearchWaits, SearchBlocked, SearchPreempted, SearchRunnable };
    enum class SearchScope { Task, View, Markers };
    struct SearchRefinement {
        QString text;
        std::vector<size_t> positions;
    };
    struct RankedMatch { int64_t elapsed; size_t position; };
    struct ResultScroll { int offset; bool byDuration; };
    struct DurationOrder {
        std::vector<RankedMatch> comparisons;
        std::vector<uint32_t> positions, bucketEnds;
        int64_t longest = 0;

        size_t size() const { return positions.empty() ? comparisons.size() : positions.size(); }
        size_t positionAt(size_t row) const { return positions.empty() ? comparisons[row].position : positions[row]; }
    };
    static constexpr int64_t unverifiedWaitDuration = -1;
    static constexpr int64_t unorderedMatchDuration = -2;

    struct Slice {
        int64_t startTime, endTime;
        ssize_t entry, end;
        int symbol, depth;
        CallContext context;
        uint8_t rescheduleSamples;
        bool followsInlineSibling, contextInferred;
    };

    struct InlineSiteRun {
        ssize_t firstEntry, lastEntry;
        int64_t endTime, tracedTime;
        int calls;
    };

#ifdef KS_HAS_TRACE_DETAILS
    struct InlineFrameSpan {
        std::pair<int64_t, int64_t> range;
        int64_t tracedTime;
        int calls;

        bool operator==(const InlineFrameSpan &other) const
        {
            return std::tie(range, tracedTime, calls) == std::tie(other.range, other.tracedTime, other.calls);
        }
    };

    struct InlineTrackSlice {
        ssize_t row, firstEntry, lastEntry, previousSibling;
        int lane, firstLane;
        bool inspected;
        QJsonArray chain;
        std::vector<std::optional<InlineFrameSpan>> spans;

        int frameCount() const { return int(spans.size()); }
        const InlineFrameSpan &spanForFrame(int frame) const { return *spans[frameCount() - 1 - frame]; }
        bool operator==(const InlineTrackSlice &other) const
        {
            return row == other.row && lane == other.lane && firstLane == other.firstLane && spans == other.spans && chain == other.chain;
        }
    };

    struct InlineTrackLane {
        std::vector<std::pair<size_t, int>> owners;
        bool disjoint = true;
    };

    using InlineExpansion = std::tuple<ssize_t, ssize_t, int, int>;

    struct InlineTrackHit {
        size_t slice;
        int frame;

        bool operator==(const InlineTrackHit &other) const { return slice == other.slice && frame == other.frame; }
    };

    using InlineView = std::tuple<int64_t, int64_t, int, int, quint64>;
#endif

    struct SliceEndOrder {
        static constexpr size_t blockSize = 64;
        struct Block { int64_t maximum, prefixMaximum; };
        std::vector<Block> blocks;
        int64_t last = std::numeric_limits<int64_t>::min();
        bool monotone = true;

        void append(size_t position, int64_t endTime)
        {
            monotone &= last <= endTime;
            last = endTime;
            if (position % blockSize == 0) {
                const auto prefix = blocks.empty() ? endTime : std::max(blocks.back().prefixMaximum, endTime);
                blocks.push_back({endTime, prefix});
            } else {
                auto &block = blocks.back();
                block.maximum = std::max(block.maximum, endTime);
                block.prefixMaximum = std::max(block.prefixMaximum, endTime);
            }
        }

        template <typename Iterator, typename SliceOf>
        Iterator firstAtOrAfter(Iterator origin, Iterator begin, Iterator end, int64_t time, const SliceOf &sliceOf) const
        {
            if (monotone) {
                return std::lower_bound(begin, end, time,
                    [&](const auto &item, int64_t value) { return sliceOf(item).endTime < value; });
            }
            const auto limit = size_t(end - origin);
            auto position = size_t(begin - origin);
            if (position == 0) {
                const auto block = std::lower_bound(blocks.cbegin(), blocks.cend(), time,
                    [](const Block &candidate, int64_t value) { return candidate.prefixMaximum < value; });
                position = size_t(block - blocks.cbegin()) * blockSize;
            }
            while (position < limit) {
                const auto block = position / blockSize;
                const auto finish = std::min(limit, (block + 1) * blockSize);
                if (blocks[block].maximum >= time) {
                    for (; position < finish; ++position)
                        if (sliceOf(origin[position]).endTime >= time)
                            return origin + position;
                }
                position = finish;
            }
            return end;
        }
    };

    struct LaneSubset {
        std::vector<size_t> positions;
        SliceEndOrder ends;
    };

    struct Lane {
        std::vector<Slice> slices;
        SliceEndOrder ends;
        QHash<int, LaneSubset> byCpu;
        std::vector<InlineSiteRun> inlineRuns;
        int previousInlineSibling = -1;
        bool mixedDepths = false;

        void indexSlice(int cpu, size_t position)
        {
            const auto endTime = slices[position].endTime;
            ends.append(position, endTime);
            auto &subset = byCpu[cpu];
            subset.ends.append(subset.positions.size(), endTime);
            subset.positions.push_back(position);
        }
    };

    using CallLanes = std::vector<std::pair<int, Lane>>;

    class DepthListModel final : public QAbstractListModel {
    public:
        DepthListModel(const CallLanes &lanes, int count, QObject *parent) : QAbstractListModel(parent)
        {
            depths.reserve(count);
            for (int level = 0; level < count; ++level)
                depths.push_back(lanes[level].first);
        }

        int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(depths.size()); }

        QVariant data(const QModelIndex &index, int role) const override
        {
            if (!index.isValid() || index.row() < 0 || index.row() >= rowCount())
                return {};
            const int recorded = depths[index.row()];
            if (role == Qt::DisplayRole)
                return QStringLiteral("Depth %1").arg(recorded);
            return role == Qt::UserRole ? QVariant(recorded) : QVariant();
        }

        QModelIndex indexForDepth(int recorded) const
        {
            const auto found = std::lower_bound(depths.cbegin(), depths.cend(), recorded);
            return found != depths.cend() && *found == recorded ? index(int(found - depths.cbegin())) : QModelIndex{};
        }

    private:
        std::vector<int> depths;
    };

    struct Symbol { QString name, label; uint32_t hash; };
    struct Symbols {
        QVector<Symbol> entries;
        QHash<unsigned long long, int> byAddress;

        int id(unsigned long long address) const { return byAddress.value(address, -1); }

        const Symbol *find(unsigned long long address) const
        {
            const int index = id(address);
            return index < 0 ? nullptr : &entries.at(index);
        }

        int append(unsigned long long address, Symbol symbol)
        {
            const int index = entries.size();
            entries.append(std::move(symbol));
            byAddress.insert(address, index);
            return index;
        }

        size_t bytes() const
        {
            return size_t(entries.capacity()) * sizeof(Symbol) + size_t(byAddress.capacity()) * sizeof(void *) +
                size_t(byAddress.size()) * (sizeof(unsigned long long) + sizeof(int) + 4 * sizeof(void *));
        }
    };

    const Symbol &symbolFor(const Slice &slice) const { return symbols.entries.at(slice.symbol); }

    enum class CallDirection { Parent, Child, Previous, Next, PreviousInLane, NextInLane };

    struct TaskView {
        int cpuId, depthLimit;
        std::optional<int> scrollOffset;
        std::optional<Inspection> inspection;
        DetailsReading reading;
        std::optional<ssize_t> eventsRowAtSave;
        bool inspectionHighlighted = false;
    };
    using TaskViews = QHash<QPair<int, int>, TaskView>;

#ifdef KS_HAS_TRACE_DETAILS
    struct PendingFollow {
        ssize_t row;
        bool revealLane;
    };
#endif

#ifdef KS_HAS_SESSION_EXTENSIONS
    struct SessionInspection {
        ssize_t eventRow, intervalRow;
        bool wait, showDetails;
        DetailsReading reading;
        bool highlighted = true;
#ifdef KS_HAS_TRACE_DETAILS
        InspectionDetour detour = {};
        std::vector<FunctionDetails::CallTrailEntry> callTrail = {};
#endif
    };

    struct WorkspaceView {
        QPair<int, int> key;
        TaskView task;
        std::optional<SessionInspection> inspection;
    };

#if defined(KS_HAS_TRACE_APPEND_NOTIFICATION) || defined(KS_HAS_ROW_REORDER_NOTIFICATION)
    struct ReorderedEvent {
        const kshark_entry *entry = nullptr;
        int64_t timestamp = 0;
        ssize_t row = -1;
    };

    struct ReorderedView {
        std::optional<WorkspaceView> workspace;
        std::optional<ViewReturn> history;
        TaskViews tasks;
        QHash<ssize_t, ReorderedEvent> events;
        bool selectionCleared;
#ifdef KS_HAS_TRACE_DETAILS
        std::optional<PendingFollow> follow = {};
        std::optional<EventInspection> request = {};
#endif
    };
#endif
#endif

    struct RecentTask {
        QPair<int, int> key;
        Scan calls;
        WaitIndex waits;
        CallLanes lanes;
        Symbols symbols;
        QMap<int, bool> cpus;
        bool partialCalls;
        size_t stringBytes, memory;
    };

    struct CallHit { const Slice *slice; int depth; };
    struct GroupHit { size_t first, count; const Slice *selection = nullptr; };
    struct WaitHit { size_t index; bool woken; };
    struct WaitGroupHit { size_t firstPhase, count; };

    struct WaitPhase {
        size_t index;
        ssize_t row;
        int64_t start, end;
        int left, right;
        bool woken;
    };

    struct Hit {
        QRect rect;
        ssize_t row;
        int64_t start, end;
        std::variant<CallHit, GroupHit, WaitHit, WaitGroupHit> detail;
        bool highlighted = false;
        int rightmost = -1;
    };

    struct HitLane {
        int index = -1;
        ssize_t selectedRow = -1;
        const Lane *calls = nullptr;
        std::vector<Hit> hits;
        std::optional<size_t> selectedHit;

        void reset(int lane = -1, ssize_t selection = -1)
        {
            index = lane;
            selectedRow = selection;
            calls = nullptr;
            hits.clear();
            selectedHit.reset();
        }
    };

    struct RasterSelection {
        int lane = -1;
        ssize_t row = -1;

        ssize_t rowAt(int index) const { return index == lane ? row : -1; }
        bool operator==(const RasterSelection &other) const { return lane == other.lane && row == other.row; }
    };

    struct RasterKey {
        QRect plot;
        int64_t min, max, binSize;
        int colorIndex;
        bool rescheduleMarkers;
        qreal ratio;
        QFont font;
        QPainter::RenderHints hints;

        auto fields() const { return std::tie(plot, min, max, binSize, colorIndex, rescheduleMarkers, ratio, font, hints); }
        bool operator==(const RasterKey &other) const { return fields() == other.fields(); }
    };

    struct RasterFrame {
        QImage image;
        QRect band;
        int pixelTop;
        qreal phase;
        RasterSelection selection;
    };

    static void mergeRowRanges(std::vector<RowRange> &ranges)
    {
        std::sort(ranges.begin(), ranges.end(), [](const RowRange &left, const RowRange &right) {
            return left.begin < right.begin;
        });
        size_t merged = 0;
        for (const auto range : ranges) {
            if (merged && range.begin <= ranges[merged - 1].end)
                ranges[merged - 1].end = std::max(ranges[merged - 1].end, range.end);
            else
                ranges[merged++] = range;
        }
        ranges.resize(merged);
    }

    struct CandidateRows {
        static constexpr ssize_t minSkippedGap = 256;
        static constexpr int maxExtraPerKey = 15;
        static constexpr size_t maxExtraTotal = 32768;
        RowRange first;
        QVector<RowRange> extra;

        ssize_t end() const { return extra.isEmpty() ? first.end : extra.constLast().end; }

        void add(ssize_t row, size_t &extraCount)
        {
            if (!first.end) {
                first = {row, row + 1};
                return;
            }
            auto &tail = extra.isEmpty() ? first : extra.last();
            if (row - tail.end < minSkippedGap || extra.size() >= maxExtraPerKey || extraCount >= maxExtraTotal) {
                tail.end = row + 1;
            } else {
                extra.append({row, row + 1});
                ++extraCount;
            }
        }

        void appendTo(std::vector<RowRange> &all, ssize_t start = 0) const
        {
            if (first.end > start)
                all.push_back({std::max(first.begin, start), first.end});
            for (const auto range : extra)
                if (range.end > start)
                    all.push_back({std::max(range.begin, start), range.end});
        }
    };

    enum SchedulingEvidence : uint8_t { SwitchSeen = 1, WakeSeen = 2, BlockedReasonSeen = 4 };

    struct CatalogStream {
        StreamEvents events;
        SchedulingEvents sched;
        CandidateRows shared, losses;
        uint8_t schedulingEvidence = 0;
#ifdef KS_HAS_BOUNDED_TASK_PREVIEW
        RowRange previewSpecialRows;
#endif
#ifdef KS_HAS_TRACE_DETAILS
        struct CpuRows {
            CpuActivityBounds switches;
            CandidateRows activity, events;
        };
        QHash<int, CpuRows> cpuRows;
        CandidateRows activityRows, eventRows;
        bool hasSwitches = false;
#endif
    };

    struct TaskRows {
        CandidateRows calls;
        size_t graphEntries = 0, graphReturns = 0;
#if defined(KS_HAS_TRACE_DETAILS) && defined(KS_HAS_EVENT_MENU_EXTENSION)
        std::vector<ssize_t> wakeRequests;
#endif
#ifdef KS_HAS_BOUNDED_TASK_PREVIEW
        RowRange previewRows;
#endif
    };

    struct TaskEntry {
        ssize_t row;
        TaskRows rows;
    };

    struct DiscoveryCursor {
        struct StreamSlot {
            int id = -1;
            CatalogStream *value = nullptr;
        };
        struct TaskSlot {
            int stream = -1, pid = -1;
            TaskEntry *value = nullptr;
        };
        std::array<StreamSlot, 16> streams;
        std::array<TaskSlot, 64> tasks;
        StreamSlot lastStream;
        TaskSlot lastTask;
#ifdef KS_HAS_TRACE_DETAILS
        CatalogStream *cpuStream = nullptr;
        int cpuId = -1;
        CatalogStream::CpuRows *cpuRows = nullptr;
#endif
    };

    void addViewOptions(QMenu *menu, const QString &heading, QComboBox *combo)
    {
        menu->addSection(heading);
        for (int index = 0; index < combo->count(); ++index) {
            auto *option = menu->addAction(combo->itemText(index));
            option->setCheckable(true);
            option->setChecked(index == combo->currentIndex());
            option->setEnabled(combo->isEnabled());
            connect(option, &QAction::triggered, combo, [combo, index] { combo->setCurrentIndex(index); });
        }
    }

    void adaptToolbar()
    {
        const int em = controls->fontMetrics().horizontalAdvance(QLatin1Char('M'));
        const bool compact = controls->width() < qMax(900, em * 68);
        const bool tight = controls->width() < qMax(560, em * 44);
        const int taskLength = tight ? 9 : compact ? 13 : 22;
        taskLabelAction->setVisible(!tight);
        if (task->minimumContentsLength() != taskLength)
            task->setMinimumContentsLength(taskLength);
#ifdef KS_HAS_TRACE_DETAILS
        const auto analysisLabel = tight ? QStringLiteral("Analyze") : analyzeRange->text();
        if (analyzeRange->iconText() != analysisLabel)
            analyzeRange->setIconText(analysisLabel);
#endif
        if (compact != compactToolbar) {
            compactToolbar = compact;
            displayMenuButton->menu()->hide();
            displayCombos->setVisible(!compact);
            reportButton->setToolButtonStyle(compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
            if (returnViewButton)
                returnViewButton->setToolButtonStyle(compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
        }
        const bool hasReportButton = reportButtonAction->isVisible();
        const int reportWidth = reportButton->sizeHint().width() + controls->layout()->spacing();
        const int fullWidth = controls->sizeHint().width() + (hasReportButton ? 0 : reportWidth);
        const bool showReportButton = fullWidth <= controls->width();
        if (hasReportButton != showReportButton) {
            const bool moveFocus = !showReportButton && reportButton->hasFocus();
            reportButtonAction->setVisible(showReportButton);
            if (moveFocus)
                displayMenuButton->setFocus(Qt::OtherFocusReason);
        }
    }

    QWidget *noticeViewport() const
    {
        return timelineViewport ? timelineViewport : graph;
    }

    QWidget *noticeAnchor() const
    {
#ifdef KS_HAS_TIMELINE_NOTICE_ANCHOR
        return window->graphPtr()->timelineNoticeAnchor();
#else
        return noticeViewport();
#endif
    }

    bool noticeUsesPlaceholder() const { return noticeAnchor() != noticeViewport(); }

    void positionIndexNotice()
    {
        const auto area = indexBanner->parentWidget()->rect().adjusted(8, 8, -8, -8);
        const int width = std::min(area.width(), 360);
        if (width <= 0 || area.height() <= 0)
            return;
        auto *layout = indexBanner->layout();
        const int height = std::min(area.height(), std::max(layout->sizeHint().height(), layout->heightForWidth(width)));
        const auto alignment = indexBanner->parentWidget() == noticeViewport() ? Qt::AlignTrailing | Qt::AlignBottom : Qt::AlignCenter;
        indexBanner->setGeometry(QStyle::alignedRect(indexBanner->layoutDirection(), alignment, QSize(width, height), area));
    }

    void showIndexNotice()
    {
        indexNoticeDelay.stop();
        auto *anchor = noticeAnchor();
        if (indexBanner->parentWidget() != anchor) {
            if (auto *previous = indexBanner->parentWidget(); previous != noticeViewport())
                previous->removeEventFilter(this);
            if (anchor != noticeViewport())
                anchor->installEventFilter(this);
            indexBanner->setParent(anchor);
        }
#ifdef KS_HAS_TIMELINE_NOTICE_ANCHOR
        window->graphPtr()->setTimelinePlaceholderCovered(noticeUsesPlaceholder());
#endif
        status->setTextPainted(false);
        positionIndexNotice();
        indexBanner->show();
        indexBanner->raise();
    }

    void hideIndexNotice()
    {
        indexNoticeActive = false;
        indexNoticeDelay.stop();
        if (indexBanner)
            indexBanner->hide();
#ifdef KS_HAS_TIMELINE_NOTICE_ANCHOR
        window->graphPtr()->setTimelinePlaceholderCovered(false);
#endif
        status->setTextPainted(true);
    }

    int suggestedEmptyTask() const
    {
        return firstWithEndpoints == task->currentIndex() ? -1 : firstWithEndpoints;
    }

    void setTimelineStatus(const QString &message, TimelineNotice notice = TimelineNotice::Hidden, bool ready = false)
    {
        coverageButtonAction->setVisible(ready);
        indexStatusAction->setVisible(!ready);
        if (status->text() != message)
            status->setText(message);
        if (status->toolTip() != message)
            status->setToolTip(message);
        if (!indexNotice)
            return;
        if (notice == TimelineNotice::Hidden) {
            hideIndexNotice();
            return;
        }
        indexNoticeActive = true;
        if (indexNotice->text() != message)
            indexNotice->setText(message);
        const bool pending = notice == TimelineNotice::Progress;
        cancelIndexing->setVisible(pending);
        const bool canSwitchTask = pending && catalogReady && task->count() > 1;
        switchIndexTask->setVisible(canSwitchTask);
        const bool canChooseTask = ready && notice == TimelineNotice::Empty && task->count() > 1;
        emptyTaskAction->setVisible(canChooseTask);
        if (canChooseTask) {
            const int target = suggestedEmptyTask();
            if (target >= 0) {
                emptyTaskAction->setText(QStringLiteral("Try PID %1").arg(task->itemData(target).toList().value(1).toInt()));
                emptyTaskAction->setToolTip(QStringLiteral("Try %1, which has recorded function entry and return events")
                                           .arg(task->itemText(target)));
            } else {
                emptyTaskAction->setText(QStringLiteral("Choose task…"));
                emptyTaskAction->setToolTip(QStringLiteral("Open the task picker without changing the current view"));
            }
        }
        static_cast<QBoxLayout *>(indexBanner->layout())->setDirection(canChooseTask || canSwitchTask
            ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        indexBanner->setAttribute(Qt::WA_TransparentForMouseEvents, !pending && !canChooseTask);
        if (!pending || (noticeUsesPlaceholder() && indexBanner->isHidden())) {
            showIndexNotice();
        } else if (indexBanner->isHidden() && !indexNoticeDelay.isActive()) {
            indexNoticeDelay.start();
        } else if (!indexBanner->isHidden()) {
            positionIndexNotice();
        }
    }

    void adaptSearchToolbar()
    {
        const int spacing = searchPrimary->spacing();
        const int filtersWidth = searchFilters->sizeHint().width() + spacing + searchRange->sizeHint().width();
        const int wideWidth = query->minimumWidth() + filtersWidth +
            searchNavigation->sizeHint().width() + searchStatus->sizeHint().width() + searchClose->sizeHint().width() +
            4 * spacing;
        const int statusWidth = searchStatus->fontMetrics().horizontalAdvance(QStringLiteral("No matches")) +
            2 * searchStatus->margin();
        const int available = searchContent->width();
        const int rowCount = available >= wideWidth ? 1 : available >= filtersWidth + spacing + statusWidth ? 2 : 3;
        if (rowCount == searchToolbarRows)
            return;
        (searchToolbarRows == 1 ? searchPrimary : searchSecondary)->removeWidget(searchFilters);
        auto *previousRange = searchToolbarRows == 1 ? searchPrimary : searchToolbarRows == 2 ? searchSecondary : searchTertiary;
        previousRange->removeWidget(searchRange);
        previousRange->removeWidget(searchStatus);
        searchToolbarRows = rowCount;
        if (rowCount == 1) {
            searchPrimary->insertWidget(1, searchFilters);
            searchPrimary->insertWidget(2, searchRange);
            searchPrimary->insertWidget(4, searchStatus, 1);
        } else {
            searchSecondary->addWidget(searchFilters, 0, rowCount == 3 ? Qt::AlignLeft : Qt::Alignment{});
            auto *rangeRow = rowCount == 2 ? searchSecondary : searchTertiary;
            rangeRow->addWidget(searchRange);
            rangeRow->addWidget(searchStatus, 1);
        }
    }

    void createSearchBar()
    {
        searchBar = new QToolBar(QStringLiteral("Timeline search"), window);
        searchBar->setObjectName(QStringLiteral("funcgraph-timeline-find-toolbar"));
        searchBar->setMovable(false);
        searchBar->setIconSize(QSize(16, 16));
        searchBar->toggleViewAction()->setVisible(false);
        auto *content = searchContent = new QWidget(searchBar);
        content->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto *rows = new QVBoxLayout(content);
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(2);
        searchPrimary = new QHBoxLayout;
        searchSecondary = new QHBoxLayout;
        searchTertiary = new QHBoxLayout;
        for (auto *row : {searchPrimary, searchSecondary, searchTertiary}) {
            row->setContentsMargins(0, 0, 0, 0);
            row->setSpacing(2);
            rows->addLayout(row);
        }
        const auto addButton = [this](QWidget *parent, const char *name, const QString &label, const QIcon &icon = {}) {
            auto *action = new QAction(icon, label, searchBar);
            action->setObjectName(QString::fromLatin1(name));
            auto *button = new QToolButton(parent);
            button->setObjectName(action->objectName() + QStringLiteral("-button"));
            button->setDefaultAction(action);
            button->setToolButtonStyle(icon.isNull() ? Qt::ToolButtonTextOnly : Qt::ToolButtonIconOnly);
            button->setIconSize(searchBar->iconSize());
            button->setAutoRaise(true);
            connect(action, &QAction::changed, button, [action, button] { button->setVisible(action->isVisible()); });
            return std::make_pair(action, button);
        };
        query = new QLineEdit(content);
        query->setObjectName(QStringLiteral("funcgraph-timeline-find-query"));
        query->setAccessibleName(QStringLiteral("Function or blocked location in the selected task"));
        query->setToolTip(QStringLiteral("Enter part of a function name or blocked location. Prefix the full recorded name or location with = for an exact match."));
        query->setPlaceholderText(QStringLiteral("Function name…"));
        query->setClearButtonEnabled(true);
        query->setMinimumWidth(200);
        query->installEventFilter(this);
        searchPrimary->addWidget(query, 2);
        searchFilters = new QWidget(content);
        auto *filters = new QHBoxLayout(searchFilters);
        filters->setContentsMargins(0, 0, 0, 0);
        filters->setSpacing(2);
        searchKind = new QComboBox(searchFilters);
        searchKind->setObjectName(QStringLiteral("funcgraph-timeline-find-kind"));
        searchKind->setAccessibleName(QStringLiteral("Timeline search target"));
        searchKind->setToolTip(QStringLiteral("Search calls, recorded reschedule events, or complete Off-CPU waits."));
        searchKind->addItem(QStringLiteral("All calls"), int(SearchCalls));
        searchKind->addItem(QStringLiteral("Resched: any"), int(SearchReschedule));
        searchKind->addItem(QStringLiteral("Resched: entry"), int(SearchEntry));
        searchKind->addItem(QStringLiteral("Resched: return"), int(SearchReturn));
        searchKind->insertSeparator(searchKind->count());
        searchKind->addItem(QStringLiteral("Off-CPU: any"), int(SearchWaits));
        searchKind->addItem(QStringLiteral("Off-CPU: blocked"), int(SearchBlocked));
        searchKind->addItem(QStringLiteral("Off-CPU: preempted"), int(SearchPreempted));
        searchKind->addItem(QStringLiteral("Off-CPU: runnable"), int(SearchRunnable));
        searchKind->installEventFilter(this);
        filters->addWidget(searchKind);
        searchDuration = new QComboBox(searchFilters);
        searchDuration->setObjectName(QStringLiteral("funcgraph-timeline-find-duration"));
        searchDuration->setAccessibleName(QStringLiteral("Minimum duration"));
        searchDuration->setToolTip(QStringLiteral("Minimum elapsed time of the full wait or call"));
        searchDuration->addItem(QStringLiteral("Duration"), 0);
        for (int ns : {1000, 10000, 100000, 1000000, 10000000, 100000000, 1000000000}) {
            const auto label = QStringLiteral("≥ %1").arg(ns < 1000000 ? QStringLiteral("%1 µs").arg(ns / 1000)
                : ns < 1000000000 ? QStringLiteral("%1 ms").arg(ns / 1000000) : QStringLiteral("1 s"));
            searchDuration->addItem(label, ns);
        }
        searchDuration->installEventFilter(this);
        filters->addWidget(searchDuration);
        searchRange = new QWidget(content);
        auto *range = new QHBoxLayout(searchRange);
        range->setContentsMargins(0, 0, 0, 0);
        range->setSpacing(filters->spacing());
        searchScope = new QComboBox(searchRange);
        searchScope->setObjectName(QStringLiteral("funcgraph-timeline-find-scope"));
        searchScope->setAccessibleName(QStringLiteral("Search time range"));
        searchScope->addItem(QStringLiteral("Whole task"), int(SearchScope::Task));
        searchScope->addItem(QStringLiteral("In view"), int(SearchScope::View));
        searchScope->addItem(QStringLiteral("Between A/B"), int(SearchScope::Markers));
        searchScope->installEventFilter(this);
        range->addWidget(searchScope);
        const auto [refresh, refreshButton] = addButton(searchRange, "funcgraph-timeline-find-refresh-view",
            QStringLiteral("Use current view"), searchBar->style()->standardIcon(QStyle::SP_BrowserReload));
        refreshSearchView = refresh;
        refreshSearchView->setToolTip(QStringLiteral("Replace the saved search range with the current timeline view"));
        refreshSearchView->setVisible(false);
        range->addWidget(refreshButton);
        searchSecondary->addWidget(searchFilters);
        searchSecondary->addWidget(searchRange);
        searchNavigation = new QWidget(content);
        auto *navigation = new QHBoxLayout(searchNavigation);
        navigation->setContentsMargins(0, 0, 0, 0);
        navigation->setSpacing(2);
        const auto [previous, previousButton] = addButton(searchNavigation, "funcgraph-timeline-find-previous",
            QStringLiteral("Previous"), searchBar->style()->standardIcon(QStyle::SP_ArrowBack));
        const auto [next, nextButton] = addButton(searchNavigation, "funcgraph-timeline-find-next",
            QStringLiteral("Next"), searchBar->style()->standardIcon(QStyle::SP_ArrowForward));
        previousMatch = previous;
        nextMatch = next;
        previousMatch->setToolTip(QStringLiteral("Previous match (Shift+F3, or Shift+Enter in the search field)"));
        nextMatch->setToolTip(QStringLiteral("Next match (F3, or Enter in the search field)"));
        navigation->addWidget(previousButton);
        navigation->addWidget(nextButton);
        const auto [results, resultsButton] = addButton(searchNavigation, "funcgraph-timeline-find-results", QStringLiteral("Results"));
        resultsAction = results;
        searchResultsButton = resultsButton;
        resultsAction->setToolTip(QStringLiteral("Browse results (↓ in the search field)"));
        resultsAction->setEnabled(false);
        navigation->addWidget(searchResultsButton);
        searchPrimary->addWidget(searchNavigation);
        createSearchResults();
        searchStatus = new ToolbarStatus(content);
        searchStatus->setObjectName(QStringLiteral("funcgraph-timeline-find-status"));
        searchSecondary->addWidget(searchStatus, 1);
        const auto [closeAction, closeButton] = addButton(content, "funcgraph-timeline-find-close",
            QStringLiteral("Close"), searchBar->style()->standardIcon(QStyle::SP_DialogCloseButton));
        searchClose = closeButton;
        closeAction->setToolTip(QStringLiteral("Close Timeline search (Esc in the search field)"));
        searchPrimary->addWidget(searchClose);
        searchBar->addWidget(content);
        window->addToolBarBreak(Qt::TopToolBarArea);
        window->addToolBar(Qt::TopToolBarArea, searchBar);
        searchBar->hide();
        searchContent->installEventFilter(this);
        connect(refreshSearchView, &QAction::changed, this, &Timeline::adaptSearchToolbar);
        searchTimer.setSingleShot(true);
        connect(&searchTimer, &QTimer::timeout, this, [this] { searchBatch(); });
        rankTimer.setSingleShot(true);
        connect(&rankTimer, &QTimer::timeout, this, [this] { collectDurationRanks(); });
        connect(findAction, &QAction::triggered, this, [this] {
            if (showSearchBar())
                restartSearch();
            focusSearchQuery();
        });
        connect(closeAction, &QAction::triggered, this, [this] { closeSearch(true); });
        connect(query, &QLineEdit::textChanged, this, [this] { restartSearch(true); });
        connect(searchKind, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
            preferredSearchMode = SearchMode(searchKind->currentData().toInt());
            restartSearch();
        });
        connect(searchDuration, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { restartSearch(); });
        const auto captureView = [this] {
            viewSearchWindow.reset();
            restartSearch();
        };
        connect(searchScope, qOverload<int>(&QComboBox::currentIndexChanged), this, captureView);
        connect(refreshSearchView, &QAction::triggered, this, captureView);
        connect(nextMatch, &QAction::triggered, this, [this] { stepMatch(1); });
        connect(previousMatch, &QAction::triggered, this, [this] { stepMatch(-1); });
    }

    void createSearchResults()
    {
        resultsPopup = new QFrame(searchBar, Qt::Popup);
        resultsPopup->setObjectName(QStringLiteral("funcgraph-timeline-results-popup"));
        resultsPopup->setFrameShape(QFrame::StyledPanel);
        auto *layout = new QVBoxLayout(resultsPopup);
        layout->setContentsMargins(1, 1, 1, 1);
        layout->setSpacing(0);
        resultsOrderBar = new QWidget(resultsPopup);
        auto *orderLayout = new QHBoxLayout(resultsOrderBar);
        orderLayout->setContentsMargins(8, 4, 8, 4);
        auto *orderLabel = new QLabel(QStringLiteral("&Order:"), resultsOrderBar);
        resultsOrder = new QComboBox(resultsOrderBar);
        resultsOrder->setObjectName(QStringLiteral("funcgraph-timeline-results-order"));
        resultsOrder->setAccessibleName(QStringLiteral("Result order"));
        resultsOrder->addItem(QString::fromLatin1("Trace time"));
        resultsOrder->addItem(QString::fromLatin1("Longest first"));
        resultsOrder->setToolTip(QStringLiteral("Order this list; Previous and Next in the search bar still follow trace time."));
        orderLabel->setBuddy(resultsOrder);
        rankStatus = new QLabel(QStringLiteral("Showing trace time · sorting…"), resultsOrderBar);
        rankStatus->setObjectName(QStringLiteral("funcgraph-timeline-results-order-status"));
        rankStatus->hide();
        orderLayout->addWidget(orderLabel);
        orderLayout->addWidget(resultsOrder);
        orderLayout->addWidget(rankStatus);
        orderLayout->addStretch(1);
        layout->addWidget(resultsOrderBar);
        resultsTable = new QTableView(resultsPopup);
        resultsTable->setObjectName(QStringLiteral("funcgraph-timeline-results-table"));
        resultsTable->setAccessibleName(QStringLiteral("Timeline search results"));
        resultsTable->setAccessibleDescription(QStringLiteral("Select a row to preview it. Press Enter to open it or use the Copy shortcut to copy it."));
        resultsTable->setContextMenuPolicy(Qt::CustomContextMenu);
        resultsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        resultsTable->setSelectionMode(QAbstractItemView::SingleSelection);
        resultsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        resultsTable->setAlternatingRowColors(true);
        resultsTable->setShowGrid(false);
        resultsTable->setFrameShape(QFrame::NoFrame);
        resultsModel = new SearchResultsModel([this](size_t row, int column, bool rawName) {
            return searchCell(resultPosition(row), column, rawName);
        }, resultsTable);
        resultsTable->setModel(resultsModel);
        auto *vertical = resultsTable->verticalHeader();
        vertical->hide();
        vertical->setSectionResizeMode(QHeaderView::Fixed);
        vertical->setDefaultSectionSize(resultsTable->fontMetrics().height() + 9);
        auto *header = resultsTable->horizontalHeader();
        header->setSectionResizeMode(QHeaderView::Fixed);
        header->setSectionResizeMode(SearchResultsModel::Function, QHeaderView::Stretch);
        resultsTable->setColumnWidth(SearchResultsModel::Cpu, 50);
        resultsTable->setColumnWidth(SearchResultsModel::Depth, 54);
        resultsTable->setColumnWidth(SearchResultsModel::Endpoint, 66);
        resultsTable->installEventFilter(this);
        resultsOrder->installEventFilter(this);
        layout->addWidget(resultsTable);
        resultsFooter = new QWidget(resultsPopup);
        auto *footerLayout = new QHBoxLayout(resultsFooter);
        footerLayout->setContentsMargins(4, 2, 6, 3);
        auto *preview = new QVBoxLayout;
        preview->setSpacing(0);
        resultsSymbol = new ToolbarStatus(resultsFooter, Qt::ElideMiddle);
        resultsSymbol->setObjectName(QStringLiteral("funcgraph-timeline-results-symbol"));
        auto symbolFont = resultsSymbol->font();
        symbolFont.setWeight(QFont::DemiBold);
        resultsSymbol->setFont(symbolFont);
        resultsSymbol->setFixedHeight(resultsSymbol->fontMetrics().height() + 5);
        resultsSummary = new ToolbarStatus(resultsFooter);
        resultsSummary->setObjectName(QStringLiteral("funcgraph-timeline-results-summary"));
        resultsSummary->setFixedHeight(resultsSummary->fontMetrics().height() + 4);
        preview->addWidget(resultsSymbol);
        preview->addWidget(resultsSummary);
        resultsOpen = new QPushButton(QStringLiteral("Open"), resultsFooter);
        resultsOpen->setObjectName(QStringLiteral("funcgraph-timeline-results-open"));
        resultsOpen->setAccessibleName(QStringLiteral("Open selected result"));
        resultsOpen->setToolTip(QStringLiteral("Open the highlighted result in Timeline and Events (Enter)."));
        resultsOpen->setEnabled(false);
        resultsOpen->installEventFilter(this);
        footerLayout->addLayout(preview, 1);
        footerLayout->addWidget(resultsOpen, 0, Qt::AlignVCenter);
        layout->addWidget(resultsFooter);
        connect(resultsAction, &QAction::triggered, this, [this] { openSearchResults(); });
        connect(resultsTable, &QTableView::doubleClicked, this, [this](const QModelIndex &index) { chooseSearchResult(index); });
        connect(resultsTable, &QTableView::customContextMenuRequested, this, [this](const QPoint &point) { showResultMenu(point); });
        connect(resultsOpen, &QPushButton::clicked, this, [this] { chooseSearchResult(resultsTable->currentIndex()); });
        connect(resultsTable->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this](const QModelIndex &index) {
            if (!restoringResultOrder && index.isValid())
                previewedResult = resultPosition(size_t(index.row()));
            updateResultSummary(index);
        });
        connect(resultsOrder, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { updateResultOrder(); });
        resultsPopup->installEventFilter(this);
    }

    QStringList resultFields(const QModelIndex &index) const
    {
        if (!resultsPopup->isVisible() || !index.isValid() || index.row() >= resultsModel->rowCount())
            return {};
        const auto position = resultPosition(size_t(index.row()));
        QStringList fields;
        fields.reserve(SearchResultsModel::Count);
        for (int column = 0; column < SearchResultsModel::Count; ++column)
            fields << searchCell(position, column, column == SearchResultsModel::Function).toString();
        return fields;
    }

    void showResultMenu(const QPoint &point)
    {
        const auto index = resultsTable->indexAt(point);
        const auto fields = resultFields(index);
        if (fields.isEmpty())
            return;
        resultsTable->setCurrentIndex(index);
        if (!resultsCopyMenu) {
            resultsCopyMenu = new QMenu(resultsTable);
            resultsCopyMenu->setObjectName(QStringLiteral("funcgraph-timeline-results-copy-menu"));
        }
        resultsCopyMenu->clear();
        const auto addCopy = [this](const QString &label, const QString &value) {
            if (!value.isEmpty())
                resultsCopyMenu->addAction(label, this, [value] { QApplication::clipboard()->setText(value); });
        };
        addCopy(searchingWaits() ? QStringLiteral("Copy blocked location") : QStringLiteral("Copy function name"),
                fields[SearchResultsModel::Function]);
        addCopy(QStringLiteral("Copy trace time"), fields[SearchResultsModel::Time]);
        addCopy(QStringLiteral("Copy row"), fields.join(QLatin1Char('\t')));
        QToolTip::hideText();
        resultsCopyMenu->popup(resultsTable->viewport()->mapToGlobal(point));
    }

    void updateResultSummary(const QModelIndex &index)
    {
        resultsOpen->setEnabled(index.isValid());
        if (!index.isValid()) {
            resultsSymbol->setText({});
            resultsSummary->setText({});
            return;
        }
        const auto position = resultPosition(size_t(index.row()));
        const auto cpu = searchCell(position, SearchResultsModel::Cpu).toString();
        const auto endpoint = searchCell(position, SearchResultsModel::Endpoint).toString();
        const auto name = searchCell(position, SearchResultsModel::Function, true).toString();
        auto summary = QStringLiteral("CPU %1 · %2").arg(cpu, endpoint);
        if (!searchingWaits())
            summary += QStringLiteral(" · Depth %1").arg(searchCell(position, SearchResultsModel::Depth).toString());
        const auto symbol = name.isEmpty() && searchingWaits() ? QStringLiteral("No blocked location recorded") : name;
        resultsSymbol->setText(symbol);
        resultsSymbol->setToolTip(QStringLiteral("<qt>%1</qt>").arg(symbol.toHtmlEscaped()));
        resultsSummary->setText(summary);
        resultsSummary->setToolTip(QStringLiteral("<qt>%1</qt>").arg(summary.toHtmlEscaped()));
    }

    int layoutSearchResults(int availableWidth)
    {
        using Column = SearchResultsModel;
        const bool waits = searchingWaits();
        const auto metrics = resultsTable->fontMetrics();
        const auto *data = window->traceDataStore();
        const auto first = data->rows()[0]->ts, last = data->rows()[data->size() - 1]->ts;
        const auto span = int64_t(std::min(uint64_t(last) - uint64_t(first), uint64_t(std::numeric_limits<int64_t>::max())));
        QChar widestDigit = QLatin1Char('0');
        int digitWidth = metrics.horizontalAdvance(widestDigit);
        for (char digit = '1'; digit <= '9'; ++digit) {
            const int advance = metrics.horizontalAdvance(QLatin1Char(digit));
            if (advance > digitWidth) {
                widestDigit = QLatin1Char(digit);
                digitWidth = advance;
            }
        }
        const auto numericWidth = [&](QString label) {
            for (auto &character : label)
                if (character.isDigit())
                    character = widestDigit;
            return metrics.horizontalAdvance(label);
        };
        const int timeWidth = std::max({metrics.horizontalAdvance(QStringLiteral("Trace time")),
                                       numericWidth(traceTimestamp(first)), numericWidth(traceTimestamp(last))}) + 16;
        int durationWidth = metrics.horizontalAdvance(QStringLiteral("Duration"));
        if (waits && !searchCanCompareWaitCpus)
            durationWidth = std::max(durationWidth, metrics.horizontalAdvance(QStringLiteral("Unverified")));
        for (const auto upper : {int64_t(999), int64_t(999999), int64_t(999999999), span})
            durationWidth = std::max(durationWidth, numericWidth(traceDuration(std::min(upper, span))));
        durationWidth += 16;
        resultsTable->setColumnWidth(Column::Time, timeWidth);
        resultsTable->setColumnWidth(Column::Duration, durationWidth);
        const int cpuWidth = 50;
        const int depthWidth = waits ? 0 : 54;
        const int endpointWidth = waits ? metrics.horizontalAdvance(QStringLiteral("State at switch-out")) + 18 : 66;
        const int scrollWidth = resultsTable->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, resultsTable);
        const int fixedWidth = timeWidth + durationWidth + scrollWidth + 4;
        const int wideWidth = fixedWidth + cpuWidth + depthWidth + endpointWidth;
        const int width = std::min(availableWidth, wideWidth + 280);
        const bool compact = width < wideWidth + 176;
        resultsTable->setColumnHidden(Column::Cpu, compact);
        resultsTable->setColumnHidden(Column::Depth, compact || waits);
        resultsTable->setColumnHidden(Column::Endpoint, compact);
        if (!compact)
            resultsTable->setColumnWidth(Column::Endpoint, endpointWidth);
        return width;
    }

    void openSearchResults()
    {
        if (!resultsModel->rowCount() || searchBar->isHidden())
            return;
        const QWidget *anchor = searchResultsButton->isVisible() ? static_cast<QWidget *>(searchResultsButton) : query;
        auto *display = QGuiApplication::screenAt(anchor->mapToGlobal(anchor->rect().center()));
        const auto bounds = (display ? display : window->screen())->availableGeometry();
        const QRect toolbar(searchBar->mapToGlobal(QPoint()), searchBar->size());
        const int firstColumn = std::max(toolbar.left(), bounds.left());
        const int lastColumn = std::min(toolbar.right(), bounds.right());
        const bool overlapsScreen = firstColumn <= lastColumn;
        const int leftLimit = overlapsScreen ? firstColumn : bounds.left();
        const int rightLimit = overlapsScreen ? lastColumn : bounds.right();
        const int width = layoutSearchResults(rightLimit - leftLimit + 1);
        const int left = qBound(leftLimit, query->mapToGlobal(QPoint()).x(), rightLimit - width + 1);
        const int contentHeight = resultsOrderBar->sizeHint().height() + resultsTable->horizontalHeader()->height() +
            std::min(12, resultsModel->rowCount()) * resultsTable->verticalHeader()->defaultSectionSize() + resultsFooter->sizeHint().height() + 4;
        const int preferredHeight = std::max(contentHeight, resultsPopup->minimumSizeHint().height());
        const int above = qBound(bounds.top(), toolbar.top(), bounds.bottom() + 1);
        const int below = qBound(bounds.top(), toolbar.bottom() + 1, bounds.bottom() + 1);
        const int roomAbove = above - bounds.top();
        const int roomBelow = bounds.bottom() + 1 - below;
        const bool placeBelow = preferredHeight <= roomBelow || roomBelow >= roomAbove;
        const int room = placeBelow ? roomBelow : roomAbove;
        const int height = std::min(preferredHeight, room ? room : bounds.height());
        const int top = room ? (placeBelow ? below : above - height) : bounds.top();
        resultsPopup->setGeometry(left, top, width, height);
        resultsPopup->show();
        updateResultOrder(true);
        resultsTable->setFocus(Qt::PopupFocusReason);
    }

    bool isDurationOrder() const { return resultsOrder->currentIndex() == 1; }

    size_t resultPosition(size_t row) const
    {
        return appliedDurationOrder && rankedOrder && row < rankedOrder->size() ? rankedOrder->positionAt(row) : row;
    }

    static bool rankBefore(const RankedMatch &left, const RankedMatch &right)
    {
        return left.elapsed != right.elapsed ? left.elapsed > right.elapsed : left.position < right.position;
    }

    static bool rankDurationBuckets(DurationOrder &order, const QThread &worker)
    {
        constexpr size_t minimumRows = 16384;
        constexpr size_t bucketLimit = 4096;
        constexpr size_t cancellationRows = 4096;
        constexpr size_t temporaryByteLimit = 32 * 1024 * 1024;
        auto &ranking = order.comparisons;
        if (ranking.size() < minimumRows || ranking.size() > temporaryByteLimit / sizeof(uint32_t))
            return false;
        int64_t shortest = ranking.front().elapsed, longest = shortest;
        for (size_t index = 1; index < ranking.size(); ++index) {
            const auto elapsed = ranking[index].elapsed;
            shortest = std::min(shortest, elapsed);
            longest = std::max(longest, elapsed);
            if (uint64_t(longest) - uint64_t(shortest) >= bucketLimit)
                return false;
            if (index % cancellationRows == 0 && worker.isInterruptionRequested())
                return true;
        }
        const auto bucket = [longest](int64_t elapsed) { return size_t(uint64_t(longest) - uint64_t(elapsed)); };
        std::vector<uint32_t> offsets(bucket(shortest) + 1);
        for (size_t index = 0; index < ranking.size(); ++index) {
            if (index % cancellationRows == 0 && worker.isInterruptionRequested())
                return true;
            ++offsets[bucket(ranking[index].elapsed)];
        }
        uint32_t first = 0;
        for (auto &offset : offsets) {
            const auto count = offset;
            offset = first;
            first += count;
        }
        std::vector<uint32_t> positions(ranking.size());
        for (size_t index = 0; index < ranking.size(); ++index) {
            if (index % cancellationRows == 0 && worker.isInterruptionRequested())
                return true;
            const auto &match = ranking[index];
            positions[offsets[bucket(match.elapsed)]++] = uint32_t(match.position);
        }
        std::vector<RankedMatch>().swap(ranking);
        order.longest = longest;
        order.bucketEnds = std::move(offsets);
        order.positions = std::move(positions);
        return true;
    }

    std::optional<size_t> resultRow(size_t position) const
    {
        if (!appliedDurationOrder || !rankedOrder)
            return position;
        const RankedMatch key{matchDuration(matches[position]), position};
        if (!rankedOrder->bucketEnds.empty()) {
            const auto bucket = uint64_t(rankedOrder->longest) - uint64_t(key.elapsed);
            const auto &ends = rankedOrder->bucketEnds;
            if (bucket >= ends.size())
                return std::nullopt;
            const auto &positions = rankedOrder->positions;
            const auto first = positions.cbegin() + (bucket ? ends[bucket - 1] : 0);
            const auto last = positions.cbegin() + ends[bucket];
            const auto found = std::lower_bound(first, last, position);
            return found != last && *found == position ? std::optional<size_t>(found - positions.cbegin()) : std::nullopt;
        }
        const auto &comparisons = rankedOrder->comparisons;
        const auto found = std::lower_bound(comparisons.cbegin(), comparisons.cend(), key, rankBefore);
        if (found == comparisons.cend() || found->position != position)
            return std::nullopt;
        return size_t(found - comparisons.cbegin());
    }

    void updateResultOrder(bool opening = false)
    {
        const bool duration = isDurationOrder();
        if (!duration)
            cancelDurationRanking();
        const bool ranking = duration && lastOrderedMatchDuration == unorderedMatchDuration && !rankedOrder && matches.size() > 1;
        const bool nextOrder = duration && bool(rankedOrder);
        const bool orderChanged = appliedDurationOrder != nextOrder;
        const QScopedValueRollback<bool> restoring(restoringResultOrder, true);
        if (orderChanged) {
            appliedDurationOrder = nextOrder;
            resultsModel->resetOrder();
        }
        rankStatus->setVisible(ranking);
        if (!resultsPopup->isVisible() || !resultsModel->rowCount())
            return;
        if (ranking && !rankingInput && !rankWorker) {
            rankingInput = std::make_shared<DurationOrder>();
            rankingInput->comparisons.reserve(matches.size());
            rankTimer.start(0);
        }
        if (!opening && !orderChanged && resultsTable->currentIndex().isValid())
            return;
        const auto total = size_t(resultsModel->rowCount());
        const auto position = previewedResult ? previewedResult : matchPosition;
        size_t row = 0;
        if (position && *position < matches.size()) {
            const auto candidate = resultRow(*position);
            if (candidate && *candidate < total)
                row = *candidate;
        }
        const auto index = resultsModel->index(int(row), 0);
        resultsTable->setCurrentIndex(index);
        const auto saved = opening ? std::exchange(resultScroll, {}) : std::nullopt;
        if (saved && saved->byDuration == appliedDurationOrder) {
            auto *scroll = resultsTable->verticalScrollBar();
            scroll->setValue(saved->offset);
            const int firstVisible = resultsTable->rowAt(0);
            if (firstVisible >= 0 && !resultsTable->viewport()->rect().intersects(resultsTable->visualRect(index))) {
                resultsTable->setCurrentIndex(resultsModel->index(firstVisible, 0));
                previewedResult = resultPosition(size_t(firstVisible));
                scroll->setValue(saved->offset);
            }
        } else {
            resultsTable->scrollTo(index, QAbstractItemView::PositionAtCenter);
        }
        updateResultSummary(resultsTable->currentIndex());
    }

    void cancelDurationRanking()
    {
        rankTimer.stop();
        rankingInput.reset();
        if (rankWorker) {
            ++rankingRevision;
            rankWorker->requestInterruption();
        }
    }

    void collectDurationRanks()
    {
        QElapsedTimer budget;
        budget.start();
        const auto total = matches.size();
        auto &input = rankingInput->comparisons;
        do {
            const auto end = std::min(total, input.size() + indexBatchRows);
            while (input.size() < end)
                input.push_back({matchDuration(matches[input.size()]), input.size()});
        } while (input.size() < total && !budget.hasExpired(indexBudgetMs));
        if (input.size() < total) {
            rankTimer.start(1);
            return;
        }
        const auto ranking = std::exchange(rankingInput, {});
        const auto revision = rankingRevision;
        rankWorker = QThread::create([ranking] {
            auto *thread = QThread::currentThread();
            if (thread->isInterruptionRequested() || rankDurationBuckets(*ranking, *thread))
                return;
            struct Interrupted {};
            size_t comparisons = 0;
            try {
                std::sort(ranking->comparisons.begin(), ranking->comparisons.end(), [&](const RankedMatch &left, const RankedMatch &right) {
                    if (++comparisons % 4096 == 0 && thread->isInterruptionRequested())
                        throw Interrupted{};
                    return rankBefore(left, right);
                });
            } catch (const Interrupted &) {
            }
        });
        rankWorker->setParent(this);
        rankWorker->setObjectName(QStringLiteral("funcgraph-timeline-duration-worker"));
        connect(rankWorker, &QThread::finished, this, [this, ranking, revision] {
            auto *worker = std::exchange(rankWorker, nullptr);
            worker->wait();
            delete worker;
            if (revision == rankingRevision)
                rankedOrder = ranking;
            if (resultsPopup->isVisible() && isDurationOrder())
                updateResultOrder();
        }, Qt::QueuedConnection);
        rankWorker->start();
    }

    void dismissSearchResults()
    {
        if (!resultsPopup->isVisible())
            return;
        resultsPopup->hide();
        query->setFocus(Qt::ShortcutFocusReason);
    }

    void chooseSearchResult(const QModelIndex &index)
    {
        if (!resultsPopup->isVisible() || !index.isValid())
            return;
        const auto position = resultPosition(size_t(index.row()));
        std::optional<ResultScroll> listOrigin;
        if (resultsTable->viewport()->rect().intersects(resultsTable->visualRect(index)))
            listOrigin = ResultScroll{resultsTable->verticalScrollBar()->value(), appliedDurationOrder};
        dismissSearchResults();
        jumpToMatch(position, listOrigin);
    }

    void resetSearchPosition()
    {
        if (!matchPosition)
            return;
        matchPosition.reset();
        showSearchResults();
    }

    void showSearchResults()
    {
        const auto total = qulonglong(matches.size());
        previousMatch->setEnabled(total > 0);
        nextMatch->setEnabled(total > 0);
        resultsAction->setEnabled(total > 0);
        resultsModel->setCount(matches.size());
        if (!total)
            searchStatus->setText(searchingWaits() ? QStringLiteral("No matching Off-CPU waits")
                : searchSampleMask() ? QStringLiteral("No matching reschedule events") : QStringLiteral("No matching calls in current filters"),
                QStringLiteral("No matches"));
        else if (matchPosition)
            searchStatus->setText(QStringLiteral("%1 / %2").arg(qulonglong(*matchPosition + 1)).arg(total));
        else if (searchingWaits())
            searchStatus->setText(total == 1 ? QStringLiteral("1 matching wait") : QStringLiteral("%1 matching waits").arg(total),
                                  QStringLiteral("%1 found").arg(total));
        else if (searchSampleMask())
            searchStatus->setText(total == 1 ? QStringLiteral("1 matching event") : QStringLiteral("%1 matching events").arg(total),
                                  QStringLiteral("%1 found").arg(total));
        else
            searchStatus->setText(total == 1 ? QStringLiteral("1 matching call") : QStringLiteral("%1 matching calls").arg(total),
                                  QStringLiteral("%1 found").arg(total));
    }

    SearchScope currentSearchScope() const { return SearchScope(searchScope->currentData().toInt()); }

    std::optional<SearchWindow> markerSearchWindow() const
    {
        const auto *data = window->traceDataStore();
        auto *markers = window->traceMarkers();
        const auto first = markers->markerAPos(), second = markers->markerBPos();
        if (first < 0 || second < 0 || first >= data->size() || second >= data->size())
            return std::nullopt;
        const auto left = data->rows()[first]->ts, right = data->rows()[second]->ts;
        return SearchWindow{std::min(left, right), std::max(left, right)};
    }

    void narrowSearch()
    {
        const auto samples = searchSampleMask();
        const auto waitMode = searchingWaits();
        const auto *waitLane = waitMode ? &waits.laneForCpu(cpu->currentData().toInt()) : nullptr;
        searchEnd = waitLane ? waitLane->size() : samples ? calls.rescheduleOrder.size() : calls.calls.size();
        searchFirstRow = 0;
        if (!searchWindow || (waitLane && !searchEnd))
            return;
        const auto *data = window->traceDataStore();
        auto **rows = data->rows();
        auto **end = rows + data->size();
        searchFirstRow = std::lower_bound(rows, end, searchWindow->first,
            [](const kshark_entry *row, int64_t time) { return row->ts < time; }) - rows;
        const ssize_t after = std::upper_bound(rows + searchFirstRow, end, searchWindow->second,
            [](int64_t time, const kshark_entry *row) { return time < row->ts; }) - rows;
        if (waitLane) {
            const auto firstSpan = std::lower_bound(waits.spans.cbegin(), waits.spans.cend(), searchFirstRow,
                [](const Wait &wait, ssize_t row) { return wait.in < row; });
            const auto afterSpan = std::lower_bound(firstSpan, waits.spans.cend(), after,
                [](const Wait &wait, ssize_t row) { return wait.out < row; }) - waits.spans.cbegin();
            const auto first = firstSpan - waits.spans.cbegin();
            const auto &subset = waitLane->subset;
            if (subset.empty()) {
                searchPosition = first;
                searchEnd = afterSpan;
            } else {
                const auto start = std::lower_bound(subset.cbegin(), subset.cend(), size_t(first));
                searchPosition = start - subset.cbegin();
                searchEnd = std::lower_bound(start, subset.cend(), size_t(afterSpan)) - subset.cbegin();
            }
        } else if (samples) {
            const auto rowBefore = [this](const RescheduleReference &sample, ssize_t row) {
                const auto &call = calls.calls[sample.callIndex];
                return (sample.returning ? call.exit : call.entry) < row;
            };
            const auto &events = calls.rescheduleOrder;
            const auto first = std::lower_bound(events.cbegin(), events.cend(), searchFirstRow, rowBefore);
            searchPosition = first - events.cbegin();
            searchEnd = std::lower_bound(first, events.cend(), after, rowBefore) - events.cbegin();
        } else {
            searchEnd = std::lower_bound(calls.calls.cbegin(), calls.calls.cend(), after,
                [](const Call &call, ssize_t row) { return call.entry < row; }) - calls.calls.cbegin();
        }
        searchBegin = searchPosition;
    }

    bool showSearchBar()
    {
        if (!searchBar->isHidden())
            return false;
        searchBar->show();
        viewSearchWindow.reset();
        return true;
    }

    void focusSearchQuery()
    {
        query->setFocus(Qt::ShortcutFocusReason);
        query->selectAll();
    }

    void findFunction(const QString &name, std::optional<SearchScope> scope = {})
    {
        openExactSearch(SearchCalls, name, scope);
    }

    void findBlockedLocation(const QString &location)
    {
        openExactSearch(SearchBlocked, location);
    }

    void openExactSearch(SearchMode mode, const QString &text, std::optional<SearchScope> scope = {})
    {
        const auto exactQuery = QLatin1Char('=') + text;
        if (!showSearchBar() && searchMode == mode && query->text() == exactQuery &&
            (!scope || currentSearchScope() == *scope)) {
            focusSearchQuery();
            return;
        }
        {
            const QSignalBlocker blockKind(searchKind), blockQuery(query), blockScope(searchScope);
            preferredSearchMode = mode;
            searchKind->setCurrentIndex(searchKind->findData(int(mode)));
            if (scope)
                searchScope->setCurrentIndex(searchScope->findData(int(*scope)));
            const bool targetWaitMode = mode >= SearchWaits;
            if (searchingWaits() != targetWaitMode)
                (targetWaitMode ? storedWaitQuery : storedCallQuery) = exactQuery;
            else
                query->setText(exactQuery);
        }
        restartSearch();
        focusSearchQuery();
    }

    void restartSearch(bool editing = false)
    {
        searchTimer.stop();
        const auto previousWindow = searchWindow;
        if (!editing)
            searchRefinement.reset();
        resultsPopup->hide();
        previewedResult.reset();
        resultScroll.reset();
        resultsAction->setEnabled(false);
        resultsModel->setCount(0);
        cancelDurationRanking();
        appliedDurationOrder = false;
        lastOrderedMatchDuration = std::numeric_limits<int64_t>::max();
        rankedOrder.reset();
        matches.clear();
        matchingSymbols.clear();
        matchPosition.reset();
        searchPosition = searchBegin = searchEnd = 0;
        searchWindow.reset();
        pendingStep = 0;
        previousMatch->setEnabled(false);
        nextMatch->setEnabled(false);
        if (searchBar->isHidden())
            return;
        const bool previousWaitMode = searchingWaits();
        searchMode = SearchMode(searchKind->currentData().toInt());
        minimumDuration = searchDuration->currentData().toInt();
        const bool waitMode = searchingWaits();
        searchCanCompareWaitCpus = !waitMode || recordedTextClock(stream).crossCpuWarning.isEmpty();
        searchDuration->setToolTip(searchCanCompareWaitCpus ? QStringLiteral("Minimum elapsed time of the full wait or call")
            : QStringLiteral("Minimum elapsed time of the full wait. Unverified cross-CPU durations only match without a minimum."));
        if (previousWaitMode != waitMode) {
            const QSignalBlocker block(query);
            (previousWaitMode ? storedWaitQuery : storedCallQuery) = query->text();
            query->setText(waitMode ? storedWaitQuery : storedCallQuery);
        }
        query->setPlaceholderText(waitMode ? QStringLiteral("Blocked location (optional)…") : QStringLiteral("Function name…"));
        resultsModel->setWaits(waitMode);
        searchText = query->text().trimmed();
        searchExact = searchText.startsWith(QLatin1Char('='));
        if (searchExact)
            searchText.remove(0, 1);
        searchSymbolHashes.clear();
        if (searchExact && !waitMode && !searchText.isEmpty())
            searchSymbolHashes.push_back(sliceNameHash(searchText));
        const auto scope = currentSearchScope();
        refreshSearchView->setVisible(scope == SearchScope::View);
        if (scope == SearchScope::Markers && !loading)
            searchWindow = markerSearchWindow();
        if (scope == SearchScope::View && !loading && indexed) {
            if (!viewSearchWindow) {
                const auto *histo = graph->model()->histo();
                viewSearchWindow = SearchWindow{histo->min, histo->max};
            }
            searchWindow = viewSearchWindow;
        }
        QString scopeHint = QStringLiteral("Limit matches by time. Calls and waits may overlap the range; reschedule events must fall inside it.");
        if (scope == SearchScope::View && searchWindow)
            scopeHint = QStringLiteral("Saved view: %1 – %2\nUse the refresh button to replace this range.")
                .arg(traceTimestamp(searchWindow->first), traceTimestamp(searchWindow->second));
        else if (scope == SearchScope::Markers && !searchWindow)
            scopeHint = QStringLiteral("Set both A and B to search between them.");
        searchScope->setToolTip(scopeHint);
        if (scope == SearchScope::Markers && !searchWindow && !loading) {
            searchStatus->setText(QStringLiteral("Set both A and B to search between them"), QStringLiteral("Set A and B"));
        } else if (!indexed) {
            searchStatus->setText(QStringLiteral("Waiting for task index…"), QStringLiteral("Indexing…"));
        } else if (waitMode ? waits.spans.empty() : lanes.empty()) {
            searchStatus->setText(waitMode ? QStringLiteral("No complete Off-CPU waits in this task") : QStringLiteral("No complete calls in this task"),
                                  waitMode ? QStringLiteral("No waits") : QStringLiteral("No calls"));
        } else if (searchExact && searchText.isEmpty()) {
            searchStatus->setText(waitMode ? QStringLiteral("Enter a full blocked location after =") :
                                  QStringLiteral("Enter a full function name after ="), QStringLiteral("Text after ="));
        } else if (searchText.isEmpty() && searchMode == SearchCalls && !minimumDuration && scope == SearchScope::Task) {
            searchStatus->setText(QStringLiteral("Search current task, CPU and call levels"), QStringLiteral("Ready"));
        } else {
            narrowSearch();
            searchDomainSize = searchEnd - searchBegin;
            if (searchRefinement && (searchExact || previousWindow != searchWindow ||
                    !searchText.contains(searchRefinement->text, Qt::CaseInsensitive)))
                searchRefinement.reset();
            if (searchRefinement) {
                searchPosition = searchBegin = 0;
                searchEnd = searchRefinement->positions.size();
            }
            searchStatus->setText(QStringLiteral("Searching…"));
            searchTimer.start(editing && !searchRefinement ? 35 : 0);
        }
    }

    void closeSearch(bool focusGraph = false)
    {
        searchBar->hide();
        restartSearch();
        if (focusGraph)
            graph->setFocus(Qt::ShortcutFocusReason);
    }

    struct SearchCandidate {
        const Call &call;
        ssize_t row;
        uint8_t endpoint;
    };

    bool searchingWaits() const { return searchMode >= SearchWaits; }

    void updateSearchModes()
    {
        const bool hasCalls = !lanes.empty();
        const bool hasWaits = !waits.spans.empty();
        auto *model = qobject_cast<QStandardItemModel *>(searchKind->model());
        const QSignalBlocker block(searchKind);
        if (model) {
            for (int index = 0; index < searchKind->count(); ++index) {
                const auto mode = searchKind->itemData(index);
                if (mode.isValid())
                    model->item(index)->setEnabled(mode.toInt() >= SearchWaits ? hasWaits : hasCalls);
            }
        }
        searchKind->setEnabled(hasCalls || hasWaits);
        auto mode = preferredSearchMode;
        if (mode >= SearchWaits && !hasWaits)
            mode = SearchCalls;
        else if (mode < SearchWaits && !hasCalls && hasWaits)
            mode = SearchWaits;
        searchKind->setCurrentIndex(searchKind->findData(int(mode)));
    }

    int searchSampleMask() const
    {
        switch (searchMode) {
        case SearchReschedule: return EntryReschedule | ReturnReschedule;
        case SearchEntry: return EntryReschedule;
        case SearchReturn: return ReturnReschedule;
        default: return 0;
        }
    }

    SearchCandidate searchCandidate(size_t index) const
    {
        if (searchSampleMask()) {
            const auto sample = calls.rescheduleOrder[index];
            const auto &call = calls.calls[sample.callIndex];
            return {call, sample.returning ? call.exit : call.entry, sample.returning ? ReturnReschedule : EntryReschedule};
        }
        const auto &call = calls.calls[index];
        return {call, call.entry, 0};
    }

    ssize_t searchMatchRow(size_t index) const
    {
        return searchingWaits() ? waits.spans[index].out : searchCandidate(index).row;
    }

    int64_t waitSearchDuration(const Wait &wait, kshark_entry *const *rows) const
    {
        return waitEndpointsComparable(wait.out, wait.in, rows, searchCanCompareWaitCpus)
            ? rows[wait.in]->ts - rows[wait.out]->ts : unverifiedWaitDuration;
    }

    int64_t matchDuration(size_t index) const
    {
        auto **rows = window->traceDataStore()->rows();
        if (searchingWaits())
            return waitSearchDuration(waits.spans[index], rows);
        const auto &call = searchCandidate(index).call;
        return callEndTime(call, rows) - rows[call.entry]->ts;
    }

    QVariant waitSearchCell(const Wait &wait, int column) const
    {
        auto **rows = window->traceDataStore()->rows();
        const auto *out = rows[wait.out];
        switch (column) {
        case SearchResultsModel::Function: return wait.where;
        case SearchResultsModel::Time: return traceTimestamp(out->ts);
        case SearchResultsModel::Cpu: return out->cpu;
        case SearchResultsModel::Endpoint: return waitStateName(wait.state);
        default: return {};
        }
    }

    QVariant searchCell(size_t position, int column, bool rawName = false) const
    {
        if (!indexed || loading || position >= matches.size())
            return {};
        const auto index = matches[position];
        if (column == SearchResultsModel::Duration) {
            const auto elapsed = matchDuration(index);
            return searchingWaits() && elapsed == unverifiedWaitDuration ? QStringLiteral("Unverified") : traceDuration(elapsed);
        }
        if (searchingWaits())
            return waitSearchCell(waits.spans[index], column);
        const auto candidate = searchCandidate(index);
        auto **rows = window->traceDataStore()->rows();
        const auto *entry = rows[candidate.row];
        switch (column) {
        case SearchResultsModel::Function: {
            const auto *symbol = symbols.find(candidate.call.address);
            return !symbol ? QStringLiteral("0x%1").arg(candidate.call.address, 0, 16)
                : rawName ? symbol->name : symbol->label;
        }
        case SearchResultsModel::Time: return traceTimestamp(entry->ts);
        case SearchResultsModel::Cpu: return entry->cpu;
        case SearchResultsModel::Depth: return candidate.call.depth;
        case SearchResultsModel::Endpoint: return QString::fromLatin1(candidate.endpoint == ReturnReschedule ? "Return" : "Entry");
        default: return {};
        }
    }

    bool matchesSearchText(const QString &text) const
    {
        return searchExact ? text == searchText : text.contains(searchText, Qt::CaseInsensitive);
    }

    bool prepareSearchSymbols(bool searchSamples)
    {
        constexpr size_t maxCatalog = 4096, maxHashes = 8;
        const auto catalogLimit = searchSamples ? size_t(indexBatchRows)
            : std::clamp(searchDomainSize / callRangeBlock, size_t(indexBatchRows), maxCatalog);
        if (size_t(symbols.entries.size()) > catalogLimit)
            return true;

        searchSymbolHashes.clear();
        for (const auto &symbol : std::as_const(symbols.entries)) {
            if (!matchesSearchText(symbol.name) ||
                std::find(searchSymbolHashes.cbegin(), searchSymbolHashes.cend(), symbol.hash) != searchSymbolHashes.cend())
                continue;
            if (searchSymbolHashes.size() == maxHashes) {
                searchSymbolHashes.clear();
                return true;
            }
            searchSymbolHashes.push_back(symbol.hash);
        }
        return !searchSymbolHashes.empty();
    }

    void searchBatch()
    {
        if (!enabled || !indexed || loading || searchBar->isHidden())
            return;
        const auto searchSamples = searchSampleMask();
        const auto waitMode = searchingWaits();
        const auto total = searchEnd;
        if (searchPosition == total) {
            finishSearch();
            return;
        }
        if (!searchRefinement && !waitMode && searchPosition == searchBegin && !searchText.isEmpty() &&
            !prepareSearchSymbols(searchSamples)) {
            finishSearch();
            return;
        }
        auto **rows = window->traceDataStore()->rows();
        const int visibleLevels = levels();
        const int highestDepth = visibleLevels ? lanes[visibleLevels - 1].first : -1;
        const int cpuFilter = cpu->currentData().toInt();
        const auto searchStartTime = searchWindow ? searchWindow->first : INT64_MAX;
        const auto *waitLane = waitMode ? &waits.laneForCpu(cpuFilter) : nullptr;
        auto orderedDuration = lastOrderedMatchDuration;
        const auto appendMatch = [&](size_t position, int64_t elapsed) {
            orderedDuration = elapsed <= orderedDuration ? elapsed : unorderedMatchDuration;
            matches.push_back(position);
        };
        QElapsedTimer budget;
        budget.start();
        const bool useBlocks = !searchRefinement && !waitMode && !searchSamples && !calls.blocks.empty() &&
            (searchFirstRow || !searchSymbolHashes.empty());
        do {
            if (useBlocks && searchPosition % callRangeBlock == 0) {
                const auto &block = calls.blocks[searchPosition / callRangeBlock];
                const bool endsBeforeRange = block.endsBefore(searchFirstRow, searchStartTime);
                if (endsBeforeRange || (!searchSymbolHashes.empty() &&
                    std::none_of(searchSymbolHashes.cbegin(), searchSymbolHashes.cend(),
                                 [&](uint32_t hash) { return block.mayContainSymbol(hash); }))) {
                    searchPosition = std::min(total, searchPosition + callRangeBlock);
                    continue;
                }
            }
            const auto end = std::min(total, searchPosition + indexBatchRows);
            for (; searchPosition < end; ++searchPosition) {
                const auto position = searchRefinement ? searchRefinement->positions[searchPosition]
                    : waitLane ? waitLane->spanAt(searchPosition) : searchPosition;
                if (waitLane) {
                    const auto &wait = waits.spans[position];
                    if (!(searchMode == SearchWaits || (searchMode == SearchBlocked && wait.state == Blocked) ||
                          (searchMode == SearchPreempted && wait.state == Preempted) || (searchMode == SearchRunnable && wait.state == Runnable)))
                        continue;
                    const auto elapsed = waitSearchDuration(wait, rows);
                    if ((!minimumDuration || elapsed >= minimumDuration) && (searchText.isEmpty() || matchesSearchText(wait.where)))
                        appendMatch(position, elapsed);
                    continue;
                }
                const auto candidate = searchCandidate(position);
                const auto &call = candidate.call;
                const auto *entry = rows[call.entry];
                if ((searchSamples && !(searchSamples & candidate.endpoint)) || call.exit < 0 ||
                    call.depth > highestDepth || (cpuFilter >= 0 && entry->cpu != cpuFilter))
                    continue;
                if (searchSamples ? call.exit < searchFirstRow : completedCallEndsBefore(call, rows, searchFirstRow, searchStartTime))
                    continue;
                const auto elapsed = callEndTime(call, rows) - entry->ts;
                if (elapsed < minimumDuration)
                    continue;
                if (searchText.isEmpty()) {
                    appendMatch(position, elapsed);
                    continue;
                }
                auto match = matchingSymbols.constFind(call.address);
                if (match == matchingSymbols.cend()) {
                    const auto *symbol = symbols.find(call.address);
                    match = matchingSymbols.insert(call.address, symbol && matchesSearchText(symbol->name));
                }
                if (*match)
                    appendMatch(position, elapsed);
            }
        } while (searchPosition < total && !budget.hasExpired(indexBudgetMs));
        lastOrderedMatchDuration = orderedDuration;
        if (searchPosition < total) {
            searchStatus->setText(QStringLiteral("Searching · %1%").arg(progress(searchPosition - searchBegin, total - searchBegin)));
            searchTimer.start(1);
            return;
        }
        finishSearch();
    }

    void finishSearch()
    {
        constexpr size_t maxRefinementMatches = 4096;
        if (!searchExact && !searchText.isEmpty() && matches.size() <= std::min(maxRefinementMatches, searchDomainSize / 8))
            searchRefinement = SearchRefinement{searchText, matches};
        else
            searchRefinement.reset();
        matchingSymbols.clear();
        showSearchResults();
        const auto step = pendingStep;
        pendingStep = 0;
        if (step)
            stepMatch(step);
    }

    void stepMatch(int direction)
    {
        if (searchTimer.isActive()) {
            pendingStep = direction;
            if (searchPosition == searchBegin) {
                searchTimer.stop();
                searchBatch();
            }
            return;
        }
        if (!indexed || loading || matches.empty() || window->graphPtr()->isBusy())
            return;
        const auto *data = window->traceDataStore();
        const auto *histo = graph->model()->histo();
        size_t position;
        if (matchPosition) {
            position = direction > 0 ? (*matchPosition + 1) % matches.size()
                                     : (*matchPosition + matches.size() - 1) % matches.size();
        } else {
            const auto reference = selected >= 0 && selected < data->size() ? data->rows()[selected]->ts
                                 : direction > 0 ? histo->min : histo->max;
            const auto found = std::lower_bound(matches.cbegin(), matches.cend(), reference,
                [this, data](size_t index, int64_t time) { return data->rows()[searchMatchRow(index)]->ts < time; });
            const auto next = size_t(found - matches.cbegin());
            position = direction > 0 || (found != matches.cend() && data->rows()[searchMatchRow(*found)]->ts == reference)
                ? next % matches.size() : (next + matches.size() - 1) % matches.size();
        }
        jumpToMatch(position);
    }

    ViewPosition currentViewPosition() const
    {
        const auto *histo = graph->model()->histo();
        return {{histo->min, histo->max}, timelineScroll ? timelineScroll->value() : 0};
    }

    void setupTraceOverview()
    {
        auto *parent = hoverRuler->parentWidget();
        auto *layout = parent ? parent->layout() : nullptr;
        if (!layout)
            return;
        for (int index = 0; index < layout->count(); ++index) {
            auto *plotLayout = qobject_cast<QBoxLayout *>(layout->itemAt(index)->layout());
            const int rulerIndex = plotLayout ? plotLayout->indexOf(hoverRuler) : -1;
            if (rulerIndex < 0)
                continue;
            overview = new TraceOverview(window, parent, [this](SearchWindow range) {
                if (!overview->isVisible() || loading || window->graphPtr()->isBusy())
                    return;
                const auto origin = currentViewPosition();
                if (range.second > range.first && range != origin.first && restoreViewPosition({range, origin.second}))
                    rememberViewJump(origin, {}, overview);
#ifdef KS_HAS_TRACE_DETAILS
            }, pickOverviewRange, [this](SearchWindow range) {
                if (!enabled || !indexed || loading || window->graphPtr()->isBusy())
                    return;
                showRangeAnalysis();
                rangeAnalysis->analyzeSelection(range, QStringLiteral("Overview selection"), preferredRangeMetric());
            });
            overview->setAnalysisRanges(analysisRanges.baseline, analysisRanges.current);
#else
            }, nullptr, {});
#endif
            overview->hide();
            plotLayout->insertWidget(rulerIndex, overview);
            break;
        }
    }

    void syncTraceOverview()
    {
        if (overview)
            overview->setVisible(overviewAction->isChecked() && !controls->isHidden());
    }

    void updateReturnViewHint()
    {
        QString hint = QStringLiteral("Back to view (%1)\nRestore the time range and scroll position before the first jump.")
            .arg(returnView->shortcut().toString(QKeySequence::NativeText));
        if (viewOrigin) {
            const auto &filters = viewOrigin->filters;
            if (filters.cpuId)
                hint += QStringLiteral("\nRestore CPU: %1").arg(cpu->itemText(cpu->findData(*filters.cpuId)));
            if (filters.depthLimit)
                hint += QStringLiteral("\nRestore depth: %1").arg(depth->itemText(depth->findData(*filters.depthLimit)));
        }
        hint += QStringLiteral("\nKeep the selection, manual filters, and A/B markers.");
        returnView->setToolTip(hint);
    }

    void rememberViewJump(const ViewPosition &origin, ViewFilters filters = {}, QWidget *focus = nullptr)
    {
        if (!viewOrigin && (filters.cpuId || filters.depthLimit || origin != currentViewPosition())) {
            setViewHistory(ViewReturn{origin, filters, focus, viewReturnClock()});
        } else if (viewOrigin) {
            if (!viewOrigin->filters.cpuId)
                viewOrigin->filters.cpuId = filters.cpuId;
            if (!viewOrigin->filters.depthLimit)
                viewOrigin->filters.depthLimit = filters.depthLimit;
            updateReturnViewHint();
        }
    }

    void setViewHistory(std::optional<ViewReturn> history)
    {
        viewOrigin = std::move(history);
        returnView->setVisible(viewOrigin.has_value());
        updateReturnViewAction();
    }

    void updateReturnViewAction()
    {
        returnView->setEnabled(viewOrigin && (indexed || (!viewOrigin->filters.cpuId && !viewOrigin->filters.depthLimit)));
        updateReturnViewHint();
    }

    void clearViewOrigin()
    {
        setViewHistory({});
    }

    std::optional<ViewClock> viewReturnClock() const
    {
        kshark_context *context = nullptr;
        if (!kshark_instance(&context))
            return {};
        int source = enabled && task->currentIndex() >= 0 ? stream : -1;
#ifdef KS_HAS_EVENT_TIME_MENU
        if (source < 0)
            source = window->viewPtr()->streamFilter();
#endif
        if (source < 0) {
            const auto streams = KsUtils::getStreamIdList(context);
            if (streams.size() != 1)
                return {};
            source = streams.front();
        }
        const auto *recording = kshark_get_data_stream(context, source);
        if (!recording)
            return {};
        return ViewClock{source, streamClockOffset(*recording)};
    }

#ifdef KS_HAS_EVENT_TIME_MENU
#ifdef KS_HAS_TRACE_DETAILS
    std::optional<int> eventScopeClockStream() const
    {
#ifdef KS_HAS_CLOCK_BOUND_EVENTS_RANGE
        const auto scope = window->viewPtr()->capturedTimeFilter();
        if (scope && scope->clock)
            return scope->clock->stream;
#endif
        return {};
    }

#ifdef KS_HAS_TRACE_RANGE_EVENTS
    std::optional<SearchWindow> taskAnalysisEventRange() const
    {
        if (!tracksAvailable() || window->graphPtr()->isBusy())
            return {};
        const auto *viewer = window->viewPtr();
        const auto scope = viewer->capturedTimeFilter();
        if (!scope || (viewer->streamFilter() >= 0 && viewer->streamFilter() != stream))
            return {};
        const auto taskFilter = viewer->taskFilter() ? viewer->taskFilter() : scope->task;
        if (taskFilter && *taskFilter != qMakePair(stream, pid))
            return {};
        if (viewer->followsTimelineWindow()) {
            const auto *histo = graph->model()->histo();
            if (histo->n_bins && histo->data_size)
                return SearchWindow{histo->min, histo->max};
            return {};
        }
        return SearchWindow{scope->range.first, scope->range.second};
    }
#endif
    std::optional<int> eventScopeCountStream(QString *unavailable = nullptr) const
    {
        const auto fail = [&](const QString &reason) -> std::optional<int> {
            if (unavailable)
                *unavailable = reason;
            return {};
        };
        const auto *viewer = window->viewPtr();
        const auto *data = window->traceDataStore();
        if (!viewer->capturedTimeFilter() || !data->size() || loading || window->graphPtr()->isBusy())
            return fail(tr("Open a recording and capture an Events time range."));
        kshark_context *context = nullptr;
        if (!kshark_instance(&context))
            return fail(tr("No recorded event stream is available."));
        int streamId = viewer->streamFilter();
        if (streamId < 0) {
            const auto streams = KsUtils::getStreamIdList(context);
            if (streams.size() != 1)
                return fail(tr("Choose one recording in Events to count its events."));
            streamId = streams.front();
        }
        auto *recording = kshark_get_data_stream(context, streamId);
        if (!supportsEventCounts(recording))
            return fail(tr("This recording does not support event counts."));
#ifdef KS_HAS_EVENT_STREAM_BOUNDS
        if (!eventStreamBounds(streamId, data->size()))
            return fail(tr("This recording has no recorded events."));
#endif
        const auto selectedCpu = viewer->localFilters().first;
        if (selectedCpu >= 0 && !recordedEventCpus(streamId).contains(selectedCpu))
            return fail(tr("The selected CPU has no recorded events in this recording."));
        return streamId;
    }
#endif

    std::optional<SearchWindow> zoomableEventScope() const
    {
        const auto scope = window->viewPtr()->capturedTimeFilter();
        const auto *data = window->traceDataStore();
        if (!scope || loading || window->graphPtr()->isBusy() || graph->isEmpty() || data->size() <= 0)
            return {};
        const auto *histo = graph->model()->histo();
        if (!histo->n_bins)
            return {};
        auto **rows = data->rows();
        const auto first = std::max(scope->range.first, rows[0]->ts);
        const auto last = std::min(scope->range.second, rows[data->size() - 1]->ts);
        if (first > last)
            return {};
        return SearchWindow{first, last};
    }
#endif

    bool fitInterval(SearchWindow range, QWidget *focus = nullptr)
    {
        const auto origin = currentViewPosition();
        if (!graph->zoomToTimeRange(range.first, range.second))
            return false;
        rememberViewJump(origin, {}, focus);
        return true;
    }

#ifdef KS_HAS_TRACE_DETAILS
    QWidget *analysisFocus() const
    {
        auto *focus = QApplication::focusWidget();
        return focus && rangeAnalysis && rangeAnalysis->isAncestorOf(focus) ? focus : nullptr;
    }

    void visitOriginalEvent(ssize_t row, QWidget *originPage = nullptr, bool fromTimeline = false,
                            [[maybe_unused]] bool preserveEventOrigin = false, [[maybe_unused]] QWidget *returnFocus = nullptr)
    {
        const auto *data = window->traceDataStore();
        if (row < 0 || row >= data->size())
            return;

        const QScopedValueRollback<bool> preserveInspection(publishingSelection,
            publishingSelection || fromTimeline || originPage || details->isVisible());
        if (fromTimeline && !details->isVisible()) {
            auto *viewer = window->viewPtr();
            showDetailsFromTimeline(viewer);
            selectOriginalEvent(window, row);
            viewer->eventTable()->setFocus(Qt::OtherFocusReason);
        } else {
#ifdef KS_HAS_TRACE_DETAILS_RETURN
            auto *origin = originPage ? originPage : details->isVisible() ? details : nullptr;
#ifdef KS_HAS_EVENT_ORIGIN_PRESERVATION
            if (preserveEventOrigin && origin)
                window->visitTraceRowPreservingEventOrigin(row, origin, returnFocus);
            else
#endif
            if (originPage && originPage == rangeAnalysis)
                window->visitAnalysisTraceRow(row, originPage);
            else
                window->visitOriginalTraceRow(row, origin, false);
#else
            window->showTraceDetailsTab(window->viewPtr());
            selectOriginalEvent(window, row);
#endif
        }
        if (!(data->rows()[row]->visible & KS_TEXT_VIEW_FILTER_MASK))
            window->statusBar()->showMessage(QStringLiteral("The event list filter hides this row."), 5000);
    }
#endif

    bool restoreViewPosition(ViewPosition position, ViewFilters filters = {})
    {
        const auto [range, scroll] = position;
        auto *model = graph->model();
        auto *histo = model->histo();
        const auto *data = window->traceDataStore();
        if (!histo->n_bins || !data->size())
            return false;
        setViewFilters(filters.cpuId ? cpu->findData(*filters.cpuId) : -1,
                       filters.depthLimit ? depth->findData(*filters.depthLimit) : -1);
        viewportAnchoredLane.reset();
        if (range != SearchWindow{histo->min, histo->max}) {
#ifdef KS_HAS_EXACT_TIME_BINNING
            ksmodel_set_exact_binning(histo, histo->n_bins, range.first, range.second);
#else
            ksmodel_set_bining(histo, histo->n_bins, range.first, range.second);
#endif
            ksmodel_fill(histo, data->rows(), data->size());
            model->update();
            window->traceMarkers()->updateMarkers(*data, graph);
        }
        if (timelineScroll)
            timelineScroll->setValue(scroll);
        return true;
    }

    void restoreView()
    {
        if (!viewOrigin || !returnView->isEnabled() || loading || window->graphPtr()->isBusy())
            return;
        auto origin = *viewOrigin;
        kshark_context *context = nullptr;
        if (origin.clock && kshark_instance(&context))
            if (const auto *recording = kshark_get_data_stream(context, origin.clock->stream))
                origin.position.first = shiftViewRange(origin.position.first, __int128(streamClockOffset(*recording)) - origin.clock->offset);
        if (restoreViewPosition(origin.position, origin.filters)) {
            clearViewOrigin();
            const auto &focus = origin.focus;
            (focus && focus->isVisible() && focus->isEnabled() ? focus.data() : static_cast<QWidget *>(graph))
                ->setFocus(Qt::ShortcutFocusReason);
        }
    }

    void jumpToMatch(size_t position, std::optional<ResultScroll> listOrigin = {})
    {
        if (!indexed || loading || position >= matches.size() || window->graphPtr()->isBusy())
            return;
#ifdef KS_HAS_RETURN_TO_EVENT
        const auto *events = window->viewPtr();
        const EventReturn eventOrigin(window, events->isVisible() ? events->selectedRow() : -1);
#endif
        const auto origin = currentViewPosition();
        auto **rows = window->traceDataStore()->rows();
        const auto index = matches[position];
        if (searchingWaits()) {
            const auto &wait = waits.spans[index];
            const auto start = rows[wait.out]->ts, end = rows[wait.in]->ts;
            const auto phaseEnd = wait.wake >= 0 ? rows[wait.wake]->ts : end;
            const auto phase = std::make_pair(start, phaseEnd > start ? phaseEnd : end);
            revealWaitPhase(wait, wait.out, phase, std::make_pair(start, end));
        } else {
            const auto candidate = searchCandidate(index);
            const auto &call = candidate.call;
            const auto start = rows[call.entry]->ts, end = callEndTime(call, rows);
            fitIfNeeded({start, end});
            const auto lane = callLane(call);
#ifdef KS_HAS_TRACE_DETAILS_LINK_HISTORY
            if (rangeAnalysis && rangeAnalysis->isVisible()) {
                const QPointer<QWidget> focus = rangeAnalysis->focusWidget();
                revealCall(candidate.row, call.entry, {start, end}, nullptr, false, false);
                window->showLinkedTraceDetailsTab(rangeAnalysis, details, focus);
            } else
#endif
                revealCall(candidate.row, call.entry, {start, end});
#ifdef KS_HAS_TRACE_DETAILS
            if (!details->isVisible())
                window->showTraceDetailsTab(details);
#endif
            window->graphPtr()->scrollToTaskExtensionLane(displayLane(lane, call.entry) * laneHeight + laneHeight / 2);
            rememberViewJump(origin);
        }
#ifdef KS_HAS_RETURN_TO_EVENT
        eventOrigin.offer(window, details);
#endif
        previewedResult.reset();
        resultScroll = listOrigin;
        matchPosition = position;
        showSearchResults();
    }

    void close()
    {
        rememberTaskView();
#ifdef KS_HAS_SESSION_EXTENSIONS
        sessionTask.reset();
        sessionInspection.reset();
#endif
        enabled = false;
        syncToolbarToggle();
        notifyCallTreeContext();
#ifdef KS_HAS_TRACE_DETAILS
        pendingEvent.reset();
        clearDetourReturn();
        if (rangeActions)
            rangeActions->close();
        cancelRangeDrag();
        analyzeRange->setEnabled(false);
        timelineAnalysisTask.reset();
        if (rangeAnalysis && !eventAnalysisStream)
            rangeAnalysis->clearTask(QStringLiteral("Reopen the FuncGraph Timeline to analyze a task."));
#endif
        closeSearch();
        clearViewOrigin();
        findAction->setEnabled(false);
        reportAction->setEnabled(false);
        task->hidePopup();
        indexTimer.stop();
        hideIndexNotice();
        if (!indexed)
            clearIndex();
        controls->hide();
        refreshEventInspector();
        applyLayout();
    }

    void populate(int preferredStream = -1, int preferredPid = -1, TaskTarget target = TaskTarget::Prefer)
    {
        const auto *data = window->traceDataStore();
        if (preferredStream < 0) {
            auto *markers = window->traceMarkers();
            const auto row = markers->getState() == DualMarkerState::A ? markers->markerAPos() : markers->markerBPos();
            if (row >= 0 && row < data->size()) {
                preferredStream = data->rows()[row]->stream_id;
                preferredPid = data->rows()[row]->pid;
            }
        }
        preferredTask = qMakePair(preferredStream, preferredPid);
        taskTarget = target;
        if (data->size() <= 0) {
            rebuild();
            return;
        }
        if (!catalogReady) {
            if (phase != Phase::Discover) {
                phase = Phase::Discover;
                notifyCallTreeContext();
                updateCatalogStatus(data->size());
                indexTimer.start(1);
            }
            return;
        }
        selectPreferredTask();
    }

    void clearCatalog()
    {
        QSignalBlocker block(task);
        task->resetCatalog();
        taskCatalog.clear();
        pendingTasks.clear();
        catalogStreams.clear();
        switchRouting = {};
        taskRows.clear();
        extraRangeCount = 0;
        activityExtraRangeCount = 0;
        eventExtraRangeCount = 0;
        taskViews.clear();
        catalogReady = false;
        catalogRow = 0;
        firstWithCalls = -1;
        firstWithEndpoints = -1;
        firstEndpointEntry = -1;
    }

    void discover(const kshark_entry *entry, ssize_t row, kshark_context *context, DiscoveryCursor &cursor)
    {
        const int id = entry->event_id;
        const int streamId = entry->stream_id, taskId = entry->pid;
        if (cursor.lastStream.id != streamId) {
            auto &slot = cursor.streams[unsigned(streamId) % cursor.streams.size()];
            if (slot.id != streamId) {
                auto found = catalogStreams.find(streamId);
                if (found == catalogStreams.end() && context) {
                    auto events = streamEvents(context, streamId);
                    found = catalogStreams.emplace(streamId, CatalogStream{events, schedulingEvents(events), {}, {}}).first;
                }
                slot = {streamId, found == catalogStreams.end() ? nullptr : &found->second};
            }
            cursor.lastStream = slot;
        }
        auto *stream = cursor.lastStream.value;
#ifdef KS_HAS_TRACE_DETAILS
        if (stream) {
            stream->eventRows.add(row, eventExtraRangeCount);
            if (entry->cpu >= 0) {
                if (cursor.cpuStream != stream || cursor.cpuId != entry->cpu) {
                    cursor.cpuStream = stream;
                    cursor.cpuId = entry->cpu;
                    cursor.cpuRows = &stream->cpuRows[entry->cpu];
                }
                auto &cpu = *cursor.cpuRows;
                cpu.events.add(row, eventExtraRangeCount);
                const bool isSwitch = stream->sched.sw.matches(id);
                if (isSwitch || id == KS_EVENT_OVERFLOW) {
                    stream->activityRows.add(row, activityExtraRangeCount);
                    cpu.activity.add(row, activityExtraRangeCount);
                    if (isSwitch) {
                        if (cpu.switches.first < 0)
                            cpu.switches.first = row;
                        cpu.switches.last = row;
                        stream->hasSwitches = true;
                    }
                }
            }
        }
#endif
        if (stream && id == KS_EVENT_OVERFLOW)
            stream->losses.add(row, extraRangeCount);
        else if (stream && id >= 0) {
            const auto &scheduling = stream->sched;
            const auto evidence = scheduling.sw.matches(id) ? SwitchSeen : scheduling.reason.matches(id) ? BlockedReasonSeen :
                scheduling.isWake(id) ? WakeSeen : 0;
            if (evidence) {
                stream->schedulingEvidence |= evidence;
                if (scheduling.sw.available())
                    stream->shared.add(row, extraRangeCount);
            }
        }
        if (taskId <= 0)
            return;
        if (id < 0) {
#ifdef KS_HAS_BOUNDED_TASK_PREVIEW
            if (stream)
                stream->previewSpecialRows.include(row);
#endif
            return;
        }
        const bool hasCalls = stream && (id == stream->events.entry || id == stream->events.retaddrEntry);
        if (cursor.lastTask.stream != streamId || cursor.lastTask.pid != taskId) {
            const auto hash = (unsigned(streamId) * 31) ^ unsigned(taskId);
            auto &slot = cursor.tasks[hash % cursor.tasks.size()];
            if (slot.stream != streamId || slot.pid != taskId) {
                const auto key = qMakePair(streamId, taskId);
                auto found = taskCatalog.find(key);
                if (found == taskCatalog.end())
                    found = taskCatalog.insert(key, {row, {}});
                slot = {streamId, taskId, &found.value()};
            }
            cursor.lastTask = slot;
        }
        auto &task = *cursor.lastTask.value;
#if defined(KS_HAS_TRACE_DETAILS) && defined(KS_HAS_EVENT_MENU_EXTENSION)
        if (stream && stream->sched.waking.matches(id))
            task.rows.wakeRequests.push_back(row);
#endif
#ifdef KS_HAS_BOUNDED_TASK_PREVIEW
        task.rows.previewRows.include(row);
#endif
        if (hasCalls) {
            if (!task.rows.graphEntries)
                task.row = row;
            ++task.rows.graphEntries;
        }
        const bool isReturn = stream && id == stream->events.exit;
        bool isLeaf = false;
#ifdef KS_FTRACE_TEXT_FORMAT
        if (hasCalls && stream->events.text) {
            kshark_text_call call{};
            isLeaf = kshark_text_read_call(stream->events.stream, entry, &call) && call.kind == KS_TEXT_CALL_LEAF;
        }
#endif
        if ((isReturn || isLeaf) && task.rows.graphEntries)
            ++task.rows.graphReturns;
        if (hasCalls || isReturn)
            task.rows.calls.add(row, extraRangeCount);
    }

    void prepareTaskList(kshark_entry **rows, const QElapsedTimer &budget)
    {
        if (pendingTasks.empty()) {
            pendingTasks.reserve(taskCatalog.size());
            taskRows.reserve(taskCatalog.size());
        }
        while (!taskCatalog.isEmpty() && !budget.hasExpired(indexBudgetMs)) {
            const int count = std::min(indexBatchRows, taskCatalog.size());
            for (int index = 0; index < count; ++index) {
                const auto it = taskCatalog.begin();
                const auto key = it.key();
                const std::unique_ptr<char, decltype(&std::free)> name(kshark_get_task(rows[it->row]), std::free);
                const bool hasCalls = it->rows.graphEntries > 0;
                if (firstWithCalls < 0 && hasCalls)
                    firstWithCalls = int(pendingTasks.size());
                if (it->rows.graphReturns && (firstEndpointEntry < 0 || it->row < firstEndpointEntry)) {
                    firstEndpointEntry = it->row;
                    firstWithEndpoints = int(pendingTasks.size());
                }
                pendingTasks.push_back({key, name ? QString::fromLocal8Bit(name.get()) : QStringLiteral("Task"), hasCalls});
                taskRows.push_back(std::move(it->rows));
                taskCatalog.erase(it);
            }
        }
    }

    void publishCatalog()
    {
        const QSignalBlocker block(task);
        task->setTasks(std::exchange(pendingTasks, {}));
        catalogReady = true;
        phase = Phase::Idle;
        selectPreferredTask();
    }

    void showMissingAnalysisTask()
    {
        window->statusBar()->showMessage(QStringLiteral("No FuncGraph task data for this track."), 5000);
    }

    void selectPreferredTask()
    {
        const int preferred = task->rowForTask(preferredTask);
        if (std::exchange(taskTarget, TaskTarget::Prefer) == TaskTarget::Exact && preferred < 0) {
            close();
            showMissingAnalysisTask();
            return;
        }
#ifdef KS_HAS_SESSION_EXTENSIONS
        if (sessionTask && preferred < 0) {
            close();
            return;
        }
#endif
        const QSignalBlocker block(task);
        const int fallback = firstWithEndpoints >= 0 ? firstWithEndpoints : std::max(firstWithCalls, 0);
        task->setCurrentIndex(preferred >= 0 ? preferred : task->count() ? fallback : -1);
        task->setToolTip(task->currentText());
        rebuild();
    }

    void clearPicked()
    {
        picked.reset();
#ifdef KS_HAS_TRACE_DETAILS
        revealHiddenSelection->hide();
        centerOffscreenSelection->hide();
#endif
    }

    void clearIndex(bool preserveNotice = false)
    {
        focusChosenTaskWhenReady = false;
#ifdef KS_HAS_TRACE_DETAILS
        if (rangeActions)
            rangeActions->close();
        cancelRangeDrag();
        analyzeRange->setEnabled(false);
        if (rangeAnalysis && !eventAnalysisStream && !timelineAnalysisTask)
            rangeAnalysis->clearTask(QStringLiteral("Expand a FuncGraph task and wait for indexing, then click Analyze."));
#endif
        invalidateHits();
        indexed = false;
        updateReturnViewAction();
        coverageButtonAction->setVisible(false);
        indexStatusAction->setVisible(true);
        refreshEventInspector();
        findAction->setEnabled(false);
        reportAction->setEnabled(false);
        searchKind->setEnabled(false);
        restartSearch();
        indexTimer.stop();
        if (!preserveNotice)
            hideIndexNotice();
        phase = Phase::Idle;
        callScanner.reset();
        waitScanner.reset();
        indexRanges.clear();
        progressUpdate.invalidate();
        readNanos = prepareNanos = 0;
        symbols = {};
        indexCpus.clear();
        indexStringBytes = 0;
#ifdef KS_HAS_TRACE_DETAILS
        pendingFollowRow.reset();
        showInlineFrames->setEnabled(false);
        clearInlineDiscovery();
        clearDetourReturn();
        details->clear();
#endif
        clearPicked();
        lastInspection.reset();
        calls = {};
        waits = {};
        lanes = CallLanes{};
        laneBuilder.clear();
        depth->setEnabled(false);
        cpu->setEnabled(false);
        {
            const QSignalBlocker blocker(cpu);
            cpu->clear();
            cpu->addItem(QStringLiteral("All CPUs"), -1);
        }
        depth->setItemText(0, QStringLiteral("All levels"));
        selected = -1;
    }

    void clearRecentTasks()
    {
        recentTasks.clear();
        recentTaskBytes = 0;
    }

    void rememberTaskView()
    {
        if (!indexed)
            return;
        TaskView view{cpu->currentData().toInt(), depth->currentData().toInt(), std::nullopt, lastInspection, {}, {}};
#ifdef KS_HAS_TRACE_DETAILS
        if (view.inspection) {
            view.reading = details->taskReadingPosition(view.inspection->wait);
            view.eventsRowAtSave = originalSelectedEvent(window);
            view.inspectionHighlighted = picked.has_value();
        }
#endif
#ifdef KS_HAS_TASK_EXTENSION_GEOMETRY
        const auto previous = taskViews.constFind(qMakePair(stream, pid));
        if (previous != taskViews.cend())
            view.scrollOffset = previous->scrollOffset;
        const auto *scroll = window->graphPtr()->findChild<QScrollArea *>();
        const int top = graph->taskExtensionTop();
        if (scroll && top >= 0) {
            const int position = scroll->verticalScrollBar()->value();
            if (position < top + graph->taskExtensionHeight() && top < position + scroll->viewport()->height())
                view.scrollOffset = position - top;
        }
#endif
        taskViews.insert(qMakePair(stream, pid), std::move(view));
    }

#ifdef KS_HAS_SESSION_EXTENSIONS
    const kshark_entry *workspaceEntry(ssize_t row, int streamId) const
    {
        const auto *data = window->traceDataStore();
        if (row < 0 || row >= data->size())
            return nullptr;
        const auto *entry = data->rows()[row];
        return streamId < 0 || entry->stream_id == streamId ? entry : nullptr;
    }

    QJsonArray sessionAnchor(ssize_t row, int streamId) const
    {
        const auto *entry = workspaceEntry(row, streamId);
        if (!entry)
            return {};
        return {QString::number(entry->ts), QString::number(entry->offset), entry->event_id, entry->cpu, entry->pid};
    }

    ssize_t findSessionAnchor(const QJsonArray &anchor, int streamId) const
    {
        if (anchor.size() != 5)
            return -1;
        bool timestampValid = false, offsetValid = false;
        const auto timestamp = anchor[0].toString().toLongLong(&timestampValid);
        const auto offset = anchor[1].toString().toLongLong(&offsetValid);
        const int event = anchor[2].toInt(-1), cpuId = anchor[3].toInt(-1), taskId = anchor[4].toInt(-1);
        const auto *data = window->traceDataStore();
        if (!timestampValid || !offsetValid || event < 0 || cpuId < 0 || taskId < 0 || data->size() <= 0)
            return -1;
        auto **rows = data->rows();
        auto **end = rows + data->size();
        auto **first = std::lower_bound(rows, end, timestamp, [](const auto *entry, int64_t time) { return entry->ts < time; });
        ssize_t found = -1;
        for (auto **row = first; row != end && (*row)->ts == timestamp; ++row) {
            const auto *entry = *row;
            if (entry->stream_id != streamId || entry->offset != offset || entry->event_id != event ||
                entry->cpu != cpuId || entry->pid != taskId)
                continue;
            if (found >= 0)
                return -1;
            found = row - rows;
        }
        return found;
    }

    std::optional<WorkspaceView> captureWorkspace()
    {
        if (!enabled || loading)
            return {};
        const auto key = sessionTask.value_or(phase == Phase::Discover ? preferredTask : qMakePair(stream, pid));
        if (key.first < 0 || key.second < 0)
            return {};
        rememberTaskView();
        auto view = taskViews.value(key, TaskView{-1, allLevels, {}, {}, {}, {}});
        auto inspection = sessionTask ? sessionInspection : std::nullopt;
        if (indexed && view.inspection)
            inspection = SessionInspection{view.inspection->eventRow, view.inspection->intervalRow,
                                           view.inspection->wait, details->isVisibleTo(window), view.reading,
                                           view.inspectionHighlighted};
        view.inspection.reset();
        return WorkspaceView{key, view, inspection};
    }

    void restoreWorkspace(const WorkspaceView &workspace)
    {
        sessionTask = workspace.key;
        sessionInspection = workspace.inspection;
        taskViews.insert(workspace.key, workspace.task);
        enabled = true;
        syncToolbarToggle();
        controls->show();
    }

#if defined(KS_HAS_TRACE_APPEND_NOTIFICATION) || defined(KS_HAS_ROW_REORDER_NOTIFICATION)
    void captureReorderedView()
    {
        reorderingRows = true;
#ifdef KS_HAS_TRACE_DETAILS
        if (rangeAnalysis && (eventAnalysisStream || (enabled && stream >= 0 && pid >= 0))) {
            const auto recording = eventAnalysisStream.value_or(stream);
            const bool preserved = rangeAnalysis->prepareReorder(eventRangeClockOffset, [this, recording](int64_t row) {
                return workspaceEntry(row, recording);
            });
            if (preserved && !eventAnalysisStream)
                timelineAnalysisTask = qMakePair(stream, pid);
        }
#endif
        reorderedView.reset();
        auto workspace = captureWorkspace();
        if (!workspace && !viewOrigin && taskViews.isEmpty() && !selectionCleared)
            return;
        auto &saved = reorderedView.emplace(ReorderedView{std::move(workspace), viewOrigin, std::move(taskViews), {}, selectionCleared});
        if (saved.workspace && saved.workspace->inspection)
            saved.tasks.remove(saved.workspace->key);
        const auto keep = [this, &saved](ssize_t row, int streamId) {
            if (const auto *entry = workspaceEntry(row, streamId))
                saved.events.insert(row, {entry, entry->ts});
        };
        const auto keepReading = [&keep](const DetailsReading &reading, int streamId) {
            for (const auto row : reading.wakeRequests.pageStarts)
                keep(row, streamId);
            if (reading.wakeRequests.followed)
                keep(reading.wakeRequests.followed->first, streamId);
        };
#ifdef KS_HAS_TRACE_DETAILS
        const auto keepDetour = [&keep, &keepReading](InspectionDetour origin) {
            for (; origin; origin = origin->previous) {
                keep(origin->inspection.eventRow, origin->task.first);
                keep(origin->inspection.intervalRow, origin->task.first);
                keepReading(origin->reading, origin->task.first);
            }
        };
        if (saved.workspace && pendingFollowRow) {
            saved.follow = pendingFollowRow;
            keep(saved.follow->row, saved.workspace->key.first);
        }
        if (saved.workspace && pendingEvent && (pendingEvent->fromEvents || pendingEvent->requiresOriginalSelection())) {
            auto &request = saved.request.emplace(*pendingEvent);
            const int streamId = saved.workspace->key.first;
            keep(request.row, streamId);
            keep(request.callEntry, streamId);
            keep(request.eventsSelectionAtRequest, -1);
            keepDetour(request.detourOrigin);
#ifdef KS_HAS_RETURN_TO_EVENT
            request.eventReturn.remapRows([&keep](ssize_t row) {
                keep(row, -1);
                return row;
            });
#endif
        }
#endif
        for (auto task = saved.tasks.cbegin(); task != saved.tasks.cend(); ++task) {
            if (!task->inspection)
                continue;
            const int streamId = task.key().first;
            keep(task->inspection->eventRow, streamId);
            keep(task->inspection->intervalRow, streamId);
            keepReading(task->reading, streamId);
            if (task->eventsRowAtSave)
                keep(*task->eventsRowAtSave, -1);
        }
        if (!saved.workspace || !saved.workspace->inspection)
            return;
        auto &inspection = saved.workspace->inspection;
        const int streamId = saved.workspace->key.first;
#ifdef KS_HAS_TRACE_DETAILS
        if (indexed) {
            inspection->reading = details->readingPosition(inspection->wait);
            inspection->detour = detourReturn;
            if (!inspection->wait)
                inspection->callTrail = details->callTrail();
        }
        for (const auto &step : inspection->callTrail) {
            keep(step.entry, streamId);
            keep(step.event, streamId);
            keepReading(step.reading, streamId);
        }
        keepDetour(inspection->detour);
#endif
        keep(inspection->eventRow, streamId);
        keep(inspection->intervalRow, streamId);
        keepReading(inspection->reading, streamId);
    }

    void restoreReorderedView()
    {
        if (std::exchange(reorderingRows, false)) {
            observedMarker = activeMarkerRow(window->traceMarkers());
#ifdef KS_HAS_TRACE_DETAILS
            if (eventAnalysisStream) {
                updateAnalysisSources(*eventAnalysisStream);
                updateAnalysisCpus();
                restoreAnalysisRows();
            }
#endif
        }
        auto saved = std::exchange(reorderedView, {});
        if (!saved)
            return;
        selectionCleared = saved->selectionCleared;
        if (saved->history)
            setViewHistory(std::move(saved->history));
        const auto *data = window->traceDataStore();
        for (auto &event : saved->events)
            event.row = data->rowOf(event.entry);
        const auto relocate = [&saved](ssize_t row) { return saved->events.value(row).row; };
        const auto relocateReading = [&relocate](DetailsReading &reading) {
            auto &requests = reading.wakeRequests;
            auto &pages = requests.pageStarts;
            for (auto page = pages.begin(); page != pages.end(); ++page) {
                *page = relocate(*page);
                if (*page < 0) {
                    pages.erase(page, pages.end());
                    break;
                }
            }
            if (requests.followed) {
                requests.followed->first = relocate(requests.followed->first);
                if (requests.followed->first < 0) {
                    requests.followed.reset();
                    requests.originTabs.reset();
                }
            }
        };
        const auto relocateInspection = [data, &saved](const Inspection &inspection) -> std::optional<Inspection> {
            const auto event = saved->events.value(inspection.eventRow);
            const auto interval = saved->events.value(inspection.intervalRow).row;
            if (event.row < 0 || interval < 0)
                return {};
            const auto offset = __int128(data->rows()[event.row]->ts) - event.timestamp;
            return Inspection{event.row, interval, inspection.wait, shiftViewRange(inspection.range, offset)};
        };
#ifdef KS_HAS_TRACE_DETAILS
        const auto relocateDetour = [data, &saved, &relocateInspection, &relocateReading](InspectionDetour origin) -> InspectionDetour {
            std::vector<InspectionReturn> origins;
            for (; origin; origin = origin->previous) {
                const auto restored = relocateInspection(origin->inspection);
                if (!restored)
                    break;
                const auto timestamp = saved->events.value(origin->inspection.eventRow).timestamp;
                const auto offset = __int128(data->rows()[restored->eventRow]->ts) - timestamp;
                auto &relocated = origins.emplace_back(*origin);
                relocated.inspection = *restored;
                relocated.view.first = shiftViewRange(origin->view.first, offset);
                relocateReading(relocated.reading);
            }
            InspectionDetour result;
            for (auto step = origins.rbegin(); step != origins.rend(); ++step) {
                step->previous = std::move(result);
                result = std::make_shared<InspectionReturn>(std::move(*step));
            }
            return result;
        };
        if (saved->follow) {
            const auto row = relocate(saved->follow->row);
            if (row >= 0)
                pendingFollowRow = PendingFollow{row, saved->follow->revealLane};
        }
        if (saved->request) {
            auto &request = *saved->request;
            const auto row = relocate(request.row);
            const auto entry = relocate(request.callEntry);
            const auto selection = relocate(request.eventsSelectionAtRequest);
            auto detour = relocateDetour(request.detourOrigin);
            if (row >= 0 && (request.callEntry < 0 || entry >= 0) &&
                (request.eventsSelectionAtRequest < 0 || selection >= 0) && (!request.detourOrigin || detour)) {
                request.row = row;
                request.callEntry = entry;
                request.eventsSelectionAtRequest = selection;
                request.detourOrigin = std::move(detour);
#ifdef KS_HAS_RETURN_TO_EVENT
                request.eventReturn.remapRows(relocate);
#endif
                pendingEvent = std::move(request);
            }
        }
#endif
        for (auto &view : saved->tasks) {
            if (!view.inspection)
                continue;
            view.inspection = relocateInspection(*view.inspection);
            if (!view.inspection) {
                view.reading = {};
                view.eventsRowAtSave.reset();
                view.inspectionHighlighted = false;
                continue;
            }
            relocateReading(view.reading);
            if (view.eventsRowAtSave && *view.eventsRowAtSave >= 0) {
                const auto row = relocate(*view.eventsRowAtSave);
                view.eventsRowAtSave = row >= 0 ? std::optional(row) : std::nullopt;
            }
        }
        taskViews = std::move(saved->tasks);
        if (!saved->workspace)
            return;
        auto &workspace = *saved->workspace;
        const auto cached = taskViews.constFind(workspace.key);
        if (cached != taskViews.cend())
            workspace.task = *cached;
        if (workspace.inspection) {
            auto &inspection = *workspace.inspection;
            const auto event = relocate(inspection.eventRow), interval = relocate(inspection.intervalRow);
            if (event >= 0 && interval >= 0) {
                inspection.eventRow = event;
                inspection.intervalRow = interval;
                relocateReading(inspection.reading);
#ifdef KS_HAS_TRACE_DETAILS
                for (auto step = inspection.callTrail.rbegin(); step != inspection.callTrail.rend(); ++step) {
                    step->entry = relocate(step->entry);
                    step->event = relocate(step->event);
                    if (step->entry < 0 || step->event < 0) {
                        inspection.callTrail.erase(inspection.callTrail.begin(), step.base());
                        break;
                    }
                    relocateReading(step->reading);
                }
                inspection.detour = relocateDetour(inspection.detour);
#endif
            } else {
                workspace.inspection.reset();
            }
        }
        restoreWorkspace(workspace);
    }
#endif

    void saveSession(QJsonObject &extensions)
    {
        const auto extension = QStringLiteral("FuncGraphTimeline");
        QJsonObject state{{QStringLiteral("version"), 1}, {QStringLiteral("preset"), details->sessionPreset()}};
        extensions.insert(extension, state);
        const auto workspace = captureWorkspace();
        kshark_context *context = nullptr;
        if (!workspace || !kshark_instance(&context))
            return;
        const auto &key = workspace->key;
        const auto *recording = kshark_get_data_stream(context, key.first);
        if (!recording || !recording->file)
            return;
        const auto &view = workspace->task;
        state.insert(QStringLiteral("file"), QString::fromLocal8Bit(recording->file));
        state.insert(QStringLiteral("buffer"), QString::fromLocal8Bit(recording->name));
        state.insert(QStringLiteral("pid"), key.second);
        state.insert(QStringLiteral("cpu"), view.cpuId);
        state.insert(QStringLiteral("depth"), view.depthLimit);
        if (view.scrollOffset)
            state.insert(QStringLiteral("scroll"), *view.scrollOffset);
        if (const auto &inspection = workspace->inspection) {
            const auto event = sessionAnchor(inspection->eventRow, key.first);
            const auto interval = sessionAnchor(inspection->intervalRow, key.first);
            if (!event.isEmpty() && !interval.isEmpty()) {
                QJsonObject saved{{QStringLiteral("event"), event},
                    {QStringLiteral("interval"), interval}, {QStringLiteral("wait"), inspection->wait},
                    {QStringLiteral("visible"), inspection->showDetails}, {QStringLiteral("page"), inspection->reading.page}};
                if (!inspection->reading.overviewPage.isEmpty())
                    saved.insert(QStringLiteral("overview"), inspection->reading.overviewPage);
                const auto saveReading = [&saved](const QString &key, const std::optional<PageReading> &reading) {
                    if (reading)
                        saved.insert(key, QJsonObject{{QStringLiteral("page"), int(reading->page)},
                                                      {QStringLiteral("scroll"), reading->scroll}});
                };
                saveReading(QStringLiteral("stack"), inspection->reading.stack);
                saveReading(QStringLiteral("callees"), inspection->reading.callees);
                state.insert(QStringLiteral("inspection"), saved);
            }
        }
        extensions.insert(extension, state);
    }

    void restoreSession(const QJsonObject &extensions)
    {
        close();
        const auto state = extensions.value(QStringLiteral("FuncGraphTimeline")).toObject();
        if (state.value(QStringLiteral("version")).toInt() != 1 || window->traceDataStore()->size() <= 0)
            return;
        details->restorePreset(state.value(QStringLiteral("preset")));
        const auto file = state.value(QStringLiteral("file")).toString(), buffer = state.value(QStringLiteral("buffer")).toString();
        const int taskId = state.value(QStringLiteral("pid")).toInt(-1);
        kshark_context *context = nullptr;
        if (file.isEmpty() || taskId < 0 || !kshark_instance(&context))
            return;
        const std::unique_ptr<int, decltype(&std::free)> streams(kshark_all_streams(context), &std::free);
        if (!streams)
            return;
        int streamId = -1;
        for (int index = 0; index < context->n_streams; ++index) {
            const auto *recording = kshark_get_data_stream(context, streams.get()[index]);
            if (!recording || file != QString::fromLocal8Bit(recording->file) || buffer != QString::fromLocal8Bit(recording->name))
                continue;
            if (streamId >= 0)
                return;
            streamId = recording->stream_id;
        }
        if (streamId < 0)
            return;
        TaskView view{state.value(QStringLiteral("cpu")).toInt(-1), state.value(QStringLiteral("depth")).toInt(allLevels), {}, {}, {}, {}};
        if (state.value(QStringLiteral("scroll")).isDouble())
            view.scrollOffset = state.value(QStringLiteral("scroll")).toInt();
        WorkspaceView workspace{qMakePair(streamId, taskId), view, {}};
        const auto inspection = state.value(QStringLiteral("inspection")).toObject();
        const auto event = findSessionAnchor(inspection.value(QStringLiteral("event")).toArray(), streamId);
        const auto interval = findSessionAnchor(inspection.value(QStringLiteral("interval")).toArray(), streamId);
        if (event >= 0 && interval >= 0) {
            const bool wait = inspection.value(QStringLiteral("wait")).toBool();
            const auto readPosition = [&inspection, wait](const QString &key) -> std::optional<PageReading> {
                const auto position = inspection.value(key).toObject();
                const int page = position.value(QStringLiteral("page")).toInt(-1);
                const int scroll = position.value(QStringLiteral("scroll")).toInt(-1);
                if (wait || page < 0 || scroll < 0)
                    return {};
                return PageReading{size_t(page), scroll};
            };
            DetailsReading reading{inspection.value(QStringLiteral("page")).toString(),
                                   inspection.value(QStringLiteral("overview")).toString(),
                                   readPosition(QStringLiteral("stack")), readPosition(QStringLiteral("callees")), {}, {}};
            bool showDetails = inspection.value(QStringLiteral("visible")).toBool();
#ifdef KS_HAS_TRACE_DETAILS_SESSION_PAGE
            const auto layout = extensions.value(QStringLiteral("TraceDetailsLayout")).toObject();
            if (layout.value(QStringLiteral("expanded")).isBool() || layout.value(QStringLiteral("activePage")).isString())
                showDetails = false;
#endif
            workspace.inspection = SessionInspection{event, interval, wait, showDetails, std::move(reading)};
        }
        restoreWorkspace(workspace);
    }

    void finishSessionInspection()
    {
        const auto key = std::exchange(sessionTask, {});
        auto inspection = std::exchange(sessionInspection, {});
        if (!key || *key != qMakePair(stream, pid) || !inspection)
            return;
        const auto event = inspection->eventRow, interval = inspection->intervalRow;
        auto **rows = window->traceDataStore()->rows();
        if (inspection->wait) {
            const auto *wait = waitAt(interval);
            if (!wait || !wait->containsEvent(event))
                return;
            const auto [first, last] = waitPhaseRows(*wait, isWokenPhase(*wait, event));
            restoreInspection({event, interval, true, {rows[first]->ts, rows[last]->ts}}, inspection->reading, inspection->highlighted);
        } else {
            const auto *call = callAt(calls, interval);
            if (!call || call->exit < 0)
                return;
            restoreInspection({event, interval, false, {rows[interval]->ts, callEndTime(*call, rows)}}, inspection->reading,
                              inspection->highlighted);
        }
#ifdef KS_HAS_TRACE_DETAILS
        for (auto step = inspection->callTrail.rbegin(); step != inspection->callTrail.rend(); ++step) {
            const auto *call = callAt(calls, step->entry);
            if (!call || call->exit < 0 || (step->event != call->entry && step->event != call->exit)) {
                inspection->callTrail.erase(inspection->callTrail.begin(), step.base());
                break;
            }
        }
        details->restoreCallTrail(std::move(inspection->callTrail));
        setDetourReturn(inspection->detour);
#endif
        if (inspection->showDetails)
            window->showTraceDetailsTab(details);
    }
#endif

    void revealTaskLanes(const TaskView *view)
    {
        auto *traceGraph = window->graphPtr();
#ifdef KS_HAS_TASK_EXTENSION_GEOMETRY
        const int top = graph->taskExtensionTop();
        if (view && view->scrollOffset && top >= 0) {
            if (auto *scroll = traceGraph->findChild<QScrollArea *>()) {
                const int upper = std::max(0, graph->taskExtensionHeight() - laneHeight);
                const int lower = -std::max(0, scroll->viewport()->height() - laneHeight);
                scroll->verticalScrollBar()->setValue(top + qBound(lower, *view->scrollOffset, upper));
                return;
            }
        }
#endif
        traceGraph->scrollToTaskExtension();
    }

    const Wait *waitAt(ssize_t out) const
    {
        const auto found = std::lower_bound(waits.spans.cbegin(), waits.spans.cend(), out,
            [](const Wait &item, ssize_t row) { return item.out < row; });
        return found != waits.spans.cend() && found->out == out ? &*found : nullptr;
    }

    const Wait *waitAtEvent(ssize_t row) const
    {
        const auto found = std::lower_bound(waits.spans.cbegin(), waits.spans.cend(), row,
            [](const Wait &span, ssize_t target) { return span.in < target; });
        if (found == waits.spans.cend() || !found->containsEvent(row))
            return nullptr;
        return &*found;
    }

#ifdef KS_HAS_TRACE_DETAILS
    static std::pair<int64_t, int64_t> waitPhaseRange(const Wait &wait, ssize_t row, kshark_entry *const *rows)
    {
        return waitPhaseInterval(wait, isWokenPhase(wait, row), rows);
    }
#endif

    bool sameInspectedPhase(ssize_t row) const
    {
        if (row < 0 || !lastInspection)
            return false;
        const auto &inspection = *lastInspection;
        if (row == inspection.eventRow)
            return true;
        if (!inspection.wait) {
            const auto *call = callAt(calls, inspection.intervalRow);
            return call && (row == call->entry || row == call->exit);
        }
        const auto *wait = waitAt(inspection.intervalRow);
        return wait && wait->containsEvent(row) && isWokenPhase(*wait, inspection.eventRow) == isWokenPhase(*wait, row);
    }

    void restoreInspection(const Inspection &inspection, [[maybe_unused]] const DetailsReading &reading, bool highlight = true)
    {
        [[maybe_unused]] const Wait *wait = nullptr;
        if (inspection.wait) {
            wait = waitAt(inspection.intervalRow);
            if (!wait)
                return;
        } else if (const auto *call = callAt(calls, inspection.intervalRow); !call || call->exit < 0) {
            return;
        }
        lastInspection = inspection;
        if (highlight && !selectionCleared) {
            picked = inspection.range;
            selected = inspection.eventRow;
        }
        resetSearchPosition();
#ifdef KS_HAS_TRACE_DETAILS
        if (wait)
            details->inspectWait(*wait, inspection.eventRow, task->currentText(), describeWaitCalls(*wait, callContainingRow(wait->out)),
                                 false, reading.wait);
        else
            details->inspect(calls, inspection.intervalRow, false, false, reading, showInlineFrames->isChecked());
        details->restoreReadingTabs(reading, inspection.wait);
        updateInspectionFilterHint();
#endif
    }

    size_t estimateIndexBytes() const
    {
        size_t bytes = sizeof(RecentTask) + indexStringBytes + calls.calls.capacity() * sizeof(Call) +
            calls.inlineReturnSites.capacity() * sizeof(unsigned long long) +
            calls.blocks.capacity() * sizeof(CallBlock) +
            calls.returnOrder.capacity() * sizeof(int) +
            calls.completeRoots.capacity() * sizeof(int) +
            calls.rescheduleOrder.capacity() * sizeof(RescheduleReference) +
            waits.bytes() + symbols.bytes() + lanes.capacity() * sizeof(CallLanes::value_type) +
            size_t(indexCpus.size()) * 64 + size_t(calls.streams.size()) * (sizeof(StreamEvents) + 64);
        for (const auto &lane : lanes) {
            bytes += lane.second.slices.capacity() * sizeof(Slice) +
                lane.second.ends.blocks.capacity() * sizeof(SliceEndOrder::Block) +
                lane.second.inlineRuns.capacity() * sizeof(InlineSiteRun) +
                size_t(lane.second.byCpu.capacity()) * sizeof(void *);
            for (const auto &subset : lane.second.byCpu)
                bytes += sizeof(subset) + 4 * sizeof(void *) + subset.positions.capacity() * sizeof(size_t) +
                    subset.ends.blocks.capacity() * sizeof(SliceEndOrder::Block);
        }
        return bytes;
    }

    void rememberTask()
    {
        if (!indexed)
            return;
        const auto bytes = estimateIndexBytes();
        if (bytes > recentTaskBytesLimit)
            return;
        while (recentTasks.size() >= recentTaskLimit || recentTaskBytes > recentTaskBytesLimit - bytes) {
            recentTaskBytes -= recentTasks.back().memory;
            recentTasks.pop_back();
        }
        recentTasks.push_front({qMakePair(stream, pid), std::move(calls), std::move(waits), std::move(lanes),
            std::move(symbols), std::move(indexCpus), partialCalls, indexStringBytes, bytes});
        recentTaskBytes += bytes;
    }

    std::optional<RecentTask> takeRecentTask(const QPair<int, int> &key)
    {
        const auto found = std::find_if(recentTasks.begin(), recentTasks.end(),
            [&key](const RecentTask &item) { return item.key == key; });
        if (found == recentTasks.end())
            return std::nullopt;
        recentTaskBytes -= found->memory;
        RecentTask result = std::move(*found);
        recentTasks.erase(found);
        return result;
    }

    void planTaskScan(int taskIndex)
    {
        const auto info = catalogStreams.find(stream);
        if (taskIndex < 0 || size_t(taskIndex) >= taskRows.size() || info == catalogStreams.end()) {
            indexRanges.push_back({0, window->traceDataStore()->size()});
        } else {
            const auto &coverage = taskRows[taskIndex];
            if (coverage.graphEntries && !coverage.graphReturns) {
                callScanner->result.callRecordsMaterialized = false;
                partialCalls = true;
            } else {
                if (coverage.graphEntries <= recentTaskBytesLimit / sizeof(Call)) {
                    callScanner->result.calls.reserve(coverage.graphEntries);
                    callScanner->result.returnOrder.reserve(std::min(coverage.graphEntries, coverage.graphReturns));
                }
                coverage.calls.appendTo(indexRanges);
            }
            info->second.losses.appendTo(indexRanges);
            info->second.shared.appendTo(indexRanges, waitScanner->firstScheduledRow());
            mergeRowRanges(indexRanges);
        }
        indexRange = 0;
        indexRow = indexRanges.empty() ? 0 : indexRanges.front().begin;
        indexRead = indexTotal = 0;
        for (const auto &range : indexRanges)
            indexTotal += range.end - range.begin;
    }

    void rebuild()
    {
        const auto choice = task->currentData().toList();
        if (!enabled || loading || choice.size() != 2) {
#ifdef KS_HAS_TRACE_DETAILS
            if (!loading && std::exchange(timelineAnalysisTask, {}))
                rangeAnalysis->clearTask(QStringLiteral("Choose a FuncGraph task to analyze its recording."));
#endif
            notifyCallTreeContext();
            if (enabled && !loading && window->traceDataStore()->size() > 0)
                setTimelineStatus(QStringLiteral("No selectable tasks in this recording"), TimelineNotice::Empty);
            else
                setTimelineStatus(QStringLiteral("Open a trace to select a task"));
            applyLayout();
            return;
        }
        if ((indexed || (phase != Phase::Idle && phase != Phase::Discover)) && choice[0].toInt() == stream && choice[1].toInt() == pid) {
            const bool ready = indexed && (!lanes.empty() || !waits.spans.empty());
            findAction->setEnabled(ready);
            reportAction->setEnabled(ready && canExportReport());
#ifdef KS_HAS_TRACE_DETAILS
            analyzeRange->setEnabled(indexed);
#endif
            if (indexed) {
                refreshEventInspector();
                const auto view = taskViews.constFind(qMakePair(stream, pid));
                applyLayout([&] { revealTaskLanes(view == taskViews.cend() ? nullptr : &*view); });
#ifdef KS_HAS_TRACE_DETAILS
                followCurrentEvent();
#endif
            } else {
                applyLayout();
            }
            return;
        }
        const auto key = qMakePair(choice[0].toInt(), choice[1].toInt());
        auto recent = takeRecentTask(key);
        rememberTaskView();
        rememberTask();
        if (stream >= 0 && pid >= 0 && key != qMakePair(stream, pid))
            clearViewOrigin();
#if defined(KS_HAS_TRACE_DETAILS) && defined(KS_HAS_SESSION_EXTENSIONS)
        const auto followAfterRebuild = sessionTask == key ? pendingFollowRow : std::nullopt;
#endif
#ifdef KS_HAS_TRACE_DETAILS
        if (timelineAnalysisTask && *timelineAnalysisTask != key)
            timelineAnalysisTask.reset();
#endif
        clearIndex(!indexed);
#if defined(KS_HAS_TRACE_DETAILS) && defined(KS_HAS_SESSION_EXTENSIONS)
        pendingFollowRow = followAfterRebuild;
#endif
        stream = key.first;
        pid = key.second;
        notifyCallTreeContext();
        if (recent) {
            calls = std::move(recent->calls);
            waits = std::move(recent->waits);
            lanes = std::move(recent->lanes);
            symbols = std::move(recent->symbols);
            indexCpus = std::move(recent->cpus);
            partialCalls = recent->partialCalls;
            indexStringBytes = recent->stringBytes;
            preparePresentation();
            return;
        }
        callScanner.emplace(stream, pid);
        waitScanner.emplace(stream, pid, switchRouting);
        partialCalls = false;
        planTaskScan(task->currentIndex());
        sliceIndex = waitIndex = 0;
        phase = Phase::Read;
        updateTaskIndexStatus();
        applyLayout();
        indexTimer.start(1);
    }

    static int progress(ssize_t done, ssize_t total) { return total ? int(100.0 * done / total) : 100; }

    bool shouldPublishIndexProgress()
    {
        if (progressUpdate.isValid() && !progressUpdate.hasExpired(50))
            return false;
        progressUpdate.start();
        return true;
    }

    void updateTaskIndexStatus()
    {
        if (!shouldPublishIndexProgress())
            return;
        setTimelineStatus(QStringLiteral("Indexing PID %1 · %2%").arg(pid).arg(progress(indexRead, indexTotal)),
                          TimelineNotice::Progress);
    }

    void updateCatalogStatus(ssize_t size)
    {
        if (!shouldPublishIndexProgress())
            return;
        if (catalogRow < size) {
            setTimelineStatus(QStringLiteral("Finding tasks · %1%").arg(progress(catalogRow, size)), TimelineNotice::Progress);
        } else {
            const auto total = pendingTasks.size() + taskCatalog.size();
            setTimelineStatus(QStringLiteral("Preparing task list · %1%").arg(progress(pendingTasks.size(), total)), TimelineNotice::Progress);
        }
    }

    void indexBatch()
    {
        if (!enabled || loading)
            return;
        const auto *data = window->traceDataStore();
        auto **rows = data->rows();
        const auto size = data->size();
        QElapsedTimer budget;
        budget.start();
        if (phase == Phase::Discover) {
            if (catalogRow < size) {
                kshark_context *context = nullptr;
                kshark_instance(&context);
                DiscoveryCursor cursor;
                do {
                    const auto end = catalogRow + std::min<ssize_t>(indexBatchRows, size - catalogRow);
                    for (; catalogRow < end; ++catalogRow)
                        discover(rows[catalogRow], catalogRow, context, cursor);
                } while (catalogRow < size && !budget.hasExpired(indexBudgetMs));
            }
            if (catalogRow == size && !budget.hasExpired(indexBudgetMs)) {
                prepareTaskList(rows, budget);
                if (taskCatalog.isEmpty()) {
                    publishCatalog();
                    return;
                }
            }
            updateCatalogStatus(size);
            indexTimer.start(1);
            return;
        }
        if (phase == Phase::Read) {
            readBatch(rows, budget);
            if (profileIndex) {
                readNanos += budget.nsecsElapsed();
                if (phase != Phase::Read)
                    qInfo("Read task records: %.3f ms", readNanos / 1e6);
            }
        } else if (phase == Phase::Prepare) {
            prepareBatch(rows, budget);
            if (profileIndex) {
                prepareNanos += budget.nsecsElapsed();
                if (phase != Phase::Prepare)
                    qInfo("Prepare task slices: %.3f ms", prepareNanos / 1e6);
            }
        } else if (phase == Phase::NativePreview) {
#if defined(KS_HAS_BOUNDED_TASK_PREVIEW)
            const auto range = nativePreviewRange();
            graph->prepareTaskPreviewIndex(stream, pid, range.begin, range.end);
#elif defined(KS_HAS_TRANSIENT_TASK_PLOT)
            graph->prepareTaskPreviewIndex(stream, pid);
#endif
            if (profileIndex)
                qInfo("Native task preview index: %.3f ms", budget.nsecsElapsed() / 1e6);
            phase = Phase::Present;
            indexTimer.start(1);
        } else if (phase == Phase::Present) {
            finishIndex();
        }
    }

    void readBatch(kshark_entry **rows, const QElapsedTimer &budget)
    {
        const bool scanWaits = waitScanner->hasSwitchFormat();
        while (indexRange < indexRanges.size() && !budget.hasExpired(indexBudgetMs)) {
            const auto &range = indexRanges[indexRange];
            const auto end = indexRow + std::min<ssize_t>(indexBatchRows, range.end - indexRow);
            indexRead += end - indexRow;
            if (!scanWaits) {
                callScanner->readTaskBatch(rows, indexRow, end, stream);
                indexRow = end;
            } else {
                for (; indexRow < end; ++indexRow) {
                    const auto *entry = rows[indexRow];
                    if (entry->stream_id != stream)
                        continue;
                    callScanner->readTask(entry, indexRow);
                    waitScanner->read(rows, indexRow, pid);
                }
            }
            if (indexRow == range.end && ++indexRange < indexRanges.size())
                indexRow = indexRanges[indexRange].begin;
        }
        if (indexRange == indexRanges.size()) {
            calls = std::move(callScanner->result);
            waits = waitScanner->finish();
            callScanner.reset();
            waitScanner.reset();
            phase = Phase::Prepare;
            setTimelineStatus(QStringLiteral("Preparing timeline for PID %1…").arg(pid), TimelineNotice::Progress);
        } else {
            updateTaskIndexStatus();
        }
        indexTimer.start(1);
    }

    bool indexInlineSiblings(Lane &lane, size_t index, kshark_entry **rows, int64_t endTime)
    {
        if (calls.inlineReturnSites.size() != calls.calls.size())
            return false;
        const auto &call = calls.calls[index];
        const auto previousIndex = std::exchange(lane.previousInlineSibling, int(index));
        const auto site = calls.inlineReturnSites[index];
        if (!site || previousIndex < 0 || call.parent < 0)
            return false;
        const auto &previous = calls.calls[previousIndex];
        if (previous.parent != call.parent || previous.context != call.context || previous.exit >= call.entry ||
            calls.calls[call.parent].exit < call.exit || rows[previous.entry]->cpu != rows[call.entry]->cpu)
            return false;
        const auto startTime = rows[call.entry]->ts;
        const auto previousEndTime = callEndTime(previous, rows);
        if (previousEndTime > startTime)
            return false;
        if (calls.inlineReturnSites[previousIndex] != site)
            return true;

        const auto duration = endTime - startTime;
        if (!lane.inlineRuns.empty() && lane.inlineRuns.back().lastEntry == previous.entry) {
            auto &run = lane.inlineRuns.back();
            run.lastEntry = call.entry;
            run.endTime = endTime;
            run.tracedTime += duration;
            ++run.calls;
        } else {
            lane.inlineRuns.push_back({previous.entry, call.entry, endTime,
                                       previousEndTime - rows[previous.entry]->ts + duration, 2});
        }
        return true;
    }

    void prepareBatch(kshark_entry **rows, const QElapsedTimer &budget)
    {
        const auto source = calls.streams.value(stream);
        const auto count = calls.calls.size();
        do {
            const auto end = std::min(count, sliceIndex + indexBatchRows);
            for (; sliceIndex < end; ++sliceIndex) {
                const auto &call = calls.calls[sliceIndex];
                if (sliceIndex % callRangeBlock == 0)
                    calls.blocks.emplace_back();
                auto &block = calls.blocks.back();
                block.lastReturn = std::max(block.lastReturn, call.exit);
                if (call.exit < 0 || rows[call.exit]->ts < rows[call.entry]->ts) {
                    partialCalls = true;
                    if (const auto lane = laneBuilder.find(call.depth); lane != laneBuilder.end())
                        lane->second.previousInlineSibling = -1;
                    continue;
                }
                if (call.parent < 0)
                    calls.completeRoots.push_back(int(sliceIndex));
                const auto *entry = rows[call.entry];
                const int entryCpu = entry->cpu;
                indexCpus[entryCpu] = true;
                int symbol = symbols.id(call.address);
                if (symbol < 0) {
                    const auto name = functionName(source, call.address);
                    const auto display = fg::compactFunctionName(name);
                    indexStringBytes += 32 + size_t(name.capacity() + 1) * sizeof(QChar);
                    if (display != name)
                        indexStringBytes += 32 + size_t(display.capacity() + 1) * sizeof(QChar);
                    symbol = symbols.append(call.address, {name, display, sliceNameHash(name)});
                }
                block.addSymbol(symbols.entries.at(symbol).hash);
                auto &lane = laneBuilder[call.depth];
                const auto endTime = callEndTime(call, rows);
                if (call.entry == call.exit)
                    block.lastFoldedEnd = std::max(block.lastFoldedEnd, endTime);
                const bool followsInlineSibling = indexInlineSiblings(lane, sliceIndex, rows, endTime);
                lane.slices.push_back({entry->ts, endTime, call.entry, call.exit,
                                       symbol, call.depth, call.context, call.rescheduleSamples, followsInlineSibling,
                                       call.contextInferred});
                lane.indexSlice(entryCpu, lane.slices.size() - 1);
            }
            const auto endWait = std::min(waits.spans.size(), waitIndex + indexBatchRows);
            for (; waitIndex < endWait; ++waitIndex) {
                const auto &wait = waits.spans[waitIndex];
                const auto outCpu = rows[wait.out]->cpu;
                indexCpus[outCpu] = true;
                waits.indexSpan(waitIndex, outCpu);
                if (!wait.where.isEmpty())
                    indexStringBytes += 32 + size_t(wait.where.capacity() + 1) * sizeof(QChar);
            }
        } while ((sliceIndex < count || waitIndex < waits.spans.size()) && !budget.hasExpired(indexBudgetMs));
        if (sliceIndex < count || waitIndex < waits.spans.size())
            indexTimer.start(1);
        else {
#ifndef KS_HAS_TRACE_DETAILS
            std::vector<unsigned long long>().swap(calls.inlineReturnSites);
#endif
            lanes.reserve(laneBuilder.size());
            for (auto &[recordedDepth, lane] : laneBuilder)
                lanes.emplace_back(recordedDepth, std::move(lane));
            laneBuilder.clear();
            preparePresentation();
        }
    }

#ifdef KS_HAS_BOUNDED_TASK_PREVIEW
    RowRange nativePreviewRange() const
    {
        const auto taskIndex = task->currentIndex();
        const auto source = catalogStreams.find(stream);
        if (taskIndex < 0 || size_t(taskIndex) >= taskRows.size() || source == catalogStreams.end())
            return {};
        auto bounds = taskRows[taskIndex].previewRows;
        const auto special = source->second.previewSpecialRows;
        if (special.end) {
            bounds.begin = std::min(bounds.begin, special.begin);
            bounds.end = std::max(bounds.end, special.end);
        }
        return bounds;
    }
#endif

    void preparePresentation()
    {
#ifdef KS_HAS_TRANSIENT_TASK_PLOT
        if ((!lanes.empty() || !waits.spans.empty()) && graph->taskPreviewNeedsIndex(stream, pid)) {
            phase = Phase::NativePreview;
            setTimelineStatus(QStringLiteral("Preparing timeline for PID %1…").arg(pid), TimelineNotice::Progress);
            if (graph->taskExtensionHeight() > 0)
                applyLayout();
            indexTimer.start(1);
            return;
        }
#endif
        finishIndex();
    }

    void focusChosenTask()
    {
        if (!enabled || loading)
            return;
        if (graph->isVisible()) {
            graph->setFocus(Qt::OtherFocusReason);
        } else if (indexed && emptyTaskAction->isVisible()) {
            emptyTaskAction->setFocus(Qt::OtherFocusReason);
        } else {
            task->setFocus(Qt::OtherFocusReason);
            focusChosenTaskWhenReady = !indexed;
        }
    }

    uint8_t schedulingEvidence() const
    {
        const auto found = catalogStreams.find(stream);
        return found == catalogStreams.end() ? 0 : found->second.schedulingEvidence;
    }

    size_t waitsWithWakeup() const
    {
        return waits.all.phasesBefore(waits.spans.size()) - waits.spans.size();
    }

    QString recordingCoverage(const QStringList &unpositionedLoss) const
    {
        const auto evidence = schedulingEvidence();
        QStringList lines{
            QStringLiteral("Task PID %1 · Stream %2").arg(pid).arg(stream),
            lanes.empty() ? QStringLiteral("Function calls: no complete calls reconstructed for this task.")
                          : QStringLiteral("Function calls: complete calls reconstructed for this task."),
            (evidence & SwitchSeen) ? QStringLiteral("Off-CPU waits: %1 complete, %2 with a matched wake-up.")
                                      .arg(waits.spans.size()).arg(waitsWithWakeup())
                                    : QStringLiteral("Off-CPU waits: unavailable; no sched_switch events in this stream."),
            QString(),
            (evidence & WakeSeen) ? QStringLiteral("Wake-up events: present in this stream.")
                                  : QStringLiteral("Wake-up events: not present in this stream."),
            (evidence & BlockedReasonSeen) ? QStringLiteral("Blocked-reason events: present in this stream.")
                                          : QStringLiteral("Blocked-reason events: not present in this stream.")
        };
        const auto clock = recordedTextClock(stream);
        if (!clock.label.isEmpty())
            lines.insert(1, QStringLiteral("Trace clock: %1").arg(clock.label));
        if (calls.lost || calls.incomplete || partialCalls || waits.partial || !clock.crossCpuWarning.isEmpty() || !unpositionedLoss.isEmpty()) {
            lines << QString() << QStringLiteral("Coverage warnings:");
            if (!clock.crossCpuWarning.isEmpty())
                lines << clock.crossCpuWarning;
            if (calls.lost)
                lines << QStringLiteral("The recorder reported lost events in this stream.");
            lines << unpositionedLoss;
            if (calls.incomplete || partialCalls)
                lines << QStringLiteral("Some function call records could not be paired or decoded.");
            if (waits.partial)
                lines << QStringLiteral("Off-CPU coverage may be incomplete.");
        }
        lines << QString() << QStringLiteral("An event present in the stream may not match this task. Missing records do not prove the activity did not occur.");
        return lines.join(QLatin1Char('\n'));
    }

    void finishIndex()
    {
        phase = Phase::Idle;
        const auto saved = taskViews.constFind(qMakePair(stream, pid));
        const auto *view = saved == taskViews.cend() ? nullptr : &*saved;
        const QSignalBlocker block(cpu), blockDepth(depth);
        cpu->clear();
        cpu->addItem(QStringLiteral("All CPUs"), -1);
        for (const auto id : indexCpus.keys())
            cpu->addItem(QStringLiteral("CPU %1").arg(id), id);
        cpu->setCurrentIndex(std::max(0, cpu->findData(view ? view->cpuId : -1)));
        cpu->setEnabled(cpu->count() > 1);
        depth->setEnabled(!lanes.empty());
        depth->setCurrentIndex(std::max(0, depth->findData(view ? view->depthLimit : allLevels)));
        if (!lanes.empty())
            depth->setItemText(0, QStringLiteral("All levels (%1)").arg(lanes.size()));
        const bool empty = lanes.empty() && waits.spans.empty();
        QString text = empty ? QStringLiteral("No complete calls or off-CPU waits for this task")
            : lanes.empty() ? QStringLiteral("Off-CPU waits · no complete calls")
            : !(schedulingEvidence() & SwitchSeen) ? QStringLiteral("Calls · no sched_switch events")
            : waits.spans.empty() ? QStringLiteral("Calls · no complete off-CPU waits")
            : waitsWithWakeup() ? QStringLiteral("Calls · off-CPU · wake-up") : QStringLiteral("Calls · off-CPU");
        const auto unpositionedLoss = unpositionedTextLoss(stream);
        const bool partial = waits.partial || calls.lost || calls.incomplete || partialCalls || !unpositionedLoss.isEmpty();
        if (partial)
            text += QStringLiteral(" · partial data");
        const auto coverageText = recordingCoverage(unpositionedLoss);
        const auto coverageCaption = partial ? QStringLiteral("Partial data") :
            !(schedulingEvidence() & SwitchSeen) ? QStringLiteral("No switches") : QStringLiteral("Coverage");
        coverageButton->setText(coverageCaption);
        coverageButton->setAccessibleName(QStringLiteral("Recording coverage: %1").arg(coverageCaption));
        coverageButton->setToolTip(coverageText);
        coverageButton->setIcon(partial ? controls->style()->standardIcon(QStyle::SP_MessageBoxWarning) : QIcon());
        setTimelineStatus(text, empty ? TimelineNotice::Empty : TimelineNotice::Hidden, true);
        status->setToolTip(coverageText);
        indexed = true;
        updateReturnViewAction();
        refreshEventInspector();
#ifdef KS_HAS_TRACE_DETAILS
        showInlineFrames->setEnabled(!lanes.empty());
#endif
        notifyCallTreeContext();
        findAction->setEnabled(!empty);
        reportAction->setEnabled(!empty && canExportReport());
#ifdef KS_HAS_TRACE_DETAILS
        analyzeRange->setEnabled(true);
        updateAnalysisCpus();
        if (std::exchange(timelineAnalysisTask, {}) == qMakePair(stream, pid))
            restoreAnalysisRows();
#endif
        updateSearchModes();
        restartSearch();
#ifndef KS_HAS_TRANSIENT_TASK_PLOT
        auto *traceGraph = window->graphPtr();
        if (!graph->_streamPlots.value(stream)._taskList.contains(pid))
            traceGraph->addTaskPlot(stream, pid);
#endif
        applyLayout([&] { revealTaskLanes(view); });
#ifdef KS_HAS_SESSION_EXTENSIONS
        const bool restoringSession = sessionInspection.has_value();
        finishSessionInspection();
#endif
#ifdef KS_HAS_TRACE_DETAILS
        const bool restoreTaskInspection = !pendingEvent && !pendingFollowRow && view && view->inspection;
        const bool sameEventsRow = restoreTaskInspection && view->eventsRowAtSave == originalSelectedEvent(window);
        if (restoreTaskInspection)
            restoreInspection(*view->inspection, view->reading, sameEventsRow && view->inspectionHighlighted);
#else
        if (view && view->inspection)
            restoreInspection(*view->inspection, view->reading);
#endif
#ifdef KS_HAS_TRACE_DETAILS
        const bool keepReading = sameEventsRow && lastInspection;
#ifdef KS_HAS_SESSION_EXTENSIONS
        if (!restoringSession || pendingFollowRow)
#endif
            if (!keepReading)
                followCurrentEvent();
        finishEventInspection();
#endif
        if (std::exchange(focusChosenTaskWhenReady, false) && window->focusWidget() == task &&
            !QApplication::activePopupWidget())
            focusChosenTask();
    }

    int levels() const
    {
        const int available = int(lanes.size());
        const int requested = depth->currentData().toInt();
        return requested == allLevels ? available : std::min(available, requested);
    }

    bool tracksAvailable() const
    {
        return enabled && indexed && !loading && (!lanes.empty() || !waits.spans.empty());
    }

    bool canExportReport() const
    {
        const auto source = catalogStreams.find(stream);
        if (source == catalogStreams.end())
            return false;
        const auto &events = source->second.events;
#ifdef KS_FTRACE_TEXT_FORMAT
        if (events.text)
            return kshark_text_has_graph_columns(events.stream);
#endif
        return events.tep;
    }

    bool canPickDepth() const
    {
        return tracksAvailable() && levels() > 0 && !window->graphPtr()->isBusy();
    }

    void showDepthPicker()
    {
        if (!canPickDepth())
            return;
        const int count = levels();
        const auto revision = interactionRevision;
        QDialog dialog(window);
        dialog.setObjectName(QStringLiteral("funcgraph-depth-picker"));
        dialog.setWindowTitle(QStringLiteral("Go to call depth"));
        dialog.resize(380, 360);
        auto *layout = new QVBoxLayout(&dialog);
        auto *summary = new QLabel(QStringLiteral("%1 of %2 recorded call depths are visible.\nThe time range, filters and selection stay unchanged.")
            .arg(count).arg(lanes.size()), &dialog);
        summary->setWordWrap(true);
        layout->addWidget(summary);
        auto *input = new QLineEdit(&dialog);
        input->setObjectName(QStringLiteral("funcgraph-depth-query"));
        input->setAccessibleName(QStringLiteral("Recorded call depth"));
        input->setPlaceholderText(QStringLiteral("Type a depth or choose from the list"));
        input->setMaxLength(12);
        layout->addWidget(input);
        auto *list = new QTableView(&dialog);
        list->setObjectName(QStringLiteral("funcgraph-depth-list"));
        list->setAccessibleName(QStringLiteral("Visible recorded call depths"));
        list->setSelectionMode(QAbstractItemView::SingleSelection);
        list->setSelectionBehavior(QAbstractItemView::SelectRows);
        list->setEditTriggers(QAbstractItemView::NoEditTriggers);
        list->setShowGrid(false);
        list->setAlternatingRowColors(true);
        list->setVerticalScrollMode(QAbstractItemView::ScrollPerItem);
        list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto *model = new DepthListModel(lanes, count, list);
        list->setModel(model);
        list->horizontalHeader()->hide();
        list->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        list->verticalHeader()->hide();
        list->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        list->verticalHeader()->setDefaultSectionSize(list->fontMetrics().height() + 8);
        layout->addWidget(list);
        auto *hint = new QLabel(&dialog);
        hint->setObjectName(QStringLiteral("funcgraph-depth-hint"));
        layout->addWidget(hint);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        auto *jump = buttons->button(QDialogButtonBox::Ok);
        jump->setText(QStringLiteral("Go to depth"));
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(list, &QTableView::doubleClicked, &dialog, [&dialog, jump] {
            if (jump->isEnabled())
                dialog.accept();
        });
        bool updating = false;
        const auto useSelection = [&](const QModelIndex &index) {
            if (updating || !index.isValid())
                return;
            const QSignalBlocker block(input);
            input->setText(QString::number(index.data(Qt::UserRole).toInt()));
            hint->clear();
            jump->setEnabled(true);
        };
        connect(list->selectionModel(), &QItemSelectionModel::currentChanged, &dialog, useSelection);
        connect(input, &QLineEdit::textChanged, &dialog, [&](const QString &text) {
            const QScopedValueRollback<bool> sync(updating, true);
            bool valid = false;
            const int recorded = text.trimmed().toInt(&valid);
            const auto target = valid ? model->indexForDepth(recorded) : QModelIndex{};
            list->setCurrentIndex(target);
            jump->setEnabled(target.isValid());
            if (target.isValid()) {
                list->scrollTo(target);
                hint->clear();
            } else if (valid && laneAtDepth(recorded) != lanes.cend()) {
                hint->setText(QStringLiteral("This depth is hidden by the Call depth filter."));
            } else if (!text.trimmed().isEmpty()) {
                hint->setText(QStringLiteral("Choose a depth that was recorded for this task."));
            } else {
                hint->clear();
            }
        });
        const int firstVisible = std::clamp(recordedLane((viewportBodyTop() - graph->taskExtensionRect().top()) / laneHeight), 1, count);
        const auto initial = model->index(firstVisible - 1);
        list->setCurrentIndex(initial);
        QTimer::singleShot(0, list, [list, initial] { list->scrollTo(initial, QAbstractItemView::PositionAtCenter); });
        input->setFocus();
        input->selectAll();
        if (dialog.exec() != QDialog::Accepted || !canPickDepth() || revision != interactionRevision || !jump->isEnabled())
            return;
        const auto origin = currentViewPosition();
        const int level = list->currentIndex().row() + 1;
        window->graphPtr()->scrollToTaskExtensionLane(displayLane(level) * laneHeight + laneHeight / 2);
        rememberViewJump(origin);
        graph->setFocus(Qt::OtherFocusReason);
    }

    int displayedLaneCount() const
    {
#ifdef KS_HAS_TRACE_DETAILS
        return std::max(levels() + 1, inlineProjectedHeight);
#else
        return levels() + 1;
#endif
    }

    int displayLane(int recorded, [[maybe_unused]] ssize_t entry = -1) const
    {
#ifdef KS_HAS_TRACE_DETAILS
        if (entry >= 0) {
            const auto moved = std::lower_bound(inlineCallShifts.cbegin(), inlineCallShifts.cend(), entry,
                [](const auto &candidate, ssize_t row) { return candidate.first < row; });
            if (moved != inlineCallShifts.cend() && moved->first == entry)
                return recorded + moved->second;
        } else if (recorded > 0 && recorded < int(firstProjectedLane.size())) {
            return firstProjectedLane[recorded];
        }
#endif
        return recorded;
    }

    const Lane *displayedCalls(int lane) const
    {
#ifdef KS_HAS_TRACE_DETAILS
        const auto projected = inlineProjectedCalls.find(lane);
        if (projected != inlineProjectedCalls.end())
            return &projected->second;
#endif
        return lane > 0 && lane <= levels() ? &lanes[lane - 1].second : nullptr;
    }

    int recordedLane(int displayed) const
    {
        if (const auto *lane = displayedCalls(displayed); lane && !lane->slices.empty())
            return int(laneAtDepth(lane->slices.front().depth) - lanes.cbegin()) + 1;
        return displayed;
    }

#ifdef KS_HAS_TRACE_DETAILS
    const Call *inlineReturnSiteOwner(ssize_t row, const QJsonArray &chain) const
    {
        const auto *owner = chain.isEmpty() ? nullptr : callAt(calls, row);
        if (!owner || owner->exit < 0 || calls.inlineReturnSites.size() != calls.calls.size())
            return owner;
        const auto site = calls.inlineReturnSites[owner - calls.calls.data()];
        if (!site || owner->parent < 0 || calls.inlineReturnSites[owner->parent] != site)
            return owner;

        auto **rows = window->traceDataStore()->rows();
        const auto outer = chain.last().toObject();
        const auto source = calls.streams.value(stream);
        auto containing = outer.value("function").toString();
        if (outer.value("inline_chain_truncated").toBool()) {
            containing = source.text ? recordedCallSite(source, site).section(QLatin1Char('+'), 0, 0)
                                     : functionName(source.tep, site - 1);
            if (containing.isEmpty())
                return owner;
        }
        containing = fg::compactFunctionName(containing);
        while (owner->parent >= 0 && calls.inlineReturnSites[owner->parent] == site) {
            const auto &parent = calls.calls[owner->parent];
            if (owner->depth != parent.depth + 1 || owner->context != parent.context ||
                parent.entry >= owner->entry || owner->exit >= parent.exit ||
                rows[owner->entry]->ts > rows[owner->exit]->ts)
                break;
            const auto *parentName = symbols.find(parent.address);
            const auto *childName = symbols.find(owner->address);
            if (!parentName || !childName || parentName->label == childName->label || parentName->label == containing)
                break;
            owner = &parent;
        }
        return owner;
    }

    void scrollToInlineTracks()
    {
        if (inlineSlices.empty())
            return;
        const auto [selectedRow, chain] = details->inlineFrames();
        const auto *owner = inlineReturnSiteOwner(selectedRow, chain);
        const auto row = owner ? owner->entry : selectedRow;
        const auto slice = std::find_if(inlineSlices.cbegin(), inlineSlices.cend(),
                                       [row](const InlineTrackSlice &candidate) { return candidate.row == row; });
        const int first = slice == inlineSlices.cend() ? inlineSlices.front().firstLane : slice->firstLane;
        window->graphPtr()->scrollToTaskExtensionLane(first * laneHeight + laneHeight / 2);
    }

    void revealInlineTracksFromSource()
    {
        if (!tracksAvailable() || window->graphPtr()->isBusy())
            return;
        const auto [row, frames] = details->inlineFrames();
        const auto *call = inlineReturnSiteOwner(row, frames);
        if (!call || call->exit < 0)
            return;
        const auto entryCpu = window->traceDataStore()->rows()[call->entry]->cpu;
        if (!laneMatchesFilters(callLane(*call), entryCpu)) {
            window->statusBar()->showMessage(QStringLiteral("The timeline CPU or depth filter hides this call."), 5000);
            return;
        }
        if (!showInlineFrames->isChecked())
            showInlineFrames->setChecked(true);
        else if (!refreshInlineTrackLayout(true))
            scrollToInlineTracks();
        if (!inlineSlices.empty())
            graph->setFocus(Qt::OtherFocusReason);
    }

    void queueInlineLayout()
    {
        if (!showInlineFrames->isChecked() || inlineLayoutQueued)
            return;
        inlineLayoutQueued = true;
        QTimer::singleShot(0, this, [this] {
            inlineLayoutQueued = false;
            if (showInlineFrames->isChecked())
                refreshInlineTrackLayout();
        });
    }

    void clearInlineDiscovery()
    {
        inlineDiscoveryTimer.stop();
        inlineView.reset();
        inlineCandidateSites.clear();
        details->setInlineDiscoverySites({});
    }

    void queueInlineDiscovery()
    {
        if (showInlineFrames->isChecked() && tracksAvailable() && details->canDiscoverInlineSites())
            inlineDiscoveryTimer.start(75);
    }

    static const InlineSiteRun *inlineRunAt(const Lane &lane, ssize_t row)
    {
        const auto &runs = lane.inlineRuns;
        const auto run = std::lower_bound(runs.cbegin(), runs.cend(), row,
            [](const InlineSiteRun &range, ssize_t entry) { return range.lastEntry < entry; });
        return run != runs.cend() && run->firstEntry <= row ? &*run : nullptr;
    }

    void discoverVisibleInlineSites()
    {
        if (!showInlineFrames->isChecked() || !tracksAvailable() || !details->canDiscoverInlineSites())
            return;
        const auto *histo = graph->model()->histo();
        const int cpuFilter = cpu->currentData().toInt();
        const InlineView view{histo->min, histo->max, cpuFilter, levels(), details->inlineDiscoveryVersion()};
        if (inlineView == view)
            return;
        inlineView = view;
        inlineCandidateSites.clear();
        QStringList sites, contextSites;
        const auto source = calls.streams.value(stream);
        if ((source.tep || source.text) && calls.inlineReturnSites.size() == calls.calls.size()) {
            constexpr int maxCandidates = 768;
            constexpr int contextRunsPerSide = 8;
            const auto numLanes = std::min(levels(), maxCandidates);
            auto remaining = maxCandidates;
            auto contextRemaining = 192;
            QHash<unsigned long long, QString> formatted;
            QSet<QString> unique, uniqueContext;
            const auto consider = [&](const Slice &slice, bool context) {
                const auto *call = callAt(calls, slice.entry);
                if (!call)
                    return;
                const auto site = calls.inlineReturnSites[call - calls.calls.data()];
                if (!site)
                    return;
                auto found = formatted.constFind(site);
                if (found == formatted.cend())
                    found = formatted.insert(site, recordedCallSite(source, site));
                if (found->isEmpty())
                    return;
                inlineCandidateSites.append({slice.entry, *found});
                auto &seen = context ? uniqueContext : unique;
                if (!seen.contains(*found)) {
                    seen.insert(*found);
                    (context ? contextSites : sites).append(*found);
                }
            };
            for (int level = 0; level < numLanes; ++level) {
                const auto &lane = lanes[level].second;
                const auto collect = [&](auto begin, auto end, const SliceEndOrder &order, auto sliceOf) {
                    const auto first = order.firstAtOrAfter(begin, begin, end, histo->min, sliceOf);
                    const auto last = std::upper_bound(first, end, histo->max, [&](int64_t time, const auto &item) {
                        return time < sliceOf(item).startTime;
                    });
                    const auto count = last - first;
                    const auto take = std::min<decltype(last - first)>(count, remaining / (numLanes - level));
                    remaining -= take;
                    auto next = first;
                    for (decltype(last - first) offset = 0; offset < take && next != last; ++offset) {
                        const auto position = take == 1 ? 0 : offset * (count - 1) / (take - 1);
                        auto candidate = std::max(next, first + position);
                        if (sliceOf(*candidate).endTime < histo->min)
                            candidate = order.firstAtOrAfter(begin, candidate + 1, last, histo->min, sliceOf);
                        if (candidate == last)
                            break;
                        consider(sliceOf(*candidate), false);
                        next = candidate + 1;
                    }
                    if (first == last && (first == begin || first == end || !sliceOf(*first).followsInlineSibling))
                        return;
                    const auto firstOfRun = [&](auto item) {
                        const auto *run = inlineRunAt(lane, sliceOf(*item).entry);
                        return run ? std::lower_bound(begin, item, run->firstEntry, [&](const auto &candidate, ssize_t row) {
                            return sliceOf(candidate).entry < row;
                        }) : item;
                    };
                    const auto afterRun = [&](auto item) {
                        const auto *run = inlineRunAt(lane, sliceOf(*item).entry);
                        return run ? std::upper_bound(item, end, run->lastEntry, [&](ssize_t row, const auto &candidate) {
                            return row < sliceOf(candidate).entry;
                        }) : std::next(item);
                    };
                    auto left = first != last ? firstOfRun(first) : first;
                    auto right = first != last ? afterRun(std::prev(last)) : last;
                    for (int distance = 0; distance < contextRunsPerSide && contextRemaining > 0; ++distance) {
                        bool added = false;
                        if (left != begin && sliceOf(*left).followsInlineSibling) {
                            left = firstOfRun(std::prev(left));
                            consider(sliceOf(*left), true);
                            --contextRemaining;
                            added = true;
                        }
                        if (contextRemaining > 0 && right != end && sliceOf(*right).followsInlineSibling) {
                            consider(sliceOf(*right), true);
                            right = afterRun(right);
                            --contextRemaining;
                            added = true;
                        }
                        if (!added)
                            break;
                    }
                };
                if (cpuFilter < 0)
                    collect(lane.slices.cbegin(), lane.slices.cend(), lane.ends, [](const Slice &slice) -> const Slice & { return slice; });
                else if (const auto subset = lane.byCpu.constFind(cpuFilter); subset != lane.byCpu.cend())
                    collect(subset->positions.cbegin(), subset->positions.cend(), subset->ends,
                        [&](size_t index) -> const Slice & { return lane.slices[index]; });
            }
            for (const auto &site : contextSites)
                if (!unique.contains(site))
                    sites.append(site);
        }
        details->setInlineDiscoverySites(std::move(sites));
        queueInlineLayout();
    }

    bool refreshInlineTrackLayout(bool scrollToTracks = false)
    {
        const auto previous = std::move(inlineSlices);
        const int previousHeight = displayedLaneCount();
        const bool showTracks = tracksAvailable();
        const bool projectionChanged = prepareInlineTracks(showTracks);
        if (displayedLaneCount() != previousHeight) {
            std::function<void()> position;
            if (scrollToTracks && !inlineSlices.empty())
                position = [this] { scrollToInlineTracks(); };
            layoutTracks(showTracks, position);
            return true;
        }
        if (projectionChanged || inlineSlices != previous) {
            updateInlineHighlight({});
            hideTimelineTooltip();
            ++interactionRevision;
            dismissTimelineMenus();
            graph->QWidget::update();
        }
        return false;
    }

    static bool sharesInlineEdge(const InlineTrackSlice &left, const InlineTrackSlice &right, int order)
    {
        const int leftIndex = left.frameCount() - 1 - order;
        const int rightIndex = right.frameCount() - 1 - order;
        if (leftIndex + 1 >= left.chain.size() || rightIndex + 1 >= right.chain.size())
            return false;
        const auto leftCaller = left.chain.at(leftIndex + 1).toObject();
        const auto rightCaller = right.chain.at(rightIndex + 1).toObject();
        return leftCaller.value("function") == rightCaller.value("function") &&
               leftCaller.value("file") == rightCaller.value("file") &&
               leftCaller.value("line") == rightCaller.value("line") &&
               left.chain.at(leftIndex).toObject().value("function") == right.chain.at(rightIndex).toObject().value("function");
    }

    void foldInlinePrefixes(size_t first, size_t end)
    {
        std::vector<size_t> owners;
        for (auto index = first; index < end; ++index) {
            auto &slice = inlineSlices[index];
            int shared = 0;
            if (index > first) {
                const auto &previous = inlineSlices[index - 1];
                if (previous.lastEntry == slice.previousSibling) {
                    const auto comparable = std::min(slice.frameCount(), previous.frameCount());
                    for (; shared < comparable && sharesInlineEdge(previous, slice, shared); ++shared) {
                        auto &span = *inlineSlices[owners[shared]].spans[shared];
                        auto &next = slice.spans[shared];
                        span.range.second = next->range.second;
                        span.tracedTime += next->tracedTime;
                        span.calls += next->calls;
                        next.reset();
                    }
                }
            }
            owners.resize(shared);
            owners.resize(slice.frameCount(), index);
        }
    }

    bool projectInlineCalls(std::vector<InlineExpansion> expansions, bool force)
    {
        if (!force && expansions == inlineExpansions)
            return false;
        clearPaintedHits();
        inlineExpansions = std::move(expansions);
        inlineCallShifts.clear();
        inlineProjectedCalls.clear();
        firstProjectedLane.clear();
        inlineProjectedHeight = 0;
        if (inlineExpansions.empty())
            return true;

        std::vector<std::pair<ssize_t, int>> owners;
        for (const auto &[first, last, lane, frames] : inlineExpansions) {
            const auto &slices = lanes[lane - 1].second.slices;
            auto slice = std::lower_bound(slices.cbegin(), slices.cend(), first,
                [](const Slice &candidate, ssize_t row) { return candidate.entry < row; });
            for (; slice != slices.cend() && slice->entry <= last; ++slice)
                owners.emplace_back(slice->entry, frames);
        }
        std::sort(owners.begin(), owners.end());

        const int levelCount = levels();
        auto **rows = window->traceDataStore()->rows();
        auto call = calls.calls.cbegin();
        ssize_t branchEnd = -1;
        auto owner = owners.cbegin();
        while (call != calls.calls.cend()) {
            if (call->entry > branchEnd) {
                if (owner == owners.cend())
                    break;
                call = std::lower_bound(call, calls.calls.cend(), owner->first,
                    [](const Call &candidate, ssize_t row) { return candidate.entry < row; });
            }
            if (call == calls.calls.cend())
                break;
            int frames = 0;
            for (; owner != owners.cend() && owner->first <= call->entry; ++owner)
                if (owner->first == call->entry)
                    frames = std::max(frames, owner->second);
            const auto parentShift = call->parent >= 0 ? displayLane(0, calls.calls[call->parent].entry) : 0;
            if (frames)
                branchEnd = std::max(branchEnd, call->exit);
            const auto shift = frames + parentShift;
            if (shift) {
                inlineCallShifts.emplace_back(call->entry, shift);
                const int recorded = callLane(*call);
                if (recorded > 0 && recorded <= levelCount && call->exit >= 0 && rows[call->entry]->ts <= rows[call->exit]->ts) {
                    inlineProjectedCalls.try_emplace(recorded);
                    inlineProjectedCalls.try_emplace(recorded + shift);
                    inlineProjectedHeight = std::max(inlineProjectedHeight, recorded + shift + 1);
                }
            }
            ++call;
        }

        firstProjectedLane.resize(levelCount + 1);
        for (int recorded = 1; recorded <= levelCount; ++recorded) {
            firstProjectedLane[recorded] = recorded;
            if (inlineProjectedCalls.find(recorded) == inlineProjectedCalls.end())
                continue;
            int firstDisplay = std::numeric_limits<int>::max();
            auto moved = inlineCallShifts.cbegin();
            for (const auto &slice : lanes[recorded - 1].second.slices) {
                for (; moved != inlineCallShifts.cend() && moved->first < slice.entry; ++moved) {}
                const int display = recorded + (moved != inlineCallShifts.cend() && moved->first == slice.entry ? moved->second : 0);
                inlineProjectedCalls.at(display).slices.push_back(slice);
                firstDisplay = std::min(firstDisplay, display);
            }
            if (firstDisplay != std::numeric_limits<int>::max())
                firstProjectedLane[recorded] = firstDisplay;
        }
        for (auto &[lane, projected] : inlineProjectedCalls) {
            auto &slices = projected.slices;
            const auto byEntry = [](const Slice &left, const Slice &right) { return left.entry < right.entry; };
            if (!std::is_sorted(slices.cbegin(), slices.cend(), byEntry))
                std::sort(slices.begin(), slices.end(), byEntry);
            for (size_t index = 0; index < slices.size(); ++index) {
                projected.indexSlice(rows[slices[index].entry]->cpu, index);
                projected.mixedDepths |= slices[index].depth != slices.front().depth;
            }
        }
        return true;
    }

    bool prepareInlineTracks(bool showTracks, bool forceProjection = false)
    {
        inlineSlices.clear();
        inlineTrackLanes.clear();
        if (!showTracks || !showInlineFrames->isChecked())
            return projectInlineCalls({}, forceProjection);
        auto **rows = window->traceDataStore()->rows();
        const auto add = [&](ssize_t row, const QJsonArray &chain, bool inspected) {
            const auto *call = inlineReturnSiteOwner(row, chain);
            if (!call || call->exit < 0)
                return;
            row = call->entry;
            const int lane = callLane(*call);
            if (!laneMatchesFilters(lane, rows[row]->cpu))
                return;
            const int frames = chain.size() - !chain.last().toObject().value("inline_chain_truncated").toBool();
            const auto &recordedLane = lanes[lane - 1].second;
            const auto *run = inlineRunAt(recordedLane, row);
            const auto endTime = callEndTime(*call, rows);
            const auto invocation = run ? *run : InlineSiteRun{row, row, endTime, endTime - rows[row]->ts, 1};
            const auto &slices = recordedLane.slices;
            const auto recorded = std::lower_bound(slices.cbegin(), slices.cend(), invocation.firstEntry,
                [](const Slice &slice, ssize_t entry) { return slice.entry < entry; });
            if (recorded == slices.cend() || recorded->entry != invocation.firstEntry)
                return;
            const ssize_t previous = recorded != slices.cbegin() && recorded->followsInlineSibling ? std::prev(recorded)->entry : -1;
            const InlineFrameSpan span{{rows[invocation.firstEntry]->ts, invocation.endTime},
                                       invocation.tracedTime, invocation.calls};
            inlineSlices.push_back({row, invocation.firstEntry, invocation.lastEntry, previous, lane, 0, inspected, chain,
                                    std::vector<std::optional<InlineFrameSpan>>(frames, span)});
        };
        for (const auto &[row, chain] : details->knownInlineSites())
            add(row, chain, true);
        for (const auto &[row, site] : inlineCandidateSites)
            add(row, details->discoveredInlineSite(site), false);
        std::stable_sort(inlineSlices.begin(), inlineSlices.end(), [](const auto &left, const auto &right) {
            return std::tie(left.lane, left.firstEntry) < std::tie(right.lane, right.firstEntry);
        });
        inlineSlices.erase(std::unique(inlineSlices.begin(), inlineSlices.end(), [](const auto &left, const auto &right) {
            return left.firstEntry == right.firstEntry;
        }), inlineSlices.end());
        const auto *histo = graph->model()->histo();
        std::vector<InlineExpansion> expansions;
        size_t kept = 0;
        for (size_t first = 0; first < inlineSlices.size();) {
            const int lane = inlineSlices[first].lane;
            size_t end = first;
            while (end < inlineSlices.size() && inlineSlices[end].lane == lane)
                ++end;
            foldInlinePrefixes(first, end);
            bool visible = false;
            for (auto index = first; index < end; ++index) {
                const auto &slice = inlineSlices[index];
                if (slice.inspected || std::any_of(slice.spans.cbegin(), slice.spans.cend(), [&](const auto &span) {
                        return span && span->range.first <= histo->max && histo->min <= span->range.second;
                    }))
                    visible = true;
            }
            if (visible) {
                for (auto index = first; index < end; ++index, ++kept) {
                    const auto &slice = inlineSlices[index];
                    expansions.emplace_back(slice.firstEntry, slice.lastEntry, lane, slice.frameCount());
                    if (index != kept)
                        inlineSlices[kept] = std::move(inlineSlices[index]);
                }
            }
            first = end;
        }
        inlineSlices.resize(kept);
        const bool changed = projectInlineCalls(std::move(expansions), forceProjection);
        for (size_t index = 0; index < inlineSlices.size(); ++index) {
            auto &slice = inlineSlices[index];
            slice.firstLane = displayLane(slice.lane, slice.firstEntry) - slice.frameCount();
            for (int order = 0; order < slice.frameCount(); ++order)
                if (slice.spans[order])
                    inlineTrackLanes[slice.firstLane + order].owners.emplace_back(index, order);
        }
        const auto spanOf = [this](const auto &owner) -> const InlineFrameSpan & {
            return *inlineSlices[owner.first].spans[owner.second];
        };
        for (auto &[lane, track] : inlineTrackLanes) {
            auto &owners = track.owners;
            std::sort(owners.begin(), owners.end(), [&](const auto &left, const auto &right) {
                return std::tie(spanOf(left).range.first, inlineSlices[left.first].firstEntry, left) <
                       std::tie(spanOf(right).range.first, inlineSlices[right.first].firstEntry, right);
            });
            track.disjoint = std::adjacent_find(owners.cbegin(), owners.cend(), [&](const auto &left, const auto &right) {
                return spanOf(left).range.second > spanOf(right).range.first;
            }) == owners.cend();
        }
        return changed;
    }

    static std::pair<int, int> inlineTrackColumns(const QRect &plot, const kshark_trace_histo *histo, const InlineFrameSpan &span)
    {
        const auto [start, end] = span.range;
        if (end < histo->min)
            return {plot.left(), plot.left()};
        if (start > histo->max)
            return {plot.right() + 1, plot.right() + 1};
        const int left = plot.left() + timelineColumn(histo, plot.width(), start);
        const int right = end > histo->max ? plot.right() + 1 :
            plot.left() + timelineColumn(histo, plot.width(), end);
        return {left, std::max(left + 1, right)};
    }

    QRect inlineTrackRect(const QRect &plot, const InlineTrackSlice &slice, int order) const
    {
        const auto *histo = graph->model()->histo();
        const auto &span = slice.spans[order];
        if (!span || histo->bin_size <= 0 || plot.isEmpty())
            return {};
        const auto [left, right] = inlineTrackColumns(plot, histo, *span);
        if (left == right)
            return {};
        return QRect(left, plot.top() + (slice.firstLane + order) * laneHeight + 2,
                     right - left, laneHeight - 4);
    }

    std::optional<InlineTrackHit> inlineFrameAt(const QPoint &point, QRect *area = nullptr, int *sharedPixelCount = nullptr) const
    {
        if (sharedPixelCount)
            *sharedPixelCount = 0;
        if (!enabled || !indexed || loading || inlineTrackLanes.empty() || point.y() < viewportBodyTop())
            return {};
        const auto plot = graph->taskExtensionRect();
        if (point.y() < plot.top())
            return {};
        const int lane = (point.y() - plot.top()) / laneHeight;
        const auto track = inlineTrackLanes.find(lane);
        if (track == inlineTrackLanes.cend())
            return {};
        const auto &hitLane = track->second;
        const auto &owners = hitLane.owners;
        const int laneTop = plot.top() + lane * laneHeight;
        const auto hit = [&](const auto &owner) {
            return InlineTrackHit{owner.first, inlineSlices[owner.first].frameCount() - 1 - owner.second};
        };
        if (point.x() < plot.left()) {
            const QRect label(0, laneTop, plot.left(), laneHeight);
            if (owners.size() != 1 || rowHasRecordedCalls(lane) || !label.contains(point))
                return {};
            if (area)
                *area = label;
            return hit(owners.front());
        }
        const auto *histo = graph->model()->histo();
        if (plot.isEmpty() || histo->bin_size <= 0 || point.x() > plot.right() ||
            point.y() < laneTop + 2 || point.y() >= laneTop + laneHeight - 2)
            return {};
        if (hitLane.disjoint) {
            const auto [first, last] = fg::disjointInlinePixelHits(owners.cbegin(), owners.cend(), point.x(), [&](const auto &owner) {
                return inlineTrackColumns(plot, histo, *inlineSlices[owner.first].spans[owner.second]);
            });
            if (first == last)
                return {};
            if (area)
                *area = inlineTrackRect(plot, inlineSlices[first->first], first->second);
            if (sharedPixelCount)
                *sharedPixelCount = int(last - first);
            return hit(*first);
        }
        std::optional<InlineTrackHit> firstInPixel;
        int framesInPixel = 0;
        for (auto owner = owners.crbegin(); owner != owners.crend(); ++owner) {
            const auto rect = inlineTrackRect(plot, inlineSlices[owner->first], owner->second);
            if (firstInPixel && !rect.isEmpty() && rect.left() < point.x())
                break;
            if (!rect.contains(point))
                continue;
            if (area)
                *area = rect;
            if (rect.width() > 1)
                return hit(*owner);
            firstInPixel = hit(*owner);
            ++framesInPixel;
        }
        if (sharedPixelCount)
            *sharedPixelCount = framesInPixel;
        return firstInPixel;
    }

    void openInlineTrackSource(ssize_t row, int index, const QJsonValue &frame)
    {
        if (row != details->inlineFrames().first)
            details->inspect(calls, row, false, false, {}, true);
        details->inspectInlineFrame(row, index, frame);
    }

    bool openInlineTracedCalls(InlineTrackHit hit, const QPoint &anchor)
    {
        const auto &slice = inlineSlices[hit.slice];
        const auto &span = slice.spanForFrame(hit.frame);
        const auto &recorded = lanes[slice.lane - 1].second.slices;
        const auto first = std::lower_bound(recorded.cbegin(), recorded.cend(), slice.firstEntry,
            [](const Slice &call, ssize_t row) { return call.entry < row; });
        if (span.calls <= 0 || recorded.cend() - first < span.calls || first->entry != slice.firstEntry ||
            first->startTime != span.range.first || first[span.calls - 1].endTime != span.range.second)
            return false;
        openGroupList(span.calls, false, anchor, interactionRevision, {},
            [this, first](size_t offset, GroupListModel::Detail detail) {
                const auto &call = first[offset];
                return GroupEntry{call.entry, call.startTime, call.endTime, window->traceDataStore()->rows()[call.entry]->cpu,
                                  detail == GroupListModel::Detail::Full ? symbolFor(call).name : QString(), std::nullopt};
            }, QStringLiteral("Traced calls inside (%1)").arg(span.calls));
        return true;
    }

    QString inlineFrameTooltip(InlineTrackHit hit, int sharedPixelCount) const
    {
        const auto location = [](const QJsonObject &frame) {
            const auto text = frame.value("location").toString();
            const auto prefix = QLatin1String("(inlined by) ");
            return (text.startsWith(prefix) ? text.mid(prefix.size()) : text).toHtmlEscaped();
        };
        const auto &slice = inlineSlices[hit.slice];
        const auto frame = slice.chain.at(hit.frame).toObject();
        const auto &span = slice.spanForFrame(hit.frame);
        const auto [start, end] = span.range;
        const auto extent = end - start;
        const auto gap = std::max<int64_t>(0, extent - span.tracedTime);
        auto tip = QStringLiteral("<qt>");
        if (sharedPixelCount > 1)
            tip += QStringLiteral("<small>%1 inline frames share this pixel. Showing the first; zoom in to separate them.</small><br>")
                .arg(sharedPixelCount);
        tip += QStringLiteral("<b>%1</b> (inlined)<br>Traced extent: %2")
            .arg(fg::compactFunctionName(frame.value("function").toString()).toHtmlEscaped(), traceDuration(extent));
        tip += QStringLiteral("<br>Traced start / end: %1 → %2").arg(traceTimestamp(start), traceTimestamp(end));
        if (hit.frame + 1 < slice.chain.size())
            tip += QStringLiteral("<br>Inlined into: %1").arg(location(slice.chain.at(hit.frame + 1).toObject()));
        tip += QStringLiteral("<br>Source: %1").arg(location(frame));
        tip += QStringLiteral("<br>Traced calls: %1 (%2 recorded)<br>Between traced calls: %3")
            .arg(span.calls).arg(traceDuration(span.tracedTime), traceDuration(gap));
        if (gap > 0)
            tip += QStringLiteral(" (inlined or untraced work)");
        tip += QStringLiteral("<br><small>Start and end come from the calls inside; the inline frame has no measured duration.</small></qt>");
        return tip;
    }

    struct InlinePaintStyle {
        struct Theme { QColor fill, dense, hover, edge, tag; };
        Theme light, dark;
        QString tag;
        int padding = 0, tagInset = 0, tagSize = 0;
        QVector<qreal> dash;

        const Theme &forPalette(const QPalette &palette) const
        {
            return qGray(palette.color(QPalette::Base).rgb()) < 128 ? dark : light;
        }
    };

    static const InlinePaintStyle &inlinePaintStyle()
    {
        static const auto style = [] {
            QFile file(QStringLiteral(":/funcgraph/timeline/inline-style.json"));
            if (!file.open(QIODevice::ReadOnly))
                qFatal("FuncGraph inline style resource is missing");
            const auto definition = QJsonDocument::fromJson(file.readAll()).object();
            const auto theme = [](const QJsonObject &entry) {
                const auto rgba = [&](const char *key) {
                    const auto components = entry.value(QLatin1String(key)).toArray();
                    return QColor(components.at(0).toInt(), components.at(1).toInt(), components.at(2).toInt(),
                                  qRound(255 * components.at(3).toDouble()));
                };
                return InlinePaintStyle::Theme{rgba("fill"), rgba("dense"), rgba("hover"), rgba("edge"),
                                               QColor(entry.value("tagColor").toString())};
            };
            return InlinePaintStyle{theme(definition.value("light").toObject()), theme(definition.value("dark").toObject()),
                definition.value("tag").toString(), definition.value("padding").toInt(), definition.value("tagInset").toInt(),
                definition.value("tagSize").toInt(), {definition.value("dash").toArray().at(0).toDouble(3),
                                                      definition.value("dash").toArray().at(1).toDouble(3)}};
        }();
        return style;
    }

    void updateInlineHighlight(std::optional<QPoint> point)
    {
        int sharedPixelCount = 0;
        auto hit = point ? inlineFrameAt(*point, nullptr, &sharedPixelCount) : std::nullopt;
        if (sharedPixelCount > 1)
            hit.reset();
        if (hoveredInlineFrame == hit)
            return;
        if (hit) {
            const auto &slice = inlineSlices[hit->slice];
            const auto box = inlineTrackRect(graph->taskExtensionRect(), slice, slice.frameCount() - 1 - hit->frame);
            if (!box.isEmpty()) {
                hoveredInlineFrame = hit;
                const auto origin = timelineViewport ? graph->mapTo(timelineViewport, box.topLeft()) : box.topLeft();
                inlineHighlight->setGeometry(QRect(origin, box.size()));
                inlineHighlight->raise();
                if (hoverLine->isVisible())
                    hoverLine->raise();
                inlineHighlight->show();
                inlineHighlight->update();
                return;
            }
        }
        hoveredInlineFrame.reset();
        inlineHighlight->hide();
    }

    static void paintThinInlineSelection(QPainter &painter, const QRect &box, const QColor &ink)
    {
        const int edgeHeight = std::min(2, box.height());
        painter.fillRect(QRect(box.left(), box.top(), box.width(), edgeHeight), ink);
        painter.fillRect(QRect(box.left(), box.bottom() - edgeHeight + 1, box.width(), edgeHeight), ink);
    }

    void paintInlineSlice(QPainter &painter, QRect box, const QString &name, const InlineFrameSpan &span,
                          bool hovered, bool selected) const
    {
        const auto &palette = graph->palette();
        const auto &style = inlinePaintStyle();
        const auto &theme = style.forPalette(palette);
        const int dashLength = std::max(1, qRound(style.dash[0]));
        const int dashPeriod = dashLength + std::max(1, qRound(style.dash[1]));
        const auto *histo = graph->model()->histo();
        const int width = box.width();
        if (width > 3 && span.range.second <= histo->max)
            box.setWidth(width - 1);
        if (hovered)
            painter.fillRect(box, palette.color(QPalette::AlternateBase));
        painter.fillRect(box, hovered ? theme.hover : theme.fill);
        if (width > 3 && box.height() > 4) {
            QPen outline(theme.edge, 1);
            outline.setDashPattern(style.dash);
            outline.setCapStyle(Qt::FlatCap);
            painter.save();
            painter.setClipRect(box, Qt::IntersectClip);
            painter.setPen(outline);
            const int left = span.range.first < histo->min ? -dashPeriod : 0;
            const int right = span.range.second > histo->max ? dashPeriod : 0;
            painter.drawRect(QRectF(box).adjusted(left + .5, .5, right - .5, -.5));
            painter.restore();
        }
        if (selected) {
            painter.save();
            painter.setClipRect(box, Qt::IntersectClip);
            const auto ink = palette.color(QPalette::Text);
            if (box.width() <= 3) {
                paintThinInlineSelection(painter, box, ink);
            } else {
                const int left = span.range.first < histo->min ? -2 : 0;
                const int right = span.range.second > histo->max ? 2 : 0;
                painter.setPen(QPen(ink, 2));
                painter.drawRect(QRectF(box).adjusted(left + 1, 1, right - 1, -1));
            }
            painter.restore();
        }
        if (width <= 26)
            return;

        const auto nameFont = painter.font();
        const auto metrics = painter.fontMetrics();
        const int charWidth = metrics.horizontalAdvance(QLatin1Char('M'));
        const int padding = style.padding;
        const int contentWidth = box.width() - 2 * padding;
        const int inset = contentWidth >= style.tagInset + 6 * charWidth ? style.tagInset : 0;
        if (inset) {
            auto tagFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            tagFont.setPixelSize(style.tagSize);
            tagFont.setWeight(QFont::Medium);
            painter.setFont(tagFont);
            painter.setPen(theme.tag);
            painter.drawText(QRect(box.left() + padding, box.top(), inset, box.height()), Qt::AlignVCenter, style.tag);
            painter.setFont(nameFont);
        }
        if (contentWidth - inset >= 3 * charWidth || (!inset && contentWidth >= metrics.horizontalAdvance(name))) {
            auto ink = palette.color(QPalette::Text);
            ink.setAlphaF(.72);
            painter.setPen(ink);
            painter.drawText(box.adjusted(padding + inset, 0, -padding, 0), Qt::AlignVCenter,
                             metrics.elidedText(name, Qt::ElideRight, contentWidth - inset));
        }
    }

    void paintInlineHighlight() const
    {
        if (!hoveredInlineFrame)
            return;
        const auto *histo = graph->model()->histo();
        const auto box = inlineHighlight->rect();
        QRegion region(box);
        const auto *data = window->traceDataStore();
        auto *markers = window->traceMarkers();
        const int originX = graph->mapFromGlobal(inlineHighlight->mapToGlobal(QPoint())).x();
        const auto exposeMarker = [&](ssize_t row) {
            if (row < 0 || row >= data->size())
                return;
            const auto time = data->rows()[row]->ts;
            if (time < histo->min || time > histo->max)
                return;
            const int column = graph->timePlotLeft() + ksmodel_time_to_bin(histo, time) - originX;
            region -= QRect(column - 1, 0, 3, box.height());
        };
        exposeMarker(markers->markerAPos());
        exposeMarker(markers->markerBPos());
        QPainter painter(inlineHighlight);
        painter.setFont(graph->font());
        painter.setClipRegion(region);
        const auto [index, frameIndex] = *hoveredInlineFrame;
        const auto &slice = inlineSlices[index];
        const auto frame = slice.chain.at(frameIndex).toObject();
        paintInlineSlice(painter, box, fg::compactFunctionName(frame.value("function").toString()), slice.spanForFrame(frameIndex), true,
                         frameIndex == details->selectedInlineFrame(slice.row));
    }

    bool rowHasRecordedCalls(int lane) const
    {
        const auto *callsInLane = displayedCalls(lane);
        return callsInLane && !callsInLane->slices.empty();
    }

    void paintInlineTracks(QPainter *painter, const QRect &plot) const
    {
        if (!enabled || !indexed || loading || inlineTrackLanes.empty() || plot.isEmpty())
            return;
        const auto &palette = graph->palette();
        const auto ink = palette.color(QPalette::Text);
        const auto metrics = painter->fontMetrics();
        const auto &style = inlinePaintStyle();
        const auto &theme = style.forPalette(palette);
        const auto *histo = graph->model()->histo();
        const auto [selectedRow, selectedChain] = details->inlineFrames();
        const int selectedFrame = details->selectedInlineFrame(selectedRow);
        const auto *sourceOwner = selectedFrame < 0 ? nullptr : inlineReturnSiteOwner(selectedRow, selectedChain);
        const auto selectedEntry = sourceOwner ? sourceOwner->entry : selectedRow;
        const auto selectedSlice = selectedFrame < 0 ? inlineSlices.cend() :
            std::find_if(inlineSlices.cbegin(), inlineSlices.cend(), [selectedEntry](const auto &slice) { return slice.row == selectedEntry; });
        const size_t selectedOwner = selectedSlice - inlineSlices.cbegin();
        const auto visible = visibleTrackBand(plot, displayedLaneCount()).translated(0, plot.top());
        if (visible.isEmpty())
            return;
        const int firstLane = std::max(0, (visible.top() - plot.top()) / laneHeight);
        const int labelWidth = std::max(0, plot.left() - 14);
        painter->save();
        for (auto track = inlineTrackLanes.lower_bound(firstLane); track != inlineTrackLanes.cend(); ++track) {
            const auto &[lane, hitLane] = *track;
            const QRect row(0, plot.top() + lane * laneHeight, plot.right() + 1, laneHeight);
            if (row.top() > visible.bottom())
                break;
            const bool inlineOnly = !rowHasRecordedCalls(lane);
            const bool single = hitLane.owners.size() == 1;
            if (inlineOnly)
                painter->fillRect(row, palette.color(QPalette::AlternateBase));
            auto label = single ? QStringLiteral("Inline %1").arg(hitLane.owners.front().second + 1) : QStringLiteral("Inline");
            QRect pendingThin;
            bool aggregate = false, thinSelected = false;
            const auto flushThin = [&] {
                if (pendingThin.isEmpty())
                    return;
                painter->fillRect(pendingThin, aggregate ? theme.dense : theme.fill);
                if (thinSelected)
                    paintThinInlineSelection(*painter, pendingThin, ink);
                pendingThin = {};
                aggregate = thinSelected = false;
            };
            const auto columns = [&](const auto &owner) {
                return inlineTrackColumns(plot, histo, *inlineSlices[owner.first].spans[owner.second]);
            };
            auto first = hitLane.owners.cbegin(), last = hitLane.owners.cend();
            if (!single && hitLane.disjoint && histo->bin_size > 0)
                std::tie(first, last) = fg::disjointInlineVisibleFrames(first, last, plot.left(), plot.right() + 1, columns);
            while (first != last) {
                const auto [index, order] = *first++;
                const auto &slice = inlineSlices[index];
                const int frameIndex = slice.frameCount() - 1 - order;
                const auto box = inlineTrackRect(plot, slice, order);
                if (box.isEmpty() && !single)
                    continue;
                const auto name = single || box.width() > 26 ?
                    fg::compactFunctionName(slice.chain.at(frameIndex).toObject().value("function").toString()) : QString{};
                if (single && box.width() - 2 * style.padding < metrics.horizontalAdvance(name))
                    label = QStringLiteral("↳ %1").arg(name);
                if (box.isEmpty())
                    continue;
                const bool selected = index == selectedOwner && frameIndex == selectedFrame;
                if (box.width() == 1) {
                    if (box == pendingThin) {
                        aggregate = true;
                    } else {
                        flushThin();
                        pendingThin = box;
                    }
                    thinSelected |= selected;
                    if (hitLane.disjoint) {
                        const auto after = fg::endOfInlineThinPixel(first, last, box.left(), columns);
                        if (after != first) {
                            aggregate = true;
                            if (selectedSlice != inlineSlices.cend()) {
                                const int selectedOrder = selectedSlice->frameCount() - 1 - selectedFrame;
                                if (selectedOrder >= 0 && selectedSlice->firstLane + selectedOrder == lane && selectedSlice->spans[selectedOrder] &&
                                    columns(std::make_pair(selectedOwner, selectedOrder)) == std::make_pair(box.left(), box.left() + 1))
                                    thinSelected = true;
                            }
                            first = after;
                        }
                    }
                    continue;
                }
                flushThin();
                paintInlineSlice(*painter, box, name, *slice.spans[order], false, selected);
            }
            flushThin();
            if (inlineOnly) {
                painter->setPen(ink);
                painter->drawText(QRect(8, row.top(), labelWidth, laneHeight), Qt::AlignVCenter,
                                  metrics.elidedText(label, Qt::ElideRight, labelWidth));
            }
        }
        painter->restore();
    }
#endif

    void applyCpuFilter()
    {
#ifdef KS_HAS_TRACE_DETAILS
        queueInlineDiscovery();
        if (showInlineFrames->isChecked() && refreshInlineTrackLayout())
            return;
        updateInspectionFilterHint();
#endif
        invalidateHits();
        graph->update();
    }

    void setViewFilters(int cpuIndex, int depthIndex)
    {
        const bool changeCpu = cpuIndex >= 0 && cpuIndex != cpu->currentIndex();
        const bool changeDepth = depthIndex >= 0 && depthIndex != depth->currentIndex();
        if (!changeCpu && !changeDepth)
            return;
        {
            const QSignalBlocker blockCpu(cpu), blockDepth(depth);
            if (changeCpu)
                cpu->setCurrentIndex(cpuIndex);
            if (changeDepth)
                depth->setCurrentIndex(depthIndex);
        }
        restartSearch();
        if (changeDepth)
            applyLayout();
        else
            applyCpuFilter();
    }

    void applyLayout(const std::function<void()> &positionScroll = {})
    {
        const bool showTracks = tracksAvailable();
#ifdef KS_HAS_TRACE_DETAILS
        prepareInlineTracks(showTracks, true);
        queueInlineDiscovery();
#endif
        layoutTracks(showTracks, positionScroll);
    }

    void layoutTracks(bool showTracks, const std::function<void()> &positionScroll = {})
    {
        invalidateHits();
        const int laneCount = displayedLaneCount();
#ifdef KS_HAS_TRACE_DETAILS
        jumpInlineTracks->setEnabled(!inlineSlices.empty());
#endif
        const int height = showTracks ? laneCount * laneHeight + 3 : 0;
        graph->setTaskExtension(stream, pid, height);
        auto *host = window->graphPtr();
#ifdef KS_HAS_STABLE_TASK_TIMELINE_SURFACE
        host->setTaskTimelineSurface(enabled);
#endif
#ifdef KS_HAS_TASK_TIMELINE_POSITIONED_LAYOUT
        host->updateGeomAndPosition(positionScroll);
#else
        host->updateGeom();
        if (positionScroll)
            positionScroll();
#endif
        graph->QWidget::update();
#ifdef KS_HAS_TRACE_DETAILS
        updateInspectionFilterHint();
#endif
    }

    const Call *callContainingRow(ssize_t row) const
    {
        const auto *data = window->traceDataStore();
        if (row < 0 || row >= data->size())
            return nullptr;
        const auto *event = data->rows()[row];
        const auto source = calls.streams.constFind(stream);
        const bool foldedText = source != calls.streams.cend() && source->text && event->stream_id == stream &&
            event->pid == pid && event->ts < INT64_MAX;
        for (auto lane = lanes.rbegin(); lane != lanes.rend(); ++lane) {
            const auto &depthLane = lane->second;
            const auto &slices = depthLane.slices;
            const auto slice = std::upper_bound(slices.cbegin(), slices.cend(), row,
                [](ssize_t target, const Slice &candidate) { return target < candidate.end; });
            if (slice != slices.cend() && slice->entry < row)
                return callAt(calls, slice->entry);
            if (!foldedText)
                continue;
            const auto subset = depthLane.byCpu.constFind(event->cpu);
            if (subset == depthLane.byCpu.cend())
                continue;
            const auto sliceOf = [&](size_t index) -> const Slice & { return slices[index]; };
            const auto begin = subset->positions.cbegin();
            const auto after = std::lower_bound(begin, subset->positions.cend(), row,
                [&](size_t index, ssize_t target) { return sliceOf(index).entry < target; });
            ssize_t latest = -1;
            for (auto candidate = subset->ends.firstAtOrAfter(begin, begin, after, event->ts + 1, sliceOf);
                 candidate != after;
                 candidate = subset->ends.firstAtOrAfter(begin, candidate + 1, after, event->ts + 1, sliceOf)) {
                const auto &folded = sliceOf(*candidate);
                if (folded.entry == folded.end)
                    latest = folded.entry;
            }
            if (latest >= 0)
                return callAt(calls, latest);
        }
        return nullptr;
    }

    int viewportTop() const
    {
        return timelineViewport ? graph->mapFrom(timelineViewport, QPoint()).y() : 0;
    }

    int viewportBodyTop() const
    {
#ifdef KS_HAS_PINNED_TRACE_TRACK
        return viewportTop() + graph->pinnedTrackBandHeight();
#else
        return viewportTop();
#endif
    }

    QRect visibleTrackBand(const QRect &plot, int laneCount) const
    {
        if (plot.isEmpty())
            return {};
        const QRect band(0, 0, plot.right() + 1, laneCount * laneHeight);
        if (!timelineViewport)
            return band;
        const int top = viewportBodyTop();
        const int bottom = viewportTop() + timelineViewport->height();
        return band.intersected(QRect(0, top - plot.top(), band.width(), std::max(0, bottom - top)));
    }

    RasterSelection rasterSelection(int64_t low, int64_t high) const
    {
        const auto *data = window->traceDataStore();
        if (selected < 0 || selected >= data->size())
            return {};
        auto **rows = data->rows();
        const auto *entry = rows[selected];
        if (entry->stream_id != stream || entry->event_id < 0)
            return {};
        const int cpuFilter = cpu->currentData().toInt();
        const auto visibleInterval = [rows, low, high, cpuFilter](ssize_t start, ssize_t end) {
            return end >= 0 && rows[start]->ts <= high && rows[end]->ts >= low &&
                (cpuFilter < 0 || rows[start]->cpu == cpuFilter);
        };
        if (entry->pid == pid) {
            const auto callRow = callSelectionRow();
            const auto events = calls.streams.constFind(stream);
            const auto endpoint = events == calls.streams.cend() ? FunctionEndpoint::None : events->functionEndpoint(entry->event_id);
            const Call *call = nullptr;
            if (callRow != selected || endpoint == FunctionEndpoint::Entry)
                call = callAt(calls, callRow);
            else if (endpoint == FunctionEndpoint::Return)
                call = callReturningAt(calls, callRow);
            if (call) {
                const int lane = callLane(*call);
                return lane > 0 && lane <= levels() && visibleInterval(call->entry, call->exit)
                    ? RasterSelection{displayLane(lane, call->entry), call->entry} : RasterSelection{};
            }
        }
        const auto wait = std::lower_bound(waits.spans.cbegin(), waits.spans.cend(), selected,
            [](const Wait &span, ssize_t row) { return span.in < row; });
        return wait != waits.spans.cend() && wait->containsEvent(selected) && visibleInterval(wait->out, wait->in)
            ? RasterSelection{0, selected} : RasterSelection{};
    }

    ssize_t callSelectionRow() const
    {
        return picked && lastInspection && !lastInspection->wait && lastInspection->eventRow == selected
            ? lastInspection->intervalRow : selected;
    }

    const HitLane *paintedHitLane(int lane) const
    {
        if (hitLanes.empty())
            return nullptr;
        const auto &entry = hitLanes[size_t(lane) % hitLanes.size()];
        return entry.index == lane ? &entry : nullptr;
    }

    void fitHitLanes(size_t count)
    {
        if (count <= hitLanes.size())
            return;
        hitLanes.resize(count);
        for (auto &entry : hitLanes)
            entry.reset();
    }

    void paint(QPainter *painter, const QRect &plot)
    {
        const auto *histo = graph->model()->histo();
        if (!indexed || loading || histo->bin_size <= 0 || plot.isEmpty()) {
            clearPaintedHits();
            return;
        }
        const int laneCount = displayedLaneCount();
        const auto localPlot = plot.translated(0, -plot.top());
        auto selection = rasterSelection(histo->min, histo->max);
        const auto paintDirect = [&](int firstLane, int endLane) {
            painter->save();
            painter->translate(0, plot.top());
            paintSlices(painter, localPlot, firstLane, endLane, selection);
            painter->restore();
        };
        const auto engine = painter->paintEngine()->type();
        if (engine != QPaintEngine::OpenGL2) {
            clearPaintedHits();
            paintedTrackBand = QRect(0, 0, plot.right() + 1, laneCount * laneHeight);
            fitHitLanes(laneCount);
            paintDirect(0, laneCount);
            return;
        }

        const auto visible = visibleTrackBand(plot, laneCount);
        if (visible.isEmpty()) {
            clearPaintedHits();
            return;
        }
        const auto ratio = painter->device()->devicePixelRatioF();
        const RasterKey key{localPlot, histo->min, histo->max, histo->bin_size, color->currentIndex(),
                            rescheduleMarkers->isChecked(), ratio, painter->font(), painter->renderHints()};
        if (!rasterKey || !(*rasterKey == key)) {
            clearPaintedHits();
            rasterKey = key;
        }
        if (!paintedTrackBand.contains(visible)) {
            const int firstLane = std::max(0, visible.top() / laneHeight - 1);
            const int endLane = std::min(laneCount, visible.bottom() / laneHeight + 2);
            paintedTrackBand = QRect(0, firstLane * laneHeight, visible.width(), (endLane - firstLane) * laneHeight);
        }

        const auto deviceTop = plot.top() * ratio;
        const auto phase = deviceTop - std::floor(deviceTop);
        const auto drawRaster = [&](const RasterFrame &frame, [[maybe_unused]] qint64 previousKey = 0,
                                    [[maybe_unused]] int firstRow = 0, [[maybe_unused]] int endRow = 0) {
            const qreal top = (frame.pixelTop - frame.phase) / ratio;
            const QPointF origin(0, plot.top() + top);
#if defined(KS_HAS_NATIVE_TASK_RASTER_UPDATE)
            if (graph->drawTaskRaster(painter, origin, frame.image, previousKey, firstRow, endRow))
                return;
#elif defined(KS_HAS_NATIVE_TASK_RASTER)
            if (graph->drawTaskRaster(painter, origin, frame.image))
                return;
#endif
            painter->save();
            painter->scale(1 / ratio, 1 / ratio);
            const QRect target(0, qFloor(deviceTop) + frame.pixelTop, frame.image.width(), frame.image.height());
            painter->drawImage(target, frame.image, frame.image.rect());
            painter->restore();
        };
        const int bandTop = paintedTrackBand.top();
        const int bandEnd = bandTop + paintedTrackBand.height();
        const int firstLane = bandTop / laneHeight;
        const int endLane = bandEnd / laneHeight;
        if (selection.lane < firstLane || selection.lane >= endLane)
            selection = {};
        const int visibleLaneCapacity = timelineViewport ? (timelineViewport->height() + laneHeight - 1) / laneHeight + 3 : laneCount;
        fitHitLanes(std::min(laneCount, std::max(visibleLaneCapacity, endLane - firstLane)));
        const auto validHits = [&](int lane) {
            const auto *hits = paintedHitLane(lane);
            return hits && hits->selectedRow == selection.rowAt(lane);
        };
        const auto haveHits = [&] {
            for (int lane = firstLane; lane < endLane; ++lane)
                if (!validHits(lane))
                    return false;
            return true;
        };
        const auto matching = std::find_if(rasterFrames.begin(), rasterFrames.end(),
            [phase](const RasterFrame &frame) { return frame.phase == phase; });
        if (matching != rasterFrames.end() && matching->band == paintedTrackBand) {
            if (matching->selection == selection && haveHits()) {
                drawRaster(*matching);
                return;
            }
            auto &frame = *matching;
            auto &image = frame.image;
            const auto previousKey = image.cacheKey();
            int dirtyTop = image.height(), dirtyEnd = 0;
            QVector<QPair<int, int>> redraw;
            for (int lane = firstLane; lane < endLane; ++lane) {
                if (validHits(lane) && frame.selection.rowAt(lane) == selection.rowAt(lane))
                    continue;
                const int firstRow = qRound(lane * laneHeight * ratio + phase) - frame.pixelTop;
                const int endRow = qRound((lane + 1) * laneHeight * ratio + phase) - frame.pixelTop;
                std::memset(image.scanLine(firstRow), 0, size_t(image.bytesPerLine()) * (endRow - firstRow));
                dirtyTop = std::min(dirtyTop, firstRow);
                dirtyEnd = std::max(dirtyEnd, endRow);
                if (!redraw.isEmpty() && redraw.back().second == lane)
                    ++redraw.back().second;
                else
                    redraw.append(qMakePair(lane, lane + 1));
            }
            if (!redraw.isEmpty()) {
                QPainter raster(&image);
                raster.setFont(key.font);
                raster.setRenderHints(key.hints);
                raster.translate(0, -(frame.pixelTop - phase) / ratio);
                for (const auto &range : std::as_const(redraw))
                    paintSlices(&raster, localPlot, range.first, range.second, selection);
            }
            frame.selection = selection;
            drawRaster(frame, previousKey, dirtyTop, dirtyEnd);
            return;
        }

        const auto width = paintedTrackBand.width() * ratio;
        const auto pixelTop = qFloor(bandTop * ratio + phase);
        const auto height = qCeil(bandEnd * ratio + phase) - pixelTop;
        if (width <= 0 || height <= 0 || width > maxRasterPixels || height > maxRasterPixels ||
            qint64(qCeil(width)) * height > maxRasterPixels) {
            paintDirect(firstLane, endLane);
            return;
        }
        const auto pixels = qint64(qCeil(width)) * height;
        std::optional<RasterFrame> previous;
        QRect overlap;
        if (matching != rasterFrames.end()) {
            overlap = matching->band.intersected(paintedTrackBand);
            if (!overlap.isEmpty())
                previous.emplace(std::move(*matching));
            const auto &old = previous ? previous->image : matching->image;
            rasterPixels -= qint64(old.width()) * old.height();
            rasterFrames.erase(matching);
        }
        while (rasterFrames.size() >= maxRasterPhases || rasterPixels + pixels > maxRasterPixels) {
            const auto &oldest = rasterFrames.front().image;
            rasterPixels -= qint64(oldest.width()) * oldest.height();
            rasterFrames.removeFirst();
        }
        QImage layer(qCeil(width), height, QImage::Format_ARGB32_Premultiplied);
        if (layer.isNull()) {
            paintDirect(firstLane, endLane);
            return;
        }
        layer.setDevicePixelRatio(ratio);
        layer.fill(Qt::transparent);
        const int overlapFirst = overlap.top() / laneHeight;
        const int overlapEnd = (overlap.bottom() + 1) / laneHeight;
        const auto canReuse = [&](int lane) {
            return previous && lane >= overlapFirst && lane < overlapEnd && validHits(lane) &&
                previous->selection.rowAt(lane) == selection.rowAt(lane);
        };
        QVector<QPair<int, int>> redraw;
        for (int first = firstLane; first < endLane;) {
            const bool reuse = canReuse(first);
            int end = first + 1;
            while (end < endLane && canReuse(end) == reuse)
                ++end;
            if (reuse) {
                const int copyTop = qRound(first * laneHeight * ratio + phase);
                const int copyEnd = qRound(end * laneHeight * ratio + phase);
                std::memcpy(layer.scanLine(copyTop - pixelTop), previous->image.constScanLine(copyTop - previous->pixelTop),
                            size_t(layer.bytesPerLine()) * (copyEnd - copyTop));
            } else {
                redraw.append(qMakePair(first, end));
            }
            first = end;
        }
        QPainter raster(&layer);
        raster.setFont(key.font);
        raster.setRenderHints(key.hints);
        const auto top = (pixelTop - phase) / ratio;
        raster.translate(0, -top);
        for (const auto &range : std::as_const(redraw))
            paintSlices(&raster, localPlot, range.first, range.second, selection);
        raster.end();
        rasterPixels += pixels;
        rasterFrames.push_back({std::move(layer), paintedTrackBand, pixelTop, phase, selection});
        drawRaster(rasterFrames.back());
    }

    void paintSlices(QPainter *painter, const QRect &plot, int firstLane, int endLane, RasterSelection rasterPick)
    {
        const auto *histo = graph->model()->histo();
        auto **rows = window->traceDataStore()->rows();
        const QColor groupFill(0x73, 0x73, 0x73);
        const QColor sliceText(0x24, 0x32, 0x46);
        const QColor rescheduleInk(0x9a, 0x4b, 0x00);
        const auto colorMode = ColorMode(color->currentData().toInt());
        const auto source = calls.streams.constFind(stream);
        const bool text = source != calls.streams.cend() && source->text;
        struct CallFill {
            uint64_t key = std::numeric_limits<uint64_t>::max();
            QColor color;
            QRgb rgb = 0;
        };
        const CallFill groupColor{0, groupFill, groupFill.rgb()};
        std::array<CallFill, 64> fills;
        const auto callFill = [&](const Slice &slice) -> const CallFill & {
            const int cpuId = colorMode == ByCpu ? rows[slice.entry]->cpu : 0;
            const auto hash = colorMode == ByCpu ? 0 : symbolFor(slice).hash;
            const uint64_t key = colorMode == ByCpu ? uint32_t(cpuId) : colorMode == ByName ? hash :
                (uint64_t(hash) << 3) | uint64_t(slice.context);
            auto &fill = fills[(key ^ (key >> 6)) % fills.size()];
            if (fill.key != key) {
                const auto mode = text && colorMode == ByContext && slice.context == UnknownContext ? ByName : colorMode;
                const auto shade = sliceColor(hash, slice.context, cpuId, mode);
                fill = {key, shade, shade.rgb()};
            }
            return fill;
        };
        const bool showReschedule = rescheduleMarkers->isChecked();
        const auto metrics = painter->fontMetrics();
        constexpr int labelLeftPadding = 4, labelRightPadding = 3;
        constexpr int labelInset = labelLeftPadding + labelRightPadding;
        const int minElidedWidth = metrics.horizontalAdvance(QStringLiteral("nn…"));
        auto xOf = [&](int64_t time) {
            return plot.left() + timelineColumn(histo, plot.width(), time);
        };
        auto label = [&](int lane, const QString &name) {
            const int top = plot.top() + lane * laneHeight;
            painter->fillRect(QRect(0, top, plot.right() + 1, laneHeight), lane % 2 ? QColor("#edf2f7") : QColor("#f6f8fb"));
            painter->setPen(QColor("#36465a"));
            painter->drawText(QRect(8, top, std::max(0, plot.left() - 14), laneHeight), Qt::AlignVCenter,
                metrics.elidedText(name, Qt::ElideRight, std::max(0, plot.left() - 14)));
        };
        const auto paintSliceName = [&](const QRect &rect, const QString &text, const QColor &ink) {
            const int available = rect.width() - labelInset;
            if (available <= 0 || text.isEmpty() ||
                (available < minElidedWidth && metrics.horizontalAdvance(text) > available))
                return;
            const auto fitted = metrics.elidedText(text, Qt::ElideRight, available);
            if (!fitted.isEmpty() && fitted != QStringLiteral("…")) {
                painter->setPen(ink);
                painter->drawText(rect.adjusted(labelLeftPadding, 0, -labelRightPadding, 0), Qt::AlignVCenter, fitted);
            }
        };
        QImage callStrip;
        const auto transform = painter->deviceTransform();
        const auto scale = painter->device()->devicePixelRatioF();
        const bool scaled = scale != 1;
        const auto pixelX = [&](int left) { return qreal(left) * scale + transform.dx(); };
        const auto pixelY = [&](int top) { return qreal(top) * scale + transform.dy(); };
        const int stripLeft = scaled ? qRound(pixelX(plot.left())) : plot.left();
        const int stripWidth = scaled ? qRound(pixelX(plot.right() + 1)) - stripLeft : plot.width();
        if (painter->paintEngine()->type() == QPaintEngine::Raster && painter->opacity() == 1 &&
            painter->compositionMode() == QPainter::CompositionMode_SourceOver &&
            !(painter->renderHints() & ~(QPainter::TextAntialiasing | QPainter::LosslessImageRendering)) &&
            !painter->viewTransformEnabled() && transform.type() <= QTransform::TxScale &&
            transform.m11() == scale && transform.m22() == scale && scale >= 1 &&
            (scaled || (transform.dx() == qRound(transform.dx()) && transform.dy() == qRound(transform.dy()))) &&
            stripWidth > 0 && stripWidth <= maxRasterPixels)
            callStrip = QImage(stripWidth, 1, QImage::Format_ARGB32_Premultiplied);
        auto *stripPixels = callStrip.isNull() ? nullptr : reinterpret_cast<QRgb *>(callStrip.bits());
        int stripTop = 0;
        int stripFirst = stripWidth, stripEnd = 0;
        const auto flushStrip = [&] {
            if (stripFirst >= stripEnd)
                return;
            const int width = stripEnd - stripFirst;
            const QRect source(stripFirst, 0, width, 1);
            if (scaled) {
                const auto top = pixelY(stripTop);
                const auto pixelTop = qRound(top);
                painter->save();
                painter->setWorldTransform(QTransform::fromScale(1 / scale, 1 / scale));
                painter->drawImage(QRect(stripLeft + stripFirst, pixelTop, width,
                    qRound(top + (laneHeight - 4) * scale) - pixelTop), callStrip, source);
                painter->restore();
            } else {
                painter->drawImage(QRect(stripLeft + stripFirst, stripTop, width, laneHeight - 4), callStrip, source);
            }
            std::fill(stripPixels + stripFirst, stripPixels + stripEnd, QRgb(0));
            stripFirst = stripWidth;
            stripEnd = 0;
        };
        if (stripPixels)
            std::fill_n(stripPixels, stripWidth, QRgb(0));
        const auto fillCall = [&](const QRect &rect, const CallFill &ink) {
            if (rect.isEmpty())
                return;
            if (!stripPixels || rect.top() != stripTop || rect.height() != laneHeight - 4) {
                flushStrip();
                painter->fillRect(rect, ink.color);
                return;
            }
            const auto left = scaled ? pixelX(rect.left()) : qreal(rect.left());
            const int first = qRound(left) - stripLeft;
            const int end = qRound(left + rect.width() * scale) - stripLeft;
            if (first < 0 || end > stripWidth) {
                flushStrip();
                painter->fillRect(rect, ink.color);
                return;
            }
            std::fill(stripPixels + first, stripPixels + end, ink.rgb);
            stripFirst = std::min(stripFirst, first);
            stripEnd = std::max(stripEnd, end);
        };
        const auto sliceBounds = [&](int lane, int left, int right) {
            return QRect(left, plot.top() + lane * laneHeight + 2, std::max(1, right - left), laneHeight - 4).intersected(plot);
        };
        const auto box = [&](const QRect &clipped, const QColor &fill, bool isSelected) {
            flushStrip();
            painter->fillRect(clipped, fill);
            if (isSelected) {
                const bool narrow = clipped.width() <= 2;
                const int first = narrow ? std::max(plot.left(), clipped.left() - 1) : clipped.left();
                const int last = narrow ? std::min(plot.right(), clipped.right() + 1) : clipped.right();
                painter->fillRect(first, clipped.top(), last - first + 1, 1, Qt::black);
                painter->fillRect(first, clipped.bottom(), last - first + 1, 1, Qt::black);
                if (!narrow && clipped.height() > 2) {
                    painter->fillRect(first, clipped.top() + 1, 1, clipped.height() - 2, Qt::black);
                    painter->fillRect(last, clipped.top() + 1, 1, clipped.height() - 2, Qt::black);
                }
            }
        };
        const int cpuFilter = cpu->currentData().toInt();
        const auto addHit = [](HitLane &range, Hit shape) {
            const auto right = shape.rect.right();
            shape.rightmost = range.hits.empty() ? right : std::max(right, range.hits.back().rightmost);
            range.hits.push_back(std::move(shape));
        };
        const int firstDepthLane = std::max(1, firstLane);
        for (int lane = firstDepthLane; lane < endLane; ++lane) {
            auto &range = hitLanes[size_t(lane) % hitLanes.size()];
            const auto *displayed = displayedCalls(lane);
            if (!displayed || displayed->slices.empty()) {
                range.reset(lane);
                continue;
            }
            const auto &callsInLane = *displayed;
            const auto selectedRow = rasterPick.rowAt(lane);
            const bool buildHits = range.index != lane || range.selectedRow != selectedRow;
            if (buildHits) {
                range.reset(lane, selectedRow);
                range.calls = &callsInLane;
            }
            label(lane, callsInLane.mixedDepths ? QStringLiteral("Calls") : QStringLiteral("Depth %1").arg(callsInLane.slices.front().depth));
            QRect groupRun;
            const auto flushGroups = [&] {
                if (!groupRun.isEmpty()) {
                    fillCall(groupRun, groupColor);
                    groupRun = {};
                }
            };
            const int groupTop = plot.top() + lane * laneHeight + 2;
            stripTop = groupTop;
            const auto band = QRect(plot.left(), groupTop, plot.width(), laneHeight - 4).intersected(plot);
            const auto callBounds = [&](int left, int right) {
                return band.isEmpty() ? QRect{} : QRect(left, band.top(), std::max(1, right - left), band.height());
            };
            const auto paintCallHit = [&](const Hit &shape) {
                const auto &rect = shape.rect;
                if (const auto *group = std::get_if<GroupHit>(&shape.detail)) {
                    if (group->selection) {
                        flushGroups();
                        box(rect, groupFill, true);
                    } else if (!groupRun.isEmpty() && groupRun.right() + 1 == rect.left()) {
                        groupRun.setRight(rect.right());
                    } else {
                        flushGroups();
                        groupRun = rect;
                    }
                    return;
                }

                flushGroups();
                const auto &slice = *std::get<CallHit>(shape.detail).slice;
                const auto &fill = callFill(slice);
                const bool markEntry = showReschedule && (slice.rescheduleSamples & EntryReschedule) && slice.startTime >= histo->min;
                const bool markReturn = showReschedule && (slice.rescheduleSamples & ReturnReschedule) && slice.endTime <= histo->max;
                if (shape.highlighted || markEntry || markReturn)
                    box(rect, fill.color, shape.highlighted);
                else
                    fillCall(rect, fill);
                if ((markEntry || markReturn) && !rect.isEmpty()) {
                    const int width = std::min(3, rect.width());
                    if (markEntry)
                        painter->fillRect(QRect(rect.left(), rect.top() + 1, width, 4), rescheduleInk);
                    if (markReturn)
                        painter->fillRect(QRect(rect.right() - width + 1, rect.bottom() - 4, width, 4), rescheduleInk);
                }
            };
            const auto addCallHit = [&](Hit shape, bool selected) {
                if (selected)
                    range.selectedHit = range.hits.size();
                else
                    paintCallHit(shape);
                addHit(range, std::move(shape));
            };
            auto drawVisible = [&](auto begin, auto last, const SliceEndOrder &order, auto sliceOf) {
                auto first = order.firstAtOrAfter(begin, begin, last, histo->min, sliceOf);
                last = std::upper_bound(first, last, histo->max, [&](int64_t time, const auto &item) {
                    return time < sliceOf(item).startTime;
                });
                while (first != last) {
                    const auto &slice = sliceOf(*first);
                    if (slice.endTime < histo->min) {
                        first = order.firstAtOrAfter(begin, first + 1, last, histo->min, sliceOf);
                        continue;
                    }
                    const int pixel = xOf(slice.startTime);
                    const auto binEnd = ksmodel_bin_ts(histo, pixel - plot.left() + 1);
                    const bool fitsPixel = slice.endTime < binEnd || pixel == plot.right();
                    auto after = first + 1;
                    if (fitsPixel && after != last && (order.monotone || slice.startTime >= histo->min)) {
                        if (pixel == plot.right()) {
                            after = last;
                        } else if (!order.monotone) {
                            after = order.firstAtOrAfter(begin, after, last, binEnd, sliceOf);
                        } else {
                            constexpr auto scanLimit = 4;
                            const auto samePixel = [&](const auto &item) { return sliceOf(item).endTime < binEnd; };
                            while (after != last && after - first < scanLimit && samePixel(*after))
                                ++after;
                            if (after != last && after - first == scanLimit) {
                                const auto remaining = last - after;
                                auto lower = decltype(remaining){0};
                                auto upper = decltype(remaining){1};
                                while (upper < remaining && samePixel(after[upper - 1])) {
                                    lower = upper;
                                    upper += std::min(upper, remaining - upper);
                                }
                                after = std::partition_point(after + lower, after + upper, samePixel);
                            }
                        }
                    }
                    const auto count = after - first;
                    if (count == 1) {
                        const int right = fitsPixel && slice.endTime <= histo->max ? pixel : xOf(slice.endTime);
                        const bool selected = selectedRow == slice.entry;
                        addCallHit({callBounds(pixel, right), slice.entry, slice.startTime, slice.endTime,
                                    CallHit{&slice, slice.depth}, selected}, selected);
                    } else {
                        const auto &tail = sliceOf(*(after - 1));
                        const Slice *groupSelection = nullptr;
                        if (selectedRow >= slice.entry && selectedRow <= tail.entry) {
                            const auto match = std::lower_bound(first, after, selectedRow, [&](const auto &item, ssize_t row) {
                                return sliceOf(item).entry < row;
                            });
                            if (match != after && sliceOf(*match).entry == selectedRow)
                                groupSelection = &sliceOf(*match);
                        }
                        addCallHit({callBounds(pixel, pixel), -1, slice.startTime, tail.startTime,
                                    GroupHit{size_t(first - begin), size_t(count), groupSelection}}, groupSelection != nullptr);
                    }
                    first = after;
                }
            };
            if (buildHits) {
                if (cpuFilter < 0) {
                    drawVisible(callsInLane.slices.cbegin(), callsInLane.slices.cend(), callsInLane.ends, [](const Slice &slice) -> const Slice & {
                        return slice;
                    });
                } else if (const auto subset = callsInLane.byCpu.constFind(cpuFilter); subset != callsInLane.byCpu.cend()) {
                    drawVisible(subset->positions.cbegin(), subset->positions.cend(), subset->ends,
                        [&](size_t index) -> const Slice & { return callsInLane.slices[index]; });
                }
            } else {
                for (size_t index = 0; index < range.hits.size(); ++index)
                    if (range.selectedHit != index)
                        paintCallHit(range.hits[index]);
            }
            flushGroups();
            flushStrip();
            if (range.selectedHit)
                paintCallHit(range.hits[*range.selectedHit]);
            for (const auto &hit : range.hits) {
                if (hit.rect.width() <= labelInset)
                    continue;
                if (const auto *call = std::get_if<CallHit>(&hit.detail))
                    paintSliceName(hit.rect, symbolFor(*call->slice).label, hit.highlighted ? QColor(Qt::black) : sliceText);
            }
        }
        if (firstLane > 0)
            return;
        const int lane = 0;
        label(lane, QStringLiteral("Off-CPU"));
        const auto paintWaitHit = [&](const Hit &shape) {
            if (const auto *phase = std::get_if<WaitHit>(&shape.detail)) {
                const auto &wait = waits.spans[phase->index];
                const auto fill = phase->woken ? QColor("#a6ccad") : wait.state == Blocked ? QColor("#9aa3ad") : QColor("#f2c14e");
                box(shape.rect, fill, shape.highlighted);
                if (shape.rect.width() > labelInset)
                    paintSliceName(shape.rect, waitPhaseTitle(wait, phase->woken), shape.highlighted ? QColor(Qt::black) : sliceText);
            } else {
                box(shape.rect, groupFill, shape.highlighted);
            }
        };
        auto &range = hitLanes.front();
        const auto selectedRow = rasterPick.rowAt(lane);
        if (range.index == lane && range.selectedRow == selectedRow) {
            for (const auto &shape : range.hits)
                paintWaitHit(shape);
            return;
        }
        range.reset(lane, selectedRow);
        const auto subset = waits.byCpu.constFind(cpuFilter);
        if (cpuFilter >= 0 && subset == waits.byCpu.cend())
            return;
        const auto &waitLane = cpuFilter < 0 ? waits.all : *subset;
        const auto endTime = [&](size_t position) { return rows[waits.spans[waitLane.spanAt(position)].in]->ts; };
        const auto lowerBound = [&](size_t first, size_t after, int64_t time) {
            while (first < after) {
                const auto middle = first + (after - first) / 2;
                if (endTime(middle) < time)
                    first = middle + 1;
                else
                    after = middle;
            }
            return first;
        };
        const auto selection = std::lower_bound(waits.spans.cbegin(), waits.spans.cend(), selected,
            [](const Wait &wait, ssize_t row) { return wait.in < row; });
        const auto selectedWait = selection != waits.spans.cend() &&
            selection->containsEvent(selected) &&
            (cpuFilter < 0 || rows[selection->out]->cpu == cpuFilter)
            ? size_t(selection - waits.spans.cbegin()) : waits.spans.size();
        const auto drawWait = [&](const WaitPhase &phase) {
            Hit shape{sliceBounds(lane, phase.left, phase.right), phase.row, phase.start, phase.end,
                      WaitHit{phase.index, phase.woken}, waitPhaseSelected(phase)};
            paintWaitHit(shape);
            addHit(range, std::move(shape));
        };
        std::optional<WaitPhase> pending;
        WaitGroupHit shared{};
        int64_t sharedLastStart = 0;
        bool sharedSelected = false;
        const auto flushWaitPixel = [&] {
            if (!pending)
                return;
            if (shared.count == 1) {
                drawWait(*pending);
            } else {
                Hit shape{sliceBounds(lane, pending->left, pending->right), -1, pending->start, sharedLastStart, shared, sharedSelected};
                paintWaitHit(shape);
                addHit(range, std::move(shape));
            }
            pending.reset();
        };
        const auto joinWaitPixel = [&](const WaitPhase &phase, size_t ordinal, size_t count, int64_t lastStart, bool highlighted) {
            if (pending) {
                shared.count += count;
                sharedSelected |= highlighted;
            } else {
                pending = phase;
                shared = {ordinal, count};
                sharedSelected = highlighted;
            }
            sharedLastStart = lastStart;
        };
        for (auto position = lowerBound(0, waitLane.size(), histo->min); position < waitLane.size();) {
            const auto index = waitLane.spanAt(position);
            const auto ordinal = waitLane.phasesBefore(position);
            const auto &wait = waits.spans[index];
            const auto start = rows[wait.out]->ts;
            if (start >= histo->max)
                break;
            if (start >= histo->min && position + 1 < waitLane.size()) {
                const int pixel = xOf(start);
                const auto edge = ksmodel_bin_ts(histo, pixel - plot.left() + 1);
                if (endTime(position + 1) < edge) {
                    const auto after = lowerBound(position + 2, waitLane.size(), edge);
                    const auto last = waitLane.spanAt(after - 1);
                    if (pending && pending->left != pixel)
                        flushWaitPixel();
                    const WaitPhase first{index, wait.reason >= 0 ? wait.reason : wait.out, start,
                        rows[wait.wake >= 0 ? wait.wake : wait.in]->ts, pixel, pixel + 1, false};
                    const auto &lastWait = waits.spans[last];
                    const auto lastStart = rows[lastWait.wake >= 0 ? lastWait.wake : lastWait.out]->ts;
                    joinWaitPixel(first, ordinal, waitLane.phasesBefore(after) - ordinal, lastStart,
                                  index <= selectedWait && selectedWait <= last);
                    position = after;
                    continue;
                }
            }
            ++position;
            visitWaitPhases(index, plot, [&](WaitPhase phase) {
                const size_t phaseOrdinal = ordinal + size_t(phase.woken);
                if (pending && pending->left != phase.left)
                    flushWaitPixel();
                if (pending) {
                    joinWaitPixel(phase, phaseOrdinal, 1, phase.start, waitPhaseSelected(phase));
                    if (phase.right == phase.left + 1)
                        return;
                    flushWaitPixel();
                    ++phase.left;
                    drawWait(phase);
                } else if (phase.right == phase.left + 1) {
                    joinWaitPixel(phase, phaseOrdinal, 1, phase.start, waitPhaseSelected(phase));
                } else {
                    drawWait(phase);
                }
            });
        }
        flushWaitPixel();
    }

    WaitPhase waitPhase(kshark_entry *const *rows, size_t index, bool woken) const
    {
        const auto &wait = waits.spans[index];
        const auto row = woken ? wait.wake : (wait.reason >= 0 ? wait.reason : wait.out);
        const auto start = rows[woken ? wait.wake : wait.out]->ts;
        const auto end = rows[!woken && wait.wake >= 0 ? wait.wake : wait.in]->ts;
        return {index, row, start, end, 0, 0, woken};
    }

    template<class Visit>
    void visitWaitPhases(size_t index, const QRect &plot, Visit visit) const
    {
        const auto *histo = graph->model()->histo();
        auto **rows = window->traceDataStore()->rows();
        const auto &wait = waits.spans[index];
        const auto column = [&](int64_t time) {
            return plot.left() + int(ksmodel_time_to_bin(histo, std::clamp(time, histo->min, histo->max)));
        };
        const auto visitVisible = [&](WaitPhase phase) {
            if (phase.start >= histo->max || phase.end < histo->min || (phase.end == histo->min && phase.start < phase.end))
                return;
            phase.left = column(phase.start);
            if (phase.left <= plot.right()) {
                phase.right = std::max(phase.left + 1, column(phase.end));
                visit(phase);
            }
        };
        visitVisible(waitPhase(rows, index, false));
        if (wait.wake >= 0)
            visitVisible(waitPhase(rows, index, true));
    }

    bool waitPhaseSelected(const WaitPhase &phase) const
    {
        const auto &wait = waits.spans[phase.index];
        return wait.containsEvent(selected) && isWokenPhase(wait, selected) == phase.woken;
    }

    const Wait *selectedWakeFlow(const QRect &plot) const
    {
        if (!picked || selectionCleared || !lastInspection || !lastInspection->wait ||
            !enabled || !indexed || loading || visibleTrackBand(plot, 1).isEmpty())
            return nullptr;
        const auto *wait = waitAt(lastInspection->intervalRow);
        if (!wait || (wait->waking < 0 && wait->wake < 0))
            return nullptr;
        const int cpuFilter = cpu->currentData().toInt();
        return cpuFilter < 0 || window->traceDataStore()->rows()[wait->out]->cpu == cpuFilter ? wait : nullptr;
    }

    void paintWaitFlow(QPainter *painter, const QRect &plot) const
    {
        const auto *wait = selectedWakeFlow(plot);
        if (!wait)
            return;
        auto **rows = window->traceDataStore()->rows();
        const auto *histo = graph->model()->histo();
        if (histo->bin_size <= 0)
            return;
        const QColor ink(QStringLiteral("#5733a7"));
        const int rail = plot.top() + laneHeight - 2;
        const auto column = [&](int64_t time) { return plot.left() + int(timelineColumn(histo, plot.width(), time)); };
        const auto segment = [&](ssize_t start, ssize_t end, Qt::PenStyle style) {
            const auto first = rows[start]->ts, last = rows[end]->ts;
            const int left = column(first), right = column(last);
            if (first > histo->max || last < histo->min || left >= right)
                return;
            painter->setPen(QPen(ink, 1, style, Qt::FlatCap));
            painter->drawLine(left, rail, right, rail);
        };
        painter->save();
        painter->setClipRect(QRect(plot.left(), plot.top(), plot.width(), laneHeight), Qt::IntersectClip);
        if (wait->waking >= 0)
            segment(wait->waking, wait->wake >= 0 ? wait->wake : wait->in, Qt::DashLine);
        if (wait->wake >= 0)
            segment(wait->wake, wait->in, Qt::SolidLine);
        const auto mark = [&](ssize_t row, int height, int width) {
            if (row < 0 || rows[row]->ts < histo->min || rows[row]->ts > histo->max)
                return;
            painter->fillRect(column(rows[row]->ts) - width / 2, rail + 1 - height, width, height, ink);
        };
        mark(wait->waking, 3, 1);
        mark(wait->wake, 5, 1);
        mark(wait->in, 7, 3);
        painter->restore();
    }

#ifdef KS_HAS_TIMELINE_OVERLAY
    struct WakeCpuPoint { QPoint position; ssize_t row; };
    using WakeCpuPoints = QVarLengthArray<WakeCpuPoint, 3>;

    WakeCpuPoints wakeCpuPoints(const QRect &plot) const
    {
        const auto *wait = selectedWakeFlow(plot);
        if (!wait)
            return {};
        const auto *histo = graph->model()->histo();
        if (histo->bin_size <= 0)
            return {};
        const int clipTop = viewportTop();
        const int clipHeight = timelineViewport ? timelineViewport->height() : graph->size().height();
        const QRect clip(plot.left(), clipTop, plot.width(), clipHeight);
        auto **rows = window->traceDataStore()->rows();
        WakeCpuPoints endpoints;
        for (const auto row : {wait->waking, wait->wake, wait->in}) {
            if (row < 0)
                continue;
            const auto *event = rows[row];
            if (event->ts < histo->min || event->ts > histo->max || event->cpu < 0)
                continue;
            const auto baseline = graph->nativeTrackViewportBaseline({event->stream_id, event->cpu, -1});
            if (!baseline)
                continue;
            const QPoint point(plot.left() + timelineColumn(histo, plot.width(), event->ts), *baseline);
            if (clip.contains(point))
                endpoints.append({point, row});
        }
        return endpoints;
    }

    void paintWaitCpuLinks(QPainter *painter, const QRect &plot) const
    {
        const auto endpoints = wakeCpuPoints(plot);
        if (endpoints.isEmpty() || (!painter->isActive() && !painter->begin(graph)))
            return;
        const int clipHeight = timelineViewport ? timelineViewport->height() : graph->size().height();
        painter->save();
        painter->setClipRect(QRect(plot.left(), viewportTop(), plot.width(), clipHeight), Qt::IntersectClip);
        const auto drawUnique = [&endpoints](auto draw) {
            for (auto endpoint = endpoints.cbegin(); endpoint != endpoints.cend(); ++endpoint)
                if (std::none_of(endpoints.cbegin(), endpoint, [&](const WakeCpuPoint &prior) { return prior.position == endpoint->position; }))
                    draw(endpoint->position);
        };
        QColor ink(QStringLiteral("#5733a7"));
        ink.setAlpha(140);
        painter->setPen(QPen(ink, 1, Qt::DotLine, Qt::FlatCap));
        drawUnique([&](const QPoint &point) { painter->drawLine(point, QPoint(point.x(), plot.top())); });
        ink.setAlpha(255);
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setBrush(Qt::white);
        painter->setPen(QPen(ink, 1.5));
        drawUnique([&](const QPoint &point) { painter->drawEllipse(QPointF(point), 3.5, 3.5); });
        painter->restore();
    }

#ifdef KS_HAS_TRACE_DETAILS
    using WakeCpuRows = QVarLengthArray<ssize_t, 3>;

    WakeCpuRows wakeCpuRowsAt(const QPoint &point, QRect *area = nullptr) const
    {
        WakeCpuRows rows;
        if (window->graphPtr()->isBusy())
            return rows;
        for (const auto &endpoint : wakeCpuPoints(graph->taskExtensionRect())) {
            constexpr int radius = 6;
            const auto delta = point - endpoint.position;
            if (qAbs(delta.x()) > radius || qAbs(delta.y()) > radius ||
                QPoint::dotProduct(delta, delta) > radius * radius)
                continue;
            rows.append(endpoint.row);
            if (area)
                *area |= QRect(endpoint.position - QPoint(radius, radius), QSize(2 * radius + 1, 2 * radius + 1));
        }
        return rows;
    }

    QString wakeCpuEventLabel(const Wait &wait, ssize_t row) const
    {
        const auto *event = window->traceDataStore()->rows()[row];
        return QStringLiteral("%1 · CPU %2 · %3")
            .arg(row == wait.waking ? QStringLiteral("Wake request") :
                 row == wait.wake ? QStringLiteral("Wake-up") : QStringLiteral("Switch in"))
            .arg(event->cpu).arg(traceTimestamp(event->ts));
    }

    bool showWakeCpuTooltip(QHelpEvent *help)
    {
        QRect area;
        const auto rows = wakeCpuRowsAt(help->pos(), &area);
        if (rows.isEmpty())
            return false;
        const auto *wait = selectedWakeFlow(graph->taskExtensionRect());
        const auto text = rows.size() == 1 ? wakeCpuEventLabel(*wait, rows.front()) + QStringLiteral("\nClick to open in Events") :
            QStringLiteral("%1 recorded events\nClick to choose an event").arg(rows.size());
        showTimelineTooltip(help->globalPos(), text, area);
        return true;
    }

    void queueWakeCpuEvents(const WakeCpuRows &rows, const QPoint &globalPosition)
    {
        const auto open = [this, revision = interactionRevision](ssize_t row) {
            if (revision != interactionRevision || window->graphPtr()->isBusy())
                return;
            const auto *wait = selectedWakeFlow(graph->taskExtensionRect());
            if (!wait || !wait->containsEvent(row))
                return;
            const auto range = waitPhaseInterval(*wait, isWokenPhase(*wait, row), window->traceDataStore()->rows());
            presentInspection(row, -1, range, wait, false, false);
            visitOriginalEvent(row, nullptr, true);
        };
        QTimer::singleShot(0, this, [this, rows, globalPosition, open, revision = interactionRevision] {
            const auto *wait = selectedWakeFlow(graph->taskExtensionRect());
            if (revision != interactionRevision || !wait || window->graphPtr()->isBusy() ||
                !std::all_of(rows.begin(), rows.end(), [wait](ssize_t row) { return wait->containsEvent(row); }))
                return;
            if (rows.size() == 1) {
                open(rows.front());
                return;
            }
            dismissTimelineMenus();
            if (!wakeCpuMenu) {
                wakeCpuMenu = new QMenu(graph);
                wakeCpuMenu->setObjectName(QStringLiteral("funcgraph-wake-cpu-events"));
            }
            wakeCpuMenu->clear();
            wakeCpuMenu->addSection(QStringLiteral("Choose a wake flow event"));
            for (const auto row : rows)
                wakeCpuMenu->addAction(wakeCpuEventLabel(*wait, row), this, [open, row] { open(row); });
            wakeCpuMenu->popup(globalPosition);
        });
    }
#endif
#endif

    void clearPaintedHits()
    {
        rasterKey.reset();
        rasterFrames.clear();
        rasterPixels = 0;
        paintedTrackBand = {};
        for (auto &entry : hitLanes)
            entry.reset();
    }

    void dismissTimelineMenus()
    {
        if (groupMenu)
            groupMenu->hide();
        if (groupPopup)
            groupPopup->hide();
        if (sliceMenu)
            sliceMenu->hide();
#if defined(KS_HAS_TIMELINE_OVERLAY) && defined(KS_HAS_TRACE_DETAILS)
        if (wakeCpuMenu)
            wakeCpuMenu->hide();
#endif
    }

    void invalidateHits()
    {
        hideTimelineTooltip();
        eventSliceHighlight->hide();
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
        if (graphHoverPoint)
            setTimelineLinkedHover(-1, -1);
#endif
#ifdef KS_HAS_TRACE_DETAILS
        updateInlineHighlight({});
#endif
        ++interactionRevision;
        dismissTimelineMenus();
        clearPaintedHits();
    }

    void refreshVisibleTracks()
    {
        if (!enabled || !indexed || loading)
            return;
        if (viewportRefreshQueued)
            return;
        viewportRefreshQueued = true;
        QTimer::singleShot(0, this, [this] {
#ifdef KS_HAS_TRACE_DETAILS
            if (const auto lane = std::exchange(viewportAnchoredLane, std::nullopt);
                lane && lane == inspectionLaneTop() && timelineViewport->height() >= laneHeight && !timelineScroll->isSliderDown()) {
                const int minimum = *lane + laneHeight - timelineViewport->height();
                if (minimum > timelineScroll->value())
                    timelineScroll->setValue(minimum);
            }
            updateOffscreenSelection();
#endif
            viewportRefreshQueued = false;
            if (!enabled || !indexed || loading)
                return;
            const auto visible = visibleTrackBand(graph->taskExtensionRect(), displayedLaneCount());
            if (!visible.isEmpty() && !paintedTrackBand.contains(visible))
                graph->repaint();
        });
    }

    static QString waitTitle(const Wait &wait)
    {
        const auto state = waitStateName(wait.state);
        return wait.where.isEmpty() ? state : state + QStringLiteral(" · ") + wait.where;
    }

    static QString waitPhaseTitle(const Wait &wait, bool woken)
    {
        if (!woken && wait.waking >= 0 && wait.wake < 0)
            return QStringLiteral("Off-CPU · wake-up time unknown");
        return woken ? QStringLiteral("Woken · waiting to run") : waitTitle(wait);
    }

    std::optional<SearchWindow> groupZoomRange(const Hit &shape) const
    {
        const auto *histo = graph->model()->histo();
        const auto first = std::max(shape.start, histo->min);
        const auto last = std::min(shape.end, histo->max);
        if (first >= last || !ksmodel_can_zoom_in(histo))
            return std::nullopt;
        return SearchWindow{first, last};
    }

#ifdef KS_HAS_TRACE_DETAILS
    static QString leafMarkerUnavailable()
    {
        return QStringLiteral("This leaf has only one recorded event. Use Analyze this interval to measure its displayed duration.");
    }

    void markSliceInterval(ssize_t first, ssize_t last)
    {
        const auto *data = window->traceDataStore();
        if (first < 0 || first >= data->size() || last < 0 || last >= data->size())
            return;
        auto *markers = window->traceMarkers();
        auto *histo = graph->model()->histo();
        markers->markerA().set(*data, histo, first, data->rows()[first]->stream_id);
        markers->markerB().set(*data, histo, last, data->rows()[last]->stream_id);
        observedMarker = activeMarkerRow(markers);
        if (auto *panel = callTreePanel())
            panel->preserveSelectionForMarkerRange(observedMarker);
        markers->updateMarkers(*data, graph);
        graph->update();
    }

    void markInspectedInterval()
    {
        const auto &inspection = *lastInspection;
        if (inspection.wait) {
            if (const auto *wait = waitAt(inspection.intervalRow)) {
                const auto [first, last] = waitPhaseRows(*wait, isWokenPhase(*wait, inspection.eventRow));
                markSliceInterval(first, last);
            }
        } else if (const auto *call = callAt(calls, inspection.intervalRow)) {
            if (call->entry == call->exit)
                window->statusBar()->showMessage(leafMarkerUnavailable(), 5000);
            else
                markSliceInterval(call->entry, call->exit);
        }
    }

    void showDetailsFromTimeline(QWidget *page)
    {
#ifdef KS_HAS_TIMELINE_DETAILS_RETURN
        window->showTraceDetailsFromTimeline(page);
#else
        window->showTraceDetailsTab(page);
#endif
    }

    bool showSliceMenu(ssize_t row, std::pair<int64_t, int64_t> range, const Call *call,
                       std::optional<WaitHit> waitHit, const QPoint &anchor)
    {
        const auto waitIndex = waitHit ? std::optional<size_t>(waitHit->index) : std::nullopt;
        const auto *wait = waitIndex ? &waits.spans[*waitIndex] : nullptr;
        if (!call && !wait)
            return false;
        const auto *symbol = call ? symbols.find(call->address) : nullptr;
        const auto title = wait ? waitPhaseTitle(*wait, waitHit->woken) :
            symbol ? symbol->name : QStringLiteral("0x%1").arg(call->address, 0, 16);

        QToolTip::hideText();
        dismissTimelineMenus();
        if (!sliceMenu) {
            sliceMenu = new QMenu(graph);
            sliceMenu->setObjectName(QStringLiteral("funcgraph-timeline-slice-menu"));
            sliceMenu->setToolTipsVisible(true);
        }
        qDeleteAll(sliceMenu->findChildren<QMenu *>(QString(), Qt::FindDirectChildrenOnly));
        sliceMenu->clear();
        auto heading = sliceMenu->fontMetrics().elidedText(title, Qt::ElideRight, 320);
        sliceMenu->addSection(heading.replace(QLatin1Char('&'), QStringLiteral("&&")))->setToolTip(title);
        const auto addAction = [this, revision = interactionRevision]
                               (QMenu *menu, const QString &text, auto action) {
            return menu->addAction(text, this, [this, revision, action] {
                if (enabled && indexed && !loading && revision == interactionRevision)
                    action();
            });
        };
        addAction(sliceMenu, QStringLiteral("Show Selection Details"), [this, row, range, waitIndex] {
            if (waitIndex)
                selectTimelineWait(row, range, waits.spans[*waitIndex], false);
            else
                selectSlice(row, range);
            showDetailsFromTimeline(details);
        });
        if (call && callTreePanel())
            addAction(sliceMenu, QStringLiteral("Show in Call Tree"), [this, row, range] {
                if (auto *panel = callTreePanel()) {
                    panel->clearCapturedRange();
                    selectSlice(row, range);
                    showDetailsFromTimeline(panel);
                    panel->activate(true);
                }
            });
        if (call) {
            auto *navigation = sliceMenu->addMenu(QStringLiteral("Navigate call"));
            navigation->setObjectName(QStringLiteral("funcgraph-navigate-call"));
            const auto addDirection = [&](const QString &label, CallDirection direction) {
                const auto *target = relatedCall(*call, direction);
                auto *action = navigation->addAction(label, this, [this, targetRow = target ? target->entry : -1,
                                                                   revision = interactionRevision] {
                    if (revision == interactionRevision && goToRelatedCall(targetRow))
                        graph->setFocus(Qt::OtherFocusReason);
                });
                action->setEnabled(target != nullptr);
            };
            addDirection(QStringLiteral("Parent call\t↑"), CallDirection::Parent);
            addDirection(QStringLiteral("First child\t↓"), CallDirection::Child);
            addDirection(call->parent < 0 ? QStringLiteral("Previous task root\t[") : QStringLiteral("Previous sibling\t["),
                         CallDirection::Previous);
            addDirection(call->parent < 0 ? QStringLiteral("Next task root\t]") : QStringLiteral("Next sibling\t]"),
                         CallDirection::Next);
            navigation->addSeparator();
            addDirection(QStringLiteral("Previous slice on this lane\t,"), CallDirection::PreviousInLane);
            addDirection(QStringLiteral("Next slice on this lane\t."), CallDirection::NextInLane);
        }
        addAction(sliceMenu, QStringLiteral("Fit this interval"), [this, range] {
            if (fitInterval(range))
                graph->setFocus(Qt::OtherFocusReason);
        });
        addAction(sliceMenu, QStringLiteral("Analyze this interval"), [this, range, metric = call ?
                  fg::RangeAnalysis::Metric::Calls : fg::RangeAnalysis::Metric::Waits] {
            showRangeAnalysis();
            rangeAnalysis->analyzeSelection(range, QStringLiteral("Timeline slice"), metric, {}, stream);
        });
        if (const auto resume = wait ? resumeCpuPhase(*wait, waitHit->woken, window->traceDataStore()->rows()) : std::nullopt)
            addAction(sliceMenu, QStringLiteral("Analyze resume CPU"), [this, resume = *resume] {
                analyzeResumeCpu(resume, QStringLiteral("Timeline slice"));
            });
        const auto endpoints = call ? std::make_pair(call->entry, call->exit) : waitPhaseRows(*wait, waitHit->woken);
        auto *setMarkers = addAction(sliceMenu, QStringLiteral("Set A/B to this interval\tR"), [this, endpoints] {
            markSliceInterval(endpoints.first, endpoints.second);
        });
        if (call && call->entry == call->exit) {
            setMarkers->setEnabled(false);
            setMarkers->setToolTip(leafMarkerUnavailable());
        }
#ifdef KS_HAS_TRACE_SLICE_EVENTS
        addAction(sliceMenu, QStringLiteral("Browse events in this interval"), [this, range] {
#ifdef KS_HAS_CLOCK_BOUND_EVENTS_RANGE
            window->visitTraceSliceEvents(range.first, range.second, stream);
#else
            window->visitTraceSliceEvents(range.first, range.second);
#endif
        });
#endif
#ifdef KS_HAS_TRACE_TASK_SLICE_EVENTS
        if (pid > 0)
            addAction(sliceMenu, QStringLiteral("Browse task events in this interval"), [this, range, taskStream = stream, taskPid = pid] {
                window->visitTraceTaskSliceEvents(range.first, range.second, taskStream, taskPid);
            });
#endif
        auto *events = sliceMenu->addMenu(QStringLiteral("Original events"));
        const auto addEvent = [&](const QString &label, ssize_t eventRow) {
            if (eventRow < 0)
                return;
            addAction(events, label, [this, eventRow] { visitOriginalEvent(eventRow, nullptr, true); });
        };
        if (call) {
            addEvent(call->entry == call->exit ? QStringLiteral("Recorded leaf event") : QStringLiteral("Entry event"), call->entry);
            if (call->entry != call->exit)
                addEvent(QStringLiteral("Return event"), call->exit);
            addAction(sliceMenu, QStringLiteral("Find this function"), [this, title] { findFunction(title); });
            addAction(sliceMenu, QStringLiteral("Copy function name"), [title] { QApplication::clipboard()->setText(title); });
        } else {
            addEvent(QStringLiteral("Switch-out event"), wait->out);
            addEvent(QStringLiteral("Blocked reason event"), wait->reason);
            addEvent(QStringLiteral("Wake request event"), wait->waking);
            addEvent(QStringLiteral("Wake event"), wait->wake);
            addEvent(QStringLiteral("Switch-in event"), wait->in);
            if (wait->state == Blocked && wait->reason >= 0 && !wait->where.isEmpty())
                addAction(sliceMenu, QStringLiteral("Find waits at this location"), [this, location = wait->where] {
                    findBlockedLocation(location);
                });
        }
        sliceMenu->popup(anchor);
        return true;
    }

    void showSelectedSliceMenu()
    {
        if (!picked || !lastInspection || window->graphPtr()->isBusy() || QApplication::activePopupWidget())
            return;
        const auto track = inspectionTrack();
        if (!track)
            return;
        const auto inspection = *lastInspection;
        const auto viewport = timelineViewport ? QRect(graph->mapFrom(timelineViewport, QPoint()), timelineViewport->size()) : graph->rect();
        auto anchor = viewport.topLeft() + QPoint(12, 12);
#ifdef KS_HAS_TASK_EXTENSION_GEOMETRY
        if (laneMatchesFilters(track->lane, track->cpu) && !selectionOutsideTimeWindow()) {
            const auto plot = graph->taskExtensionRect();
            const auto *histo = graph->model()->histo();
            if (!plot.isEmpty() && histo->bin_size > 0) {
                const int column = timelineColumn(histo, plot.width(), inspection.range.first);
                const QPoint slice(plot.left() + column, plot.top() + track->display * laneHeight + laneHeight / 2);
                if (viewport.contains(slice))
                    anchor = slice;
            }
        }
#endif
        if (!inspection.wait) {
            const auto *call = callAt(calls, inspection.intervalRow);
            if (call && call->exit >= 0)
                showSliceMenu(call->entry, inspection.range, call, std::nullopt, graph->mapToGlobal(anchor));
        } else if (const auto *wait = waitAt(inspection.intervalRow)) {
            const WaitHit phase{size_t(wait - waits.spans.data()), isWokenPhase(*wait, inspection.eventRow)};
            showSliceMenu(inspection.eventRow, inspection.range, nullptr, phase, graph->mapToGlobal(anchor));
        }
    }
#endif

    void prepareGroupMenu()
    {
        QToolTip::hideText();
        if (!groupMenu) {
            groupMenu = new QMenu(graph);
            groupMenu->setObjectName(QStringLiteral("funcgraph-timeline-group-menu"));
            groupMenu->setToolTipsVisible(true);
        }
        groupMenu->clear();
    }

    void createGroupList()
    {
        groupPopup = new QFrame(graph, Qt::Popup);
        groupPopup->setObjectName(QStringLiteral("funcgraph-timeline-group-popup"));
        groupPopup->setFrameShape(QFrame::StyledPanel);
        auto *layout = new QVBoxLayout(groupPopup);
        layout->setContentsMargins(6, 6, 6, 6);
        groupHeading = new QLabel(groupPopup);
        auto font = groupHeading->font();
        font.setWeight(QFont::DemiBold);
        groupHeading->setFont(font);
        layout->addWidget(groupHeading);
        groupTable = new QTableView(groupPopup);
        groupTable->setObjectName(QStringLiteral("funcgraph-timeline-group-table"));
        groupTable->setAccessibleName(QStringLiteral("Timeline group entries"));
        groupModel = new GroupListModel(groupTable);
        groupTable->setModel(groupModel);
        groupTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        groupTable->setSelectionMode(QAbstractItemView::SingleSelection);
        groupTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        groupTable->setVerticalScrollMode(QAbstractItemView::ScrollPerItem);
        groupTable->setTextElideMode(Qt::ElideMiddle);
        groupTable->setTabKeyNavigation(false);
        groupTable->setAlternatingRowColors(true);
        groupTable->setShowGrid(false);
        groupTable->verticalHeader()->hide();
        groupTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        groupTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        groupTable->horizontalHeader()->setSectionResizeMode(GroupListModel::Label, QHeaderView::Stretch);
        layout->addWidget(groupTable);
        auto *actions = new QHBoxLayout;
        groupLongest = new QPushButton(QStringLiteral("Select longest"), groupPopup);
        groupLongest->setObjectName(QStringLiteral("funcgraph-timeline-group-longest"));
        groupLongest->setToolTip(QStringLiteral("Select the longest entry without changing the time window or the table order."));
        actions->addWidget(groupLongest);
        actions->addStretch();
        groupInspect = new QPushButton(QStringLiteral("Inspect"), groupPopup);
        groupInspect->setObjectName(QStringLiteral("funcgraph-timeline-group-inspect"));
        groupInspect->setToolTip(QStringLiteral("Inspect the selected event (Enter)."));
        actions->addWidget(groupInspect);
        layout->addLayout(actions);
        groupRankTimer.setInterval(1);
        connect(&groupRankTimer, &QTimer::timeout, this, &Timeline::scanLongestGroupEntry);
        connect(groupLongest, &QPushButton::clicked, this, [this] {
            if (groupRank) {
                cancelGroupRank();
                groupTable->setFocus(Qt::OtherFocusReason);
            } else {
                groupRank.emplace();
                groupLongest->setText(QStringLiteral("Cancel scan"));
                groupRankTimer.start();
            }
        });
        connect(groupTable->selectionModel(), &QItemSelectionModel::currentRowChanged, this, &Timeline::cancelGroupRank);
        connect(groupInspect, &QPushButton::clicked, this, [this] { selectGroupEntry(groupTable->currentIndex()); });
        connect(groupTable, &QTableView::doubleClicked, this, [this](const QModelIndex &index) { selectGroupEntry(index); });
        groupPopup->installEventFilter(this);
        groupTable->installEventFilter(this);
        groupInspect->installEventFilter(this);
        groupLongest->installEventFilter(this);
    }

    void cancelGroupRank()
    {
        if (!groupRank)
            return;
        groupRankTimer.stop();
        groupRank.reset();
        groupLongest->setText(QStringLiteral("Select longest"));
    }

    void scanLongestGroupEntry()
    {
        if (!groupRank || !groupPopup->isVisible() || groupListRevision != interactionRevision) {
            cancelGroupRank();
            return;
        }
        auto &scan = *groupRank;
        const int total = groupModel->rowCount();
        QElapsedTimer budget;
        budget.start();
        do {
            const int end = scan.next + std::min(128, total - scan.next);
            for (; scan.next < end; ++scan.next) {
                const auto duration = groupModel->durationAt(scan.next);
                if (duration && *duration > scan.duration) {
                    scan.duration = *duration;
                    scan.best = scan.next;
                }
            }
        } while (scan.next < total && !budget.hasExpired(2));
        if (scan.next < total)
            return;
        const int row = scan.best;
        cancelGroupRank();
        if (row >= 0) {
            const auto index = groupModel->index(row, GroupListModel::Label);
            groupTable->setCurrentIndex(index);
            groupTable->scrollTo(index, QAbstractItemView::PositionAtCenter);
            groupTable->setFocus(Qt::OtherFocusReason);
        } else {
            groupTable->setFocus(Qt::OtherFocusReason);
            groupLongest->setText(QStringLiteral("No verified duration"));
            groupLongest->setEnabled(false);
        }
    }

    void openGroupList(size_t count, bool offCpu, QPoint anchor, quint64 revision, std::optional<size_t> focus,
                       GroupListModel::Lookup read, const QString &heading = {})
    {
        QToolTip::hideText();
        dismissTimelineMenus();
        if (!groupPopup)
            createGroupList();
        groupHeading->setText(heading.isEmpty() ? (offCpu ? QStringLiteral("%1 wait phases in this pixel") :
            QStringLiteral("%1 calls in this pixel")).arg(qulonglong(count)) : heading);
        groupTable->setAccessibleName(groupHeading->text());
        groupListRevision = revision;
        groupLongest->setText(QStringLiteral("Select longest"));
        groupLongest->setEnabled(true);
        groupModel->reset(count, offCpu, [this, revision, read = std::move(read)](size_t row, GroupListModel::Detail detail) {
            return enabled && indexed && !loading && revision == interactionRevision ? read(row, detail) : std::nullopt;
        });
        const auto *screen = QGuiApplication::screenAt(anchor);
        const auto bounds = (screen ? screen : window->screen())->availableGeometry();
        const auto metrics = groupTable->fontMetrics();
        const auto rowHeight = metrics.height() + 8;
        groupTable->verticalHeader()->setDefaultSectionSize(rowHeight);
        const auto first = groupModel->at(0), last = groupModel->at(groupModel->rowCount() - 1);
        if (!first || !last) {
            groupModel->reset();
            return;
        }
        const int timeWidth = std::max({metrics.horizontalAdvance(QStringLiteral("Trace time")),
            metrics.horizontalAdvance(traceTimestamp(first->start)), metrics.horizontalAdvance(traceTimestamp(last->start))}) + 22;
        const int durationWidth = std::max(metrics.horizontalAdvance(QStringLiteral("999.999 ms")),
                                           metrics.horizontalAdvance(QStringLiteral("Unverified"))) + 16;
        const int cpuWidth = std::max(metrics.horizontalAdvance(QStringLiteral("CPU")), metrics.horizontalAdvance(QStringLiteral("9999"))) + 14;
        const int width = std::min(bounds.width(), std::max(460, timeWidth + durationWidth + cpuWidth + 260));
        groupTable->setColumnWidth(GroupListModel::Time, timeWidth);
        groupTable->setColumnWidth(GroupListModel::Duration, durationWidth);
        groupTable->setColumnWidth(GroupListModel::Cpu, cpuWidth);
        const int height = std::min(bounds.height(), int(std::min(count, groupPageSize)) * rowHeight +
            groupTable->horizontalHeader()->sizeHint().height() + groupHeading->sizeHint().height() + groupInspect->sizeHint().height() + 32);
        const int top = anchor.y() + height <= bounds.bottom() + 1 ? anchor.y() : anchor.y() - height;
        groupPopup->setGeometry(qBound(bounds.left(), anchor.x(), bounds.right() - width + 1),
            qBound(bounds.top(), top, bounds.bottom() - height + 1), width, height);
        const int row = focus && *focus < size_t(groupModel->rowCount()) ? int(*focus) : 0;
        const auto current = groupModel->index(row, GroupListModel::Label);
        groupPopup->show();
        groupTable->setCurrentIndex(current);
        groupTable->scrollTo(current, QAbstractItemView::PositionAtCenter);
        groupTable->setFocus(Qt::PopupFocusReason);
    }

    void selectGroupEntry(const QModelIndex &index)
    {
        if (!enabled || !indexed || loading || !groupPopup->isVisible() || groupListRevision != interactionRevision)
            return;
        const auto choice = groupModel->at(index.row());
        if (!choice)
            return;
        groupPopup->hide();
        const auto range = std::make_pair(choice->start, choice->end);
        if (choice->wait) {
            selectTimelineWait(choice->row, range, waits.spans[*choice->wait]);
        } else {
            selectSlice(choice->row, range);
#ifdef KS_HAS_TRACE_DETAILS
            window->showTraceDetailsTab(details);
#endif
        }
    }

    template<class Reopen>
    void addGroupPages(size_t page, size_t end, size_t count, const QString &previous, const QString &more,
                       quint64 revision, Reopen reopen)
    {
        if (count <= groupPageSize)
            return;
        groupMenu->addSeparator();
        const auto addPage = [&](const QString &label, size_t offset) {
            auto *action = groupMenu->addAction(label);
            connect(action, &QAction::triggered, this, [this, revision, reopen, offset] {
                QTimer::singleShot(0, this, [this, revision, reopen, offset] {
                    if (enabled && indexed && !loading && revision == interactionRevision)
                        reopen(offset);
                });
            });
        };
        if (page > 0)
            addPage(previous, page - groupPageSize);
        if (end < count)
            addPage(more, end);
    }

    static std::optional<size_t> waitGroupOffset(const WaitLane &lane, const WaitGroupHit &group, size_t index, bool woken)
    {
        auto position = index;
        if (!lane.subset.empty()) {
            const auto found = std::lower_bound(lane.subset.cbegin(), lane.subset.cend(), index);
            if (found == lane.subset.cend() || *found != index)
                return std::nullopt;
            position = size_t(found - lane.subset.cbegin());
        }
        if (position >= lane.size())
            return std::nullopt;
        const auto ordinal = lane.phasesBefore(position) + size_t(woken);
        if (ordinal < lane.phasesThrough[position] && ordinal >= group.firstPhase && ordinal - group.firstPhase < group.count)
            return ordinal - group.firstPhase;
        return std::nullopt;
    }

    std::optional<size_t> waitGroupSelection(const WaitLane &lane, const WaitGroupHit &group) const
    {
        if (const auto *wait = waitAtEvent(selected))
            return waitGroupOffset(lane, group, size_t(wait - waits.spans.data()), isWokenPhase(*wait, selected));
        return std::nullopt;
    }

    void showWaitGroup(WaitGroupHit group, QPoint anchor, quint64 revision, std::optional<size_t> requestedPage = {})
    {
        const int cpuFilter = cpu->currentData().toInt();
        const auto subset = waits.byCpu.constFind(cpuFilter);
        if (cpuFilter >= 0 && subset == waits.byCpu.cend())
            return;
        const auto &lane = cpuFilter < 0 ? waits.all : *subset;
        const auto focus = waitGroupSelection(lane, group);
        const bool crossCpuClock = recordedTextClock(stream).crossCpuWarning.isEmpty();
        if (group.count > groupMenuLimit) {
            openGroupList(group.count, true, anchor, revision, focus,
                [this, group, lane = &lane, crossCpuClock, durationSpan = size_t(0)](size_t offset, GroupListModel::Detail detail) mutable {
                const auto ordinal = group.firstPhase + offset;
                const auto position = detail == GroupListModel::Detail::Interval
                    ? (durationSpan = lane->nextPhaseSpan(ordinal, durationSpan)) : lane->spanForPhase(ordinal);
                auto **rows = window->traceDataStore()->rows();
                const auto phase = waitPhase(rows, lane->spanAt(position), ordinal > lane->phasesBefore(position));
                const auto &wait = waits.spans[phase.index];
                return GroupEntry{phase.row, phase.start, phase.end, rows[wait.out]->cpu,
                                  detail == GroupListModel::Detail::Full ? waitPhaseTitle(wait, phase.woken) : QString(), phase.index,
                                  waitPhaseDurationVerified(wait, phase.woken, rows, crossCpuClock)};
            });
            return;
        }
        const size_t page = requestedPage.value_or(focus.value_or(0) / groupPageSize * groupPageSize);
        const size_t end = std::min(page + groupPageSize, group.count);
        auto position = lane.spanForPhase(group.firstPhase + page);
        prepareGroupMenu();
        groupMenu->addSection(QStringLiteral("Wait phases in this pixel · %1–%2 of %3")
            .arg(qulonglong(page + 1)).arg(qulonglong(end)).arg(qulonglong(group.count)));
        auto **rows = window->traceDataStore()->rows();
        const QFontMetrics metrics(groupMenu->font());
        QAction *focusedAction = nullptr;
        for (size_t offset = page; offset < end; ++offset) {
            const auto ordinal = group.firstPhase + offset;
            const auto phase = waitPhase(rows, lane.spanAt(position), ordinal > lane.phasesBefore(position));
            if (ordinal + 1 == lane.phasesThrough[position])
                ++position;
            const auto &wait = waits.spans[phase.index];
            const auto rawTitle = waitPhaseTitle(wait, phase.woken);
            auto title = metrics.elidedText(rawTitle, Qt::ElideRight, 300);
            title.replace(QLatin1Char('&'), QStringLiteral("&&"));
            const auto duration = waitPhaseDurationVerified(wait, phase.woken, rows, crossCpuClock) ?
                QStringLiteral("%1 ns").arg(phase.end - phase.start) : QStringLiteral("Unverified");
            auto *action = groupMenu->addAction(QStringLiteral("%1. %2 · %3 · CPU %4")
                .arg(qulonglong(offset + 1)).arg(title, duration).arg(rows[wait.out]->cpu));
            if (focus == offset) {
                action->setCheckable(true);
                action->setChecked(true);
                focusedAction = action;
            }
            action->setToolTip(QStringLiteral("%1\nPhase start: %2 ns").arg(rawTitle, QString::number(phase.start)));
            connect(action, &QAction::triggered, this, [this, phase, revision] {
                if (enabled && indexed && !loading && revision == interactionRevision) {
                    groupMenu->hide();
                    selectTimelineWait(phase.row, {phase.start, phase.end}, waits.spans[phase.index]);
                }
            });
        }
        addGroupPages(page, end, group.count, QStringLiteral("Previous phases"), QStringLiteral("More phases"), revision,
            [this, group, anchor, revision](size_t offset) { showWaitGroup(group, anchor, revision, offset); });
        groupMenu->popup(anchor);
        if (focusedAction)
            groupMenu->setActiveAction(focusedAction);
    }

    static std::optional<size_t> callGroupOffset(const Lane &lane, const std::vector<size_t> *positions, const GroupHit &group, ssize_t row)
    {
        const auto selection = [&](auto begin, auto sliceOf) -> std::optional<size_t> {
            const auto first = begin + group.first;
            const auto end = first + group.count;
            const auto found = std::lower_bound(first, end, row, [&](const auto &item, ssize_t target) {
                return sliceOf(item).end < target;
            });
            if (found == end)
                return std::nullopt;
            const auto &slice = sliceOf(*found);
            return row == slice.entry || row == slice.end ? std::optional<size_t>(found - first) : std::nullopt;
        };
        return positions
            ? selection(positions->cbegin(), [&](size_t index) -> const Slice & { return lane.slices[index]; })
            : selection(lane.slices.cbegin(), [](const Slice &slice) -> const Slice & { return slice; });
    }

    void showGroup(const Lane &lane, GroupHit group, QPoint anchor, quint64 revision, std::optional<size_t> requestedPage = {})
    {
        const int cpuFilter = cpu->currentData().toInt();
        const auto subset = lane.byCpu.constFind(cpuFilter);
        if (cpuFilter >= 0 && subset == lane.byCpu.cend())
            return;
        const auto *positions = cpuFilter < 0 ? nullptr : &subset->positions;
        const auto focus = callGroupOffset(lane, positions, group, selected);
        if (group.count > groupMenuLimit) {
            openGroupList(group.count, false, anchor, revision, focus, [this, lane = &lane, group, positions](size_t offset, GroupListModel::Detail detail) {
                const auto index = group.first + offset;
                const auto &slice = lane->slices[positions ? (*positions)[index] : index];
                return GroupEntry{slice.entry, slice.startTime, slice.endTime, window->traceDataStore()->rows()[slice.entry]->cpu,
                                  detail == GroupListModel::Detail::Full ? symbolFor(slice).name : QString(), std::nullopt};
            });
            return;
        }
        prepareGroupMenu();
        const size_t page = requestedPage.value_or(focus.value_or(0) / groupPageSize * groupPageSize);
        const size_t end = std::min(page + groupPageSize, group.count);
        groupMenu->addSection(QStringLiteral("Calls in this pixel · %1–%2 of %3")
            .arg(qulonglong(page + 1)).arg(qulonglong(end)).arg(qulonglong(group.count)));
        auto **rows = window->traceDataStore()->rows();
        const QFontMetrics metrics(groupMenu->font());
        QAction *focusedAction = nullptr;
        for (size_t index = page; index < end; ++index) {
            const auto &slice = lane.slices[positions ? (*positions)[group.first + index] : group.first + index];
            const auto *entry = rows[slice.entry];
            const auto range = std::make_pair(slice.startTime, slice.endTime);
            const auto &rawName = symbolFor(slice).name;
            auto name = metrics.elidedText(rawName, Qt::ElideRight, 300);
            name.replace(QLatin1Char('&'), QStringLiteral("&&"));
            auto *action = groupMenu->addAction(QStringLiteral("%1. %2 · %3 ns · CPU %4")
                .arg(qulonglong(index + 1)).arg(name, QString::number(range.second - range.first)).arg(entry->cpu));
            if (focus == index) {
                action->setCheckable(true);
                action->setChecked(true);
                focusedAction = action;
            }
            action->setToolTip(QStringLiteral("%1\nEntry timestamp: %2 ns").arg(rawName, QString::number(range.first)));
            connect(action, &QAction::triggered, this, [this, row = slice.entry, range, revision] {
                if (enabled && indexed && !loading && revision == interactionRevision) {
                    groupMenu->hide();
                    selectSlice(row, range);
#ifdef KS_HAS_TRACE_DETAILS
                    window->showTraceDetailsTab(details);
#endif
                }
            });
        }
        addGroupPages(page, end, group.count, QStringLiteral("Previous calls"), QStringLiteral("More calls"), revision,
            [this, lane = &lane, group, anchor, revision](size_t offset) { showGroup(*lane, group, anchor, revision, offset); });
        groupMenu->popup(anchor);
        if (focusedAction)
            groupMenu->setActiveAction(focusedAction);
    }

    bool queueGroupMenu(const Hit &shape, int graphY, QPoint anchor)
    {
        const auto revision = interactionRevision;
        if (const auto *group = std::get_if<WaitGroupHit>(&shape.detail)) {
            QTimer::singleShot(0, this, [this, group = *group, anchor, revision] {
                if (enabled && indexed && !loading && revision == interactionRevision)
                    showWaitGroup(group, anchor, revision);
            });
        } else if (const auto *group = std::get_if<GroupHit>(&shape.detail)) {
            const auto *track = paintedHitLane((graphY - graph->taskExtensionRect().top()) / laneHeight);
            const auto *lane = track ? track->calls : nullptr;
            if (!lane)
                return false;
            QTimer::singleShot(0, this, [this, lane, group = *group, anchor, revision] {
                if (enabled && indexed && !loading && revision == interactionRevision)
                    showGroup(*lane, group, anchor, revision);
            });
        } else {
            return false;
        }
        return true;
    }

    QString tooltip(const Hit &shape) const
    {
        if (const auto *group = std::get_if<WaitGroupHit>(&shape.detail)) {
            const auto message = groupZoomRange(shape) ? QStringLiteral("%1 wait phases · click to zoom in · right-click to browse") :
                                                        QStringLiteral("%1 wait phases · click to choose a phase");
            return message.arg(qulonglong(group->count));
        }
        if (const auto *group = std::get_if<GroupHit>(&shape.detail)) {
            const auto message = groupZoomRange(shape) ? QStringLiteral("%1 calls · click to zoom in · right-click to browse") :
                                                        QStringLiteral("%1 calls · click to choose a call");
            return message.arg(qulonglong(group->count));
        }
        auto **rows = window->traceDataStore()->rows();
        if (const auto *call = std::get_if<CallHit>(&shape.detail)) {
            auto text = QStringLiteral("%1\nDepth %2 · CPU %3 · %4 µs elapsed · %5")
                .arg(symbolFor(*call->slice).name).arg(call->depth).arg(rows[shape.row]->cpu)
                .arg(double(shape.end - shape.start) / 1000, 0, 'f', 3)
                .arg(contextName(call->slice->context, call->slice->contextInferred));
            const auto samples = call->slice->rescheduleSamples;
            if (rescheduleMarkers->isChecked() && samples) {
                const auto endpoints = samples == (EntryReschedule | ReturnReschedule) ? QStringLiteral("entry and return")
                    : samples == EntryReschedule ? QStringLiteral("entry") : QStringLiteral("return");
                text += QStringLiteral("\nReschedule request sampled at %1").arg(endpoints);
            }
            return text;
        }
        const auto &wait = waits.spans[std::get<WaitHit>(shape.detail).index];
        const bool woken = shape.row == wait.wake;
        const auto clock = recordedTextClock(rows[wait.out]->stream_id);
        const bool crossCpuClock = clock.crossCpuWarning.isEmpty();
        const bool totalVerified = waitEndpointsComparable(wait.out, wait.in, rows, crossCpuClock);
        const bool phaseVerified = waitPhaseDurationVerified(wait, woken, rows, crossCpuClock);
        auto text = waitPhaseTitle(wait, woken);
        text += totalVerified ? QStringLiteral("\n%1 µs off-CPU")
            .arg(double(rows[wait.in]->ts - rows[wait.out]->ts) / 1000, 0, 'f', 3)
            : QStringLiteral("\nOff-CPU duration: Unverified");
        if (!woken && wait.state == Blocked) {
            text += QStringLiteral("\nI/O wait: %1").arg(wait.ioWait < 0 ? QStringLiteral("unknown") :
                wait.ioWait ? QStringLiteral("yes") : QStringLiteral("no"));
            if (wait.wake < 0)
                text += QStringLiteral("\nNo wake-up event recorded");
        }
        if (wait.wake >= 0)
            text += phaseVerified ? QStringLiteral("\n%1 µs in this phase").arg(double(shape.end - shape.start) / 1000, 0, 'f', 3)
                                  : QStringLiteral("\nPhase duration: Unverified");
        if (!totalVerified || !phaseVerified)
            text += QLatin1Char('\n') + clock.crossCpuWarning;
        return text;
    }

    const Hit *hit(const QPoint &point, QRect *hoverArea = nullptr) const
    {
        const auto plot = graph->taskExtensionRect();
        if (!plot.contains(point) || point.y() < viewportBodyTop())
            return nullptr;
        const auto relativeY = point.y() - plot.top();
        const QPoint localPoint(point.x(), relativeY);
        const auto offsetInLane = relativeY % laneHeight;
        if (!paintedTrackBand.contains(localPoint) || offsetInLane < 2 || offsetInLane >= laneHeight - 2)
            return nullptr;
        const auto *range = paintedHitLane(relativeY / laneHeight);
        if (!range)
            return nullptr;
        const auto resolve = [&](const Hit &shape, const QRect &area) {
            if (hoverArea)
                *hoverArea = area.translated(0, plot.top());
            return &shape;
        };
        if (range->selectedHit) {
            const auto &shape = range->hits[*range->selectedHit];
            if (shape.rect.contains(localPoint))
                return resolve(shape, shape.rect);
        }
        const auto first = range->hits.cbegin();
        auto after = std::upper_bound(first, range->hits.cend(), point.x(),
            [](int pointX, const Hit &shape) { return pointX < shape.rect.left(); });
        while (after != first) {
            --after;
            if (after->rightmost < point.x())
                break;
            if (after->rect.contains(localPoint))
                return resolve(*after, after->rect);
        }
        return nullptr;
    }

#ifdef KS_HAS_TIMELINE_EVENT_HOVER
    std::optional<QPoint> timelineHoverPoint() const
    {
        if (!graphHoverPoint || (timelineViewport && !timelineViewport->rect().contains(*graphHoverPoint)))
            return {};
        return timelineViewport ? graph->mapFrom(timelineViewport, *graphHoverPoint) : *graphHoverPoint;
    }

    ssize_t nativeHoverEvent(const QPoint &point) const
    {
        auto *histo = graph->model()->histo();
        const int column = point.x() - graph->timePlotLeft();
        if (!histo->data || column < 0 || column >= histo->n_bins)
            return -1;
#ifdef KS_HAS_DENSE_CPU_EVENT_HOVER
        constexpr size_t maxBinRows = KsPlot::Graph::DirectHoverRowLimit;
#else
        constexpr size_t maxBinRows = 64;
#endif
        const size_t count = ksmodel_bin_count(histo, column);
        if (count == 0)
            return -1;
        int streamId, cpuId, taskId;
        if (!graph->getPlotInfo(point, &streamId, &cpuId, &taskId) || (cpuId < 0 && taskId < 0))
            return -1;
        if (count > maxBinRows) {
#ifdef KS_HAS_DENSE_CPU_EVENT_HOVER
            if (cpuId >= 0)
                return graph->denseCpuHoverRow(streamId, cpuId, column);
#endif
            return -1;
        }
        const ssize_t first = ksmodel_first_index_at_bin(histo, column);
        if (first < 0)
            return -1;
        constexpr auto required = KS_GRAPH_VIEW_FILTER_MASK | KS_EVENT_VIEW_FILTER_MASK;
        ssize_t match = -1;
        for (size_t index = 0; index < count; ++index) {
            const auto row = first + ssize_t(index);
            const auto *entry = histo->data[row];
            if (entry->stream_id != streamId || (entry->visible & required) != required ||
                (cpuId >= 0 ? entry->cpu != cpuId : entry->pid != taskId))
                continue;
            if (match >= 0)
                return -1;
            match = row;
        }
        return match;
    }

    void updateTimelineEventHover()
    {
        const auto point = timelineHoverPoint();
        const auto *shape = enabled && indexed && !loading && point ? hit(*point) : nullptr;
        ssize_t row = -1;
        ssize_t call = -1;
        if (shape) {
            if (std::holds_alternative<CallHit>(shape->detail))
                call = row = shape->row;
            else if (std::holds_alternative<WaitHit>(shape->detail))
                row = shape->row;
        } else if (!loading && point) {
            row = nativeHoverEvent(*point);
        }
        setTimelineLinkedHover(row, call);
    }

    void setTimelineLinkedHover(ssize_t row, ssize_t call)
    {
        window->viewPtr()->setTimelineHoveredEvent(row);
        if (std::exchange(timelineLinkedCall, call) != call)
            if (auto *panel = callTreePanel())
                panel->setTimelineHoveredCall(call);
    }

    void clearTimelineEventHover()
    {
        if (graphHoverPoint) {
            graphHoverPoint.reset();
            setTimelineLinkedHover(-1, -1);
        }
    }
#endif

    void showTimelineTooltip(const QPoint &globalPosition, const QString &text, const QRect &area = {})
    {
        timelineTooltip = text;
        QToolTip::showText(globalPosition, timelineTooltip, graph, area);
    }

    void hideTimelineTooltip()
    {
        if (!timelineTooltip.isEmpty() && QToolTip::text() == timelineTooltip)
            QToolTip::hideText();
        timelineTooltip.clear();
    }

    void hideHover()
    {
        hideTimelineTooltip();
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
        clearTimelineEventHover();
#endif
        hoverColumn = -1;
#ifndef KS_HAS_EVENT_POINTER_HOVER
        hoveredEventRow.reset();
#endif
        eventSliceHoverRow = -1;
        callTreeHoverRow = -1;
        eventSliceHighlight->hide();
#ifdef KS_HAS_TRACE_DETAILS
        updateInlineHighlight({});
#endif
        hideHoverLine();
    }

    void hideHoverLine()
    {
        hoverLine->hide();
        if (hoverReadout)
            hoverReadout->hide();
    }

    void updateCallTreeHover()
    {
        const auto *data = window->traceDataStore();
        const auto *histo = graph->model()->histo();
        if (!loading && callTreeHoverRow >= 0 && callTreeHoverRow < data->size() && histo->n_bins > 0 && histo->bin_size > 0) {
            const auto time = data->rows()[callTreeHoverRow]->ts;
            if (time >= histo->min && time <= histo->max) {
                updateHover(graph->timePlotLeft() + timelineColumn(histo, histo->n_bins, time), time);
                updateListSliceHighlight();
                return;
            }
        }
        hoverColumn = -1;
        hideHoverLine();
        eventSliceHighlight->hide();
    }

    void updateHover(int graphX, std::optional<int64_t> eventTime = {})
    {
        const auto *histo = graph->model()->histo();
        const int bin = graphX - graph->timePlotLeft();
        const auto top = graph->markerLineTop();
        if (loading || !window->traceDataStore()->size() || histo->bin_size <= 0 ||
            bin < 0 || bin >= histo->n_bins) {
            hideHover();
            return;
        }
        hoverColumn = graphX;
        const auto position = timelineViewport ? graph->mapTo(timelineViewport, QPoint(graphX, top)) : QPoint(graphX, top);
        hoverLine->setGeometry(QRect(position, QSize(1, std::max(0, graph->QWidget::height() - top))));
        if (hoverLine->isHidden()) {
            hoverLine->raise();
            hoverLine->show();
        }
        if (!hoverReadout || !hoverRuler->isVisible())
            return;
        const auto time = eventTime ? *eventTime : ksmodel_bin_ts(histo, bin);
        if (hoverLabelTime != time) {
            hoverLabelTime = time;
            hoverReadout->setText(traceTimestamp(time));
            hoverReadout->resize(hoverReadout->sizeHint());
        }
        const int width = hoverReadout->width();
        const int plotRight = hoverRuler->mapFromGlobal(graph->mapToGlobal(QPoint(graph->timePlotLeft() + histo->n_bins, 0))).x();
        const int rulerX = plotRight - histo->n_bins + bin;
        const int right = std::min(plotRight, hoverRuler->width());
        if (right < width) {
            hoverReadout->hide();
            return;
        }
        constexpr int gap = 5;
        const int labelX = rulerX + gap + width <= right ? rulerX + gap : rulerX - width - gap;
        hoverReadout->move(qBound(0, labelX, right - width), 1);
        if (hoverReadout->isHidden()) {
            hoverReadout->raise();
            hoverReadout->show();
        }
    }

    template<class Match>
    QRect paintedSliceRect(int lane, int left, const QRect &plot, Match matches) const
    {
        const auto *painted = lane >= 0 && lane < displayedLaneCount() ? paintedHitLane(lane) : nullptr;
        if (!painted)
            return {};
        auto shape = std::lower_bound(painted->hits.cbegin(), painted->hits.cend(), left,
            [](const Hit &candidate, int position) { return candidate.rect.left() < position; });
        for (; shape != painted->hits.cend() && shape->rect.left() == left; ++shape)
            if (matches(*shape, *painted))
                return shape->rect.translated(0, plot.top());
        return {};
    }

    QRect paintedListSliceRect() const
    {
        const auto *data = window->traceDataStore();
        const bool fromCallTree = callTreeHoverRow >= 0;
        const auto row = fromCallTree ? callTreeHoverRow : eventSliceHoverRow;
        if (!enabled || !indexed || loading || row < 0 || row >= data->size())
            return {};
        auto **rows = data->rows();
        const auto *event = rows[row];
        const auto plot = graph->taskExtensionRect();
        const auto *histo = graph->model()->histo();
        if (event->stream_id != stream || plot.isEmpty() || histo->bin_size <= 0 ||
            event->ts < histo->min || event->ts > histo->max)
            return {};
        if (const auto *wait = fromCallTree ? nullptr : waitAtEvent(row)) {
            const auto index = size_t(wait - waits.spans.data());
            const bool woken = isWokenPhase(*wait, row);
            const auto start = rows[woken ? wait->wake : wait->out]->ts;
            const int left = plot.left() + int(ksmodel_time_to_bin(histo, std::clamp(start, histo->min, histo->max)));
            return paintedSliceRect(0, left, plot, [&](const Hit &shape, const HitLane &) {
                if (const auto *phase = std::get_if<WaitHit>(&shape.detail))
                    return phase->index == index && phase->woken == woken;
                const auto *group = std::get_if<WaitGroupHit>(&shape.detail);
                return group && waitGroupOffset(waits.laneForCpu(cpu->currentData().toInt()), *group, index, woken).has_value();
            });
        }
        const auto *call = event->pid == pid ? (fromCallTree ? callAt(calls, row) : callForEvent(row, event)) : nullptr;
        if (!call || call->exit < 0)
            return {};
        const int left = plot.left() + timelineColumn(histo, plot.width(), rows[call->entry]->ts);
        const int lane = callLane(*call);
        if (lane < 0 || lane > levels())
            return {};
        return paintedSliceRect(displayLane(lane, call->entry), left, plot, [&](const Hit &shape, const HitLane &painted) {
            if (std::holds_alternative<CallHit>(shape.detail))
                return shape.row == call->entry;
            const auto *group = std::get_if<GroupHit>(&shape.detail);
            if (!group || !painted.calls)
                return false;
            const auto &lane = *painted.calls;
            const int cpuFilter = cpu->currentData().toInt();
            const auto subset = lane.byCpu.constFind(cpuFilter);
            return (cpuFilter < 0 || subset != lane.byCpu.cend()) &&
                callGroupOffset(lane, cpuFilter < 0 ? nullptr : &subset->positions, *group, call->entry).has_value();
        });
    }

    void updateListSliceHighlight()
    {
        const auto box = paintedListSliceRect();
        const auto *parent = eventSliceHighlight->parentWidget();
        const auto position = timelineViewport ? graph->mapTo(timelineViewport, box.topLeft()) : box.topLeft();
        auto outline = QRect(position, box.size()).adjusted(-1, -1, 1, 1);
#ifdef KS_HAS_PINNED_TRACE_TRACK
        if (graph->hasPinnedTrack())
            outline.setTop(std::max(outline.top(), graph->pinnedTrackBandHeight()));
#endif
        if (box.isEmpty() || !parent->rect().intersects(outline)) {
            eventSliceHighlight->hide();
            return;
        }
        if (eventSliceHighlight->geometry() != outline)
            eventSliceHighlight->setGeometry(outline);
        if (eventSliceHighlight->isHidden()) {
            eventSliceHighlight->raise();
            hoverLine->raise();
            eventSliceHighlight->show();
        }
    }

    bool hasEventPointer() const
    {
#ifdef KS_HAS_EVENT_POINTER_HOVER
        return window->viewPtr()->eventTable()->pointerHoverRow().has_value();
#else
        return eventHoverPoint.has_value();
#endif
    }

    void clearEventPointer()
    {
#ifdef KS_HAS_EVENT_POINTER_HOVER
        window->viewPtr()->eventTable()->clearPointerHover();
#else
        eventHoverPoint.reset();
#endif
    }

    void updateEventHover()
    {
#ifdef KS_HAS_EVENT_POINTER_SOURCE_ROW
        updateEventHoverSourceRow(window->viewPtr()->eventTable()->pointerHoverSourceRow().value_or(-1));
#elif defined(KS_HAS_EVENT_POINTER_HOVER)
        updateEventHoverRow(window->viewPtr()->eventTable()->pointerHoverRow().value_or(-1));
#else
        updateLegacyEventHover();
#endif
    }

#ifndef KS_HAS_EVENT_POINTER_HOVER
    void updateLegacyEventHover(bool pointerMoved = false)
    {
        auto *table = window->viewPtr()->eventTable();
        const int row = eventHoverPoint && eventViewport->rect().contains(*eventHoverPoint) ? table->rowAt(eventHoverPoint->y()) : -1;
        if (pointerMoved && row == hoveredEventRow)
            return;
        updateEventHoverRow(row);
        hoveredEventRow = row;
    }
#endif

    void updateEventHoverRow(int row)
    {
        auto *table = window->viewPtr()->eventTable();
        const auto *proxy = qobject_cast<const QAbstractProxyModel *>(table->model());
        const auto source = proxy && row >= 0 ? proxy->mapToSource(proxy->index(row, 0)) : QModelIndex{};
        updateEventHoverSourceRow(source.row());
    }

    void updateEventHoverSourceRow(int row)
    {
        if (callTreeHoverRow >= 0) {
            if (row < 0)
                return;
            hideHover();
        }
        const auto *histo = graph->model()->histo();
        const auto *data = window->traceDataStore();
        std::optional<int64_t> time;
        if (row >= 0 && row < data->size())
            time = data->rows()[row]->ts;
        if (time && *time >= histo->min && *time <= histo->max && histo->n_bins > 0 && histo->bin_size > 0) {
            updateHover(graph->timePlotLeft() + timelineColumn(histo, histo->n_bins, *time), time);
            eventSliceHoverRow = row;
            updateListSliceHighlight();
        } else {
            hideHover();
        }
    }

#ifdef KS_HAS_TRACE_DETAILS
    static QString rangePickPrompt()
    {
        return QStringLiteral("Drag across the timeline to select a time range. Press Esc to cancel.");
    }

    void cancelRangeDrag()
    {
        rangeDragOrigin.reset();
        if (rangeBand)
            rangeBand->hide();
        if (std::exchange(rangePickArmed, false)) {
            graph->unsetCursor();
            if (window->statusBar()->currentMessage() == rangePickPrompt())
                window->statusBar()->clearMessage();
        }
    }

    bool canPickTimeRange() const
    {
        if (loading || window->graphPtr()->isBusy() || !window->traceDataStore()->size())
            return false;
#ifdef KS_HAS_TRACE_RANGE_EVENTS
        return true;
#else
        return enabled && indexed;
#endif
    }

    void showRangeBand(int first, int last, int top)
    {
        if (!rangeBand) {
            rangeBand = new QRubberBand(QRubberBand::Rectangle, graph);
            rangeBand->setObjectName(QStringLiteral("funcgraph-analysis-range-band"));
        }
        rangeBand->setGeometry(first, top, last - first + 1, graph->height() - top);
        rangeBand->raise();
        rangeBand->show();
    }

#ifdef KS_HAS_TRACE_DETAILS
    void openRangeCallTree(SearchWindow interval, std::optional<int> clockStream, QWidget *origin = nullptr, QWidget *focus = nullptr)
    {
        auto *panel = callTreePanel();
        const auto target = callTreeTarget();
        if (!panel || !target || !indexed || lanes.empty() || window->graphPtr()->isBusy())
            return;
        const auto waitsAvailable = [timeline = QPointer<Timeline>(this), target = *target] {
            if (!timeline || !timeline->tracksAvailable() || timeline->window->graphPtr()->isBusy())
                return false;
            return timeline->stream == target.stream && timeline->pid == target.pid && !timeline->waits.spans.empty();
        };
        panel->setCapturedRange(interval, *target, task->currentText(), clockStream, waitsAvailable,
            [this, panel, waitsAvailable, clockStream](QWidget *button, TraceRange interval) {
                if (!waitsAvailable())
                    return;
                showRangeAnalysis(panel, button);
                rangeAnalysis->analyzeSelection(interval, QStringLiteral("Call Tree range"), fg::RangeAnalysis::Metric::Waits, {}, clockStream);
            });
#ifdef KS_HAS_TRACE_DETAILS_LINK_HISTORY
        if (origin)
            window->showLinkedTraceDetailsTab(origin, panel, focus);
        else
            showDetailsFromTimeline(panel);
#endif
        panel->activate(true);
    }
#endif

    void chooseRangeDestination(SearchWindow interval, int first, int last, int top, const QPoint &anchor, int clockStream)
    {
        if (!rangeActions) {
            rangeActions = new QMenu(graph);
            rangeActions->setObjectName(QStringLiteral("funcgraph-timeline-range-actions"));
            connect(rangeActions, &QMenu::aboutToHide, this, [this] {
                if (rangeBand)
                    rangeBand->hide();
            });
        }
        rangeActions->clear();
        rangeActions->addSection(QStringLiteral("%1 – %2").arg(traceTimestamp(interval.first), traceTimestamp(interval.second)));
        using Metric = fg::RangeAnalysis::Metric;
        const auto clock = clockStream < 0 ? std::nullopt : std::optional{clockStream};
        const auto addAnalysis = [&](const QString &label, Metric metric) {
            rangeActions->addAction(label, this, [this, interval, metric, clock] {
                if (!canPickTimeRange() || !enabled || !indexed)
                    return;
                showRangeAnalysis();
                rangeAnalysis->analyzeSelection(interval, QStringLiteral("Timeline selection"), metric, {}, clock);
            });
        };
#ifdef KS_HAS_TRACE_RANGE_EVENTS
        rangeActions->addAction(QStringLiteral("Browse Events in this range"), this, [this, interval
#ifdef KS_HAS_CLOCK_BOUND_EVENTS_RANGE
            , clockStream
#endif
        ] {
#ifdef KS_HAS_CLOCK_BOUND_EVENTS_RANGE
            window->visitTraceRangeEvents(interval.first, interval.second, nullptr, clockStream);
#else
            window->visitTraceRangeEvents(interval.first, interval.second);
#endif
        });
#endif
        if (enabled && indexed) {
            if (!lanes.empty()) {
                addAnalysis(QStringLiteral("Analyze function calls"), Metric::Calls);
#ifdef KS_HAS_TRACE_DETAILS
                if (callTreePanel())
                    rangeActions->addAction(QStringLiteral("Open range in Call Tree"), this, [this, interval, clock] {
                        openRangeCallTree(interval, clock);
                    });
#endif
            }
            if (!waits.spans.empty())
                addAnalysis(QStringLiteral("Analyze off-CPU waits"), Metric::Waits);
            if (lanes.empty() && waits.spans.empty()) {
                if (hasCpuActivity())
                    addAnalysis(QStringLiteral("Analyze CPU activity"), Metric::CpuActivity);
                else
                    addAnalysis(QStringLiteral("Count event types"), Metric::Events);
            }
        }
        showRangeBand(first, last, top);
        rangeActions->popup(anchor);
    }

    bool handleRangeDrag(QEvent *event)
    {
        const auto *histo = graph->model()->histo();
        const int left = graph->timePlotLeft(), top = graph->markerLineTop();
        const int right = left + histo->n_bins - 1;
        if (event->type() == QEvent::MouseButtonPress) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            const auto point = mouse->pos();
            if (mouse->button() != Qt::LeftButton || (!rangePickArmed && mouse->modifiers() != Qt::ShiftModifier) ||
                !histo->n_bins || !canPickTimeRange() ||
                point.x() < left || point.x() > right || point.y() < top)
                return false;
            press.reset();
            const int clockStream = tracksAvailable() && graph->taskExtensionRect().contains(point) ? stream : -1;
            rangeDragOrigin = RangeDragOrigin{point.x(), clockStream};
            hideHover();
            graph->setFocus(Qt::MouseFocusReason);
            return true;
        }
        if (!rangeDragOrigin && !rangePickArmed)
            return false;
        if (rangeDragOrigin && (event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonRelease)) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            const auto release = std::clamp(mouse->pos().x(), left, right);
            const auto [first, last] = std::minmax({rangeDragOrigin->column, release});
            if (event->type() == QEvent::MouseMove) {
                if (!(mouse->buttons() & Qt::LeftButton)) {
                    cancelRangeDrag();
                    return false;
                }
                showRangeBand(first, last, top);
                return true;
            }
            if (mouse->button() != Qt::LeftButton)
                return false;
            const auto start = ksmodel_bin_ts(histo, first - left);
            const auto end = last == right ? histo->max : ksmodel_bin_ts(histo, last - left);
            const bool valid = last - first >= QApplication::startDragDistance() && end > start;
            const auto clockStream = rangeDragOrigin->clockStream;
            cancelRangeDrag();
            if (valid && canPickTimeRange())
                chooseRangeDestination({start, end}, first, last, top, graph->mapToGlobal(mouse->pos()), clockStream);
            return true;
        }
        if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
            cancelRangeDrag();
            return true;
        }
        if (event->type() == QEvent::FocusOut || event->type() == QEvent::UngrabMouse || event->type() == QEvent::Hide)
            cancelRangeDrag();
        return false;
    }
#endif

    void handleHover(QWidget *surface, QEvent *event)
    {
        if (event->type() == QEvent::MouseMove) {
            if (hasEventPointer() || callTreeHoverRow >= 0) {
                clearEventPointer();
                hideHover();
            }
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->buttons() != Qt::NoButton || (surface == graph && mouse->pos().y() < graph->markerLineTop())) {
                hideHover();
                return;
            }
            const int graphX = surface == graph ? mouse->pos().x() : graph->mapFromGlobal(surface->mapToGlobal(mouse->pos())).x();
#ifdef KS_HAS_TRACE_DETAILS
            updateInlineHighlight(surface == graph ? std::optional{mouse->pos()} : std::nullopt);
#endif
            if (hoverColumn != graphX)
                updateHover(graphX);
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
            if (surface == graph && hoverColumn >= 0) {
                graphHoverPoint = timelineViewport ? graph->mapTo(timelineViewport, mouse->pos()) : mouse->pos();
                updateTimelineEventHover();
            } else {
                clearTimelineEventHover();
            }
#endif
        } else if (callTreeHoverRow >= 0) {
            if (event->type() == QEvent::Move || event->type() == QEvent::Resize || event->type() == QEvent::Show)
                updateCallTreeHover();
            else if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::ContextMenu)
                hideHover();
        } else if (hasEventPointer()) {
            if (event->type() == QEvent::Move || event->type() == QEvent::Resize || event->type() == QEvent::Show)
                updateEventHover();
        } else if (event->type() == QEvent::Move && surface == graph) {
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
            if (graphHoverPoint)
                updateTimelineEventHover();
#endif
#ifdef KS_HAS_TRACE_DETAILS
            updateInlineHighlight({});
#endif
            if (hoverColumn >= 0)
                updateHover(hoverColumn);
#ifdef KS_HAS_TRACE_DETAILS
        } else if (surface == graph && hoveredInlineFrame &&
                   (event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange)) {
            inlineHighlight->update();
#endif
        } else if (event->type() == QEvent::Leave || event->type() == QEvent::Hide || event->type() == QEvent::Resize ||
                   event->type() == QEvent::MouseButtonPress || event->type() == QEvent::ContextMenu) {
            hideHover();
        }
    }

    void selectCallEndpoint(ssize_t row, ssize_t entry, std::pair<int64_t, int64_t> range)
    {
        selected = row;
        if (!lastInspection || lastInspection->wait || lastInspection->intervalRow != entry) {
            presentInspection(row, entry, range, nullptr, false, false);
            return;
        }
        picked = range;
        lastInspection->eventRow = row;
        focusCallTree(entry, row);
#ifdef KS_HAS_TRACE_DETAILS
        updateInspectionFilterHint();
#endif
    }

    void selectSlice(ssize_t entry, std::pair<int64_t, int64_t> range)
    {
        const auto *call = callAt(calls, entry);
        const auto original = originalSelectedEvent(window);
        const bool linked = picked && lastInspection && !lastInspection->wait && lastInspection->intervalRow == entry &&
            lastInspection->eventRow == original;
        const auto row = linked || (call && call->exit >= 0 && call->exit == original) ? original : entry;
#ifdef KS_HAS_VIEWPORT_NEUTRAL_SELECTION
        if (linked && selected == row && !selectionCleared && *picked == range) {
            auto *events = window->viewPtr();
            if (events->isVisible())
                events->revealRow(row);
            return;
        }
#endif
        publishEventSelection(row, false);
        selectCallEndpoint(row, entry, range);
        if (!(window->traceDataStore()->rows()[row]->visible & KS_TEXT_VIEW_FILTER_MASK))
            window->statusBar()->showMessage(QStringLiteral("The event list filter hides this row."), 5000);
    }

    void selectTimelineWait(ssize_t row, std::pair<int64_t, int64_t> range, const Wait &wait, bool activate = true)
    {
        revealCall(row, -1, range, &wait, false, activate, false);
    }

    void revealCall(ssize_t row, ssize_t callRow, std::pair<int64_t, int64_t> range, const Wait *wait = nullptr,
                    bool fromStack = false, bool activate = true, bool moveViewport = true, const WaitReading &reading = {})
    {
        publishEventSelection(row, moveViewport);
        presentInspection(row, callRow, range, wait, fromStack, activate, reading);
        if (!(window->traceDataStore()->rows()[row]->visible & KS_TEXT_VIEW_FILTER_MASK))
            window->statusBar()->showMessage(QString::fromLatin1("The event list filter hides this row."), 5000);
    }

    void publishEventSelection(ssize_t row, bool moveViewport)
    {
        QScopedValueRollback<bool> publishing(publishingSelection, true);
        if (moveViewport)
            window->revealTraceRow(row);
        else
            selectOriginalEvent(window, row);
    }

    void presentInspection(ssize_t row, ssize_t callRow, std::pair<int64_t, int64_t> range, const Wait *wait,
                           [[maybe_unused]] bool fromStack, [[maybe_unused]] bool activate, [[maybe_unused]] const WaitReading &reading = {})
    {
        const auto *switchOut = wait ? callContainingRow(wait->out) : nullptr;
        if (wait)
            callRow = switchOut ? switchOut->entry : -1;
        picked = range;
        if (wait || callRow >= 0)
            lastInspection = Inspection{row, wait ? wait->out : callRow, wait != nullptr, range};
#ifdef KS_HAS_TRACE_DETAILS
        if (!fromStack)
            clearDetourReturn();
        if (wait)
            details->inspectWait(*wait, row, task->currentText(), describeWaitCalls(*wait, switchOut), activate, reading);
        else if (callRow >= 0)
            details->inspect(calls, callRow, fromStack, activate, {}, showInlineFrames->isChecked());
        else
            details->clear();
        updateInspectionFilterHint();
#endif
        if (wait || callRow >= 0)
            focusCallTree(callRow, row);
    }

    CallTree *callTreePanel() const
    {
        return static_cast<CallTree *>(window->findChild<CallTreePanel *>(QString::fromLatin1(dockName)));
    }

    void notifyCallTreeContext() const
    {
        if (auto *panel = callTreePanel())
            panel->timelineContextChanged();
    }

    void focusCallTree(ssize_t callRow, ssize_t eventRow)
    {
        if (auto *panel = callTreePanel())
            panel->focusRow(callRow, eventRow);
    }

#ifdef KS_HAS_TRACE_DETAILS
    void showInspectedCallTree(QWidget *focus)
    {
        auto *panel = callTreePanel();
        if (!panel || !enabled || !indexed || loading || !lastInspection || lastInspection->wait || window->graphPtr()->isBusy())
            return;
        const auto inspection = *lastInspection;
        const auto *call = callAt(calls, inspection.intervalRow);
        if (!call || call->exit < 0)
            return;
        panel->clearCapturedRange();
        if (originalSelectedEvent(window) != inspection.eventRow)
            publishEventSelection(inspection.eventRow, false);
        panel->focusRow(call->entry, inspection.eventRow);
#ifdef KS_HAS_TRACE_DETAILS_LINK_HISTORY
        window->showLinkedTraceDetailsTab(details, panel, focus, inspection.eventRow);
#endif
        panel->activate(true);
#if defined(KS_HAS_TRACE_DETAILS_NAVIGATION) && !defined(KS_HAS_TRACE_DETAILS_LINK_HISTORY)
        window->offerReturnToTraceDetails(details, panel, focus);
#endif
    }

    void analyzeInspectedInterval(QWidget *focus)
    {
        if (!enabled || !indexed || loading || !lastInspection || window->graphPtr()->isBusy())
            return;
        const auto inspection = *lastInspection;
        using Metric = fg::RangeAnalysis::Metric;
        showRangeAnalysis(details, focus);
        rangeAnalysis->analyzeSelection(inspection.range, inspection.wait ? QStringLiteral("Selected wait phase")
                                                                           : QStringLiteral("Selected call"),
                                        inspection.wait ? Metric::Waits : Metric::Calls, {}, stream);
    }

    void analyzeResumeCpu(const ResumeCpuPhase &phase, const QString &scope, QWidget *focus = nullptr)
    {
        showRangeAnalysis(focus ? details : nullptr, focus);
        rangeAnalysis->analyzeSelection(phase.interval, scope, fg::RangeAnalysis::Metric::CpuActivity, phase.cpu, stream);
    }

    void analyzeInspectedResumeCpu(QWidget *focus)
    {
        if (!enabled || !indexed || loading || !lastInspection || !lastInspection->wait || window->graphPtr()->isBusy())
            return;
        const auto *wait = waitAt(lastInspection->intervalRow);
        if (const auto phase = wait ? resumeCpuPhase(*wait, isWokenPhase(*wait, lastInspection->eventRow),
                                                      window->traceDataStore()->rows()) : std::nullopt)
            analyzeResumeCpu(*phase, QStringLiteral("Selected wait phase"), focus);
    }

    bool selectWaitPhase(bool woken)
    {
        if (!enabled || !indexed || loading || !lastInspection || !lastInspection->wait || window->graphPtr()->isBusy())
            return false;
        const auto *wait = waitAt(lastInspection->intervalRow);
        if (!wait || wait->wake < 0)
            return false;
        const auto current = lastInspection->eventRow;
        if (woken == isWokenPhase(*wait, current))
            return true;
        auto **rows = window->traceDataStore()->rows();
        const auto range = waitPhaseInterval(*wait, woken, rows);
        const auto row = woken ? wait->wake : wait->reason >= 0 ? wait->reason : wait->out;
        if (!details->inspectAdjacentWaitPhase(*wait, row))
            return false;
        lastInspection = Inspection{row, wait->out, true, range};
        picked = range;
        selected = row;
        updateInspectionFilterHint();
        graph->update();
        return true;
    }

    bool canInspectWakeCall(const Wait &wait) const
    {
#ifdef KS_HAS_EVENT_MENU_EXTENSION
        if (wait.waking < 0 || wait.wakingPid <= 0 || !catalogReady)
            return false;
        const int target = task->rowForTask(qMakePair(stream, wait.wakingPid));
        return target >= 0 && size_t(target) < taskRows.size() && taskRows[target].graphReturns;
#else
        return false;
#endif
    }

    WaitCallLinks describeWaitCalls(const Wait &wait, const Call *switchOut) const
    {
        WaitCallLinks links;
        if (switchOut) {
            links.switchOut = switchOut->entry;
            const auto *symbol = symbols.find(switchOut->address);
            links.switchOutName = symbol ? symbol->label : QStringLiteral("0x%1").arg(switchOut->address, 0, 16);
        }
        if (canInspectWakeCall(wait))
            links.wakeRequest = wait.waking;
        return links;
    }

#ifdef KS_HAS_EVENT_MENU_EXTENSION
    int attributedWakeTarget(ssize_t row, const CatalogStream &source) const
    {
        const auto *entry = window->traceDataStore()->rows()[row];
        if (entry->stream_id != stream || entry->pid != pid || !source.sched.waking.matches(entry->event_id))
            return 0;
#ifdef KS_FTRACE_TEXT_FORMAT
        if (source.events.text) {
            kshark_text_sched sched{};
            return kshark_text_read_sched(source.events.stream, entry, &sched) && sched.context == KS_TEXT_CONTEXT_TASK
                ? std::max(0, sched.target_pid) : 0;
        }
#endif
        auto *tep = source.events.tep;
        if (!tep)
            return 0;
        InputLock lock(source.events.stream->input_mutex);
        const auto record = readExactRecordLocked(source.events.stream, entry);
        auto *event = tep_find_event(tep, entry->event_id);
        unsigned long long flags, emitter, target;
        if (!record || !event || tep_data_type(tep, record.get()) != entry->event_id ||
            !field(tep_find_common_field(event, "common_flags"), record.get(), flags) || flags > 0xff ||
            (flags & (nmiFlag | hardIrqFlag | softIrqFlag)) ||
            !field(tep_find_common_field(event, "common_pid"), record.get(), emitter) || emitter != unsigned(pid) ||
            !field(event, record.get(), "pid", target) || target > unsigned(std::numeric_limits<int>::max()))
            return 0;
        return int(target);
    }
#endif

    WakeRequestLinks callWakeRequests([[maybe_unused]] ssize_t entryRow, [[maybe_unused]] ssize_t after) const
    {
        WakeRequestLinks links;
#ifdef KS_HAS_EVENT_MENU_EXTENSION
        if (!indexed || loading || !catalogReady)
            return links;
        const auto *call = callAt(calls, entryRow);
        const auto source = catalogStreams.find(stream);
        const auto taskIndex = task->rowForTask(qMakePair(stream, pid));
        if (!call || call->exit < 0 || source == catalogStreams.end() || taskIndex < 0 || size_t(taskIndex) >= taskRows.size())
            return links;
        auto **rows = window->traceDataStore()->rows();
        const auto &requests = taskRows[taskIndex].wakeRequests;
        auto next = std::upper_bound(requests.begin(), requests.end(), std::max(after, call->entry));
        const bool folded = call->entry == call->exit;
        const auto endTime = callEndTime(*call, rows);
        const auto end = folded ? std::lower_bound(next, requests.end(), endTime,
            [rows](ssize_t row, int64_t time) { return rows[row]->ts < time; }) : std::lower_bound(next, requests.end(), call->exit);
        constexpr int maxCandidates = 64, maxLinks = 16;
        int checked = 0;
        for (; next != end && checked < maxCandidates && links.rows.size() < maxLinks; ++next, ++checked) {
            if (folded && rows[*next]->cpu != rows[call->entry]->cpu)
                continue;
            const int target = attributedWakeTarget(*next, source->second);
            if (target > 0)
                links.rows.emplace_back(*next, target);
        }
        if (next != end)
            links.nextAfter = *std::prev(next);
#endif
        return links;
    }

    void inspectWakeWait([[maybe_unused]] ssize_t row)
    {
#ifdef KS_HAS_EVENT_MENU_EXTENSION
        if (!enabled || !indexed || loading || !lastInspection || lastInspection->wait || window->graphPtr()->isBusy())
            return;
        const auto *data = window->traceDataStore();
        const auto *call = callAt(calls, lastInspection->intervalRow);
        const auto source = catalogStreams.find(stream);
        if (!call || call->exit < 0 || row <= call->entry || row >= data->size() || source == catalogStreams.end())
            return;
        auto **rows = data->rows();
        if (call->entry == call->exit ? rows[row]->cpu != rows[call->entry]->cpu || rows[row]->ts >= callEndTime(*call, rows)
                                      : row >= call->exit)
            return;
        const int target = attributedWakeTarget(row, source->second);
        if (target <= 0)
            return;
        if (task->rowForTask(qMakePair(stream, target)) < 0) {
            window->statusBar()->showMessage(QStringLiteral("No recorded wait for the wake request's target task."), 5000);
            return;
        }
        auto inspection = *lastInspection;
        if (selected >= 0 && sameInspectedPhase(selected))
            inspection.eventRow = selected;
        EventInspection event{row, target, true, false, {}, {}, EventIntent::WakeWait};
        event.detourOrigin = captureDetour(inspection, target != pid);
        event.eventsSelectionAtRequest = originalSelectedEvent(window);
        open(stream, target, event, TaskTarget::Exact);
#endif
    }

    InspectionDetour captureDetour(const Inspection &inspection, bool crossTask) const
    {
        return std::make_shared<InspectionReturn>(InspectionReturn{inspection, currentViewPosition(), qMakePair(stream, pid),
            details->readingPosition(inspection.wait), crossTask ? viewOrigin : std::nullopt, detourReturn});
    }

    void setDetourReturn(InspectionDetour origin)
    {
        if (detourReturn == origin)
            return;
        detourReturn = std::move(origin);
        details->setDetourReturn(detourReturn ? std::optional(detourReturn->inspection.wait) : std::nullopt);
    }

    void clearDetourReturn()
    {
        setDetourReturn({});
    }

    void inspectWaitCall(ssize_t row, bool wakeRequest)
    {
        if (!enabled || !indexed || loading || !lastInspection || !lastInspection->wait || window->graphPtr()->isBusy())
            return;
        auto inspection = *lastInspection;
        if (selected >= 0 && sameInspectedPhase(selected))
            inspection.eventRow = selected;
        if (wakeRequest) {
#ifdef KS_HAS_EVENT_MENU_EXTENSION
            const auto *wait = waitAt(inspection.intervalRow);
            if (!wait || wait->waking != row || !canInspectWakeCall(*wait))
                return;
            EventInspection event{row, wait->wakingPid, false, false, {}, {}, EventIntent::WakeCall};
            event.detourOrigin = captureDetour(inspection, wait->wakingPid != pid);
            event.eventsSelectionAtRequest = originalSelectedEvent(window);
            open(stream, wait->wakingPid, event, TaskTarget::Exact);
#endif
            return;
        }
        const auto *call = callContainingRow(inspection.intervalRow);
        if (!call || call->entry != row)
            return;
        const auto origin = captureDetour(inspection, false);
        if (revealFunction(*call, row, CallReveal::WaitContext))
            setDetourReturn(origin);
    }

    void returnFromDetour(bool focus)
    {
        if (!enabled || !indexed || loading || !detourReturn || window->graphPtr()->isBusy())
            return;
        restoreDetour(detourReturn, focus);
    }

    void restoreDetour(InspectionDetour origin, bool focus)
    {
        if (!isCurrent(origin->task.first, origin->task.second)) {
#ifdef KS_HAS_EVENT_MENU_EXTENSION
            EventInspection event{origin->inspection.eventRow, origin->task.second, origin->inspection.wait, false, {}, {}, EventIntent::RestoreDetour};
            event.detourOrigin = origin;
            event.eventsSelectionAtRequest = originalSelectedEvent(window);
            if (focus)
                event.focus = details;
            open(origin->task.first, origin->task.second, event, TaskTarget::Exact);
#endif
            return;
        }
        const auto &inspection = origin->inspection;
        if (inspection.wait) {
            const auto *wait = waitAt(inspection.intervalRow);
            if (!wait)
                return;
            revealCall(inspection.eventRow, -1, inspection.range, wait, false, true, false, origin->reading.wait);
            details->restoreWaitSummary(origin->reading.wait.summary.value_or(0), focus);
        } else {
            const auto *call = callAt(calls, inspection.intervalRow);
            if (!call || call->exit < 0)
                return;
            clearDetourReturn();
            publishEventSelection(inspection.eventRow, false);
            restoreInspection(inspection, origin->reading);
            focusCallTree(call->entry, inspection.eventRow);
            if (focus)
                details->focusInspection();
        }
        restoreViewPosition(origin->view);
        if (origin->viewHistory)
            setViewHistory(origin->viewHistory);
        setDetourReturn(origin->previous);
    }

    CallLanes::const_iterator laneAtDepth(int recordedDepth) const
    {
        const auto found = std::lower_bound(lanes.cbegin(), lanes.cend(), recordedDepth,
            [](const auto &lane, int target) { return lane.first < target; });
        return found != lanes.cend() && found->first == recordedDepth ? found : lanes.cend();
    }

    int callLane(const Call &call) const
    {
        const auto found = laneAtDepth(call.depth);
        return found == lanes.cend() ? -1 : int(found - lanes.cbegin()) + 1;
    }

    struct InspectionTrack {
        int lane, cpu, depth, display;
    };

    std::optional<InspectionTrack> inspectionTrack() const
    {
        if (!enabled || !indexed || loading || !lastInspection)
            return {};
        const auto &inspection = *lastInspection;
        const auto *entry = window->traceDataStore()->rows()[inspection.intervalRow];
        if (inspection.wait)
            return InspectionTrack{0, entry->cpu, 0, 0};
        const auto *call = callAt(calls, inspection.intervalRow);
        if (!call)
            return {};
        const auto lane = callLane(*call);
        if (lane < 0)
            return {};
        return InspectionTrack{lane, entry->cpu, call->depth, displayLane(lane, call->entry)};
    }

    std::optional<int> inspectionLaneTop() const
    {
#ifdef KS_HAS_TASK_EXTENSION_GEOMETRY
        if (picked && !window->graphPtr()->isBusy()) {
            const auto *histo = graph->model()->histo();
            if (picked->first <= histo->max && picked->second >= histo->min) {
                if (const auto track = inspectionTrack(); track && laneMatchesFilters(track->lane, track->cpu)) {
                    if (const int top = graph->taskExtensionTop(); top >= 0)
                        return top + track->display * laneHeight;
                }
            }
        }
#endif
        return {};
    }

    void anchorInspectionOnResize(const QResizeEvent &resize)
    {
        const int height = resize.size().height();
        const int previousHeight = resize.oldSize().height();
        if (!timelineScroll || timelineScroll->isSliderDown() || height >= previousHeight || height < laneHeight)
            return;
        const int scroll = timelineScroll->value();
        if (const auto lane = inspectionLaneTop(); lane && *lane >= scroll &&
            *lane + laneHeight <= scroll + previousHeight && *lane + laneHeight > scroll + height) {
            viewportAnchoredLane = lane;
        }
    }

    bool cpuHides(const InspectionTrack &track) const
    {
        const auto filter = cpu->currentData().toInt();
        return filter >= 0 && filter != track.cpu;
    }

    bool selectionOutsideTimeWindow() const
    {
        const auto *histo = graph->model()->histo();
        return picked && (picked->first > histo->max || picked->second < histo->min);
    }

    bool selectionIsOffscreen() const
    {
        const auto track = picked && !window->graphPtr()->isBusy() ? inspectionTrack() : std::nullopt;
        if (!track || !laneMatchesFilters(track->lane, track->cpu))
            return false;
        if (selectionOutsideTimeWindow())
            return true;
#ifdef KS_HAS_TASK_EXTENSION_GEOMETRY
        const auto plot = graph->taskExtensionRect();
        if (timelineViewport && !plot.isEmpty()) {
            const int lane = plot.top() + track->display * laneHeight;
            const int viewport = viewportTop();
            return lane >= viewport + timelineViewport->height() || lane + laneHeight <= viewportBodyTop();
        }
#endif
        return false;
    }

    void updateOffscreenSelection()
    {
        const bool show = selectionIsOffscreen();
        if (show == centerOffscreenSelection->isHidden())
            centerOffscreenSelection->setVisible(show);
    }

    void updateInspectionFilterHint()
    {
        QStringList hidden;
        if (const auto track = inspectionTrack()) {
            if (cpuHides(*track))
                hidden << QStringLiteral("CPU %1").arg(track->cpu);
            if (track->lane > levels())
                hidden << QStringLiteral("depth %1").arg(track->depth);
        }
        const auto hint = hidden.isEmpty() ? QString() :
            QStringLiteral("Timeline filters exclude: %1").arg(hidden.join(QStringLiteral(" · ")));
        details->setFilterHint(hint);
        const bool offerReveal = picked && !hint.isEmpty();
        if (offerReveal) {
            revealHiddenSelection->setToolTip(hint + QStringLiteral("\nAdjust filters and locate this selection"));
            revealHiddenSelection->setAccessibleDescription(hint);
        }
        revealHiddenSelection->setVisible(offerReveal);
        updateOffscreenSelection();
    }

    bool revealTrackFilters(int lane, int entryCpu, QWidget *focus = nullptr)
    {
        if (lane < 0)
            return false;
        const int currentCpu = cpu->currentData().toInt();
        const bool changeCpu = currentCpu >= 0 && currentCpu != entryCpu;
        int cpuIndex = changeCpu ? cpu->findData(entryCpu) : -1;
        if (changeCpu && cpuIndex < 0)
            cpuIndex = cpu->findData(-1);
        int depthIndex = -1;
        if (lane > levels()) {
            depthIndex = depth->findData(allLevels);
            for (int index = 0; index < depth->count(); ++index) {
                const int count = depth->itemData(index).toInt();
                if (count >= lane) {
                    depthIndex = index;
                    break;
                }
            }
        }
        if (cpuIndex >= 0 || depthIndex >= 0) {
            ViewFilters filters;
            if (cpuIndex >= 0)
                filters.cpuId = currentCpu;
            if (depthIndex >= 0)
                filters.depthLimit = depth->currentData().toInt();
            rememberViewJump(currentViewPosition(), filters, focus);
            setViewFilters(cpuIndex, depthIndex);
        }
        return laneMatchesFilters(lane, entryCpu);
    }

    void showFilteredInspection()
    {
        const auto track = inspectionTrack();
        if (track && !window->graphPtr()->isBusy() && revealTrackFilters(track->lane, track->cpu))
            focusInspection(InspectionFocus::Locate);
    }

    bool centerInspectionRange(SearchWindow range, ViewPosition origin)
    {
        const auto *data = window->traceDataStore();
        if (!data->size() || !graph->model()->histo()->n_bins)
            return false;
        const auto first = data->rows()[0]->ts;
        const auto last = data->rows()[data->size() - 1]->ts;
        const auto extent = uint64_t(last) - uint64_t(first);
        const auto span = uint64_t(origin.first.second) - uint64_t(origin.first.first);
        if (!span || extent > uint64_t(std::numeric_limits<int64_t>::max()))
            return false;
        if (span >= extent)
            return true;
        const auto start = std::clamp(range.first, first, last) - first;
        const auto end = std::clamp(range.second, first, last) - first;
        const auto midpoint = start + (end - start) / 2;
        const auto width = int64_t(span);
        const auto left = first + std::clamp(midpoint - width / 2, int64_t(0), int64_t(extent) - width);
        return restoreViewPosition({{left, left + width}, origin.second});
    }

    enum class InspectionFocus { TimelineFit, DetailsFit, Locate, Center, RevealOffscreen };

    bool focusInspection(InspectionFocus mode)
    {
        const auto track = inspectionTrack();
        const bool center = mode == InspectionFocus::Center || mode == InspectionFocus::RevealOffscreen;
        if (!track || ((center || mode == InspectionFocus::TimelineFit) && !picked) || window->graphPtr()->isBusy())
            return false;
        const auto &inspection = *lastInspection;
        const auto *filterMessage = inspection.wait ? "The CPU filter hides this wait in the timeline."
                                                    : "The timeline CPU or depth filter hides this call.";
        if (!laneMatchesFilters(track->lane, track->cpu)) {
            window->statusBar()->showMessage(QString::fromLatin1(filterMessage), 5000);
            return true;
        }
        if (window->statusBar()->currentMessage() == QLatin1String(filterMessage))
            window->statusBar()->clearMessage();
        const auto origin = currentViewPosition();
        if (mode == InspectionFocus::Locate) {
            fitIfNeeded(inspection.range);
            picked = inspection.range;
            selected = inspection.eventRow;
            graph->setFocus(Qt::OtherFocusReason);
        } else if (center) {
            if ((mode == InspectionFocus::Center || selectionOutsideTimeWindow()) &&
                !centerInspectionRange(inspection.range, origin))
                return false;
            graph->setFocus(Qt::OtherFocusReason);
        } else if (!graph->zoomToTimeRange(inspection.range.first, inspection.range.second)) {
            return false;
        }
        window->graphPtr()->scrollToTaskExtensionLane(displayLane(track->lane, inspection.intervalRow) * laneHeight + laneHeight / 2);
        rememberViewJump(origin);
        graph->update();
        return true;
    }

    bool revealStackFrame(ssize_t entry, ssize_t event)
    {
        if (!enabled || !indexed || loading || window->graphPtr()->isBusy())
            return false;
        const auto *call = callAt(calls, entry);
        return call && (event == call->entry || event == call->exit) && revealFunction(*call, event, CallReveal::Stack);
    }

    const Call *adjacentCallInLane(const Call &current, bool previous) const
    {
        const auto found = laneAtDepth(current.depth);
        if (found == lanes.cend() || found - lanes.cbegin() >= levels())
            return nullptr;
        const auto &lane = found->second;
        const auto adjacent = [&](const auto &ordered, auto sliceOf) -> const Call * {
            auto position = std::lower_bound(ordered.cbegin(), ordered.cend(), current.entry,
                [&](const auto &item, ssize_t entry) { return sliceOf(item).entry < entry; });
            if (position == ordered.cend() || sliceOf(*position).entry != current.entry)
                return nullptr;
            if (previous) {
                if (position == ordered.cbegin())
                    return nullptr;
                --position;
            } else if (++position == ordered.cend()) {
                return nullptr;
            }
            return callAt(calls, sliceOf(*position).entry);
        };
        const int cpuFilter = cpu->currentData().toInt();
        if (cpuFilter < 0)
            return adjacent(lane.slices, [](const Slice &slice) -> const Slice & { return slice; });
        const auto subset = lane.byCpu.constFind(cpuFilter);
        return subset == lane.byCpu.cend() ? nullptr :
            adjacent(subset->positions, [&](size_t index) -> const Slice & { return lane.slices[index]; });
    }

    const Call *relatedCall(const Call &current, CallDirection direction) const
    {
        if (direction == CallDirection::PreviousInLane || direction == CallDirection::NextInLane)
            return adjacentCallInLane(current, direction == CallDirection::PreviousInLane);
        const auto currentIndex = int(&current - calls.calls.data());
        if (direction == CallDirection::Parent) {
            if (current.parent < 0)
                return nullptr;
            const auto &parent = calls.calls[current.parent];
            auto **rows = window->traceDataStore()->rows();
            return parent.exit > current.exit && rows[parent.exit]->ts >= rows[parent.entry]->ts ? &parent : nullptr;
        }
        const bool child = direction == CallDirection::Child;
        if (!child && current.parent < 0) {
            const auto &roots = calls.completeRoots;
            const auto position = std::lower_bound(roots.begin(), roots.end(), currentIndex);
            if (position == roots.end() || *position != currentIndex)
                return nullptr;
            if (direction == CallDirection::Previous)
                return position == roots.begin() ? nullptr : &calls.calls[*std::prev(position)];
            const auto next = std::next(position);
            return next == roots.end() ? nullptr : &calls.calls[*next];
        }
        if (child && current.depth == std::numeric_limits<int>::max())
            return nullptr;
        const auto lane = laneAtDepth(current.depth + int(child));
        if (lane == lanes.cend())
            return nullptr;
        const auto &slices = lane->second.slices;
        auto position = std::lower_bound(slices.begin(), slices.end(), current.entry,
            [](const Slice &slice, ssize_t entry) { return slice.entry < entry; });
        if (!child) {
            if (position == slices.end() || position->entry != current.entry)
                return nullptr;
            if (direction == CallDirection::Previous) {
                if (position == slices.begin())
                    return nullptr;
                --position;
            } else {
                ++position;
            }
        }
        if (position == slices.end())
            return nullptr;
        const auto *target = callAt(calls, position->entry);
        return target && target->parent == (child ? currentIndex : current.parent) ? target : nullptr;
    }

    bool goToRelatedCall(ssize_t row)
    {
        if (row < 0 || !enabled || !indexed || loading || window->graphPtr()->isBusy())
            return false;
        const auto *target = callAt(calls, row);
        return target && revealFunction(*target, row, CallReveal::Related);
    }

    enum class CallReveal { Stack, Inspect, InspectFromTree, WaitContext, Related, Tree };

    bool revealFunction(const Call &call, ssize_t row, CallReveal mode, bool activateDetails = true)
    {
        if (call.exit < 0)
            return false;
        auto **rows = window->traceDataStore()->rows();
        const auto start = rows[call.entry]->ts, end = callEndTime(call, rows);
        const auto lane = callLane(call);
        if (end < start || lane < 0)
            return false;
        if (mode == CallReveal::Inspect || mode == CallReveal::Tree) {
            revealCall(row, call.entry, {start, end}, nullptr, false, mode == CallReveal::Inspect && activateDetails, false);
            return true;
        }
        const auto origin = currentViewPosition();
        const auto visible = laneMatchesFilters(lane, rows[call.entry]->cpu);
        const bool related = mode == CallReveal::Related;
        const bool focusSlice = mode != CallReveal::Stack && !related;
        if (focusSlice && visible)
            fitIfNeeded({start, end});
        const auto *histo = graph->model()->histo();
        const bool outside = end < histo->min || start > histo->max;
        const bool moveViewport = mode != CallReveal::InspectFromTree && (focusSlice || (outside && (!related || visible)));
        revealCall(row, call.entry, std::make_pair(start, end), nullptr, mode == CallReveal::Stack,
                   activateDetails && !related, moveViewport);
        if (visible)
            window->graphPtr()->scrollToTaskExtensionLane(displayLane(lane, call.entry) * laneHeight + laneHeight / 2);
        else
            window->statusBar()->showMessage(QString::fromLatin1("The timeline CPU or depth filter hides this call."), 5000);
        if (visible && (related || (focusSlice && mode != CallReveal::WaitContext)))
            rememberViewJump(origin);
        return true;
    }
#endif

    void refreshEventInspector()
    {
#if defined(KS_HAS_TRACE_DETAILS) && defined(KS_HAS_EVENT_MENU_EXTENSION) && defined(KS_HAS_EVENT_TOOLBAR_EXTENSION)
        updateEventInspector();
#endif
    }

#ifdef KS_HAS_TRACE_DETAILS
    void resetEventInspector()
    {
#ifdef KS_HAS_EVENT_MENU_EXTENSION
        inspectionTypes.clear();
#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
        updateEventInspector();
#endif
#endif
    }

#ifdef KS_HAS_EVENT_MENU_EXTENSION
    enum class InspectionKind { None, Call, Wait, Switch };
    enum class ContextLookup { DefaultAction, Menu };
    struct InspectionTypes {
        int entry, retaddr, exit;
        SchedulingEvents sched;
        bool supportsEnclosingCalls;
    };
    struct InspectionChoices { InspectionKind kind; int previous = 0, next = 0; };
    enum class PairedEventIntent { OtherEndpoint, CallInterval };
    struct PairedEventNavigation {
        CallEndpointLookup scan;
        PairedEventIntent intent;
        ssize_t originalSelection;
        quint64 revision, request;
        QPointer<QDialog> reader;
        bool fromFields;
#ifdef KS_HAS_EVENT_FIELDS_INSPECTION_STATUS
        quint64 fieldsRevision;
#endif
    };

    const kshark_entry *inspectableEntry(ssize_t row) const
    {
        const auto *data = window->traceDataStore();
        if (loading || row < 0 || row >= data->size())
            return nullptr;
        const auto *entry = data->rows()[row];
        return entry->event_id >= 0 ? entry : nullptr;
    }

    InspectionKind inspectionKind(const kshark_entry *entry)
    {
        if (!entry)
            return InspectionKind::None;
        kshark_context *context = nullptr;
        auto types = inspectionTypes.constFind(entry->stream_id);
        if (types == inspectionTypes.cend()) {
            if (!kshark_instance(&context))
                return InspectionKind::None;
            const auto events = streamEvents(context, entry->stream_id);
            const bool supportsEnclosingCalls = (events.entry >= 0 || events.retaddrEntry >= 0) &&
                (events.exit >= 0 || events.text);
            types = inspectionTypes.insert(entry->stream_id, {events.entry, events.retaddrEntry, events.exit,
                                                               schedulingEvents(events), supportsEnclosingCalls});
        }
        const int id = entry->event_id;
        if (entry->pid > 0 && (id == types->entry || id == types->retaddr || id == types->exit))
            return InspectionKind::Call;
        if (types->sched.canAffectWait(id))
            return types->sched.sw.matches(id) ? InspectionKind::Switch : InspectionKind::Wait;
        return InspectionKind::None;
    }

    std::optional<EventInspection> contextEventInspection(ssize_t row, const kshark_entry *entry, InspectionKind kind,
                                                          ContextLookup lookup = ContextLookup::DefaultAction) const
    {
        if (!entry || entry->pid <= 0 || kind == InspectionKind::Call || kind == InspectionKind::Switch)
            return {};
        if (callsFor(entry->stream_id, entry->pid)) {
            const auto *call = waitAtEvent(row) ? nullptr : callForEvent(row, entry, EventMatch::Context);
            if (!call || call->exit < 0)
                return {};
            return EventInspection{row, entry->pid, false, true, {}, {}, EventIntent::Enclosing, call->entry};
        }
        const auto types = inspectionTypes.constFind(entry->stream_id);
        if (types == inspectionTypes.cend() || !types->supportsEnclosingCalls)
            return {};
        if (kind == InspectionKind::Wait && (lookup != ContextLookup::Menu || !types->sched.isWake(entry->event_id)))
            return {};
        if (catalogReady) {
            const int target = task->rowForTask(qMakePair(int(entry->stream_id), entry->pid));
            if (target < 0 || size_t(target) >= taskRows.size() || !taskRows[target].graphReturns)
                return {};
        }
        return EventInspection{row, entry->pid, false, true, {}, {}, EventIntent::Enclosing};
    }

    InspectionChoices eventInspectionChoices(ssize_t row)
    {
        const auto *entry = inspectableEntry(row);
        const auto kind = inspectionKind(entry);
        if (kind == InspectionKind::None)
            return {kind};
        if (kind == InspectionKind::Call)
            return {kind, 0, entry->pid};
        kshark_context *context = nullptr;
        if (!kshark_instance(&context))
            return {kind};
        auto *stream = kshark_get_data_stream(context, entry->stream_id);
#ifdef KS_FTRACE_TEXT_FORMAT
        if (kshark_is_ftrace_text(stream)) {
            kshark_text_sched sched{};
            if (!kshark_text_read_sched(stream, entry, &sched))
                return {kind};
            return kind == InspectionKind::Wait ? InspectionChoices{kind, 0, sched.target_pid} :
                sched.prev_pid != sched.next_pid ? InspectionChoices{kind, sched.prev_pid, sched.next_pid} : InspectionChoices{kind};
        }
#endif
        auto *tep = stream && kshark_is_tep(stream) ? kshark_get_tep(stream) : nullptr;
        if (!tep)
            return {kind};
        const auto id = entry->event_id;
        InputLock lock(stream->input_mutex);
        const auto record = readExactRecordLocked(stream, entry);
        auto *event = tep_find_event(tep, id);
        if (!record || !event || tep_data_type(tep, record.get()) != id)
            return {kind};
        const auto taskFromField = [&](const char *name) {
            unsigned long long value;
            return field(event, record.get(), name, value) && value <= std::numeric_limits<int>::max() ? int(value) : 0;
        };
        if (kind == InspectionKind::Wait)
            return {kind, 0, taskFromField("pid")};
        const auto previous = taskFromField("prev_pid"), next = taskFromField("next_pid");
        return previous != next ? InspectionChoices{kind, previous, next} : InspectionChoices{kind};
    }

    template <typename Activate>
    void addEventDestination(QMenu *menu, const QString &label, const char *name, ssize_t row, QDialog *reader, Activate activate)
    {
        auto *action = menu->addAction(label, this, [this, row, reader = QPointer<QDialog>(reader), activate, revision = eventRevision] {
            if (revision != eventRevision || !inspectableEntry(row) || loading || window->graphPtr()->isBusy())
                return;
            activate(reader.data());
        });
        action->setObjectName(QString::fromLatin1(name));
    }

    void addEventInspectionAction(QMenu *menu, const QString &label, const char *name, EventInspection inspection, QDialog *reader = nullptr)
    {
        addEventDestination(menu, label, name, inspection.row, reader, [this, inspection](QDialog *fields) {
            requestEventInspection(inspection, fields);
        });
    }

    void pairedEventStatus(QDialog *reader, const QString &message)
    {
#ifdef KS_HAS_EVENT_FIELDS_INSPECTION_STATUS
        if (reader) {
            window->viewPtr()->showEventFieldsInspectionStatus(reader, message);
            return;
        }
#else
        Q_UNUSED(reader)
#endif
        window->statusBar()->showMessage(message, 5000);
    }

    void finishPairedEvent([[maybe_unused]] ssize_t source, ssize_t target, PairedEventIntent intent, QDialog *reader)
    {
        if (target < 0) {
            pairedEventStatus(reader, intent == PairedEventIntent::CallInterval ?
                tr("Cannot browse this call: no matching recorded endpoint.") : tr("This event has no matching recorded endpoint."));
            return;
        }
        if (reader) {
            const bool active = reader->isActiveWindow();
            reader->accept();
            if (active)
                window->activateWindow();
        }
        window->statusBar()->clearMessage();
        auto *view = window->viewPtr();
#ifdef KS_HAS_CALL_EVENT_INTERVAL
        if (intent == PairedEventIntent::CallInterval) {
            auto **rows = window->traceDataStore()->rows();
            const auto bounds = std::minmax(rows[source]->ts, rows[target]->ts);
#ifdef KS_HAS_CLOCK_BOUND_EVENTS_RANGE
            const auto clockStream = rows[source]->stream_id == rows[target]->stream_id ? rows[source]->stream_id : -1;
            view->filterToCallInterval(bounds.first, bounds.second, clockStream);
#else
            view->filterToCallInterval(bounds.first, bounds.second);
#endif
        } else
#endif
            selectOriginalEvent(window, target);
        view->eventTable()->setFocus(Qt::OtherFocusReason);
    }

    void scanForPairedEvent(quint64 request)
    {
        if (!pairedEvent || pairedEvent->request != request)
            return;
        auto &navigation = *pairedEvent;
        auto *view = window->viewPtr();
        if (navigation.revision != eventRevision || loading || window->graphPtr()->isBusy() || !view->isVisible() ||
            originalSelectedEvent(window) != navigation.originalSelection ||
            (navigation.fromFields && (!navigation.reader || !navigation.reader->isVisible()))) {
            pairedEvent.reset();
            return;
        }
#ifdef KS_HAS_EVENT_FIELDS_INSPECTION_STATUS
        if (navigation.fieldsRevision) {
            const auto reading = view->eventFieldsReading(navigation.reader);
            if (!reading || reading->revision != navigation.fieldsRevision) {
                pairedEvent.reset();
                return;
            }
        }
#endif
        const auto *data = window->traceDataStore();
        if (navigation.scan.advance(data->rows(), data->size())) {
            QTimer::singleShot(0, this, [this, request] { scanForPairedEvent(request); });
            return;
        }
        const auto result = std::exchange(pairedEvent, std::nullopt);
        const auto &call = result->scan.call;
        finishPairedEvent(result->scan.row, call && call->entry != call->exit ? (result->scan.returning ? call->entry : call->exit) : -1,
                          result->intent, result->reader);
    }

    void requestPairedEvent(ssize_t row, bool returning, PairedEventIntent intent, QDialog *reader)
    {
        pairedEvent.reset();
        const auto *entry = inspectableEntry(row);
        if (!entry)
            return;
        if (callsFor(entry->stream_id, entry->pid)) {
            const auto *call = callForEvent(row, entry);
            finishPairedEvent(row, call && call->exit >= 0 && call->entry != call->exit ? (returning ? call->entry : call->exit) : -1, intent, reader);
            return;
        }
        auto scan = CallEndpointLookup::begin(row, entry);
        if (!scan) {
            finishPairedEvent(row, -1, intent, reader);
            return;
        }
        const auto request = ++pairedEventRequest;
        pairedEvent = PairedEventNavigation{std::move(*scan), intent, originalSelectedEvent(window), eventRevision,
                                            request, reader, reader != nullptr
#ifdef KS_HAS_EVENT_FIELDS_INSPECTION_STATUS
                                            , 0
#endif
        };
#ifdef KS_HAS_EVENT_FIELDS_INSPECTION_STATUS
        if (const auto reading = window->viewPtr()->eventFieldsReading(reader))
            pairedEvent->fieldsRevision = reading->revision;
#endif
        pairedEventStatus(reader, tr("Looking for the matching recorded endpoint…"));
        scanForPairedEvent(request);
    }

    void addSwitchInspectionActions(QMenu *menu, ssize_t row, const InspectionChoices &choices, QDialog *reader)
    {
        if (choices.previous)
            addEventInspectionAction(menu, QStringLiteral("Switch-out · PID %1").arg(choices.previous),
                                     "funcgraph-inspect-switch-out", {row, choices.previous, true, true}, reader);
        if (choices.next)
            addEventInspectionAction(menu, QStringLiteral("Switch-in · PID %1").arg(choices.next),
                                     "funcgraph-inspect-switch-in", {row, choices.next, true, true}, reader);
    }

    void addDeferredSchedulingActions(QMenu *menu, ssize_t row, InspectionKind kind)
    {
        if (kind == InspectionKind::Wait) {
            addEventDestination(menu, tr("Inspect wait in FuncGraph"), "funcgraph-inspect-wait", row, nullptr,
                [this, row](QDialog *) {
                    const auto choices = eventInspectionChoices(row);
                    if (choices.kind == InspectionKind::Wait && choices.next > 0)
                        requestEventInspection({row, choices.next, true, true});
                    else
                        window->statusBar()->showMessage(tr("No task to inspect in the selected event"), 4000);
                });
        } else if (kind == InspectionKind::Switch) {
            auto *tasks = menu->addMenu(tr("Inspect wait in FuncGraph"));
            tasks->setObjectName(QStringLiteral("funcgraph-event-switch-menu"));
            connect(tasks, &QMenu::aboutToShow, this, [this, tasks, row, revision = eventRevision, populated = false]() mutable {
                if (populated)
                    return;
                populated = true;
                if (revision == eventRevision && !window->graphPtr()->isBusy()) {
                    const auto choices = eventInspectionChoices(row);
                    if (choices.kind == InspectionKind::Switch)
                        addSwitchInspectionActions(tasks, row, choices, nullptr);
                }
                if (tasks->isEmpty())
                    tasks->addAction(tr("No task to inspect in this switch"))->setEnabled(false);
            });
        }
    }

    void prepareEventInspection(QMenu *menu, size_t sourceRow)
    {
        const auto row = ssize_t(sourceRow);
        const auto *entry = inspectableEntry(row);
        const auto kind = inspectionKind(entry);
        const auto context = contextEventInspection(row, entry, kind, ContextLookup::Menu);
        const bool countEvents = entry && entry->cpu >= 0;
        const auto selected = window->viewPtr()->selectedRow();
        const auto *anchor = selected != row ? inspectableEntry(selected) : nullptr;
        kshark_context *session = nullptr;
        auto *recording = entry && anchor && entry->stream_id == anchor->stream_id &&
            !window->graphPtr()->isBusy() && kshark_instance(&session) ? kshark_get_data_stream(session, entry->stream_id) : nullptr;
        const bool countBetween = supportsEventCounts(recording);
        addEventDestinationActions(menu, row, {kind, 0, kind == InspectionKind::Call ? entry->pid : 0}, context);
        addDeferredSchedulingActions(menu, row, kind);
        if (!countEvents && !countBetween)
            return;
        auto *analysis = menu->addMenu(tr("Analyze events"));
        analysis->setObjectName(QStringLiteral("funcgraph-event-analysis-menu"));
        if (countBetween) {
            auto *action = analysis->addAction(tr("Count event types between these events"), this,
                [this, row, selected, revision = eventRevision] {
                    if (revision != eventRevision || window->graphPtr()->isBusy() ||
                        window->viewPtr()->selectedRow() != selected)
                        return;
                    const auto *first = inspectableEntry(selected);
                    const auto *second = inspectableEntry(row);
                    if (!first || !second || first->stream_id != second->stream_id)
                        return;
                    countEventInterval(std::minmax(first->ts, second->ts), tr("Between two events"), first->stream_id, first->stream_id);
                });
            action->setObjectName(QStringLiteral("funcgraph-count-between-events"));
            action->setToolTip(tr("Count recorded events between the selected and clicked rows. Only the Events CPU filter applies."));
        }
        if (countEvents) {
            auto *action = analysis->addAction(QStringLiteral("Count event types on CPU %1").arg(entry->cpu),
                this, [this, row, revision = eventRevision] {
                    const auto *event = revision == eventRevision ? inspectableEntry(row) : nullptr;
                    if (!event)
                        return;
#ifdef KS_HAS_RETURN_TO_EVENT
                    const EventReturn eventOrigin(window, row);
#endif
                    const auto range = markerSearchWindow();
                    using Scope = fg::RangeAnalysis::Scope;
                    showRangeAnalysis(nullptr, nullptr, event->stream_id);
                    rangeAnalysis->analyzeEventCpu(event->cpu, range && range->first != range->second ? Scope::Markers : Scope::Viewport);
#ifdef KS_HAS_RETURN_TO_EVENT
                    eventOrigin.offer(window, rangeAnalysis);
#endif
                });
            action->setObjectName(QStringLiteral("funcgraph-count-events-on-cpu"));
        }
    }

#ifdef KS_HAS_EVENT_FIELDS_INSPECTION
    void prepareFieldsInspection(QMenu *menu, size_t sourceRow, QDialog *reader)
    {
        const auto row = ssize_t(sourceRow);
        const auto choices = eventInspectionChoices(row);
        addEventDestinationActions(menu, row, choices,
            contextEventInspection(row, inspectableEntry(row), choices.kind, ContextLookup::Menu), reader);
    }
#endif

    void addEventDestinationActions(QMenu *menu, ssize_t row, const InspectionChoices &choices,
                                    const std::optional<EventInspection> &context, QDialog *reader = nullptr)
    {
        if (context) {
            addEventInspectionAction(menu, context->callEntry >= 0 ? QStringLiteral("Inspect enclosing call in FuncGraph") :
                                     QStringLiteral("Find enclosing call in FuncGraph"), "funcgraph-inspect-context", *context, reader);
            if (callTreePanel()) {
                auto inspection = *context;
                inspection.intent = EventIntent::EnclosingTree;
                addEventInspectionAction(menu, context->callEntry >= 0 ? QStringLiteral("Show enclosing call in Call Tree") :
                                         QStringLiteral("Find enclosing call in Call Tree"), "funcgraph-show-context-in-call-tree", inspection, reader);
            }
        }
        if (!choices.previous && !choices.next)
            return;
        if (choices.kind == InspectionKind::Call) {
            addEventInspectionAction(menu, QStringLiteral("Inspect call in FuncGraph"), "funcgraph-inspect-event",
                                     {row, choices.next, false, true}, reader);
            if (const auto *entry = inspectableEntry(row)) {
                const bool returning = entry->event_id == inspectionTypes.value(entry->stream_id).exit;
                addEventDestination(menu, returning ? tr("Go to entry event") : tr("Go to return event"),
                                    "funcgraph-go-to-paired-event", row, reader,
                                    [this, row, returning](QDialog *fields) {
                                        requestPairedEvent(row, returning, PairedEventIntent::OtherEndpoint, fields);
                                    });
#ifdef KS_HAS_CALL_EVENT_INTERVAL
                addEventDestination(menu, tr("Browse events in this call"), "funcgraph-browse-call-events", row, reader,
                                    [this, row, returning](QDialog *fields) {
                                        requestPairedEvent(row, returning, PairedEventIntent::CallInterval, fields);
                                    });
#endif
            }
            if (callTreePanel()) {
                addEventDestination(menu, QStringLiteral("Show in Call Tree"), "funcgraph-show-event-in-call-tree", row, reader, [this, row](QDialog *fields) {
                    if (auto *panel = callTreePanel()) {
#ifdef KS_HAS_RETURN_TO_EVENT
                        const EventReturn eventOrigin(window, row, fields);
#endif
                        if (fields)
                            fields->accept();
                        selectOriginalEvent(window, row);
                        panel->activate(true);
#ifdef KS_HAS_RETURN_TO_EVENT
                        eventOrigin.offer(window, panel);
#endif
                    }
                });
            }
        } else if (choices.kind == InspectionKind::Wait) {
            addEventInspectionAction(menu, QStringLiteral("Inspect wait in FuncGraph"), "funcgraph-inspect-wait",
                                     {row, choices.next, true, true}, reader);
        } else {
            addSwitchInspectionActions(menu, row, choices, reader);
        }
    }

#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
    void updateEventInspector()
    {
        if (!inspectButton)
            return;
        if (inspectButton->menu()->isVisible())
            inspectButton->menu()->close();
        const auto row = window->viewPtr()->selectedRow();
        const auto *entry = inspectableEntry(row);
        const auto kind = inspectionKind(entry);
        if (const auto context = contextEventInspection(row, entry, kind)) {
            inspectButton->setEnabled(true);
            inspectKey->setEnabled(true);
            inspectButton->setToolTip(context->callEntry >= 0
                ? QStringLiteral("Inspect the enclosing call (Enter). Open the arrow for Call Tree.")
                : QStringLiteral("Find and inspect the enclosing call (Enter). Open the arrow for Call Tree."));
            return;
        }
        inspectButton->setEnabled(kind != InspectionKind::None);
        inspectKey->setEnabled(inspectButton->isEnabled());
        QString hint;
        switch (kind) {
        case InspectionKind::Call: hint = QStringLiteral("Inspect the recorded call. Open the arrow for Call Tree."); break;
        case InspectionKind::Wait: hint = QStringLiteral("Inspect the recorded wait in FuncGraph"); break;
        case InspectionKind::Switch: hint = QStringLiteral("Choose the switch-out or switch-in task to inspect"); break;
        case InspectionKind::None: hint = QStringLiteral("Select a function or scheduling event to inspect in FuncGraph"); break;
        }
        inspectButton->setToolTip(kind == InspectionKind::None ? hint : QStringLiteral("%1\nEnter in Events").arg(hint));
    }

    void inspectSelectedEvent()
    {
        if (window->graphPtr()->isBusy())
            return;
        const auto row = window->viewPtr()->selectedRow();
        const auto *entry = inspectableEntry(row);
        const auto kind = inspectionKind(entry);
        if (kind == InspectionKind::Switch) {
            inspectButton->menu()->popup(inspectButton->mapToGlobal(QPoint(0, inspectButton->height())));
            return;
        }
        if (const auto context = contextEventInspection(row, entry, kind)) {
            requestEventInspection(*context);
            return;
        }
        const auto choices = eventInspectionChoices(row);
        if (!choices.previous && !choices.next) {
            window->statusBar()->showMessage(QStringLiteral("No task to inspect in the selected event"), 4000);
            return;
        }
        requestEventInspection({row, choices.next, choices.kind == InspectionKind::Wait, true});
    }
#endif
#endif

    void requestEventInspection(EventInspection event, QDialog *reader = nullptr)
    {
        const auto *data = window->traceDataStore();
        if (loading || window->graphPtr()->isBusy() || event.row < 0 || event.row >= data->size())
            return;
        if (event.intent != EventIntent::Highlight)
            window->statusBar()->clearMessage();
        if (event.fromEvents || event.fromCallTree())
            event.eventsSelectionAtRequest = originalSelectedEvent(window);
#ifdef KS_HAS_RETURN_TO_EVENT
        if (event.fromEvents)
            event.eventReturn = EventReturn(window, event.row, reader);
#endif
        bool keepReader = false;
#ifdef KS_HAS_EVENT_FIELDS_INSPECTION_STATUS
        if (const auto reading = window->viewPtr()->eventFieldsReading(reader); reading && reading->revision && reader->isVisible()) {
            keepReader = true;
            event.fieldsReader = reader;
            event.fieldsRevision = reading->revision;
            window->viewPtr()->showEventFieldsInspectionStatus(reader, event.wait ? QStringLiteral("Looking for the recorded wait…") :
                QStringLiteral("Looking for the recorded call…"));
        }
#endif
        if (reader && !keepReader)
            reader->accept();
        const auto *entry = data->rows()[event.row];
        if (!isCurrent(entry->stream_id, event.taskPid)) {
            open(entry->stream_id, event.taskPid, event);
            return;
        }
        pendingEvent = event;
        finishEventInspection();
    }

    enum class EventMatch { Endpoint, Context };

    const Call *callForEvent(ssize_t row, const kshark_entry *entry, EventMatch match = EventMatch::Endpoint) const
    {
        switch (calls.streams.value(entry->stream_id).functionEndpoint(entry->event_id)) {
        case FunctionEndpoint::Entry:
            return callAt(calls, row);
        case FunctionEndpoint::Return:
            return callReturningAt(calls, row);
        case FunctionEndpoint::None:
            return match == EventMatch::Context && entry->event_id >= 0 ? callContainingRow(row) : nullptr;
        }
        return nullptr;
    }

    void finishEventInspection()
    {
        if (!indexed || !pendingEvent)
            return;
        auto event = *std::exchange(pendingEvent, std::nullopt);
        const auto row = event.row;
        const auto *data = window->traceDataStore();
        if (row >= data->size())
            return;
        auto **rows = data->rows();
        const auto *entry = rows[row];
        const bool current = entry->stream_id == stream && event.taskPid == pid;
        if (event.requiresOriginalSelection()) {
            const auto *source = event.detourOrigin ? details : event.origin.data();
            if (!current || !source || !source->isVisible() || originalSelectedEvent(window) != event.eventsSelectionAtRequest) {
                followCurrentEvent();
                return;
            }
        }
        if (event.detourOrigin) {
            if (event.intent == EventIntent::RestoreDetour) {
                restoreDetour(event.detourOrigin, !event.focus.isNull());
                return;
            }
            const bool toCall = event.intent == EventIntent::WakeCall;
            bool revealed = false;
            if (toCall) {
                const auto *call = callForEvent(row, entry, EventMatch::Context);
                revealed = call && revealFunction(*call, row, CallReveal::WaitContext);
            } else if (const auto *wait = waitAtEvent(row); wait && wait->waking == row && wait->wakingPid == event.detourOrigin->task.second) {
                revealCall(row, -1, waitPhaseRange(*wait, row, rows), wait, false, true, false);
                revealed = true;
            }
            if (revealed) {
                if (toCall)
                    details->showFollowedWakeRequest(row, event.detourOrigin->task.second);
                setDetourReturn(event.detourOrigin);
                details->focusInspection();
            } else {
                restoreDetour(event.detourOrigin, true);
                window->statusBar()->showMessage(toCall ? QStringLiteral("No complete recorded call encloses the wake request.") :
                    QStringLiteral("No complete recorded wait matches the wake request."), 5000);
            }
            return;
        }
        if (event.intent == EventIntent::Highlight) {
            if (current)
                followEvent(originalSelectedEvent(window), false);
            return;
        }
        if (event.fromEvents) {
            const auto selection = originalSelectedEvent(window);
            if (!window->viewPtr()->isVisible() || (selection != event.eventsSelectionAtRequest && selection != row)) {
                followCurrentEvent();
                return;
            }
        }
        QPointer<QDialog> reader;
#ifdef KS_HAS_EVENT_FIELDS_INSPECTION_STATUS
        if (event.fieldsRevision) {
            reader = event.fieldsReader;
            const auto reading = window->viewPtr()->eventFieldsReading(reader);
            if (!reading || !reader->isVisible() || event.fieldsRevision != reading->revision)
                return;
#ifdef KS_HAS_RETURN_TO_EVENT
            event.eventReturn = EventReturn(window, row, reader);
#endif
        }
#endif
        const auto closeReader = [&] {
            if (!reader)
                return;
            const bool active = reader->isActiveWindow();
            reader->accept();
            if (active)
                window->activateWindow();
        };
        const auto noMatch = [&](const QString &message) {
#ifdef KS_HAS_EVENT_FIELDS_INSPECTION_STATUS
            if (reader) {
                window->viewPtr()->showEventFieldsInspectionStatus(reader, message);
                return;
            }
#endif
            window->statusBar()->showMessage(message, 5000);
        };
        [[maybe_unused]] const bool fromDetails = event.origin && event.origin->isVisible();
#ifdef KS_HAS_TRACE_DETAILS_LINK_HISTORY
        const bool linkedDetails = fromDetails;
#else
        const bool linkedDetails = false;
#endif
        const auto offerReturn = [&] {
#ifdef KS_HAS_TRACE_DETAILS_NAVIGATION
            if (fromDetails) {
#ifdef KS_HAS_TRACE_DETAILS_LINK_HISTORY
                window->showLinkedTraceDetailsTab(event.origin, details, event.focus, row);
#elif defined(KS_HAS_TRACE_DETAILS_ROW_RETURN)
                window->offerReturnToTraceDetails(event.origin, details, event.focus, row);
#else
                window->offerReturnToTraceDetails(event.origin, details, event.focus);
#endif
                details->focusInspection();
                return;
            }
#endif
#ifdef KS_HAS_RETURN_TO_EVENT
            if (event.fromEvents) {
                event.eventReturn.offer(window, details);
                details->focusInspection();
            }
#endif
        };
        if (event.wait) {
            if (const auto *wait = current ? waitAtEvent(row) : nullptr) {
                closeReader();
                revealWaitPhase(*wait, row, waitPhaseRange(*wait, row, rows));
                offerReturn();
                return;
            }
            noMatch(QStringLiteral("This event has no complete recorded wait for PID %1.").arg(event.taskPid));
            return;
        }
        const bool intoTree = event.intent == EventIntent::EnclosingTree;
        const bool enclosing = intoTree || event.intent == EventIntent::Enclosing;
        const auto reveal = event.fromCallTree() ? CallReveal::InspectFromTree : CallReveal::Inspect;
        const auto *call = current ? (event.callEntry >= 0 ? callAt(calls, event.callEntry) :
            callForEvent(row, entry, enclosing ? EventMatch::Context : EventMatch::Endpoint)) : nullptr;
        if (auto *panel = intoTree ? callTreePanel() : nullptr) {
            if (call && revealFunction(*call, row, CallReveal::Tree)) {
                closeReader();
                panel->clearCapturedRange();
                panel->activate(true);
#ifdef KS_HAS_RETURN_TO_EVENT
                event.eventReturn.offer(window, panel);
#endif
                return;
            }
        } else if (!intoTree && call && revealFunction(*call, row, reveal, !linkedDetails && !reader)) {
            if (reader) {
                closeReader();
                window->showTraceDetailsTab(details);
            }
            offerReturn();
            return;
        }
        noMatch(enclosing ? QStringLiteral("No complete recorded call encloses this event for PID %1.").arg(event.taskPid) :
                QStringLiteral("This event has no complete recorded call."));
    }

#endif

    bool laneMatchesFilters(int lane, int entryCpu) const
    {
        const int filter = cpu->currentData().toInt();
        return lane >= 0 && lane <= levels() && (filter < 0 || entryCpu == filter);
    }

    void fitIfNeeded(std::pair<int64_t, int64_t> range)
    {
        const auto *histo = graph->model()->histo();
        const int64_t width = histo->n_bins;
        if (width <= 0 || histo->bin_size <= 0)
            return;
        constexpr int minimumHitWidth = 4;
        if (range.first < histo->min || range.second > histo->max ||
            timelineColumn(histo, width, range.second) - timelineColumn(histo, width, range.first) < minimumHitWidth)
            graph->zoomToTimeRange(range.first, range.second);
    }

    void revealWaitPhase(const Wait &wait, ssize_t row, std::pair<int64_t, int64_t> range,
                         std::optional<std::pair<int64_t, int64_t>> fitRange = {})
    {
        const auto *out = window->traceDataStore()->rows()[wait.out];
        const auto origin = currentViewPosition();
        const bool visible = laneMatchesFilters(0, out->cpu);
        if (visible)
            fitIfNeeded(fitRange.value_or(range));
        revealCall(row, -1, range, &wait);
#ifdef KS_HAS_TRACE_DETAILS
        window->showTraceDetailsTab(details);
#endif
        if (visible) {
            window->graphPtr()->scrollToTaskExtensionLane(laneHeight / 2);
            rememberViewJump(origin);
        } else {
            window->statusBar()->showMessage(QString::fromLatin1("The CPU filter hides this wait in the timeline."), 5000);
        }
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
#ifndef KS_HAS_EVENT_POINTER_HOVER
        if (watched == eventViewport) {
            if (event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonRelease) {
                const auto *mouse = static_cast<QMouseEvent *>(event);
                if (mouse->buttons() == Qt::NoButton) {
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
                    clearTimelineEventHover();
#endif
                    eventHoverPoint = mouse->pos();
                    updateLegacyEventHover(true);
                }
            } else if (eventHoverPoint && (event->type() == QEvent::Leave || event->type() == QEvent::Hide ||
                       event->type() == QEvent::MouseButtonPress || event->type() == QEvent::ContextMenu)) {
                eventHoverPoint.reset();
                hideHover();
            } else if (eventHoverPoint && event->type() == QEvent::Resize) {
                updateEventHover();
            }
            return false;
        }
#endif
#ifdef KS_HAS_TRACE_DETAILS
        if (watched == inlineHighlight) {
            if (event->type() == QEvent::Paint) {
                paintInlineHighlight();
                return true;
            }
            return false;
        }
        if (event->type() == QEvent::Hide && pendingEvent) {
            const auto &request = *pendingEvent;
            const bool sourceHidden = (watched == details && request.detourOrigin) ||
                                      (watched == request.origin && request.fromCallTree());
            if ((watched == window->viewPtr() && request.fromEvents) ||
                (sourceHidden && !loading && !reorderingRows && !event->spontaneous()))
                pendingEvent.reset();
        }
#endif
        if (watched == groupPopup && event->type() == QEvent::Hide) {
            cancelGroupRank();
            groupModel->reset();
            return false;
        }
        if (watched == groupTable || watched == groupInspect || watched == groupLongest) {
            if (event->type() != QEvent::KeyPress)
                return false;
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Escape) {
                groupPopup->hide();
                return true;
            }
            if (watched != groupLongest && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
                selectGroupEntry(groupTable->currentIndex());
                return true;
            }
            return false;
        }
        if (event->type() == QEvent::KeyPress && (watched == graph || watched == query) &&
            watched == QApplication::focusWidget() && searchBar->isVisible()) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_F3 && (key->modifiers() == Qt::NoModifier || key->modifiers() == Qt::ShiftModifier) &&
                !QApplication::activePopupWidget()) {
                stepMatch(key->modifiers() == Qt::ShiftModifier ? -1 : 1);
                key->accept();
                return true;
            }
        }
        if (watched == searchContent) {
            if (event->type() == QEvent::Resize || event->type() == QEvent::Show || event->type() == QEvent::FontChange ||
                event->type() == QEvent::LayoutRequest)
                adaptSearchToolbar();
            return false;
        }
        if (watched == controls) {
            if (event->type() == QEvent::Resize || event->type() == QEvent::Show || event->type() == QEvent::FontChange ||
                event->type() == QEvent::LayoutRequest)
                adaptToolbar();
            return false;
        }
        if (event->type() == QEvent::Resize && indexBanner && indexBanner->isVisible() &&
                watched == indexBanner->parentWidget())
            positionIndexNotice();
        if (watched == timelineViewport) {
            if (event->type() == QEvent::Resize) {
#ifdef KS_HAS_TRACE_DETAILS
                updateInlineHighlight({});
                anchorInspectionOnResize(*static_cast<QResizeEvent *>(event));
#endif
                refreshVisibleTracks();
            }
            return false;
        }
        if (watched == resultsPopup) {
            if (event->type() == QEvent::Hide) {
                if (resultsCopyMenu)
                    resultsCopyMenu->hide();
                if (resultsTable->rowAt(0) >= 0)
                    resultScroll = ResultScroll{resultsTable->verticalScrollBar()->value(), appliedDurationOrder};
                cancelDurationRanking();
            }
            return false;
        }
        if (watched == resultsTable || watched == resultsOrder || watched == resultsOpen) {
            if (event->type() == QEvent::KeyPress) {
                auto *key = static_cast<QKeyEvent *>(event);
                if (key->key() == Qt::Key_Escape && (watched != resultsOrder || !resultsOrder->view()->isVisible())) {
                    dismissSearchResults();
                    return true;
                }
                if (watched != resultsOrder && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
                    chooseSearchResult(resultsTable->currentIndex());
                    return true;
                }
                if (watched == resultsTable && key->matches(QKeySequence::Copy)) {
                    const auto fields = resultFields(resultsTable->currentIndex());
                    if (!fields.isEmpty())
                        QApplication::clipboard()->setText(fields.join(QLatin1Char('\t')));
                    return true;
                }
            }
            return false;
        }
        if (watched == query || watched == searchKind || watched == searchDuration || watched == searchScope) {
            if (event->type() != QEvent::KeyPress)
                return false;
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
                return false;
            if (watched == query && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
                stepMatch(key->modifiers() & Qt::ShiftModifier ? -1 : 1);
                return true;
            }
            if (watched == query && key->key() == Qt::Key_Down && resultsAction->isEnabled()) {
                openSearchResults();
                return true;
            }
            if (key->key() == Qt::Key_Escape && (watched == query || !static_cast<QComboBox *>(watched)->view()->isVisible())) {
                closeSearch(true);
                return true;
            }
            return false;
        }
        if (watched == hoverRuler) {
            handleHover(hoverRuler, event);
            return false;
        }
#ifdef KS_HAS_TRACE_DETAILS
        if (watched == graph && handleRangeDrag(event))
            return true;
#endif
        handleHover(graph, event);
        if (!enabled || !indexed || loading)
            return false;
#ifdef KS_HAS_TRACE_DETAILS
        if (watched == graph && event->type() == QEvent::KeyPress && graph->hasFocus() && picked &&
            !window->graphPtr()->isBusy() && !QApplication::activePopupWidget()) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_R && key->modifiers() == Qt::NoModifier && lastInspection) {
                if (!key->isAutoRepeat())
                    markInspectedInterval();
                key->accept();
                return true;
            }
            if (key->key() == Qt::Key_C && key->modifiers() == Qt::NoModifier &&
                (key->isAutoRepeat() || focusInspection(InspectionFocus::Center))) {
                key->accept();
                return true;
            }
            if (lastInspection && !lastInspection->wait && key->modifiers() == Qt::NoModifier) {
                std::optional<CallDirection> direction;
                switch (key->key()) {
                case Qt::Key_Up: direction = CallDirection::Parent; break;
                case Qt::Key_Down: direction = CallDirection::Child; break;
                case Qt::Key_BracketLeft: direction = CallDirection::Previous; break;
                case Qt::Key_BracketRight: direction = CallDirection::Next; break;
                case Qt::Key_Comma: direction = CallDirection::PreviousInLane; break;
                case Qt::Key_Period: direction = CallDirection::NextInLane; break;
                default: break;
                }
                if (direction) {
                    if (!key->isAutoRepeat()) {
                        if (const auto *current = callAt(calls, lastInspection->intervalRow))
                            if (const auto *target = relatedCall(*current, *direction))
                                goToRelatedCall(target->entry);
                    }
                    key->accept();
                    return true;
                }
            }
            if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !key->isAutoRepeat() &&
                (key->modifiers() == Qt::NoModifier || key->modifiers() == Qt::KeypadModifier) && inspectionTrack()) {
#ifdef KS_HAS_TIMELINE_DETAILS_RETURN
                window->showTraceDetailsFromTimeline(details, false);
#else
                window->showTraceDetailsTab(details);
#endif
                key->accept();
                return true;
            }
        }
#endif
        if (event->type() == QEvent::ContextMenu) {
            auto *context = static_cast<QContextMenuEvent *>(event);
            if (context->reason() == QContextMenuEvent::Mouse) {
#ifdef KS_HAS_TRACE_DETAILS
                if (const auto frame = inlineFrameAt(context->pos()); frame && openInlineTracedCalls(*frame, context->globalPos())) {
                    context->accept();
                    return true;
                }
#endif
                if (const auto *shape = hit(context->pos())) {
                    if (queueGroupMenu(*shape, context->pos().y(), context->globalPos())) {
                        context->accept();
                        return true;
                    }
#ifdef KS_HAS_TRACE_DETAILS
                    if (shape->row >= 0) {
                        const auto *call = std::holds_alternative<CallHit>(shape->detail) ? callAt(calls, shape->row) : nullptr;
                        const auto *wait = std::get_if<WaitHit>(&shape->detail);
                        if (showSliceMenu(shape->row, {shape->start, shape->end}, call,
                                          wait ? std::optional<WaitHit>(*wait) : std::nullopt, context->globalPos())) {
                            context->accept();
                            return true;
                        }
                    }
#endif
                }
            }
        }
#if !defined(KS_HAS_TIMELINE_SELECTION_FIT) || !defined(KS_HAS_TRACE_DETAILS)
        if (event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_F && !key->isAutoRepeat() && graph->hasFocus() && picked &&
                !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) &&
                !window->graphPtr()->isBusy() && fitInterval(*picked)) {
                key->accept();
                return true;
            }
        } else
#endif
        if (event->type() == QEvent::ToolTip) {
            auto *help = static_cast<QHelpEvent *>(event);
#if defined(KS_HAS_TIMELINE_OVERLAY) && defined(KS_HAS_TRACE_DETAILS)
            if (showWakeCpuTooltip(help))
                return true;
#endif
            QRect hoverArea;
#ifdef KS_HAS_TRACE_DETAILS
            int sharedPixelCount;
            if (const auto hit = inlineFrameAt(help->pos(), &hoverArea, &sharedPixelCount)) {
                showTimelineTooltip(help->globalPos(), inlineFrameTooltip(*hit, sharedPixelCount), hoverArea);
                return true;
            }
#endif
            if (const auto *shape = hit(help->pos(), &hoverArea)) {
                showTimelineTooltip(help->globalPos(), tooltip(*shape), hoverArea);
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonPress) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == Qt::LeftButton) {
                press = mouse->pos();
                pressRevision = interactionRevision;
#if defined(KS_HAS_TIMELINE_OVERLAY) && defined(KS_HAS_TRACE_DETAILS)
                wakeCpuPress = mouse->modifiers() == Qt::NoModifier ? wakeCpuRowsAt(mouse->pos()) : WakeCpuRows{};
#endif
            }
        } else if (event->type() == QEvent::MouseMove) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (press && (!(mouse->buttons() & Qt::LeftButton) || (*press - mouse->pos()).manhattanLength() >= 4))
                press.reset();
        } else if (event->type() == QEvent::UngrabMouse) {
            press.reset();
        } else if (event->type() == QEvent::MouseButtonDblClick) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
#if defined(KS_HAS_TIMELINE_OVERLAY) && defined(KS_HAS_TRACE_DETAILS)
            if (mouse->button() == Qt::LeftButton && mouse->modifiers() == Qt::NoModifier && !wakeCpuRowsAt(mouse->pos()).isEmpty()) {
                press.reset();
                return true;
            }
#endif
            if (mouse->button() != Qt::LeftButton || !graph->taskExtensionRect().contains(mouse->pos()))
                return false;
            press.reset();
#ifdef KS_HAS_TRACE_DETAILS
            if (const auto hit = inlineFrameAt(mouse->pos())) {
                const auto &slice = inlineSlices[hit->slice];
                const auto row = slice.row;
                const auto frame = slice.chain.at(hit->frame);
                fitInterval(slice.spanForFrame(hit->frame).range);
                openInlineTrackSource(row, hit->frame, frame);
                return true;
            }
#endif
            if (const auto *shape = hit(mouse->pos()); shape && shape->row >= 0)
                fitInterval({shape->start, shape->end});
            return true;
        } else if (event->type() == QEvent::MouseButtonRelease) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton)
                return false;
            const auto origin = std::exchange(press, std::nullopt);
            if (!origin || pressRevision != interactionRevision || (*origin - mouse->pos()).manhattanLength() >= 4)
                return false;
#if defined(KS_HAS_TIMELINE_OVERLAY) && defined(KS_HAS_TRACE_DETAILS)
            if (!wakeCpuPress.isEmpty()) {
                if (mouse->modifiers() == Qt::NoModifier && wakeCpuPress == wakeCpuRowsAt(mouse->pos()))
                    queueWakeCpuEvents(wakeCpuPress, mouse->globalPos());
                return false;
            }
#endif
#ifdef KS_HAS_TRACE_DETAILS
            if (const auto hit = inlineFrameAt(mouse->pos()); hit && inlineFrameAt(*origin) == hit) {
                const auto revision = interactionRevision;
                const auto row = inlineSlices[hit->slice].row;
                const auto index = hit->frame;
                const auto frame = inlineSlices[hit->slice].chain.at(index);
                QTimer::singleShot(0, this, [this, row, index, frame, revision] {
                    if (revision == interactionRevision)
                        openInlineTrackSource(row, index, frame);
                });
                return false;
            }
#endif
            const auto *shape = hit(mouse->pos());
            if (!shape || hit(*origin) != shape)
                return false;
            if (std::holds_alternative<CallHit>(shape->detail))
                graph->setFocus(Qt::MouseFocusReason);
            const auto row = shape->row;
            const auto revision = interactionRevision;
            if (std::holds_alternative<GroupHit>(shape->detail) || std::holds_alternative<WaitGroupHit>(shape->detail)) {
                if (const auto range = groupZoomRange(*shape)) {
                    QTimer::singleShot(0, this, [this, range = *range, revision] {
                        if (enabled && indexed && !loading && revision == interactionRevision)
                            fitInterval(range);
                    });
                } else {
                    const auto top = graph->taskExtensionRect().top();
                    const auto anchor = graph->mapToGlobal(shape->rect.bottomLeft() + QPoint(0, top + 1));
                    queueGroupMenu(*shape, mouse->pos().y(), anchor);
                }
                return false;
            }
            const auto *entry = window->traceDataStore()->rows()[row];
            const auto offset = entry->offset;
            const int streamId = entry->stream_id;
            const auto range = std::make_pair(shape->start, shape->end);
            const auto *waitHit = std::get_if<WaitHit>(&shape->detail);
            const auto waitIndex = waitHit ? std::optional<size_t>(waitHit->index) : std::nullopt;
            QTimer::singleShot(0, this, [this, row, waitIndex, offset, streamId, range, revision] {
                const auto *data = window->traceDataStore();
                if (!enabled || loading || !indexed || revision != interactionRevision || row >= data->size() ||
                    data->rows()[row]->offset != offset ||
                    data->rows()[row]->stream_id != streamId)
                    return;
                if (!waitIndex) {
                    selectSlice(row, range);
                } else if (*waitIndex < waits.spans.size()) {
                    const auto &wait = waits.spans[*waitIndex];
                    if (row == wait.reason || row == wait.out || row == wait.wake)
                        selectTimelineWait(row, range, wait);
                }
            });
        }
        return false;
    }

    KsMainWindow *window;
    KsGLWidget *graph;
    DisplayPreferences displayPreferences;
    QWidget *timelineViewport = nullptr;
    QScrollBar *timelineScroll = nullptr;
    std::optional<int> viewportAnchoredLane;
    bool viewportRefreshQueued = false;
    QRect paintedTrackBand;
    std::optional<RasterKey> rasterKey;
    QVector<RasterFrame> rasterFrames;
    qint64 rasterPixels = 0;
    QWidget *hoverLine;
    QWidget *eventSliceHighlight;
    QString timelineTooltip;
    int hoverColumn = -1;
#ifndef KS_HAS_EVENT_POINTER_HOVER
    QWidget *eventViewport = nullptr;
    std::optional<QPoint> eventHoverPoint;
    std::optional<int> hoveredEventRow;
#endif
#ifdef KS_HAS_TIMELINE_EVENT_HOVER
    std::optional<QPoint> graphHoverPoint;
    ssize_t timelineLinkedCall = -1;
#endif
    std::optional<int64_t> hoverLabelTime;
    ssize_t eventSliceHoverRow = -1;
    ssize_t callTreeHoverRow = -1;
    QWidget *hoverRuler = nullptr;
    TraceOverview *overview = nullptr;
    QAction *overviewAction;
    QLabel *hoverReadout = nullptr;
    QFrame *indexBanner = nullptr;
    QLabel *indexNotice = nullptr;
    QPushButton *cancelIndexing = nullptr;
    QPushButton *switchIndexTask = nullptr;
    QPushButton *emptyTaskAction = nullptr;
    bool indexNoticeActive = false;
    QTimer indexNoticeDelay;
    QPointer<QMenu> groupMenu, sliceMenu;
    QFrame *groupPopup = nullptr;
    QLabel *groupHeading = nullptr;
    QPushButton *groupInspect = nullptr;
    QPushButton *groupLongest = nullptr;
    QTableView *groupTable = nullptr;
    GroupListModel *groupModel = nullptr;
    quint64 groupListRevision = 0;
    struct GroupRank { int next = 0, best = -1; int64_t duration = -1; };
    std::optional<GroupRank> groupRank;
    QTimer groupRankTimer;
    QToolBar *controls;
    QAction *taskLabelAction;
    QWidget *displayCombos;
    QToolButton *displayMenuButton;
    bool compactToolbar = false;
    QToolBar *searchBar = nullptr;
    QHBoxLayout *searchPrimary, *searchSecondary, *searchTertiary;
    QWidget *searchContent = nullptr, *searchFilters, *searchRange, *searchNavigation;
    QToolButton *searchResultsButton, *searchClose;
    int searchToolbarRows = 2;
    QLineEdit *query;
    QComboBox *searchKind, *searchDuration = nullptr, *searchScope = nullptr;
    ToolbarStatus *searchStatus;
    QAction *findAction, *previousMatch, *nextMatch, *resultsAction, *rescheduleMarkers, *refreshSearchView;
    QAction *returnView, *reportAction, *reportButtonAction;
    QToolButton *returnViewButton = nullptr, *reportButton;
    QFrame *resultsPopup = nullptr;
    QWidget *resultsOrderBar, *resultsFooter;
    QComboBox *resultsOrder = nullptr;
    QLabel *rankStatus;
    ToolbarStatus *resultsSymbol, *resultsSummary;
    QPushButton *resultsOpen = nullptr;
    QMenu *resultsCopyMenu = nullptr;
    QTableView *resultsTable = nullptr;
    SearchResultsModel *resultsModel;
    QTimer searchTimer, rankTimer;
    QThread *rankWorker = nullptr;
    quint64 rankingRevision = 0;
    std::optional<size_t> previewedResult;
    std::optional<ResultScroll> resultScroll;
    bool appliedDurationOrder = false, restoringResultOrder = false;
    int64_t lastOrderedMatchDuration = std::numeric_limits<int64_t>::max();
    std::shared_ptr<DurationOrder> rankingInput;
    std::shared_ptr<const DurationOrder> rankedOrder;
    QString searchText, storedCallQuery, storedWaitQuery;
    bool searchExact = false;
    std::vector<uint32_t> searchSymbolHashes;
    size_t searchPosition = 0, searchBegin = 0, searchEnd = 0, searchDomainSize = 0;
    ssize_t searchFirstRow = 0;
    std::optional<SearchWindow> viewSearchWindow, searchWindow;
    std::optional<SearchRefinement> searchRefinement;
    std::optional<ViewReturn> viewOrigin;
    int pendingStep = 0;
    SearchMode searchMode = SearchCalls, preferredSearchMode = SearchCalls;
    bool searchCanCompareWaitCpus = true;
    int64_t minimumDuration = 0;
    QHash<unsigned long long, bool> matchingSymbols;
    std::vector<size_t> matches;
    std::optional<size_t> matchPosition;
    TaskPicker *task;
    QComboBox *cpu, *depth, *color;
    ToolbarStatus *status;
    QToolButton *coverageButton;
    QAction *coverageButtonAction, *indexStatusAction;
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
    QAction *toolbarToggle;
#endif
#ifdef KS_HAS_TRACE_DETAILS
    FunctionDetails *details;
    fg::RangeAnalysis *rangeAnalysis = nullptr;
    std::optional<int> eventAnalysisStream;
    std::optional<QPair<int, int>> timelineAnalysisTask;
    QAction *analyzeRange = nullptr;
    QAction *pickOverviewRange = nullptr;
    QAction *zoomCurrentRange, *zoomBaselineRange, *zoomBothRanges;
    fg::RangeAnalysis::Ranges analysisRanges;
    QPointer<AnalysisRangeRuler> analysisRangeRuler;
    QPointer<QRubberBand> rangeBand;
    QPointer<QMenu> rangeActions;
    struct RangeDragOrigin { int column, clockStream; };
    std::optional<RangeDragOrigin> rangeDragOrigin;
    bool rangePickArmed = false;
    QToolButton *revealHiddenSelection;
    QToolButton *centerOffscreenSelection;
    QAction *showInlineFrames, *jumpInlineTracks;
    std::vector<InlineTrackSlice> inlineSlices;
    std::map<int, InlineTrackLane> inlineTrackLanes;
    std::vector<InlineExpansion> inlineExpansions;
    std::vector<std::pair<ssize_t, int>> inlineCallShifts;
    std::map<int, Lane> inlineProjectedCalls;
    std::vector<int> firstProjectedLane;
    int inlineProjectedHeight = 0;
    QWidget *inlineHighlight = nullptr;
    bool inlineLayoutQueued = false;
    QTimer inlineDiscoveryTimer;
    std::optional<InlineView> inlineView;
    QList<QPair<ssize_t, QString>> inlineCandidateSites;
    std::optional<InlineTrackHit> hoveredInlineFrame;
#endif
    bool enabled = false, loading = false, indexed = false, reorderingRows = false;
    bool focusChosenTaskWhenReady = false;
#ifdef KS_HAS_TRACE_DETAILS
    std::optional<EventInspection> pendingEvent;
    std::optional<PendingFollow> pendingFollowRow;
#endif
#ifdef KS_HAS_EVENT_MENU_EXTENSION
    quint64 eventRevision = 0;
#ifdef KS_HAS_TRACE_DETAILS
    quint64 pairedEventRequest = 0;
    std::optional<PairedEventNavigation> pairedEvent;
    QHash<int, InspectionTypes> inspectionTypes;
#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
    QPointer<QToolButton> inspectButton;
    QAction *inspectKey;
#endif
#endif
#endif
    Phase phase = Phase::Idle;
    QTimer indexTimer;
    QElapsedTimer progressUpdate;
    const bool profileIndex = qEnvironmentVariableIsSet("FG_TEST_INDEX_NOTIFICATIONS");
    qint64 readNanos = 0, prepareNanos = 0;
    QPair<int, int> preferredTask{-1, -1};
    TaskTarget taskTarget = TaskTarget::Prefer;
    QMap<QPair<int, int>, TaskEntry> taskCatalog;
    std::vector<TaskChoice> pendingTasks;
    std::map<int, CatalogStream> catalogStreams;
    std::vector<TaskRows> taskRows;
    std::vector<RowRange> indexRanges;
    size_t extraRangeCount = 0, activityExtraRangeCount = 0, eventExtraRangeCount = 0, indexRange = 0;
    ssize_t catalogRow = 0, indexRow = 0;
    ssize_t indexRead = 0, indexTotal = 0;
    size_t sliceIndex = 0, waitIndex = 0;
    ssize_t firstEndpointEntry = -1;
    int firstWithCalls = -1, firstWithEndpoints = -1;
    bool catalogReady = false, partialCalls = false;
    SwitchRouting switchRouting;
    std::optional<CallScanner> callScanner;
    std::optional<WaitScanner> waitScanner;
    Symbols symbols;
    QMap<int, bool> indexCpus;
    size_t indexStringBytes = 0, recentTaskBytes = 0;
    std::deque<RecentTask> recentTasks;
    TaskViews taskViews;
#ifdef KS_HAS_SESSION_EXTENSIONS
    std::optional<QPair<int, int>> sessionTask;
    std::optional<SessionInspection> sessionInspection;
#if defined(KS_HAS_TRACE_APPEND_NOTIFICATION) || defined(KS_HAS_ROW_REORDER_NOTIFICATION)
    std::optional<ReorderedView> reorderedView;
#endif
#endif
    int stream = -1, pid = -1;
    ssize_t selected = -1, observedMarker = -1;
    bool selectionCleared = false;
    bool publishingSelection = false;
    std::optional<QPoint> press;
#if defined(KS_HAS_TIMELINE_OVERLAY) && defined(KS_HAS_TRACE_DETAILS)
    WakeCpuRows wakeCpuPress;
    QPointer<QMenu> wakeCpuMenu;
#endif
    std::optional<std::pair<int64_t, int64_t>> picked;
    std::optional<Inspection> lastInspection;
#ifdef KS_HAS_TRACE_DETAILS
    InspectionDetour detourReturn;
#endif
    Scan calls;
    WaitIndex waits;
    CallLanes lanes;
    std::map<int, Lane> laneBuilder;
    std::vector<HitLane> hitLanes;
    quint64 interactionRevision = 0, pressRevision = 0;
};

const Scan *indexedTaskCalls(KsMainWindow *window, int stream, int pid)
{
    const auto *timeline = window->findChild<QObject *>(QString::fromLatin1(timelineName));
    const auto *index = timeline ? static_cast<const Timeline *>(timeline)->callsFor(stream, pid) : nullptr;
    return index && index->callRecordsMaterialized ? index : nullptr;
}

std::optional<CallTreeTarget> timelineCallTreeTarget(KsMainWindow *window)
{
    const auto *timeline = window->findChild<QObject *>(QString::fromLatin1(timelineName));
    return timeline ? static_cast<const Timeline *>(timeline)->callTreeTarget() : std::nullopt;
}

void previewTimelineCall(KsMainWindow *window, ssize_t entry)
{
    if (auto *timeline = window->findChild<QObject *>(QString::fromLatin1(timelineName), Qt::FindDirectChildrenOnly))
        static_cast<Timeline *>(timeline)->setCallTreeHover(entry);
}

#ifdef KS_HAS_TRACE_DETAILS
void inspectTimelineCall(KsMainWindow *window, ssize_t entry, ssize_t row, QWidget *origin, QWidget *focus)
{
    if (auto *timeline = window->findChild<QObject *>(QString::fromLatin1(timelineName)))
        static_cast<Timeline *>(timeline)->inspectCall(entry, row, origin, focus);
}

void followTimelineCall(KsMainWindow *window, ssize_t row, bool revealLane)
{
    if (auto *timeline = window->findChild<QObject *>(QString::fromLatin1(timelineName)))
        static_cast<Timeline *>(timeline)->followEvent(row, revealLane);
}
#endif
#endif
}

static CallTree *ensureCallTree(KsMainWindow *window)
{
    auto *panel = static_cast<CallTree *>(window->findChild<CallTreePanel *>(QString::fromLatin1(dockName)));
    if (!panel) {
        panel = new CallTree(window);
#ifdef KS_HAS_TRACE_DETAILS
#ifdef KS_HAS_TRACE_DETAILS_SESSION_PAGE
        window->addTraceDetailsTab(panel, QString::fromLatin1("Call Tree"), QStringLiteral("callTree"));
#else
        window->addTraceDetailsTab(panel, QString::fromLatin1("Call Tree"));
#endif
#ifdef KS_HAS_TRACE_DETAILS_COLUMN_ACTION
        window->setTraceDetailsColumnsAction(panel, QStringLiteral("callTree"), panel->columnsAction());
#endif
#ifdef KS_HAS_ADAPTIVE_TRACE_DETAILS
        window->setTraceDetailsFillSpace(panel);
#endif
#else
        window->addDockWidget(Qt::BottomDockWidgetArea, panel);
#endif
    }
    return panel;
}

void installCallTree(KsMainWindow *window)
{
#ifdef KS_HAS_TRACE_DETAILS
    ensureCallTree(window);
#endif
    const auto openCallTree = [](KsMainWindow *owner) { ensureCallTree(owner)->activate(); };
    window->addPluginMenu(QStringLiteral("Tools/FuncGraph Call Tree"), openCallTree);
#ifdef KS_HAS_COMMAND_PALETTE
    auto *openTree = new QAction(QStringLiteral("Open Call Tree"), window);
    QObject::connect(openTree, &QAction::triggered, window, [window, openCallTree] { openCallTree(window); });
    window->registerPaletteCommand(openTree, QStringLiteral("Analysis"), QStringLiteral("stack hierarchy 调用树 调用栈"));
#endif
}

#ifdef KS_HAS_TASK_TRACK_EXTENSION
void installTimeline(KsMainWindow *window)
{
    if (!window->findChild<QObject *>(QString::fromLatin1(timelineName)))
        new Timeline(window);
    window->addPluginMenu(QStringLiteral("Tools/FuncGraph Timeline"), [](KsMainWindow *owner) {
        if (auto *timeline = owner->findChild<QObject *>(QString::fromLatin1(timelineName)))
            static_cast<Timeline *>(timeline)->toggle();
    });
#ifdef KS_HAS_TRACE_DETAILS
    window->addPluginMenu(QStringLiteral("Tools/FuncGraph Range Analysis"), [](KsMainWindow *owner) {
        if (auto *timeline = owner->findChild<QObject *>(QString::fromLatin1(timelineName)))
            static_cast<Timeline *>(timeline)->showRangeAnalysis();
    });
#endif
}
#endif
