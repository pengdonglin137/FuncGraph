#include <algorithm>
#include <array>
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
#include <QAbstractTableModel>
#include <QAction>
#include <QCache>
#include <QCheckBox>
#include <QComboBox>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QHash>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintEngine>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QResizeEvent>
#include <QRegularExpression>
#include <QScreen>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QSettings>
#include <QSplitter>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QStringList>
#include <QTabBar>
#include <QTableView>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextDocument>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUrl>
#include <QVBoxLayout>
#include <QVector>
#include <QtMath>

#include "KsMainWindow.hpp"
#include "libkshark-tepdata.h"
#include "preset.hpp"
#include "report.hpp"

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
enum Scope { Task, Cpu, All };
enum CallContext : uint8_t { TaskContext, SoftIrq, HardIrq, Nmi, UnknownContext };
enum RescheduleEndpoint : uint8_t { EntryReschedule = 1, ReturnReschedule = 2 };
constexpr unsigned int hardIrqFlag = 0x08, softIrqFlag = 0x10, nmiFlag = 0x40;
constexpr unsigned int ambiguousReschedFlag = 0x02, needReschedFlag = 0x04, preemptReschedFlag = 0x20;

QString traceTimestamp(int64_t time)
{
    const auto magnitude = time < 0 ? uint64_t(-(time + 1)) + 1 : uint64_t(time);
    constexpr uint64_t nsPerSecond = 1000000000;
    return QStringLiteral("%1%2.%3 s").arg(time < 0 ? QStringLiteral("−") : QString())
        .arg(magnitude / nsPerSecond).arg(magnitude % nsPerSecond, 9, 10, QLatin1Char('0'));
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
};

struct CallFields {
    tep_format_field *func = nullptr, *depth = nullptr, *flags = nullptr;
    tep_format_field *overrun = nullptr, *calltime = nullptr, *rettime = nullptr;
};

struct StreamEvents {
    kshark_data_stream *stream = nullptr;
    tep_handle *tep = nullptr;
    int entry = -1, retaddrEntry = -1, exit = -1;
    CallFields entryFields, retaddrFields, exitFields;
};

struct Call {
    ssize_t entry, exit = -1;
    unsigned long long address, duration = 0;
    int depth, parent, recordedRootDepth;
    bool hasDuration = false;
    CallContext context = UnknownContext;
    uint8_t rescheduleSamples = 0;
};

struct RescheduleReference {
    uint32_t callIndex : 31;
    uint32_t returning : 1;
};

struct CallBlock {
    ssize_t lastReturn = -1;
    uint64_t symbolLow = 0, symbolHigh = 0;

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
    std::vector<CallBlock> blocks;
    std::vector<RescheduleReference> rescheduleOrder;
    QHash<int, StreamEvents> streams;
    int incomplete = 0;
    bool lost = false;
};

#ifdef KS_HAS_TASK_TRACK_EXTENSION
const Scan *indexedTaskCalls(KsMainWindow *window, int stream, int pid);

struct PageReading {
    size_t page;
    int scroll;
};

struct DetailsReading {
    QString page;
    std::optional<PageReading> stack, callees;
};

#ifdef KS_HAS_TRACE_DETAILS
void inspectTimelineCall(KsMainWindow *window, ssize_t row);
#endif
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
    auto load = [&result](const char *name, int &id, CallFields &layout, bool returning) {
        auto *event = tep_find_event_by_name(result.tep, "ftrace", name);
        if (!event)
            return;
        id = event->id;
        layout.func = tep_find_field(event, "func");
        layout.depth = tep_find_field(event, "depth");
        layout.flags = tep_find_common_field(event, "common_flags");
        if (returning) {
            layout.overrun = tep_find_field(event, "overrun");
            layout.calltime = tep_find_field(event, "calltime");
            layout.rettime = tep_find_field(event, "rettime");
        }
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

QString sliceLabel(const QString &name)
{
    if (!name.contains(QLatin1Char('.')))
        return name;
    static const QRegularExpression suffix(QStringLiteral(
        R"((?:\.(?:isra|constprop|part|clone|lto|lto_priv)\.\d+|\.(?:cold|hot)(?:\.\d+)?|\.llvm\.[0-9a-fA-F]+)+\z)"));
    const auto match = suffix.match(name);
    return match.hasMatch() && match.capturedStart() > 0 ? name.left(match.capturedStart()) : name;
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

class CallScanner {
public:
    CallScanner() { kshark_instance(&context); }
#ifdef KS_HAS_TASK_TRACK_EXTENSION
    CallScanner(int streamId, int pid) : CallScanner()
    {
        taskPid = pid;
        if (context) {
            taskStream = streamEvents(context, streamId);
            result.streams.insert(streamId, taskStream);
        }
    }

    void readTask(const kshark_entry *entry, ssize_t row)
    {
        if (entry->event_id == KS_EVENT_OVERFLOW) {
            result.lost = true;
            taskStack.clear();
        } else if (entry->pid == taskPid && entry->event_id >= 0 && taskStream.tep) {
            decode(taskStream, taskStack, entry, row, true, true);
        }
    }
#endif
    void read(const kshark_entry *entry, ssize_t row, bool inRange, Scope scope, const kshark_entry *active);
    Scan result;

private:
    void decode(const StreamEvents &stream, QVector<int> &stack, const kshark_entry *entry, ssize_t row,
                bool inRange, bool indexReschedule = false);
    kshark_context *context = nullptr;
    QHash<QPair<int, int>, QVector<int>> stacks;
#ifdef KS_HAS_TASK_TRACK_EXTENSION
    int taskPid = -1;
    StreamEvents taskStream;
    QVector<int> taskStack;
#endif
};

void CallScanner::read(const kshark_entry *entry, ssize_t row, bool inRange, Scope scope, const kshark_entry *active)
{
    if (!context || (active && scope != All && entry->stream_id != active->stream_id))
        return;
    if (entry->event_id == KS_EVENT_OVERFLOW) {
        result.lost = true;
        for (auto stack = stacks.begin(); stack != stacks.end(); ++stack)
            if (stack.key().first == entry->stream_id)
                stack.value().clear();
        return;
    }
    if (entry->event_id < 0 || (active && scope == Task &&
        (entry->pid != active->pid || (entry->pid == 0 && entry->cpu != active->cpu))))
        return;
    auto stream = result.streams.find(entry->stream_id);
    if (stream == result.streams.end())
        stream = result.streams.insert(entry->stream_id, streamEvents(context, entry->stream_id));
    if (!stream->tep || (entry->event_id != stream->exit && entry->event_id != stream->entry &&
                         entry->event_id != stream->retaddrEntry))
        return;
    decode(*stream, stacks[qMakePair(int(entry->stream_id), entry->pid ? entry->pid : -1 - entry->cpu)], entry, row, inRange);
}

void CallScanner::decode(const StreamEvents &stream, QVector<int> &stack, const kshark_entry *entry, ssize_t row,
                         bool inRange, bool indexReschedule)
{
    const bool returning = entry->event_id == stream.exit;
    const auto *layout = returning ? &stream.exitFields : entry->event_id == stream.entry ? &stream.entryFields
        : entry->event_id == stream.retaddrEntry ? &stream.retaddrFields : nullptr;
    if (!layout)
        return;
    InputLock lock(stream.stream->input_mutex);
    const auto record = readExactRecordLocked(stream.stream, entry);
    unsigned long long address, rawDepth;
    if (!record || tep_data_type(stream.tep, record.get()) != entry->event_id ||
        !field(layout->func, record.get(), address) || !field(layout->depth, record.get(), rawDepth) ||
        rawDepth > std::numeric_limits<int>::max()) {
        stack.clear();
        result.incomplete += inRange;
        return;
    }
    const int depth = int(rawDepth);
    while (!stack.isEmpty() && (result.calls[stack.last()].depth > depth ||
           (!returning && result.calls[stack.last()].depth == depth)))
        stack.removeLast();
    if (!returning) {
        const int parent = !stack.isEmpty() && result.calls[stack.last()].depth == depth - 1 ? stack.last() : -1;
        stack.append(int(result.calls.size()));
        unsigned long long flags = 0;
        const bool flagsRecorded = field(layout->flags, record.get(), flags) && flags <= 0xff;
        const auto context = !flagsRecorded
            ? UnknownContext : flags & nmiFlag ? Nmi : flags & hardIrqFlag ? HardIrq : flags & softIrqFlag ? SoftIrq : TaskContext;
        const uint8_t sample = flagsRecorded && hasRescheduleRequest(flags) ? EntryReschedule : 0;
        const int recordedRootDepth = parent >= 0 ? result.calls[parent].recordedRootDepth : depth;
        result.calls.push_back({row, -1, address, 0, depth, parent, recordedRootDepth, false, context, sample});
        if (indexReschedule && sample)
            result.rescheduleOrder.push_back({uint32_t(stack.last()), 0});
        return;
    }
    if (stack.isEmpty() || result.calls[stack.last()].depth != depth) {
        result.incomplete += inRange;
        return;
    }
    const int callIndex = stack.takeLast();
    auto &call = result.calls[callIndex];
    if (call.address != address) {
        result.incomplete += inRange;
        return;
    }
    call.exit = row;
    unsigned long long flags;
    if (field(layout->flags, record.get(), flags) && hasRescheduleRequest(flags)) {
        call.rescheduleSamples |= ReturnReschedule;
        if (indexReschedule)
            result.rescheduleOrder.push_back({uint32_t(callIndex), 1});
    }
    unsigned long long overrun;
    if (inRange && field(layout->overrun, record.get(), overrun) && overrun)
        ++result.incomplete;
    unsigned long long start, finish;
    if (field(layout->calltime, record.get(), start) && field(layout->rettime, record.get(), finish) && finish >= start) {
        call.hasDuration = true;
        call.duration = finish - start;
    }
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
#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        inspectButton = new QPushButton(QStringLiteral("Inspect call"), body);
        inspectButton->setObjectName(QStringLiteral("funcgraph-call-tree-inspect"));
        inspectButton->setToolTip(QStringLiteral("Show this complete call in the task timeline and Selection Details"));
        bar->addWidget(inspectButton);
#endif
        entryButton = new QPushButton(QStringLiteral("Go to entry"), body);
        exitButton = new QPushButton(QStringLiteral("Go to return"), body);
        bar->addWidget(entryButton);
        bar->addWidget(exitButton);
        navigate = new QToolButton(body);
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
        bar->addWidget(navigate);
        layout->addLayout(bar);
        summary = new QLabel(body);
        summary->setObjectName(QStringLiteral("funcgraph-call-tree-summary"));
        summary->setWordWrap(true);
        layout->addWidget(summary);
        tree = new QTreeWidget(body);
        tree->setUniformRowHeights(true);
        tree->setTextElideMode(Qt::ElideMiddle);
        tree->setHeaderLabels({QStringLiteral("Function"), QStringLiteral("Recorded duration"),
                              QStringLiteral("PID"), QStringLiteral("Entry CPU"), QStringLiteral("Entry time (s)")});
        tree->header()->setStretchLastSection(false);
        tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        int column = 1;
        for (const auto &sample : {QStringLiteral("00000.000 µs"), QStringLiteral("0000000"),
                                  QStringLiteral("0000"), QStringLiteral("−0000000000.000000000")}) {
            const auto heading = tree->headerItem()->text(column);
            const int section = std::max(tree->fontMetrics().horizontalAdvance(sample),
                                         tree->header()->fontMetrics().horizontalAdvance(heading)) + 14;
            tree->header()->resizeSection(column++, section);
            metadataWidth += section;
        }
        tree->viewport()->installEventFilter(this);
        layout->addWidget(tree);

        timer.setSingleShot(true);
        timer.setTimerType(Qt::PreciseTimer);
        auto schedule = [this] { scheduleRefresh(quickRange ? 24 : 75); };
        auto invalidate = [this, schedule] {
            pending.reset();
            cached = quickRange = false;
            updateButtons();
            schedule();
        };
        connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
        connect(scope, qOverload<int>(&QComboBox::currentIndexChanged), this, invalidate);
        auto followMarker = [this, schedule] {
            selectedRow = -1;
            followPending = true;
            schedule();
        };
        connect(window->traceMarkers(), &KsDualMarkerSM::markersChanged, this, followMarker);
        connect(window->traceMarkers(), &KsDualMarkerSM::markSwitchForView, this, followMarker);
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        auto select = [this](size_t row) { focusRow(row); };
        connect(window->viewPtr(), &KsTraceViewer::select, this, select);
        connect(window, &KsMainWindow::traceRowRevealed, this, select);
#endif
        connect(window->graphPtr()->glPtr()->model(), &QAbstractItemModel::modelReset, this, schedule);
        const auto resetReading = [this] {
            readingState.reset();
            selectedRow = -1;
            followPending = true;
            tree->clear();
        };
        connect(window->traceDataStore(), &KsDataStore::updateWidgets, this, [resetReading, invalidate](KsDataStore *
#ifdef KS_HAS_DATA_UPDATE_KIND
                , KsDataStore::UpdateKind kind
#endif
                ) {
#ifdef KS_HAS_DATA_UPDATE_KIND
            if (kind == KsDataStore::UpdateKind::Visibility)
                return;
#endif
            resetReading();
            invalidate();
        });
        connect(window, &KsMainWindow::traceRowsLoading, this, [this, resetReading, invalidate] {
            loading = true;
            timer.stop();
            resetReading();
            invalidate();
            summary->setText(QStringLiteral("Loading KernelShark trace…"));
        });
        connect(window, &KsMainWindow::traceRowsLoaded, this, [this, invalidate] { loading = false; invalidate(); });
        connect(window, &KsMainWindow::traceWindowClosing, this, [this] { delete this; });
        connect(tree, &QTreeWidget::currentItemChanged, this, [this] { updateButtons(); });
        connect(tree, &QTreeWidget::itemDoubleClicked, this, [this] { jump(entryRole); });
#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        connect(inspectButton, &QPushButton::clicked, this, [this] {
            if (cached && !loading && canInspect(tree->currentItem()))
                inspectTimelineCall(this->window, tree->currentItem()->data(0, entryRole).toLongLong());
        });
#endif
        connect(entryButton, &QPushButton::clicked, this, [this] { jump(entryRole); });
        connect(exitButton, &QPushButton::clicked, this, [this] { jump(exitRole); });
        connect(entryAction, &QAction::triggered, this, [this] { jump(entryRole); });
        connect(exitAction, &QAction::triggered, this, [this] { jump(exitRole); });
        updateButtons();
    }

    void focusRow(ssize_t row)
    {
        selectedRow = row;
        followPending = true;
        scheduleRefresh(0);
    }

    void taskIndexReady()
    {
        scheduleRefresh(0);
    }

    void activate()
    {
#ifdef KS_HAS_TRACE_DETAILS
        window->showTraceDetailsTab(this);
#else
        show();
        raise();
#endif
        scheduleRefresh(0);
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        CallTreePanel::showEvent(event);
        adaptLayout();
        scheduleRefresh(0);
    }

    void hideEvent(QHideEvent *event) override
    {
        timer.stop();
        pending.reset();
        CallTreePanel::hideEvent(event);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        CallTreePanel::resizeEvent(event);
        adaptLayout();
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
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
        const auto text = QStringLiteral("<b>%1</b><br>PID %2 · Entry CPU %3 · Stream %4<br>Entry %5 · Original row %6")
            .arg(item->text(0).toHtmlEscaped()).arg(entry->pid).arg(entry->cpu).arg(entry->stream_id)
            .arg(traceTimestamp(entry->ts)).arg(row);
        QToolTip::showText(help->globalPos(), text, tree->viewport(), tree->visualItemRect(item));
        return true;
    }

private:
    static constexpr int entryTimeColumn = 4;

    struct ReadingState {
        QSet<ssize_t> expanded;
        ssize_t selected = -1, top = -1;
    };

    struct PendingTree {
        std::unique_ptr<CallScanner> scanner;
        ssize_t scanRow = 0, scanEnd = 0;
        size_t cursor = 0;
        int open = 0;
        bool limited = false;
        QHash<int, QTreeWidgetItem *> items;
        std::vector<std::unique_ptr<QTreeWidgetItem>> roots;
    };

#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
    static bool canInspect(const QTreeWidgetItem *item)
    {
        return item && item->text(2).toInt() > 0 && item->data(0, entryRole).isValid() && item->data(0, exitRole).isValid();
    }
#endif

    void scheduleRefresh(int delay)
    {
        if (isVisible() && !loading && (!timer.isActive() || delay == 0 || timer.interval() != 0))
            timer.start(delay);
    }

    void adaptLayout()
    {
        const auto margins = tree->parentWidget()->layout()->contentsMargins();
        const int available = width() - margins.left() - margins.right();
        const int functionWidth = tree->fontMetrics().horizontalAdvance(QString(32, QLatin1Char('m')));
        const bool compact = available < functionWidth + metadataWidth;
        if (tree->isColumnHidden(entryTimeColumn) == compact)
            return;
        const bool focusJump = compact ? entryButton->hasFocus() || exitButton->hasFocus() : navigate->hasFocus();
        if (!compact)
            navigate->menu()->hide();
        tree->setColumnHidden(entryTimeColumn, compact);
        entryButton->setVisible(!compact);
        exitButton->setVisible(!compact);
        navigate->setVisible(compact);
        if (focusJump)
            (compact ? static_cast<QWidget *>(navigate) : entryButton)->setFocus(Qt::OtherFocusReason);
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
            window->statusBar()->showMessage(QString::fromLatin1("The event list filter hides this row."), 5000);
    }

    void rememberReadingState()
    {
        if (readingState)
            return;
        auto &state = readingState.emplace();
        if (const auto *item = tree->currentItem())
            state.selected = item->data(0, entryRole).toLongLong();
        if (const auto *item = tree->itemAt(QPoint(4, 1)))
            state.top = item->data(0, entryRole).toLongLong();
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            if ((*it)->isExpanded())
                state.expanded.insert((*it)->data(0, entryRole).toLongLong());
    }

    void restoreReadingState(bool follow)
    {
        if (!readingState)
            return;
        QTreeWidgetItem *selected = nullptr, *top = nullptr;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            auto *item = *it;
            const auto row = item->data(0, entryRole).toLongLong();
            if (readingState->expanded.contains(row))
                item->setExpanded(true);
            if (row == readingState->selected)
                selected = item;
            if (row == readingState->top)
                top = item;
        }
        if (!follow) {
            tree->setCurrentItem(visibleTreeAncestor(selected));
            if (auto *anchor = visibleTreeAncestor(top))
                tree->scrollToItem(anchor, QAbstractItemView::PositionAtTop);
        }
        readingState.reset();
    }

    static QTreeWidgetItem *visibleTreeAncestor(QTreeWidgetItem *item)
    {
        for (auto *parent = item ? item->parent() : nullptr; parent; parent = parent->parent())
            if (!parent->isExpanded())
                item = parent;
        return item;
    }

    void highlight(ssize_t row, kshark_entry **rows)
    {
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
            pending.reset();
            readingState.reset();
            tree->clear();
            updateButtons();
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
        const bool rangeLimited = viewBegin != first || viewEnd != last;
        const Scan *index = nullptr;
#ifdef KS_HAS_TASK_TRACK_EXTENSION
        if (selection == Task && task > 0)
            index = indexedTaskCalls(window, stream, task);
#endif
        const auto key = std::make_tuple(between, selection, stream, task, cpu, viewBegin, viewEnd, rangeLimited, index != nullptr);
        if (cached && key == lastKey) {
            if (std::exchange(followPending, false) && focusRow >= 0)
                highlight(focusRow, rows);
            return;
        }
        if (!pending || key != lastKey) {
            cached = false;
            lastKey = key;
            rememberReadingState();
            tree->clear();
            updateButtons();
            pending.emplace();
            pending->limited = rangeLimited;
            if (!index) {
                pending->scanner = std::make_unique<CallScanner>();
                pending->scanRow = std::max<ssize_t>(0, viewBegin - contextRows);
                pending->scanEnd = std::min(size, viewEnd + contextRows);
            }
            quickRange = index && viewEnd - viewBegin <= 1000;
        }

        QElapsedTimer budget;
        budget.start();
        auto &job = *pending;
        const auto tickEnd = std::min(job.scanEnd, job.scanRow + treeScanRowsPerTick);
        while (job.scanRow < tickEnd && !budget.hasExpired(treeBudgetMs)) {
            const auto end = std::min(tickEnd, job.scanRow + treeBatchRows);
            for (; job.scanRow < end; ++job.scanRow)
                job.scanner->read(rows[job.scanRow], job.scanRow, job.scanRow >= viewBegin && job.scanRow < viewEnd, selection, target);
        }
        const auto &result = index ? *index : job.scanner->result;
        if (job.scanRow < job.scanEnd || !appendTreeItems(job, result, rows, viewBegin, viewEnd, selection == Cpu ? cpu : -1,
                                                        index != nullptr, budget)) {
            if (summary->text() != QStringLiteral("Building call tree…"))
                summary->setText(QStringLiteral("Building call tree…"));
            timer.start(1);
            return;
        }

        QList<QTreeWidgetItem *> roots;
        roots.reserve(int(job.roots.size()));
        for (auto &root : job.roots)
            roots.append(root.release());
        tree->addTopLevelItems(roots);
        const auto count = job.items.size();
        QString text = between ? QStringLiteral("A–B range") : QStringLiteral("Visible time range");
        if (task >= 0)
            text += QStringLiteral(" · PID %1").arg(task);
        if (cpu >= 0)
            text += QStringLiteral(" · CPU %1").arg(cpu);
        if (stream >= 0)
            text += QStringLiteral(" · Stream %1").arg(stream);
        text += count ? QStringLiteral(" · %1 calls").arg(count) : QStringLiteral(" · No function calls found");
        if (job.limited)
            text += QStringLiteral(" · Partial results; narrow the range");
        if (result.lost || job.open || result.incomplete)
            text += QStringLiteral(" · Incomplete calls or missing events");
        if (!target && selection != All)
            text += QStringLiteral(" · Set a marker to follow a task or CPU");
        pending.reset();
        cached = true;
        const bool follow = std::exchange(followPending, false) && focusRow >= 0;
        restoreReadingState(follow);
        if (follow)
            highlight(focusRow, rows);
        updateButtons();
        summary->setText(text);
    }

    static bool appendTreeItems(PendingTree &job, const Scan &result, kshark_entry **rows, ssize_t viewBegin,
                                ssize_t viewEnd, int cpu, bool indexed, const QElapsedTimer &budget)
    {
        while (job.cursor < result.calls.size() && !budget.hasExpired(treeBudgetMs)) {
            const auto end = std::min(job.cursor + treeBatchRows, result.calls.size());
            while (job.cursor < end) {
                if (result.calls[job.cursor].entry >= viewEnd)
                    return true;
                if (indexed && !result.blocks.empty() && job.cursor % callRangeBlock == 0 &&
                    result.blocks[job.cursor / callRangeBlock].lastReturn < viewBegin) {
                    const auto nextBlock = std::min(job.cursor + callRangeBlock, result.calls.size());
                    if (result.calls[nextBlock - 1].entry < viewBegin) {
                        job.cursor = nextBlock;
                        continue;
                    }
                }
                const auto callIndex = job.cursor++;
                const auto &call = result.calls[callIndex];
                const auto *entry = rows[call.entry];
                if ((call.exit >= 0 && call.exit < viewBegin) || (cpu >= 0 && entry->cpu != cpu) ||
                    (indexed && call.exit < 0 && call.entry < viewBegin))
                    continue;
                if (job.items.size() == itemLimit) {
                    job.limited = true;
                    return true;
                }
                job.open += call.exit < 0;
                auto *parent = call.parent >= 0 ? job.items.value(call.parent) : nullptr;
                auto *item = parent ? new QTreeWidgetItem(parent) : job.roots.emplace_back(std::make_unique<QTreeWidgetItem>()).get();
                job.items.insert(int(callIndex), item);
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
            }
        }
        return job.cursor == result.calls.size();
    }

    KsMainWindow *window;
    QComboBox *scope;
    QLabel *summary;
    QTreeWidget *tree;
#if defined(KS_HAS_TASK_TRACK_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
    QPushButton *inspectButton;
#endif
    QPushButton *entryButton, *exitButton;
    QToolButton *navigate;
    QAction *entryAction, *exitAction;
    QTimer timer;
    std::optional<PendingTree> pending;
    std::optional<ReadingState> readingState;
    bool loading = false, cached = false, quickRange = false;
    bool followPending = true;
    int metadataWidth = 0;
    ssize_t selectedRow = -1;
    std::tuple<bool, Scope, int, int, int, ssize_t, ssize_t, bool, bool> lastKey;
};

#ifdef KS_HAS_TASK_TRACK_EXTENSION
constexpr auto timelineName = "funcgraph-timeline-controls";
constexpr int laneHeight = 23;
constexpr int allLevels = 0;
constexpr int indexBudgetMs = 6;
constexpr int indexBatchRows = 64;
constexpr size_t recentTaskLimit = 3;
constexpr size_t recentTaskBytesLimit = 64 * 1024 * 1024;
constexpr qint64 maxRasterPixels = 4 * 1024 * 1024;
constexpr int maxRasterPhases = 4;
enum WaitState { Blocked, Preempted, Runnable };

struct Wait {
    ssize_t out = -1, in = -1, wake = -1, reason = -1;
    WaitState state = Blocked;
    QString where;
    int ioWait = -1;
    bool hasWaking = false;
};

struct WaitLane {
    std::vector<size_t> phasesThrough;
    std::vector<size_t> subset;

    size_t size() const { return phasesThrough.size(); }
    size_t spanAt(size_t position) const { return subset.empty() ? position : subset[position]; }
    size_t phaseCount(size_t first, size_t after) const
    {
        return phasesThrough[after - 1] - (first ? phasesThrough[first - 1] : 0);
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

struct SchedulingEvents {
    int sw = -1, waking = -1, wakeup = -1, wakeNew = -1, reason = -1;

    bool isWake(int id) const { return id >= 0 && (id == waking || id == wakeup || id == wakeNew); }
    bool canAffectWait(int id) const { return sw >= 0 && id >= 0 && (id == sw || id == reason || isWake(id)); }
};

SchedulingEvents schedulingEvents(tep_handle *tep)
{
    if (!tep)
        return {};
    const auto idOf = [tep](const char *name) {
        const auto *event = tep_find_event_by_name(tep, "sched", name);
        return event ? event->id : -1;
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
    std::deque<SwitchRoute> routes;
    QHash<int, SwitchPosition> firstOut;
    ssize_t afterRow = 0;
    bool allTasksTracked = true;
};

struct SwitchRouting {
    static constexpr size_t maxRoutes = (8 * 1024 * 1024) / sizeof(SwitchRoute);
    static constexpr size_t maxTasks = 8192;
    std::map<int, SwitchPrefix> prefixes;
    size_t count = 0, taskCount = 0;

    void append(SwitchPrefix &prefix, SwitchRoute route, ssize_t row)
    {
        if (prefix.allTasksTracked && route.previous > 0 && route.next != route.previous &&
            !prefix.firstOut.contains(route.previous)) {
            if (taskCount < maxTasks) {
                prefix.firstOut.insert(route.previous, {row, prefix.routes.size()});
                ++taskCount;
            } else {
                prefix.allTasksTracked = false;
            }
        }
        prefix.routes.push_back(route);
        prefix.afterRow = row + 1;
        ++count;
    }
};

class WaitScanner {
public:
    WaitScanner(int streamId, int pid, SwitchRouting &routing);
    ssize_t firstScheduledRow() const { return firstRow; }
    void read(kshark_entry **rows, ssize_t row, int pid);
    WaitIndex finish() { result.partial |= waiting.out >= 0; return std::move(result); }

private:
    void completeWait(kshark_entry **rows, ssize_t row);
    void readSwitch(kshark_entry **rows, ssize_t row, int pid, tep_record *record, size_t ordinal, const SwitchRoute *known);

    SwitchRouting &routing;
    SwitchPrefix &prefix;
    ssize_t firstRow = 0;
    size_t nextSwitchOrdinal = 0;
    StreamEvents stream;
    SchedulingEvents events;
    tep_event *switchEvent = nullptr;
    tep_format_field *previousPid = nullptr, *nextPid = nullptr;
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
        nextSwitchOrdinal = prefix.routes.size();
    }
    kshark_context *context = nullptr;
    if (!kshark_instance(&context))
        return;
    stream = streamEvents(context, streamId);
    events = schedulingEvents(stream.tep);
    if (events.sw >= 0) {
        switchEvent = tep_find_event(stream.tep, events.sw);
        if (switchEvent) {
            previousPid = tep_find_field(switchEvent, "prev_pid");
            nextPid = tep_find_field(switchEvent, "next_pid");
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
        if (ordinal == prefix.routes.size() && routing.count < SwitchRouting::maxRoutes)
            routing.append(prefix, route, row);
    }
    if (!route.switchesOut(pid)) {
        if (route.next == pid)
            completeWait(rows, row);
        return;
    }
    if (waiting.out >= 0)
        result.partial = true;
    waiting = {};
    waiting.out = row;
    constexpr std::string_view stateField = "prev_state=";
    const auto text = eventText.format(switchEvent, record);
    const auto statePos = text.find(stateField);
    auto state = statePos == text.npos ? std::string_view{} : text.substr(statePos + stateField.size());
    const auto end = state.find(' ');
    state = state.substr(0, end);
    state = state.substr(0, state.find(stateField));
    if (state.empty()) {
        waiting = {};
        result.partial = true;
    } else if (state == "R+") {
        waiting.state = Preempted;
    } else if (state == "R") {
        waiting.state = Runnable;
    } else if (state.find_first_of("ZX") != state.npos) {
        waiting = {};
    }
}

void WaitScanner::read(kshark_entry **rows, ssize_t row, int pid)
{
    if (events.sw < 0)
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
    if (id != events.sw && (waiting.out < 0 || !events.canAffectWait(id)))
        return;
    const auto &routes = prefix.routes;
    const auto ordinal = id == events.sw ? nextSwitchOrdinal++ : routes.size();
    const auto *route = ordinal < routes.size() ? &routes[ordinal] : nullptr;
    if (route && !route->switchesOut(pid)) {
        if (route->next == pid)
            completeWait(rows, row);
        return;
    }
    InputLock lock(stream.stream->input_mutex);
    const auto record = readExactRecordLocked(stream.stream, entry);
    if (!record || tep_data_type(stream.tep, record.get()) != id) {
        result.partial = true;
        waiting = {};
        return;
    }
    if (id == events.sw) {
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
    if (id == events.reason && waiting.reason < 0 && waiting.wake < 0) {
        waiting.reason = row;
        const auto text = eventText.format(event, record.get());
        const auto details = QString::fromLocal8Bit(text.data(), int(text.size()));
        waiting.where = details.section(QStringLiteral("caller="), 1).trimmed().section(QLatin1Char(' '), 0, 0);
        if (waiting.where == QStringLiteral("0x0") || waiting.where == QStringLiteral("(null)") ||
            waiting.where == QStringLiteral("(nil)") || waiting.where == QStringLiteral("0"))
            waiting.where.clear();
        unsigned long long io;
        if ((field(event, record.get(), "io_wait", io) || field(event, record.get(), "iowait", io)) && io <= 1)
            waiting.ioWait = int(io);
    } else if (id != events.reason && (!waiting.hasWaking || id == events.waking)) {
        waiting.wake = row;
        waiting.hasWaking = id == events.waking;
    }
}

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

struct SwitchOutCall {
    ssize_t row = -1;
    QString name;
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
        setToolTip(location.isEmpty() ? QString() : QStringLiteral("<qt>%1</qt>").arg(location.toHtmlEscaped()));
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

private:
    void updateLabel()
    {
        const auto visible = fontMetrics().elidedText(fullLocation, Qt::ElideMiddle, contentsRect().width()).toHtmlEscaped();
        const auto label = url.isEmpty() ? visible : QStringLiteral("<a href='%1'>%2</a>")
            .arg(url.toString(QUrl::FullyEncoded).toHtmlEscaped(), visible);
        if (text() != label)
            setText(label);
    }

    QString fullLocation;
    QUrl url;
};

class SourceToolbar : public QWidget {
public:
    explicit SourceToolbar(QWidget *parent) : QWidget(parent)
    {
        row = new QBoxLayout(QBoxLayout::LeftToRight, this);
        row->setContentsMargins(8, 2, 7, 2);
        row->setSpacing(4);
        location = new SourceLocationLabel(this);
        row->addWidget(location, 1);
        actions = new QHBoxLayout;
        row->addLayout(actions);
        row->setAlignment(actions, Qt::AlignLeft);
    }

    SourceLocationLabel *location;
    QHBoxLayout *actions;

protected:
    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest) {
            const auto metrics = location->fontMetrics();
            const int pathWidth = std::min(metrics.horizontalAdvance(location->location()),
                                          24 * metrics.horizontalAdvance(QLatin1Char('M')));
            const int needed = actions->sizeHint().width() + row->spacing() + pathWidth;
            const auto margins = row->contentsMargins();
            const auto direction = pathWidth && needed > width() - margins.left() - margins.right()
                ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
            if (direction != row->direction())
                row->setDirection(direction);
        }
        return QWidget::event(event);
    }

private:
    QBoxLayout *row;
};

class SourceCodeBrowser : public QTextBrowser {
public:
    using QTextBrowser::QTextBrowser;

    void trackAnchor(const QString &name)
    {
        readingLine = {};
        for (const auto &selection : extraSelections()) {
            const auto block = selection.cursor.block();
            for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
                if (fragment.fragment().charFormat().anchorNames().contains(name)) {
                    readingLine = selection.cursor;
                    return;
                }
            }
        }
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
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

private:
    QTextCursor readingLine;
};

class FunctionDetails : public QWidget {
public:
    explicit FunctionDetails(KsMainWindow *window, DisplayPreferences &display, std::function<bool(ssize_t)> selectFrame,
                             std::function<void()> locateSelection, std::function<void()> showFilteredSelection,
                             std::function<void(ssize_t)> inspectWaitCall, std::function<void()> returnToWait,
                             std::function<void()> fitSelection, std::function<bool(bool)> selectWaitPhase,
                             std::function<void(ssize_t)> visitEvent)
        : QWidget(window), window(window), selectFrame(std::move(selectFrame)), fitSelection(std::move(fitSelection)),
          visitEvent(std::move(visitEvent))
    {
        setObjectName(QStringLiteral("funcgraph-function-details"));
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
        title = new QLabel(header);
        title->setObjectName(QStringLiteral("funcgraph-function-details-title"));
        title->setTextFormat(Qt::PlainText);
        title->setTextInteractionFlags(Qt::TextSelectableByMouse);
        auto titleFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        titleFont.setBold(true);
        if (titleFont.pointSizeF() > 0)
            titleFont.setPointSizeF(titleFont.pointSizeF() * 1.26);
        title->setFont(titleFont);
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
        locateButton = new QToolButton(header);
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
        eventButton = new QToolButton(header);
        eventButton->setObjectName(QStringLiteral("funcgraph-selection-events"));
        eventButton->setText(QStringLiteral("Original events"));
        eventButton->setToolTip(QStringLiteral("Reveal the original records without moving the markers"));
        eventButton->setPopupMode(QToolButton::InstantPopup);
        eventButton->setAutoRaise(false);
        auto *eventMenu = new QMenu(eventButton);
        eventButton->setMenu(eventMenu);
        entryAction = eventMenu->addAction(QString());
        returnAction = eventMenu->addAction(QString());
        headerActions->addWidget(eventButton);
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
        auto *filterLayout = new QHBoxLayout(filterBanner);
        filterLayout->setContentsMargins(11, 3, 9, 4);
        filterLayout->setSpacing(7);
        filterHint = new QLabel(filterBanner);
        filterHint->setObjectName(QStringLiteral("funcgraph-selection-filter-hint"));
        filterHint->setTextFormat(Qt::PlainText);
        filterHint->setWordWrap(true);
        filterLayout->addWidget(filterHint, 1);
        auto *showFiltered = new QToolButton(filterBanner);
        showFiltered->setObjectName(QStringLiteral("funcgraph-selection-show-filtered"));
        showFiltered->setText(QStringLiteral("Show on timeline"));
        showFiltered->setToolTip(QStringLiteral("Adjust only the filters hiding this selection, then locate it"));
        connect(showFiltered, &QToolButton::clicked, this, std::move(showFilteredSelection));
        filterLayout->addWidget(showFiltered);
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
        auto *stackNav = new QHBoxLayout(stackNavigation);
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
        stackNav->addWidget(stackRange);
        stackNav->addStretch(1);
        olderStack = new QPushButton(QStringLiteral("Older frames"), stackNavigation);
        olderStack->setObjectName(QStringLiteral("funcgraph-call-stack-older"));
        newerStack = new QPushButton(QStringLiteral("Newer frames"), stackNavigation);
        newerStack->setObjectName(QStringLiteral("funcgraph-call-stack-newer"));
        stackNav->addWidget(olderStack);
        stackNav->addWidget(newerStack);
        stackLayout->addWidget(stackNavigation);
        overviewTabs->addTab(stackPage, QString::fromLatin1(overviewTabLabels[2].first));
        connect(olderStack, &QPushButton::clicked, this, [this] { changeStackPage(true); });
        connect(newerStack, &QPushButton::clicked, this, [this] { changeStackPage(false); });
        calleesPage = new QWidget(overviewTabs);
        calleesPage->setObjectName(QStringLiteral("funcgraph-direct-calls-page"));
        auto *calleesLayout = new QVBoxLayout(calleesPage);
        calleesLayout->setContentsMargins(0, 0, 0, 0);
        calleesLayout->setSpacing(0);
        callees = makePane(calleesPage, "Direct calls", "funcgraph-direct-calls");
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
        auto *waitSummaryLayout = new QVBoxLayout(waitSummary);
        waitSummaryLayout->setContentsMargins(0, 0, 0, 0);
        waitSummaryLayout->setSpacing(0);
        waitText = makePane(waitSummary, "Wait summary", "funcgraph-wait-details-text");
        waitSummaryLayout->addWidget(waitText, 1);
        waitSummaryTabs->addTab(waitSummary, QStringLiteral("Wait summary"));
        waitEvents = addPane(waitEventTabs, waitEventsTab, "funcgraph-wait-details-events");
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
            if (!showingWait || link.scheme() != QStringLiteral("trace-call"))
                return;
            bool valid = false;
            const auto row = link.path().toLongLong(&valid);
            if (valid) {
                const int scroll = waitText->verticalScrollBar()->value();
                inspectWaitCall(row);
                if (waitReturnAvailable)
                    waitReturnScroll = scroll;
            }
        });
        connect(waitEvents, &QTextBrowser::anchorClicked, this, [this](const QUrl &link) {
            if (!showingWait || link.scheme() != QStringLiteral("trace-event"))
                return;
            bool valid = false;
            const auto row = link.path().toLongLong(&valid);
            if (valid)
                goTo(row);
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
        for (auto *pane : {context, stack})
            connect(pane, &QTextBrowser::anchorClicked, this, [this, pane](const QUrl &link) { followFrame(link, pane); });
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
        connect(stackBack, &QToolButton::clicked, this, [this, returnToWait = std::move(returnToWait)] {
            if (stackTrail.empty()) {
                if (waitReturnAvailable) {
                    const bool returnFocus = stackBack->hasFocus();
                    returnToWait();
                    if (showingWait) {
                        waitSummaryTabs->setCurrentIndex(0);
                        if (returnFocus)
                            waitText->setFocus(Qt::OtherFocusReason);
                        waitText->verticalScrollBar()->setValue(waitReturnScroll);
                    }
                }
            } else {
                returnToPreviousCall();
            }
        });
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
            if (inFlight || pending)
                workerFailed(QStringLiteral("The metadata helper stopped."));
        });
        connect(window, &KsMainWindow::traceRowsLoading, this, [this] { invalidateMetadataCache(); });
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, this, [this] {
            workerFailed(QStringLiteral("Source lookup timed out."));
            worker.kill();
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
            worker.kill();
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
        filterBanner->setVisible(!hint.isEmpty());
    }

    void setWaitReturnAvailable(bool available)
    {
        waitReturnAvailable = available;
        updateBackButton();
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
            return preferWaitEvents ? waitEvents->objectName() : QString();
        return lastFunctionPage ? lastFunctionPage->objectName() : QString();
    }

    DetailsReading readingPosition(bool wait) const
    {
        DetailsReading reading{readingPage(wait), {}, {}};
        if (wait)
            return reading;
        if (const auto *call = std::get_if<DeferredCall>(&deferred)) {
            reading.stack = call->reading.stack;
            reading.callees = call->reading.callees;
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
        return reading;
    }

    void restoreReadingPage(const QString &name, bool wait)
    {
        if (name.isEmpty())
            return;
        auto *tabs = wait ? (compactLayout ? waitSummaryTabs : waitEventTabs)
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
        title->setText(QStringLiteral("Selection details"));
        title->setToolTip({});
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
    }

    void inspect(const Scan &scan, ssize_t row, bool fromStack = false, bool activate = true,
                 const DetailsReading &reading = {})
    {
#ifdef KS_HAS_TRACE_DETAILS_RETURN
        window->clearTraceDetailsReturn(this);
#endif
        if (!parentWidget()->isVisible() || (!activate && !isVisible())) {
            resetSelection();
            deferred = DeferredCall{&scan, row, reading};
            return;
        }
        deferred = {};
        renderCall(scan, row, fromStack, reading);
        if (activate)
            window->showTraceDetailsTab(this);
    }

    void inspectWait(const Wait &wait, ssize_t row, const QString &taskLabel, const SwitchOutCall &switchOut, bool activate = true)
    {
#ifdef KS_HAS_TRACE_DETAILS_RETURN
        window->clearTraceDetailsReturn(this);
#endif
        if (!parentWidget()->isVisible() || (!activate && !isVisible())) {
            resetSelection();
            deferred = DeferredWait{wait, row, taskLabel, switchOut};
            return;
        }
        deferred = {};
        renderWait(wait, row, taskLabel, switchOut);
        if (activate)
            window->showTraceDetailsTab(this);
    }

    bool inspectAdjacentWaitPhase(const Wait &wait, ssize_t row)
    {
        if (!showingWait || entryRow != wait.out || returnRow != wait.in)
            return false;
        showWaitPhase(wait, row);
        return true;
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        const auto selection = std::exchange(deferred, {});
        if (const auto *call = std::get_if<DeferredCall>(&selection))
            renderCall(*call->scan, call->row, false, call->reading);
        else if (const auto *wait = std::get_if<DeferredWait>(&selection))
            renderWait(wait->wait, wait->row, wait->taskLabel, wait->switchOut);
        showStackPage();
        renderCalleePage();
    }

private:
    struct DeferredCall { const Scan *scan; ssize_t row; DetailsReading reading; };
    struct DeferredWait { Wait wait; ssize_t row; QString taskLabel; SwitchOutCall switchOut; };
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
        int64_t entryTime, returnTime;
        std::optional<unsigned long long> tracerDuration;
        SchedulingSample atEntry, atReturn;
    };
    struct StackPosition {
        std::vector<int> olderStarts;
        size_t page = 0;
    };
    struct CallNavigation {
        ssize_t row;
        QWidget *page;
        QTextBrowser *pane;
        int scroll;
        StackPosition stackPosition;
        std::vector<size_t> calleeOffsets;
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
        pendingSource.reset();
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
        const bool newCall = showingWait || entryRow != row || !directCalls || directCalls->scan != &scan;
        if (newCall) {
            argumentContent.reset();
            extraArgumentsExpanded = false;
        }
        setWaitMode(false);
        auto **rows = window->traceDataStore()->rows();
        const auto *entry = rows[row];
        const auto *returned = rows[call->exit];
        const auto stream = scan.streams.value(entry->stream_id);
        arguments.clear();
        callSite.clear();
        QString retaddr, retval;
        SchedulingSample atEntry, atReturn;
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
                if (!address)
                    return;
                const auto site = address - 1;
                if (tep_find_function_info(stream.tep, site, &symbol, &base, &size) && symbol && site >= base && site - base < size)
                    callSite = QStringLiteral("%1+%2/%3").arg(QString::fromLocal8Bit(symbol), hexValue(site - base), hexValue(size));
            });
            read(returned, [&](tep_event *event, tep_record *record) {
                atReturn = schedulingSample(event, record);
                unsigned long long value;
                if (field(event, record, "retval", value))
                    retval = hexValue(value);
            });
        }
        const std::unique_ptr<char, decltype(&std::free)> task(kshark_get_task(entry), &std::free);
        name = functionName(stream.tep, call->address);
        const auto taskLabel = QStringLiteral("%1 · PID %2 · Stream %3")
            .arg(task ? QString::fromLocal8Bit(task.get()) : QStringLiteral("Unknown"))
            .arg(entry->pid).arg(entry->stream_id);
        const auto contextColor = sliceColor(sliceNameHash(name), call->context, entry->cpu, ByContext);
        const auto elapsed = duration(double(returned->ts - entry->ts));
        title->setText(name);
        title->setToolTip(name.toHtmlEscaped());
        showBadge(contextName(call->context), contextColor, QStringLiteral("Execution context"));
        elapsedMetric->setText(elapsed);
        taskMetric->setText(taskLabel);
        taskMetric->setToolTip(taskLabel.toHtmlEscaped());
        cpuMetric->setText(entry->cpu == returned->cpu ? QString::number(entry->cpu)
            : QStringLiteral("%1 → %2").arg(entry->cpu).arg(returned->cpu));
        depthMetric->setText(QString::number(call->depth));
        emptyHint->hide();
        summary->show();
        rawReturnAddress = retaddr;
        auto valueFont = retval.isEmpty() ? returnValue->parentWidget()->font()
            : QFontDatabase::systemFont(QFontDatabase::FixedFont);
        valueFont.setItalic(retval.isEmpty());
        valueFont.setBold(!retval.isEmpty());
        returnValue->setFont(valueFont);
        returnValue->setText(retval.isEmpty() ? QStringLiteral("Not recorded") : retval);
        adaptSummaryLayout();
        entryRow = row;
        returnRow = call->exit;
        if (newCall) {
            const auto *parent = call->parent >= 0 ? &scan.calls[call->parent] : nullptr;
            const auto parentRow = parent && parent->exit >= 0 && rows[parent->exit]->ts >= rows[parent->entry]->ts
                ? parent->entry : -1;
            pendingContext = CallContextDetails{parent ? functionName(stream.tep, parent->address) : QString(), parentRow,
                entry->cpu, returned->cpu, entry->ts, returned->ts,
                call->hasDuration ? std::optional(call->duration) : std::nullopt, atEntry, atReturn};
            showPendingContext();
            resetStackPages();
            const int callIndex = call - scan.calls.data();
            stackPages = StackPages{&scan, callIndex, {}, reading.stack};
            showStackPage();
            const size_t parentIndex = call - scan.calls.data();
            resetCalleeBuild();
            directCalls = DirectCalls{&scan, parentIndex, {parentIndex + 1}, {}, reading.callees};
            renderCalleePage();
        }
        locateButton->show();
        eventButton->show();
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
        contextHtml += detailRow(QStringLiteral("Return address"), rawReturnAddress, true);
        const auto timingHtml =
            detailRow(QStringLiteral("Elapsed (event timestamps)"), duration(double(details->returnTime - details->entryTime))) +
            detailRow(QStringLiteral("Recorded duration (tracer)"),
                      details->tracerDuration ? duration(double(*details->tracerDuration)) : QString()) +
            detailRow(QStringLiteral("Entry time"), traceTimestamp(details->entryTime)) +
            detailRow(QStringLiteral("Return time"), traceTimestamp(details->returnTime));
        context->setHtml(section(QStringLiteral("Call context"), contextHtml) +
            schedulingDetails(details->atEntry, details->atReturn) + section(QStringLiteral("Timing"), timingHtml));
    }

    void renderWait(const Wait &wait, ssize_t row, const QString &taskLabel, const SwitchOutCall &switchOut)
    {
        ++revision;
        pending.reset();
        argumentContent.reset();
        pendingContext.reset();
        pendingSource.reset();
        clearStackTrail();
        resetStackPages();
        resetCalleeBuild();
        directCalls.reset();
        setWaitMode(true);
        auto **rows = window->traceDataStore()->rows();
        const auto *out = rows[wait.out], *in = rows[wait.in];
        const auto *wake = wait.wake >= 0 ? rows[wait.wake] : nullptr;
        const bool blocked = wait.state == Blocked;
        const auto state = waitStateName(wait.state);
        const QColor beforeColor(blocked ? "#9aa3ad" : "#f2c14e"), afterColor("#a6ccad");
        title->setText(QStringLiteral("Off-CPU"));
        title->setToolTip(QStringLiteral("Off-CPU interval"));
        elapsedMetric->setText(duration(double(in->ts - out->ts)));
        taskMetric->setText(taskLabel);
        taskMetric->setToolTip(taskLabel.toHtmlEscaped());
        cpuMetric->setText(out->cpu == in->cpu ? QString::number(out->cpu)
            : QStringLiteral("%1 → %2").arg(out->cpu).arg(in->cpu));
        emptyHint->hide();
        summary->show();
        adaptSummaryLayout();
        entryRow = wait.out;
        returnRow = wait.in;
        locateButton->show();
        eventButton->show();

        auto facts = detailRow(QStringLiteral("State at switch-out"), state);
        if (blocked) {
            facts += detailRow(QStringLiteral("Blocked at"), wait.where, true) +
                detailRow(QStringLiteral("I/O wait"), wait.ioWait < 0 ? QStringLiteral("Unknown")
                    : wait.ioWait ? QStringLiteral("Yes") : QStringLiteral("No"));
        }
        if (switchOut.row >= 0)
            facts += detailRow(QStringLiteral("Call at switch-out"), switchOut.name, true, 40, false, switchOut.row);
        if (wake) {
            const auto before = duration(double(wake->ts - out->ts));
            const auto after = duration(double(in->ts - wake->ts));
            const auto beforeLabel = QStringLiteral("Switch-out → wake-up");
            const auto afterLabel = QStringLiteral("Wake-up → switch-in");
            const auto setupPhase = [](QPushButton *button, const QString &label, const QString &edge, const QString &length) {
                button->setText(QStringLiteral("%1 · %2").arg(label, length));
                button->setToolTip(QStringLiteral("Inspect %1 (%2)").arg(edge, length));
                button->setAccessibleName(QStringLiteral("%1: %2").arg(edge, length));
            };
            setupPhase(beforeWake, state, beforeLabel, before);
            setupPhase(afterWake, QStringLiteral("Woken"), afterLabel, after);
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
            waitEvent(QStringLiteral("Wake-up"), wait.wake, rows) +
            waitEvent(QStringLiteral("Switch in"), wait.in, rows);
        waitText->setHtml(detailTable(facts));
        waitEvents->setHtml(detailTable(events, 1));
        waitText->moveCursor(QTextCursor::Start);
        waitEvents->moveCursor(QTextCursor::Start);
        showWaitPhase(wait, row);
    }

    void showWaitPhase(const Wait &wait, ssize_t row)
    {
        showingWokenPhase = wait.wake >= 0 && (row == wait.wake || row == wait.in);
        const QColor color(showingWokenPhase ? "#a6ccad" : wait.state == Blocked ? "#9aa3ad" : "#f2c14e");
        showBadge(showingWokenPhase ? wokenBadge() : waitStateName(wait.state), color,
                  QStringLiteral("Selected phase"));
        if (wait.wake >= 0)
            (showingWokenPhase ? afterWake : beforeWake)->setChecked(true);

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
        {"Arguments", "Args"}, {"Context && Timing", "Context"}, {"Call Stack", "Stack"}, {"Direct Calls", "Callees"}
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
        auto *tep = scan.streams.value(rows[selected.entry]->stream_id).tep;
        QString stackRows;
        for (size_t offset = count; offset > 0;) {
            const auto &frame = scan.calls[frames[--offset]];
            const bool current = frame.entry == selected.entry;
            const auto label = current ? QStringLiteral("▸ %1").arg(frame.depth) : QString::number(frame.depth);
            const auto link = !current && frame.exit >= 0 && rows[frame.exit]->ts >= rows[frame.entry]->ts ? frame.entry : -1;
            stackRows += detailRow(label, functionName(tep, frame.address), true, 15, current, link);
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
        page.next.reset();
        size_t examined = 0;
        while (position != last && examined++ < scanBudget) {
            const auto &child = *position;
            const bool paired = child.exit > child.entry && child.exit < parent.exit;
            if (child.parent == static_cast<int>(page.parent) && paired && rows[child.exit]->ts >= rows[child.entry]->ts) {
                const auto childIndex = size_t(position - calls.cbegin());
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
        if (build.count) {
            auto *tep = page.scan->streams.value(rows[parent.entry]->stream_id).tep;
            QString content;
            for (size_t index = 0; index < build.count; ++index) {
                const auto &child = calls[build.children[index]];
                content += detailRow(traceDuration(rows[child.exit]->ts - rows[child.entry]->ts),
                    functionName(tep, child.address), true, 25, false, child.entry);
            }
            callees->setHtml(detailTable(sectionTitle(QStringLiteral("Direct calls · elapsed time")) + content));
            callees->moveCursor(QTextCursor::Start);
        } else {
            showMessage(callees, QStringLiteral("Direct calls"), QStringLiteral("No complete direct calls recorded."));
        }
        calleeBuild.reset();
        calleePageLabel->setText(QStringLiteral("Page %1").arg(page.offsets.size()));
        previousCallees->setEnabled(page.offsets.size() > 1);
        nextCallees->setEnabled(page.next.has_value());
        calleeNavigation->setVisible(previousCallees->isEnabled() || nextCallees->isEnabled());
        if (const auto reading = std::exchange(page.reading, {}))
            callees->verticalScrollBar()->setValue(reading->scroll);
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
        const bool toWait = stackTrail.empty() && waitReturnAvailable;
        const auto label = toWait ? QStringLiteral("Back to wait") : QStringLiteral("Back to previous call");
        stackBack->setAccessibleName(label);
        stackBack->setToolTip(label);
        stackBack->setVisible(toWait || !stackTrail.empty());
    }

    void followFrame(const QUrl &link, QTextBrowser *pane)
    {
        if (showingWait || entryRow < 0 || link.scheme() != QStringLiteral("trace-call"))
            return;
        bool valid = false;
        const auto target = link.path().toLongLong(&valid);
        if (!valid || target < 0 || (pane == callees ? target <= entryRow : target >= entryRow))
            return;
        CallNavigation previous{entryRow, overviewTabs->currentWidget(), pane, pane->verticalScrollBar()->value(),
                                stackPages ? stackPages->position : StackPosition{},
                                directCalls ? directCalls->offsets : std::vector<size_t>{}};
        if (selectFrame(target)) {
            stackTrail.push_back(std::move(previous));
            updateBackButton();
        }
    }

    void returnToPreviousCall()
    {
        const bool returnFocus = stackBack->hasFocus();
        if (!selectFrame(stackTrail.back().row))
            return;
        auto previous = std::move(stackTrail.back());
        stackTrail.pop_back();
        if (stackPages && !previous.stackPosition.olderStarts.empty()) {
            auto &position = stackPages->position;
            if (position.page != previous.stackPosition.page) {
                stackPages->dirty = true;
                position = std::move(previous.stackPosition);
            } else if (position.olderStarts.size() < previous.stackPosition.olderStarts.size()) {
                position.olderStarts = std::move(previous.stackPosition.olderStarts);
            }
        }
        if (directCalls && !previous.calleeOffsets.empty() && directCalls->offsets != previous.calleeOffsets) {
            resetCalleeBuild();
            directCalls->offsets = std::move(previous.calleeOffsets);
            directCalls->dirty = true;
        }
        if (previous.pane == callees && directCalls && directCalls->dirty)
            directCalls->reading = PageReading{directCalls->offsets.size() - 1, previous.scroll};
        if (overviewTabs->currentWidget() != previous.page)
            overviewTabs->setCurrentWidget(previous.page);
        else
            rememberDetailsPage(overviewTabs, previous.page);
        updateBackButton();
        if (returnFocus)
            previous.pane->setFocus(Qt::OtherFocusReason);
        previous.pane->verticalScrollBar()->setValue(previous.scroll);
    }

    void setWaitMode(bool wait)
    {
        showingWait = wait;
        columns->setVisible(!wait);
        waitPane->setVisible(wait);
        if (!wait)
            phaseControls->hide();
        preset->setVisible(!wait);
        presetLabel->setVisible(!wait);
        depthMetric->parentWidget()->setVisible(!wait);
        returnValue->parentWidget()->setVisible(!wait);
        entryAction->setText(wait ? QStringLiteral("Switch-out event") : QStringLiteral("Entry event"));
        returnAction->setText(wait ? QStringLiteral("Switch-in event") : QStringLiteral("Return event"));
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
        if (event->type() == QEvent::FontChange && object == overviewTabs->tabBar())
            adaptOverviewTabLabels(compactLayout);
        if (object == callees && event->type() == QEvent::Hide)
            calleeTimer.stop();
        if (event->type() == QEvent::Show) {
            if (object == callees)
                renderCalleePage();
            if (argumentContent && object == text)
                showPendingArguments();
            if (pendingContext && object == context)
                showPendingContext();
            if (pendingSource && object == source.page)
                showPendingSource();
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
        if (object == header && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)) {
            const auto margins = headerBar->contentsMargins();
            const int available = header->contentsRect().width() - margins.left() - margins.right();
            int inlineWidth = headerIdentity->sizeHint().width() + headerBar->spacing() + headerActions->sizeHint().width();
            if (showingWait && !phaseControls->isHidden()) {
                const auto font = contextBadge->fontMetrics();
                inlineWidth += std::max(0, font.horizontalAdvance(wokenBadge()) - font.horizontalAdvance(contextBadge->text()));
            }
            const auto direction = !headerActions->isEmpty() && inlineWidth > available
                ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
            if (direction != headerBar->direction())
                headerBar->setDirection(direction);
        }
        return QWidget::eventFilter(object, event);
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
        locateButton->setToolButtonStyle(compact ? Qt::ToolButtonTextOnly : Qt::ToolButtonTextBesideIcon);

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

    void adaptSummaryLayout()
    {
        const bool shortPane = height() < 16 * fontMetrics().lineSpacing();
        if (shortPane != compactPadding) {
            compactPadding = shortPane;
            layout()->setContentsMargins(12, shortPane ? 4 : 6, 12, shortPane ? 4 : 8);
            layout()->setSpacing(shortPane ? 4 : 8);
            headerBar->setContentsMargins(11, shortPane ? 3 : 5, 9, shortPane ? 3 : 5);
            metrics->setContentsMargins(11, shortPane ? 3 : 4, 11, shortPane ? 3 : 5);
            phaseStrip->setContentsMargins(10, 0, 10, shortPane ? 3 : 6);
            phaseStrip->setSpacing(shortPane ? 2 : 3);
            returnValue->setMinimumWidth(shortPane ? 0 : regularReturnWidth);
        }
        constexpr int inlineSpacing = 7;
        const auto outer = layout()->contentsMargins();
        const auto inner = metrics->contentsMargins();
        const auto frame = header->contentsMargins();
        const int available = width() - outer.left() - outer.right() - inner.left() - inner.right() - frame.left() - frame.right();
        std::array<int, 2> stacked{}, beside{};
        const auto values = {elapsedMetric, returnValue, cpuMetric, depthMetric, taskMetric};
        for (const auto *value : values) {
            const auto *metric = value->parentWidget();
            if (metric->isHidden())
                continue;
            const size_t group = value == elapsedMetric || value == returnValue ? 0 : 1;
            const auto margins = metric->layout()->contentsMargins() + metric->contentsMargins();
            const int padding = margins.left() + margins.right();
            const int captionWidth = metric->layout()->itemAt(0)->widget()->sizeHint().width();
            const int valueWidth = std::max(value->sizeHint().width(), value->minimumWidth());
            stacked[group] += padding + std::max(captionWidth, valueWidth);
            beside[group] += padding + captionWidth + inlineSpacing + valueWidth;
        }
        auto *taskCaption = taskMetric->parentWidget()->layout()->itemAt(0)->widget();
        const int inlineWidth = beside[0] + beside[1];
        const int withoutTaskCaption = inlineWidth - taskCaption->sizeHint().width() - inlineSpacing;
        const bool compactWait = showingWait && inlineWidth > available && withoutTaskCaption <= available;
        const bool wrap = !compactWait && stacked[0] + stacked[1] > available;
        const auto direction = wrap ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (metrics->direction() != direction) {
            metrics->setDirection(direction);
            metrics->setSpacing(wrap ? 4 : 0);
        }
        taskCaption->setVisible(!compactWait);
        const bool useInline = compactWait ||
            ((shortPane || showingWait) && (wrap ? std::max(beside[0], beside[1]) : inlineWidth) <= available);
        if (useInline == inlineSummary)
            return;
        inlineSummary = useInline;
        for (auto *value : values) {
            auto *line = static_cast<QBoxLayout *>(value->parentWidget()->layout());
            line->setDirection(useInline ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
            line->setSpacing(useInline ? inlineSpacing : 2);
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
        if (code)
            pane->setLineWrapMode(QTextEdit::NoWrap);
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
        QWidget *page, *locationBar;
        SourceLocationLabel *location;
        SourceCodeBrowser *code;
        QToolButton *copy, *openOnline;
    };

    struct SourceContent {
        QJsonArray calls, definitions;
        QString noCall, noDefinition;

        bool hasLocation() const
        {
            const auto located = [](const QJsonValue &frame) {
                return !frame.toObject().value("location").toString().isEmpty();
            };
            return std::any_of(calls.begin(), calls.end(), located) ||
                   std::any_of(definitions.begin(), definitions.end(), located);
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
        auto *bar = new SourceToolbar(page);
        bar->setObjectName(key + QStringLiteral("-bar"));
        stylePaneBar(bar);
        auto *location = bar->location;
        location->setObjectName(key + QStringLiteral("-location"));
        connect(location, &QLabel::linkActivated, this, [](const QString &href) { openSource(QUrl(href)); });
        for (const auto definition : {false, true}) {
            auto *jump = new QToolButton(bar);
            jump->setObjectName(key + (definition ? QStringLiteral("-jump-definition") : QStringLiteral("-jump-call-site")));
            jump->setText(definition ? QStringLiteral("Definition") : QStringLiteral("Call Site"));
            jump->setAutoRaise(true);
            bar->actions->addWidget(jump);
            connect(jump, &QToolButton::clicked, this, [this, definition] { jumpToSource(definition); });
        }
        auto *copy = new QToolButton(bar);
        copy->setObjectName(key + QStringLiteral("-copy"));
        copy->setText(QStringLiteral("Copy"));
        copy->setIcon(page->style()->standardIcon(QStyle::SP_FileIcon));
        copy->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        copy->setAccessibleName(QStringLiteral("Copy source location"));
        copy->setToolTip(QStringLiteral("Copy the resolved source location"));
        copy->setAutoRaise(true);
        connect(copy, &QToolButton::clicked, location, [location] { QApplication::clipboard()->setText(location->location()); });
        bar->actions->addWidget(copy);
        auto *openOnline = new QToolButton(bar);
        openOnline->setObjectName(key + QStringLiteral("-open-online"));
        openOnline->setText(QStringLiteral("Open Online"));
        openOnline->setAutoRaise(true);
        openOnline->setEnabled(false);
        connect(openOnline, &QToolButton::clicked, this, [this] { openSource(activeSourceUrl); });
        bar->actions->addWidget(openOnline);
        layout->addWidget(bar);
        auto *code = static_cast<SourceCodeBrowser *>(makePane(page, label, objectName, true));
        connect(code, &QTextBrowser::anchorClicked, this, &FunctionDetails::openSource);
        page->setFocusProxy(code);
        layout->addWidget(code, 1);
        tabs->addTab(page, QString::fromLatin1(label));
        return {page, bar, location, code, copy, openOnline};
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
            if (!sample.flags)
                return unavailable;
            return (*sample.flags & mask) ? QStringLiteral("<b>Set</b>") : QStringLiteral("Clear");
        };
        const auto row = [](const QString &label, const QString &entryValue, const QString &returnValue) {
            return QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td></tr>").arg(label, entryValue, returnValue);
        };
        auto rows = columnHeadings(context, {{"Scheduling samples", 46}, {"Entry", 27}, {"Return", 27}});
        rows += row(QStringLiteral("Preempt depth"), depth(entry), depth(returned));
        rows += row(QStringLiteral("Need resched"), flag(entry, needReschedFlag), flag(returned, needReschedFlag));
        rows += row(QStringLiteral("Preempt resched"), flag(entry, preemptReschedFlag), flag(returned, preemptReschedFlag));
        const bool ambiguous = (entry.flags.value_or(0) | returned.flags.value_or(0)) & ambiguousReschedFlag;
        if (ambiguous)
            rows += row(QStringLiteral("Version-dependent flag 0x02"), flag(entry, ambiguousReschedFlag), flag(returned, ambiguousReschedFlag));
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
    QString detailRow(const QString &label, const QString &value, bool code = false, int labelWidth = 40,
                      bool shaded = false, ssize_t callLink = -1) const
    {
        auto contents = value.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
        if (value.isEmpty())
            contents = QStringLiteral("<i>Not recorded</i>");
        else if (code)
            contents = QStringLiteral("<tt>%1</tt>").arg(contents);
        if (callLink >= 0 && !value.isEmpty())
            contents = QStringLiteral("<a style='color:%1' href='trace-call:%2'>%3</a>")
                .arg(text->palette().color(QPalette::Link).name()).arg(callLink).arg(contents);
        const auto bg = shaded ? QStringLiteral(" bgcolor='%1'").arg(text->palette().color(QPalette::AlternateBase).name()) : QString();
        return QStringLiteral("<tr><td width='%1%' valign='top'%2>%3</td><td%2>%4</td></tr>")
            .arg(labelWidth).arg(bg, label.toHtmlEscaped(), contents);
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

    void jumpToSource(bool definition)
    {
        const auto &location = definition ? definitionLocation : callSiteLocation;
        activeSourceUrl = definition ? definitionUrl : callSiteUrl;
        const bool linked = isSourceUrl(activeSourceUrl);
        source.location->setLocation(location, linked ? activeSourceUrl : QUrl());
        source.copy->setEnabled(!location.isEmpty());
        source.openOnline->setEnabled(linked);
        source.openOnline->setText(sourceActionLabel(activeSourceUrl));
        source.openOnline->setToolTip(source.openOnline->isEnabled() ? activeSourceUrl.toDisplayString()
            : QStringLiteral("No online link for this source location."));
        const auto heading = definition ? QStringLiteral("definition") : QStringLiteral("call-site");
        const auto anchor = heading + QStringLiteral("-line");
        source.code->trackAnchor(anchor);
        auto *scroll = source.code->verticalScrollBar();
        if (definition)
            source.code->scrollToAnchor(heading);
        else
            scroll->setValue(0);
        if (!location.isEmpty()) {
            const int top = scroll->value();
            source.code->scrollToAnchor(anchor);
            const int context = std::min(source.code->viewport()->height() / 3, source.code->fontMetrics().height() * 4);
            scroll->setValue(std::max(top, scroll->value() - context));
        }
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

    static QString sourceSection(const QJsonArray &frames, const QString &title, const QString &anchor,
                                 const QString &empty, QString &firstLocation, QUrl &firstUrl)
    {
        QString html = QStringLiteral("<h3><a name='%1'>%2</a></h3>").arg(anchor, title.toHtmlEscaped());
        firstLocation.clear();
        firstUrl.clear();
        bool anchoredLine = false;
        for (const auto &frameValue : frames) {
            const auto frame = frameValue.toObject();
            const auto location = frame.value("location").toString();
            if (location.isEmpty())
                continue;
            const QUrl url(frame.value("url").toString(), QUrl::StrictMode);
            if (firstLocation.isEmpty()) {
                firstLocation = location;
                firstUrl = url;
            }
            const auto href = isSourceUrl(url)
                ? url.toString(QUrl::FullyEncoded).toHtmlEscaped()
                : QString();
            const auto onlineLink = [&href](const QString &label) {
                return QStringLiteral("<a class='source-link' href='%1'>%2</a>").arg(href, label.toHtmlEscaped());
            };
            const auto caption = href.isEmpty() ? location.toHtmlEscaped() : onlineLink(location);
            html += QStringLiteral("<p style='margin-bottom:4px'><tt><b>%1</b></tt></p>").arg(caption);
            const auto code = frame.value("code").toArray();
            if (code.isEmpty()) {
                html += href.isEmpty()
                    ? QStringLiteral("<p><i>Source file not available in this preset.</i></p>")
                    : QStringLiteral("<p>Local source unavailable. %1</p>")
                          .arg(onlineLink(QStringLiteral("Open this line online")));
                continue;
            }
            html += QStringLiteral("<pre style='margin-top: 4px'>");
            const auto focusLine = frame.value("line").toInt();
            for (const auto &lineValue : code) {
                const auto line = lineValue.toArray();
                if (line.size() != 2)
                    continue;
                const auto number = line.at(0).toInt();
                const bool matched = number == focusLine;
                const auto numberText = QStringLiteral("%1").arg(number, 6);
                const auto lineUrl = sourceLineUrl(url, focusLine, number);
                QString attributes;
                if (matched && !anchoredLine) {
                    attributes += QStringLiteral(" name='%1-line'").arg(anchor);
                    anchoredLine = true;
                }
                if (!lineUrl.isEmpty())
                    attributes += QStringLiteral(" class='source-link' href='%1'")
                        .arg(lineUrl.toString(QUrl::FullyEncoded).toHtmlEscaped());
                const auto lineNumber = attributes.isEmpty() ? QStringLiteral("<span class='line-number'>%1</span>").arg(numberText)
                    : QStringLiteral("<a%1>%2</a>").arg(attributes, numberText);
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

    void renderSource(const SourceContent &content)
    {
        const auto &[calls, definitions, noCall, noDefinition] = content;
        auto *pane = source.code;
        const bool show = !calls.isEmpty() || !definitions.isEmpty() || !noCall.isEmpty() || !noDefinition.isEmpty();
        source.locationBar->setVisible(show);
        if (!show) {
            callSiteLocation.clear();
            definitionLocation.clear();
            callSiteUrl.clear();
            definitionUrl.clear();
            pane->clear();
            pane->setExtraSelections({});
            jumpToSource(false);
            return;
        }
        const bool dark = pane->palette().color(QPalette::Base).lightness() < 128;
        const auto style = dark ? QStringLiteral(".c-keyword,.kernel-attr{color:#c6a0f6} .kernel-type{color:#8bd5ca} "
            ".c-string{color:#a6da95} .c-number,.kernel-macro{color:#f5a97f} .c-comment,.line-number{color:#a5adcb}")
            : QStringLiteral(".c-keyword,.kernel-attr{color:#7620a3} .kernel-type{color:#005f66} "
                ".c-string{color:#06733c} .c-number,.kernel-macro{color:#9c3e09} .c-comment,.line-number{color:#596577}");
        pane->document()->setDefaultStyleSheet(style + QStringLiteral(" .source-link{color:%1}")
            .arg(pane->palette().color(QPalette::Link).name()));
        pane->setHtml(sourceSection(calls, QStringLiteral("Call Site"), QStringLiteral("call-site"), noCall, callSiteLocation, callSiteUrl) +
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
        pane->setExtraSelections(highlights);
        jumpToSource(callSiteLocation.isEmpty() && !definitionLocation.isEmpty());
    }

    void render(const QJsonObject &metadata = {}, const QString &status = {})
    {
        if (entryRow < 0 || showingWait)
            return;
        const auto prototype = metadata.value(QStringLiteral("prototype")).toString();
        auto callerEmpty = rawReturnAddress.isEmpty() ? QStringLiteral("This call has no recorded return address.")
            : QStringLiteral("No call site resolved with the active preset.");
        pendingSource = SourceContent{metadata.value(QStringLiteral("caller_source")).toArray(),
            metadata.value(QStringLiteral("source")).toArray(), status.isEmpty() || rawReturnAddress.isEmpty() ? callerEmpty : status,
            status.isEmpty() ? QStringLiteral("No function definition resolved with the active preset.") : status};
        const bool showMissingMetadata = status.isEmpty() && prototype.isEmpty() && !pendingSource->hasLocation();
        showPendingSource();

        ArgumentContent content{metadata.value(QStringLiteral("argument_names")).toArray(), prototype.simplified(),
            showMissingMetadata ? QStringLiteral("No source or prototype resolved for this call with the active preset.") : status,
            metadata.value(QStringLiteral("argument_count")).toInt(-1)};
        if (!argumentContent || !(*argumentContent == content)) {
            argumentContent = std::move(content);
            argumentsDirty = true;
            showPendingArguments();
        }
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
        for (int index = 0; index < parameters; ++index) {
            const auto parameter = index < names.size() ? names.at(index).toString() : QString();
            const auto label = parameter.isEmpty() ? QStringLiteral("arg%1").arg(index) : parameter;
            fields += detailRow(label, arguments.at(index), true, 32, index % 2 == 1);
        }
        if (fields.isEmpty())
            fields = detailRow(QStringLiteral("Parameters"), extra ? QStringLiteral("None in the prototype") : QString(), false, 32);
        QString html = detailTable(columnHeadings(text, {{"Parameter", 32}, {"Captured value (raw)", 68}}) + fields, 2);
        if (!prototype.isEmpty())
            html += section(QStringLiteral("Prototype"), QStringLiteral("<tr><td colspan='2'><tt>%1</tt></td></tr>")
                .arg(prototype.toHtmlEscaped()));
        if (!notice.isEmpty())
            html += QStringLiteral("<p><i>%1</i></p>").arg(notice.toHtmlEscaped());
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

    struct MetadataLookup {
        int id;
        QByteArray key;
        quint64 generation;
    };

    static QByteArray metadataKey(QJsonObject request)
    {
        request.remove(QStringLiteral("id"));
        return QJsonDocument(request).toJson(QJsonDocument::Compact);
    }

    void invalidateMetadataCache()
    {
        metadataCache.clear();
        ++metadataGeneration;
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

    void refresh()
    {
        if (entryRow < 0 || showingWait)
            return;
        ++revision;
        pending.reset();
        QJsonObject request{{"id", revision}, {"op", "inspect"}, {"function", name}, {"call_site", callSite},
            {"arguments", int(arguments.size())}, {"preset", QJsonValue::fromVariant(preset->currentData())}};
        syncMetadataConfig();
        if (const auto *cached = metadataCache.object(metadataKey(request))) {
            render(*cached);
            return;
        }
        render({}, QStringLiteral("Looking up source and prototype…"));
        pending = std::move(request);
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
        if (inFlight)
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
        syncMetadataConfig();
        inFlight = MetadataLookup{request.value("id").toInt(), metadataKey(request), metadataGeneration};
        timeout.start(30000);
        worker.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    }

    void showMissingPreset(const QString &name)
    {
        window->statusBar()->showMessage(QStringLiteral("Preset ‘%1’ is unavailable; using the configured default.").arg(name), 8000);
    }

    void readMetadata()
    {
        while (worker.canReadLine()) {
            const auto line = worker.readLine();
            const auto response = QJsonDocument::fromJson(line).object();
            const int id = response.value("id").toInt(-1);
            if (!inFlight || id != inFlight->id)
                continue;
            timeout.stop();
            const auto lookup = std::exchange(inFlight, std::nullopt);
            const auto error = response.value("error").toString();
            if (id == 0) {
                havePresets = true;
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
            } else {
                syncMetadataConfig();
                const bool currentConfig = lookup->generation == metadataGeneration;
                if (currentConfig && metadataStamp && error.isEmpty() &&
                    (!response.value("source").toArray().isEmpty() || !response.value("caller_source").toArray().isEmpty() ||
                     !response.value("prototype").toString().isEmpty())) {
                    metadataCache.insert(lookup->key, new QJsonObject(response), line.size() / 1024 + 4);
                }
                if (id == revision) {
                    if (currentConfig)
                        render(response, error);
                    else
                        refresh();
                }
            }
            sendNext();
        }
    }

    void workerFailed(const QString &reason)
    {
        const bool waiting = pending || (inFlight && inFlight->id == revision);
        inFlight.reset();
        pending.reset();
        timeout.stop();
        if (waiting)
            render({}, reason);
    }

    void goTo(ssize_t row)
    {
        visitEvent(row);
    }

    KsMainWindow *window;
    std::function<bool(ssize_t)> selectFrame;
    std::function<void()> fitSelection;
    std::function<void(ssize_t)> visitEvent;
    std::vector<CallNavigation> stackTrail;
    std::optional<DirectCalls> directCalls;
    std::optional<CalleePageBuild> calleeBuild;
    QTimer calleeTimer;
    std::optional<StackPages> stackPages;
    bool waitReturnAvailable = false;
    int waitReturnScroll = 0;
    std::variant<std::monostate, DeferredCall, DeferredWait> deferred;
    QFrame *header;
    QBoxLayout *headerBar, *metrics;
    QHBoxLayout *headerIdentity, *headerActions;
    QLabel *title, *contextBadge, *elapsedMetric, *taskMetric, *cpuMetric, *depthMetric, *emptyHint, *presetLabel, *returnValue;
    QWidget *summary;
    QSplitter *columns, *waitPane;
    QTabWidget *overviewTabs, *sourceTabs, *waitSummaryTabs, *waitEventTabs;
    WaitPhases *waitPhases;
    QWidget *phaseControls;
    QVBoxLayout *phaseStrip;
    QPushButton *beforeWake, *afterWake;
    QTextBrowser *text, *context, *stack, *callees, *waitText, *waitEvents;
    QWidget *calleesPage, *calleeNavigation;
    QWidget *stackPage, *stackNavigation;
    QToolButton *stackRange;
    QAction *outermostStack, *selectedStack;
    QPushButton *olderStack, *newerStack;
    QLabel *calleePageLabel;
    QPushButton *previousCallees, *nextCallees;
    SourcePreview source;
    std::optional<ArgumentContent> argumentContent;
    std::optional<CallContextDetails> pendingContext;
    std::optional<SourceContent> pendingSource;
    QString callSiteLocation, definitionLocation;
    QUrl callSiteUrl, definitionUrl, activeSourceUrl;
    QList<int> wideSizes, wideWaitSizes;
    int wideOverviewTab = 0;
    QWidget *lastFunctionPage = nullptr;
    bool adaptingLayout = false, preferWaitEvents = false;
    bool shortOverviewTabs = false;
    int regularReturnWidth;
    bool compactPadding = false, inlineSummary = false;
    QComboBox *preset;
    QToolButton *eventButton, *stackBack, *locateButton;
    QWidget *filterBanner;
    QLabel *filterHint;
    QAction *entryAction, *returnAction;
    ssize_t entryRow = -1, returnRow = -1;
    QString name, rawReturnAddress, callSite;
    QStringList arguments;
    QProcess worker;
    QTimer timeout;
    bool havePresets = false, compactLayout = false, showingWait = false, showingWokenPhase = false;
    bool extraArgumentsExpanded = false, argumentsDirty = false;
    int revision = 0;
    std::optional<QJsonObject> pending;
    std::optional<MetadataLookup> inFlight;
    QByteArray metadataConfig;
    std::optional<ConfigStamp> metadataStamp;
    quint64 metadataGeneration = 0;
    QCache<QByteArray, QJsonObject> metadataCache{4096};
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

    const TaskChoice &choiceAt(int row) const { return tasks[row]; }

private:
    std::vector<TaskChoice> tasks;
};

class TaskFilter : public QSortFilterProxyModel {
public:
    TaskFilter(const TaskListModel *tasks, QObject *parent) : QSortFilterProxyModel(parent), tasks(tasks) {}

    void setQuery(const QString &query, bool functionEventsOnly, int streamId)
    {
        const auto trimmed = query.trimmed();
        if (trimmed == name && functionEventsOnly == callsOnly && streamId == stream)
            return;
        name = trimmed;
        bool numeric;
        const int value = name.toInt(&numeric);
        pid = numeric && value > 0 ? value : -1;
        callsOnly = functionEventsOnly;
        stream = streamId;
        invalidateFilter();
    }

    bool preferCurrentTask() const { return pid > 0 || name.isEmpty(); }

protected:
    bool filterAcceptsRow(int row, const QModelIndex &) const override
    {
        const auto &task = tasks->choiceAt(row);
        if ((stream >= 0 && task.key.first != stream) || (callsOnly && !task.hasCalls))
            return false;
        return pid > 0 ? task.key.second == pid : name.isEmpty() || task.name.contains(name, Qt::CaseInsensitive);
    }

private:
    const TaskListModel *tasks;
    QString name;
    int pid = -1, stream = -1;
    bool callsOnly = false;
};

class TaskPicker : public QComboBox {
public:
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
        filter = new TaskFilter(source, popup);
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
        streams->clear();
        streams->addItem(QStringLiteral("All streams"), -1);
        streams->setToolTip({});
        if (!choices.empty() && choices.front().key.first != choices.back().key.first) {
            kshark_context *context = nullptr;
            kshark_instance(&context);
            for (auto entry = choices.cbegin(); entry != choices.cend();) {
                const int id = entry->key.first;
                auto *stream = context ? kshark_get_data_stream(context, id) : nullptr;
                auto label = QStringLiteral("Stream %1").arg(id);
                QString path;
                if (stream && stream->file) {
                    path = QFile::decodeName(stream->file);
                    label += QStringLiteral(" · ") + QFileInfo(path).fileName();
                    if (kshark_is_tep(stream) && !kshark_tep_is_top_stream(stream) && stream->name)
                        label += QStringLiteral(" / ") + QString::fromLocal8Bit(stream->name);
                }
                streams->addItem(label, id);
                streams->setItemData(streams->count() - 1, path.isEmpty() ? label : label + QLatin1Char('\n') + path, Qt::ToolTipRole);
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
        filter->setSourceModel(nullptr);
        setTasks({});
        search->clear();
        callsOnly->setChecked(false);
        setToolTip({});
    }

    void showPopup() override
    {
        if (!count())
            return;
        const auto anchor = mapToGlobal(QPoint(0, height()));
        auto *display = QGuiApplication::screenAt(mapToGlobal(rect().center()));
        const auto screenBounds = (display ? display : screen())->availableGeometry();
        const int popupWidth = std::min(screenBounds.width(), std::max(width(), 410));
        const int popupHeight = std::min(screenBounds.height(), 350);
        const int left = qBound(screenBounds.left(), anchor.x(), screenBounds.right() - popupWidth + 1);
        const int idealTop = anchor.y() + popupHeight <= screenBounds.bottom() + 1 ? anchor.y()
            : anchor.y() - height() - popupHeight;
        const int top = qBound(screenBounds.top(), idealTop, screenBounds.bottom() - popupHeight + 1);
        popup->setGeometry(left, top, popupWidth, popupHeight);
        search->clear();
        if (!filter->sourceModel())
            filter->setSourceModel(source);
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
        if (!filter->sourceModel())
            return;
        filter->setQuery(search->text(), callsOnly->isChecked(), streams->currentData().toInt());
        const int matches = filter->rowCount();
        const auto active = filter->mapFromSource(source->index(currentIndex(), 0));
        const auto next = filter->preferCurrentTask() && active.isValid() ? active : filter->index(0, 0);
        list->setCurrentIndex(next);
        if (next.isValid())
            list->scrollTo(next);
        summary->setText(matches == 0 ? QStringLiteral("No matching tasks") : matches == 1 ? QStringLiteral("1 task")
                                                                                         : QStringLiteral("%1 tasks").arg(matches));
    }

    void choose(const QModelIndex &match)
    {
        const auto entry = filter->mapToSource(match);
        if (!entry.isValid())
            return;
        const int index = entry.row();
        hidePopup();
        setCurrentIndex(index);
        emit activated(index);
    }

    TaskListModel *source;
    QFrame *popup;
    QLineEdit *search;
    QComboBox *streams;
    QCheckBox *callsOnly;
    QLabel *summary;
    QListView *list;
    TaskFilter *filter;
};

class ToolbarStatus : public QLabel {
public:
    explicit ToolbarStatus(QWidget *parent) : QLabel(parent)
    {
        setTextFormat(Qt::PlainText);
        setMargin(4);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    }

    void setText(const QString &message)
    {
        QLabel::setText(message);
        setToolTip(message);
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
        const auto visible = fontMetrics().elidedText(text(), Qt::ElideRight, available.width());
        style()->drawItemText(&painter, available, Qt::AlignVCenter | Qt::AlignLeft,
                              palette(), isEnabled(), visible, QPalette::WindowText);
    }

private:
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

class Timeline : public QObject {
    struct EventInspection { ssize_t row; int taskPid; bool wait; bool fromEvents = false; };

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
        details = new FunctionDetails(window, displayPreferences, [this](ssize_t row) { return revealStackFrame(row); },
                                      [this] { focusInspection(InspectionFocus::Locate); }, [this] { showFilteredInspection(); },
                                      [this](ssize_t row) { inspectWaitCall(row); }, [this] { returnToWait(); },
                                      [this] { focusInspection(InspectionFocus::DetailsFit); },
                                      [this](bool woken) { return selectWaitPhase(woken); },
                                      [this](ssize_t row) { visitOriginalEvent(row); });
        window->addTraceDetailsTab(details, QString::fromLatin1("Selection Details"));
#endif
        controls = new QToolBar(QStringLiteral("FuncGraph Timeline"), window);
        controls->setObjectName(QStringLiteral("funcgraph-timeline-toolbar"));
        controls->setMovable(false);
        task = new TaskPicker(controls);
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
        color->setToolTip(QStringLiteral("Context colors: Task (blue), SoftIRQ (green), HardIRQ (orange), NMI (purple)."));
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
        displayMenuButton->setToolTip(QStringLiteral("Timeline display options and overlays"));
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
        auto *resetDisplay = new QAction(QStringLiteral("Reset display preferences"), this);
        resetDisplay->setObjectName(QStringLiteral("funcgraph-timeline-reset-display"));
        resetDisplay->setToolTip(QStringLiteral("Reset slice colors, reschedule marks and divider widths without changing filters or time range"));
        controls->addWidget(display);
        viewMenu->setToolTipsVisible(true);
        connect(viewMenu, &QMenu::aboutToShow, this, [this, viewMenu, resetDisplay] {
            viewMenu->clear();
            if (compactToolbar) {
                addViewOptions(viewMenu, QStringLiteral("Call depth"), depth);
                viewMenu->addSeparator();
                addViewOptions(viewMenu, QStringLiteral("Color by"), color);
                viewMenu->addSeparator();
            }
            viewMenu->addSection(QStringLiteral("Overlays"));
            viewMenu->addAction(rescheduleMarkers);
            viewMenu->addSeparator();
            viewMenu->addAction(resetDisplay);
        });
        connect(resetDisplay, &QAction::triggered, this, [this] {
            displayPreferences.reset();
            const QSignalBlocker blockColor(color), blockOverlay(rescheduleMarkers);
            color->setCurrentIndex(color->findData(ByContext));
            rescheduleMarkers->setChecked(false);
#ifdef KS_HAS_TRACE_DETAILS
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
        findAction->setShortcut(QKeySequence::Find);
        findAction->setToolTip(QStringLiteral("Find calls, reschedule events or Off-CPU waits in this task (Ctrl+F)"));
        findAction->setEnabled(false);
        reportAction = controls->addAction(controls->style()->standardIcon(QStyle::SP_FileDialogDetailedView),
                                           QStringLiteral("HTML report…"));
        reportAction->setObjectName(QStringLiteral("funcgraph-timeline-html-report"));
        reportAction->setToolTip(QStringLiteral("Open an HTML report for this task and time window"));
        reportAction->setEnabled(false);
        reportButton = qobject_cast<QToolButton *>(controls->widgetForAction(reportAction));
        reportButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        connect(reportAction, &QAction::triggered, this, [this] {
            if (!enabled || loading || !indexed)
                return;
            const auto *histo = graph->model()->histo();
            std::optional<TimelineReportScope::Entry> focus;
            std::optional<TimelineReportScope::Wait> waitFocus;
            const auto *data = this->window->traceDataStore();
            const auto rawIdentity = [&](ssize_t row) -> std::optional<TimelineReportScope::Entry> {
                if (row < 0 || row >= data->size())
                    return {};
                const auto *entry = data->rows()[row];
                if (entry->stream_id != stream || entry->offset < 0)
                    return {};
                return TimelineReportScope::Entry{entry->cpu, entry->offset};
            };
            if (picked && lastInspection && lastInspection->eventRow == selected) {
                const auto row = lastInspection->intervalRow;
                if (lastInspection->wait) {
                    if (const auto *wait = waitAt(row)) {
                        const auto out = rawIdentity(wait->out), resume = rawIdentity(wait->in), wake = rawIdentity(wait->wake);
                        if (out && resume && (wait->wake < 0 || wake))
                            waitFocus = TimelineReportScope::Wait{*out, *resume, wake, wake && (selected == wait->wake || selected == wait->in)};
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
                ? std::next(lanes.begin(), visibleLevels - 1)->first : -1;
            analyzeTimeline(this->window, {stream, pid, {histo->min, histo->max}, markerSearchWindow(), focus, reportColor,
                                           cpu->currentData().toInt(), reportDepth, waitFocus});
        });
        returnView = controls->addAction(controls->style()->standardIcon(QStyle::SP_ArrowBack), QStringLiteral("Back to view"));
        returnView->setObjectName(QStringLiteral("funcgraph-timeline-return-view"));
        returnView->setToolTip(QStringLiteral("Restore the time range and scroll position before the first jump. Keep the selection, filters, and A/B markers."));
        returnViewButton = qobject_cast<QToolButton *>(controls->widgetForAction(returnView));
        if (returnViewButton)
            returnViewButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        returnView->setVisible(false);
        connect(returnView, &QAction::triggered, this, &Timeline::restoreView);
        controls->addWidget(status);
        window->addToolBar(Qt::TopToolBarArea, controls);
        controls->hide();
        controls->toggleViewAction()->setVisible(false);
        controls->installEventFilter(this);
        createSearchBar();

        graph->installEventFilter(this);
        auto *scroll = window->graphPtr()->findChild<QScrollArea *>();
        if (scroll && scroll->widget() && (scroll->widget() == graph || scroll->widget()->isAncestorOf(graph))) {
            timelineScroll = scroll->verticalScrollBar();
            timelineViewport = scroll->viewport();
            timelineViewport->installEventFilter(this);
            connect(timelineScroll, &QScrollBar::valueChanged, this, [this] {
                viewportAnchoredLane.reset();
                ++interactionRevision;
                dismissTimelineMenus();
                refreshVisibleTracks();
            });
        }
        if (auto *layout = qobject_cast<QBoxLayout *>(window->graphPtr()->layout())) {
            indexBanner = new QFrame(window->graphPtr());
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
            cancelIndexing = new QPushButton(QStringLiteral("Cancel"), indexBanner);
            cancelIndexing->setObjectName(QStringLiteral("funcgraph-timeline-cancel-indexing"));
            cancelIndexing->setAccessibleName(QStringLiteral("Cancel FuncGraph timeline preparation"));
            cancelIndexing->setToolTip(QStringLiteral("Stop preparing this task and close the FuncGraph Timeline"));
            bannerLayout->addWidget(cancelIndexing);
            connect(cancelIndexing, &QPushButton::clicked, this, [this] {
                close();
                graph->setFocus(Qt::OtherFocusReason);
            });
            layout->insertWidget(0, indexBanner);
            indexBanner->hide();
            indexNoticeDelay.setSingleShot(true);
            indexNoticeDelay.setInterval(120);
            connect(&indexNoticeDelay, &QTimer::timeout, this, &Timeline::showIndexNotice);
        }
        hoverLine = new QWidget(graph);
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
        }
        connect(graph, &KsGLWidget::paintTaskExtension, this, &Timeline::paint);
        connect(graph->model(), &QAbstractItemModel::modelReset, this, [this] {
            invalidateHits();
            if (!hoverLine->isHidden())
                updateHover(hoverLine->x());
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
        auto select = [this](size_t row) {
            viewportAnchoredLane.reset();
            if (picked && !sameInspectedPhase(row))
                picked.reset();
            selected = row;
            resetSearchPosition();
            graph->update();
        };
        connect(window, &KsMainWindow::traceRowRevealed, this, select);
        connect(window->viewPtr(), &KsTraceViewer::select, this, select);
#if defined(KS_HAS_EVENT_MENU_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        connect(window->viewPtr(), &KsTraceViewer::prepareEventContextMenu, this, &Timeline::prepareEventInspection);
#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
        auto *viewer = window->viewPtr();
        inspectButton = new QToolButton(viewer);
        inspectButton->setObjectName(QStringLiteral("funcgraph-inspect-selected-event"));
        inspectButton->setText(QStringLiteral("Inspect"));
        inspectButton->setAccessibleName(QStringLiteral("Inspect selected event in FuncGraph"));
        inspectButton->setFocusPolicy(Qt::StrongFocus);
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
        updateEventInspector();
#endif
#endif
        auto followMarker = [this] {
            if (markingSliceInterval)
                return;
            picked.reset();
            auto *markers = this->window->traceMarkers();
            selected = markers->getState() == DualMarkerState::A ? markers->markerAPos() : markers->markerBPos();
            resetSearchPosition();
            graph->update();
        };
        connect(window->traceMarkers(), &KsDualMarkerSM::markersChanged, this, followMarker);
        connect(window->traceMarkers(), &KsDualMarkerSM::markSwitchForView, this, followMarker);
        connect(window->traceMarkers(), &KsDualMarkerSM::markersChanged, this, [this] {
            if (!loading && !searchBar->isHidden() && currentSearchScope() == SearchScope::Markers && searchWindow != markerSearchWindow())
                restartSearch();
        });
        connect(controls, &QToolBar::visibilityChanged, this, [this](bool visible) {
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
            invalidateHits();
            restartSearch();
#ifdef KS_HAS_TRACE_DETAILS
            updateInspectionFilterHint();
#endif
            graph->update();
        });
        connect(color, qOverload<int>(&QComboBox::currentIndexChanged), graph, qOverload<>(&QWidget::update));
        connect(depth, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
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
#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
        connect(window, &KsMainWindow::traceRowsAppending, this, &Timeline::captureAppendView);
#endif
        connect(window, &KsMainWindow::traceRowsLoading, this, [this] {
            loading = true;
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
            hideHover();
            clearCatalog();
            clearRecentTasks();
            clearIndex();
            graph->setTaskExtension(-1, -1, 0);
        });
        connect(window, &KsMainWindow::traceRowsLoaded, this, [this] {
            loading = false;
            syncToolbarToggle();
#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
            restoreAppendView();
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
#endif
            clearCatalog();
            clearRecentTasks();
            clearIndex();
            if (!loading && enabled)
                QTimer::singleShot(0, this, [this] { if (!loading && enabled) populate(stream, pid); });
        });
        connect(window, &KsMainWindow::traceWindowClosing, this, [this] {
            enabled = false;
            delete groupMenu.data();
            delete sliceMenu.data();
#ifdef KS_HAS_TRACE_DETAILS
            this->window->setProperty(timelinePresetProperty, QVariant());
            delete details;
#endif
            delete hoverReadout;
            delete hoverLine;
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

    void toggle()
    {
        if (loading || window->traceDataStore()->size() <= 0)
            return;
        if (enabled) {
            close();
            return;
        }
#if defined(KS_HAS_EVENT_MENU_EXTENSION) && defined(KS_HAS_TRACE_DETAILS)
        const auto row = window->viewPtr()->selectedRow();
        const auto choices = eventInspectionChoices(row);
        const int taskId = choices.previous > 0 ? choices.previous : choices.next;
        if (taskId > 0) {
            if (const auto *entry = inspectableEntry(row)) {
                open(entry->stream_id, taskId);
                return;
            }
        }
#endif
        open(-1, -1);
    }

    void open(int streamId, int taskId, [[maybe_unused]] std::optional<EventInspection> event = {})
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
        populate(streamId, taskId);
    }

#ifdef KS_HAS_TRACE_DETAILS
    void inspectCall(ssize_t row)
    {
        const auto *data = window->traceDataStore();
        if (!loading && row >= 0 && row < data->size() && data->rows()[row]->pid > 0)
            requestEventInspection({row, data->rows()[row]->pid, false});
    }
#endif

    const Scan *callsFor(int streamId, int taskId) const
    {
        return isCurrent(streamId, taskId) && !loading && indexed ? &calls : nullptr;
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

    enum class Phase { Idle, Discover, Read, Prepare };
    enum class TimelineNotice { Hidden, Progress, Empty };
    enum SearchMode { SearchCalls, SearchReschedule, SearchEntry, SearchReturn,
                      SearchWaits, SearchBlocked, SearchPreempted, SearchRunnable };
    enum class SearchScope { Task, View, Markers };
    using SearchWindow = std::pair<int64_t, int64_t>;
    using ViewPosition = std::pair<SearchWindow, int>;
    struct SearchRefinement {
        QString text;
        std::vector<size_t> positions;
    };
    struct RankedMatch { int64_t elapsed; size_t position; };
    struct ResultScroll { int offset; bool byDuration; };
    using DurationOrder = std::vector<RankedMatch>;

    struct Slice {
        int64_t startTime, endTime;
        ssize_t entry, end;
        int symbol;
        CallContext context;
        uint8_t rescheduleSamples;
    };

    struct Lane {
        std::vector<Slice> slices;
        QHash<int, std::vector<size_t>> byCpu;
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

    struct Inspection {
        ssize_t eventRow, intervalRow;
        bool wait;
        std::pair<int64_t, int64_t> range;
    };

#ifdef KS_HAS_TRACE_DETAILS
    struct WaitReturn {
        Inspection inspection;
        ViewPosition view;
    };
#endif

    struct TaskView {
        int cpuId, depthLimit;
        std::optional<int> scrollOffset;
        std::optional<Inspection> inspection;
        DetailsReading reading;
    };

#ifdef KS_HAS_SESSION_EXTENSIONS
    struct SessionInspection {
        ssize_t eventRow, intervalRow;
        bool wait, showDetails;
        DetailsReading reading;
    };

    struct WorkspaceView {
        QPair<int, int> key;
        TaskView task;
        std::optional<SessionInspection> inspection;
    };

#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
    struct AppendView {
        WorkspaceView workspace;
        const kshark_entry *event, *interval;
    };
#endif
#endif

    struct RecentTask {
        QPair<int, int> key;
        Scan calls;
        WaitIndex waits;
        std::map<int, Lane> lanes;
        Symbols symbols;
        QMap<int, bool> cpus;
        bool partialCalls;
        size_t stringBytes, memory;
    };

    struct CallHit { const Slice *slice; int depth; };
    struct GroupHit { size_t first, count; const Slice *selection = nullptr; };
    struct WaitHit { size_t index; bool woken; };
    struct WaitGroupHit { size_t first, last, count; };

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

    struct LabelHit { QRect rect; size_t index; };

    struct HitLane {
        int index = -1;
        const Lane *calls = nullptr;
        std::vector<Hit> hits;
        std::vector<LabelHit> labels;
        std::optional<LabelHit> selectedLabel;

        void reset(int lane = -1)
        {
            index = lane;
            calls = nullptr;
            hits.clear();
            labels.clear();
            selectedLabel.reset();
        }
    };

    struct RasterKey {
        QRect plot;
        int64_t min, max, binSize;
        ssize_t selectedRow;
        int colorIndex;
        bool rescheduleMarkers;
        qreal ratio;
        QFont font;
        QPainter::RenderHints hints;

        auto fields() const { return std::tie(plot, min, max, binSize, selectedRow, colorIndex, rescheduleMarkers, ratio, font, hints); }
        bool operator==(const RasterKey &other) const { return fields() == other.fields(); }
    };

    struct RasterFrame {
        QImage image;
        QRect band;
        int pixelTop;
        qreal phase;
    };

    struct RowRange {
        ssize_t begin = 0, end = 0;
    };

    struct CandidateRows {
        static constexpr ssize_t minSkippedGap = 256;
        static constexpr int maxExtraPerKey = 15;
        static constexpr size_t maxExtraTotal = 32768;
        RowRange first;
        QVector<RowRange> extra;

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

    struct CatalogStream {
        StreamEvents events;
        SchedulingEvents sched;
        CandidateRows shared, losses;
    };

    struct TaskEntry {
        ssize_t row;
        bool hasCalls;
        CandidateRows calls;
        bool hasLaterReturn = false;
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
        const bool tight = controls->width() < qMax(560, em * 36);
        const int taskLength = tight ? 9 : compact ? 13 : 22;
        taskLabelAction->setVisible(!tight);
        if (task->minimumContentsLength() != taskLength)
            task->setMinimumContentsLength(taskLength);
        if (compact == compactToolbar)
            return;
        compactToolbar = compact;
        displayMenuButton->menu()->hide();
        displayCombos->setVisible(!compact);
        reportButton->setToolButtonStyle(compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
        if (returnViewButton)
            returnViewButton->setToolButtonStyle(compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    }

    void showIndexNotice()
    {
        status->setTextPainted(false);
        indexBanner->show();
    }

    void hideIndexNotice()
    {
        indexNoticeDelay.stop();
        if (indexBanner)
            indexBanner->hide();
        status->setTextPainted(true);
    }

    void setTimelineStatus(const QString &message, TimelineNotice notice = TimelineNotice::Hidden)
    {
        if (status->text() != message)
            status->setText(message);
        if (!indexNotice)
            return;
        if (notice == TimelineNotice::Hidden) {
            hideIndexNotice();
            return;
        }
        if (indexNotice->text() != message)
            indexNotice->setText(message);
        const bool pending = notice == TimelineNotice::Progress;
        cancelIndexing->setVisible(pending);
        if (!pending) {
            indexNoticeDelay.stop();
            showIndexNotice();
        } else if (indexBanner->isHidden() && !indexNoticeDelay.isActive()) {
            indexNoticeDelay.start();
        }
    }

    void adaptSearchToolbar()
    {
        const int wideWidth = query->minimumWidth() + searchFilters->sizeHint().width() +
            searchNavigation->sizeHint().width() + searchStatus->sizeHint().width() + searchClose->sizeHint().width() + 20;
        const bool compact = searchBar->width() < wideWidth;
        if (compact == compactSearchToolbar)
            return;
        compactSearchToolbar = compact;
        searchLayout->removeWidget(searchFilters);
        if (compact)
            searchLayout->addWidget(searchFilters, 1, 0, 1, 5, Qt::AlignLeft);
        else
            searchLayout->addWidget(searchFilters, 0, 1);
    }

    void createSearchBar()
    {
        searchBar = new QToolBar(QStringLiteral("Timeline search"), window);
        searchBar->setObjectName(QStringLiteral("funcgraph-timeline-find-toolbar"));
        searchBar->setMovable(false);
        searchBar->setIconSize(QSize(16, 16));
        searchBar->toggleViewAction()->setVisible(false);
        auto *content = new QWidget(searchBar);
        content->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        searchLayout = new QGridLayout(content);
        searchLayout->setContentsMargins(0, 0, 0, 0);
        searchLayout->setSpacing(2);
        searchLayout->setColumnStretch(0, 2);
        searchLayout->setColumnStretch(3, 1);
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
        query->setToolTip(QStringLiteral("Enter part of a function name or prefix the full recorded name with = for an exact match. In wait modes, enter part of the blocked location."));
        query->setPlaceholderText(QStringLiteral("Function name…"));
        query->setClearButtonEnabled(true);
        query->setMinimumWidth(200);
        query->installEventFilter(this);
        searchLayout->addWidget(query, 0, 0);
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
        searchScope = new QComboBox(searchFilters);
        searchScope->setObjectName(QStringLiteral("funcgraph-timeline-find-scope"));
        searchScope->setAccessibleName(QStringLiteral("Search time range"));
        searchScope->addItem(QStringLiteral("Whole task"), int(SearchScope::Task));
        searchScope->addItem(QStringLiteral("In view"), int(SearchScope::View));
        searchScope->addItem(QStringLiteral("Between A/B"), int(SearchScope::Markers));
        searchScope->installEventFilter(this);
        filters->addWidget(searchScope);
        const auto [refresh, refreshButton] = addButton(searchFilters, "funcgraph-timeline-find-refresh-view",
            QStringLiteral("Use current view"), searchBar->style()->standardIcon(QStyle::SP_BrowserReload));
        refreshSearchView = refresh;
        refreshSearchView->setToolTip(QStringLiteral("Replace the saved search range with the current timeline view"));
        refreshSearchView->setVisible(false);
        filters->addWidget(refreshButton);
        searchLayout->addWidget(searchFilters, 1, 0, 1, 5, Qt::AlignLeft);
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
        searchLayout->addWidget(searchNavigation, 0, 2);
        createSearchResults();
        searchStatus = new ToolbarStatus(content);
        searchStatus->setObjectName(QStringLiteral("funcgraph-timeline-find-status"));
        searchLayout->addWidget(searchStatus, 0, 3);
        const auto [closeAction, closeButton] = addButton(content, "funcgraph-timeline-find-close",
            QStringLiteral("Close"), searchBar->style()->standardIcon(QStyle::SP_DialogCloseButton));
        searchClose = closeButton;
        closeAction->setToolTip(QStringLiteral("Close Timeline search (Esc in the search field)"));
        searchLayout->addWidget(searchClose, 0, 4);
        searchBar->addWidget(content);
        window->addToolBarBreak(Qt::TopToolBarArea);
        window->addToolBar(Qt::TopToolBarArea, searchBar);
        searchBar->hide();
        searchBar->installEventFilter(this);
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
        resultsTable->setColumnWidth(SearchResultsModel::Time, resultsTable->fontMetrics().horizontalAdvance(QStringLiteral("−0000000000.000000000 s")) + 16);
        resultsTable->setColumnWidth(SearchResultsModel::Cpu, 50);
        resultsTable->setColumnWidth(SearchResultsModel::Depth, 54);
        resultsTable->setColumnWidth(SearchResultsModel::Endpoint, 66);
        resultsTable->setColumnWidth(SearchResultsModel::Duration, resultsTable->fontMetrics().horizontalAdvance(QStringLiteral("00000.000 ms")) + 14);
        resultsTable->installEventFilter(this);
        resultsOrder->installEventFilter(this);
        layout->addWidget(resultsTable);
        resultsFooter = new QWidget(resultsPopup);
        auto *footerLayout = new QHBoxLayout(resultsFooter);
        footerLayout->setContentsMargins(4, 2, 6, 3);
        resultsSummary = new ToolbarStatus(resultsFooter);
        resultsSummary->setObjectName(QStringLiteral("funcgraph-timeline-results-summary"));
        resultsSummary->setFixedHeight(resultsSummary->fontMetrics().height() + 10);
        resultsOpen = new QPushButton(QStringLiteral("Open"), resultsFooter);
        resultsOpen->setObjectName(QStringLiteral("funcgraph-timeline-results-open"));
        resultsOpen->setAccessibleName(QStringLiteral("Open selected result"));
        resultsOpen->setToolTip(QStringLiteral("Open the highlighted result in Timeline and Events (Enter)."));
        resultsOpen->setEnabled(false);
        resultsOpen->installEventFilter(this);
        footerLayout->addWidget(resultsSummary, 1);
        footerLayout->addWidget(resultsOpen);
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
        if (!name.isEmpty())
            summary += QStringLiteral(" · %1").arg(name);
        resultsSummary->setText(summary);
        resultsSummary->setToolTip(QStringLiteral("<qt>%1</qt>").arg(summary.toHtmlEscaped()));
    }

    int layoutSearchResults(int availableWidth)
    {
        using Column = SearchResultsModel;
        const bool waits = searchingWaits();
        const auto metrics = resultsTable->fontMetrics();
        const int cpuWidth = 50;
        const int depthWidth = waits ? 0 : 54;
        const int endpointWidth = waits ? metrics.horizontalAdvance(QStringLiteral("State at switch-out")) + 18 : 66;
        const int scrollWidth = resultsTable->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, resultsTable);
        const int fixedWidth = resultsTable->columnWidth(Column::Time) + resultsTable->columnWidth(Column::Duration) + scrollWidth + 4;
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
        const auto below = anchor->mapToGlobal(QPoint(0, anchor->height()));
        auto *display = QGuiApplication::screenAt(anchor->mapToGlobal(anchor->rect().center()));
        const auto bounds = (display ? display : window->screen())->availableGeometry();
        const int width = layoutSearchResults(std::min(bounds.width(), searchBar->width()));
        const int height = std::min(bounds.height(), resultsOrderBar->sizeHint().height() + resultsTable->horizontalHeader()->height() +
            std::min(12, resultsModel->rowCount()) * resultsTable->verticalHeader()->defaultSectionSize() + resultsFooter->sizeHint().height() + 4);
        const int left = qBound(bounds.left(), query->mapToGlobal(QPoint()).x(), bounds.right() - width + 1);
        const int idealTop = below.y() + height <= bounds.bottom() + 1 ? below.y() : below.y() - anchor->height() - height;
        const int top = qBound(bounds.top(), idealTop, bounds.bottom() - height + 1);
        resultsPopup->setGeometry(left, top, width, height);
        resultsPopup->show();
        updateResultOrder(true);
        resultsTable->setFocus(Qt::PopupFocusReason);
    }

    bool isDurationOrder() const { return resultsOrder->currentIndex() == 1; }

    size_t resultPosition(size_t row) const
    {
        return appliedDurationOrder && rankedOrder && row < rankedOrder->size() ? (*rankedOrder)[row].position : row;
    }

    static bool rankBefore(const RankedMatch &left, const RankedMatch &right)
    {
        return left.elapsed != right.elapsed ? left.elapsed > right.elapsed : left.position < right.position;
    }

    std::optional<size_t> resultRow(size_t position) const
    {
        if (!appliedDurationOrder || !rankedOrder)
            return position;
        const RankedMatch key{matchDuration(matches[position]), position};
        const auto found = std::lower_bound(rankedOrder->cbegin(), rankedOrder->cend(), key, rankBefore);
        if (found == rankedOrder->cend() || found->position != position)
            return std::nullopt;
        return size_t(found - rankedOrder->cbegin());
    }

    void updateResultOrder(bool opening = false)
    {
        const bool duration = isDurationOrder();
        if (!duration)
            cancelDurationRanking();
        const bool ranking = duration && !rankedOrder && matches.size() > 1;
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
            rankingInput->reserve(matches.size());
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
        auto &input = *rankingInput;
        do {
            const auto end = std::min(matches.size(), input.size() + indexBatchRows);
            while (input.size() < end)
                input.push_back({matchDuration(matches[input.size()]), input.size()});
        } while (input.size() < matches.size() && !budget.hasExpired(indexBudgetMs));
        if (input.size() < matches.size()) {
            rankTimer.start(1);
            return;
        }
        const auto ranking = std::exchange(rankingInput, {});
        const auto revision = rankingRevision;
        rankWorker = QThread::create([ranking] {
            auto *thread = QThread::currentThread();
            if (thread->isInterruptionRequested())
                return;
            struct Interrupted {};
            size_t comparisons = 0;
            try {
                std::sort(ranking->begin(), ranking->end(), [&](const RankedMatch &left, const RankedMatch &right) {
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
        dismissSearchResults();
        jumpToMatch(position);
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
                : searchSampleMask() ? QStringLiteral("No matching reschedule events") : QStringLiteral("No matching calls in current filters"));
        else if (matchPosition)
            searchStatus->setText(QStringLiteral("%1 / %2").arg(qulonglong(*matchPosition + 1)).arg(total));
        else if (searchingWaits())
            searchStatus->setText(total == 1 ? QStringLiteral("1 matching wait") : QStringLiteral("%1 matching waits").arg(total));
        else if (searchSampleMask())
            searchStatus->setText(total == 1 ? QStringLiteral("1 matching event") : QStringLiteral("%1 matching events").arg(total));
        else
            searchStatus->setText(total == 1 ? QStringLiteral("1 matching call") : QStringLiteral("%1 matching calls").arg(total));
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
        searchEnd = waitMode ? waits.spans.size() : samples ? calls.rescheduleOrder.size() : calls.calls.size();
        searchFirstRow = 0;
        if (!searchWindow)
            return;
        const auto *data = window->traceDataStore();
        auto **rows = data->rows();
        auto **end = rows + data->size();
        searchFirstRow = std::lower_bound(rows, end, searchWindow->first,
            [](const kshark_entry *row, int64_t time) { return row->ts < time; }) - rows;
        const ssize_t after = std::upper_bound(rows + searchFirstRow, end, searchWindow->second,
            [](int64_t time, const kshark_entry *row) { return time < row->ts; }) - rows;
        if (waitMode) {
            searchPosition = std::lower_bound(waits.spans.cbegin(), waits.spans.cend(), searchFirstRow,
                [](const Wait &wait, ssize_t row) { return wait.in < row; }) - waits.spans.cbegin();
            searchEnd = std::lower_bound(waits.spans.cbegin() + searchPosition, waits.spans.cend(), after,
                [](const Wait &wait, ssize_t row) { return wait.out < row; }) - waits.spans.cbegin();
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

    void findFunction(const QString &name)
    {
        showSearchBar();
        const auto exactQuery = QLatin1Char('=') + name;
        {
            const QSignalBlocker blockKind(searchKind), blockQuery(query);
            preferredSearchMode = SearchCalls;
            searchKind->setCurrentIndex(searchKind->findData(int(SearchCalls)));
            if (searchingWaits())
                storedCallQuery = exactQuery;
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
        if (previousWaitMode != waitMode) {
            const QSignalBlocker block(query);
            (previousWaitMode ? storedWaitQuery : storedCallQuery) = query->text();
            query->setText(waitMode ? storedWaitQuery : storedCallQuery);
        }
        query->setPlaceholderText(waitMode ? QStringLiteral("Blocked location (optional)…") : QStringLiteral("Function name…"));
        resultsModel->setWaits(waitMode);
        searchText = query->text().trimmed();
        searchExact = !waitMode && searchText.startsWith(QLatin1Char('='));
        if (searchExact)
            searchText.remove(0, 1);
        searchSymbolHash = searchExact && !searchText.isEmpty() ? std::optional(sliceNameHash(searchText)) : std::nullopt;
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
            searchStatus->setText(QStringLiteral("Set both A and B to search between them"));
        } else if (!indexed) {
            searchStatus->setText(QStringLiteral("Waiting for task index…"));
        } else if (waitMode ? waits.spans.empty() : lanes.empty()) {
            searchStatus->setText(waitMode ? QStringLiteral("No complete Off-CPU waits in this task") : QStringLiteral("No complete calls in this task"));
        } else if (searchExact && searchText.isEmpty()) {
            searchStatus->setText(QStringLiteral("Enter a full function name after ="));
        } else if (searchText.isEmpty() && searchMode == SearchCalls && !minimumDuration && scope == SearchScope::Task) {
            searchStatus->setText(QStringLiteral("Search current task, CPU and call levels"));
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

    int64_t matchDuration(size_t index) const
    {
        auto **rows = window->traceDataStore()->rows();
        if (searchingWaits()) {
            const auto &wait = waits.spans[index];
            return rows[wait.in]->ts - rows[wait.out]->ts;
        }
        const auto &call = searchCandidate(index).call;
        return rows[call.exit]->ts - rows[call.entry]->ts;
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
        if (column == SearchResultsModel::Duration)
            return traceDuration(matchDuration(index));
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

    bool matchesFunctionName(const QString &name) const
    {
        return searchExact ? name == searchText : name.contains(searchText, Qt::CaseInsensitive);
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
            symbols.entries.size() <= indexBatchRows) {
            std::optional<uint32_t> matchingHash;
            bool multipleHashes = false;
            for (const auto &symbol : std::as_const(symbols.entries)) {
                if (!matchesFunctionName(symbol.name))
                    continue;
                if (matchingHash && *matchingHash != symbol.hash) {
                    multipleHashes = true;
                    break;
                }
                matchingHash = symbol.hash;
            }
            if (!matchingHash) {
                finishSearch();
                return;
            }
            if (!multipleHashes)
                searchSymbolHash = matchingHash;
        }
        auto **rows = window->traceDataStore()->rows();
        const int visibleLevels = levels();
        const int highestDepth = !visibleLevels ? -1 : visibleLevels == int(lanes.size()) ? lanes.rbegin()->first
            : std::next(lanes.begin(), visibleLevels - 1)->first;
        const int cpuFilter = cpu->currentData().toInt();
        QElapsedTimer budget;
        budget.start();
        const bool useBlocks = !searchRefinement && !waitMode && !searchSamples && !calls.blocks.empty() &&
            (searchFirstRow || searchSymbolHash);
        do {
            if (useBlocks && searchPosition % callRangeBlock == 0) {
                const auto &block = calls.blocks[searchPosition / callRangeBlock];
                if (block.lastReturn < searchFirstRow || (searchSymbolHash && !block.mayContainSymbol(*searchSymbolHash))) {
                    searchPosition = std::min(total, searchPosition + callRangeBlock);
                    continue;
                }
            }
            const auto end = std::min(total, searchPosition + indexBatchRows);
            for (; searchPosition < end; ++searchPosition) {
                const auto position = searchRefinement ? searchRefinement->positions[searchPosition] : searchPosition;
                if (waitMode) {
                    const auto &wait = waits.spans[position];
                    const auto *out = rows[wait.out];
                    if ((searchMode == SearchWaits || (searchMode == SearchBlocked && wait.state == Blocked) ||
                         (searchMode == SearchPreempted && wait.state == Preempted) || (searchMode == SearchRunnable && wait.state == Runnable)) &&
                        (cpuFilter < 0 || out->cpu == cpuFilter) && rows[wait.in]->ts - out->ts >= minimumDuration &&
                        (searchText.isEmpty() || wait.where.contains(searchText, Qt::CaseInsensitive)))
                        matches.push_back(position);
                    continue;
                }
                const auto candidate = searchCandidate(position);
                const auto &call = candidate.call;
                if ((searchSamples && !(searchSamples & candidate.endpoint)) || call.exit < searchFirstRow ||
                    call.depth > highestDepth || rows[call.exit]->ts - rows[call.entry]->ts < minimumDuration ||
                    (cpuFilter >= 0 && rows[call.entry]->cpu != cpuFilter))
                    continue;
                if (searchText.isEmpty()) {
                    matches.push_back(position);
                    continue;
                }
                auto match = matchingSymbols.constFind(call.address);
                if (match == matchingSymbols.cend()) {
                    const auto *symbol = symbols.find(call.address);
                    match = matchingSymbols.insert(call.address, symbol && matchesFunctionName(symbol->name));
                }
                if (*match)
                    matches.push_back(position);
            }
        } while (searchPosition < total && !budget.hasExpired(indexBudgetMs));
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

    void rememberViewJump(const ViewPosition &origin)
    {
        if (!viewOrigin && origin != currentViewPosition()) {
            viewOrigin = origin;
            returnView->setVisible(true);
        }
    }

    void clearViewOrigin()
    {
        viewOrigin.reset();
        returnView->setVisible(false);
    }

    bool fitInterval(SearchWindow range)
    {
        const auto origin = currentViewPosition();
        if (!graph->zoomToTimeRange(range.first, range.second))
            return false;
        rememberViewJump(origin);
        return true;
    }

#ifdef KS_HAS_TRACE_DETAILS
    void visitOriginalEvent(ssize_t row)
    {
        const auto *data = window->traceDataStore();
        if (row < 0 || row >= data->size())
            return;

        const auto origin = currentViewPosition();
#ifdef KS_HAS_TRACE_DETAILS_RETURN
        window->visitOriginalTraceRow(row, details->isVisible() ? details : nullptr);
#else
        window->showTraceDetailsTab(window->viewPtr());
        window->revealTraceRow(row);
#endif
        if (enabled && indexed && !loading)
            rememberViewJump(origin);
        if (!(data->rows()[row]->visible & KS_TEXT_VIEW_FILTER_MASK))
            window->statusBar()->showMessage(QStringLiteral("The event list filter hides this row."), 5000);
    }
#endif

    bool restoreViewPosition(ViewPosition position)
    {
        const auto [range, scroll] = position;
        auto *model = graph->model();
        auto *histo = model->histo();
        const auto *data = window->traceDataStore();
        if (!histo->n_bins || !data->size())
            return false;
        viewportAnchoredLane.reset();
        if (range != SearchWindow{histo->min, histo->max}) {
            ksmodel_set_bining(histo, histo->n_bins, range.first, range.second);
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
        if (!viewOrigin || !indexed || loading || window->graphPtr()->isBusy())
            return;
        if (restoreViewPosition(*viewOrigin)) {
            clearViewOrigin();
            graph->setFocus(Qt::ShortcutFocusReason);
        }
    }

    void jumpToMatch(size_t position)
    {
        if (!indexed || loading || position >= matches.size() || window->graphPtr()->isBusy())
            return;
#ifdef KS_HAS_RETURN_TO_EVENT
        const auto *events = window->viewPtr();
        const auto eventOrigin = events->isVisible() ? events->selectedRow() : -1;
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
            const auto *histo = graph->model()->histo();
            const auto candidate = searchCandidate(index);
            const auto &call = candidate.call;
            const auto start = rows[call.entry]->ts, end = rows[call.exit]->ts;
            if (start < histo->min || end > histo->max || end - start < 4 * histo->bin_size)
                graph->zoomToTimeRange(start, end);
            const auto lane = int(std::distance(lanes.begin(), lanes.find(call.depth))) + 1;
            revealCall(candidate.row, call.entry, std::make_pair(start, end));
#ifdef KS_HAS_TRACE_DETAILS
            if (!details->isVisible())
                window->showTraceDetailsTab(details);
#endif
            window->graphPtr()->scrollToTaskExtensionLane(lane * laneHeight + laneHeight / 2);
            rememberViewJump(origin);
        }
#ifdef KS_HAS_RETURN_TO_EVENT
        if (eventOrigin >= 0)
            window->offerReturnToEvent(eventOrigin, details);
#endif
        previewedResult.reset();
        resultScroll.reset();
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
#ifdef KS_HAS_TRACE_DETAILS
        pendingEvent.reset();
        clearWaitReturn();
#endif
        closeSearch();
        clearViewOrigin();
        findAction->setEnabled(false);
        reportAction->setEnabled(false);
        indexTimer.stop();
        hideIndexNotice();
        if (!indexed)
            clearIndex();
        controls->hide();
        applyLayout();
    }

    void populate(int preferredStream = -1, int preferredPid = -1)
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
        if (data->size() <= 0) {
            rebuild();
            return;
        }
        if (!catalogReady) {
            if (phase != Phase::Discover) {
                phase = Phase::Discover;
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
                    found = catalogStreams.emplace(streamId, CatalogStream{events, schedulingEvents(events.tep), {}, {}}).first;
                }
                slot = {streamId, found == catalogStreams.end() ? nullptr : &found->second};
            }
            cursor.lastStream = slot;
        }
        auto *stream = cursor.lastStream.value;
        if (stream && id == KS_EVENT_OVERFLOW)
            stream->losses.add(row, extraRangeCount);
        else if (stream && stream->sched.canAffectWait(id))
            stream->shared.add(row, extraRangeCount);
        if (taskId <= 0 || id < 0)
            return;
        const bool hasCalls = stream && (id == stream->events.entry || id == stream->events.retaddrEntry);
        if (cursor.lastTask.stream != streamId || cursor.lastTask.pid != taskId) {
            const auto hash = (unsigned(streamId) * 31) ^ unsigned(taskId);
            auto &slot = cursor.tasks[hash % cursor.tasks.size()];
            if (slot.stream != streamId || slot.pid != taskId) {
                const auto key = qMakePair(streamId, taskId);
                auto found = taskCatalog.find(key);
                if (found == taskCatalog.end())
                    found = taskCatalog.insert(key, {row, hasCalls, {}});
                slot = {streamId, taskId, &found.value()};
            }
            cursor.lastTask = slot;
        }
        auto &task = *cursor.lastTask.value;
        if (hasCalls && !task.hasCalls) {
            task.row = row;
            task.hasCalls = true;
        }
        const bool isReturn = stream && id == stream->events.exit;
        if (isReturn && task.hasCalls)
            task.hasLaterReturn = true;
        if (hasCalls || isReturn)
            task.calls.add(row, extraRangeCount);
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
                if (firstWithCalls < 0 && it->hasCalls)
                    firstWithCalls = int(pendingTasks.size());
                if (it->hasLaterReturn && (firstEndpointEntry < 0 || it->row < firstEndpointEntry)) {
                    firstEndpointEntry = it->row;
                    firstWithEndpoints = int(pendingTasks.size());
                }
                pendingTasks.push_back({key, name ? QString::fromLocal8Bit(name.get()) : QStringLiteral("Task"), it->hasCalls});
                taskRows.push_back(std::move(it->calls));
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

    void selectPreferredTask()
    {
        const int preferred = task->rowForTask(preferredTask);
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

    void clearIndex(bool preserveNotice = false)
    {
        invalidateHits();
        clearViewOrigin();
        indexed = false;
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
        symbols = {};
        indexCpus.clear();
        indexStringBytes = 0;
#ifdef KS_HAS_TRACE_DETAILS
        clearWaitReturn();
        details->clear();
#endif
        picked.reset();
        lastInspection.reset();
        calls = {};
        waits = {};
        lanes.clear();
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
        TaskView view{cpu->currentData().toInt(), depth->currentData().toInt(), std::nullopt, lastInspection, {}};
#ifdef KS_HAS_TRACE_DETAILS
        if (view.inspection)
            view.reading = details->readingPosition(view.inspection->wait);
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
        return entry->stream_id == streamId ? entry : nullptr;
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
        auto view = taskViews.value(key, TaskView{-1, allLevels, {}, {}, {}});
        auto inspection = sessionTask ? sessionInspection : std::nullopt;
        if (indexed && view.inspection)
            inspection = SessionInspection{view.inspection->eventRow, view.inspection->intervalRow,
                                           view.inspection->wait, details->isVisibleTo(window), view.reading};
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

#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
    void captureAppendView()
    {
        appendView.reset();
        auto workspace = captureWorkspace();
        if (!workspace)
            return;
        const auto &inspection = workspace->inspection;
        const auto *event = inspection ? workspaceEntry(inspection->eventRow, workspace->key.first) : nullptr;
        const auto *interval = inspection ? workspaceEntry(inspection->intervalRow, workspace->key.first) : nullptr;
        appendView = AppendView{std::move(*workspace), event, interval};
    }

    void restoreAppendView()
    {
        auto saved = std::exchange(appendView, {});
        if (!saved)
            return;
        auto &workspace = saved->workspace;
        if (workspace.inspection) {
            const auto *data = window->traceDataStore();
            const auto event = data->rowOf(saved->event), interval = data->rowOf(saved->interval);
            if (event >= 0 && interval >= 0) {
                workspace.inspection->eventRow = event;
                workspace.inspection->intervalRow = interval;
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
        TaskView view{state.value(QStringLiteral("cpu")).toInt(-1), state.value(QStringLiteral("depth")).toInt(allLevels), {}, {}, {}};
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
                                   readPosition(QStringLiteral("stack")), readPosition(QStringLiteral("callees"))};
            workspace.inspection = SessionInspection{event, interval, wait,
                                                     inspection.value(QStringLiteral("visible")).toBool(), std::move(reading)};
        }
        restoreWorkspace(workspace);
    }

    void finishSessionInspection()
    {
        const auto key = std::exchange(sessionTask, {});
        const auto inspection = std::exchange(sessionInspection, {});
        if (!key || *key != qMakePair(stream, pid) || !inspection)
            return;
        const auto event = inspection->eventRow, interval = inspection->intervalRow;
        auto **rows = window->traceDataStore()->rows();
        if (inspection->wait) {
            const auto *wait = waitAt(interval);
            if (!wait || (event != wait->out && event != wait->in && event != wait->wake && event != wait->reason))
                return;
            const bool afterWake = wait->wake >= 0 && (event == wait->wake || event == wait->in);
            const auto first = afterWake ? wait->wake : wait->out;
            const auto last = afterWake || wait->wake < 0 ? wait->in : wait->wake;
            restoreInspection({event, interval, true, {rows[first]->ts, rows[last]->ts}}, inspection->reading);
        } else {
            const auto *call = callAt(calls, interval);
            if (!call || call->exit < 0)
                return;
            restoreInspection({event, interval, false, {rows[interval]->ts, rows[call->exit]->ts}}, inspection->reading);
        }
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

    bool sameInspectedPhase(ssize_t row) const
    {
        if (!lastInspection)
            return false;
        const auto &inspection = *lastInspection;
        if (row == inspection.eventRow)
            return true;
        if (!inspection.wait) {
            const auto *call = callAt(calls, inspection.intervalRow);
            return call && (row == call->entry || row == call->exit);
        }
        const auto *wait = waitAt(inspection.intervalRow);
        if (!wait)
            return false;
        const bool woken = wait->wake >= 0 && (inspection.eventRow == wait->wake || inspection.eventRow == wait->in);
        if (woken)
            return row == wait->wake || row == wait->in;
        return row == wait->out || row == wait->reason || (wait->wake < 0 && row == wait->in);
    }

    void restoreInspection(const Inspection &inspection, [[maybe_unused]] const DetailsReading &reading = {})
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
        picked = inspection.range;
        selected = inspection.eventRow;
        resetSearchPosition();
#ifdef KS_HAS_TRACE_DETAILS
        if (wait)
            details->inspectWait(*wait, inspection.eventRow, task->currentText(), describeSwitchOut(callAtSwitchOut(wait->out)), false);
        else
            details->inspect(calls, inspection.intervalRow, false, false, reading);
        details->restoreReadingPage(reading.page, inspection.wait);
        updateInspectionFilterHint();
#endif
    }

    size_t estimateIndexBytes() const
    {
        size_t bytes = sizeof(RecentTask) + indexStringBytes + calls.calls.capacity() * sizeof(Call) +
            calls.blocks.capacity() * sizeof(CallBlock) +
            calls.rescheduleOrder.capacity() * sizeof(RescheduleReference) +
            waits.bytes() + symbols.bytes() +
            size_t(indexCpus.size()) * 64 + size_t(calls.streams.size()) * (sizeof(StreamEvents) + 64);
        for (const auto &lane : lanes) {
            bytes += sizeof(lane) + 4 * sizeof(void *) + lane.second.slices.capacity() * sizeof(Slice) +
                size_t(lane.second.byCpu.capacity()) * sizeof(void *);
            for (const auto &indices : lane.second.byCpu)
                bytes += sizeof(indices) + 4 * sizeof(void *) + indices.capacity() * sizeof(size_t);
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
            taskRows[taskIndex].appendTo(indexRanges);
            info->second.losses.appendTo(indexRanges);
            info->second.shared.appendTo(indexRanges, waitScanner->firstScheduledRow());
            std::sort(indexRanges.begin(), indexRanges.end(), [](const RowRange &left, const RowRange &right) {
                return left.begin < right.begin;
            });
            size_t merged = 0;
            for (const auto range : indexRanges) {
                if (merged && range.begin <= indexRanges[merged - 1].end)
                    indexRanges[merged - 1].end = std::max(indexRanges[merged - 1].end, range.end);
                else
                    indexRanges[merged++] = range;
            }
            indexRanges.resize(merged);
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
            if (enabled && !loading && window->traceDataStore()->size() > 0)
                setTimelineStatus(QStringLiteral("No selectable tasks in this recording"), TimelineNotice::Empty);
            else
                setTimelineStatus(QStringLiteral("Open a trace to select a task"));
            applyLayout();
            return;
        }
        if ((indexed || phase == Phase::Read || phase == Phase::Prepare) && choice[0].toInt() == stream && choice[1].toInt() == pid) {
            const bool ready = indexed && (!lanes.empty() || !waits.spans.empty());
            findAction->setEnabled(ready);
            reportAction->setEnabled(ready);
            if (indexed) {
                const auto view = taskViews.constFind(qMakePair(stream, pid));
                applyLayout([&] { revealTaskLanes(view == taskViews.cend() ? nullptr : &*view); });
            } else {
                applyLayout();
            }
            return;
        }
        const auto key = qMakePair(choice[0].toInt(), choice[1].toInt());
        auto recent = takeRecentTask(key);
        rememberTaskView();
        rememberTask();
        clearIndex(!indexed);
        stream = key.first;
        pid = key.second;
        if (recent) {
            calls = std::move(recent->calls);
            waits = std::move(recent->waits);
            lanes = std::move(recent->lanes);
            symbols = std::move(recent->symbols);
            indexCpus = std::move(recent->cpus);
            partialCalls = recent->partialCalls;
            indexStringBytes = recent->stringBytes;
            finishIndex();
            return;
        }
        callScanner.emplace(stream, pid);
        waitScanner.emplace(stream, pid, switchRouting);
        planTaskScan(task->currentIndex());
        sliceIndex = waitIndex = 0;
        partialCalls = false;
        phase = Phase::Read;
        setTimelineStatus(QStringLiteral("Indexing selected task · 0%"), TimelineNotice::Progress);
        applyLayout();
        indexTimer.start(1);
    }

    static int progress(ssize_t done, ssize_t total) { return total ? int(100.0 * done / total) : 100; }

    void updateCatalogStatus(ssize_t size)
    {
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
        } else if (phase == Phase::Prepare) {
            prepareBatch(rows, budget);
        }
    }

    void readBatch(kshark_entry **rows, const QElapsedTimer &budget)
    {
        while (indexRange < indexRanges.size() && !budget.hasExpired(indexBudgetMs)) {
            const auto &range = indexRanges[indexRange];
            const auto end = indexRow + std::min<ssize_t>(indexBatchRows, range.end - indexRow);
            indexRead += end - indexRow;
            for (; indexRow < end; ++indexRow) {
                const auto *entry = rows[indexRow];
                if (entry->stream_id != stream)
                    continue;
                callScanner->readTask(entry, indexRow);
                waitScanner->read(rows, indexRow, pid);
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
            setTimelineStatus(QStringLiteral("Preparing timeline…"), TimelineNotice::Progress);
        } else {
            setTimelineStatus(QStringLiteral("Indexing selected task · %1%").arg(progress(indexRead, indexTotal)), TimelineNotice::Progress);
        }
        indexTimer.start(1);
    }

    void prepareBatch(kshark_entry **rows, const QElapsedTimer &budget)
    {
        auto *tep = calls.streams.value(stream).tep;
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
                    continue;
                }
                const auto *entry = rows[call.entry];
                const int entryCpu = entry->cpu;
                indexCpus[entryCpu] = true;
                int symbol = symbols.id(call.address);
                if (symbol < 0) {
                    const auto name = functionName(tep, call.address);
                    const auto display = sliceLabel(name);
                    indexStringBytes += 32 + size_t(name.capacity() + 1) * sizeof(QChar);
                    if (display != name)
                        indexStringBytes += 32 + size_t(display.capacity() + 1) * sizeof(QChar);
                    symbol = symbols.append(call.address, {name, display, sliceNameHash(name)});
                }
                block.addSymbol(symbols.entries.at(symbol).hash);
                auto &lane = lanes[call.depth];
                lane.byCpu[entryCpu].push_back(lane.slices.size());
                lane.slices.push_back({entry->ts, rows[call.exit]->ts, call.entry, call.exit,
                                       symbol, call.context, call.rescheduleSamples});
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
        else
            finishIndex();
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
            : waits.spans.empty() ? QStringLiteral("Calls · no complete off-CPU waits")
                                 : QStringLiteral("Calls · off-CPU · wake-up");
        if (waits.partial || calls.lost || calls.incomplete || partialCalls)
            text += QStringLiteral(" · partial data");
        setTimelineStatus(text, empty ? TimelineNotice::Empty : TimelineNotice::Hidden);
        indexed = true;
        if (auto *panel = window->findChild<CallTreePanel *>(QString::fromLatin1(dockName)))
            static_cast<CallTree *>(panel)->taskIndexReady();
        findAction->setEnabled(!empty);
        reportAction->setEnabled(!empty);
        updateSearchModes();
        restartSearch();
#ifndef KS_HAS_TRANSIENT_TASK_PLOT
        auto *traceGraph = window->graphPtr();
        if (!graph->_streamPlots.value(stream)._taskList.contains(pid))
            traceGraph->addTaskPlot(stream, pid);
#endif
        applyLayout([&] { revealTaskLanes(view); });
#ifdef KS_HAS_SESSION_EXTENSIONS
        finishSessionInspection();
#endif
#ifdef KS_HAS_TRACE_DETAILS
        if (!pendingEvent && view && view->inspection)
#else
        if (view && view->inspection)
#endif
            restoreInspection(*view->inspection, view->reading);
#ifdef KS_HAS_TRACE_DETAILS
        finishEventInspection();
#endif
    }

    int levels() const
    {
        const int available = int(lanes.size());
        const int requested = depth->currentData().toInt();
        return requested == allLevels ? available : std::min(available, requested);
    }

    void applyLayout(const std::function<void()> &positionScroll = {})
    {
        invalidateHits();
        const bool showTracks = enabled && indexed && !loading && (!lanes.empty() || !waits.spans.empty());
        const int height = showTracks ? (levels() + 1) * laneHeight + 3 : 0;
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

    const Call *callAtSwitchOut(ssize_t row) const
    {
        for (auto lane = lanes.rbegin(); lane != lanes.rend(); ++lane) {
            const auto &slices = lane->second.slices;
            const auto slice = std::upper_bound(slices.cbegin(), slices.cend(), row,
                [](ssize_t target, const Slice &candidate) { return target < candidate.end; });
            if (slice != slices.cend() && slice->entry < row)
                return callAt(calls, slice->entry);
        }
        return nullptr;
    }

    int viewportTop() const
    {
        return timelineViewport ? graph->mapFrom(timelineViewport, QPoint()).y() : 0;
    }

    QRect visibleTrackBand(const QRect &plot, int laneCount) const
    {
        if (plot.isEmpty())
            return {};
        const QRect band(0, 0, plot.right() + 1, laneCount * laneHeight);
        if (!timelineViewport)
            return band;
        return band.intersected(QRect(0, viewportTop() - plot.top(), band.width(), timelineViewport->height()));
    }

    ssize_t rasterSelection() const
    {
        const auto *data = window->traceDataStore();
        if (selected < 0 || selected >= data->size())
            return -1;
        const auto *entry = data->rows()[selected];
        if (entry->stream_id != stream || entry->event_id < 0)
            return -1;
        if (entry->pid == pid) {
            const auto events = calls.streams.constFind(stream);
            if (events != calls.streams.cend() && (entry->event_id == events->entry ||
                    entry->event_id == events->retaddrEntry || entry->event_id == events->exit))
                return selected;
        }
        const auto wait = std::lower_bound(waits.spans.cbegin(), waits.spans.cend(), selected,
            [](const Wait &span, ssize_t row) { return span.in < row; });
        return wait != waits.spans.cend() && (selected == wait->out || selected == wait->in ||
                selected == wait->reason || selected == wait->wake) ? selected : -1;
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
        const int laneCount = levels() + 1;
        const auto localPlot = plot.translated(0, -plot.top());
        const auto paintDirect = [&](int firstLane, int endLane) {
            painter->save();
            painter->translate(0, plot.top());
            paintSlices(painter, localPlot, firstLane, endLane);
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
        const RasterKey key{localPlot, histo->min, histo->max, histo->bin_size, rasterSelection(), color->currentIndex(),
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
        const auto drawRaster = [&](const RasterFrame &frame) {
            const qreal top = (frame.pixelTop - frame.phase) / ratio;
            const QPointF origin(0, plot.top() + top);
#ifdef KS_HAS_NATIVE_TASK_RASTER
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
        const int visibleLaneCapacity = timelineViewport ? (timelineViewport->height() + laneHeight - 1) / laneHeight + 3 : laneCount;
        fitHitLanes(std::min(laneCount, std::max(visibleLaneCapacity, endLane - firstLane)));
        const auto haveHits = [&](int first, int end) {
            for (int lane = first; lane < end; ++lane)
                if (!paintedHitLane(lane))
                    return false;
            return true;
        };
        const auto matching = std::find_if(rasterFrames.begin(), rasterFrames.end(),
            [phase](const RasterFrame &frame) { return frame.phase == phase; });
        if (matching != rasterFrames.end() && matching->band == paintedTrackBand && haveHits(firstLane, endLane)) {
            drawRaster(*matching);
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
            if (!overlap.isEmpty() && haveHits(overlap.top() / laneHeight, (overlap.bottom() + 1) / laneHeight))
                previous.emplace(std::move(*matching));
            else
                overlap = {};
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
        if (previous) {
            const int copyTop = qRound(overlap.top() * ratio + phase);
            const int copyEnd = qRound((overlap.bottom() + 1) * ratio + phase);
            const auto stride = layer.bytesPerLine();
            std::memcpy(layer.scanLine(copyTop - pixelTop), previous->image.constScanLine(copyTop - previous->pixelTop),
                        size_t(stride) * (copyEnd - copyTop));
            previous.reset();
        }
        QPainter raster(&layer);
        raster.setFont(key.font);
        raster.setRenderHints(key.hints);
        const auto top = (pixelTop - phase) / ratio;
        raster.translate(0, -top);
        if (overlap.isEmpty()) {
            paintSlices(&raster, localPlot, firstLane, endLane);
        } else {
            const int overlapFirst = overlap.top() / laneHeight;
            const int overlapEnd = (overlap.bottom() + 1) / laneHeight;
            if (firstLane < overlapFirst)
                paintSlices(&raster, localPlot, firstLane, overlapFirst);
            if (overlapEnd < endLane)
                paintSlices(&raster, localPlot, overlapEnd, endLane);
        }
        raster.end();
        rasterPixels += pixels;
        rasterFrames.push_back({std::move(layer), paintedTrackBand, pixelTop, phase});
        drawRaster(rasterFrames.back());
    }

    void paintSlices(QPainter *painter, const QRect &plot, int firstLane, int endLane)
    {
        const auto *histo = graph->model()->histo();
        auto **rows = window->traceDataStore()->rows();
        const QColor groupFill(0x73, 0x73, 0x73);
        const QColor sliceText(0x24, 0x32, 0x46);
        const QColor rescheduleInk(0x9a, 0x4b, 0x00);
        const auto colorMode = ColorMode(color->currentData().toInt());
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
                const auto shade = sliceColor(hash, slice.context, cpuId, colorMode);
                fill = {key, shade, shade.rgb()};
            }
            return fill;
        };
        const bool showReschedule = rescheduleMarkers->isChecked();
        const auto metrics = painter->fontMetrics();
        constexpr int labelGap = 5;
        constexpr int labelInset = 7;
        const int minLabelWidth = metrics.horizontalAdvance(QStringLiteral("nn…"));
        QRect nameAnchor;
        QString selectedName;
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
                metrics.elidedText(name, Qt::ElideRight, std::max(0, plot.left() - 14)));
        };
        const auto paintInlineName = [&](const QRect &rect, const QString &text, const QColor &ink) {
            const auto fitted = metrics.elidedText(text, Qt::ElideRight, rect.width() - labelInset);
            if (!fitted.isEmpty() && fitted != QStringLiteral("…")) {
                painter->setPen(ink);
                painter->drawText(rect.adjusted(4, 0, -3, 0), Qt::AlignVCenter, fitted);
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
        auto box = [&](const QRect &clipped, const QColor &fill, const QString &text,
                       bool isSelected, bool showSelectedName = false) {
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
            const int available = clipped.width() - labelInset;
            const bool keepName = isSelected && showSelectedName && !text.isEmpty();
            if (keepName && (available <= 0 || metrics.horizontalAdvance(text) > available)) {
                nameAnchor = clipped;
                selectedName = text;
            } else if (!text.isEmpty() && (keepName || available >= minLabelWidth ||
                       (available > 0 && text.size() <= 3 &&
                        metrics.horizontalAdvance(text) <= available))) {
                paintInlineName(clipped, text, isSelected ? QColor(Qt::black) : sliceText);
            }
        };
        const auto paintSelectedName = [&]() -> QRect {
            if (nameAnchor.isEmpty())
                return {};
            constexpr int padding = 5;
            const int leftRoom = nameAnchor.left() - plot.left() - labelGap;
            const int rightRoom = plot.right() - nameAnchor.right() - labelGap;
            const int width = metrics.horizontalAdvance(selectedName) + 2 * padding;
            const bool onRight = rightRoom >= width || rightRoom >= leftRoom;
            const int labelWidth = std::min(width, onRight ? rightRoom : leftRoom);
            if (labelWidth - 2 * padding < minLabelWidth && labelWidth != width)
                return {};
            const int left = onRight ? nameAnchor.right() + 1 + labelGap : nameAnchor.left() - labelGap - labelWidth;
            const QRect badge(left, nameAnchor.top(), labelWidth, nameAnchor.height());
            const int center = nameAnchor.center().y();
            painter->setPen(sliceText);
            painter->drawLine(onRight ? nameAnchor.right() + 1 : badge.right() + 1, center,
                              onRight ? badge.left() - 1 : nameAnchor.left() - 1, center);
            painter->fillRect(badge, sliceText);
            painter->setPen(Qt::white);
            painter->drawText(badge.adjusted(padding, 0, -padding, 0), Qt::AlignVCenter,
                metrics.elidedText(selectedName, Qt::ElideRight, labelWidth - 2 * padding));
            return onRight ? badge.adjusted(-labelGap, 0, 0, 0) : badge.adjusted(0, 0, labelGap, 0);
        };
        const auto paintCallNames = [&](HitLane &range, const QRect &selectedBadge, bool buildHits) {
            int freeFrom = plot.left();
            for (size_t index = 0; index < range.hits.size(); ++index) {
                const auto &hit = range.hits[index];
                const auto &rect = hit.rect;
                const int previousEnd = freeFrom;
                freeFrom = std::max(freeFrom, hit.rightmost + 1 + labelGap);
                const auto *call = std::get_if<CallHit>(&hit.detail);
                if (call && hit.highlighted && buildHits && !selectedBadge.isEmpty())
                    range.selectedLabel = LabelHit{selectedBadge, index};
                if (call && !hit.highlighted) {
                    const auto &name = symbolFor(*call->slice).label;
                    const int inlineRoom = selectedBadge.intersects(rect) ? 0 : rect.width() - labelInset;
                    if (!name.isEmpty()) {
                        const int rightStart = rect.right() + 1 + labelGap;
                        int rightLimit = index + 1 < range.hits.size() ? range.hits[index + 1].rect.left() - labelGap : plot.right() + 1;
                        const int leftLimit = rect.left() - labelGap;
                        int leftStart = previousEnd;
                        if (!selectedBadge.isEmpty()) {
                            if (selectedBadge.right() > rect.right())
                                rightLimit = std::min(rightLimit, selectedBadge.left());
                            if (selectedBadge.left() < rect.left())
                                leftStart = std::max(leftStart, selectedBadge.right() + 1);
                        }
                        const int rightRoom = rightStart >= freeFrom ? rightLimit - rightStart : 0;
                        const int leftRoom = leftLimit - leftStart;
                        if (std::max({inlineRoom, leftRoom, rightRoom}) <= 0)
                            continue;
                        const int width = metrics.horizontalAdvance(name);
                        if (width <= inlineRoom) {
                            paintInlineName(rect, name, sliceText);
                            continue;
                        }
                        const bool onRight = rightRoom >= width || (leftRoom < width && rightRoom >= leftRoom);
                        const int room = onRight ? rightRoom : leftRoom;
                        const int labelWidth = std::min(width, room);
                        QString fitted;
                        if (room >= width)
                            fitted = name;
                        else if (room >= minLabelWidth && room > inlineRoom)
                            fitted = metrics.elidedText(name, Qt::ElideRight, labelWidth);
                        if (!fitted.isEmpty() && fitted != QStringLiteral("…")) {
                            const QRect labelRect(onRight ? rightStart : leftLimit - labelWidth,
                                                  rect.top(), labelWidth, rect.height());
                            const int center = rect.center().y();
                            painter->setPen(sliceText);
                            painter->drawLine(onRight ? rect.right() + 1 : labelRect.right() + 1, center,
                                              onRight ? rightStart - 1 : rect.left() - 1, center);
                            painter->drawText(labelRect, Qt::AlignVCenter | (onRight ? Qt::AlignLeft : Qt::AlignRight), fitted);
                            if (buildHits)
                                range.labels.push_back({labelRect, index});
                            if (onRight)
                                freeFrom = labelRect.right() + 1 + labelGap;
                        } else if (inlineRoom >= minLabelWidth) {
                            paintInlineName(rect, name, sliceText);
                        }
                    }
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
        auto depthLane = std::next(lanes.cbegin(), firstDepthLane - 1);
        for (int lane = firstDepthLane; lane < endLane; ++lane, ++depthLane) {
            const auto &[recordedDepth, callsInLane] = *depthLane;
            auto &range = hitLanes[size_t(lane) % hitLanes.size()];
            const bool buildHits = range.index != lane;
            if (buildHits) {
                range.reset(lane);
                range.calls = &callsInLane;
            }
            nameAnchor = {};
            label(lane, QStringLiteral("Depth %1").arg(recordedDepth));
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
                        box(rect, groupFill, symbolFor(*group->selection).label, true, true);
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
                    box(rect, fill.color, shape.highlighted ? symbolFor(slice).label : QString{}, shape.highlighted, true);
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
            auto drawVisible = [&](auto begin, auto last, auto sliceOf) {
                auto first = std::lower_bound(begin, last, histo->min, [&](const auto &item, int64_t time) {
                    return sliceOf(item).endTime < time;
                });
                last = std::upper_bound(first, last, histo->max, [&](int64_t time, const auto &item) {
                    return time < sliceOf(item).startTime;
                });
                while (first != last) {
                    const auto &slice = sliceOf(*first);
                    const int pixel = xOf(slice.startTime);
                    const auto binEnd = histo->min + int64_t(pixel - plot.left() + 1) * histo->bin_size;
                    const bool fitsPixel = slice.endTime < binEnd || pixel == plot.right();
                    auto after = first + 1;
                    if (fitsPixel && after != last) {
                        if (pixel == plot.right()) {
                            after = last;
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
                        Hit shape{callBounds(pixel, right), slice.entry, slice.startTime, slice.endTime,
                                  CallHit{&slice, recordedDepth}, selected == slice.entry || selected == slice.end};
                        paintCallHit(shape);
                        addHit(range, std::move(shape));
                    } else {
                        const auto &tail = sliceOf(*(after - 1));
                        const Slice *groupSelection = nullptr;
                        if (selected >= slice.entry && selected <= tail.end) {
                            const auto match = std::lower_bound(first, after, selected, [&](const auto &item, ssize_t row) {
                                return sliceOf(item).end < row;
                            });
                            if (match != after) {
                                const auto &member = sliceOf(*match);
                                if (selected == member.entry || selected == member.end)
                                    groupSelection = &member;
                            }
                        }
                        Hit shape{callBounds(pixel, pixel), -1, slice.startTime, tail.endTime,
                                  GroupHit{size_t(first - begin), size_t(count), groupSelection}};
                        paintCallHit(shape);
                        addHit(range, std::move(shape));
                    }
                    first = after;
                }
            };
            if (buildHits) {
                if (cpuFilter < 0) {
                    drawVisible(callsInLane.slices.cbegin(), callsInLane.slices.cend(), [](const Slice &slice) -> const Slice & {
                        return slice;
                    });
                } else if (const auto subset = callsInLane.byCpu.constFind(cpuFilter); subset != callsInLane.byCpu.cend()) {
                    drawVisible(subset->cbegin(), subset->cend(), [&](size_t index) -> const Slice & { return callsInLane.slices[index]; });
                }
            } else {
                for (const auto &shape : range.hits)
                    paintCallHit(shape);
            }
            flushGroups();
            flushStrip();
            const auto selectedBadge = paintSelectedName();
            paintCallNames(range, selectedBadge, buildHits);
        }
        if (firstLane > 0)
            return;
        const int lane = 0;
        label(lane, QStringLiteral("Off-CPU"));
        const auto paintWaitHit = [&](const Hit &shape) {
            if (const auto *phase = std::get_if<WaitHit>(&shape.detail)) {
                const auto &wait = waits.spans[phase->index];
                const auto fill = phase->woken ? QColor("#a6ccad") : wait.state == Blocked ? QColor("#9aa3ad") : QColor("#f2c14e");
                box(shape.rect, fill, waitPhaseTitle(wait, phase->woken), shape.highlighted);
            } else {
                box(shape.rect, groupFill, {}, shape.highlighted);
            }
        };
        auto &range = hitLanes.front();
        if (range.index == lane) {
            for (const auto &shape : range.hits)
                paintWaitHit(shape);
            return;
        }
        range.reset(lane);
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
            (selected == selection->out || selected == selection->in ||
             (selected >= 0 && (selected == selection->reason || selected == selection->wake))) &&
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
        int64_t sharedEnd = 0;
        bool sharedSelected = false;
        const auto flushWaitPixel = [&] {
            if (!pending)
                return;
            if (shared.count == 1) {
                drawWait(*pending);
            } else {
                Hit shape{sliceBounds(lane, pending->left, pending->right), -1, pending->start, sharedEnd, shared, sharedSelected};
                paintWaitHit(shape);
                addHit(range, std::move(shape));
            }
            pending.reset();
        };
        const auto joinWaitPixel = [&](const WaitPhase &phase, size_t last, size_t count, int64_t end, bool highlighted) {
            if (pending) {
                shared.last = last;
                shared.count += count;
                sharedEnd = end;
                sharedSelected |= highlighted;
            } else {
                pending = phase;
                shared = {phase.index, last, count};
                sharedEnd = end;
                sharedSelected = highlighted;
            }
        };
        for (auto position = lowerBound(0, waitLane.size(), histo->min); position < waitLane.size();) {
            const auto index = waitLane.spanAt(position);
            const auto &wait = waits.spans[index];
            const auto start = rows[wait.out]->ts;
            if (start >= histo->max)
                break;
            if (start >= histo->min && position + 1 < waitLane.size()) {
                const int pixel = xOf(start);
                const auto edge = histo->min + int64_t(pixel - plot.left() + 1) * histo->bin_size;
                if (endTime(position + 1) < edge) {
                    const auto after = lowerBound(position + 2, waitLane.size(), edge);
                    const auto last = waitLane.spanAt(after - 1);
                    if (pending && pending->left != pixel)
                        flushWaitPixel();
                    const WaitPhase first{index, wait.reason >= 0 ? wait.reason : wait.out, start,
                        rows[wait.wake >= 0 ? wait.wake : wait.in]->ts, pixel, pixel + 1, false};
                    joinWaitPixel(first, last, waitLane.phaseCount(position, after), endTime(after - 1),
                                  index <= selectedWait && selectedWait <= last);
                    position = after;
                    continue;
                }
            }
            ++position;
            visitWaitPhases(index, plot, [&](WaitPhase phase) {
                if (pending && pending->left != phase.left)
                    flushWaitPixel();
                if (pending) {
                    joinWaitPixel(phase, index, 1, phase.end, waitPhaseSelected(phase));
                    if (phase.right == phase.left + 1)
                        return;
                    flushWaitPixel();
                    ++phase.left;
                    drawWait(phase);
                } else if (phase.right == phase.left + 1) {
                    joinWaitPixel(phase, index, 1, phase.end, waitPhaseSelected(phase));
                } else {
                    drawWait(phase);
                }
            });
        }
        flushWaitPixel();
    }

    template<class Visit>
    void visitWaitPhases(size_t index, const QRect &plot, Visit visit) const
    {
        const auto *histo = graph->model()->histo();
        auto **rows = window->traceDataStore()->rows();
        const auto &wait = waits.spans[index];
        const auto column = [&](int64_t time) {
            return plot.left() + int(std::clamp<int64_t>((time - histo->min) / histo->bin_size, 0, plot.width()));
        };
        const auto visitVisible = [&](int64_t start, int64_t end, ssize_t row, bool woken) {
            if (start >= histo->max || end < histo->min || (end == histo->min && start < end))
                return;
            const int left = column(start);
            if (left <= plot.right())
                visit(WaitPhase{index, row, start, end, left, std::max(left + 1, column(end)), woken});
        };
        const auto end = rows[wait.in]->ts;
        const auto wake = wait.wake >= 0 ? rows[wait.wake]->ts : end;
        visitVisible(rows[wait.out]->ts, wake, wait.reason >= 0 ? wait.reason : wait.out, false);
        if (wait.wake >= 0)
            visitVisible(wake, end, wait.wake, true);
    }

    bool waitPhaseSelected(const WaitPhase &phase) const
    {
        const auto &wait = waits.spans[phase.index];
        return selected == phase.row || selected == (phase.woken ? wait.in : wait.out) ||
            (wait.wake < 0 && selected == wait.in);
    }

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
        if (sliceMenu)
            sliceMenu->hide();
    }

    void invalidateHits()
    {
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
#endif
            viewportRefreshQueued = false;
            if (!enabled || !indexed || loading)
                return;
            const auto visible = visibleTrackBand(graph->taskExtensionRect(), levels() + 1);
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
        return woken ? QStringLiteral("Woken · waiting to run") : waitTitle(wait);
    }

    bool canZoomGroup(const Hit &shape) const
    {
        return shape.start < shape.end && graph->model()->histo()->bin_size > 1;
    }

#ifdef KS_HAS_TRACE_DETAILS
    void markSliceInterval(ssize_t first, ssize_t last)
    {
        const auto *data = window->traceDataStore();
        if (first < 0 || first >= data->size() || last < 0 || last >= data->size())
            return;
        const QScopedValueRollback<bool> preserveInspection(markingSliceInterval, true);
        auto *markers = window->traceMarkers();
        auto *histo = graph->model()->histo();
        markers->markerA().set(*data, histo, first, data->rows()[first]->stream_id);
        markers->markerB().set(*data, histo, last, data->rows()[last]->stream_id);
        markers->updateMarkers(*data, graph);
        graph->update();
    }

    void showSliceMenu(const Hit &shape, const QPoint &anchor)
    {
        const auto *call = std::get_if<CallHit>(&shape.detail);
        const auto *waitHit = std::get_if<WaitHit>(&shape.detail);
        const auto waitIndex = waitHit ? std::optional<size_t>(waitHit->index) : std::nullopt;
        const auto *wait = waitIndex ? &waits.spans[*waitIndex] : nullptr;
        const auto range = std::make_pair(shape.start, shape.end);
        const auto row = shape.row;
        const auto title = call ? symbolFor(*call->slice).name : waitPhaseTitle(*wait, row == wait->wake);

        QToolTip::hideText();
        dismissTimelineMenus();
        if (!sliceMenu) {
            sliceMenu = new QMenu(graph);
            sliceMenu->setObjectName(QStringLiteral("funcgraph-timeline-slice-menu"));
            sliceMenu->setToolTipsVisible(true);
        }
        sliceMenu->clear();
        auto heading = sliceMenu->fontMetrics().elidedText(title, Qt::ElideRight, 320);
        sliceMenu->addSection(heading.replace(QLatin1Char('&'), QStringLiteral("&&")))->setToolTip(title);
        const auto addAction = [this, revision = interactionRevision]
                               (QMenu *menu, const QString &text, auto action) {
            menu->addAction(text, this, [this, revision, action] {
                if (enabled && indexed && !loading && revision == interactionRevision)
                    action();
            });
        };
        addAction(sliceMenu, QStringLiteral("Show Selection Details"), [this, row, range, waitIndex] {
            if (waitIndex)
                revealCall(row, -1, range, &waits.spans[*waitIndex]);
            else
                revealCall(row, row, range);
            window->showTraceDetailsTab(details);
        });
        addAction(sliceMenu, QStringLiteral("Fit this interval"), [this, range] {
            if (fitInterval(range))
                graph->setFocus(Qt::OtherFocusReason);
        });
        const auto first = call ? call->slice->entry : waitHit->woken ? wait->wake : wait->out;
        const auto last = call ? call->slice->end : waitHit->woken || wait->wake < 0 ? wait->in : wait->wake;
        addAction(sliceMenu, QStringLiteral("Set A/B to this interval"), [this, first, last] {
            markSliceInterval(first, last);
        });
        auto *events = sliceMenu->addMenu(QStringLiteral("Original events"));
        const auto addEvent = [&](const QString &label, ssize_t eventRow) {
            if (eventRow < 0)
                return;
            addAction(events, label, [this, eventRow] { visitOriginalEvent(eventRow); });
        };
        if (call) {
            addEvent(QStringLiteral("Entry event"), call->slice->entry);
            addEvent(QStringLiteral("Return event"), call->slice->end);
            addAction(sliceMenu, QStringLiteral("Find this function"), [this, title] { findFunction(title); });
            addAction(sliceMenu, QStringLiteral("Copy function name"), [title] { QApplication::clipboard()->setText(title); });
        } else {
            addEvent(QStringLiteral("Switch-out event"), wait->out);
            addEvent(QStringLiteral("Blocked reason event"), wait->reason);
            addEvent(QStringLiteral("Wake event"), wait->wake);
            addEvent(QStringLiteral("Switch-in event"), wait->in);
        }
        sliceMenu->popup(anchor);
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

    void showWaitGroup(WaitGroupHit group, int column, QPoint anchor, quint64 revision)
    {
        prepareGroupMenu();
        groupMenu->addSection(QStringLiteral("Wait phases in this pixel"));
        const auto plot = graph->taskExtensionRect();
        const int cpuFilter = cpu->currentData().toInt();
        auto **rows = window->traceDataStore()->rows();
        for (size_t index = group.first; index <= group.last; ++index) {
            const auto &wait = waits.spans[index];
            if (cpuFilter >= 0 && rows[wait.out]->cpu != cpuFilter)
                continue;
            visitWaitPhases(index, plot, [&](const WaitPhase &phase) {
                if (phase.left != column)
                    return;
                auto title = waitPhaseTitle(wait, phase.woken);
                title.replace(QLatin1Char('&'), QStringLiteral("&&"));
                auto *action = groupMenu->addAction(QStringLiteral("%1 · %2 ns").arg(title).arg(phase.end - phase.start));
                connect(action, &QAction::triggered, this, [this, phase, revision] {
                    if (enabled && indexed && !loading && revision == interactionRevision) {
                        groupMenu->hide();
                        revealCall(phase.row, -1, {phase.start, phase.end}, &waits.spans[phase.index]);
                    }
                });
            });
        }
        groupMenu->popup(anchor);
    }

    void showGroup(const Lane &lane, GroupHit group, QPoint anchor, quint64 revision, size_t page = 0)
    {
        constexpr size_t pageSize = 12;
        prepareGroupMenu();
        const size_t end = std::min(page + pageSize, group.count);
        groupMenu->addSection(QStringLiteral("Calls in this pixel · %1–%2 of %3")
            .arg(qulonglong(page + 1)).arg(qulonglong(end)).arg(qulonglong(group.count)));
        const int cpuFilter = cpu->currentData().toInt();
        const auto subset = lane.byCpu.constFind(cpuFilter);
        if (cpuFilter >= 0 && subset == lane.byCpu.cend())
            return;
        auto **rows = window->traceDataStore()->rows();
        const QFontMetrics metrics(groupMenu->font());
        for (size_t index = page; index < end; ++index) {
            const auto &slice = lane.slices[cpuFilter < 0 ? group.first + index : (*subset)[group.first + index]];
            const auto *entry = rows[slice.entry];
            const auto range = std::make_pair(slice.startTime, slice.endTime);
            const auto &rawName = symbolFor(slice).name;
            auto name = metrics.elidedText(rawName, Qt::ElideRight, 300);
            name.replace(QLatin1Char('&'), QStringLiteral("&&"));
            auto *action = groupMenu->addAction(QStringLiteral("%1. %2 · %3 ns · CPU %4")
                .arg(qulonglong(index + 1)).arg(name, QString::number(range.second - range.first)).arg(entry->cpu));
            action->setToolTip(QStringLiteral("%1\nEntry timestamp: %2 ns").arg(rawName, QString::number(range.first)));
            connect(action, &QAction::triggered, this, [this, row = slice.entry, range, revision] {
                if (enabled && indexed && !loading && revision == interactionRevision) {
                    groupMenu->hide();
                    revealCall(row, row, range);
#ifdef KS_HAS_TRACE_DETAILS
                    window->showTraceDetailsTab(details);
#endif
                }
            });
        }
        if (group.count > pageSize) {
            groupMenu->addSeparator();
            const auto addPage = [&](const QString &label, size_t offset) {
                auto *action = groupMenu->addAction(label);
                connect(action, &QAction::triggered, this, [this, lane = &lane, group, anchor, revision, offset] {
                    QTimer::singleShot(0, this, [this, lane, group, anchor, revision, offset] {
                        if (enabled && indexed && !loading && revision == interactionRevision)
                            showGroup(*lane, group, anchor, revision, offset);
                    });
                });
            };
            if (page > 0)
                addPage(QStringLiteral("Previous calls"), page - pageSize);
            if (end < group.count)
                addPage(QStringLiteral("More calls"), end);
        }
        groupMenu->popup(anchor);
    }

    QString tooltip(const Hit &shape) const
    {
        if (const auto *group = std::get_if<WaitGroupHit>(&shape.detail)) {
            const auto message = canZoomGroup(shape) ? QStringLiteral("%1 wait phases · click to zoom in") :
                                                       QStringLiteral("%1 wait phases · click to choose a phase");
            return message.arg(qulonglong(group->count));
        }
        if (const auto *group = std::get_if<GroupHit>(&shape.detail)) {
            const auto message = canZoomGroup(shape) ? QStringLiteral("%1 calls · click to zoom in") :
                                                       QStringLiteral("%1 calls · click to choose a call");
            return message.arg(qulonglong(group->count));
        }
        auto **rows = window->traceDataStore()->rows();
        if (const auto *call = std::get_if<CallHit>(&shape.detail)) {
            auto text = QStringLiteral("%1\nDepth %2 · CPU %3 · %4 µs elapsed · %5")
                .arg(symbolFor(*call->slice).name).arg(call->depth).arg(rows[shape.row]->cpu)
                .arg(double(shape.end - shape.start) / 1000, 0, 'f', 3).arg(contextName(call->slice->context));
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
        auto text = waitPhaseTitle(wait, woken) + QStringLiteral("\n%1 µs off-CPU")
            .arg(double(rows[wait.in]->ts - rows[wait.out]->ts) / 1000, 0, 'f', 3);
        if (!woken && wait.state == Blocked) {
            text += QStringLiteral("\nI/O wait: %1").arg(wait.ioWait < 0 ? QStringLiteral("unknown") :
                wait.ioWait ? QStringLiteral("yes") : QStringLiteral("no"));
            if (wait.wake < 0)
                text += QStringLiteral("\nNo wake-up event recorded");
        }
        if (wait.wake >= 0)
            text += QStringLiteral("\n%1 µs in this phase").arg(double(shape.end - shape.start) / 1000, 0, 'f', 3);
        return text;
    }

    const Hit *hit(const QPoint &point, QRect *hoverArea = nullptr) const
    {
        const auto plot = graph->taskExtensionRect();
        if (!plot.contains(point))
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
        if (range->selectedLabel && range->selectedLabel->rect.contains(localPoint))
            return resolve(range->hits[range->selectedLabel->index], range->selectedLabel->rect);
        if (!range->labels.empty()) {
            const auto firstLabel = range->labels.cbegin();
            const auto nextLabel = std::upper_bound(firstLabel, range->labels.cend(), point.x(),
                [](int pointX, const LabelHit &label) { return pointX < label.rect.left(); });
            if (nextLabel != firstLabel) {
                const auto &label = *std::prev(nextLabel);
                if (label.rect.contains(localPoint))
                    return resolve(range->hits[label.index], label.rect);
            }
        }
        return nullptr;
    }

    void hideHover()
    {
        hoverLine->hide();
        if (hoverReadout)
            hoverReadout->hide();
    }

    void updateHover(int graphX)
    {
        const auto *histo = graph->model()->histo();
        const int bin = graphX - graph->timePlotLeft();
        const auto top = graph->markerLineTop();
        if (loading || !window->traceDataStore()->size() || histo->bin_size <= 0 ||
            bin < 0 || bin >= histo->n_bins) {
            hideHover();
            return;
        }
        hoverLine->setGeometry(graphX, top, 1, std::max(0, graph->height() - top));
        if (hoverLine->isHidden()) {
            hoverLine->raise();
            hoverLine->show();
        }
        if (!hoverReadout || !hoverRuler->isVisible())
            return;
        const auto time = histo->min + int64_t(bin) * histo->bin_size;
        const auto label = traceTimestamp(time);
        if (hoverReadout->text() != label) {
            hoverReadout->setText(label);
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
        const int position = rulerX + gap + width <= right ? rulerX + gap : rulerX - width - gap;
        hoverReadout->move(qBound(0, position, right - width), 1);
        if (hoverReadout->isHidden()) {
            hoverReadout->raise();
            hoverReadout->show();
        }
    }

    void handleHover(QWidget *surface, QEvent *event)
    {
        if (event->type() == QEvent::MouseMove) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->buttons() != Qt::NoButton || (surface == graph && mouse->pos().y() < graph->markerLineTop())) {
                hideHover();
                return;
            }
            const int graphX = surface == graph ? mouse->pos().x() : graph->mapFromGlobal(surface->mapToGlobal(mouse->pos())).x();
            if (hoverLine->isHidden() || hoverLine->x() != graphX)
                updateHover(graphX);
        } else if (event->type() == QEvent::Leave || event->type() == QEvent::Hide || event->type() == QEvent::Resize ||
                   event->type() == QEvent::MouseButtonPress || event->type() == QEvent::ContextMenu) {
            hideHover();
        }
    }

    void revealCall(ssize_t row, ssize_t callRow, std::pair<int64_t, int64_t> range, const Wait *wait = nullptr,
                    [[maybe_unused]] bool fromStack = false)
    {
        auto **rows = window->traceDataStore()->rows();
        const auto *switchOut = wait ? callAtSwitchOut(wait->out) : nullptr;
        if (wait)
            callRow = switchOut ? switchOut->entry : -1;
        window->revealTraceRow(row);
        picked = range;
        if (wait || callRow >= 0)
            lastInspection = Inspection{row, wait ? wait->out : callRow, wait != nullptr, range};
#ifdef KS_HAS_TRACE_DETAILS
        if (!fromStack)
            clearWaitReturn();
        if (wait)
            details->inspectWait(*wait, row, task->currentText(), describeSwitchOut(switchOut));
        else if (callRow >= 0)
            details->inspect(calls, callRow, fromStack);
        else
            details->clear();
        updateInspectionFilterHint();
#endif
        if (callRow >= 0) {
            if (auto *panel = window->findChild<CallTreePanel *>(QString::fromLatin1(dockName)))
                static_cast<CallTree *>(panel)->focusRow(callRow);
        }
        if (!(rows[row]->visible & KS_TEXT_VIEW_FILTER_MASK))
            window->statusBar()->showMessage(QString::fromLatin1("The event list filter hides this row."), 5000);
    }

#ifdef KS_HAS_TRACE_DETAILS
    bool selectWaitPhase(bool woken)
    {
        if (!enabled || !indexed || loading || !lastInspection || !lastInspection->wait || window->graphPtr()->isBusy())
            return false;
        const auto *wait = waitAt(lastInspection->intervalRow);
        if (!wait || wait->wake < 0)
            return false;
        const auto current = lastInspection->eventRow;
        if (woken == (current == wait->wake || current == wait->in))
            return true;
        auto **rows = window->traceDataStore()->rows();
        const auto wakeTime = rows[wait->wake]->ts;
        const auto range = woken ? std::make_pair(wakeTime, rows[wait->in]->ts)
                                 : std::make_pair(rows[wait->out]->ts, wakeTime);
        const auto row = woken ? wait->wake : wait->reason >= 0 ? wait->reason : wait->out;
        if (!details->inspectAdjacentWaitPhase(*wait, row))
            return false;
        lastInspection = Inspection{row, wait->out, true, range};
        picked = range;
        selected = row;
        graph->update();
        return true;
    }

    SwitchOutCall describeSwitchOut(const Call *call) const
    {
        if (!call)
            return {};
        const auto *symbol = symbols.find(call->address);
        return {call->entry, symbol ? symbol->label : QStringLiteral("0x%1").arg(call->address, 0, 16)};
    }

    void clearWaitReturn()
    {
        if (waitReturn) {
            waitReturn.reset();
            details->setWaitReturnAvailable(false);
        }
    }

    void inspectWaitCall(ssize_t row)
    {
        if (!enabled || !indexed || loading || !lastInspection || !lastInspection->wait || window->graphPtr()->isBusy())
            return;
        auto origin = *lastInspection;
        const auto *call = callAtSwitchOut(origin.intervalRow);
        if (!call || call->entry != row)
            return;
        if (selected >= 0 && sameInspectedPhase(selected))
            origin.eventRow = selected;
        const auto view = currentViewPosition();
        if (revealFunction(*call, row, CallReveal::WaitContext)) {
            waitReturn = WaitReturn{origin, view};
            details->setWaitReturnAvailable(true);
        }
    }

    void returnToWait()
    {
        if (!enabled || !indexed || loading || !waitReturn || window->graphPtr()->isBusy())
            return;
        const auto origin = *waitReturn;
        if (const auto *wait = waitAt(origin.inspection.intervalRow)) {
            revealCall(origin.inspection.eventRow, -1, origin.inspection.range, wait);
            restoreViewPosition(origin.view);
        }
    }

    int callLane(const Call &call) const
    {
        const auto found = lanes.find(call.depth);
        return found == lanes.end() ? -1 : int(std::distance(lanes.begin(), found)) + 1;
    }

    struct InspectionTrack {
        int lane, cpu, depth;
    };

    std::optional<InspectionTrack> inspectionTrack() const
    {
        if (!enabled || !indexed || loading || !lastInspection)
            return {};
        const auto &inspection = *lastInspection;
        const auto *entry = window->traceDataStore()->rows()[inspection.intervalRow];
        if (inspection.wait)
            return InspectionTrack{0, entry->cpu, 0};
        const auto *call = callAt(calls, inspection.intervalRow);
        if (!call)
            return {};
        const auto lane = callLane(*call);
        if (lane < 0)
            return {};
        return InspectionTrack{lane, entry->cpu, call->depth};
    }

    std::optional<int> inspectionLaneTop() const
    {
#ifdef KS_HAS_TASK_EXTENSION_GEOMETRY
        if (picked && !window->graphPtr()->isBusy()) {
            const auto *histo = graph->model()->histo();
            if (picked->first <= histo->max && picked->second >= histo->min) {
                if (const auto track = inspectionTrack(); track && laneMatchesFilters(track->lane, track->cpu)) {
                    if (const int top = graph->taskExtensionTop(); top >= 0)
                        return top + track->lane * laneHeight;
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

    void updateInspectionFilterHint()
    {
        QStringList hidden;
        if (const auto track = inspectionTrack()) {
            if (cpuHides(*track))
                hidden << QStringLiteral("CPU %1").arg(track->cpu);
            if (track->lane > levels())
                hidden << QStringLiteral("depth %1").arg(track->depth);
        }
        details->setFilterHint(hidden.isEmpty() ? QString() :
            QStringLiteral("Timeline filters exclude: %1").arg(hidden.join(QStringLiteral(" · "))));
    }

    void showFilteredInspection()
    {
        const auto track = inspectionTrack();
        if (!track || window->graphPtr()->isBusy())
            return;
        if (cpuHides(*track)) {
            const int index = cpu->findData(track->cpu);
            if (index < 0)
                return;
            cpu->setCurrentIndex(index);
        }
        if (track->lane > levels()) {
            int best = depth->findData(allLevels);
            for (int index = 0; index < depth->count(); ++index) {
                const int count = depth->itemData(index).toInt();
                if (count >= track->lane) {
                    best = index;
                    break;
                }
            }
            depth->setCurrentIndex(best);
        }
        focusInspection(InspectionFocus::Locate);
    }

    enum class InspectionFocus { TimelineFit, DetailsFit, Locate };

    bool focusInspection(InspectionFocus mode)
    {
        const auto track = inspectionTrack();
        if (!track || (mode == InspectionFocus::TimelineFit && !picked) || window->graphPtr()->isBusy())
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
        } else if (!graph->zoomToTimeRange(inspection.range.first, inspection.range.second)) {
            return false;
        }
        window->graphPtr()->scrollToTaskExtensionLane(track->lane * laneHeight + laneHeight / 2);
        rememberViewJump(origin);
        graph->update();
        return true;
    }

    bool revealStackFrame(ssize_t row)
    {
        if (!enabled || !indexed || loading || window->graphPtr()->isBusy())
            return false;
        const auto *call = callAt(calls, row);
        return call && revealFunction(*call, row, CallReveal::Stack);
    }

    enum class CallReveal { Stack, Locate, Inspect, WaitContext };

    bool revealFunction(const Call &call, ssize_t row, CallReveal mode)
    {
        if (call.exit < 0)
            return false;
        auto **rows = window->traceDataStore()->rows();
        const auto start = rows[call.entry]->ts, end = rows[call.exit]->ts;
        const auto lane = callLane(call);
        if (end < start || lane < 0)
            return false;
        const auto origin = currentViewPosition();
        const auto visible = laneMatchesFilters(lane, rows[call.entry]->cpu);
        const bool focusSlice = mode != CallReveal::Stack;
        if (focusSlice && visible)
            fitIfNeeded({start, end});
        revealCall(row, call.entry, std::make_pair(start, end), nullptr, mode == CallReveal::Stack);
        if (mode == CallReveal::Inspect)
            window->showTraceDetailsTab(details);
        if (visible)
            window->graphPtr()->scrollToTaskExtensionLane(lane * laneHeight + laneHeight / 2);
        else
            window->statusBar()->showMessage(QString::fromLatin1("The timeline CPU or depth filter hides this call."), 5000);
        if (focusSlice && visible && mode != CallReveal::WaitContext)
            rememberViewJump(origin);
        return true;
    }
#endif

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
    struct InspectionTypes { int entry, retaddr, exit; SchedulingEvents sched; };
    struct InspectionChoices { InspectionKind kind; int previous = 0, next = 0; };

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
            types = inspectionTypes.insert(entry->stream_id, {events.entry, events.retaddrEntry, events.exit,
                                                               schedulingEvents(events.tep)});
        }
        const int id = entry->event_id;
        if (entry->pid > 0 && (id == types->entry || id == types->retaddr || id == types->exit))
            return InspectionKind::Call;
        if (types->sched.canAffectWait(id))
            return id == types->sched.sw ? InspectionKind::Switch : InspectionKind::Wait;
        return InspectionKind::None;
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

    void addEventInspectionAction(QMenu *parent, const QString &label, const char *name, EventInspection inspection)
    {
        auto *action = parent->addAction(label, this, [this, inspection, revision = eventRevision] {
            if (revision == eventRevision)
                requestEventInspection(inspection);
        });
        action->setObjectName(QString::fromLatin1(name));
    }

    void addSwitchInspectionActions(QMenu *menu, ssize_t row, const InspectionChoices &choices)
    {
        if (choices.previous)
            addEventInspectionAction(menu, QStringLiteral("Switch-out · PID %1").arg(choices.previous),
                                     "funcgraph-inspect-switch-out", {row, choices.previous, true, true});
        if (choices.next)
            addEventInspectionAction(menu, QStringLiteral("Switch-in · PID %1").arg(choices.next),
                                     "funcgraph-inspect-switch-in", {row, choices.next, true, true});
    }

    void prepareEventInspection(QMenu *menu, size_t row)
    {
        const auto choices = eventInspectionChoices(ssize_t(row));
        if (!choices.previous && !choices.next)
            return;
        menu->addSeparator();
        if (choices.kind == InspectionKind::Call) {
            addEventInspectionAction(menu, QStringLiteral("Inspect call in FuncGraph"), "funcgraph-inspect-event",
                                     {ssize_t(row), choices.next, false, true});
        } else if (choices.kind == InspectionKind::Wait) {
            addEventInspectionAction(menu, QStringLiteral("Inspect wait in FuncGraph"), "funcgraph-inspect-wait",
                                     {ssize_t(row), choices.next, true, true});
        } else {
            auto *tasks = menu->addMenu(QStringLiteral("Inspect wait in FuncGraph"));
            addSwitchInspectionActions(tasks, ssize_t(row), choices);
        }
    }

#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
    void updateEventInspector()
    {
        if (!inspectButton)
            return;
        if (inspectMenu)
            inspectMenu->close();
        const auto kind = inspectionKind(inspectableEntry(window->viewPtr()->selectedRow()));
        inspectButton->setEnabled(kind != InspectionKind::None);
        inspectKey->setEnabled(inspectButton->isEnabled());
        QString hint;
        switch (kind) {
        case InspectionKind::Call: hint = QStringLiteral("Inspect the recorded call in FuncGraph"); break;
        case InspectionKind::Wait: hint = QStringLiteral("Inspect the recorded wait in FuncGraph"); break;
        case InspectionKind::Switch: hint = QStringLiteral("Choose the switch-out or switch-in task to inspect"); break;
        case InspectionKind::None: hint = QStringLiteral("Select a function or scheduling event to inspect in FuncGraph"); break;
        }
        inspectButton->setToolTip(kind == InspectionKind::None ? hint : hint + QStringLiteral(" (Enter in Events)"));
    }

    void inspectSelectedEvent()
    {
        if (window->graphPtr()->isBusy())
            return;
        const auto row = window->viewPtr()->selectedRow();
        const auto choices = eventInspectionChoices(row);
        if (!choices.previous && !choices.next) {
            window->statusBar()->showMessage(QStringLiteral("No task to inspect in the selected event"), 4000);
            return;
        }
        if (choices.kind != InspectionKind::Switch) {
            requestEventInspection({row, choices.next, choices.kind == InspectionKind::Wait, true});
            return;
        }
        if (inspectMenu)
            inspectMenu->close();
        auto *menu = new QMenu(inspectButton);
        menu->setObjectName(QStringLiteral("funcgraph-inspect-switch-tasks"));
        inspectMenu = menu;
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        addSwitchInspectionActions(menu, row, choices);
        menu->popup(inspectButton->mapToGlobal(QPoint(0, inspectButton->height())));
    }
#endif
#endif

    void requestEventInspection(const EventInspection &event)
    {
        const auto *data = window->traceDataStore();
        if (loading || window->graphPtr()->isBusy() || event.row < 0 || event.row >= data->size())
            return;
        const auto *entry = data->rows()[event.row];
        if (!isCurrent(entry->stream_id, event.taskPid)) {
            open(entry->stream_id, event.taskPid, event);
            return;
        }
        pendingEvent = event;
        finishEventInspection();
    }

    const Call *callForEvent(ssize_t row, const kshark_entry *entry) const
    {
        const auto events = calls.streams.value(entry->stream_id);
        if (entry->event_id == events.entry || entry->event_id == events.retaddrEntry)
            return callAt(calls, row);
        if (!events.stream || !events.tep || entry->event_id != events.exit)
            return nullptr;
        unsigned long long recordedDepth;
        {
            InputLock lock(events.stream->input_mutex);
            auto *input = kshark_get_tep_input(events.stream);
            const TraceRecord record(input ? tracecmd_read_at(input, entry->offset, nullptr) : nullptr, &tracecmd_free_record);
            auto *event = tep_find_event(events.tep, entry->event_id);
            if (!record || !event || tep_data_type(events.tep, record.get()) != entry->event_id ||
                !field(event, record.get(), "depth", recordedDepth) || recordedDepth > std::numeric_limits<int>::max())
                return nullptr;
        }
        const auto lane = lanes.find(int(recordedDepth));
        if (lane == lanes.end())
            return nullptr;
        const auto &slices = lane->second.slices;
        const auto slice = std::lower_bound(slices.cbegin(), slices.cend(), row,
            [](const Slice &candidate, ssize_t target) { return candidate.end < target; });
        return slice != slices.cend() && slice->end == row ? callAt(calls, slice->entry) : nullptr;
    }

    void finishEventInspection()
    {
        if (!indexed || !pendingEvent)
            return;
        const auto event = *std::exchange(pendingEvent, std::nullopt);
        const auto row = event.row;
        const auto *data = window->traceDataStore();
        if (row >= data->size())
            return;
        auto **rows = data->rows();
        const auto *entry = rows[row];
        const bool current = entry->stream_id == stream && event.taskPid == pid;
        const auto offerReturn = [this, row, fromEvents = event.fromEvents && window->viewPtr()->isVisible()] {
#ifdef KS_HAS_RETURN_TO_EVENT
            if (fromEvents) {
                window->offerReturnToEvent(row, details);
                details->focusInspection();
            }
#endif
        };
        if (event.wait) {
            if (current) {
                const auto wait = std::lower_bound(waits.spans.cbegin(), waits.spans.cend(), row,
                    [](const Wait &span, ssize_t target) { return span.in < target; });
                if (wait != waits.spans.cend() && (row == wait->out || row == wait->in || row == wait->wake || row == wait->reason)) {
                    const bool afterWake = wait->wake >= 0 && (row == wait->wake || row == wait->in);
                    const auto first = afterWake ? wait->wake : wait->out;
                    const auto last = afterWake || wait->wake < 0 ? wait->in : wait->wake;
                    const auto range = std::make_pair(rows[first]->ts, rows[last]->ts);
                    revealWaitPhase(*wait, row, range);
                    offerReturn();
                    return;
                }
            }
            window->statusBar()->showMessage(QStringLiteral("This event has no complete recorded wait for PID %1.").arg(event.taskPid), 5000);
            return;
        }
        const auto *call = current ? callForEvent(row, entry) : nullptr;
        if (call && revealFunction(*call, row, CallReveal::Inspect)) {
            offerReturn();
        } else {
            window->statusBar()->showMessage(QString::fromLatin1("This event has no complete recorded call."), 5000);
        }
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
        if (range.first < histo->min || range.second > histo->max ||
            (histo->bin_size > 1 && range.second - range.first < 4 * histo->bin_size))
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
        if (watched == searchBar) {
            if (event->type() == QEvent::Resize || event->type() == QEvent::Show || event->type() == QEvent::FontChange)
                adaptSearchToolbar();
            return false;
        }
        if (watched == controls) {
            if (event->type() == QEvent::Resize || event->type() == QEvent::Show || event->type() == QEvent::FontChange)
                adaptToolbar();
            return false;
        }
        if (watched == timelineViewport) {
            if (event->type() == QEvent::Resize) {
#ifdef KS_HAS_TRACE_DETAILS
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
        handleHover(graph, event);
        if (!enabled || !indexed || loading)
            return false;
#ifdef KS_HAS_TRACE_DETAILS
        if (event->type() == QEvent::ContextMenu) {
            auto *context = static_cast<QContextMenuEvent *>(event);
            if (context->reason() == QContextMenuEvent::Mouse) {
                if (const auto *shape = hit(context->pos()); shape && shape->row >= 0) {
                    showSliceMenu(*shape, context->globalPos());
                    context->accept();
                    return true;
                }
            }
        }
#endif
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
            QRect hoverArea;
            if (const auto *shape = hit(help->pos(), &hoverArea)) {
                QToolTip::showText(help->globalPos(), tooltip(*shape), graph, hoverArea);
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonPress) {
            press = static_cast<QMouseEvent *>(event)->pos();
            pressRevision = interactionRevision;
        } else if (event->type() == QEvent::MouseButtonDblClick) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton || !graph->taskExtensionRect().contains(mouse->pos()))
                return false;
            press = QPoint(-1000, -1000);
            if (const auto *shape = hit(mouse->pos()); shape && shape->row >= 0)
                fitInterval({shape->start, shape->end});
            return true;
        } else if (event->type() == QEvent::MouseButtonRelease) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton || pressRevision != interactionRevision ||
                (press - mouse->pos()).manhattanLength() >= 4)
                return false;
            const auto *shape = hit(mouse->pos());
            if (!shape || hit(press) != shape)
                return false;
            const auto row = shape->row;
            const auto revision = interactionRevision;
            const auto *group = std::get_if<GroupHit>(&shape->detail);
            const auto *waitGroup = std::get_if<WaitGroupHit>(&shape->detail);
            if (group || waitGroup) {
                const auto plot = graph->taskExtensionRect();
                const int bin = mouse->pos().x() - plot.left();
                const auto anchor = graph->mapToGlobal(shape->rect.bottomLeft() + QPoint(0, plot.top() + 1));
                if (canZoomGroup(*shape)) {
                    QTimer::singleShot(0, this, [this, bin, revision] {
                        if (enabled && indexed && !loading && revision == interactionRevision)
                            graph->model()->zoomIn(0.6, bin);
                    });
                } else if (group) {
                    const auto *track = paintedHitLane((mouse->pos().y() - plot.top()) / laneHeight);
                    const auto *lane = track ? track->calls : nullptr;
                    QTimer::singleShot(0, this, [this, lane, group = *group, anchor, revision] {
                        if (lane && enabled && indexed && !loading && revision == interactionRevision)
                            showGroup(*lane, group, anchor, revision);
                    });
                } else {
                    const int column = shape->rect.left();
                    QTimer::singleShot(0, this, [this, group = *waitGroup, column, anchor, revision] {
                        if (enabled && indexed && !loading && revision == interactionRevision)
                            showWaitGroup(group, column, anchor, revision);
                    });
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
                    revealCall(row, row, range);
                } else if (*waitIndex < waits.spans.size()) {
                    const auto &wait = waits.spans[*waitIndex];
                    if (row == wait.reason || row == wait.out || row == wait.wake)
                        revealCall(row, -1, range, &wait);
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
    QWidget *hoverRuler = nullptr;
    QLabel *hoverReadout = nullptr;
    QFrame *indexBanner = nullptr;
    QLabel *indexNotice = nullptr;
    QPushButton *cancelIndexing = nullptr;
    QTimer indexNoticeDelay;
    QPointer<QMenu> groupMenu, sliceMenu;
    QToolBar *controls;
    QAction *taskLabelAction;
    QWidget *displayCombos;
    QToolButton *displayMenuButton;
    bool compactToolbar = false;
    QToolBar *searchBar = nullptr;
    QGridLayout *searchLayout;
    QWidget *searchFilters, *searchNavigation;
    QToolButton *searchResultsButton, *searchClose;
    bool compactSearchToolbar = true;
    QLineEdit *query;
    QComboBox *searchKind, *searchDuration = nullptr, *searchScope = nullptr;
    ToolbarStatus *searchStatus;
    QAction *findAction, *previousMatch, *nextMatch, *resultsAction, *rescheduleMarkers, *refreshSearchView;
    QAction *returnView, *reportAction;
    QToolButton *returnViewButton, *reportButton;
    QFrame *resultsPopup = nullptr;
    QWidget *resultsOrderBar, *resultsFooter;
    QComboBox *resultsOrder = nullptr;
    QLabel *rankStatus;
    ToolbarStatus *resultsSummary;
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
    std::shared_ptr<DurationOrder> rankingInput;
    std::shared_ptr<const DurationOrder> rankedOrder;
    QString searchText, storedCallQuery, storedWaitQuery;
    bool searchExact = false;
    std::optional<uint32_t> searchSymbolHash;
    size_t searchPosition = 0, searchBegin = 0, searchEnd = 0, searchDomainSize = 0;
    ssize_t searchFirstRow = 0;
    std::optional<SearchWindow> viewSearchWindow, searchWindow;
    std::optional<SearchRefinement> searchRefinement;
    std::optional<ViewPosition> viewOrigin;
    int pendingStep = 0;
    SearchMode searchMode = SearchCalls, preferredSearchMode = SearchCalls;
    int64_t minimumDuration = 0;
    QHash<unsigned long long, bool> matchingSymbols;
    std::vector<size_t> matches;
    std::optional<size_t> matchPosition;
    TaskPicker *task;
    QComboBox *cpu, *depth, *color;
    ToolbarStatus *status;
#ifdef KS_HAS_TIMELINE_TOOLBAR_EXTENSION
    QAction *toolbarToggle;
#endif
#ifdef KS_HAS_TRACE_DETAILS
    FunctionDetails *details;
#endif
    bool enabled = false, loading = false, indexed = false;
    bool markingSliceInterval = false;
#ifdef KS_HAS_TRACE_DETAILS
    std::optional<EventInspection> pendingEvent;
#endif
#ifdef KS_HAS_EVENT_MENU_EXTENSION
    quint64 eventRevision = 0;
#ifdef KS_HAS_TRACE_DETAILS
    QHash<int, InspectionTypes> inspectionTypes;
#ifdef KS_HAS_EVENT_TOOLBAR_EXTENSION
    QPointer<QToolButton> inspectButton;
    QAction *inspectKey;
    QPointer<QMenu> inspectMenu;
#endif
#endif
#endif
    Phase phase = Phase::Idle;
    QTimer indexTimer;
    QPair<int, int> preferredTask{-1, -1};
    QMap<QPair<int, int>, TaskEntry> taskCatalog;
    std::vector<TaskChoice> pendingTasks;
    std::map<int, CatalogStream> catalogStreams;
    std::vector<CandidateRows> taskRows;
    std::vector<RowRange> indexRanges;
    size_t extraRangeCount = 0, indexRange = 0;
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
    QHash<QPair<int, int>, TaskView> taskViews;
#ifdef KS_HAS_SESSION_EXTENSIONS
    std::optional<QPair<int, int>> sessionTask;
    std::optional<SessionInspection> sessionInspection;
#ifdef KS_HAS_TRACE_APPEND_NOTIFICATION
    std::optional<AppendView> appendView;
#endif
#endif
    int stream = -1, pid = -1;
    ssize_t selected = -1;
    QPoint press;
    std::optional<std::pair<int64_t, int64_t>> picked;
    std::optional<Inspection> lastInspection;
#ifdef KS_HAS_TRACE_DETAILS
    std::optional<WaitReturn> waitReturn;
#endif
    Scan calls;
    WaitIndex waits;
    std::map<int, Lane> lanes;
    std::vector<HitLane> hitLanes;
    quint64 interactionRevision = 0, pressRevision = 0;
};

const Scan *indexedTaskCalls(KsMainWindow *window, int stream, int pid)
{
    const auto *timeline = window->findChild<QObject *>(QString::fromLatin1(timelineName));
    return timeline ? static_cast<const Timeline *>(timeline)->callsFor(stream, pid) : nullptr;
}

#ifdef KS_HAS_TRACE_DETAILS
void inspectTimelineCall(KsMainWindow *window, ssize_t row)
{
    if (auto *timeline = window->findChild<QObject *>(QString::fromLatin1(timelineName)))
        static_cast<Timeline *>(timeline)->inspectCall(row);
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
        window->addTraceDetailsTab(panel, QString::fromLatin1("Call Tree"));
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
            static_cast<Timeline *>(timeline)->toggle();
    });
}
#endif
