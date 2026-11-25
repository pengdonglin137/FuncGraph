#include <algorithm>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

#include <QComboBox>
#include <QDockWidget>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStringList>
#include <QTextBrowser>
#include <QTimer>
#include <QToolBar>
#include <QToolTip>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include "KsMainWindow.hpp"
#include "libkshark-tepdata.h"
#include "preset.hpp"

extern "C" {
#include <event-parse.h>
#include <trace-cmd.h>
}

namespace {
constexpr auto dockName = "funcgraph-call-tree";
constexpr ssize_t rowLimit = 50000;
constexpr ssize_t contextRows = 4096;
constexpr int itemLimit = 5000;
constexpr int entryRole = Qt::UserRole;
constexpr int exitRole = Qt::UserRole + 1;
enum Scope { Task, Cpu, All };
enum CallContext { TaskContext, SoftIrq, HardIrq, Nmi, UnknownContext };
constexpr unsigned int hardIrqFlag = 0x08, softIrqFlag = 0x10, nmiFlag = 0x40;

struct StreamEvents {
    kshark_data_stream *stream = nullptr;
    tep_handle *tep = nullptr;
    int entry = -1, retaddrEntry = -1, exit = -1;
};

struct Call {
    ssize_t entry, exit = -1;
    unsigned long long address, duration = 0;
    int depth, parent;
    bool hasDuration = false;
    CallContext context = UnknownContext;
};

struct Scan {
    std::vector<Call> calls;
    QHash<int, StreamEvents> streams;
    int incomplete = 0;
    bool lost = false;
};

#ifdef KS_HAS_TASK_TRACK_EXTENSION
const Scan *indexedTaskCalls(KsMainWindow *window, int stream, int pid);
#endif

StreamEvents streamEvents(kshark_context *context, int id)
{
    StreamEvents result;
    auto *stream = kshark_get_data_stream(context, id);
    if (!stream || !kshark_is_tep(stream))
        return result;
    result.stream = stream;
    result.tep = kshark_get_tep(stream);
    if (!result.tep)
        return result;
    auto idOf = [&result](const char *name) {
        const auto *event = tep_find_event_by_name(result.tep, "ftrace", name);
        return event ? event->id : -1;
    };
    result.entry = idOf("funcgraph_entry");
    result.retaddrEntry = idOf("fgraph_retaddr_entry");
    result.exit = idOf("funcgraph_exit");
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

QString functionName(tep_handle *tep, unsigned long long address)
{
    const char *symbol = tep ? tep_find_function(tep, address) : nullptr;
    return symbol ? QString::fromLocal8Bit(symbol) : QStringLiteral("0x%1").arg(address, 0, 16);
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

Scan scanCalls(kshark_entry **rows, ssize_t begin, ssize_t end, ssize_t first, ssize_t last,
               Scope scope, const kshark_entry *active)
{
    Scan result;
    kshark_context *context = nullptr;
    if (!kshark_instance(&context))
        return result;
    QHash<QPair<int, int>, QVector<int>> stacks;
    for (ssize_t row = begin; row < end; ++row) {
        const auto *entry = rows[row];
        if (active && scope != All && entry->stream_id != active->stream_id)
            continue;
        if (entry->event_id == KS_EVENT_OVERFLOW) {
            result.lost = true;
            for (auto stack = stacks.begin(); stack != stacks.end(); ++stack)
                if (stack.key().first == entry->stream_id)
                    stack.value().clear();
            continue;
        }
        if (entry->event_id < 0 || (active && scope == Task &&
            (entry->pid != active->pid || (entry->pid == 0 && entry->cpu != active->cpu))))
            continue;
        auto stream = result.streams.find(entry->stream_id);
        if (stream == result.streams.end())
            stream = result.streams.insert(entry->stream_id, streamEvents(context, entry->stream_id));
        const bool returning = entry->event_id == stream->exit;
        if (!returning && entry->event_id != stream->entry && entry->event_id != stream->retaddrEntry)
            continue;

        auto &stack = stacks[qMakePair(int(entry->stream_id), entry->pid ? entry->pid : -1 - entry->cpu)];
        InputLock lock(stream->stream->input_mutex);
        auto *input = kshark_get_tep_input(stream->stream);
        const std::unique_ptr<tep_record, decltype(&tracecmd_free_record)> record(
            input ? tracecmd_read_at(input, entry->offset, nullptr) : nullptr, &tracecmd_free_record);
        auto *event = tep_find_event(stream->tep, entry->event_id);
        unsigned long long address, rawDepth;
        const bool inRange = row >= first && row < last;
        if (!record || !event || tep_data_type(stream->tep, record.get()) != entry->event_id ||
            !field(event, record.get(), "func", address) || !field(event, record.get(), "depth", rawDepth) ||
            rawDepth > std::numeric_limits<int>::max()) {
            stack.clear();
            result.incomplete += inRange;
            continue;
        }
        const int depth = int(rawDepth);
        while (!stack.isEmpty() && (result.calls[stack.last()].depth > depth ||
               (!returning && result.calls[stack.last()].depth == depth)))
            stack.removeLast();
        if (!returning) {
            const int parent = !stack.isEmpty() && result.calls[stack.last()].depth == depth - 1 ? stack.last() : -1;
            stack.append(int(result.calls.size()));
            unsigned long long flags;
            const auto context = !field(tep_find_common_field(event, "common_flags"), record.get(), flags)
                ? UnknownContext : flags & nmiFlag ? Nmi : flags & hardIrqFlag ? HardIrq : flags & softIrqFlag ? SoftIrq : TaskContext;
            result.calls.push_back({row, -1, address, 0, depth, parent, false, context});
            continue;
        }
        if (stack.isEmpty() || result.calls[stack.last()].depth != depth) {
            result.incomplete += inRange;
            continue;
        }
        auto &call = result.calls[stack.takeLast()];
        if (call.address != address) {
            result.incomplete += inRange;
            continue;
        }
        call.exit = row;
        unsigned long long overrun;
        if (inRange && field(event, record.get(), "overrun", overrun) && overrun)
            ++result.incomplete;
        unsigned long long start, finish;
        if (field(event, record.get(), "calltime", start) && field(event, record.get(), "rettime", finish) && finish >= start) {
            call.hasDuration = true;
            call.duration = finish - start;
        }
    }
    return result;
}

#ifdef KS_HAS_TRACE_DETAILS
using CallTreePanel = QWidget;
#else
using CallTreePanel = QDockWidget;
#endif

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
        auto *bar = new QHBoxLayout;
        scope = new QComboBox(body);
        scope->addItems({QStringLiteral("Selected task"), QStringLiteral("Selected CPU"), QStringLiteral("All tasks")});
        bar->addWidget(scope);
        bar->addStretch();
        entryButton = new QPushButton(QStringLiteral("Go to entry"), body);
        exitButton = new QPushButton(QStringLiteral("Go to return"), body);
        bar->addWidget(entryButton);
        bar->addWidget(exitButton);
        layout->addLayout(bar);
        summary = new QLabel(body);
        summary->setObjectName(QStringLiteral("funcgraph-call-tree-summary"));
        summary->setWordWrap(true);
        layout->addWidget(summary);
        tree = new QTreeWidget(body);
        tree->setUniformRowHeights(true);
        tree->setHeaderLabels({QStringLiteral("Function"), QStringLiteral("Recorded duration"),
                              QStringLiteral("PID"), QStringLiteral("Entry CPU"), QStringLiteral("Entry time (s)")});
        tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        layout->addWidget(tree);

        timer.setSingleShot(true);
        timer.setInterval(75);
        auto schedule = [this] { if (isVisible() && !loading) timer.start(); };
        auto invalidate = [this, schedule] { cached = false; schedule(); };
        connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
        connect(scope, qOverload<int>(&QComboBox::currentIndexChanged), this, invalidate);
        connect(window->traceMarkers(), &KsDualMarkerSM::markersChanged, this, schedule);
        connect(window->traceMarkers(), &KsDualMarkerSM::markSwitchForView, this, schedule);
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        auto select = [this, schedule](size_t row) { selectedRow = row; schedule(); };
        connect(window->viewPtr(), &KsTraceViewer::select, this, select);
        connect(window, &KsMainWindow::traceRowRevealed, this, select);
        connect(window->traceMarkers(), &KsDualMarkerSM::markersChanged, this, [this] {
            selectedRow = -1;
        });
#endif
        connect(window->graphPtr()->glPtr()->model(), &QAbstractItemModel::modelReset, this, schedule);
        connect(window->traceDataStore(), &KsDataStore::updateWidgets, this, invalidate);
        connect(window, &KsMainWindow::traceRowsLoading, this, [this] {
            loading = true;
            selectedRow = -1;
            cached = false;
            timer.stop();
            tree->clear();
            summary->setText(QStringLiteral("Loading KernelShark trace…"));
        });
        connect(window, &KsMainWindow::traceRowsLoaded, this, [this, invalidate] { loading = false; invalidate(); });
        connect(window, &KsMainWindow::traceWindowClosing, this, [this] { delete this; });
        connect(tree, &QTreeWidget::currentItemChanged, this, [this] { updateButtons(); });
        connect(tree, &QTreeWidget::itemDoubleClicked, this, [this] { jump(entryRole); });
        connect(entryButton, &QPushButton::clicked, this, [this] { jump(entryRole); });
        connect(exitButton, &QPushButton::clicked, this, [this] { jump(exitRole); });
        updateButtons();
    }

    void focusRow(ssize_t row)
    {
        selectedRow = row;
        if (isVisible() && !loading)
            timer.start();
    }

    void activate()
    {
#ifdef KS_HAS_TRACE_DETAILS
        window->showTraceDetailsTab(this);
#else
        show();
        raise();
#endif
        if (!timer.isActive())
            timer.start();
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        CallTreePanel::showEvent(event);
        if (!loading)
            timer.start();
    }

private:
    void updateButtons()
    {
        const auto *item = tree->currentItem();
        entryButton->setEnabled(item && item->data(0, entryRole).isValid());
        exitButton->setEnabled(item && item->data(0, exitRole).isValid());
    }

    void jump(int role)
    {
        const auto *item = tree->currentItem();
        const auto *data = window->traceDataStore();
        if (!cached || loading || !item || !item->data(0, role).isValid())
            return;
        const auto row = item->data(0, role).toLongLong();
        if (row < 0 || row >= data->size())
            return;
        window->revealTraceRow(row);
        if (!(data->rows()[row]->visible & KS_TEXT_VIEW_FILTER_MASK))
            window->statusBar()->showMessage(QStringLiteral("The event list filter hides this row."), 5000);
    }

    void highlight(ssize_t row, kshark_entry **rows)
    {
        if (row == highlighted)
            return;
        highlighted = row;
        if (row < 0)
            return;
        const auto *active = rows[row];
        QTreeWidgetItem *match = nullptr;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            auto *item = *it;
            const auto first = item->data(0, entryRole).toLongLong();
            const auto last = item->data(0, exitRole);
            const auto *entry = rows[first];
            if (first == row || (last.isValid() && last.toLongLong() == row)) {
                match = item;
                break;
            }
            if (last.isValid() && first < row && row < last.toLongLong() &&
                entry->stream_id == active->stream_id && entry->pid == active->pid &&
                (entry->pid || entry->cpu == active->cpu))
                match = item;
        }
        if (!match) {
            tree->setCurrentItem(nullptr);
            return;
        }
        for (auto *parent = match->parent(); parent; parent = parent->parent())
            parent->setExpanded(true);
        tree->setCurrentItem(match);
        tree->scrollToItem(match);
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
            tree->clear();
            summary->setText(QStringLiteral("Open a trace-cmd file with function_graph events."));
            return;
        }
        auto *markers = window->traceMarkers();
        const auto markA = markers->markerAPos(), markB = markers->markerBPos();
        const bool between = markA >= 0 && markA < size && markB >= 0 && markB < size;
        const auto pos = markers->getState() == DualMarkerState::A ? markA : markB;
        const auto activeRow = pos >= 0 && pos < size ? pos : -1;
        const auto *active = activeRow >= 0 ? rows[activeRow] : nullptr;
        const auto focusRow = selectedRow >= 0 && selectedRow < size ? selectedRow : activeRow;
        const auto *histo = window->graphPtr()->glPtr()->model()->histo();
        const auto low = between ? std::min(rows[markA]->ts, rows[markB]->ts) : histo->min;
        const auto high = between ? std::max(rows[markA]->ts, rows[markB]->ts) : histo->max;
        const auto selection = static_cast<Scope>(scope->currentIndex());
        const auto *target = focusRow >= 0 ? rows[focusRow] : nullptr;
        const int stream = target && selection != All ? target->stream_id : -1;
        const int task = target && selection == Task ? target->pid : -1;
        const int cpu = target && (selection == Cpu || task == 0) ? target->cpu : -1;
        const ssize_t first = std::lower_bound(rows, rows + size, low,
            [](const kshark_entry *entry, int64_t time) { return entry->ts < time; }) - rows;
        const ssize_t last = std::upper_bound(rows + first, rows + size, high,
            [](int64_t time, const kshark_entry *entry) { return time < entry->ts; }) - rows;
        const ssize_t viewBegin = !between && last - first > rowLimit && activeRow >= first && activeRow < last
            ? std::clamp(activeRow - rowLimit / 2, first, last - rowLimit) : first;
        const ssize_t viewEnd = std::min(last, viewBegin + rowLimit);
        const auto key = std::make_tuple(low, high, between, selection, stream, task, cpu, viewBegin, viewEnd);
        if (cached && key == lastKey) {
            highlight(focusRow, rows);
            return;
        }
        cached = true;
        lastKey = key;
        highlighted = -2;
        tree->clear();
        const Scan *index = nullptr;
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        if (selection == Task && task > 0)
            index = indexedTaskCalls(window, stream, task);
#endif
        Scan local;
        if (!index)
            local = scanCalls(rows, std::max<ssize_t>(0, viewBegin - contextRows),
                std::min(size, viewEnd + contextRows), viewBegin, viewEnd, selection, target);
        const auto &result = index ? *index : local;
        std::vector<QTreeWidgetItem *> items(result.calls.size(), nullptr);
        int count = 0, open = 0;
        bool limited = viewBegin != first || viewEnd != last;
        for (size_t index = 0; index < result.calls.size(); ++index) {
            const auto &call = result.calls[index];
            const auto *entry = rows[call.entry];
            if (call.entry >= viewEnd || (call.exit >= 0 && call.exit < viewBegin) ||
                (selection == Cpu && target && entry->cpu != cpu) ||
                (index && call.exit < 0 && call.entry < viewBegin))
                continue;
            if (count == itemLimit) {
                limited = true;
                break;
            }
            ++count;
            open += call.exit < 0;
            auto *parent = call.parent >= 0 ? items[call.parent] : nullptr;
            auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
            items[index] = item;
            const auto tep = result.streams.value(entry->stream_id).tep;
            item->setText(0, functionName(tep, call.address));
            item->setText(1, call.hasDuration ? QStringLiteral("%1 µs").arg(double(call.duration) / 1000, 0, 'f', 3)
                                             : (call.exit < 0 ? QStringLiteral("Incomplete") : QStringLiteral("—")));
            item->setText(2, QString::number(entry->pid));
            item->setText(3, QString::number(entry->cpu));
            item->setText(4, QString::number(double(entry->ts) / 1e9, 'f', 9));
            item->setData(0, entryRole, qlonglong(call.entry));
            if (call.exit >= 0)
                item->setData(0, exitRole, qlonglong(call.exit));
            item->setToolTip(0, QStringLiteral("Stream %1; event row %2").arg(entry->stream_id).arg(call.entry));
        }
        QString text = between ? QStringLiteral("A–B range") : QStringLiteral("Visible time range");
        if (task >= 0)
            text += QStringLiteral(" · PID %1").arg(task);
        if (cpu >= 0)
            text += QStringLiteral(" · CPU %1").arg(cpu);
        if (stream >= 0)
            text += QStringLiteral(" · Stream %1").arg(stream);
        text += count ? QStringLiteral(" · %1 calls").arg(count) : QStringLiteral(" · No function calls found");
        if (limited)
            text += QStringLiteral(" · Partial results; narrow the range");
        if (result.lost || open || result.incomplete)
            text += QStringLiteral(" · Incomplete calls or missing events");
        if (!target && selection != All)
            text += QStringLiteral(" · Set a marker to follow a task or CPU");
        summary->setText(text);
        highlight(focusRow, rows);
    }

    KsMainWindow *window;
    QComboBox *scope;
    QLabel *summary;
    QTreeWidget *tree;
    QPushButton *entryButton, *exitButton;
    QTimer timer;
    bool loading = false, cached = false;
    ssize_t highlighted = -2;
    ssize_t selectedRow = -1;
    std::tuple<int64_t, int64_t, bool, Scope, int, int, int, ssize_t, ssize_t> lastKey;
};

#ifdef KS_HAS_TASK_TRACK_EXTENSION
constexpr auto timelineName = "funcgraph-timeline-controls";
constexpr int laneHeight = 23;
constexpr int allLevels = 0;
constexpr ssize_t indexRowLimit = 2000000;
enum WaitState { Blocked, Preempted, Runnable };

struct Wait {
    ssize_t out = -1, in = -1, wake = -1, reason = -1;
    WaitState state = Blocked;
    QString where;
    int ioWait = -1;
    bool hasWaking = false;
};

struct WaitIndex {
    std::vector<Wait> spans;
    bool partial = false;
};

QString eventDetails(tep_event *event, tep_record *record)
{
    trace_seq sequence;
    trace_seq_init(&sequence);
    const auto flags = event->flags;
    event->flags |= TEP_EVENT_FL_NOHANDLE;
    tep_print_event(event->tep, &sequence, record, "%s", TEP_PRINT_INFO);
    event->flags = flags;
    const QString text = QString::fromLocal8Bit(sequence.buffer);
    trace_seq_destroy(&sequence);
    return text;
}

WaitIndex scanWaits(kshark_entry **rows, ssize_t size, int streamId, int pid)
{
    WaitIndex result;
    kshark_context *context = nullptr;
    if (!kshark_instance(&context))
        return result;
    const auto stream = streamEvents(context, streamId);
    if (!stream.tep)
        return result;
    auto idOf = [&stream](const char *name) {
        const auto *event = tep_find_event_by_name(stream.tep, "sched", name);
        return event ? event->id : -1;
    };
    const int sw = idOf("sched_switch"), waking = idOf("sched_waking");
    const int wakeup = idOf("sched_wakeup"), wakeNew = idOf("sched_wakeup_new");
    const int reason = idOf("sched_blocked_reason");
    if (sw < 0)
        return result;
    Wait waiting;
    for (ssize_t row = 0; row < size; ++row) {
        const auto *entry = rows[row];
        if (entry->stream_id != streamId)
            continue;
        const int id = entry->event_id;
        if (id == KS_EVENT_OVERFLOW) {
            result.partial = true;
            waiting = {};
            continue;
        }
        if (id != sw && (waiting.out < 0 ||
            (id != waking && id != wakeup && id != wakeNew && id != reason)))
            continue;
        InputLock lock(stream.stream->input_mutex);
        auto *input = kshark_get_tep_input(stream.stream);
        const std::unique_ptr<tep_record, decltype(&tracecmd_free_record)> record(
            input ? tracecmd_read_at(input, entry->offset, nullptr) : nullptr, &tracecmd_free_record);
        if (!record || tep_data_type(stream.tep, record.get()) != id) {
            result.partial = true;
            waiting = {};
            continue;
        }
        auto *event = tep_find_event(stream.tep, id);
        unsigned long long previous, next, target;
        if (id == sw) {
            if (!field(event, record.get(), "prev_pid", previous) || !field(event, record.get(), "next_pid", next)) {
                waiting = {};
                result.partial = true;
                continue;
            }
            if (previous == unsigned(pid) && next != previous) {
                if (waiting.out >= 0)
                    result.partial = true;
                waiting = {};
                waiting.out = row;
                const QString details = eventDetails(event, record.get());
                const QString state = details.section(QStringLiteral("prev_state="), 1).section(QLatin1Char(' '), 0, 0);
                if (state.isEmpty()) {
                    waiting = {};
                    result.partial = true;
                } else if (state == QStringLiteral("R+")) {
                    waiting.state = Preempted;
                } else if (state == QStringLiteral("R")) {
                    waiting.state = Runnable;
                } else if (state.contains(QLatin1Char('Z')) || state.contains(QLatin1Char('X'))) {
                    waiting = {};
                }
            } else if (next == unsigned(pid) && waiting.out >= 0) {
                waiting.in = row;
                if (rows[waiting.out]->ts < entry->ts)
                    result.spans.push_back(std::move(waiting));
                waiting = {};
            }
            continue;
        }
        if (waiting.state != Blocked || !field(event, record.get(), "pid", target) || target != unsigned(pid))
            continue;
        if (id == reason && waiting.reason < 0 && waiting.wake < 0) {
            waiting.reason = row;
            const auto details = eventDetails(event, record.get());
            waiting.where = details.section(QStringLiteral("caller="), 1).trimmed().section(QLatin1Char(' '), 0, 0);
            if (waiting.where == QStringLiteral("0x0") || waiting.where == QStringLiteral("(null)") ||
                waiting.where == QStringLiteral("(nil)") || waiting.where == QStringLiteral("0"))
                waiting.where.clear();
            unsigned long long io;
            if ((field(event, record.get(), "io_wait", io) || field(event, record.get(), "iowait", io)) && io <= 1)
                waiting.ioWait = int(io);
        } else if (id != reason && (!waiting.hasWaking || id == waking)) {
            waiting.wake = row;
            waiting.hasWaking = id == waking;
        }
    }
    result.partial |= waiting.out >= 0;
    return result;
}

enum ColorMode { ByContext, ByName, ByCpu };

QString contextName(CallContext context)
{
    static const char *names[] = {"Task", "SoftIRQ", "HardIRQ", "NMI", "Unknown context"};
    return QString::fromLatin1(names[context]);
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

class FunctionDetails : public QWidget {
public:
    explicit FunctionDetails(KsMainWindow *window) : QWidget(window), window(window)
    {
        setObjectName(QStringLiteral("funcgraph-function-details"));
        auto *layout = new QVBoxLayout(this);
        auto *bar = new QHBoxLayout;
        preset = new QComboBox(this);
        preset->setObjectName(QStringLiteral("funcgraph-timeline-preset"));
        preset->setAccessibleName(QStringLiteral("Timeline preset"));
        preset->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        preset->setMinimumContentsLength(16);
        preset->setToolTip(QStringLiteral("The preset supplies source locations and prototypes; it does not filter or change the trace."));
        preset->addItem(QStringLiteral("Configured default"));
        preset->addItem(QStringLiteral("No preset"), QStringLiteral(""));
        if (qEnvironmentVariableIntValue(noStartupPreset))
            preset->setCurrentIndex(1);
        window->setProperty(timelinePresetProperty, preset->currentData());
        bar->addWidget(new QLabel(QStringLiteral("Preset:"), this));
        bar->addWidget(preset);
        bar->addStretch();
        entryButton = new QPushButton(QStringLiteral("Go to entry event"), this);
        returnButton = new QPushButton(QStringLiteral("Go to return event"), this);
        bar->addWidget(entryButton);
        bar->addWidget(returnButton);
        layout->addLayout(bar);
        text = new QTextBrowser(this);
        text->setObjectName(QStringLiteral("funcgraph-function-details-text"));
        text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        layout->addWidget(text, 1);
        connect(entryButton, &QPushButton::clicked, this, [this] { goTo(entryRow); });
        connect(returnButton, &QPushButton::clicked, this, [this] { goTo(returnRow); });
        connect(preset, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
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
            if (busy || pending)
                workerFailed(QStringLiteral("The metadata helper stopped."));
        });
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, this, [this] {
            workerFailed(QStringLiteral("Source lookup timed out."));
            worker.kill();
        });
        clear();
    }

    ~FunctionDetails() override
    {
        worker.disconnect(this);
        if (worker.state() != QProcess::NotRunning) {
            worker.kill();
            worker.waitForFinished(1000);
        }
    }

    void loadPresets()
    {
        if (!havePresets)
            ensureWorker();
    }

    void clear()
    {
        ++revision;
        pending.reset();
        entryRow = returnRow = -1;
        entryButton->setEnabled(false);
        returnButton->setEnabled(false);
        text->setPlainText(QStringLiteral("Select a function slice on the Timeline to inspect it."));
    }

    void inspect(const Scan &scan, ssize_t row)
    {
        const auto call = std::lower_bound(scan.calls.begin(), scan.calls.end(), row,
            [](const Call &candidate, ssize_t target) { return candidate.entry < target; });
        if (call == scan.calls.end() || call->entry != row || call->exit < 0) {
            clear();
            return;
        }
        auto **rows = window->traceDataStore()->rows();
        const auto *entry = rows[row];
        const auto *returned = rows[call->exit];
        const auto stream = scan.streams.value(entry->stream_id);
        arguments.clear();
        returnSite.clear();
        QString retaddr, retval;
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
                arguments = argumentWords(stream.tep, event, record);
                unsigned long long address, base;
                unsigned long size;
                const char *symbol = nullptr;
                if (!field(event, record, "retaddr", address))
                    return;
                retaddr = hexValue(address);
                if (tep_find_function_info(stream.tep, address, &symbol, &base, &size) && symbol && address >= base) {
                    retaddr = QStringLiteral("%1+%2 (%3)").arg(QString::fromLocal8Bit(symbol), hexValue(address - base), retaddr);
                    if (address - base <= size && size)
                        returnSite = QStringLiteral("%1+%2/%3").arg(QString::fromLocal8Bit(symbol), hexValue(address - base), hexValue(size));
                }
            });
            read(returned, [&](tep_event *event, tep_record *record) {
                unsigned long long value;
                if (field(event, record, "retval", value))
                    retval = hexValue(value);
            });
        }
        const std::unique_ptr<char, decltype(&std::free)> task(kshark_get_task(entry), &std::free);
        name = functionName(stream.tep, call->address);
        heading = QStringLiteral("<h3>%1</h3><table cellspacing='4'>").arg(name.toHtmlEscaped());
        heading += detailRow(QStringLiteral("Task"), QStringLiteral("%1 · PID %2 · Stream %3")
            .arg(task ? QString::fromLocal8Bit(task.get()) : QStringLiteral("Unknown"))
            .arg(entry->pid).arg(entry->stream_id));
        heading += detailRow(QStringLiteral("Entry → return CPU"), QStringLiteral("%1 → %2").arg(entry->cpu).arg(returned->cpu));
        heading += detailRow(QStringLiteral("Context · call depth"), QStringLiteral("%1 · %2").arg(contextName(call->context)).arg(call->depth));
        heading += detailRow(QStringLiteral("Elapsed (event timestamps)"), duration(double(returned->ts - entry->ts)));
        heading += detailRow(QStringLiteral("Recorded duration (tracer)"), call->hasDuration ? duration(double(call->duration)) : QString());
        heading += detailRow(QStringLiteral("Entry → return time"), QStringLiteral("%1 → %2 s")
            .arg(double(entry->ts) / 1e9, 0, 'f', 9).arg(double(returned->ts) / 1e9, 0, 'f', 9));
        heading += QStringLiteral("</table>");
        rawReturnAddress = retaddr;
        rawReturnValue = retval;
        stackHtml = QStringLiteral("<h4>Recorded call stack</h4>");
        std::vector<const Call *> stack;
        for (auto frame = &*call; frame; frame = frame->parent < 0 ? nullptr : &scan.calls[frame->parent])
            stack.push_back(frame);
        if (stack.back()->depth > 0)
            stackHtml += QStringLiteral("<p>Earlier frames not recorded in this stack.</p>");
        for (auto frame = stack.rbegin(); frame != stack.rend(); ++frame)
            stackHtml += QStringLiteral("%1 · <tt>%2</tt><br>").arg((*frame)->depth)
                .arg(functionName(stream.tep, (*frame)->address).toHtmlEscaped());
        entryRow = row;
        returnRow = call->exit;
        entryButton->setEnabled(true);
        returnButton->setEnabled(true);
        refresh();
        if (parentWidget()->isVisible())
            window->showTraceDetailsTab(this);
    }

private:
    static QString duration(double ns) { return QStringLiteral("%1 µs").arg(ns / 1000, 0, 'f', 3); }

    static QString detailRow(const QString &label, const QString &value, bool code = false)
    {
        auto contents = value.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
        if (value.isEmpty())
            contents = QStringLiteral("<i>Not recorded</i>");
        else if (code)
            contents = QStringLiteral("<tt>%1</tt>").arg(contents);
        return QStringLiteral("<tr><td><b>%1</b></td><td>%2</td></tr>").arg(label, contents);
    }

    void render(const QJsonObject &metadata = {}, const QString &status = {})
    {
        if (entryRow < 0)
            return;
        QString html = heading + QStringLiteral("<h4>Preset metadata</h4>");
        const auto names = metadata.value(QStringLiteral("argument_names")).toArray();
        const auto prototype = metadata.value(QStringLiteral("prototype")).toString();
        if (!prototype.isEmpty())
            html += QStringLiteral("<p><tt>%1</tt></p>").arg(prototype.toHtmlEscaped());
        bool haveSource = false;
        static const std::pair<const char *, const char *> sourceFields[] = {
            {"source", "Function source"}, {"caller_source", "Caller source"},
        };
        for (const auto &item : sourceFields) {
            QStringList locations;
            for (const auto &location : metadata.value(QString::fromLatin1(item.first)).toArray())
                locations.append(location.toString().toHtmlEscaped());
            if (!locations.isEmpty()) {
                haveSource = true;
                html += QStringLiteral("<p><b>%1</b><br><tt>%2</tt></p>")
                    .arg(QString::fromLatin1(item.second), locations.join(QStringLiteral("<br>")));
            }
        }
        if (!status.isEmpty() || (prototype.isEmpty() && !haveSource))
            html += QStringLiteral("<p><i>%1</i></p>").arg(status.isEmpty()
                ? QStringLiteral("No source or prototype resolved for this call with the active preset.") : status.toHtmlEscaped());
        QStringList words;
        for (int index = 0; index < arguments.size(); ++index) {
            auto label = QStringLiteral("arg%1").arg(index);
            if (index < names.size() && !names.at(index).toString().isEmpty())
                label += QStringLiteral(" (%1)").arg(names.at(index).toString());
            words.append(label + QStringLiteral(" = ") + arguments.at(index));
        }
        html += QStringLiteral("<h4>Recorded values</h4><table cellspacing='4'>") +
            detailRow(QStringLiteral("Return address"), rawReturnAddress, true) +
            detailRow(QStringLiteral("Arguments (raw)"), words.join(QLatin1Char('\n')), true) +
            detailRow(QStringLiteral("Return value (raw)"), rawReturnValue, true) +
            QStringLiteral("</table><p>Hexadecimal values are raw trace bits; argument names come from the preset.</p>") + stackHtml;
        text->setHtml(html);
    }

    void refresh()
    {
        if (entryRow < 0)
            return;
        render({}, QStringLiteral("Looking up source and prototype…"));
        pending = QJsonObject{{"id", ++revision}, {"op", "inspect"}, {"function", name}, {"return_site", returnSite},
            {"arguments", int(arguments.size())}, {"preset", QJsonValue::fromVariant(preset->currentData())}};
        ensureWorker();
    }

    void ensureWorker()
    {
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
        if (busy)
            return;
        QJsonObject request;
        if (!havePresets) {
            request = {{"id", 0}, {"op", "presets"}};
        } else if (pending) {
            request = *pending;
            pending.reset();
        } else {
            return;
        }
        busy = true;
        timeout.start(30000);
        worker.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    }

    void readMetadata()
    {
        while (worker.canReadLine()) {
            const auto response = QJsonDocument::fromJson(worker.readLine()).object();
            if (!response.value("id").isDouble())
                continue;
            timeout.stop();
            busy = false;
            const int id = response.value("id").toInt();
            const auto error = response.value("error").toString();
            if (id == 0) {
                havePresets = true;
                const QSignalBlocker blocker(preset);
                for (const auto &item : response.value("presets").toArray())
                    preset->addItem(item.toString(), item.toString());
                const auto defaultName = response.value("default").toString();
                if (!defaultName.isEmpty())
                    preset->setItemText(0, QStringLiteral("Default (%1)").arg(defaultName));
            } else if (id == revision) {
                render(response, error);
            }
            sendNext();
        }
    }

    void workerFailed(const QString &reason)
    {
        busy = false;
        pending.reset();
        timeout.stop();
        render({}, reason);
    }

    void goTo(ssize_t row)
    {
        const auto *data = window->traceDataStore();
        if (row < 0 || row >= data->size())
            return;
        window->showTraceDetailsTab(window->viewPtr());
        window->revealTraceRow(row);
        if (!(data->rows()[row]->visible & KS_TEXT_VIEW_FILTER_MASK))
            window->statusBar()->showMessage(QStringLiteral("The event list filter hides this row."), 5000);
    }

    KsMainWindow *window;
    QTextBrowser *text;
    QComboBox *preset;
    QPushButton *entryButton, *returnButton;
    ssize_t entryRow = -1, returnRow = -1;
    QString name, heading, stackHtml, rawReturnAddress, rawReturnValue, returnSite;
    QStringList arguments;
    QProcess worker;
    QTimer timeout;
    bool havePresets = false, busy = false;
    int revision = 0;
    std::optional<QJsonObject> pending;
};
#endif

class Timeline : public QObject {
public:
    explicit Timeline(KsMainWindow *window) : QObject(window), window(window), graph(window->graphPtr()->glPtr())
    {
        setObjectName(QString::fromLatin1(timelineName));
#ifdef KS_HAS_TRACE_DETAILS
        details = new FunctionDetails(window);
        window->addTraceDetailsTab(details, QStringLiteral("Function Details"));
#endif
        controls = new QToolBar(QStringLiteral("FuncGraph Timeline"), window);
        controls->setObjectName(QStringLiteral("funcgraph-timeline-toolbar"));
        controls->setMovable(false);
        task = new QComboBox(controls);
        task->setObjectName(QStringLiteral("funcgraph-timeline-task"));
        task->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        task->setMinimumContentsLength(22);
        task->setAccessibleName(QStringLiteral("Timeline task"));
        cpu = new QComboBox(controls);
        cpu->setAccessibleName(QStringLiteral("Timeline entry CPU"));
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
        color->setToolTip(QStringLiteral("Context colors: Task (blue), SoftIRQ (green), HardIRQ (orange), NMI (purple)."));
        status = new QLabel(controls);
        status->setObjectName(QStringLiteral("funcgraph-timeline-status"));
        controls->addWidget(new QLabel(QStringLiteral("Task: "), controls));
        controls->addWidget(task);
        controls->addWidget(cpu);
        controls->addWidget(new QLabel(QStringLiteral("Call depth: "), controls));
        controls->addWidget(depth);
        controls->addWidget(new QLabel(QStringLiteral("Color: "), controls));
        controls->addWidget(color);
        controls->addSeparator();
        controls->addWidget(status);
        window->addToolBar(Qt::TopToolBarArea, controls);
        controls->hide();
        controls->toggleViewAction()->setVisible(false);

        graph->installEventFilter(this);
        connect(graph, &KsGLWidget::paintTaskExtension, this, &Timeline::paint);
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
        auto select = [this](size_t row) { picked.reset(); selected = row; graph->update(); };
        connect(window, &KsMainWindow::traceRowRevealed, this, select);
        connect(window->viewPtr(), &KsTraceViewer::select, this, select);
        auto followMarker = [this] {
            picked.reset();
            auto *markers = this->window->traceMarkers();
            selected = markers->getState() == DualMarkerState::A ? markers->markerAPos() : markers->markerBPos();
            graph->update();
        };
        connect(window->traceMarkers(), &KsDualMarkerSM::markersChanged, this, followMarker);
        connect(window->traceMarkers(), &KsDualMarkerSM::markSwitchForView, this, followMarker);
        connect(controls, &QToolBar::visibilityChanged, this, [this](bool visible) {
            if (!visible && controls->isHidden() && enabled)
                close();
        });
        connect(task, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { rebuild(); });
        connect(cpu, qOverload<int>(&QComboBox::currentIndexChanged), graph, qOverload<>(&QWidget::update));
        connect(color, qOverload<int>(&QComboBox::currentIndexChanged), graph, qOverload<>(&QWidget::update));
        connect(depth, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { applyLayout(); });
        connect(window, &KsMainWindow::traceRowsLoading, this, [this] {
            loading = true;
            clearIndex();
            graph->setTaskExtension(-1, -1, 0);
        });
        connect(window, &KsMainWindow::traceRowsLoaded, this, [this] {
            loading = false;
            if (enabled)
                populate();
        });
        connect(window->traceDataStore(), &KsDataStore::updateWidgets, this, [this](KsDataStore *) {
            clearIndex();
            if (!loading && enabled)
                QTimer::singleShot(0, this, [this] { if (!loading && enabled) populate(stream, pid); });
        });
        connect(window, &KsMainWindow::traceWindowClosing, this, [this] {
            enabled = false;
#ifdef KS_HAS_TRACE_DETAILS
            delete details;
#endif
            delete controls;
            delete this;
        });
    }

    bool isCurrent(int streamId, int taskId) const {return enabled && stream == streamId && pid == taskId;}

    void open(int streamId = -1, int taskId = -1)
    {
        if (enabled && streamId < 0) {
            close();
            return;
        }
        enabled = true;
#ifdef KS_HAS_TRACE_DETAILS
        details->loadPresets();
#endif
        controls->show();
        populate(streamId, taskId);
    }

    const Scan *callsFor(int streamId, int taskId) const
    {
        return isCurrent(streamId, taskId) && !loading && indexed ? &calls : nullptr;
    }

private:
    struct Slice {
        ssize_t entry, end;
        QString name;
        uint32_t hash;
        CallContext context;
    };

    struct Hit {
        QRect rect;
        ssize_t row, callRow;
        QString label;
        int64_t start, end;
    };

    void close()
    {
        enabled = false;
        controls->hide();
        applyLayout();
    }

    void populate(int preferredStream = -1, int preferredPid = -1)
    {
        const auto *data = window->traceDataStore();
        auto **rows = data->rows();
        if (preferredStream < 0) {
            auto *markers = window->traceMarkers();
            const auto row = markers->getState() == DualMarkerState::A ? markers->markerAPos() : markers->markerBPos();
            if (row >= 0 && row < data->size()) {
                preferredStream = rows[row]->stream_id;
                preferredPid = rows[row]->pid;
            }
        }
        QSignalBlocker block(task);
        task->clear();
        QMap<QPair<int, int>, const kshark_entry *> tasks;
        QHash<int, StreamEvents> events;
        kshark_context *context = nullptr;
        kshark_instance(&context);
        for (ssize_t row = 0; row < std::min(data->size(), indexRowLimit); ++row) {
            const auto *entry = rows[row];
            if (entry->pid <= 0)
                continue;
            const auto key = qMakePair(int(entry->stream_id), int(entry->pid));
            if (!events.contains(key.first) && context)
                events.insert(key.first, streamEvents(context, key.first));
            const auto event = events.constFind(key.first);
            if (!tasks.contains(key) || (event != events.cend() &&
                (entry->event_id == event->entry || entry->event_id == event->retaddrEntry)))
                tasks[key] = entry;
        }
        int preferred = -1, pos = 0, withCalls = -1;
        for (auto it = tasks.cbegin(); it != tasks.cend(); ++it, ++pos) {
            const auto key = it.key();
            const std::unique_ptr<char, decltype(&std::free)> name(kshark_get_task(it.value()), std::free);
            task->addItem(QStringLiteral("%1 · PID %2 · Stream %3")
                .arg(name ? QString::fromLocal8Bit(name.get()) : QStringLiteral("Task")).arg(key.second).arg(key.first),
                QVariantList{key.first, key.second});
            if (key.first == preferredStream && key.second == preferredPid)
                preferred = pos;
            const auto event = events.constFind(key.first);
            if (withCalls < 0 && event != events.cend() &&
                (it.value()->event_id == event->entry || it.value()->event_id == event->retaddrEntry))
                withCalls = pos;
        }
        task->setCurrentIndex(preferred >= 0 ? preferred : std::max(withCalls, 0));
        rebuild();
    }

    void clearIndex()
    {
#ifdef KS_HAS_TRACE_DETAILS
        details->clear();
#endif
        picked.reset();
        calls = {};
        waits = {};
        lanes.clear();
        depth->setItemText(0, QStringLiteral("All levels"));
        hits.clear();
        selected = -1;
        indexed = false;
    }

    void rebuild()
    {
        const auto choice = task->currentData().toList();
        if (!enabled || loading || choice.size() != 2) {
            status->setText(QStringLiteral("Open a trace to select a task"));
            applyLayout();
            return;
        }
        if (indexed && choice[0].toInt() == stream && choice[1].toInt() == pid) {
            applyLayout();
            return;
        }
        clearIndex();
        stream = choice[0].toInt();
        pid = choice[1].toInt();
        const auto *data = window->traceDataStore();
        const ssize_t limit = std::min(data->size(), indexRowLimit);
        auto **rows = data->rows();
        kshark_entry target{};
        target.stream_id = stream;
        target.pid = pid;
        calls = scanCalls(rows, 0, limit, 0, limit, Task, &target);
        waits = scanWaits(rows, limit, stream, pid);
        QMap<int, bool> cpus;
        for (const auto &call : calls.calls) {
            if (call.exit < 0 || rows[call.exit]->ts < rows[call.entry]->ts)
                continue;
            const auto *entry = rows[call.entry];
            cpus[entry->cpu] = true;
            const auto name = functionName(calls.streams.value(stream).tep, call.address);
            lanes[call.depth].push_back({call.entry, call.exit, name, sliceNameHash(name), call.context});
        }
        for (const auto &wait : waits.spans)
            cpus[rows[wait.out]->cpu] = true;
        const auto cpuId = cpu->currentData();
        QSignalBlocker block(cpu);
        cpu->clear();
        cpu->addItem(QStringLiteral("All CPUs"), -1);
        for (const auto id : cpus.keys())
            cpu->addItem(QStringLiteral("CPU %1").arg(id), id);
        cpu->setCurrentIndex(std::max(0, cpu->findData(cpuId)));
        depth->setEnabled(!lanes.empty());
        if (!lanes.empty())
            depth->setItemText(0, QStringLiteral("All levels (%1)").arg(lanes.size()));
        QString text = lanes.empty() ? QStringLiteral("No complete calls for this task")
                                          : QStringLiteral("Calls · off-CPU · wake-up");
        if (waits.spans.empty())
            text += QStringLiteral(" · no complete off-CPU intervals");
        if (limit < data->size() || waits.partial || calls.lost || calls.incomplete ||
            std::any_of(calls.calls.begin(), calls.calls.end(), [](const Call &call) { return call.exit < 0; }))
            text += QStringLiteral(" · partial data");
        status->setText(text);
        indexed = true;
        auto *traceGraph = window->graphPtr();
        if (!graph->_streamPlots.value(stream)._taskList.contains(pid))
            traceGraph->addTaskPlot(stream, pid);
        applyLayout();
        traceGraph->scrollToTaskExtension();
    }

    int levels() const
    {
        const int available = int(lanes.size());
        const int requested = depth->currentData().toInt();
        return requested == allLevels ? available : std::min(available, requested);
    }

    void applyLayout()
    {
        hits.clear();
        const int height = enabled && indexed && !loading ? (levels() + 1) * laneHeight + 3 : 0;
        graph->setTaskExtension(stream, pid, height);
        window->graphPtr()->updateGeom();
    }

    ssize_t activeCall(int64_t time, kshark_entry **rows) const
    {
        for (auto lane = lanes.rbegin(); lane != lanes.rend(); ++lane) {
            const auto &slices = lane->second;
            const auto call = std::lower_bound(slices.begin(), slices.end(), time,
                [rows](const Slice &slice, int64_t value) { return rows[slice.end]->ts <= value; });
            if (call != slices.end() && rows[call->entry]->ts <= time)
                return call->entry;
        }
        return -1;
    }

    void paint(QPainter *painter, const QRect &plot)
    {
        hits.clear();
        const auto *histo = graph->model()->histo();
        if (!indexed || loading || histo->bin_size <= 0)
            return;
        auto **rows = window->traceDataStore()->rows();
        auto xOf = [&](int64_t time) {
            if (time <= histo->min)
                return int64_t(plot.left());
            if (time > histo->max)
                return int64_t(plot.right());
            return plot.left() + std::min<int64_t>((time - histo->min) / histo->bin_size, plot.width() - 1);
        };
        auto label = [&](int lane, const QString &name) {
            const int top = plot.top() + lane * laneHeight;
            painter->fillRect(QRect(0, top, plot.right() + 1, laneHeight), lane % 2 ? QColor("#edf2f7") : QColor("#f6f8fb"));
            painter->setPen(QColor("#36465a"));
            painter->drawText(QRect(8, top, std::max(0, plot.left() - 14), laneHeight), Qt::AlignVCenter,
                painter->fontMetrics().elidedText(name, Qt::ElideRight, std::max(0, plot.left() - 14)));
        };
        auto box = [&](int lane, int64_t start, int64_t end, const QColor &fill, const QString &text,
                       bool isSelected) {
            const int left = xOf(start), right = xOf(end);
            const QRect rect(left, plot.top() + lane * laneHeight + 2,
                std::max(1, right - left), laneHeight - 4);
            const auto clipped = rect.intersected(plot);
            painter->fillRect(clipped, fill);
            painter->setPen(isSelected ? Qt::black : QColor("#243246"));
            if (isSelected && clipped.width() > 2)
                painter->drawRect(clipped.adjusted(0, 0, -1, -1));
            if (clipped.width() > 24)
                painter->drawText(clipped.adjusted(4, 0, -3, 0), Qt::AlignVCenter,
                    painter->fontMetrics().elidedText(text, Qt::ElideRight, clipped.width() - 7));
            return clipped;
        };
        const int cpuFilter = cpu->currentData().toInt();
        const auto colorMode = ColorMode(color->currentData().toInt());
        const int visibleLevels = levels();
        auto depthLane = lanes.cbegin();
        for (int lane = 1; lane <= visibleLevels; ++lane, ++depthLane) {
            const auto &[recordedDepth, slices] = *depthLane;
            label(lane, QStringLiteral("Call depth %1").arg(recordedDepth));
            auto it = std::lower_bound(slices.begin(), slices.end(), histo->min,
                [rows](const Slice &slice, int64_t time) { return rows[slice.end]->ts < time; });
            auto drawSlice = [&](const Slice &slice) {
                const auto *entry = rows[slice.entry];
                const auto finish = rows[slice.end]->ts;
                const bool highlight = selected == slice.entry || selected == slice.end;
                const auto fill = sliceColor(slice.hash, slice.context, entry->cpu, colorMode);
                const auto rect = box(lane, entry->ts, finish, fill, slice.name, highlight);
                const auto tip = QStringLiteral("%1\nDepth %2 · CPU %3 · %4 µs elapsed · %5")
                    .arg(slice.name).arg(recordedDepth).arg(entry->cpu).arg(double(finish - entry->ts) / 1000, 0, 'f', 3)
                    .arg(contextName(slice.context));
                hits.push_back({rect, slice.entry, slice.entry, tip, entry->ts, finish});
            };
            const Slice *group = nullptr;
            int pixel = -1, count = 0;
            bool groupSelected = false;
            auto flushGroup = [&] {
                if (count == 1) {
                    drawSlice(*group);
                } else if (count > 1) {
                    const auto start = rows[group->entry]->ts;
                    const auto rect = box(lane, start, start, QColor("#737373"), {}, groupSelected);
                    hits.push_back({rect, -1, -1, QStringLiteral("%1 calls · click to zoom in").arg(count), start, start});
                }
                count = 0;
                groupSelected = false;
            };
            for (; it != slices.end() && rows[it->entry]->ts <= histo->max; ++it) {
                const auto *entry = rows[it->entry];
                if (cpuFilter >= 0 && entry->cpu != cpuFilter)
                    continue;
                const auto finish = rows[it->end]->ts;
                const int startPixel = xOf(entry->ts);
                const bool subpixel = xOf(finish) == startPixel;
                if (!subpixel) {
                    flushGroup();
                    drawSlice(*it);
                    continue;
                }
                if (pixel != startPixel)
                    flushGroup();
                if (count == 0)
                    group = &*it;
                pixel = startPixel;
                ++count;
                groupSelected |= selected == it->entry || selected == it->end;
            }
            flushGroup();
        }
        const int lane = 0;
        label(lane, QStringLiteral("Off-CPU"));
        auto first = std::lower_bound(waits.spans.begin(), waits.spans.end(), histo->min,
            [rows](const Wait &wait, int64_t time) { return rows[wait.in]->ts < time; });
        int lastPixel = -1;
        for (; first != waits.spans.end() && rows[first->out]->ts <= histo->max; ++first) {
            const auto &wait = *first;
            const auto *out = rows[wait.out];
            if (cpuFilter >= 0 && out->cpu != cpuFilter)
                continue;
            const int64_t end = rows[wait.in]->ts;
            const int pixel = xOf(out->ts);
            if (pixel == lastPixel && wait.reason != selected && wait.out != selected && wait.wake != selected)
                continue;
            lastPixel = pixel;
            const bool blocked = wait.state == Blocked;
            const auto state = blocked ? QStringLiteral("Blocked") : wait.state == Preempted
                ? QStringLiteral("Preempted") : QStringLiteral("Runnable");
            const auto text = wait.where.isEmpty() ? state : state + QStringLiteral(" · ") + wait.where;
            auto details = text + QStringLiteral("\n%1 µs off-CPU").arg(double(end - out->ts) / 1000, 0, 'f', 3);
            if (blocked) {
                details += QStringLiteral("\nI/O wait: %1").arg(wait.ioWait < 0 ? QStringLiteral("unknown") :
                    wait.ioWait ? QStringLiteral("yes") : QStringLiteral("no"));
                if (wait.wake < 0)
                    details += QStringLiteral("\nNo wake-up event recorded");
            }
            const int64_t wakeTime = wait.wake >= 0 ? rows[wait.wake]->ts : end;
            const auto callRow = activeCall(out->ts, rows);
            if (wakeTime >= histo->min) {
                const auto rect = box(lane, out->ts, wakeTime, blocked ? QColor("#9aa3ad") : QColor("#f2c14e"),
                    text, selected == wait.out || (wait.reason >= 0 && selected == wait.reason));
                hits.push_back({rect, wait.reason >= 0 ? wait.reason : wait.out, callRow, details, out->ts, wakeTime});
            }
            if (wait.wake >= 0 && wakeTime <= histo->max) {
                const auto rect = box(lane, wakeTime, end, QColor("#a6ccad"), QStringLiteral("Woken · runnable"),
                    selected == wait.wake || selected == wait.in);
                hits.push_back({rect, wait.wake, callRow, details + QStringLiteral("\nWoken · waiting to run"), wakeTime, end});
            }
        }
    }

    const Hit *hit(const QPoint &point) const
    {
        if (!graph->taskExtensionRect().contains(point))
            return nullptr;
        for (auto it = hits.rbegin(); it != hits.rend(); ++it)
            if (it->rect.contains(point))
                return &*it;
        return nullptr;
    }

    bool eventFilter(QObject *, QEvent *event) override
    {
        if (!enabled || !indexed || loading)
            return false;
        if (event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_F && !key->isAutoRepeat() && graph->hasFocus() && picked &&
                !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) &&
                !window->graphPtr()->isBusy() && graph->zoomToTimeRange(picked->first, picked->second)) {
                key->accept();
                return true;
            }
        } else if (event->type() == QEvent::ToolTip) {
            auto *help = static_cast<QHelpEvent *>(event);
            if (const auto *shape = hit(help->pos())) {
                QToolTip::showText(help->globalPos(), shape->label, graph, shape->rect);
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonPress) {
            press = static_cast<QMouseEvent *>(event)->pos();
        } else if (event->type() == QEvent::MouseButtonDblClick) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton || !graph->taskExtensionRect().contains(mouse->pos()))
                return false;
            press = QPoint(-1000, -1000);
            if (const auto *shape = hit(mouse->pos()); shape && shape->row >= 0)
                graph->zoomToTimeRange(shape->start, shape->end);
            return true;
        } else if (event->type() == QEvent::MouseButtonRelease) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton || (press - mouse->pos()).manhattanLength() >= 4)
                return false;
            const auto *shape = hit(mouse->pos());
            if (!shape || hit(press) != shape)
                return false;
            const auto row = shape->row, callRow = shape->callRow;
            if (row < 0) {
                const int bin = mouse->pos().x() - graph->taskExtensionRect().left();
                QTimer::singleShot(0, this, [this, bin] {
                    if (enabled && indexed && !loading)
                        graph->model()->zoomIn(0.6, bin);
                });
                return false;
            }
            const auto *entry = window->traceDataStore()->rows()[row];
            const auto offset = entry->offset;
            const int streamId = entry->stream_id;
            const auto range = std::make_pair(shape->start, shape->end);
            QTimer::singleShot(0, this, [this, row, callRow, offset, streamId, range] {
                const auto *data = window->traceDataStore();
                if (loading || !indexed || row >= data->size() || data->rows()[row]->offset != offset ||
                    data->rows()[row]->stream_id != streamId)
                    return;
                window->revealTraceRow(row);
                picked = range;
#ifdef KS_HAS_TRACE_DETAILS
                if (row == callRow)
                    details->inspect(calls, row);
                else
                    details->clear();
#endif
                if (callRow >= 0) {
                    if (auto *panel = window->findChild<CallTreePanel *>(QString::fromLatin1(dockName)))
                        static_cast<CallTree *>(panel)->focusRow(callRow);
                }
                if (!(data->rows()[row]->visible & KS_TEXT_VIEW_FILTER_MASK))
                    window->statusBar()->showMessage(QStringLiteral("The event list filter hides this row."), 5000);
            });
        }
        return false;
    }

    KsMainWindow *window;
    KsGLWidget *graph;
    QToolBar *controls;
    QComboBox *task, *cpu, *depth, *color;
    QLabel *status;
#ifdef KS_HAS_TRACE_DETAILS
    FunctionDetails *details;
#endif
    bool enabled = false, loading = false, indexed = false;
    int stream = -1, pid = -1;
    ssize_t selected = -1;
    QPoint press;
    std::optional<std::pair<int64_t, int64_t>> picked;
    Scan calls;
    WaitIndex waits;
    std::map<int, std::vector<Slice>> lanes;
    std::vector<Hit> hits;
};

const Scan *indexedTaskCalls(KsMainWindow *window, int stream, int pid)
{
    const auto *timeline = window->findChild<QObject *>(QString::fromLatin1(timelineName));
    return timeline ? static_cast<const Timeline *>(timeline)->callsFor(stream, pid) : nullptr;
}
#endif
}

static CallTree *ensureCallTree(KsMainWindow *window)
{
    auto *panel = static_cast<CallTree *>(window->findChild<CallTreePanel *>(QString::fromLatin1(dockName)));
    if (!panel) {
        panel = new CallTree(window);
#ifdef KS_HAS_TRACE_DETAILS
        window->addTraceDetailsTab(panel, QStringLiteral("Call Tree"));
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
    window->addPluginMenu(QStringLiteral("Tools/FuncGraph Call Tree"), [](KsMainWindow *owner) {
        ensureCallTree(owner)->activate();
    });
}

#ifdef KS_HAS_TASK_TRACK_EXTENSION
void installTimeline(KsMainWindow *window)
{
    if (!window->findChild<QObject *>(QString::fromLatin1(timelineName)))
        new Timeline(window);
    window->addPluginMenu(QStringLiteral("Tools/FuncGraph Timeline"), [](KsMainWindow *owner) {
        if (auto *timeline = owner->findChild<QObject *>(QString::fromLatin1(timelineName)))
            static_cast<Timeline *>(timeline)->open();
    });
}
#endif
