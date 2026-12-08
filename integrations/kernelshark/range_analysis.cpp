#include "range_analysis.hpp"
#include "symbol_label.hpp"
#include "trace_time.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <set>
#include <utility>

#include <QAbstractItemDelegate>
#include <QAction>
#include <QApplication>
#include <QCache>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStyleOption>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

namespace fg {
namespace {

constexpr int shownLimit = 300;
constexpr int nearbyGroupLimit = 4 * shownLimit;
constexpr int nearbyInstanceLimit = 4 * shownLimit;
constexpr size_t groupWindowLimit = 3;
constexpr qsizetype overviewGroupLimit = 4096;
constexpr size_t recentQueryLimit = 4;
constexpr qsizetype recentQueryGroupLimit = 4096;
constexpr int durationRole = Qt::UserRole, rowRole = Qt::UserRole + 1, startRole = Qt::UserRole + 2, endRole = Qt::UserRole + 3;
constexpr int baselineRole = Qt::UserRole + 4, rawNameRole = Qt::UserRole + 5;
constexpr int baselineResultColumn = 1, currentResultColumn = 2;

using Metric = RangeAnalysis::Metric;
using Destination = RangeAnalysis::Destination;
constexpr int followTimelineCpu = RangeAnalysis::FollowTimelineCpu;
constexpr std::array overviewMetrics{Metric::Calls, Metric::Waits, Metric::CpuActivity, Metric::Events};

QString recordedName(const QTableWidgetItem *item)
{
    const auto name = item->data(rawNameRole);
    return name.isValid() ? name.toString() : item->text();
}

size_t overviewIndex(Metric mode)
{
    return std::find(overviewMetrics.cbegin(), overviewMetrics.cend(), mode) - overviewMetrics.cbegin();
}

QString metricName(Metric metric)
{
    switch (metric) {
    case Metric::Calls: return QStringLiteral("Function calls");
    case Metric::Waits: return QStringLiteral("Off-CPU waits");
    case Metric::CpuActivity: return QStringLiteral("CPU activity");
    case Metric::Events: return QStringLiteral("Trace events");
    case Metric::Overview: return QStringLiteral("Range overview");
    }
    return {};
}

QString durationText(quint64 ns)
{
    if (ns < 1000)
        return QStringLiteral("%1 ns").arg(ns);
    if (ns < 1000000)
        return QStringLiteral("%1 µs").arg(ns / 1000., 0, 'f', 3);
    if (ns < 1000000000)
        return QStringLiteral("%1 ms").arg(ns / 1000000., 0, 'f', 3);
    return QStringLiteral("%1 s").arg(ns / 1000000000., 0, 'f', 3);
}

QString timestampText(int64_t ns)
{
    return traceSeconds(ns);
}

class PageFooter : public QWidget {
public:
    PageFooter(QWidget *parent, const QString &suffix, const QString &statusName, QWidget *focusTarget)
        : QWidget(parent), focusTarget(focusTarget)
    {
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addStretch();
        previous = new QPushButton(QStringLiteral("Previous page"), this);
        previous->setObjectName(QStringLiteral("funcgraph-analysis-previous-") + suffix);
        status = new QLabel(this);
        status->setObjectName(statusName);
        status->setAlignment(Qt::AlignCenter);
        status->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
        next = new QPushButton(QStringLiteral("Next page"), this);
        next->setObjectName(QStringLiteral("funcgraph-analysis-next-") + suffix);
        layout->addWidget(previous);
        layout->addWidget(status);
        layout->addWidget(next);
        hide();
    }

    void showRange(quint64 offset, quint64 shown, quint64 total)
    {
        const bool needed = shown && total > shownLimit;
        const bool canPrevious = needed && offset > 0;
        const bool canNext = needed && offset + shown < total;
        if ((!canPrevious && previous->hasFocus()) || (!canNext && next->hasFocus()))
            focusTarget->setFocus(Qt::OtherFocusReason);
        previous->setEnabled(canPrevious);
        next->setEnabled(canNext);
        status->setText(needed ? QStringLiteral("%1–%2 of %3").arg(offset + 1).arg(offset + shown).arg(total) : QString());
        setVisible(needed);
    }

    QPushButton *previous, *next;

private:
    QLabel *status;
    QWidget *focusTarget;
};

class LocateButton : public QToolButton {
public:
    LocateButton(QWidget *parent, const QString &name, bool group, std::function<void(Destination)> open)
        : QToolButton(parent), group(group), open(std::move(open))
    {
        setObjectName(name);
        setToolButtonStyle(Qt::ToolButtonTextOnly);
        setFocusPolicy(Qt::StrongFocus);
        setPopupMode(QToolButton::MenuButtonPopup);
        auto *choices = new QMenu(this);
        inspect = choices->addAction(QStringLiteral("Inspect call"));
        inspect->setObjectName(QStringLiteral("funcgraph-analysis-inspect"));
        findFunction = choices->addAction(QStringLiteral("Find this function"));
        findFunction->setObjectName(QStringLiteral("funcgraph-analysis-find-function"));
        event = choices->addAction(QStringLiteral("Open in Events"));
        event->setObjectName(QStringLiteral("funcgraph-analysis-open-original-event"));
        timeline = choices->addAction(group ? QStringLiteral("Show first on timeline") : QStringLiteral("Show on timeline"));
        matchingEvents = choices->addAction(QStringLiteral("Browse matching events"));
        filteredEvents = choices->addAction(QStringLiteral("Filter Events to this type"));
        setMenu(choices);
        connect(this, &QToolButton::clicked, this, [this] {
            if (eventMode)
                setFocus(Qt::OtherFocusReason);
            this->open(primaryDestination());
        });
        destinations = {{{inspect, Destination::Inspection}, {findFunction, Destination::FindFunction},
                         {event, Destination::Events}, {timeline, Destination::Timeline},
                         {matchingEvents, Destination::MatchingEvents}, {filteredEvents, Destination::FilteredEvents}}};
        for (const auto &[action, destination] : destinations) {
            connect(action, &QAction::triggered, this, [this, destination] {
                setFocus(Qt::OtherFocusReason);
                this->open(destination);
            });
        }
        setMetric(Metric::Calls);
    }

    void addDestinations(QMenu &context, const std::function<bool()> &prepare)
    {
        const auto add = [&](const QString &label, Destination destination) {
            context.addAction(label, &context, [this, prepare, destination] {
                QTimer::singleShot(0, this, [this, prepare, destination] {
                    if (prepare())
                        open(destination);
                });
            });
        };
        add(text(), primaryDestination());
        for (const auto &[action, destination] : destinations)
            if (action->isVisible() && action->isEnabled())
                add(action->text(), destination);
    }

    void setMetric(Metric metric)
    {
        eventMode = metric == Metric::Events;
        inspect->setText(metric == Metric::Waits ? QStringLiteral("Inspect wait") : QStringLiteral("Inspect call"));
        inspect->setVisible(metric == Metric::Calls || metric == Metric::Waits);
        findFunction->setVisible(metric == Metric::Calls);
        event->setVisible(!eventMode);
        timeline->setVisible(eventMode);
        matchingEvents->setVisible(eventMode);
        filteredEvents->setVisible(eventMode);
        setText(eventMode ? (group ? QStringLiteral("First in Events") : QStringLiteral("Open in Events")) :
                (group ? QStringLiteral("Show longest") : QStringLiteral("Show on timeline")));
    }

    Destination primaryDestination() const { return eventMode ? Destination::Events : Destination::Timeline; }

private:
    const bool group;
    std::function<void(Destination)> open;
    bool eventMode = false;
    QAction *inspect, *findFunction, *event, *timeline, *matchingEvents, *filteredEvents;
    std::array<std::pair<QAction *, Destination>, 6> destinations;
};

class NumberItem : public QTableWidgetItem {
public:
    NumberItem(const QString &text, const QVariant &value) : QTableWidgetItem(text)
    {
        setData(durationRole, value);
        setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }

};

class AnalysisTable : public QTableWidget {
public:
    AnalysisTable(QWidget *parent, LocateButton *locate, QPushButton *browse = nullptr, bool compactRows = false)
        : QTableWidget(parent), locate(locate), browse(browse), compactRows(compactRows)
    {
        setSelectionBehavior(QAbstractItemView::SelectRows);
        setSelectionMode(QAbstractItemView::SingleSelection);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setAlternatingRowColors(true);
        verticalHeader()->hide();
        verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        updateRowHeight();
    }

protected:
    void changeEvent(QEvent *event) override
    {
        QTableWidget::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
            updateRowHeight();
        if (event->type() == QEvent::EnabledChange && !isEnabled()) {
            auto *popup = QApplication::activePopupWidget();
            if (popup && popup->parentWidget() == this)
                popup->close();
        }
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->matches(QKeySequence::Copy) && currentItem() && currentItem()->isSelected()) {
            copyRows(currentRow(), currentRow() + 1);
            event->accept();
            return;
        }
        QTableWidget::keyPressEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent *event) override
    {
        const bool keyboard = event->reason() == QContextMenuEvent::Keyboard;
        const auto index = keyboard ? currentIndex() : indexAt(viewport()->mapFromGlobal(event->globalPos()));
        if (!isEnabled() || !index.isValid() || !item(index.row(), index.column()))
            return;
        const int row = index.row();
        setCurrentCell(row, index.column(), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        setFocus(Qt::OtherFocusReason);
        auto *menu = new QMenu(this);
        menu->setObjectName(QStringLiteral("funcgraph-analysis-row-menu"));
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        const auto identity = item(row, 0)->data(rowRole);
        const auto prepare = [table = QPointer<AnalysisTable>(this), index, row, identity] {
            if (!table || !table->isVisible() || !table->isEnabled() || table->currentIndex() != index)
                return false;
            const auto *selected = table->item(row, 0);
            if (!selected || !selected->isSelected() || selected->data(rowRole) != identity)
                return false;
            table->setFocus(Qt::OtherFocusReason);
            return true;
        };
        if (browse && browse->isEnabled())
            menu->addAction(browse->text(), menu, [this, prepare] {
                QTimer::singleShot(0, this, [this, prepare] {
                    if (prepare())
                        browse->click();
                });
            });
        if (locate->isEnabled())
            locate->addDestinations(*menu, prepare);
        if (!menu->isEmpty())
            menu->addSeparator();
        menu->addAction(QStringLiteral("Copy row"), menu, [this, row] { copyRows(row, row + 1); });
        menu->addAction(QStringLiteral("Copy page"), menu, [this] { copyRows(0, rowCount()); });
        connect(model(), &QAbstractItemModel::dataChanged, menu, &QMenu::close);
        connect(model(), &QAbstractItemModel::rowsRemoved, menu, &QMenu::close);
        connect(model(), &QAbstractItemModel::modelReset, menu, &QMenu::close);
        event->accept();
        menu->popup(keyboard ? viewport()->mapToGlobal(visualRect(index).intersected(viewport()->rect()).center()) : event->globalPos());
    }

private:
    void updateRowHeight()
    {
        if (compactRows)
            verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 8);
    }

    static QString tsvField(QString text)
    {
        if (!text.contains(QLatin1Char('\t')) && !text.contains(QLatin1Char('\n')) &&
            !text.contains(QLatin1Char('\r')) && !text.contains(QLatin1Char('"')))
            return text;
        return QLatin1Char('"') + text.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"');
    }

    void copyRows(int first, int end) const
    {
        if (!isEnabled() || first < 0 || first >= end || end > rowCount())
            return;
        QStringList rows;
        rows.reserve(end - first + 1);
        for (int row = first - 1; row < end; ++row) {
            QStringList fields;
            for (int visual = 0; visual < columnCount(); ++visual) {
                const int column = horizontalHeader()->logicalIndex(visual);
                if (!isColumnHidden(column)) {
                    const auto *cell = row == first - 1 ? horizontalHeaderItem(column) : item(row, column);
                    fields.push_back(cell ? tsvField(recordedName(cell)) : QString());
                }
            }
            rows.push_back(fields.join(QLatin1Char('\t')));
        }
        QApplication::clipboard()->setText(rows.join(QLatin1Char('\n')));
    }

    LocateButton *const locate;
    QPushButton *const browse;
    const bool compactRows;
};

class AnalysisGroupTable : public AnalysisTable {
public:
    AnalysisGroupTable(QWidget *parent, LocateButton *locate, QPushButton *browse)
        : AnalysisTable(parent, locate, browse), numberMetrics(font(), this)
    {
        setColumnCount(4);
        auto *header = horizontalHeader();
        header->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int column = 1; column < columnCount(); ++column)
            header->setSectionResizeMode(column, QHeaderView::Interactive);
        connect(header, &QHeaderView::sectionResized, this, [this](int column, int, int width) {
            if (activeWidths && !fittingWidths && column > 0 && !isColumnHidden(column))
                (*activeWidths)[column - 1].manual = width;
        });
    }

    void setHeadings(const QStringList &headings, bool countsOnly)
    {
        activeWidths = nullptr;
        setColumnHidden(2, countsOnly);
        setColumnHidden(3, countsOnly);
        setHorizontalHeaderLabels(headings);
    }

    void beginPage(Metric metric, bool compare, bool normalized)
    {
        comparison = compare;
        activeWidths = &widths[overviewIndex(metric)][normalized ? 2 : compare ? 1 : 0];
        candidates = {};
        const QFontMetrics metrics(font(), this);
        if (metrics != numberMetrics) {
            numberMetrics = metrics;
            numberWidths.clear();
            for (auto &metricWidths : widths)
                for (auto &layout : metricWidths)
                    for (auto &width : layout) {
                        width.advance = -1;
                        width.contents = 0;
                    }
        }
    }

    void setNumber(int row, int column, QTableWidgetItem *item)
    {
        const auto text = item->text();
        if (!(*activeWidths)[column - 1].manual) {
            const auto cached = numberWidths.constFind(text);
            const int advance = cached != numberWidths.cend() ? cached.value() : numberMetrics.horizontalAdvance(text);
            if (cached == numberWidths.cend() && numberWidths.size() < 1024)
                numberWidths.insert(text, advance);
            auto &candidate = candidates[column - 1];
            if (advance > candidate.advance)
                candidate = {advance, row};
        }
        const auto detail = item->toolTip();
        if (detail.isEmpty())
            item->setToolTip(text);
        else if (!detail.startsWith(text))
            item->setToolTip(text + QLatin1Char('\n') + detail);
        setItem(row, column, item);
    }

    void finishPage()
    {
        const QScopedValueRollback<bool> fitting(fittingWidths, true);
        const auto option = viewOptions();
        for (int column = 1; column < columnCount(); ++column) {
            if (isColumnHidden(column))
                continue;
            auto &width = (*activeWidths)[column - 1];
            const auto &candidate = candidates[column - 1];
            if (!width.manual && candidate.advance > width.advance) {
                const auto index = model()->index(candidate.row, column);
                width.advance = candidate.advance;
                width.contents = std::max(width.contents, itemDelegate(index)->sizeHint(option, index).width() + int(showGrid()));
            }
            width.contents = std::max(width.contents, horizontalHeader()->sectionSizeHint(column));
            const int target = width.manual ? width.manual : width.contents;
            if (target != columnWidth(column))
                setColumnWidth(column, target);
        }
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        AnalysisTable::paintEvent(event);
        const auto *cell = currentItem();
        if (!comparison || !cell || !cell->isSelected() ||
                (cell->column() != baselineResultColumn && cell->column() != currentResultColumn))
            return;
        const auto rect = visualItemRect(cell).adjusted(1, 1, -2, -2);
        if (!rect.isValid())
            return;
        QPainter painter(viewport());
        painter.setPen(palette().color(QPalette::HighlightedText));
        painter.drawRect(rect);
    }

private:
    struct ColumnWidth { int advance = -1, contents = 0, manual = 0; };
    struct Candidate { int advance = -1, row = -1; };
    using Widths = std::array<ColumnWidth, 3>;
    std::array<std::array<Widths, 3>, overviewMetrics.size()> widths;
    Widths *activeWidths = nullptr;
    std::array<Candidate, 3> candidates;
    bool fittingWidths = false;
    bool comparison = false;
    QFontMetrics numberMetrics;
    QHash<QString, int> numberWidths;
};

class AnalysisInstanceTable final : public AnalysisTable {
public:
    AnalysisInstanceTable(QWidget *parent, LocateButton *locate) : AnalysisTable(parent, locate, nullptr, true)
    {
        setColumnCount(3);
        horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
        configureColumns(false);
    }

    void configureColumns(bool events)
    {
        eventColumns = events;
        setHorizontalHeaderLabels(events ? QStringList{QStringLiteral("Timestamp (s)"), QStringLiteral("CPU"), QStringLiteral("PID")} :
            QStringList{QStringLiteral("Original start (s)"), QStringLiteral("Original end (s)"), QStringLiteral("In-range duration")});
        horizontalHeader()->setSectionResizeMode(1, events ? QHeaderView::Fixed : QHeaderView::Stretch);
        fitValueColumns();
    }

protected:
    void changeEvent(QEvent *event) override
    {
        AnalysisTable::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
            fitValueColumns();
    }

private:
    void fitValueColumns()
    {
        const auto metrics = fontMetrics();
        int digitWidth = 0;
        for (const auto digit : QStringLiteral("0123456789"))
            digitWidth = std::max(digitWidth, metrics.horizontalAdvance(digit));
        const int padding = 2 * style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, this) + 8;
        auto *header = horizontalHeader();
        const auto fit = [&](int column, const QString &example) {
            int width = padding;
            for (const auto glyph : example)
                width += glyph.isDigit() ? digitWidth : metrics.horizontalAdvance(glyph);
            header->resizeSection(column, std::max(width, header->sectionSizeHint(column)));
        };
        if (eventColumns) {
            const auto id = QString::number(std::numeric_limits<int>::min());
            fit(1, id);
            fit(2, id);
        } else {
            fit(2, durationText(std::numeric_limits<quint64>::max()));
        }
    }

    bool eventColumns = false;
};

class AnalysisToolbar : public QWidget {
public:
    explicit AnalysisToolbar(QWidget *parent) : QWidget(parent), scopeControls(new QWidget(this)), scanControls(new QWidget(this)),
        filterControls(new QWidget(this)), resultActions(new QWidget(this)), queryControls(new QWidget(this)),
        resultControls(new QWidget(this)), queryRows(new QHBoxLayout(queryControls)),
        resultRows(new QHBoxLayout(resultControls)), controls(new QVBoxLayout(this))
    {
        controls->setContentsMargins(0, 0, 0, 0);
        controls->setSizeConstraint(QLayout::SetNoConstraint);
        queryRows->setContentsMargins(0, 0, 0, 0);
        queryRows->setSizeConstraint(QLayout::SetNoConstraint);
        resultRows->setContentsMargins(0, 0, 0, 0);
        resultRows->setSizeConstraint(QLayout::SetNoConstraint);
        queryRows->addWidget(scopeControls);
        queryRows->addWidget(scanControls, 1);
        resultRows->addWidget(filterControls, 1);
        resultRows->addWidget(resultActions);
        controls->addWidget(queryControls);
        controls->addWidget(resultControls, 1);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    QSize minimumSizeHint() const override
    {
        return {std::max({scopeControls->minimumSizeHint().width(), scanControls->minimumSizeHint().width(),
                          filterControls->minimumSizeHint().width(), resultActions->minimumSizeHint().width()}),
                controls->minimumSize().height()};
    }

    QWidget *const scopeControls, *const scanControls, *const filterControls, *const resultActions;

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        adapt(event->size().width());
        QWidget::resizeEvent(event);
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::LayoutRequest)
            adapt(width());
        return QWidget::event(event);
    }

private:
    void adapt(int width)
    {
        const auto queryWidth = scopeControls->sizeHint().width() +
            (scanControls->isHidden() ? 0 : scanControls->sizeHint().width() + queryRows->spacing());
        const auto resultsMinimum = filterControls->minimumSizeHint().width() + resultActions->minimumSizeHint().width() + resultRows->spacing();
        const auto resultsPreferred = filterControls->sizeHint().width() + resultActions->sizeHint().width() + resultRows->spacing();
        const auto reflow = [width](QBoxLayout *rows, int required) {
            const auto direction = width >= required ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
            if (rows->direction() == direction)
                return false;
            rows->setDirection(direction);
            return true;
        };
        bool changed = reflow(queryRows, queryWidth);
        changed |= reflow(resultRows, resultsMinimum);
        changed |= reflow(controls, queryWidth + resultsPreferred + controls->spacing() + 12);
        if (changed)
            updateGeometry();
    }

    QWidget *const queryControls, *const resultControls;
    QBoxLayout *const queryRows, *const resultRows, *const controls;
};

class AnalysisSummary : public QWidget {
public:
    explicit AnalysisSummary(QWidget *parent) : QWidget(parent), status(new QLabel(this)), content(new QWidget(this)),
        ranges(new QWidget(content)), actions(new QWidget(this)), contentRows(new QVBoxLayout(content)),
        rangeRow(new QHBoxLayout(ranges)), actionRow(new QHBoxLayout(actions)), summary(new QHBoxLayout(this))
    {
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        status->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        ranges->hide();
        contentRows->setContentsMargins(0, 0, 0, 0);
        contentRows->setSpacing(3);
        rangeRow->setContentsMargins(0, 0, 0, 0);
        contentRows->addWidget(ranges, 0, Qt::AlignLeft);
        contentRows->addWidget(status);
        actionRow->setContentsMargins(0, 0, 0, 0);
        summary->setContentsMargins(0, 0, 0, 0);
        summary->setSizeConstraint(QLayout::SetNoConstraint);
        summary->addWidget(content, 1);
        summary->addWidget(actions, 0, Qt::AlignRight | Qt::AlignTop);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void addAction(QWidget *action) { actionRow->addWidget(action); }
    void addRangeControl(QWidget *control) { rangeRow->addWidget(control); }
    void showRanges(bool show) { ranges->setVisible(show); }

    QSize minimumSizeHint() const override
    {
        return {std::max(contentMinimumWidth(), actions->minimumSizeHint().width()), 0};
    }

    QLabel *const status;

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        adapt(event->size().width());
        QWidget::resizeEvent(event);
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::LayoutRequest)
            adapt(width());
        return QWidget::event(event);
    }

private:
    int contentMinimumWidth() const
    {
        return std::max(status->minimumSizeHint().width(), ranges->isHidden() ? 0 : ranges->sizeHint().width());
    }

    void adapt(int width)
    {
        const bool hasActions = !actionRow->isEmpty();
        if (actions->isHidden() == hasActions)
            actions->setVisible(hasActions);
        const auto buttons = actions->sizeHint();
        const int spacing = summary->spacing();
        const int remaining = width - buttons.width() - spacing;
        const int rangeHeight = ranges->isHidden() ? 0 : ranges->sizeHint().height() + contentRows->spacing();
        const int fullHeight = status->heightForWidth(width);
        const bool stack = hasActions && (remaining < contentMinimumWidth() ||
            status->heightForWidth(remaining) > fullHeight + spacing + buttons.height());
        summary->setDirection(stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        const int height = !hasActions ? fullHeight + rangeHeight : stack ? fullHeight + rangeHeight + spacing + buttons.height() :
            std::max(status->heightForWidth(remaining) + rangeHeight, buttons.height());
        setFixedHeight(height);
    }

    QWidget *const content, *const ranges, *const actions;
    QVBoxLayout *const contentRows;
    QHBoxLayout *const rangeRow, *const actionRow, *const summary;
};

class DistributionPanel : public QWidget {
public:
    explicit DistributionPanel(QWidget *parent) : QWidget(parent), caption(new QHBoxLayout), tools(new QHBoxLayout),
        header(new QBoxLayout(QBoxLayout::TopToBottom)), rows(new QVBoxLayout(this))
    {
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(4);
        header->setSpacing(4);
        header->addLayout(caption, 1);
        header->addLayout(tools);
        rows->addLayout(header);
    }

    void addChart(QWidget *chart) { rows->addWidget(chart); }

    QHBoxLayout *const caption, *const tools;

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        adapt(event->size().width());
        QWidget::resizeEvent(event);
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::LayoutRequest)
            adapt(width());
        return QWidget::event(event);
    }

private:
    void adapt(int width)
    {
        const auto required = caption->sizeHint().width() + tools->sizeHint().width() + header->spacing();
        const auto direction = width >= required ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
        if (header->direction() != direction) {
            header->setDirection(direction);
            updateGeometry();
        }
    }

    QBoxLayout *const header;
    QVBoxLayout *const rows;
};

struct Group {
    quint64 count = 0, total = 0, longest = 0;
    int64_t row = -1, lastEventRow = -1;
    RangeAnalysis::Interval interval;
    RangeAnalysis::Category category;
    QString compactName;

    const QString &label(const QString &name) const { return compactName.isNull() ? name : compactName; }
};

using Groups = QHash<QString, Group>;
using Categories = std::set<RangeAnalysis::Category>;

QString categoryLabel(const RangeAnalysis::Category &category)
{
    if (const auto *cpu = std::get_if<int>(&category))
        return QStringLiteral("CPU %1").arg(*cpu);
    if (const auto *subsystem = std::get_if<QString>(&category))
        return subsystem->isEmpty() ? QStringLiteral("Unknown subsystem") : *subsystem;
    if (const auto *phase = std::get_if<RangeAnalysis::WaitPhase>(&category)) {
        using Phase = RangeAnalysis::WaitPhase;
        switch (*phase) {
        case Phase::Blocked: return QStringLiteral("Blocked");
        case Phase::Preempted: return QStringLiteral("Preempted");
        case Phase::Runnable: return QStringLiteral("Runnable");
        case Phase::Woken: return QStringLiteral("Woken · runnable");
        }
    }
    return {};
}

using WideTotal = unsigned __int128;

struct Delta {
    WideTotal magnitude;
    bool negative;

    static Delta between(WideTotal baseline, WideTotal current)
    {
        return current < baseline ? Delta{baseline - current, true} : Delta{current - baseline, false};
    }

    bool operator<(const Delta &other) const
    {
        if (negative != other.negative)
            return negative;
        return negative ? magnitude > other.magnitude : magnitude < other.magnitude;
    }
};

struct RankedGroup {
    const QString *name;
    const Group *current, *base;
    Delta change = {0, false};
};

const Group *qualifyingGroup(const RankedGroup &entry, quint64 minimumLongest)
{
    if (entry.current && entry.current->longest >= minimumLongest)
        return entry.current;
    return entry.base && entry.base->longest >= minimumLongest ? entry.base : nullptr;
}

struct Instance {
    int64_t row, start, end;
    quint64 duration;
    int cpu, pid;
};

struct TimeBin {
    RangeAnalysis::Interval interval;
    quint64 count = 0;
    int64_t first = -1, last = -1;
    std::optional<Instance> longest = {};

    bool contains(int64_t timestamp) const { return interval.first <= timestamp && timestamp <= interval.second; }
    quint64 length() const { return quint64(interval.second) - quint64(interval.first) + 1; }
    double rate() const { return double(count) * 1e9 / length(); }

    QString description(bool events) const
    {
        return (events ? QStringLiteral("%1 events · %2 → %3 s") : QStringLiteral("%1 starts · %2 → %3 s"))
            .arg(count).arg(timestampText(interval.first), timestampText(interval.second));
    }
};

struct TimeDistribution {
    static constexpr int maxBins = 32;
    std::vector<TimeBin> bins;
    quint64 width = 0, seen = 0, outside = 0, peak = 0;
    Metric metric;

    bool isEvents() const { return metric == Metric::Events; }

    WideTotal length() const
    {
        return WideTotal(quint64(bins.back().interval.second) - quint64(bins.front().interval.first)) + 1;
    }

    TimeDistribution(RangeAnalysis::Interval interval, Metric metric) : metric(metric)
    {
        const WideTotal length = WideTotal(quint64(interval.second) - quint64(interval.first)) + 1;
        width = quint64((length + maxBins - 1) / maxBins);
        for (WideTotal start = 0; start < length; start += width) {
            const auto time = [&](WideTotal offset) { return int64_t(__int128(interval.first) + __int128(offset)); };
            bins.push_back({{time(start), time(std::min(start + width, length) - 1)}});
        }
    }

    void add(const Instance &sample)
    {
        ++seen;
        if (sample.start < bins.front().interval.first || sample.start > bins.back().interval.second) {
            ++outside;
            return;
        }
        const auto offset = quint64(sample.start) - quint64(bins.front().interval.first);
        auto &bin = bins[offset / width];
        bin.first = bin.first < 0 ? sample.row : std::min(bin.first, sample.row);
        bin.last = std::max(bin.last, sample.row);
        if (!isEvents() && (!bin.longest || sample.duration > bin.longest->duration ||
            (sample.duration == bin.longest->duration &&
                std::tie(sample.start, sample.row, sample.end) < std::tie(bin.longest->start, bin.longest->row, bin.longest->end))))
            bin.longest = sample;
        peak = std::max(peak, ++bin.count);
    }
};

class TimeBars : public QWidget {
public:
    using Navigate = std::function<void(bool, int64_t, RangeAnalysis::Interval, Destination)>;

    TimeBars(QWidget *parent, std::function<void(bool, int)> choose, Navigate navigate)
        : QWidget(parent), choose(std::move(choose)), navigate(std::move(navigate))
    {
        setObjectName(QStringLiteral("funcgraph-analysis-event-bars"));
        setAccessibleName(QStringLiteral("Distribution by start time"));
        setAccessibleDescription(QStringLiteral("Use Left or Right to select a time bin and Enter for its actions. In a comparison, use Up or Down to switch lanes."));
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setMinimumHeight(28);
        setMaximumHeight(sizeHint().height());
    }

    QSize sizeHint() const override { return {0, comparison ? 56 : 36}; }

    void setHoverCallback(RangeAnalysis::DistributionHover callback)
    {
        clearHover();
        hoverChanged = std::move(callback);
    }

    void showBins(const TimeDistribution *data, int selected = -1, const TimeDistribution *other = nullptr, bool baseline = false)
    {
        if (binMenu && binMenu->isVisible())
            binMenu->close();
        const bool paired = comparison != nullptr;
        distribution = data;
        comparison = other;
        activeBaseline = baseline;
        selection = selected;
        if (paired != (comparison != nullptr)) {
            setMinimumHeight(comparison ? 48 : 28);
            setMaximumHeight(sizeHint().height());
            updateGeometry();
        }
        clearHover();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter paint(this);
        const auto colors = palette();
        paint.fillRect(rect(), colors.base());
        if (!distribution)
            return;
        if (comparison)
            paintComparison(paint, colors);
        else
            paintLane(paint, *distribution, rect(), activeBaseline, colors.highlight().color(), double(distribution->peak));
        if (hasFocus()) {
            QStyleOptionFocusRect focus;
            focus.initFrom(this);
            focus.rect = rect().adjusted(1, 1, -1, -1);
            focus.backgroundColor = colors.base().color();
            style()->drawPrimitive(QStyle::PE_FrameFocusRect, &focus, &paint, this);
        }
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        const auto target = barAt(event->pos());
        if (target && target->data->bins[target->index].count && event->button() == Qt::LeftButton) {
            const int bin = target->baseline == activeBaseline && selection == target->index ? -1 : target->index;
            event->accept();
            choose(target->baseline, bin);
            updateHover(event->pos());
        } else {
            QWidget::mousePressEvent(event);
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override { updateHover(event->pos()); }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (!distribution || event->modifiers().testFlag(Qt::AltModifier) || event->modifiers().testFlag(Qt::ControlModifier) ||
                event->modifiers().testFlag(Qt::MetaModifier)) {
            QWidget::keyPressEvent(event);
            return;
        }
        const int end = int(distribution->bins.size());
        const int key = event->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            if (selection >= 0 && openBinMenu({distribution, selection, activeBaseline}, mapToGlobal(rect().bottomLeft())))
                event->accept();
            else
                QWidget::keyPressEvent(event);
            return;
        }
        if (comparison && (key == Qt::Key_Up || key == Qt::Key_Down)) {
            const bool baseline = key == Qt::Key_Down;
            if (baseline != activeBaseline) {
                const int bin = nearestComparisonBin();
                if (bin >= 0)
                    choose(baseline, bin);
            }
            event->accept();
            return;
        }
        if (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Home || key == Qt::Key_End) {
            const int step = key == Qt::Key_Left || key == Qt::Key_End ? -1 : 1;
            const int start = key == Qt::Key_Home ? 0 : key == Qt::Key_End ? end - 1 :
                selection >= 0 ? selection + step : step > 0 ? 0 : end - 1;
            for (int bin = start; bin >= 0 && bin < end; bin += step) {
                if (distribution->bins[bin].count) {
                    choose(activeBaseline, bin);
                    break;
                }
            }
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent *event) override
    {
        const auto target = event->reason() == QContextMenuEvent::Keyboard ?
            (distribution && selection >= 0 ? std::optional(Bar{distribution, selection, activeBaseline}) : std::nullopt) :
            barAt(event->pos());
        if (target && openBinMenu(*target, event->reason() == QContextMenuEvent::Keyboard ?
                mapToGlobal(rect().bottomLeft()) : event->globalPos()))
            event->accept();
        else
            QWidget::contextMenuEvent(event);
    }

    void focusInEvent(QFocusEvent *event) override { QWidget::focusInEvent(event); update(); }
    void focusOutEvent(QFocusEvent *event) override { QWidget::focusOutEvent(event); update(); }

    void leaveEvent(QEvent *) override
    {
        clearHover();
        update();
    }

    void hideEvent(QHideEvent *event) override
    {
        clearHover();
        QWidget::hideEvent(event);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        clearHover();
        QWidget::resizeEvent(event);
    }

    bool event(QEvent *event) override
    {
        if (event->type() != QEvent::ToolTip)
            return QWidget::event(event);
        const auto *help = static_cast<QHelpEvent *>(event);
        const auto target = barAt(help->pos());
        if (!target) {
            QToolTip::hideText();
        } else if (comparison) {
            const auto binText = [](const TimeDistribution &data, int index, bool baseline) {
                const auto &bin = data.bins[index];
                return QStringLiteral("%1: %2 · %3/s").arg(baseline ? QStringLiteral("Baseline") : QStringLiteral("Current"),
                    bin.description(data.isEvents()), QString::number(bin.rate(), 'g', 5));
            };
            const auto *other = target->data == distribution ? comparison : distribution;
            const auto otherIndex = binAt(*other, help->pos().x() - labelWidth(), width() - labelWidth());
            QToolTip::showText(help->globalPos(), binText(*target->data, target->index, target->baseline) + QLatin1Char('\n') +
                binText(*other, otherIndex, !target->baseline) + binMenuHint(*target), this);
        } else {
            QToolTip::showText(help->globalPos(), target->data->bins[target->index].description(target->data->isEvents()) + binMenuHint(*target), this);
        }
        return true;
    }

private:
    struct Bar {
        const TimeDistribution *data;
        int index;
        bool baseline;
    };

    int nearestComparisonBin() const
    {
        const auto peerLength = comparison->length();
        const auto offset = selection < 0 ? WideTotal(0) : WideTotal(selection) * distribution->width +
            (distribution->bins[selection].length() - 1) / 2;
        const auto target = offset * peerLength / distribution->length();
        WideTotal bestDistance = peerLength;
        int best = -1;
        for (int index = 0; index < int(comparison->bins.size()); ++index) {
            if (!comparison->bins[index].count)
                continue;
            const auto start = WideTotal(index) * comparison->width;
            const auto end = std::min(start + comparison->width, peerLength) - 1;
            const auto distance = target < start ? start - target : target > end ? target - end : 0;
            if (distance < bestDistance) {
                bestDistance = distance;
                best = index;
            }
        }
        return best;
    }

    static QString binMenuHint(const Bar &bar)
    {
        const auto &bin = bar.data->bins[bar.index];
        if (bin.longest)
            return QStringLiteral("\nLongest in analysis range: %1 · Right-click for actions").arg(durationText(bin.longest->duration));
        return bin.count ? QStringLiteral("\nRight-click for original events") : QString();
    }

    bool openBinMenu(const Bar &bar, QPoint position)
    {
        const auto &bin = bar.data->bins[bar.index];
        const auto metric = bar.data->metric;
        const bool events = bar.data->isEvents();
        if (!bin.count || (events ? bin.first < 0 || bin.last < bin.first : !bin.longest))
            return false;
        clearHover();
        update();
        setFocus(Qt::OtherFocusReason);
        QToolTip::hideText();
        if (binMenu && binMenu->isVisible())
            binMenu->close();
        auto *menu = new QMenu(this);
        binMenu = menu;
        menu->setObjectName(QStringLiteral("funcgraph-analysis-bin-menu"));
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        const auto side = comparison ? (bar.baseline ? QStringLiteral("Baseline · ") : QStringLiteral("Current · ")) : QString();
        menu->addSection(side + bin.description(events));
        const auto add = [&](const QString &label, const QString &name, int64_t row, RangeAnalysis::Interval interval, Destination destination) {
            auto *action = menu->addAction(label, this, [this, baseline = bar.baseline, row, interval, destination] {
                setFocus(Qt::OtherFocusReason);
                navigate(baseline, row, interval, destination);
            });
            action->setObjectName(name);
        };
        if (events) {
            add(bin.first == bin.last ? QStringLiteral("Open event") : QStringLiteral("Open first event"),
                QStringLiteral("funcgraph-analysis-bin-first"), bin.first, bin.interval, Destination::Events);
            if (bin.first != bin.last)
                add(QStringLiteral("Open last event"), QStringLiteral("funcgraph-analysis-bin-last"), bin.last, bin.interval, Destination::Events);
            add(QStringLiteral("Browse matching events"), QStringLiteral("funcgraph-analysis-bin-matching"),
                bin.first, bin.interval, Destination::MatchingEvents);
        } else {
            const auto &sample = *bin.longest;
            const auto interval = RangeAnalysis::Interval{sample.start, sample.end};
            menu->addSection(QStringLiteral("Longest in analysis range: %1").arg(durationText(sample.duration)));
            if (metric == Metric::Calls || metric == Metric::Waits)
                add(metric == Metric::Calls ? QStringLiteral("Inspect longest call") : QStringLiteral("Inspect longest wait"),
                    QStringLiteral("funcgraph-analysis-bin-inspect"), sample.row, interval, Destination::Inspection);
            add(QStringLiteral("Show longest on timeline"), QStringLiteral("funcgraph-analysis-bin-timeline"),
                sample.row, interval, Destination::Timeline);
            add(QStringLiteral("Open its record in Events"), QStringLiteral("funcgraph-analysis-bin-record"),
                sample.row, interval, Destination::Events);
        }
        menu->popup(position);
        return true;
    }

    int labelWidth() const
    {
        const QFontMetrics metrics(font());
        return std::min(width() / 3, 12 + std::max(metrics.horizontalAdvance(QStringLiteral("Current")),
                                                 metrics.horizontalAdvance(QStringLiteral("Baseline"))));
    }

    static int binAt(const TimeDistribution &data, int position, int span)
    {
        return int(data.length() * position / span / data.width);
    }

    std::optional<Bar> barAt(const QPoint &point) const
    {
        if (!distribution || !rect().contains(point))
            return {};
        const auto sideLabel = comparison ? labelWidth() : 0;
        if (point.x() < sideLabel)
            return {};
        const bool baseline = comparison ? point.y() >= height() / 2 : activeBaseline;
        const auto *data = comparison && baseline != activeBaseline ? comparison : distribution;
        return Bar{data, binAt(*data, point.x() - sideLabel, width() - sideLabel), baseline};
    }

    void clearHover()
    {
        if (hoveredBin >= 0) {
            hoveredBin = -1;
            unsetCursor();
            if (hoverChanged)
                hoverChanged({});
        }
    }

    void updateHover(const QPoint &point)
    {
        const auto target = barAt(point);
        if (!target || !target->data->bins[target->index].count) {
            if (hoveredBin >= 0) {
                clearHover();
                update();
            }
        } else if (hoveredBin != target->index || hoveredBaseline != target->baseline) {
            hoveredBin = target->index;
            hoveredBaseline = target->baseline;
            setCursor(Qt::PointingHandCursor);
            if (hoverChanged)
                hoverChanged(target->data->bins[target->index].interval);
            update();
        }
    }

    void paintLane(QPainter &paint, const TimeDistribution &data, const QRect &lane, bool baseline, QColor color, double peak) const
    {
        const auto colors = palette();
        const auto length = data.length();
        const auto edge = [&](size_t index) {
            return lane.left() + int((std::min(WideTotal(index) * data.width, length) * lane.width() + length - 1) / length);
        };
        for (size_t index = 0; index < data.bins.size(); ++index) {
            const auto left = edge(index), right = edge(index + 1);
            if (right <= left)
                continue;
            const auto &bin = data.bins[index];
            const bool selected = baseline == activeBaseline && int(index) == selection;
            const bool hovered = baseline == hoveredBaseline && int(index) == hoveredBin;
            if (selected || hovered)
                paint.fillRect(left, lane.top(), right - left, lane.height(), colors.alternateBase());
            const double value = comparison ? bin.rate() : double(bin.count);
            const int plotHeight = (comparison ? height() / 2 : lane.height()) - 3;
            const int barHeight = bin.count ? std::max(2, int(plotHeight * value / peak)) : 1;
            const QRect bar(left, lane.bottom() + 1 - barHeight, std::max(1, right - left - 1), barHeight);
            auto fill = bin.count ? color : colors.mid().color();
            if (bin.count && !selected && !hovered)
                fill.setAlpha(155);
            paint.fillRect(bar, fill);
            if (bin.count && comparison)
                paint.fillRect(bar.x(), bar.y(), bar.width(), 1, color);
        }
    }

    void paintComparison(QPainter &paint, const QPalette &colors) const
    {
        const bool dark = colors.base().color().lightness() < 128;
        const auto &current = *(activeBaseline ? comparison : distribution);
        const auto &baselineData = *(activeBaseline ? distribution : comparison);
        double peak = 0.;
        for (const auto *data : {&current, &baselineData})
            for (const auto &bin : data->bins)
                peak = std::max(peak, bin.rate());
        const auto sideLabel = labelWidth();
        const int split = height() / 2;
        const auto draw = [&](const TimeDistribution &data, bool baseline) {
            const auto color = baseline ? (dark ? QColor(203, 169, 255) : QColor(113, 66, 168)) :
                (dark ? QColor(103, 220, 208) : QColor(17, 117, 116));
            const auto top = baseline ? split : 0;
            const auto laneHeight = baseline ? height() - split : split;
            paint.fillRect(0, top, 3, laneHeight, color);
            paint.setPen(colors.text().color());
            const auto label = baseline ? QStringLiteral("Baseline") : QStringLiteral("Current");
            paint.drawText(QRect(7, top, std::max(0, sideLabel - 7), laneHeight), Qt::AlignVCenter,
                           fontMetrics().elidedText(label, Qt::ElideRight, std::max(0, sideLabel - 7)));
            paintLane(paint, data, QRect(sideLabel, top, width() - sideLabel, laneHeight), baseline, color, peak);
        };
        draw(current, false);
        draw(baselineData, true);
    }

    std::function<void(bool, int)> choose;
    Navigate navigate;
    RangeAnalysis::DistributionHover hoverChanged;
    QPointer<QMenu> binMenu;
    const TimeDistribution *distribution = nullptr;
    const TimeDistribution *comparison = nullptr;
    int selection = -1, hoveredBin = -1;
    bool activeBaseline = false, hoveredBaseline = false;
};

struct InstanceOrder {
    bool byStart;
    bool descending = false;
    bool reversed = false;

    bool operator()(const Instance &left, const Instance &right) const
    {
        return reversed ? precedes(right, left) : precedes(left, right);
    }

    bool precedes(const Instance &left, const Instance &right) const
    {
        if (!byStart && left.duration != right.duration)
            return left.duration > right.duration;
        if (left.start != right.start)
            return descending ? left.start > right.start : left.start < right.start;
        if (left.row != right.row)
            return descending ? left.row > right.row : left.row < right.row;
        return left.end < right.end;
    }
};

struct InstanceLists {
    std::vector<Instance> earliest, longest, latest;

    static void retain(std::vector<Instance> &list, const Instance &sample, InstanceOrder before, size_t limit = shownLimit)
    {
        if (list.size() < limit) {
            list.push_back(sample);
            std::push_heap(list.begin(), list.end(), before);
        } else if (before(sample, list.front())) {
            std::pop_heap(list.begin(), list.end(), before);
            list.back() = sample;
            std::push_heap(list.begin(), list.end(), before);
        }
    }

    void add(const Instance &sample, bool events)
    {
        retain(earliest, sample, {true});
        if (!events)
            retain(longest, sample, {false});
    }

    void finish()
    {
        std::sort_heap(earliest.begin(), earliest.end(), InstanceOrder{true});
        std::sort_heap(longest.begin(), longest.end(), InstanceOrder{false});
    }
};

class InstanceCache {
public:
    InstanceLists *collectingGroup(const QString &name)
    {
        auto *lists = groups.object(name);
        if (!lists && groups.size() < groups.maxCost()) {
            lists = new InstanceLists;
            groups.insert(name, lists);
        }
        return lists;
    }

    void finish()
    {
        for (const auto &name : groups.keys())
            groups.object(name)->finish();
    }

    const InstanceLists *get(const QString &name) const { return groups.object(name); }

    void store(const QString &name, std::unique_ptr<InstanceLists> lists)
    {
        lists->finish();
        groups.insert(name, lists.release());
    }

    const std::vector<Instance> *getLatest(const QString &name) const { return latestEvents.object(name); }

    void storeLatest(const QString &name, std::vector<Instance> samples)
    {
        std::sort_heap(samples.begin(), samples.end(), InstanceOrder{true, true});
        latestEvents.insert(name, new std::vector<Instance>(std::move(samples)));
    }

    const std::vector<Instance> *page(const QString &key, quint64 offset) const { return pages.object(pageKey(key, offset)); }

    void storePages(const QString &key, quint64 offset, std::vector<Instance> samples, InstanceOrder order)
    {
        std::sort_heap(samples.begin(), samples.end(), order);
        if (order.reversed)
            std::reverse(samples.begin(), samples.end());
        if (samples.size() <= shownLimit) {
            pages.insert(pageKey(key, offset), new std::vector<Instance>(std::move(samples)));
            return;
        }
        const auto firstOffset = order.reversed ? offset + shownLimit - samples.size() : offset;
        const size_t pageCount = (samples.size() + shownLimit - 1) / shownLimit;
        for (size_t index = 0; index < pageCount; ++index) {
            const size_t first = (order.reversed ? index : pageCount - index - 1) * shownLimit;
            const auto name = pageKey(key, firstOffset + first);
            if (!pages.object(name)) {
                const size_t end = std::min(first + shownLimit, samples.size());
                pages.insert(name, new std::vector<Instance>(samples.begin() + first, samples.begin() + end));
            }
        }
    }

    const TimeDistribution *distribution(const QString &name) const { return distributions.object(name); }
    TimeDistribution *collectingEventDistribution(const QString &name, RangeAnalysis::Interval interval)
    {
        auto *data = distributions.object(name);
        if (!data && distributions.size() < distributions.maxCost()) {
            data = new TimeDistribution(interval, Metric::Events);
            distributions.insert(name, data);
        }
        return data;
    }

    void storeDistribution(const QString &name, std::unique_ptr<TimeDistribution> value)
    {
        distributions.insert(name, value.release());
    }

private:
    static QString pageKey(const QString &key, quint64 offset) { return key + QLatin1Char(':') + QString::number(offset); }

    QCache<QString, InstanceLists> groups{8};
    QCache<QString, std::vector<Instance>> latestEvents{8};
    QCache<QString, std::vector<Instance>> pages{8};
    QCache<QString, TimeDistribution> distributions{8};
};

struct ScanCursor {
    RangeAnalysis::Scan scan;
    size_t source = 0, offset = 0;
    QElapsedTimer progressClock{};
    int reportedPercent = 0;

    std::optional<int> progressPercent()
    {
        if (!progressClock.isValid()) {
            progressClock.start();
            return {};
        }
        if (!progressClock.hasExpired(120))
            return {};
        progressClock.restart();
        WideTotal total = 0, completed = offset;
        for (size_t index = 0; index < scan.sources.size(); ++index) {
            const auto &series = scan.sources[index];
            if (series.finished)
                return {};
            total += series.size;
            if (index < source)
                completed += series.size;
        }
        const int percent = total ? int(std::min<WideTotal>(99, completed * 100 / total)) : 0;
        if (percent <= reportedPercent)
            return {};
        reportedPercent = percent;
        return percent;
    }

    template <class Accept>
    bool advance(const RangeAnalysis::Query &query, Accept accept)
    {
        return advance(RangeAnalysis::Interval{query.start, query.end}, std::move(accept));
    }

    template <class Accept>
    bool advance(RangeAnalysis::Interval interval, Accept accept)
    {
        QElapsedTimer budget;
        budget.start();
        while (source < scan.sources.size()) {
            const auto &series = scan.sources[source];
            const size_t stop = offset + std::min(series.size - offset, size_t(series.finished ? 64 : 512));
            if (series.finished && series.finished())
                offset = series.size;
            for (; offset < stop; ++offset) {
                const auto sample = series.sample(offset);
                if (sample.row < 0 || sample.start > sample.end)
                    continue;
                const auto first = std::max(interval.first, sample.start);
                const auto last = std::min(interval.second, sample.end);
                if (last < first || (last == first && sample.start != sample.end))
                    continue;
                if (accept(sample, Instance{sample.row, sample.start, sample.end, quint64(last) - quint64(first), sample.cpu, sample.pid}))
                    return true;
            }
            if (offset == series.size) {
                ++source;
                offset = 0;
            }
            if (source < scan.sources.size() && budget.hasExpired(5))
                return false;
        }
        return true;
    }
};

class GroupCollector {
public:
    GroupCollector(Groups &groups, Categories &categories, Metric mode, InstanceCache *previews = nullptr,
                   InstanceCache *distributionCache = nullptr, RangeAnalysis::Interval interval = {})
        : groups(groups), categories(categories), mode(mode), events(mode == Metric::Events), previews(previews),
          distributionCache(distributionCache), interval(interval) {}

    const Group &add(const RangeAnalysis::Sample &source, const Instance &sample)
    {
        if (!events || !current || source.group != currentName) {
            current = &groups[source.group];
            if (current->count == 0) {
                if (source.category.index() != 0) {
                    current->category = source.category;
                    categories.insert(source.category);
                }
                if (mode == Metric::Calls) {
                    const auto label = compactFunctionName(source.group);
                    if (label.size() != source.group.size())
                        current->compactName = label;
                }
            }
            currentPreview = previews ? previews->collectingGroup(source.group) : nullptr;
            if (distributionCache)
                currentDistribution = distributionCache->collectingEventDistribution(source.group, interval);
            if (events)
                currentName = source.group;
        }
        auto &group = *current;
        ++group.count;
        if (events)
            group.lastEventRow = std::max(group.lastEventRow, sample.row);
        group.total += std::min(sample.duration, std::numeric_limits<quint64>::max() - group.total);
        if (group.row < 0 || sample.duration > group.longest || (sample.duration == group.longest && sample.row < group.row)) {
            group.longest = sample.duration;
            group.row = sample.row;
            group.interval = {sample.start, sample.end};
        }
        if (currentPreview)
            currentPreview->add(sample, events);
        if (currentDistribution)
            currentDistribution->add(sample);
        return group;
    }

private:
    Groups &groups;
    Categories &categories;
    Metric mode;
    bool events;
    InstanceCache *previews;
    InstanceCache *distributionCache;
    RangeAnalysis::Interval interval;
    QString currentName;
    Group *current = nullptr;
    InstanceLists *currentPreview = nullptr;
    TimeDistribution *currentDistribution = nullptr;
};

struct CachedGroups {
    Groups groups;
    Categories categories;
    QString units;
    std::shared_ptr<InstanceCache> instances;
};

struct QueryKey {
    Metric metric;
    RangeAnalysis::Interval interval;
    RangeAnalysis::TaskScope scope;

    bool operator==(const QueryKey &other) const
    {
        return metric == other.metric && interval == other.interval && scope.stream == other.scope.stream &&
               scope.pid == other.scope.pid && scope.cpu == other.scope.cpu && scope.depth == other.scope.depth;
    }
};

enum class PageMove { First, Next, Previous, Restore };

struct GroupView {
    QString filter, selected;
    std::optional<QString> pageStart;
    std::optional<int> visibleSelectedRow;
    std::optional<PageMove> turn;
    RangeAnalysis::Category category;
    int column = 2, selectedColumn = 0, scroll = 0;
    int durationChoice = 0;
    Qt::SortOrder order = Qt::DescendingOrder;
};

struct CachedQuery {
    QueryKey key;
    bool partial;
    CachedGroups result;
    std::optional<GroupView> view;
};

struct OverviewMetric {
    std::optional<RangeAnalysis::Query> request;
    std::optional<CachedGroups> cached;
    std::optional<GroupView> view;
    QString message, top;
    quint64 samples = 0, total = 0, topValue = 0;
};

struct Overview {
    RangeAnalysis::Selection selection;
    QString previousFilter;
    std::optional<Metric> reopen;
    std::optional<int> scrollToRestore;
    std::array<OverviewMetric, overviewMetrics.size()> metrics;
    std::optional<ScanCursor> cursor;
    Groups groups;
    Categories categories;
    std::shared_ptr<InstanceCache> eventDistributions;
    size_t next = 0;
    qsizetype cachedGroups = 0;
};

} // namespace

namespace {

class AnalysisTimer : public QTimer {
public:
    AnalysisTimer() { setSingleShot(true); }

    void schedule(int delay)
    {
        if (suspended)
            pendingDelay = delay;
        else
            start(delay);
    }

    void cancel()
    {
        pendingDelay.reset();
        stop();
    }

    void setSuspended(bool pause)
    {
        if (std::exchange(suspended, pause) == pause)
            return;
        if (pause) {
            if (isActive()) {
                pendingDelay = std::max(0, remainingTime());
                stop();
            }
        } else if (const auto delay = std::exchange(pendingDelay, {})) {
            start(*delay);
        }
    }

private:
    bool suspended = true;
    std::optional<int> pendingDelay;
};

} // namespace

struct RangeAnalysis::State {
    struct Reorder;

    State(RangeAnalysis *owner, Prepare prepare, Locate locate, RangesChanged rangesChanged,
          ZoomInterval zoomInterval, BrowseInterval browseInterval, PanelKind kind)
        : prepare(std::move(prepare)), locate(std::move(locate)), rangesChanged(std::move(rangesChanged)),
          zoomInterval(std::move(zoomInterval)), browseInterval(std::move(browseInterval)), kind(kind)
    {
        auto *shell = new QVBoxLayout(owner);
        shell->setContentsMargins(0, 0, 0, 0);
        pages = new QStackedWidget(owner);
        shell->addWidget(pages);
        groupPage = new QWidget(pages);
        pages->addWidget(groupPage);
        auto *layout = new QVBoxLayout(groupPage);
        auto *toolbar = new AnalysisToolbar(groupPage);
        toolbar->setObjectName(QStringLiteral("funcgraph-analysis-toolbar"));
        layout->addWidget(toolbar);
        auto *scopeControls = new QHBoxLayout(toolbar->scopeControls);
        scopeControls->setContentsMargins(0, 0, 0, 0);
        auto *scanControls = new QHBoxLayout(toolbar->scanControls);
        scanControls->setContentsMargins(0, 0, 0, 0);
        auto *filterControls = new QHBoxLayout(toolbar->filterControls);
        filterControls->setContentsMargins(0, 0, 0, 0);
        auto *resultActions = new QHBoxLayout(toolbar->resultActions);
        resultActions->setContentsMargins(0, 0, 0, 0);
        metric = new QComboBox(toolbar->scopeControls);
        metric->setObjectName(QStringLiteral("funcgraph-analysis-metric"));
        metric->setAccessibleName(QStringLiteral("Analysis metric"));
        for (const auto mode : overviewMetrics)
            metric->addItem(metricName(mode), int(mode));
        metric->addItem(metricName(Metric::Overview), int(Metric::Overview));
        scope = new QComboBox(toolbar->scopeControls);
        scope->setObjectName(QStringLiteral("funcgraph-analysis-scope"));
        scope->setAccessibleName(QStringLiteral("Analysis time range"));
        scope->addItem(QStringLiteral("Visible time range"), int(Scope::Viewport));
        scope->addItem(QStringLiteral("Between A/B"), int(Scope::Markers));
        scope->addItem(QStringLiteral("Whole task"), int(Scope::Task));
        eventCpu = new QComboBox(toolbar->scanControls);
        eventCpu->setObjectName(QStringLiteral("funcgraph-analysis-event-cpu"));
        eventCpu->setAccessibleName(QStringLiteral("Trace events CPU"));
        eventCpu->setToolTip(QStringLiteral("Count events on all or one recorded CPU. If a range is already captured, recount it without moving the timeline."));
        eventCpu->addItem(QStringLiteral("All CPUs"), -1);
        eventSource = new QComboBox(toolbar->scopeControls);
        eventSource->setObjectName(QStringLiteral("funcgraph-analysis-event-stream"));
        eventSource->setAccessibleName(QStringLiteral("Trace event recording and buffer"));
        eventSource->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        eventSource->setMinimumContentsLength(14);
        eventSource->hide();
        QObject::connect(eventSource, qOverload<int>(&QComboBox::currentIndexChanged), owner, [this](int index) {
            if (!eventsOnly || index < 0 || !selectEventSource)
                return;
            const auto captured = Scope(scope->currentData().toInt()) == Scope::Task ? std::nullopt : capturedEventSelection();
            const auto stream = eventSource->currentData().toInt();
            eventSource->setToolTip(eventSource->itemData(index, Qt::ToolTipRole).toString());
            selectEventSource(stream);
            setEventCpus(stream, eventSource->itemData(index, Qt::UserRole + 1).value<QVector<int>>(), true);
            run(false, captured);
        });
        activityCpu = new QComboBox(toolbar->scanControls);
        activityCpu->setObjectName(QStringLiteral("funcgraph-analysis-activity-cpu"));
        activityCpu->setAccessibleName(QStringLiteral("CPU activity scan scope"));
        activityCpu->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        activityCpu->setToolTip(QStringLiteral("Choose which recorded CPUs to analyze without changing the timeline filter."));
        activityCpu->addItem(QStringLiteral("Timeline CPU"), followTimelineCpu);
        activityCpu->addItem(QStringLiteral("All recorded CPUs"), -1);
        analyze = new QPushButton(QStringLiteral("Analyze"), toolbar->scanControls);
        analyze->setObjectName(QStringLiteral("funcgraph-analysis-run"));
        showLongest = new LocateButton(toolbar->resultActions, QStringLiteral("funcgraph-analysis-locate"), true,
                                   [this](auto destination) { locateSelected(destination); });
        browse = new QPushButton(QStringLiteral("Instances…"), toolbar->resultActions);
        browse->setObjectName(QStringLiteral("funcgraph-analysis-browse"));
        browse->setToolTip(QStringLiteral("Inspect individual intervals from the selected group and analysis range."));
        search = new QLineEdit(toolbar->filterControls);
        search->setObjectName(QStringLiteral("funcgraph-analysis-filter"));
        search->setAccessibleName(QStringLiteral("Filter analysis groups"));
        search->setPlaceholderText(QStringLiteral("Filter…"));
        search->setClearButtonEnabled(true);
        search->setMaxLength(4096);
        search->setMinimumWidth(search->fontMetrics().horizontalAdvance(search->placeholderText()) + 36);
        category = new QComboBox(toolbar->filterControls);
        category->setObjectName(QStringLiteral("funcgraph-analysis-category"));
        category->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        category->setMinimumContentsLength(13);
        scopeControls->addWidget(metric);
        scopeControls->addWidget(eventSource, 1);
        scopeControls->addWidget(scope);
        overviewScope = new QLabel(QStringLiteral("Overview range"), toolbar->scopeControls);
        scopeControls->addWidget(overviewScope);
        scanControls->addWidget(eventCpu);
        scanControls->addWidget(activityCpu);
        scanControls->addWidget(analyze);
        scanControls->addStretch();
        groupDuration = new QComboBox(toolbar->filterControls);
        groupDuration->setObjectName(QStringLiteral("funcgraph-analysis-group-duration"));
        groupDuration->setAccessibleName(QStringLiteral("Filter groups by longest interval"));
        groupDuration->setToolTip(QStringLiteral("Keep groups with an interval this long within the analyzed range. Either side qualifies in a comparison. Counts and totals do not change."));
        groupDuration->addItem(QStringLiteral("Duration"), 0);
        groupDuration->addItem(QStringLiteral("≥ 100 ns"), 100);
        for (int ns : {1000, 10000, 100000, 1000000, 10000000, 100000000, 1000000000}) {
            const auto label = ns < 1000000 ? QStringLiteral("%1 µs").arg(ns / 1000) :
                ns < 1000000000 ? QStringLiteral("%1 ms").arg(ns / 1000000) : QStringLiteral("1 s");
            groupDuration->addItem(QStringLiteral("≥ %1").arg(label), ns);
        }
        filterControls->addWidget(category);
        filterControls->addWidget(groupDuration);
        filterControls->addWidget(search, 1);
        resultActions->addStretch();
        resultActions->addWidget(browse);
        resultActions->addWidget(showLongest);
        QWidget::setTabOrder(analyze, category);
        QWidget::setTabOrder(category, groupDuration);
        QWidget::setTabOrder(groupDuration, search);
        QWidget::setTabOrder(search, browse);
        QWidget::setTabOrder(browse, showLongest);
        summary = new AnalysisSummary(groupPage);
        status = summary->status;
        status->setObjectName(QStringLiteral("funcgraph-analysis-status"));
        if (this->browseInterval) {
            browseRange = new QPushButton(QStringLiteral("Browse range in Events"), groupPage);
            browseRange->setObjectName(QStringLiteral("funcgraph-analysis-browse-range"));
            browseRange->setToolTip(QStringLiteral("Use the current analysis time range in Events. Keep its other filters."));
            browseRange->hide();
            summary->addAction(browseRange);
            QObject::connect(browseRange, &QPushButton::clicked, owner, [this] {
                if (const auto interval = currentInterval())
                    this->browseInterval(*interval, currentClockStream());
            });
        }
        if (this->zoomInterval) {
            const auto makeRangeButton = [this](bool base) {
                auto *button = new QToolButton(groupPage);
                button->setObjectName(base ? QStringLiteral("funcgraph-analysis-fit-baseline-range") :
                                             QStringLiteral("funcgraph-analysis-fit-current-range"));
                button->setFocusPolicy(Qt::StrongFocus);
                button->setToolButtonStyle(Qt::ToolButtonTextOnly);
                summary->addRangeControl(button);
                QObject::connect(button, &QToolButton::clicked, groupPage, [this, base] {
                    if (!comparing())
                        return;
                    const auto &request = base ? baseline->snapshot.request : snapshot->request;
                    this->zoomInterval({request.start, request.end});
                });
                return button;
            };
            fitBaselineRange = makeRangeButton(true);
            fitCurrentRange = makeRangeButton(false);
        }
        comparisonUnits = new QComboBox(groupPage);
        comparisonUnits->setObjectName(QStringLiteral("funcgraph-analysis-comparison-units"));
        comparisonUnits->setAccessibleName(QStringLiteral("Comparison units"));
        comparisonUnits->addItem(QStringLiteral("Totals"), false);
        comparisonUnits->addItem(QStringLiteral("Per elapsed time"), true);
        summary->addAction(comparisonUnits);
        baselineButton = new QPushButton(QStringLiteral("Pin as baseline"), groupPage);
        baselineButton->setObjectName(QStringLiteral("funcgraph-analysis-baseline"));
        summary->addAction(baselineButton);
        overviewBack = new QPushButton(QStringLiteral("Back to overview"), groupPage);
        overviewBack->setObjectName(QStringLiteral("funcgraph-analysis-overview-back"));
        summary->addAction(overviewBack);
        layout->addWidget(summary);
        results = new QStackedWidget(groupPage);
        layout->addWidget(results, 1);
        groupResults = new QWidget(results);
        auto *groupLayout = new QVBoxLayout(groupResults);
        groupLayout->setContentsMargins(0, 0, 0, 0);
        groupLayout->setSpacing(4);
        table = new AnalysisGroupTable(groupResults, showLongest, browse);
        table->setObjectName(QStringLiteral("funcgraph-analysis-results"));
        table->setAccessibleName(QStringLiteral("Grouped interval results"));
        auto *header = table->horizontalHeader();
        header->setSectionsClickable(true);
        header->setSortIndicatorShown(true);
        header->setSortIndicator(sortColumn, sortOrder);
        header->setToolTip(QStringLiteral("Click a heading to rank all groups. Drag a numeric column divider to resize it, or double-click to fit the displayed page."));
        groupLayout->addWidget(table, 1);
        groupPager = new PageFooter(groupResults, QStringLiteral("groups"), QStringLiteral("funcgraph-analysis-group-page-status"), table);
        groupLayout->addWidget(groupPager);
        results->addWidget(groupResults);
        createOverviewPage();
        createInstancesPage();
        backAction = new QAction(owner);
        backAction->setEnabled(false);
        QObject::connect(backAction, &QAction::triggered, owner, [this] {
            if (const auto *panel = visibleBinPanel()) {
                auto *nestedBack = panel->analysis->localBackAction();
                if (nestedBack->isEnabled())
                    nestedBack->trigger();
                else
                    panel->back->click();
            } else if (pages->currentWidget() == instancePage) {
                backToGroups->click();
            } else if (drillingOverview()) {
                overviewBack->click();
            }
        });
        QObject::connect(pages, &QStackedWidget::currentChanged, owner, [this] { updateLocalBack(); });
        QObject::connect(&timer, &QTimer::timeout, owner, [this] { advance(); });
        QObject::connect(&rankTimer, &QTimer::timeout, owner, [this] { advanceRanking(); });
        QObject::connect(&instanceTimer, &QTimer::timeout, owner, [this] { advanceInstances(); });
        QObject::connect(analyze, &QPushButton::clicked, owner, [this] {
            if (query || eventBaselineRefresh || (ranking && ranking->initial) || (overview && overview->cursor && !drillingOverview())) {
                eventBaselineRefresh.reset();
                reset(QStringLiteral("Analysis cancelled."), true, drillingOverview());
            } else {
                run();
            }
        });
        auto optionsChanged = [this] { reset(QStringLiteral("Click Analyze to capture the selected time range.")); };
        QObject::connect(metric, qOverload<int>(&QComboBox::currentIndexChanged), owner, [this, optionsChanged] {
            const auto next = Metric(metric->currentData().toInt());
            if (!overview || resultMetric == Metric::Overview)
                optionsChanged();
            else if (next == Metric::Overview)
                returnToOverview();
            else
                openOverviewGroups(next);
        });
        QObject::connect(scope, qOverload<int>(&QComboBox::currentIndexChanged), owner, [this] {
            reset(QStringLiteral("Click Analyze to capture the selected time range."), true);
        });
        QObject::connect(eventCpu, qOverload<int>(&QComboBox::currentIndexChanged), owner, [this, optionsChanged] {
            if (const auto captured = capturedEventSelection())
                run(false, captured);
            else
                optionsChanged();
        });
        QObject::connect(activityCpu, qOverload<int>(&QComboBox::currentIndexChanged), owner, [this] {
            auto &choice = resumeCpu() ? selectedResumeCpu : selectedActivityCpu;
            choice = activityCpu->currentData().toInt();
            reset(QStringLiteral("Click Analyze to update CPU activity."), true);
        });
        QObject::connect(baselineButton, &QPushButton::clicked, owner, [this] { toggleBaseline(); });
        QObject::connect(overviewBack, &QPushButton::clicked, owner, [this] { returnToOverview(); });
        QObject::connect(comparisonUnits, qOverload<int>(&QComboBox::currentIndexChanged), owner, [this] {
            changeComparisonUnits();
        });
        QObject::connect(search, &QLineEdit::textChanged, owner, [this] {
            if (snapshot && !(ranking && ranking->initial))
                startRanking(false, 65);
        });
        QObject::connect(groupDuration, qOverload<int>(&QComboBox::currentIndexChanged), owner, [this] {
            if (snapshot && !(ranking && ranking->initial))
                startRanking(false);
        });
        QObject::connect(category, qOverload<int>(&QComboBox::currentIndexChanged), owner, [this](int index) {
            if (!snapshot || index < 0)
                return;
            categoryFilter = categoryOptions[index];
            updateCategoryTooltip();
            startRanking(false);
        });
        QObject::connect(header, &QHeaderView::sectionClicked, owner, [this, header](int column) {
            if (ranking && ranking->initial) {
                header->setSortIndicator(sortColumn, sortOrder);
                return;
            }
            sortOrder = column == sortColumn ? (sortOrder == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder) :
                                               (column == 0 ? Qt::AscendingOrder : Qt::DescendingOrder);
            sortColumn = column;
            header->setSortIndicator(sortColumn, sortOrder);
            if (snapshot)
                startRanking(false);
        });
        QObject::connect(table, &QTableWidget::itemSelectionChanged, owner, [this] { updateGroupActions(); });
        QObject::connect(table, &QTableWidget::currentCellChanged, owner, [this] { updateGroupActions(); });
        QObject::connect(groupPager->previous, &QPushButton::clicked, owner, [this] { changeGroupPage(PageMove::Previous); });
        QObject::connect(groupPager->next, &QPushButton::clicked, owner, [this] { changeGroupPage(PageMove::Next); });
        QObject::connect(browse, &QPushButton::clicked, owner, [this] { browseSelected(); });
        QObject::connect(table, &QTableWidget::cellActivated, owner, [this](int, int column) {
            locateSelected(showLongest->primaryDestination(), column);
        });
        reset(QStringLiteral("Click Analyze to summarize the selected task."));
    }

    bool drillingOverview() const { return overview && Metric(metric->currentData().toInt()) != Metric::Overview; }

    void discardOverview()
    {
        if (!overview)
            return;
        const QSignalBlocker blocker(search);
        search->setText(overview->previousFilter);
        overview.reset();
    }

    void reset(const QString &message, bool keepBaseline = false, bool keepOverview = false)
    {
        focusEventResults = false;
        eventReorder.reset();
        eventViewToRestore.reset();
        rememberRecentTaskView();
        timer.cancel();
        rankTimer.cancel();
        closeInstances();
        cursor.reset();
        collectingInstances.reset();
        query.reset();
        ranking.reset();
        groupWindows.clear();
        snapshot.reset();
        groups.clear();
        updateGroupPager(0, 0);
        collectingCategories.clear();
        if (!keepOverview)
            discardOverview();
        const auto mode = Metric(metric->currentData().toInt());
        if (baseline && (!keepBaseline || baseline->metric != mode))
            baseline.reset();
        if (!keepBaseline || (eventBaselineRefresh && eventBaselineRefresh->metric != mode))
            eventBaselineRefresh.reset();
        if (!keepBaseline || categoryMetric != mode) {
            categoryFilter = {};
            const QSignalBlocker blocker(groupDuration);
            groupDuration->setCurrentIndex(0);
        }
        categoryMetric = mode;
        refreshCategories();
        table->setRowCount(0);
        table->setEnabled(true);
        search->setEnabled(false);
        groupDuration->setEnabled(false);
        configureColumns(mode, false);
        analyze->setText(QStringLiteral("Analyze"));
        updateGroupActions();
        if (mode == Metric::Overview && overview)
            refreshOverview();
        else
            setStatus(message);
        publishRanges();
        if (eventBaselineRefresh)
            scheduleEventBaselineRefresh();
    }

    enum class Columns { Intervals, Events, Compare };

    void configureColumns(Metric mode, bool compare)
    {
        const bool isOverview = mode == Metric::Overview, drill = drillingOverview();
        results->setCurrentWidget(isOverview ? static_cast<QWidget *>(overviewPage) : groupResults);
        auto *metrics = static_cast<QStandardItemModel *>(metric->model());
        for (const auto available : overviewMetrics)
            metrics->item(metric->findData(int(available)))->setEnabled((!eventsOnly || available == Metric::Events) &&
                (!drill || overviewReady(overviewIndex(available))));
        metrics->item(metric->findData(int(Metric::Overview)))->setEnabled(!eventsOnly);
        metric->setVisible(!eventsOnly);
        metric->setToolTip(drill ? QStringLiteral("Switch between finished metrics in the captured range.") : QString());
        eventSource->setVisible(eventsOnly && eventSource->count() > 0);
        scope->setVisible(!drill && kind == PanelKind::Workspace);
        overviewScope->setVisible(drill);
        if (drill)
            overviewScope->setText(overview->cursor ? QStringLiteral("Overview range · paused") : QStringLiteral("Overview range"));
        overviewBack->setVisible(drill);
        updateLocalBack();
        baselineButton->setVisible(!isOverview && !drill && kind == PanelKind::Workspace);
        search->setVisible(!isOverview);
        browse->setVisible(!isOverview);
        showLongest->setVisible(!isOverview);
        groupDuration->setVisible(!isOverview && mode != Metric::Events);
        if (isOverview && !overview)
            clearOverviewRows();
        const bool eventMode = mode == Metric::Events;
        search->setToolTip(mode == Metric::Calls ?
            QStringLiteral("Filter by function name. Use =FULL_NAME for an exact, case-sensitive match to a recorded symbol.") :
            QStringLiteral("Filter all groups by name without rereading the trace."));
        eventCpu->setVisible(eventMode && !drill);
        const bool cpuActivity = mode == Metric::CpuActivity;
        activityCpu->setVisible(cpuActivity && !drill);
        if (cpuActivity && !drill)
            syncActivityCpu();
        const auto heading = mode == Metric::Calls ? QStringLiteral("Function") : mode == Metric::Waits ?
            QStringLiteral("Wait phase / location") : cpuActivity ? QStringLiteral("CPU / task") : QStringLiteral("Event type");
        scope->setItemText(scope->findData(int(Scope::Task)), (eventMode || cpuActivity || isOverview) ?
                           QStringLiteral("Whole stream") : QStringLiteral("Whole task"));
        const auto layout = compare ? Columns::Compare : eventMode ? Columns::Events : Columns::Intervals;
        if (layout != columns) {
            columns = layout;
            sortColumn = compare ? 3 : eventMode ? 1 : 2;
            sortOrder = Qt::DescendingOrder;
            table->horizontalHeader()->setSortIndicator(sortColumn, sortOrder);
        }
        table->setHeadings(compare ? QStringList{heading, QStringLiteral("Baseline"), QStringLiteral("Current"), QStringLiteral("Change")} :
            QStringList{heading, cpuActivity ? QStringLiteral("Runs") : QStringLiteral("Count"),
                         cpuActivity ? QStringLiteral("Scheduled") : QStringLiteral("Total"), QStringLiteral("Longest")}, eventMode && !compare);
        table->setAccessibleName(eventMode ? QStringLiteral("Grouped trace events") : QStringLiteral("Grouped interval results"));
        showLongest->setMetric(mode);
        instanceLocate->setMetric(mode);
        const bool inspectable = mode == Metric::Calls || mode == Metric::Waits;
        const auto alternatives = eventMode ? QStringLiteral(" Use the arrow to show it on the timeline instead.") : inspectable ?
            QStringLiteral(" Use the arrow to inspect without zooming or open the original record in Events.") :
            QStringLiteral(" Use the arrow to open the original record in Events instead.");
        const auto side = compare ? QStringLiteral(" Select a Baseline or Current cell to act on that range.") : QString();
        showLongest->setToolTip((eventMode ? QStringLiteral("Open the earliest recorded event of this type without moving the timeline.") :
            QStringLiteral("Select the original event and focus the longest interval on the timeline.")) + side + alternatives);
        instanceLocate->setToolTip((eventMode ? QStringLiteral("Open this recorded event without moving the timeline.") :
                                              QStringLiteral("Focus the full interval.")) + alternatives);
        browse->setToolTip(eventMode ? QStringLiteral("List the earliest or latest recorded events of this type in the analysis range.") :
            QStringLiteral("Inspect individual intervals from the selected group and analysis range."));
        if (compare)
            browse->setToolTip(browse->toolTip() + side);
    }

    std::optional<Selection> capturedEventSelection() const
    {
        if (overview || resultMetric != Metric::Events || Metric(metric->currentData().toInt()) != Metric::Events)
            return {};
        const auto *request = query ? &*query : snapshot ? &snapshot->request : nullptr;
        return request ? std::optional{Selection{{request->start, request->end}, {}, request->clockStream}} : std::nullopt;
    }

    void run(bool keepBaseline = true, std::optional<Selection> captured = {}, Scope capturedScope = Scope::Selection,
             std::optional<int> capturedCpu = {})
    {
        const bool drill = drillingOverview();
        if (drill) {
            rememberOverviewView();
            overview->reopen.reset();
        }
        reset({}, keepBaseline, drill);
        QString error;
        resultMetric = Metric(metric->currentData().toInt());
        if (resultMetric == Metric::Overview) {
            runOverview();
            return;
        }
        if (drill) {
            auto &item = overview->metrics[overviewIndex(resultMetric)];
            restoreGroupView(item.view ? &*item.view : nullptr);
            if (item.cached) {
                auto &cached = *item.cached;
                if (!cached.instances)
                    cached.instances = std::make_shared<InstanceCache>();
                groups = cached.groups;
                snapshot = Snapshot{*item.request, cached.units, cached.instances, cached.categories};
                analyze->setText(QStringLiteral("Cancel"));
                setStatus(QStringLiteral("Ranking groups from overview…"));
                showGroupedResults();
                return;
            }
            query = item.request;
        } else {
            const int cpu = resultMetric == Metric::CpuActivity ? activityCpuChoice() : eventCpu->currentData().toInt();
            if (captured)
                query = prepare(resultMetric, capturedScope, captured, capturedCpu.value_or(cpu), error);
            else
                query = prepare(resultMetric, Scope(scope->currentData().toInt()), selection, cpu, error);
        }
        if (!query) {
            setStatus(error);
            return;
        }
        if (restoreRecentQuery())
            return;
        cursor.emplace(ScanCursor{query->makeScan()});
        collectingInstances = std::make_shared<InstanceCache>();
        analyze->setText(QStringLiteral("Cancel"));
        setStatus(QStringLiteral("Analyzing %1…").arg(query->description));
        updateGroupActions();
        timer.schedule(0);
    }

    void clearTask(const QString &message)
    {
        const QSignalBlocker blocker(scope);
        recentEventQueries.clear();
        recentTaskQueries.clear();
        if (const auto index = scope->findData(int(Scope::Selection)); index >= 0)
            scope->removeItem(index);
        selection.reset();
        selectedResumeCpu = followTimelineCpu;
        reset(message);
        search->clear();
    }

    void setEventsOnly(bool enabled)
    {
        const QSignalBlocker metricBlocker(metric), scopeBlocker(scope);
        if (enabled && !eventsOnly)
            timelineMetric = Metric(metric->currentData().toInt());
        eventsOnly = enabled;
        scope->setCurrentIndex(scope->findData(int(Scope::Viewport)));
        metric->setCurrentIndex(metric->findData(int(eventsOnly ? Metric::Events : timelineMetric)));
        clearTask(eventsOnly ? QStringLiteral("Click Analyze to count events in the selected range.") :
                               QStringLiteral("Click Analyze to summarize the selected task."));
    }

    bool prepareReorder(const ClockOffset &offset, const EventAnchor &anchor)
    {
        if (eventReorder)
            return true;
        const auto mode = Metric(metric->currentData().toInt());
        const auto boundOffset = [&offset](const std::optional<Selection> &range) -> std::optional<int64_t> {
            return range && range->clockStream ? offset(*range->clockStream) : std::nullopt;
        };
        const auto capture = [](const Query &request) {
            return Selection{{request.start, request.end}, request.comparisonCpu, request.clockStream, request.taskScope};
        };
        const auto *current = query ? &*query : snapshot ? &snapshot->request : nullptr;
        const auto request = current ? std::optional{capture(*current)} : std::nullopt;
        Reorder saved{request, boundOffset(request), boundOffset(selection)};
        if (overview) {
            rememberOverviewView();
            auto &state = saved.overview.emplace();
            saved.request = overview->selection;
            saved.requestOffset = boundOffset(saved.request);
            state.previousFilter = overview->previousFilter;
            state.scroll = overview->scrollToRestore.value_or(overviewPage->verticalScrollBar()->value());
            state.drill = drillingOverview() ? std::optional{resultMetric} : overview->reopen;
            for (size_t index = 0; index < overviewMetrics.size(); ++index) {
                const auto &item = overview->metrics[index];
                auto &record = state.metrics[index];
                record.view = item.view;
                if (item.request) {
                    record.scope = item.request->taskScope;
                    record.cpu = item.request->comparisonCpu;
                    record.resumeCpu = item.request->resumeCpu;
                }
            }
            if (state.drill)
                saved.view = eventViewToRestore ? std::move(eventViewToRestore) : captureEventView(offset, anchor);
        } else {
            saved.wholeCurrent = current && (current->wholeTask || (mode == Metric::Events && Scope(scope->currentData().toInt()) == Scope::Task));
            saved.resumeCurrent = current && current->resumeCpu;
            if (const auto *base = eventBaselineRefresh ? &eventBaselineRefresh->request : baseline ? &baseline->snapshot.request : nullptr) {
                saved.baseline = capture(*base);
                saved.baselineOffset = boundOffset(saved.baseline);
                saved.wholeBaseline = base->wholeTask;
                saved.resumeBaseline = base->resumeCpu;
            }
            if (!eventsOnly && !request && !saved.baseline && !selection)
                return false;
            if (request)
                saved.view = eventViewToRestore ? std::move(eventViewToRestore) : captureEventView(offset, anchor);
        }
        if (saved.view && saved.view->instances) {
            const auto &sides = saved.view->instances->sides;
            for (size_t side = 0; side < sides.size(); ++side) {
                if (sides[side]) {
                    const auto &position = sides[side]->reading.position;
                    saved.anchors[side] = {anchor(position.row), anchor(position.anchor),
                        anchor(position.rankBoundary ? position.rankBoundary->row : -1)};
                    if (const auto &turn = position.turn)
                        std::transform(turn->edges.cbegin(), turn->edges.cend(), saved.anchors[side].turn.begin(),
                                       [&anchor](const Instance &sample) { return anchor(sample.row); });
                }
            }
            saved.countedOffset = offset(eventCpuStream);
        }
        recentEventQueries.clear();
        recentTaskQueries.clear();
        if (saved.overview) {
            const QSignalBlocker blocker(metric);
            metric->setCurrentIndex(metric->findData(int(Metric::Overview)));
            resultMetric = Metric::Overview;
        }
        reset(saved.request || saved.baseline ? QStringLiteral("Updating range analysis…") : status->text());
        eventReorder = std::move(saved);
        return true;
    }

    static bool shiftInstance(Instance &sample, __int128 shift)
    {
        if (sample.start + shift < INT64_MIN || sample.end + shift > INT64_MAX)
            return false;
        sample.start = int64_t(sample.start + shift);
        sample.end = int64_t(sample.end + shift);
        return true;
    }

    void restoreReorder(const ClockOffset &offset, const EventRow &row)
    {
        auto saved = std::exchange(eventReorder, {});
        if (!saved)
            return;
        const auto rebase = [&offset](std::optional<Selection> &range, std::optional<int64_t> previous) {
            if (!range || !range->clockStream || !previous)
                return;
            if (const auto current = offset(*range->clockStream); current && current != previous) {
                const auto [first, last] = range->interval;
                const auto shift = std::clamp(__int128(*current) - *previous,
                                              __int128(INT64_MIN) - first, __int128(INT64_MAX) - last);
                range->interval = {int64_t(first + shift), int64_t(last + shift)};
            }
        };
        rebase(selection, saved->selectionOffset);
        rebase(saved->request, saved->requestOffset);
        if (saved->overview) {
            restoreOverview(*saved, offset, row);
            return;
        }
        if (saved->request) {
            run(false, saved->request, saved->wholeCurrent ? Scope::Task : Scope::Selection,
                saved->resumeCurrent ? followTimelineCpu : *saved->request->cpu);
        }
        if (saved->baseline) {
            rebase(saved->baseline, saved->baselineOffset);
            QString error;
            const auto mode = Metric(metric->currentData().toInt());
            const auto scanCpu = saved->resumeBaseline ? followTimelineCpu : *saved->baseline->cpu;
            if (auto base = prepare(mode, saved->wholeBaseline ? Scope::Task : Scope::Selection, saved->baseline, scanCpu, error)) {
                eventBaselineRefresh.emplace(BaselineRefresh{std::move(*base), mode});
                scheduleEventBaselineRefresh();
            } else if (!query) {
                setStatus(error);
            }
        }
        restoreReorderedReading(*saved, offset, row, resultMetric, query ? &*query : nullptr,
                                eventBaselineRefresh ? &eventBaselineRefresh->request : nullptr);
    }

    void restoreReorderedReading(Reorder &saved, const ClockOffset &offset, const EventRow &row,
                                 Metric mode, const Query *currentRequest, const Query *baselineRequest = nullptr)
    {
        eventViewToRestore = std::move(saved.view);
        if (eventViewToRestore && eventViewToRestore->instances) {
            auto &sides = eventViewToRestore->instances->sides;
            const auto current = offset(eventCpuStream);
            for (size_t side = 0; side < sides.size(); ++side) {
                if (!sides[side])
                    continue;
                auto &reading = *sides[side];
                auto &position = reading.reading.position;
                position.row = row(saved.anchors[side].selected);
                position.anchor = row(saved.anchors[side].pageStart);
                const auto shift = current && saved.countedOffset ? __int128(*current) - *saved.countedOffset : 0;
                if (auto &boundary = position.rankBoundary; boundary) {
                    boundary->row = row(saved.anchors[side].rankBoundary);
                    if (boundary->row < 0 || !shiftInstance(*boundary, shift))
                        boundary.reset();
                }
                if (auto &selected = position.selectedSample; selected) {
                    selected->row = position.row;
                    if (selected->row < 0 || !shiftInstance(*selected, shift))
                        selected.reset();
                }
                if (auto &turn = position.turn) {
                    for (size_t edge = 0; edge < turn->edges.size(); ++edge) {
                        auto &sample = turn->edges[edge];
                        sample.row = row(saved.anchors[side].turn[edge]);
                        if (!shiftInstance(sample, shift))
                            sample.row = -1;
                    }
                }
                if (const auto window = std::exchange(reading.window, {}); window && current && saved.countedOffset) {
                    const auto [first, last] = *window;
                    if (first + shift >= INT64_MIN && last + shift <= INT64_MAX)
                        reading.window = Interval{int64_t(first + shift), int64_t(last + shift)};
                }
                if (auto &bin = reading.binView) {
                    const auto [first, last] = bin->interval;
                    if (!reading.window || first + shift < INT64_MIN || last + shift > INT64_MAX) {
                        bin.reset();
                    } else {
                        bin->interval = {int64_t(first + shift), int64_t(last + shift)};
                        bin->offset = offset;
                        bin->row = row;
                    }
                }
                const auto *request = side ? baselineRequest : currentRequest;
                reading.pageSearch.reset();
                if (request && reading.window != Interval{request->start, request->end})
                    prepareInstancePageSearch(reading, *request, mode);
            }
        }
    }

    std::optional<int> resumeCpu() const
    {
        return selection && scope->currentData().toInt() == int(Scope::Selection) ? selection->cpu : std::nullopt;
    }

    int activityCpuChoice() const { return resumeCpu() ? selectedResumeCpu : selectedActivityCpu; }

    void syncActivityCpu()
    {
        const QSignalBlocker blocker(activityCpu);
        const auto resume = resumeCpu();
        activityCpu->setItemText(0, resume ? QStringLiteral("Resume CPU %1").arg(*resume) : QStringLiteral("Timeline CPU"));
        activityCpu->setCurrentIndex(std::max(0, activityCpu->findData(activityCpuChoice())));
    }

    void setActivityCpus(int stream, std::vector<int> cpus)
    {
        if (activityCpuStream == stream && cpus == activityCpus)
            return;
        if (activityCpuStream != stream)
            selectedActivityCpu = selectedResumeCpu = followTimelineCpu;
        activityCpuStream = stream;
        activityCpus = std::move(cpus);
        const QSignalBlocker blocker(activityCpu);
        while (activityCpu->count() > 2)
            activityCpu->removeItem(activityCpu->count() - 1);
        for (const int cpu : activityCpus)
            activityCpu->addItem(QStringLiteral("CPU %1").arg(cpu), cpu);
        for (auto *choice : {&selectedActivityCpu, &selectedResumeCpu})
            if (activityCpu->findData(*choice) < 0)
                *choice = followTimelineCpu;
        syncActivityCpu();
    }

    void setEventSources(const std::vector<EventSource> &sources, int selected, std::function<void(int)> select)
    {
        const QSignalBlocker blocker(eventSource);
        selectEventSource = std::move(select);
        eventSource->clear();
        for (const auto &source : sources) {
            eventSource->addItem(source.label, source.stream);
            const auto index = eventSource->count() - 1;
            eventSource->setItemData(index, source.tooltip, Qt::ToolTipRole);
            eventSource->setItemData(index, QVariant::fromValue(source.cpus), Qt::UserRole + 1);
        }
        eventSource->setCurrentIndex(eventSource->findData(selected));
        eventSource->setToolTip(eventSource->currentData(Qt::ToolTipRole).toString());
        eventSource->setEnabled(eventSource->count() > 1);
        eventSource->setVisible(eventsOnly && eventSource->count() > 0);
    }

    void setEventCpus(int stream, const QVector<int> &cpus, bool keepCpu = false)
    {
        if (eventCpuStream == stream && eventCpus == cpus)
            return;
        const auto previous = eventCpuStream == stream || keepCpu ? eventCpu->currentData().toInt() : -1;
        const QSignalBlocker blocker(eventCpu);
        eventCpuStream = stream;
        eventCpus = cpus;
        eventCpu->clear();
        eventCpu->addItem(QStringLiteral("All CPUs"), -1);
        for (const int cpu : eventCpus)
            eventCpu->addItem(QStringLiteral("CPU %1").arg(cpu), cpu);
        eventCpu->setCurrentIndex(std::max(0, eventCpu->findData(previous)));
    }

    void analyzeViewport(std::optional<Metric> preferredMetric)
    {
        const QSignalBlocker scopeBlocker(scope), metricBlocker(metric);
        discardOverview();
        scope->setCurrentIndex(scope->findData(int(Scope::Viewport)));
        if (preferredMetric)
            metric->setCurrentIndex(metric->findData(int(*preferredMetric)));
        run();
    }

    void analyzeEventCpu(int cpu, Scope range)
    {
        const QSignalBlocker scopeBlocker(scope), cpuBlocker(eventCpu);
        scope->setCurrentIndex(scope->findData(int(range)));
        eventCpu->setCurrentIndex(std::max(0, eventCpu->findData(cpu)));
        run();
        focusEventAnalysis();
    }

    void analyzeSelection(Interval interval, const QString &label, std::optional<Metric> preferredMetric,
                          std::optional<int> cpu, std::optional<int> clockStream)
    {
        const QSignalBlocker scopeBlocker(scope), metricBlocker(metric);
        discardOverview();
        const bool useEventCpu = preferredMetric == Metric::Events && cpu.has_value();
        if (useEventCpu) {
            const QSignalBlocker cpuBlocker(eventCpu);
            eventCpu->setCurrentIndex(std::max(0, eventCpu->findData(*cpu)));
        }
        selection = Selection{interval, useEventCpu ? std::nullopt : cpu, clockStream};
        selectedResumeCpu = followTimelineCpu;
        if (const auto index = scope->findData(int(Scope::Selection)); index >= 0)
            scope->setItemText(index, label);
        else
            scope->addItem(label, int(Scope::Selection));
        scope->setCurrentIndex(scope->findData(int(Scope::Selection)));
        if (preferredMetric)
            metric->setCurrentIndex(metric->findData(int(*preferredMetric)));
        run();
        if (eventsOnly && preferredMetric == Metric::Events)
            focusEventAnalysis();
    }

    void focusEventAnalysis()
    {
        if (!analyze->isVisible())
            return;
        analyze->setFocus(Qt::OtherFocusReason);
        focusEventResults = cursor.has_value() || ranking.has_value();
    }

    void createOverviewPage()
    {
        overviewPage = new QScrollArea(results);
        overviewPage->setObjectName(QStringLiteral("funcgraph-analysis-overview"));
        overviewPage->setWidgetResizable(true);
        overviewPage->setFrameShape(QFrame::NoFrame);
        overviewPage->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        results->addWidget(overviewPage);
        auto *content = new QWidget(overviewPage);
        overviewPage->setWidget(content);
        auto *layout = new QGridLayout(content);
        layout->setContentsMargins(2, 4, 2, 4);
        layout->setVerticalSpacing(10);
        layout->setColumnStretch(0, 1);
        for (size_t index = 0; index < overviewRows.size(); ++index) {
            const auto name = metricName(overviewMetrics[index]);
            auto *section = new QWidget(content);
            auto *column = new QVBoxLayout(section);
            column->setContentsMargins(0, 0, 0, 0);
            column->setSpacing(2);
            auto *heading = new QLabel(name, section);
            auto font = heading->font();
            font.setBold(true);
            heading->setFont(font);
            column->addWidget(heading);
            auto *body = new QLabel(section);
            body->setObjectName(QStringLiteral("funcgraph-analysis-overview-result-%1").arg(index));
            body->setWordWrap(true);
            body->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            body->setTextFormat(Qt::PlainText);
            body->setTextInteractionFlags(Qt::TextSelectableByMouse);
            column->addWidget(body);
            auto *open = new QPushButton(QStringLiteral("View groups"), content);
            open->setAccessibleName(QStringLiteral("View %1 groups for this range").arg(name));
            open->setObjectName(QStringLiteral("funcgraph-analysis-overview-open-%1").arg(index));
            layout->addWidget(section, int(index), 0);
            layout->addWidget(open, int(index), 1, Qt::AlignTop);
            overviewRows[index] = {body, open};
            QObject::connect(open, &QPushButton::clicked, content, [this, index] {
                openOverviewGroups(overviewMetrics[index]);
                overviewBack->setFocus(Qt::OtherFocusReason);
            });
        }
        layout->setRowStretch(int(overviewRows.size()), 1);
        clearOverviewRows();
    }

    void clearOverviewRows()
    {
        for (const auto &row : overviewRows) {
            row.body->setText(QStringLiteral("Not analyzed"));
            row.body->setToolTip({});
            row.open->setEnabled(false);
        }
    }

    void runOverview()
    {
        QString error;
        const auto sourceScope = Scope(scope->currentData().toInt());
        auto events = prepare(Metric::Events, sourceScope, selection, -1, error);
        if (!events) {
            setStatus(error);
            return;
        }
        overview.emplace();
        overview->selection = Selection{{events->start, events->end},
            sourceScope == Scope::Selection && selection ? selection->cpu : std::nullopt, events->clockStream};
        overview->previousFilter = search->text();
        for (size_t index = 0; index < overviewMetrics.size(); ++index) {
            auto &item = overview->metrics[index];
            const auto mode = overviewMetrics[index];
            if (mode == Metric::Events) {
                item.request = std::move(events);
            } else {
                prepareOverviewMetric(item, mode, overview->selection, mode == Metric::CpuActivity ? followTimelineCpu : -1);
            }
        }
        publishRanges();
        nextOverviewMetric();
    }

    void prepareOverviewMetric(OverviewMetric &item, Metric mode, const Selection &captured, int cpu)
    {
        QString error;
        item.request = prepare(mode, Scope::Selection, captured, cpu, error);
        if (!item.request)
            item.message = error;
    }

    void restoreOverview(Reorder &saved, const ClockOffset &offset, const EventRow &row)
    {
        auto &state = *saved.overview;
        overview.emplace();
        overview->selection = *saved.request;
        overview->previousFilter = std::move(state.previousFilter);
        overview->reopen = state.drill;
        overview->scrollToRestore = state.scroll;
        for (size_t index = 0; index < overviewMetrics.size(); ++index) {
            auto &item = overview->metrics[index];
            auto &record = state.metrics[index];
            const auto mode = overviewMetrics[index];
            auto captured = overview->selection;
            captured.taskScope = record.scope;
            if (record.resumeCpu)
                captured.cpu = record.cpu;
            prepareOverviewMetric(item, mode, captured, record.resumeCpu ? followTimelineCpu :
                record.cpu.value_or(mode == Metric::CpuActivity ? followTimelineCpu : -1));
            item.view = std::move(record.view);
        }
        if (state.drill) {
            const auto &item = overview->metrics[overviewIndex(*state.drill)];
            restoreReorderedReading(saved, offset, row, *state.drill, item.request ? &*item.request : nullptr);
        }
        publishRanges();
        nextOverviewMetric();
    }

    void refreshOverview()
    {
        const auto &[first, last] = overview->selection.interval;
        const bool finished = overview->next == overviewMetrics.size();
        const auto summary = finished ? QStringLiteral("One time range · %1").arg(durationText(quint64(last) - quint64(first))) :
            QStringLiteral("Analyzing %1… (%2 of %3)").arg(metricName(overviewMetrics[overview->next])).arg(overview->next + 1).arg(overviewMetrics.size());
        setStatus(QStringLiteral("%1 → %2\n%3").arg(timestampText(first), timestampText(last), summary));
        if (const auto &events = overview->metrics.back().request)
            status->setToolTip(events->description);
        for (size_t index = 0; index < overviewRows.size(); ++index) {
            const auto &item = overview->metrics[index];
            auto &row = overviewRows[index];
            row.body->setText(!item.message.isEmpty() ? item.message : index == overview->next ?
                QStringLiteral("Scanning…") : QStringLiteral("Waiting…"));
            row.body->setToolTip(item.request ? item.request->description : QString());
            row.open->setEnabled(overviewReady(index));
        }
    }

    bool overviewReady(size_t index) const
    {
        return overview && index < overview->next && overview->metrics[index].samples > 0;
    }

    void openOverviewGroups(Metric mode)
    {
        const QSignalBlocker blocker(metric);
        if (!overviewReady(overviewIndex(mode))) {
            metric->setCurrentIndex(metric->findData(int(resultMetric)));
            return;
        }
        metric->setCurrentIndex(metric->findData(int(mode)));
        run();
    }

    void rememberOverviewView()
    {
        const auto index = overviewIndex(resultMetric);
        if (!overviewReady(index))
            return;
        auto &saved = overview->metrics[index].view;
        saved = captureGroupView(saved.value_or(GroupView{}));
    }

    GroupView captureGroupView(GroupView view = {}) const
    {
        view.filter = search->text();
        view.category = categoryFilter;
        view.durationChoice = groupDuration->currentIndex();
        view.column = sortColumn;
        view.order = sortOrder;
        if (snapshot && !(ranking && ranking->initial)) {
            const auto *item = table->item(table->currentRow(), 0);
            view.selected = item && item->isSelected() ? recordedName(item) : QString();
            view.selectedColumn = view.selected.isEmpty() ? 0 : table->currentColumn();
            view.visibleSelectedRow.reset();
            if (!view.selected.isEmpty() && table->viewport()->rect().intersects(table->visualItemRect(item)))
                view.visibleSelectedRow = item->row();
            view.scroll = table->verticalScrollBar()->value();
            view.pageStart = !ranking || ranking->move != PageMove::First ? groupPageStart() : std::nullopt;
            view.turn = ranking && (ranking->move == PageMove::Next || ranking->move == PageMove::Previous) ?
                std::optional{ranking->move} : std::nullopt;
        }
        return view;
    }

    void restoreGroupView(const GroupView *saved)
    {
        const QSignalBlocker blocker(search);
        const QSignalBlocker durationBlocker(groupDuration);
        search->setText(saved ? saved->filter : QString());
        groupDuration->setCurrentIndex(saved ? saved->durationChoice : 0);
        categoryFilter = saved ? saved->category : Category{};
        sortColumn = saved ? saved->column : resultMetric == Metric::Events ? 1 : 2;
        sortOrder = saved ? saved->order : Qt::DescendingOrder;
        table->horizontalHeader()->setSortIndicator(sortColumn, sortOrder);
    }

    void nextOverviewMetric()
    {
        auto &next = overview->next;
        while (next < overviewMetrics.size() && !overview->metrics[next].request)
            ++next;
        if (next < overviewMetrics.size()) {
            overview->cursor.emplace(ScanCursor{overview->metrics[next].request->makeScan()});
            resumeOverview();
        } else {
            analyze->setText(QStringLiteral("Analyze"));
        }
        refreshOverview();
        if (next == overviewMetrics.size()) {
            if (const auto scroll = std::exchange(overview->scrollToRestore, {}))
                overviewPage->verticalScrollBar()->setValue(*scroll);
            if (const auto reopen = std::exchange(overview->reopen, {})) {
                auto view = std::exchange(eventViewToRestore, {});
                if (overviewReady(overviewIndex(*reopen))) {
                    openOverviewGroups(*reopen);
                    eventViewToRestore = std::move(view);
                }
            }
        }
    }

    void resumeOverview()
    {
        if (overview->cursor) {
            analyze->setText(QStringLiteral("Cancel"));
            timer.schedule(0);
        }
    }

    static Coverage scanCoverage(Metric mode, const ScanCursor &active)
    {
        if (active.scan.coverage)
            return active.scan.coverage();
        return {mode == Metric::Calls ? QStringLiteral("Elapsed time, including nested calls and waits; not CPU time.") :
            QStringLiteral("Off-CPU phases; totals are clipped to the analysis range.")};
    }

    void advanceOverview()
    {
        const auto mode = overviewMetrics[overview->next];
        auto &item = overview->metrics[overview->next];
        auto &request = *item.request;
        const bool events = mode == Metric::Events;
        if (events && !overview->eventDistributions)
            overview->eventDistributions = std::make_shared<InstanceCache>();
        auto *reading = overview->reopen == mode && eventViewToRestore && eventViewToRestore->instances ?
            &*eventViewToRestore->instances : nullptr;
        GroupCollector collect(overview->groups, overview->categories, mode, nullptr,
                               events ? overview->eventDistributions.get() : nullptr, {request.start, request.end});
        const bool complete = overview->cursor->advance(request, [&](const Sample &source, const Instance &sample) {
            const auto &group = collect.add(source, sample);
            if (reading)
                reading->record(false, source, sample);
            const auto score = events ? group.count : group.total;
            item.total += std::min(sample.duration, std::numeric_limits<quint64>::max() - item.total);
            ++item.samples;
            if (item.samples == 1 || score > item.topValue || (score == item.topValue && source.group < item.top)) {
                item.topValue = score;
                item.top = source.group;
            }
            return false;
        });
        if (!complete) {
            if (const auto percent = overview->cursor->progressPercent())
                overviewRows[overview->next].body->setText(QStringLiteral("Scanning… %1%").arg(*percent));
            timer.schedule(1);
            return;
        }
        const auto coverage = scanCoverage(mode, *overview->cursor);
        request.partial |= coverage.partial;
        const auto count = mode == Metric::Calls ? QStringLiteral("%1 calls") : mode == Metric::Waits ?
            QStringLiteral("%1 wait phases · %2 off-CPU") : mode == Metric::CpuActivity ?
            QStringLiteral("%1 run intervals · %2 scheduled across recorded CPUs") : QStringLiteral("%1 events");
        item.message = item.samples ? count.arg(item.samples) : QStringLiteral("No matching records");
        if (item.samples && (mode == Metric::Waits || mode == Metric::CpuActivity))
            item.message = item.message.arg(durationText(item.total));
        if (item.samples)
            item.message += QStringLiteral(" · Top: %1 (%2)").arg(mode == Metric::Calls ? compactFunctionName(item.top) : item.top,
                events ? QString::number(item.topValue) : durationText(item.topValue));
        if (request.partial)
            item.message += QStringLiteral(" · Partial data");
        item.message += QStringLiteral("\n") + coverage.description;
        const auto groupCount = overview->groups.size();
        if (groupCount > 0 && groupCount <= overviewGroupLimit - overview->cachedGroups) {
            item.cached = CachedGroups{std::move(overview->groups), std::move(overview->categories), coverage.description,
                                       std::move(overview->eventDistributions)};
            overview->cachedGroups += groupCount;
        }
        overview->eventDistributions.reset();
        overview->cursor.reset();
        overview->groups.clear();
        overview->categories.clear();
        ++overview->next;
        nextOverviewMetric();
    }

    void returnToOverview()
    {
        const QSignalBlocker blocker(metric);
        const auto index = overviewIndex(resultMetric);
        if (!overviewReady(index))
            return;
        rememberOverviewView();
        metric->setCurrentIndex(metric->findData(int(Metric::Overview)));
        resultMetric = Metric::Overview;
        reset({}, true, true);
        auto *button = overviewRows[index].open;
        overviewPage->ensureWidgetVisible(button);
        button->setFocus(Qt::OtherFocusReason);
        resumeOverview();
    }

    void advance()
    {
        if (eventBaselineRefresh && (eventBaselineRefresh->cursor || !query ||
            std::tie(eventBaselineRefresh->request.start, eventBaselineRefresh->request.end) != std::tie(query->start, query->end) ||
            !sameAnalysisScope(eventBaselineRefresh->request, *query))) {
            advanceEventBaseline();
            return;
        }
        if (resultMetric == Metric::Overview) {
            advanceOverview();
            return;
        }
        GroupCollector collect(groups, collectingCategories, resultMetric, collectingInstances.get(),
                               resultMetric == Metric::Events ? collectingInstances.get() : nullptr, {query->start, query->end});
        auto *reading = !drillingOverview() && eventViewToRestore && eventViewToRestore->instances ?
            &*eventViewToRestore->instances : nullptr;
        const bool complete = cursor->advance(*query, [&collect, reading](const Sample &source, const Instance &sample) {
            collect.add(source, sample);
            if (reading)
                reading->record(false, source, sample);
            return false;
        });
        if (!complete) {
            if (const auto percent = cursor->progressPercent())
                setStatus(QStringLiteral("Analyzing %1… %2%").arg(query->description).arg(*percent));
            timer.schedule(1);
            return;
        }
        const auto coverage = scanCoverage(resultMetric, *cursor);
        query->partial |= coverage.partial;
        collectingInstances->finish();
        snapshot = Snapshot{std::move(*query), coverage.description, std::move(collectingInstances), std::move(collectingCategories)};
        cursor.reset();
        query.reset();
        if (eventBaselineRefresh) {
            baseline = Baseline{*snapshot, groups, eventBaselineRefresh->metric};
            baseline->snapshot.request = std::move(eventBaselineRefresh->request);
            baseline->snapshot.request.partial |= coverage.partial;
            eventBaselineRefresh.reset();
        }
        rememberRecentQuery();
        showGroupedResults();
    }

    void scheduleEventBaselineRefresh()
    {
        analyze->setText(QStringLiteral("Cancel"));
        setStatus(QStringLiteral("Refreshing comparison baseline…"));
        updateGroupActions();
        timer.schedule(0);
    }

    void advanceEventBaseline()
    {
        auto &work = *eventBaselineRefresh;
        auto &request = work.request;
        if (!work.cursor) {
            work.instances = std::make_shared<InstanceCache>();
            work.cursor.emplace(ScanCursor{request.makeScan()});
        }
        GroupCollector collect(work.groups, work.categories, work.metric, work.instances.get(),
                               work.metric == Metric::Events ? work.instances.get() : nullptr, {request.start, request.end});
        auto *reading = eventViewToRestore && eventViewToRestore->instances ? &*eventViewToRestore->instances : nullptr;
        if (!work.cursor->advance(request, [&collect, reading](const Sample &source, const Instance &sample) {
            collect.add(source, sample);
            if (reading)
                reading->record(true, source, sample);
            return false;
        })) {
            timer.schedule(1);
            return;
        }
        const auto coverage = scanCoverage(work.metric, *work.cursor);
        request.partial |= coverage.partial;
        work.instances->finish();
        baseline = Baseline{{std::move(request), coverage.description, std::move(work.instances), std::move(work.categories)},
                            std::move(work.groups), work.metric};
        eventBaselineRefresh.reset();
        if (query) {
            setStatus(QStringLiteral("Analyzing %1…").arg(query->description));
            timer.schedule(0);
        } else {
            analyze->setText(QStringLiteral("Analyze"));
            setStatus(QStringLiteral("Click Analyze to capture the selected time range."));
            updateGroupActions();
        }
        publishRanges();
    }

    std::optional<QueryKey> recentQueryKey(const Query &request) const
    {
        if (kind != PanelKind::Workspace || overview)
            return {};
        const auto interval = Interval{request.start, request.end};
        if (resultMetric == Metric::Events && eventCpuStream >= 0)
            return QueryKey{resultMetric, interval, {eventCpuStream, -1, request.comparisonCpu, -1}};
        if ((resultMetric == Metric::Calls || resultMetric == Metric::Waits) && request.taskScope)
            return QueryKey{resultMetric, interval, *request.taskScope};
        return {};
    }

    CachedQuery *currentRecentTaskQuery()
    {
        if (!snapshot)
            return nullptr;
        const auto found = std::find_if(recentTaskQueries.begin(), recentTaskQueries.end(), [&](const auto &saved) {
            return saved.result.instances == snapshot->instances;
        });
        return found != recentTaskQueries.end() ? &*found : nullptr;
    }

    void rememberRecentTaskView()
    {
        if (ranking || comparing())
            return;
        if (auto *saved = currentRecentTaskQuery())
            saved->view = captureGroupView();
    }

    bool restoreRecentQuery()
    {
        const auto key = recentQueryKey(*query);
        if (!key)
            return false;
        auto &recent = resultMetric == Metric::Events ? recentEventQueries : recentTaskQueries;
        const auto found = std::find_if(recent.begin(), recent.end(), [&](const auto &saved) {
            return saved.key == *key;
        });
        if (found == recent.end())
            return false;
        std::rotate(recent.begin(), found, found + 1);
        const auto &saved = recent.front();
        query->partial |= saved.partial;
        groups = saved.result.groups;
        snapshot = Snapshot{std::move(*query), saved.result.units, saved.result.instances, saved.result.categories};
        query.reset();
        analyze->setText(QStringLiteral("Cancel"));
        showGroupedResults(saved.view && !comparing() ? &*saved.view : nullptr);
        return true;
    }

    void rememberRecentQuery()
    {
        if (groups.size() > recentQueryGroupLimit)
            return;
        const auto &current = *snapshot;
        const auto key = recentQueryKey(current.request);
        if (!key)
            return;
        auto &recent = resultMetric == Metric::Events ? recentEventQueries : recentTaskQueries;
        if (recent.size() == recentQueryLimit)
            recent.pop_back();
        recent.insert(recent.begin(), {*key, current.request.partial, {groups, current.categories, current.units, current.instances}, {}});
    }

    void showGroupedResults(const GroupView *saved = nullptr)
    {
        configureColumns(resultMetric, comparing());
        if (eventViewToRestore) {
            if (eventViewToRestore->compared != comparing()) {
                eventViewToRestore->groups.column = sortColumn;
                eventViewToRestore->groups.order = sortOrder;
            }
            saved = &eventViewToRestore->groups;
        }
        if (drillingOverview()) {
            const auto &view = overview->metrics[overviewIndex(resultMetric)].view;
            saved = view ? &*view : nullptr;
        }
        if (saved)
            restoreGroupView(saved);
        refreshCategories();
        startRanking(true, 0, PageMove::First, {}, saved);
        publishRanges();
    }

    using GroupIterator = Groups::const_iterator;

    struct Snapshot {
        Query request;
        QString units;
        std::shared_ptr<InstanceCache> instances;
        Categories categories;
    };

    struct Baseline {
        Snapshot snapshot;
        Groups groups;
        Metric metric;
    };

    struct BaselineRefresh {
        Query request;
        Metric metric;
        std::optional<ScanCursor> cursor = {};
        Groups groups = {};
        Categories categories = {};
        std::shared_ptr<InstanceCache> instances = {};
    };

    static bool sameAnalysisScope(const Query &base, const Query &current)
    {
        if (base.comparisonCpu != current.comparisonCpu || base.taskScope.has_value() != current.taskScope.has_value())
            return false;
        if (!base.taskScope)
            return true;
        const auto &left = *base.taskScope;
        const auto &right = *current.taskScope;
        return std::tie(left.stream, left.pid, left.cpu, left.depth) == std::tie(right.stream, right.pid, right.cpu, right.depth);
    }

    bool comparing() const
    {
        if (!snapshot || !baseline || baseline->metric != resultMetric)
            return false;
        const auto &base = baseline->snapshot.request;
        const auto &current = snapshot->request;
        return sameAnalysisScope(base, current) && (base.start != current.start || base.end != current.end);
    }

    void updateCategoryTooltip()
    {
        category->setToolTip(QStringLiteral("%1 · Filter result groups without changing the analyzed range or rereading the trace.")
            .arg(category->currentText()));
    }

    void refreshCategories()
    {
        const QSignalBlocker blocker(category);
        category->setVisible(categoryMetric != Metric::Calls && categoryMetric != Metric::Overview);
        const auto dimension = categoryMetric == Metric::CpuActivity ? QStringLiteral("CPUs") :
            categoryMetric == Metric::Waits ? QStringLiteral("phases") : QStringLiteral("subsystems");
        category->setAccessibleName(QStringLiteral("Filter groups by %1").arg(dimension));
        category->clear();
        category->addItem(QStringLiteral("All %1").arg(dimension));
        categoryOptions.assign(1, Category{});
        if (snapshot) {
            auto options = snapshot->categories;
            if (comparing())
                options.insert(baseline->snapshot.categories.cbegin(), baseline->snapshot.categories.cend());
            int selected = 0;
            for (const auto &option : options) {
                if (option == categoryFilter)
                    selected = category->count();
                const auto label = categoryLabel(option);
                category->addItem(label);
                category->setItemData(category->count() - 1, label, Qt::ToolTipRole);
                categoryOptions.push_back(option);
            }
            category->setCurrentIndex(selected);
            categoryFilter = categoryOptions[selected];
        }
        category->setEnabled(category->count() > 1);
        updateCategoryTooltip();
    }

    static quint64 span(const Query &request)
    {
        return quint64(request.end) - quint64(request.start);
    }

    bool canNormalize() const
    {
        return comparing() && baseline->snapshot.request.end > baseline->snapshot.request.start &&
                             snapshot->request.end > snapshot->request.start;
    }

    static QString timeRange(const Query &request)
    {
        return QStringLiteral("%1 → %2").arg(timestampText(request.start), timestampText(request.end));
    }

    void setStatus(QString message)
    {
        summary->showRanges(false);
        if (baseline && !comparing()) {
            if (!message.isEmpty())
                message += QStringLiteral(" · ");
            message += QStringLiteral("Baseline pinned: %1. ").arg(timeRange(baseline->snapshot.request));
            const auto &base = baseline->snapshot.request;
            message += snapshot && !sameAnalysisScope(base, snapshot->request) ?
                (base.taskScope ? QStringLiteral("Match the baseline’s CPU and depth filters to compare.") :
                                  QStringLiteral("Match the baseline’s CPU scope to compare.")) :
                QStringLiteral("Analyze a different range to compare.");
        }
        status->setText(message);
        status->setToolTip({});
    }

    void toggleBaseline()
    {
        if (query || ranking)
            return;
        if (closedInstanceScroll || deferredEventInstances)
            closeInstances();
        const auto *recent = comparing() ? currentRecentTaskQuery() : nullptr;
        const auto *saved = recent && recent->view ? &*recent->view : nullptr;
        groupWindows.clear();
        if (baseline)
            baseline.reset();
        else if (snapshot)
            baseline = Baseline{*snapshot, groups, resultMetric};
        publishRanges();

        if (snapshot) {
            configureColumns(resultMetric, comparing());
            if (saved)
                restoreGroupView(saved);
            refreshCategories();
            startRanking(false, 0, PageMove::First, {}, saved);
        } else {
            setStatus(QStringLiteral("Click Analyze to capture the selected time range."));
            updateGroupActions();
        }
    }

    std::optional<Interval> currentInterval() const
    {
        if (snapshot)
            return Interval{snapshot->request.start, snapshot->request.end};
        if (overview)
            return overview->selection.interval;
        return {};
    }

    std::optional<int> currentClockStream() const
    {
        if (snapshot)
            return snapshot->request.clockStream;
        if (overview)
            return overview->selection.clockStream;
        return {};
    }

    std::optional<Interval> callTreeInterval() const
    {
        if (eventsOnly || !snapshot || !snapshot->request.taskScope || !canOpenCallTree ||
                !canOpenCallTree(*snapshot->request.taskScope))
            return {};
        return Interval{snapshot->request.start, snapshot->request.end};
    }

    void setCallTreeNavigation(CanOpenCallTree available, OpenCallTree open)
    {
        canOpenCallTree = std::move(available);
        openCallTree = std::move(open);
        if (!callTreeRange) {
            callTreeRange = new QPushButton(QStringLiteral("Call Tree"), groupPage);
            callTreeRange->setObjectName(QStringLiteral("funcgraph-analysis-call-tree-range"));
            callTreeRange->setAccessibleName(QStringLiteral("Open analysis range in Call Tree"));
            callTreeRange->setToolTip(QStringLiteral("Show the full call hierarchy for the current result's task and time range."));
            summary->addAction(callTreeRange);
            QObject::connect(callTreeRange, &QPushButton::clicked, groupPage, [this] {
                if (const auto interval = callTreeInterval(); interval && openCallTree)
                    openCallTree(*interval, currentClockStream(), callTreeRange);
            });
        }
        updateCallTreeAction();
    }

    void updateCallTreeAction() const
    {
        if (callTreeRange)
            callTreeRange->setVisible(openCallTree && callTreeInterval().has_value());
    }

    void publishRanges() const
    {
        const auto current = currentInterval();
        if (browseRange)
            browseRange->setVisible(current.has_value());
        updateCallTreeAction();
        if (!rangesChanged)
            return;
        Ranges ranges;
        if (baseline)
            ranges.baseline = {baseline->snapshot.request.start, baseline->snapshot.request.end};
        ranges.current = current;
        if (const auto *bin = pages->currentWidget() != groupPage ? instanceBin() : nullptr)
            ranges.eventBin = bin->interval;
        rangesChanged(ranges);
    }

    struct GroupWindow {
        std::vector<RankedGroup> entries;
        qsizetype offset, total, matches;
    };

    struct ComparisonFormat {
        quint64 baseSpan = 1, currentSpan = 1;
        bool normalized = false;
    };

    struct Ranking {
        GroupIterator next, baseNext;
        QString needle, selected;
        Category category;
        std::vector<RankedGroup> top;
        qsizetype total = 0, matches = 0;
        bool initial, compare;
        ComparisonFormat format;
        std::optional<int> scroll, visibleSelectedRow;
        PageMove move = PageMove::First;
        std::optional<PageMove> turn;
        std::optional<RankedGroup> boundary;
        qsizetype eligible = 0;
        quint64 minimumLongest = 0;
        bool exactName = false;
        int selectedColumn = 0;
        std::vector<RankedGroup> predecessors;
    };

    std::optional<QString> groupPageStart() const
    {
        const auto *first = table->item(0, 0);
        return first ? std::optional(recordedName(first)) : std::nullopt;
    }

    void updateGroupPager(qsizetype offset, qsizetype matches)
    {
        groupOffset = offset;
        groupPager->showRange(offset, table->rowCount(), matches);
    }

    void changeGroupPage(PageMove move)
    {
        if (!snapshot || query || ranking || table->rowCount() == 0)
            return;
        const auto *boundary = table->item(move == PageMove::Previous ? 0 : table->rowCount() - 1, 0);
        if (boundary)
            startRanking(false, 0, move, recordedName(boundary));
    }

    ComparisonFormat comparisonFormat() const
    {
        if (!canNormalize() || !comparisonUnits->currentData().toBool())
            return {};
        return {span(baseline->snapshot.request), span(snapshot->request), true};
    }

    void changeComparisonUnits()
    {
        if (!comparing() || (ranking && ranking->initial))
            return;
        if (ranking || (sortColumn == 3 && span(baseline->snapshot.request) != span(snapshot->request))) {
            startRanking(false);
            return;
        }
        const auto format = comparisonFormat();
        const auto lookup = [](const Groups &source, const QString &name) -> const Group * {
            const auto group = source.constFind(name);
            return group == source.cend() ? nullptr : &group.value();
        };
        const QSignalBlocker blocker(table);
        const int scroll = table->verticalScrollBar()->value();
        table->setUpdatesEnabled(false);
        table->beginPage(resultMetric, true, format.normalized);
        for (int row = 0; row < table->rowCount(); ++row) {
            const auto name = recordedName(table->item(row, 0));
            formatComparisonRow(row, {&name, lookup(groups, name), lookup(baseline->groups, name)}, format);
        }
        table->finishPage();
        showComparisonStatus(format);
        table->verticalScrollBar()->setValue(scroll);
        table->setUpdatesEnabled(true);
    }

    void startRanking(bool initial, int delay = 0, PageMove move = PageMove::First, std::optional<QString> boundary = {},
                      const GroupView *saved = nullptr)
    {
        const auto *item = table->item(table->currentRow(), 0);
        const bool compare = comparing();
        if (move == PageMove::First)
            groupWindows.clear();
        ranking = Ranking{groups.cbegin(), compare ? baseline->groups.cbegin() : GroupIterator{}, search->text().trimmed(),
            item && item->isSelected() ? recordedName(item) : QString(), categoryFilter, {}, 0, 0, initial, compare};
        if (compare && item && item->isSelected())
            ranking->selectedColumn = table->currentColumn();
        if (resultMetric == Metric::Calls && ranking->needle.size() > 1 && ranking->needle.startsWith(QLatin1Char('='))) {
            ranking->exactName = true;
            ranking->needle.remove(0, 1);
        }
        if (resultMetric != Metric::Events)
            ranking->minimumLongest = groupDuration->currentData().toULongLong();
        ranking->format = comparisonFormat();
        if (saved) {
            ranking->selected = saved->selected;
            ranking->selectedColumn = compare ? saved->selectedColumn : 0;
            ranking->visibleSelectedRow = saved->visibleSelectedRow;
            ranking->scroll = saved->scroll;
            ranking->turn = saved->turn;
            std::array anchors{&saved->selected, saved->pageStart ? &*saved->pageStart : nullptr};
            if (saved->turn)
                std::swap(anchors[0], anchors[1]);
            for (const auto *name : anchors) {
                if (name && !name->isEmpty() && (ranking->boundary = matchingRankBoundary(*name, *ranking))) {
                    move = PageMove::Restore;
                    break;
                }
            }
        }
        if (move == PageMove::Next || move == PageMove::Previous) {
            ranking->selected.clear();
            ranking->scroll = 0;
            if (showCachedGroupPage(move))
                return;
        }
        if (boundary)
            ranking->boundary = matchingRankBoundary(*boundary, *ranking);
        if (ranking->boundary) {
            ranking->move = move;
            if (move == PageMove::Restore)
                ranking->predecessors.reserve(groupPredecessorLimit(*ranking));
        }
        ranking->top.reserve(groupRankLimit(*ranking));
        if (initial) {
            category->setEnabled(false);
            groupDuration->setEnabled(false);
        }
        table->setEnabled(false);
        updateGroupActions();
        if (!initial)
            setStatus(QStringLiteral("Ranking groups…"));
        rankTimer.schedule(delay);
    }

    static int groupRankLimit(const Ranking &work)
    {
        if (work.move == PageMove::Next || work.move == PageMove::Previous)
            return nearbyGroupLimit;
        return work.move == PageMove::Restore && work.turn == PageMove::Next ? 2 * shownLimit : shownLimit;
    }

    static int groupPredecessorLimit(const Ranking &work)
    {
        return work.turn == PageMove::Previous ? 2 * shownLimit - 1 : shownLimit - 1;
    }

    bool showCachedGroupPage(PageMove move)
    {
        const bool backwards = move == PageMove::Previous;
        const qsizetype offset = backwards ? std::max<qsizetype>(0, groupOffset - shownLimit) : groupOffset + table->rowCount();
        for (auto window = groupWindows.crbegin(); window != groupWindows.crend(); ++window) {
            const qsizetype end = backwards ? groupOffset : std::min(window->matches, offset + shownLimit);
            if (offset >= window->offset && end > offset && end - window->offset <= qsizetype(window->entries.size())) {
                publishRanking(*window, offset, int(end - offset));
                return true;
            }
        }
        return false;
    }

    quint64 comparisonValue(const Group *group) const
    {
        return !group ? 0 : resultMetric == Metric::Events ? group->count : group->total;
    }

    bool validDelta(const RankedGroup &group) const
    {
        return resultMetric == Metric::Events || (comparisonValue(group.base) != std::numeric_limits<quint64>::max() &&
            comparisonValue(group.current) != std::numeric_limits<quint64>::max());
    }

    Delta comparisonDelta(const RankedGroup &group, const ComparisonFormat &format) const
    {
        return Delta::between(WideTotal(comparisonValue(group.base)) * format.currentSpan,
                              WideTotal(comparisonValue(group.current)) * format.baseSpan);
    }

    bool ranksAhead(const RankedGroup &left, const RankedGroup &right) const
    {
        if (sortColumn == 0) {
            const auto &leftLabel = (left.current ? left.current : left.base)->label(*left.name);
            const auto &rightLabel = (right.current ? right.current : right.base)->label(*right.name);
            if (const auto order = leftLabel.compare(rightLabel); order != 0)
                return sortOrder == Qt::AscendingOrder ? order < 0 : order > 0;
            return sortOrder == Qt::AscendingOrder ? *left.name < *right.name : *right.name < *left.name;
        }
        const auto order = [this, &left, &right](const auto &first, const auto &second) {
            if (!(first < second) && !(second < first))
                return *left.name < *right.name;
            return sortOrder == Qt::AscendingOrder ? first < second : second < first;
        };
        if (ranking->compare) {
            if (sortColumn == 3) {
                const bool leftValid = validDelta(left), rightValid = validDelta(right);
                if (leftValid != rightValid)
                    return leftValid;
                return leftValid ? order(left.change, right.change) : *left.name < *right.name;
            }
            return order(comparisonValue(sortColumn == 1 ? left.base : left.current),
                         comparisonValue(sortColumn == 1 ? right.base : right.current));
        }
        const auto value = [this](const Group &group) {
            return sortColumn == 1 ? group.count : sortColumn == 2 ? group.total : group.longest;
        };
        return order(value(*left.current), value(*right.current));
    }

    RankedGroup rankEntry(GroupIterator entry, bool baseOnly, const Ranking &work) const
    {
        RankedGroup candidate{&entry.key(), baseOnly ? nullptr : &entry.value(), baseOnly ? &entry.value() : nullptr};
        if (work.compare && !baseOnly) {
            const auto other = baseline->groups.constFind(entry.key());
            if (other != baseline->groups.cend())
                candidate.base = &other.value();
        }
        if (work.compare && sortColumn == 3)
            candidate.change = comparisonDelta(candidate, work.format);
        return candidate;
    }

    std::optional<RankedGroup> matchingRankEntry(GroupIterator entry, bool baseOnly, const Ranking &work) const
    {
        if (work.category.index() != 0 && work.category != entry.value().category)
            return {};
        if (work.exactName ? entry.key() != work.needle :
            !work.needle.isEmpty() && !entry.key().contains(work.needle, Qt::CaseInsensitive))
            return {};
        const auto candidate = rankEntry(entry, baseOnly, work);
        if (work.minimumLongest && qualifyingGroup(candidate, work.minimumLongest) == nullptr)
            return {};
        return candidate;
    }

    std::optional<RankedGroup> matchingRankBoundary(const QString &name, const Ranking &work) const
    {
        const auto current = groups.constFind(name);
        if (current != groups.cend())
            return matchingRankEntry(current, false, work);
        if (work.compare) {
            const auto base = baseline->groups.constFind(name);
            if (base != baseline->groups.cend())
                return matchingRankEntry(base, true, work);
        }
        return {};
    }

    template<class Order>
    static void retainRankedGroup(std::vector<RankedGroup> &heap, const RankedGroup &candidate, size_t limit, const Order &before)
    {
        if (heap.size() < limit) {
            heap.push_back(candidate);
            std::push_heap(heap.begin(), heap.end(), before);
        } else if (before(candidate, heap.front())) {
            std::pop_heap(heap.begin(), heap.end(), before);
            heap.back() = candidate;
            std::push_heap(heap.begin(), heap.end(), before);
        }
    }

    void advanceRanking()
    {
        auto &work = *ranking;
        const bool reverse = work.move == PageMove::Previous;
        const bool restore = work.move == PageMove::Restore;
        const int limit = groupRankLimit(work);
        const int predecessorLimit = groupPredecessorLimit(work);
        const auto before = [this, reverse](const RankedGroup &left, const RankedGroup &right) {
            return reverse ? ranksAhead(right, left) : ranksAhead(left, right);
        };
        const auto nearerPredecessor = [this](const RankedGroup &left, const RankedGroup &right) {
            return ranksAhead(right, left);
        };
        const auto hasNext = [this, &work] {
            return work.next != groups.cend() || (work.compare && work.baseNext != baseline->groups.cend());
        };
        QElapsedTimer budget;
        budget.start();
        while (hasNext()) {
            for (int scanned = 0; scanned < 256 && hasNext(); ++scanned) {
                const bool baseOnly = work.next == groups.cend();
                const auto entry = baseOnly ? work.baseNext++ : work.next++;
                if (baseOnly && groups.contains(entry.key()))
                    continue;
                ++work.total;
                const auto candidate = matchingRankEntry(entry, baseOnly, work);
                if (!candidate)
                    continue;
                ++work.matches;
                if (work.boundary && !before(*work.boundary, *candidate) && !(restore && candidate->name == work.boundary->name)) {
                    if (restore)
                        retainRankedGroup(work.predecessors, *candidate, predecessorLimit, nearerPredecessor);
                    continue;
                }
                ++work.eligible;
                retainRankedGroup(work.top, *candidate, limit, before);
            }
            if (hasNext() && budget.hasExpired(5)) {
                rankTimer.schedule(1);
                return;
            }
        }
        std::sort_heap(work.top.begin(), work.top.end(), before);
        if (reverse)
            std::reverse(work.top.begin(), work.top.end());
        qsizetype start = reverse ? work.eligible - qsizetype(work.top.size()) : work.matches - work.eligible;
        if (restore) {
            auto page = start - start % shownLimit;
            if (work.turn == PageMove::Next && page + shownLimit < work.matches) {
                page += shownLimit;
            } else if (work.turn == PageMove::Previous && page > 0) {
                page -= shownLimit;
            } else {
                work.turn.reset();
            }
            if (work.turn) {
                work.selected.clear();
                work.scroll = 0;
            }
            if (page < start) {
                std::sort_heap(work.predecessors.begin(), work.predecessors.end(), nearerPredecessor);
                work.predecessors.resize(start - page);
                work.top.insert(work.top.begin(), work.predecessors.rbegin(), work.predecessors.rend());
            } else if (page > start) {
                work.top.erase(work.top.begin(), work.top.begin() + (page - start));
            }
            work.top.resize(std::min<size_t>(shownLimit, work.top.size()));
            start = page;
        }
        const auto stored = int(work.top.size());
        const int shown = std::min(stored, shownLimit);
        const auto offset = reverse ? work.eligible - shown : start;
        GroupWindow window{std::move(work.top), start, work.total, work.matches};
        if (window.matches > shownLimit) {
            if (groupWindows.size() == groupWindowLimit)
                groupWindows.erase(groupWindows.begin());
            groupWindows.push_back(std::move(window));
            publishRanking(groupWindows.back(), offset, shown);
        } else {
            publishRanking(window, offset, shown);
        }
    }

    long double normalizedValue(WideTotal numerator, long double denominator) const
    {
        return static_cast<long double>(numerator) / denominator * (resultMetric == Metric::Events ? 1e9L : 100.L);
    }

    QString normalizedText(double value, bool change) const
    {
        const auto units = resultMetric == Metric::Events ? QStringLiteral("/s") : change ? QStringLiteral(" pp") : QStringLiteral("%");
        return QString::number(value, 'g', 6) + units;
    }

    QTableWidgetItem *comparisonItem(const Group *group, quint64 elapsed, bool normalized, bool fromBaseline) const
    {
        if (!group) {
            auto *item = new NumberItem(QStringLiteral("—"), 0);
            item->setToolTip(QStringLiteral("No matching records in this range."));
            return item;
        }
        const auto label = fromBaseline ? QStringLiteral("Baseline") : QStringLiteral("Current");
        const auto hint = resultMetric == Metric::Events ? QStringLiteral("%1: Double-click to open the first event.").arg(label) :
            QStringLiteral("%1: Double-click to show the longest interval.").arg(label);
        const auto value = comparisonValue(group);
        const auto saturated = resultMetric != Metric::Events && value == std::numeric_limits<quint64>::max();
        const auto prefix = saturated ? QStringLiteral("≥") : QString();
        if (normalized) {
            const double rate = normalizedValue(value, elapsed);
            auto *item = new NumberItem(prefix + normalizedText(rate, false), rate);
            const auto detail = resultMetric == Metric::Events ? QStringLiteral("%1 recorded events").arg(value) :
                QStringLiteral("%1 total · %2 intervals · Longest %3").arg(prefix + durationText(value)).arg(group->count).arg(durationText(group->longest));
            item->setToolTip(detail + QLatin1Char('\n') + hint);
            return item;
        }
        if (resultMetric == Metric::Events) {
            auto *item = new NumberItem(QString::number(value), value);
            item->setToolTip(hint);
            return item;
        }
        auto *item = new NumberItem(prefix + durationText(value), value);
        item->setToolTip(QStringLiteral("%1 intervals · Longest %2\n%3").arg(group->count).arg(durationText(group->longest), hint));
        return item;
    }

    QTableWidgetItem *changeItem(const RankedGroup &group, const ComparisonFormat &format) const
    {
        if (!validDelta(group)) {
            auto *item = new NumberItem(QStringLiteral("—"), 0);
            item->setToolTip(QStringLiteral("The exact change is unavailable because a total overflowed."));
            return item;
        }
        const auto change = comparisonDelta(group, format);
        const auto prefix = change.negative ? QStringLiteral("−") : change.magnitude ? QStringLiteral("+") : QString();
        if (format.normalized) {
            const double amount = normalizedValue(change.magnitude, static_cast<long double>(format.baseSpan) * format.currentSpan);
            return new NumberItem(prefix + normalizedText(amount, true), change.negative ? -amount : amount);
        }
        const auto magnitude = quint64(change.magnitude);
        const auto amount = resultMetric == Metric::Events ? QString::number(magnitude) : durationText(magnitude);
        return new NumberItem(prefix + amount, magnitude);
    }

    void formatComparisonRow(int row, const RankedGroup &entry, const ComparisonFormat &format)
    {
        table->setNumber(row, baselineResultColumn, comparisonItem(entry.base, format.baseSpan, format.normalized, true));
        table->setNumber(row, currentResultColumn, comparisonItem(entry.current, format.currentSpan, format.normalized, false));
        table->setNumber(row, 3, changeItem(entry, format));
    }

    void showComparisonStatus(const ComparisonFormat &format)
    {
        const auto &current = *snapshot;
        const auto &base = baseline->snapshot;
        const auto baseSpan = span(base.request), currentSpan = span(current.request);
        const auto missing = (base.request.partial || current.request.partial) ? QStringLiteral(" · partial data") : QString();
        const auto explanation = format.normalized ? (resultMetric == Metric::Events ?
            QStringLiteral("Recorded events per second.") : resultMetric == Metric::Calls ?
            QStringLiteral("Call time / range length; inclusive, not CPU usage. Change in pp.") :
            QStringLiteral("Recorded time / range length. Change in percentage points.")) : !canNormalize() ?
            QStringLiteral("Per elapsed time requires two nonzero ranges.") : baseSpan != currentSpan ?
            QStringLiteral("Different range lengths; change uses raw totals.") : QStringLiteral("Change = current − baseline.");
        const auto values = QStringLiteral("%1%2 · %3").arg(groupCountSummary, missing, explanation);
        if (fitBaselineRange) {
            const auto updateRangeButton = [](QToolButton *button, const QString &name, const Snapshot &side, quint64 elapsed) {
                button->setText(QStringLiteral("%1 · %2").arg(name, durationText(elapsed)));
                button->setAccessibleName(QStringLiteral("Zoom to %1 range").arg(name.toLower()));
                button->setToolTip(QStringLiteral("Zoom to %1 range\n%2 s\n%3\n%4")
                    .arg(name.toLower(), timeRange(side.request), side.request.description, side.units));
            };
            updateRangeButton(fitBaselineRange, QStringLiteral("Baseline"), base, baseSpan);
            updateRangeButton(fitCurrentRange, QStringLiteral("Current"), current, currentSpan);
            status->setText(values);
            summary->showRanges(true);
        } else {
            status->setText(QStringLiteral("Baseline %1 (%2) · Current %3 (%4)\n%5")
                .arg(timeRange(base.request), durationText(baseSpan), timeRange(current.request), durationText(currentSpan), values));
        }
        status->setToolTip(QStringLiteral("Baseline: %1\n%2\nCurrent: %3\n%4")
            .arg(base.request.description, base.units, current.request.description, current.units));
    }

    void publishRanking(const GroupWindow &window, qsizetype offset, int shown)
    {
        const auto &work = *ranking;
        int selected = 0;
        int selectedColumn = 0;
        bool revealSelection = false;
        const QSignalBlocker blocker(table);
        table->setUpdatesEnabled(false);
        table->beginPage(resultMetric, work.compare, work.format.normalized);
        table->setRowCount(shown);
        for (int index = 0; index < shown; ++index) {
            const auto &entry = window.entries[size_t(offset - window.offset + index)];
            const auto &name = *entry.name;
            const auto &group = *qualifyingGroup(entry, work.minimumLongest);
            if (name == work.selected) {
                selected = index;
                selectedColumn = work.selectedColumn;
                revealSelection = work.visibleSelectedRow && *work.visibleSelectedRow != index;
            }
            const auto &label = group.label(name);
            auto *item = new QTableWidgetItem(label);
            if (label != name)
                item->setData(rawNameRole, name);
            item->setData(rowRole, qlonglong(group.row));
            item->setData(startRole, qlonglong(group.interval.first));
            item->setData(endRole, qlonglong(group.interval.second));
            item->setData(baselineRole, &group == entry.base);
            item->setToolTip(work.minimumLongest && entry.current && &group == entry.base ?
                QStringLiteral("%1\nOnly Baseline meets the longest-interval filter.").arg(name) : name);
            table->setItem(index, 0, item);
            if (work.compare) {
                formatComparisonRow(index, entry, work.format);
                continue;
            }
            table->setNumber(index, 1, new NumberItem(QString::number(group.count), group.count));
            if (resultMetric != Metric::Events) {
                const auto total = durationText(group.total);
                table->setNumber(index, 2, new NumberItem(group.total == std::numeric_limits<quint64>::max() ? QStringLiteral("≥") + total : total, group.total));
                table->setNumber(index, 3, new NumberItem(durationText(group.longest), group.longest));
            }
        }
        table->finishPage();
        const auto empty = resultMetric == Metric::Events ? QStringLiteral("No recorded events") : QStringLiteral("No matching intervals");
        groupCountSummary = !window.total ? empty : work.needle.isEmpty() && work.category.index() == 0 && !work.minimumLongest ?
            QStringLiteral("%1 of %2 groups").arg(shown).arg(window.total) : window.matches == 0 ?
            QStringLiteral("No groups match the filter (%1 total)").arg(window.total) :
            QStringLiteral("%1 shown · %2 of %3 groups match").arg(shown).arg(window.matches).arg(window.total);
        const auto &current = *snapshot;
        if (work.compare) {
            showComparisonStatus(work.format);
        } else {
            setStatus(QStringLiteral("%1 · %2%3. %4").arg(current.request.description, groupCountSummary,
                current.request.partial ? QStringLiteral(" · partial data") : QString(), current.units));
        }
        search->setEnabled(window.total > 0);
        category->setEnabled(category->count() > 1);
        groupDuration->setEnabled(window.total > 0);
        const auto scroll = work.scroll;
        const auto matches = window.matches;
        ranking.reset();
        analyze->setText(QStringLiteral("Analyze"));
        table->setEnabled(true);
        table->setUpdatesEnabled(true);
        if (shown)
            table->setCurrentCell(selected, selectedColumn, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        if (scroll)
            table->verticalScrollBar()->setValue(*scroll);
        if (revealSelection)
            table->scrollToItem(table->item(selected, 0), QAbstractItemView::EnsureVisible);
        updateGroupPager(offset, matches);
        updateGroupActions();
        if (auto reading = std::exchange(eventViewToRestore, {}); reading && reading->instances)
            finishEventInstanceReorder(std::move(*reading->instances));
        if (std::exchange(focusEventResults, false) && shown && table->isVisible() && analyze->hasFocus())
            table->setFocus(Qt::OtherFocusReason);
    }

    struct GroupTarget { QString name; const Group *group; bool baseline; };

    std::optional<GroupTarget> selectedGroup(int column) const
    {
        const auto *item = table->item(table->currentRow(), 0);
        if (!snapshot || query || ranking || !item || !item->isSelected())
            return {};
        const bool compare = comparing();
        const bool useBaseline = compare && (column == baselineResultColumn ||
            (column != currentResultColumn && item->data(baselineRole).toBool()));
        const auto &source = sideGroups(useBaseline);
        auto name = recordedName(item);
        const auto group = source.constFind(name);
        if (group == source.cend())
            return {};
        return GroupTarget{std::move(name), &group.value(), useBaseline};
    }

    void updateGroupActions()
    {
        const bool selected = selectedGroup(table->currentColumn()).has_value();
        showLongest->setEnabled(selected);
        browse->setEnabled(selected);
        baselineButton->setEnabled(!query && !ranking && !eventBaselineRefresh && (baseline || snapshot));
        baselineButton->setText(baseline ? QStringLiteral("Clear baseline") : QStringLiteral("Pin as baseline"));
        baselineButton->setToolTip(baseline ? QStringLiteral("Clear pinned range: %1").arg(baseline->snapshot.request.description) :
            QStringLiteral("Keep these results as the baseline, then analyze a different range."));
        const bool compare = comparing(), available = canNormalize();
        comparisonUnits->setVisible(compare);
        comparisonUnits->setEnabled(available && !(ranking && ranking->initial));
        comparisonUnits->setToolTip(available ? QStringLiteral("Compare raw totals or divide each side by its own range length.") :
            QStringLiteral("Both time ranges must have a nonzero length."));
        if (compare && !available) {
            const QSignalBlocker blocker(comparisonUnits);
            comparisonUnits->setCurrentIndex(0);
        }
    }

    void createInstancesPage()
    {
        instancePage = new QWidget(pages);
        instancePage->setObjectName(QStringLiteral("funcgraph-analysis-instance-page"));
        pages->addWidget(instancePage);
        auto *layout = new QVBoxLayout(instancePage);
        auto *toolbar = new AnalysisToolbar(instancePage);
        auto *left = new QHBoxLayout(toolbar->scopeControls);
        auto *filters = new QHBoxLayout(toolbar->filterControls);
        auto *actions = new QHBoxLayout(toolbar->resultActions);
        toolbar->scanControls->hide();
        left->setContentsMargins(0, 0, 0, 0);
        filters->setContentsMargins(0, 0, 0, 0);
        actions->setContentsMargins(0, 0, 0, 0);
        backToGroups = new QPushButton(QStringLiteral("Back to groups"), toolbar->scopeControls);
        backToGroups->setObjectName(QStringLiteral("funcgraph-analysis-back-to-groups"));
        instanceSide = new QComboBox(toolbar->scopeControls);
        instanceSide->setObjectName(QStringLiteral("funcgraph-analysis-instance-side"));
        instanceSide->setAccessibleName(QStringLiteral("Instance comparison range"));
        instanceSide->addItem(QStringLiteral("Current"), false);
        instanceSide->addItem(QStringLiteral("Baseline"), true);
        distributionButton = new QPushButton(QStringLiteral("Distribution"), toolbar->scopeControls);
        distributionButton->setObjectName(QStringLiteral("funcgraph-analysis-distribution"));
        distributionButton->setCheckable(true);
        distributionButton->setToolTip(QStringLiteral("Count starts in time bins to find bursts within the analysis range."));
        instanceOrder = new QComboBox(toolbar->filterControls);
        instanceOrder->setObjectName(QStringLiteral("funcgraph-analysis-instance-order"));
        instanceOrder->setAccessibleName(QStringLiteral("Instance order"));
        instanceOrder->addItems({QStringLiteral("Longest first"), QStringLiteral("Earliest first")});
        instanceLocate = new LocateButton(toolbar->resultActions, QStringLiteral("funcgraph-analysis-instance-locate"), false,
                                          [this](auto destination) { locateInstance(destination); });
        left->addWidget(backToGroups);
        left->addWidget(instanceSide);
        left->addWidget(distributionButton);
        left->addStretch();
        filters->addWidget(instanceOrder);
        filters->addStretch();
        actions->addStretch();
        actions->addWidget(instanceLocate);
        layout->addWidget(toolbar);
        instanceStatus = new QLabel(instancePage);
        instanceStatus->setObjectName(QStringLiteral("funcgraph-analysis-instance-status"));
        instanceStatus->setTextFormat(Qt::PlainText);
        instanceStatus->setWordWrap(true);
        layout->addWidget(instanceStatus);
        createDistributionPanel(layout);
        instances = new AnalysisInstanceTable(instancePage, instanceLocate);
        instances->setObjectName(QStringLiteral("funcgraph-analysis-instances"));
        instances->setAccessibleName(QStringLiteral("Intervals in the selected analysis group"));
        layout->addWidget(instances, 1);
        instancePager = new PageFooter(instancePage, QStringLiteral("instances"), QStringLiteral("funcgraph-analysis-instance-page-status"), instances);
        layout->addWidget(instancePager);
        QObject::connect(instancePager->previous, &QPushButton::clicked, instancePage, [this] { changeInstancePage(true); });
        QObject::connect(instancePager->next, &QPushButton::clicked, instancePage, [this] { changeInstancePage(false); });
        QObject::connect(backToGroups, &QPushButton::clicked, instancePage, [this] {
            if (!instanceCursor && !distributionCursor && instances->isEnabled() && instances->rowCount() > 0) {
                closedInstanceScroll = instances->verticalScrollBar()->value();
                discardBinOverviews();
                pages->setCurrentWidget(groupPage);
                publishRanges();
            } else {
                closeInstances();
            }
            browse->setFocus(Qt::OtherFocusReason);
        });
        QObject::connect(instanceOrder, qOverload<int>(&QComboBox::currentIndexChanged), instancePage, [this] {
            if (pages->currentWidget() == instancePage) {
                if (resultMetric == Metric::Events) {
                    changeEventInstanceOrder();
                    return;
                }
                const InstancePosition previous{currentInstancePosition().row};
                if (instancePosition.offset)
                    startInstances(previous);
                else if (!instanceCursor)
                    publishInstances(previous);
            }
        });
        QObject::connect(instanceSide, qOverload<int>(&QComboBox::currentIndexChanged), instancePage, [this] {
            if (pages->currentWidget() == instancePage)
                switchInstanceSide();
        });
        QObject::connect(instances, &QTableWidget::itemSelectionChanged, instancePage, [this] {
            instancePosition.selectedByUser = !instances->selectedItems().isEmpty();
            instanceLocate->setEnabled(!instanceCursor && instancePosition.selectedByUser);
        });
        QObject::connect(instances, &QTableWidget::cellClicked, instancePage, [this] { instancePosition.selectedByUser = true; });
        QObject::connect(instances, &QTableWidget::cellActivated, instancePage, [this] { locateInstance(instanceLocate->primaryDestination()); });
    }

    void updateLocalBack()
    {
        const auto *page = pages->currentWidget();
        backAction->setEnabled(page == instancePage || visibleBinPanel() || (page == groupPage && drillingOverview()));
    }

    struct InstancePageTurn {
        std::array<Instance, 2> edges;
        bool backwards;
    };

    struct InstancePosition {
        int64_t row = -1;
        int scroll = -1;
        quint64 offset = 0;
        int64_t anchor = -1;
        bool backwards = false;
        std::optional<Instance> rankBoundary;
        bool includeBoundary = false;
        std::optional<Instance> selectedSample = {};
        std::optional<InstancePageTurn> turn = {};
        bool selectedByUser = false;
    };

    struct InstanceReading {
        InstancePosition position{-1, 0};
        std::optional<int> order;
        int bin = -1;
    };

    struct InstancePageSearch {
        void add(const Instance &sample)
        {
            ++total;
            if (sample.row == selected && (!target || (target->start == sample.start && target->end == sample.end))) {
                found = sample;
            } else if (target ? order(sample, *target) : order.descending ? sample.row > selected : sample.row < selected) {
                ++preceding;
                const int limit = backwards == true ? 2 * shownLimit - 1 : backwards ? shownLimit : shownLimit - 1;
                InstanceLists::retain(nearest, sample, {order.byStart, order.descending, true}, limit);
            } else if (backwards == false) {
                InstanceLists::retain(following, sample, order, shownLimit + 1);
            }
        }

        static std::optional<Instance> atRank(std::vector<Instance> &items, quint64 index, InstanceOrder order)
        {
            if (index >= items.size())
                return {};
            const auto edge = items.begin() + index;
            std::nth_element(items.begin(), edge, items.end(), order);
            return *edge;
        }

        std::pair<InstancePosition, bool> turnedPosition()
        {
            if (!total || (target && !found))
                return {};
            const auto rank = std::min(preceding, total - 1);
            auto offset = rank - rank % shownLimit;
            const auto origin = offset;
            if (*backwards && offset >= shownLimit)
                offset -= shownLimit;
            else if (!*backwards && offset + shownLimit < total)
                offset += shownLimit;
            if (!offset)
                return {{}, origin != offset};
            auto boundary = found;
            if (offset < preceding)
                boundary = atRank(nearest, preceding - offset - 1, {order.byStart, order.descending, true});
            else if (!found || offset > preceding)
                boundary = atRank(following, offset - preceding - bool(found), order);
            if (!boundary)
                return {};
            InstancePosition result;
            result.offset = offset;
            result.includeBoundary = true;
            if (target)
                result.rankBoundary = boundary;
            else
                result.anchor = boundary->row;
            return {result, origin != offset};
        }

        InstancePosition position()
        {
            if (!found)
                return {};
            const auto index = preceding % shownLimit;
            InstancePosition position{selected};
            position.selectedSample = target;
            position.offset = preceding - index;
            if (position.offset) {
                if (index) {
                    const auto edge = nearest.begin() + index - 1;
                    std::nth_element(nearest.begin(), edge, nearest.end(), InstanceOrder{order.byStart, order.descending, true});
                    if (target)
                        position.rankBoundary = *edge;
                    else
                        position.anchor = edge->row;
                } else if (target) {
                    position.rankBoundary = target;
                } else {
                    position.anchor = selected;
                }
                position.includeBoundary = true;
            }
            return position;
        }

        int64_t selected;
        InstanceOrder order;
        std::optional<Instance> target = {};
        std::optional<bool> backwards = {};
        quint64 total = 0, preceding = 0;
        std::optional<Instance> found = {};
        std::vector<Instance> nearest = {}, following = {};
    };

    struct BinView {
        Interval interval;
        int index;
        bool open;
        QPointer<QWidget> focus;
        std::unique_ptr<Reorder> reorder;
        ClockOffset offset = {};
        EventRow row = {};
    };

    struct EventSideReading {
        InstanceReading reading;
        std::optional<Interval> window;
        std::optional<InstancePageSearch> pageSearch = {};
        std::optional<BinView> binView = {};
    };

    static void prepareInstancePageSearch(EventSideReading &side, const Query &request, Metric mode)
    {
        const auto &position = side.reading.position;
        const bool events = mode == Metric::Events;
        if (events && !request.makeOrderedEventScanFrom)
            return;
        const InstanceOrder order{events || side.reading.order == 1, events && side.reading.order == 1};
        const auto search = [&](int64_t row, std::optional<Instance> sample, std::optional<bool> backwards = {}) {
            if (row < 0)
                return false;
            if (!events) {
                if (!sample)
                    return false;
                const auto first = std::max(request.start, sample->start);
                const auto last = std::min(request.end, sample->end);
                if (last < first || (last == first && sample->start != sample->end))
                    return false;
                sample->duration = quint64(last) - quint64(first);
            }
            side.pageSearch.emplace(InstancePageSearch{row, order, events ? std::nullopt : sample, backwards});
            return true;
        };
        if (position.turn && side.reading.bin < 0) {
            for (const auto &edge : position.turn->edges)
                if (search(edge.row, edge, position.turn->backwards))
                    return;
        } else {
            search(position.row, position.selectedSample);
        }
    }

    struct EventInstanceView {
        QString group;
        std::array<std::optional<EventSideReading>, 2> sides;
        bool distribution, baseline, rates, open;

        void record(bool baselineSide, const Sample &source, const Instance &sample)
        {
            auto &side = sides[baselineSide];
            if (side && side->pageSearch && source.group == group)
                side->pageSearch->add(sample);
        }
    };

    struct EventView {
        GroupView groups;
        std::optional<EventInstanceView> instances;
        bool compared;
    };

    EventView captureEventView(const ClockOffset &offset, const EventAnchor &anchor)
    {
        EventView view{captureGroupView(), {}, comparing()};
        auto *binPanel = visibleBinPanel();
        const bool open = pages->currentWidget() == instancePage || binPanel;
        if (snapshot && (open || closedInstanceScroll)) {
            const bool baselineSide = baselineInstances();
            if (open) {
                view.groups.selected = instanceGroup;
                view.groups.selectedColumn = comparing() ? (baselineSide ? baselineResultColumn : currentResultColumn) : 0;
            }
            auto &saved = view.instances.emplace(EventInstanceView{instanceGroup, {}, distributionButton->isChecked(),
                                                                  baselineSide, compareRates->isChecked(), open});
            for (size_t side = 0; side < saved.sides.size(); ++side) {
                if (side && !comparing())
                    continue;
                auto reading = side == baselineSide ? currentInstanceReading() : readings[side];
                if (reading.order) {
                    if (side == baselineSide && closedInstanceScroll)
                        reading.position.scroll = *closedInstanceScroll;
                    const auto &request = sideSnapshot(side).request;
                    auto &savedSide = saved.sides[side].emplace(EventSideReading{reading, Interval{request.start, request.end}});
                    auto &panel = binPanels[side];
                    if (panel.reading && panel.analysis->state->prepareReorder(offset, anchor)) {
                        auto &child = panel.analysis->state->eventReorder;
                        savedSide.binView.emplace(BinView{panel.reading->interval, panel.reading->index,
                            binPanel == &panel || panel.reading->reopen.has_value(), panel.reading->focus,
                            std::make_unique<Reorder>(std::move(*child))});
                        child.reset();
                    }
                }
            }
        } else if (snapshot && deferredEventInstances) {
            view.instances = std::exchange(deferredEventInstances, {});
        }
        return view;
    }

    static void finishReorderedSide(EventSideReading &side, const Query &request)
    {
        auto &reading = side.reading;
        const Interval interval{request.start, request.end};
        if (side.window != interval) {
            const auto &previous = reading.position;
            InstancePosition position;
            if (side.pageSearch && side.pageSearch->backwards) {
                auto [destination, moved] = side.pageSearch->turnedPosition();
                position = std::move(destination);
                if (moved)
                    position.turn = previous.turn;
                position.row = previous.row;
                position.selectedSample = previous.selectedSample;
                position.scroll = previous.scroll;
            } else {
                position = side.pageSearch ? side.pageSearch->position() : InstancePosition{previous.row};
            }
            position.selectedByUser = previous.selectedByUser;
            reading.position = position;
            reading.bin = -1;
            side.binView.reset();
        }
        side.window = interval;
        side.pageSearch.reset();
    }

    void finishEventInstanceReorder(EventInstanceView saved)
    {
        for (size_t index = 0; index < saved.sides.size(); ++index) {
            auto &side = saved.sides[index];
            if (!side)
                continue;
            if ((index && !comparing()) || !sideGroups(index).contains(saved.group)) {
                side.reset();
                continue;
            }
            finishReorderedSide(*side, sideSnapshot(index).request);
        }
        if (saved.open) {
            if (const auto target = selectedGroup(table->currentColumn());
                target && target->name == saved.group && target->baseline == saved.baseline)
                restoreEventInstances(*target, saved);
        } else if (saved.sides[0] || saved.sides[1]) {
            deferredEventInstances = std::move(saved);
        }
    }

    void restoreEventInstances(const GroupTarget &target, EventInstanceView &saved)
    {
        showInstances(target);
        const QSignalBlocker orderBlocker(instanceOrder), distributionBlocker(distributionButton), ratesBlocker(compareRates);
        distributionButton->setChecked(saved.distribution);
        compareRates->setChecked(saved.rates && canNormalize());
        for (size_t index = 0; index < saved.sides.size(); ++index) {
            auto &side = saved.sides[index];
            if (!side)
                continue;
            readings[index] = side->reading;
            if (auto &bin = side->binView) {
                auto &panel = binPanels[index];
                panel.reading = BinReading{bin->interval, bin->index, bin->focus,
                    bin->open && index == size_t(target.baseline) ? std::optional{BinOpen::Restore} : std::nullopt};
                syncBinSources(panel);
                auto &child = *panel.analysis->state;
                child.eventReorder = std::move(*bin->reorder);
                child.restoreReorder(bin->offset, bin->row);
            }
        }
        const auto &active = readings[target.baseline];
        instanceOrder->setCurrentIndex(active.order.value_or(instanceOrder->currentIndex()));
        openEventInstanceReading(active.position, active.bin);
    }

    void openEventInstanceReading(InstancePosition position, int bin)
    {
        if (distributionButton->isChecked() && bin >= 0) {
            pendingEventOrderOrigin.reset();
            instanceTimer.cancel();
            instanceCursor.reset();
            eventBinReading = position;
            instances->setEnabled(false);
            instanceLocate->setEnabled(false);
            instancePager->setEnabled(false);
            instanceStatus->setText(QStringLiteral("Restoring events in the selected bin…"));
            syncDistribution(bin);
        } else {
            syncDistribution();
            startInstances(position);
        }
    }

    InstancePosition currentInstancePosition() const
    {
        if (instanceCursor)
            return instancePosition;
        const auto *selected = instances->item(instances->currentRow(), 0);
        auto position = instancePosition;
        position.row = selected && selected->isSelected() ? selected->data(rowRole).toLongLong() : -1;
        position.selectedSample.reset();
        if (resultMetric != Metric::Events && position.row >= 0) {
            const auto *samples = instanceSamples();
            if (samples && size_t(instances->currentRow()) < samples->size())
                position.selectedSample = (*samples)[size_t(instances->currentRow())];
        }
        position.scroll = instances->verticalScrollBar()->value();
        return position;
    }

    InstanceReading currentInstanceReading() const
    {
        return {eventBinReading ? *eventBinReading : currentInstancePosition(), instanceOrder->currentIndex(),
                eventBinReading ? restoreDistributionBin : selectedBin()};
    }

    void switchInstanceSide(int targetBin = -1)
    {
        readings[readingSide] = currentInstanceReading();
        if (auto &previous = binPanels[readingSide].reading)
            previous->reopen.reset();
        eventBinReading.reset();
        readingSide = baselineInstances();
        const auto &reading = readings[readingSide];
        const QSignalBlocker blocker(instanceOrder);
        instanceOrder->setCurrentIndex(reading.order.value_or(instanceOrder->currentIndex()));
        const bool returning = targetBin < 0 || targetBin == reading.bin;
        openEventInstanceReading(returning ? reading.position : InstancePosition{reading.position.row},
                                 returning ? reading.bin : targetBin);
    }

    void closeInstances()
    {
        eventBinReading.reset();
        pendingEventOrderOrigin.reset();
        deferredEventInstances.reset();
        closedInstanceScroll.reset();
        discardBinOverviews();
        {
            const QSignalBlocker blocker(distributionButton);
            distributionButton->setChecked(false);
        }
        {
            const QSignalBlocker blocker(compareRates);
            compareRates->setChecked(false);
        }
        syncDistribution();
        instanceTimer.cancel();
        instanceCursor.reset();
        pendingInstances.reset();
        pendingInstancePage.clear();
        instancePosition = {};
        readings = {};
        instanceGroup.clear();
        instances->setRowCount(0);
        instancePager->showRange(0, 0, 0);
        pages->setCurrentWidget(groupPage);
    }

    void browseSelected()
    {
        const auto target = selectedGroup(table->currentColumn());
        if (!target)
            return;
        if (auto saved = std::exchange(deferredEventInstances, {}); saved && target->name == saved->group) {
            restoreEventInstances(*target, *saved);
            instances->setFocus(Qt::OtherFocusReason);
            return;
        }
        if (closedInstanceScroll) {
            if (target->name == instanceGroup && target->baseline == baselineInstances()) {
                const int scroll = *closedInstanceScroll;
                closedInstanceScroll.reset();
                pages->setCurrentWidget(instancePage);
                instances->setFocus(Qt::OtherFocusReason);
                instances->verticalScrollBar()->setValue(scroll);
                publishRanges();
                return;
            }
            closeInstances();
        }
        showInstances(*target);
        (comparing() ? instanceSide : instanceOrder)->setFocus(Qt::OtherFocusReason);
        startInstances();
    }

    void showInstances(const GroupTarget &target)
    {
        instanceGroup = target.name;
        const bool compare = comparing();
        const QSignalBlocker sideBlocker(instanceSide);
        instanceSide->setVisible(compare);
        instanceSide->setCurrentIndex(target.baseline ? 1 : 0);
        const bool eventMode = resultMetric == Metric::Events;
        distributionButton->setVisible(kind == PanelKind::Workspace);
        instances->configureColumns(eventMode);
        instances->setAccessibleName(eventMode ? QStringLiteral("Recorded events in the selected group") :
            QStringLiteral("Intervals in the selected analysis group"));
        if (eventMode != eventInstanceOrder) {
            const QSignalBlocker orderBlocker(instanceOrder);
            instanceOrder->clear();
            instanceOrder->addItems(eventMode ? QStringList{QStringLiteral("Earliest first"), QStringLiteral("Latest first")} :
                QStringList{QStringLiteral("Longest first"), QStringLiteral("Earliest first")});
            eventInstanceOrder = eventMode;
        }
        readingSide = baselineInstances();
        pages->setCurrentWidget(instancePage);
    }

    bool baselineInstances() const { return comparing() && instanceSide->currentData().toBool(); }
    const Groups &sideGroups(bool baselineSide) const { return baselineSide ? baseline->groups : groups; }
    const Snapshot &sideSnapshot(bool baselineSide) const { return baselineSide ? baseline->snapshot : *snapshot; }
    const Groups &instanceGroups() const { return sideGroups(baselineInstances()); }
    const Snapshot &instanceSnapshot() const { return sideSnapshot(baselineInstances()); }
    const Query &instanceQuery() const { return instanceSnapshot().request; }

    void createDistributionPanel(QVBoxLayout *layout)
    {
        auto *panel = new DistributionPanel(instancePage);
        distributionPanel = panel;
        auto *controls = panel->tools;
        distributionStatus = new QLabel(distributionPanel);
        distributionStatus->setObjectName(QStringLiteral("funcgraph-analysis-distribution-status"));
        distributionStatus->setTextFormat(Qt::PlainText);
        distributionStatus->setWordWrap(true);
        compareRates = new QCheckBox(QStringLiteral("Compare rates"), distributionPanel);
        compareRates->setObjectName(QStringLiteral("funcgraph-analysis-compare-rates"));
        compareRates->setToolTip(QStringLiteral("Compare distributions by relative time on the same rate scale. Click a bar to inspect it, or focus the chart and press Up or Down to switch lanes."));
        auto *header = panel->caption;
        header->addWidget(distributionStatus, 1);
        comparisonStatus = new QLabel(distributionPanel);
        comparisonStatus->setObjectName(QStringLiteral("funcgraph-analysis-rate-status"));
        comparisonStatus->setTextFormat(Qt::PlainText);
        comparisonStatus->setWordWrap(true);
        comparisonStatus->hide();
        header->addWidget(comparisonStatus, 1);
        header->addWidget(compareRates, 0, Qt::AlignTop);
        distributionBin = new QComboBox(distributionPanel);
        distributionBin->setObjectName(QStringLiteral("funcgraph-analysis-distribution-bin"));
        distributionBin->setAccessibleName(QStringLiteral("Start time bin"));
        distributionBin->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        distributionBin->setMinimumContentsLength(16);
        peakBin = new QToolButton(distributionPanel);
        peakBin->setText(QStringLiteral("Peak"));
        peakBin->setObjectName(QStringLiteral("funcgraph-analysis-peak-bin"));
        peakBin->setAccessibleName(QStringLiteral("Select peak time bin"));
        zoomBin = new QPushButton(QStringLiteral("Zoom to bin"), distributionPanel);
        zoomBin->setObjectName(QStringLiteral("funcgraph-analysis-zoom-event-bin"));
        zoomBin->setToolTip(QStringLiteral("Fit the selected bin on the main timeline without changing the analysis or A/B markers."));
        analyzeBin = new QPushButton(QStringLiteral("Analyze bin"), distributionPanel);
        analyzeBin->setObjectName(QStringLiteral("funcgraph-analysis-analyze-event-bin"));
        analyzeBin->setToolTip(QStringLiteral("Show function calls, waits, CPU activity and events in the selected bin."));
        controls->addWidget(distributionBin);
        controls->addWidget(peakBin);
        controls->addStretch();
        controls->addWidget(zoomBin);
        controls->addWidget(analyzeBin);
        eventBars = new TimeBars(distributionPanel, [this](bool baseline, int bin) { chooseInstanceBin(baseline, bin); },
                                 [this](bool baseline, int64_t row, Interval interval, Destination destination) {
            std::optional<Selection> selection;
            if (destination == Destination::MatchingEvents) {
                const auto &request = sideSnapshot(baseline).request;
                selection = Selection{interval, request.comparisonCpu, request.clockStream};
            }
            locate(resultMetric, row, interval, destination, selection);
        });
        panel->addChart(eventBars);
        layout->addWidget(distributionPanel);
        distributionPanel->hide();
        QObject::connect(&distributionTimer, &QTimer::timeout, instancePage, [this] { advanceDistribution(); });
        QObject::connect(compareRates, &QCheckBox::toggled, instancePage, [this](bool checked) {
            if (!checked && distributionCursor && scanningBaseline != baselineInstances())
                cancelDistribution();
            refreshComparedDistribution();
        });
        QObject::connect(distributionButton, &QPushButton::toggled, instancePage, [this](bool opened) {
            const bool scoped = selectedBin() >= 0 || eventBinReading.has_value();
            const auto row = eventBinReading ? eventBinReading->row : currentInstancePosition().row;
            if (!opened) {
                for (auto &panel : binPanels)
                    if (panel.reading)
                        panel.reading->reopen.reset();
                for (auto &reading : readings) {
                    if (reading.bin >= 0)
                        reading.position = InstancePosition{reading.position.row};
                    reading.bin = -1;
                }
            }
            syncDistribution();
            if (!opened && scoped)
                startInstances({row});
        });
        QObject::connect(distributionBin, qOverload<int>(&QComboBox::currentIndexChanged), instancePage, [this] {
            if (!displayedDistribution)
                return;
            updateDistributionSelection();
            publishRanges();
            startInstances({currentInstancePosition().row});
        });
        QObject::connect(peakBin, &QToolButton::clicked, instancePage, [this] { choosePeakBin(); });
        QObject::connect(zoomBin, &QPushButton::clicked, instancePage, [this] {
            if (const auto *bin = instanceBin(); bin && zoomInterval)
                zoomInterval(bin->interval);
        });
        QObject::connect(analyzeBin, &QPushButton::clicked, instancePage, [this] { openBinOverview(); });
    }

    int selectedBin() const { return displayedDistribution && distributionBin->currentIndex() > 0 ? distributionBin->currentData().toInt() : -1; }

    void chooseInstanceBin(bool baseline, int bin)
    {
        if (baseline != baselineInstances()) {
            const QSignalBlocker blocker(instanceSide);
            instanceSide->setCurrentIndex(instanceSide->findData(baseline));
            switchInstanceSide(bin);
        } else if (const auto index = distributionBin->findData(bin); index >= 0) {
            distributionBin->setCurrentIndex(index);
        }
    }

    const TimeBin *instanceBin() const
    {
        const auto bin = selectedBin();
        return bin >= 0 ? &displayedDistribution->bins[bin] : nullptr;
    }

    void choosePeakBin()
    {
        const bool byRate = comparingRates();
        if (!displayedDistribution || (byRate && !comparedDistribution))
            return;

        const TimeBin *best = nullptr;
        bool bestSide = baselineInstances();
        int bestIndex = -1;
        const auto consider = [&](const TimeDistribution &data, bool baseline) {
            for (int index = 0; index < int(data.bins.size()); ++index) {
                const auto &bin = data.bins[index];
                if (!bin.count)
                    continue;
                if (!best || (byRate ? WideTotal(bin.count) * best->length() > WideTotal(best->count) * bin.length() :
                                       bin.count > best->count)) {
                    best = &bin;
                    bestSide = baseline;
                    bestIndex = index;
                }
            }
        };
        consider(*displayedDistribution, baselineInstances());
        if (byRate)
            consider(*comparedDistribution, !baselineInstances());
        if (best)
            chooseInstanceBin(bestSide, bestIndex);
    }

    void updateDistributionSelection()
    {
        const auto *bin = instanceBin();
        eventBars->showBins(displayedDistribution ? &*displayedDistribution : nullptr, selectedBin(),
            comparedDistribution ? &*comparedDistribution : nullptr, baselineInstances());
        const bool hasActiveStarts = displayedDistribution && displayedDistribution->peak;
        const bool hasStarts = hasActiveStarts || (comparedDistribution && comparedDistribution->peak);
        const bool byRate = comparingRates();
        distributionBin->setVisible(hasActiveStarts);
        zoomBin->setVisible(hasActiveStarts && bool(zoomInterval));
        analyzeBin->setVisible(hasActiveStarts && !eventsOnly);
        eventBars->setVisible(hasStarts);
        peakBin->setVisible(hasStarts);
        peakBin->setEnabled(hasStarts && (!byRate || comparedDistribution));
        peakBin->setToolTip(byRate ? QStringLiteral("Select the highest rate across both ranges. Ties prefer the selected side, then the earliest bin.") :
                                    QStringLiteral("Select the earliest bin with the highest count."));
        distributionBin->setToolTip(bin ? bin->description(displayedDistribution->isEvents()) : QString());
        zoomBin->setEnabled(bin != nullptr);
        analyzeBin->setEnabled(bin != nullptr);
    }

    QString instanceKey() const
    {
        const auto bin = selectedBin();
        return bin < 0 ? instanceGroup : instanceGroup + QChar::Null + QString::number(bin);
    }

    enum class BinOpen { Restore, Peer };

    struct BinReading {
        Interval interval;
        int index;
        QPointer<QWidget> focus;
        std::optional<BinOpen> reopen = {};
    };

    struct BinPanel {
        QWidget *page = nullptr;
        RangeAnalysis *analysis = nullptr;
        QLabel *title = nullptr;
        QPushButton *back = nullptr, *peer = nullptr;
        std::optional<BinReading> reading;
    };

    BinPanel *visibleBinPanel()
    {
        for (auto &panel : binPanels)
            if (panel.page && panel.page == pages->currentWidget())
                return &panel;
        return nullptr;
    }

    void setWorkSuspended(bool pause)
    {
        for (auto *work : {&timer, &rankTimer, &instanceTimer, &distributionTimer})
            work->setSuspended(pause);
    }

    void createBinPanel(BinPanel &panel)
    {
        panel.page = new QWidget(pages);
        panel.page->setObjectName(QStringLiteral("funcgraph-analysis-event-bin-overview"));
        auto *layout = new QVBoxLayout(panel.page);
        auto *header = new QHBoxLayout;
        panel.back = new QPushButton(QStringLiteral("Back to distribution"), panel.page);
        panel.back->setObjectName(QStringLiteral("funcgraph-analysis-back-to-distribution"));
        panel.title = new QLabel(panel.page);
        panel.title->setObjectName(QStringLiteral("funcgraph-analysis-event-bin-title"));
        panel.title->setTextFormat(Qt::PlainText);
        panel.title->setWordWrap(true);
        panel.peer = new QPushButton(panel.page);
        panel.peer->setObjectName(QStringLiteral("funcgraph-analysis-peer-bin"));
        panel.peer->setToolTip(QStringLiteral("Return to the last analyzed bin on the other side, without moving the timeline."));
        panel.peer->hide();
        header->addWidget(panel.back, 0, Qt::AlignTop);
        header->addWidget(panel.title, 1);
        header->addWidget(panel.peer, 0, Qt::AlignTop);
        layout->addLayout(header);
        panel.analysis = new RangeAnalysis(panel.page, prepare, locate, {}, zoomInterval, {}, PanelKind::EventBin);
        layout->addWidget(panel.analysis, 1);
        pages->addWidget(panel.page);
        QObject::connect(panel.back, &QPushButton::clicked, panel.page, [this] {
            closeBinOverview();
            analyzeBin->setFocus(Qt::OtherFocusReason);
        });
        QObject::connect(panel.peer, &QPushButton::clicked, panel.page, [this] { openPeerBin(); });
    }

    const BinReading *peerReading() const
    {
        const auto &peer = binPanels[!baselineInstances()];
        return comparing() && peer.reading && peer.analysis->state->overview ? &*peer.reading : nullptr;
    }

    void openPeerBin()
    {
        const auto *peer = peerReading();
        if (!peer || !visibleBinPanel())
            return;
        const auto index = peer->index;
        const bool target = !baselineInstances();
        closeBinOverview();
        binPanels[target].reading->reopen = BinOpen::Peer;
        chooseInstanceBin(target, index);
    }

    void syncBinSources(BinPanel &panel)
    {
        panel.analysis->setEventCpus(eventCpuStream, eventCpus);
        panel.analysis->setActivityCpus(activityCpuStream, activityCpus);
    }

    void openBinOverview(bool focus = true)
    {
        if (eventsOnly)
            return;
        const auto *bin = instanceBin();
        if (!bin || kind != PanelKind::Workspace)
            return;
        auto &panel = binPanels[baselineInstances()];
        if (!panel.page)
            createBinPanel(panel);
        const auto group = comparing() ? QStringLiteral("%1 · %2").arg(instanceSide->currentText(), instanceGroup) : instanceGroup;
        panel.title->setText(QStringLiteral("%1 · %2 → %3 s").arg(group,
            timestampText(bin->interval.first), timestampText(bin->interval.second)));
        panel.peer->setText(baselineInstances() ? QStringLiteral("Current bin") : QStringLiteral("Baseline bin"));
        panel.peer->setVisible(peerReading() != nullptr);
        pages->setCurrentWidget(panel.page);
        if (panel.reading && panel.reading->interval == bin->interval && panel.analysis->state->overview) {
            if (focus) {
                auto *lastFocus = panel.reading->focus.data();
                (lastFocus && lastFocus->isVisible() && lastFocus->isEnabled() ? lastFocus : panel.back)->setFocus(Qt::OtherFocusReason);
            }
        } else {
            panel.reading = BinReading{bin->interval, selectedBin(), {}};
            syncBinSources(panel);
            panel.analysis->analyzeSelection(bin->interval, QStringLiteral("Time bin"), Metric::Overview, {}, instanceQuery().clockStream);
            if (focus)
                panel.back->setFocus(Qt::OtherFocusReason);
        }
    }

    void closeBinOverview()
    {
        auto *panel = visibleBinPanel();
        if (!panel)
            return;
        panel->reading->focus = panel->analysis->focusWidget();
        pages->setCurrentWidget(instancePage);
    }

    void discardBinOverviews()
    {
        for (auto &panel : binPanels) {
            if (!panel.reading)
                continue;
            panel.analysis->clearTask({});
            panel.reading.reset();
        }
    }

    bool comparingRates() const { return canNormalize() && compareRates->isChecked(); }

    void cancelDistribution()
    {
        distributionTimer.cancel();
        distributionCursor.reset();
        pendingDistribution.reset();
    }

    void syncDistribution(int restoreBin = -1)
    {
        const bool hadBin = instanceBin();
        const bool opened = snapshot && kind == PanelKind::Workspace && distributionButton->isChecked();
        if (!opened || !comparingRates())
            cancelDistribution();
        eventBars->showBins(nullptr);
        displayedDistribution.reset();
        comparedDistribution.reset();
        const QSignalBlocker blocker(distributionBin);
        distributionBin->clear();
        distributionPanel->setVisible(opened);
        compareRates->setVisible(opened && canNormalize());
        restoreDistributionBin = restoreBin;
        if (opened)
            openDistribution();
        if (!displayedDistribution)
            refreshComparedDistribution();
        if (hadBin || instanceBin())
            publishRanges();
    }

    void openDistribution()
    {
        const auto &available = instanceGroups();
        const auto group = available.constFind(instanceGroup);
        const bool events = resultMetric == Metric::Events;
        if (group == available.cend()) {
            distributionStatus->setText(events ? QStringLiteral("No matching recorded events in this range.") :
                QStringLiteral("No matching recorded intervals in this range."));
            const auto &request = instanceQuery();
            displayedDistribution.emplace(RangeAnalysis::Interval{request.start, request.end}, resultMetric);
            refreshComparedDistribution();
            finishEventBinRestore();
            return;
        }
        const auto &cache = *instanceSnapshot().instances;
        if (const auto *cached = cache.distribution(instanceGroup)) {
            publishDistribution(*cached, restoreDistributionBin);
            refreshComparedDistribution();
            finishEventBinRestore();
            return;
        }
        distributionStatus->setText(events ? QStringLiteral("Counting events by time…") : QStringLiteral("Counting starts by time…"));
        if (!distributionCursor)
            startDistribution(baselineInstances(), *group);
    }

    void finishEventBinRestore()
    {
        if (auto position = std::exchange(eventBinReading, {})) {
            startInstances(selectedBin() == restoreDistributionBin ? *position : InstancePosition{position->row});
            publishRanges();
        }
        auto &panel = binPanels[baselineInstances()];
        if (panel.reading) {
            const auto reopen = std::exchange(panel.reading->reopen, {});
            if (const auto *bin = instanceBin(); reopen && bin && bin->interval == panel.reading->interval &&
                    selectedBin() == panel.reading->index && pages->currentWidget() == instancePage)
                openBinOverview(*reopen == BinOpen::Peer);
        }
    }

    void startDistribution(bool baselineSide, const Group &group)
    {
        scanningBaseline = baselineSide;
        const bool events = resultMetric == Metric::Events;
        const auto &request = sideSnapshot(baselineSide).request;
        pendingDistribution = std::make_unique<TimeDistribution>(RangeAnalysis::Interval{request.start, request.end}, resultMetric);
        distributionTarget = group.count;
        distributionCursor.emplace(ScanCursor{events && request.makeOrderedEventScanFrom ?
            request.makeOrderedEventScanFrom(group.row, RangeAnalysis::EventOrder::EarliestFirst) : request.makeScan()});
        distributionTimer.schedule(0);
    }

    void refreshComparedDistribution()
    {
        comparedDistribution.reset();
        QString message;
        if (displayedDistribution && comparingRates()) {
            const bool otherBaseline = !baselineInstances();
            const auto &other = sideSnapshot(otherBaseline);
            const auto &otherGroups = sideGroups(otherBaseline);
            const auto equivalent = otherGroups.constFind(instanceGroup);
            const auto otherLabel = otherBaseline ? QStringLiteral("Baseline") : QStringLiteral("Current");
            if (const auto *cached = other.instances->distribution(instanceGroup)) {
                comparedDistribution = *cached;
            } else if (equivalent == otherGroups.cend()) {
                comparedDistribution.emplace(RangeAnalysis::Interval{other.request.start, other.request.end}, resultMetric);
            } else {
                if (!distributionCursor)
                    startDistribution(otherBaseline, *equivalent);
                message = QStringLiteral("Counting %1 for rate comparison…").arg(otherLabel);
            }
            if (comparedDistribution) {
                message = resultMetric == Metric::Events ? QStringLiteral("Events/s · Relative time") :
                    QStringLiteral("Starts/s · Relative time");
                if (other.request.partial || instanceQuery().partial)
                    message += QStringLiteral(" · partial data");
                if (!displayedDistribution->peak && !comparedDistribution->peak) {
                    message += QStringLiteral(" · No starts");
                } else if (!displayedDistribution->peak || !comparedDistribution->peak) {
                    const bool emptyActive = !displayedDistribution->peak;
                    const auto &empty = emptyActive ? *displayedDistribution : *comparedDistribution;
                    const auto label = emptyActive ? instanceSide->currentText() : otherLabel;
                    message += (empty.seen ? QStringLiteral(" · %1 has no starts in range") :
                        QStringLiteral(" · %1 has no matching records")).arg(label);
                }
            }
        }
        comparisonStatus->setText(message);
        comparisonStatus->setToolTip(distributionStatus->text());
        comparisonStatus->setVisible(!message.isEmpty());
        distributionStatus->setVisible(message.isEmpty());
        updateDistributionSelection();
    }

    void advanceDistribution()
    {
        const auto &scanned = sideSnapshot(scanningBaseline);
        const bool done = distributionCursor->advance(scanned.request, [this](const Sample &sample, const Instance &instance) {
            if (sample.group == instanceGroup)
                pendingDistribution->add(instance);
            return pendingDistribution->seen >= distributionTarget;
        });
        if (!done) {
            distributionTimer.schedule(1);
            return;
        }
        distributionCursor.reset();
        const bool active = scanningBaseline == baselineInstances();
        if (pendingDistribution->seen != distributionTarget) {
            pendingDistribution.reset();
            if (active) {
                distributionStatus->setText(QStringLiteral("Could not recover all matching instances."));
                finishEventBinRestore();
            } else if (!displayedDistribution) {
                openDistribution();
            } else {
                comparisonStatus->setText(QStringLiteral("Could not recover matching instances for rate comparison."));
            }
            return;
        }
        scanned.instances->storeDistribution(instanceGroup, std::move(pendingDistribution));
        if (active || !displayedDistribution)
            openDistribution();
        else
            refreshComparedDistribution();
    }

    void publishDistribution(const TimeDistribution &data, int restoreBin = -1)
    {
        const QString partial = instanceQuery().partial ? QStringLiteral(" · partial data") : QString();
        displayedDistribution = data;
        if (!data.peak) {
            distributionStatus->setText(QStringLiteral("No starts in this range · %1 already in progress%2").arg(data.outside).arg(partial));
            return;
        }
        const QSignalBlocker blocker(distributionBin);
        distributionBin->addItem(QStringLiteral("Entire range"), -1);
        for (int index = 0; index < int(data.bins.size()); ++index) {
            const auto &bin = data.bins[index];
            if (!bin.count)
                continue;
            distributionBin->addItem((data.isEvents() ? QStringLiteral("Bin %1 · %2 events") : QStringLiteral("Bin %1 · %2 starts"))
                .arg(index + 1).arg(bin.count), index);
            distributionBin->setItemData(distributionBin->count() - 1, bin.description(data.isEvents()), Qt::ToolTipRole);
        }
        distributionBin->setCurrentIndex(std::max(0, distributionBin->findData(restoreBin)));
        auto summary = (data.isEvents() ? QStringLiteral("Peak: %1 events · up to %2/bin") : QStringLiteral("Peak: %1 starts · up to %2/bin"))
            .arg(data.peak).arg(durationText(data.width));
        if (data.outside)
            summary += QStringLiteral(" · %1 already in progress").arg(data.outside);
        distributionStatus->setText(summary + partial);
    }

    bool latestInstances() const { return resultMetric == Metric::Events && instanceOrder->currentIndex() == 1; }

    bool orderedEvents() const { return resultMetric == Metric::Events && instanceQuery().makeOrderedEventScanFrom; }

    bool canPageInstances() const { return resultMetric != Metric::Events || orderedEvents(); }

    std::vector<RangeAnalysis::EventRowRange> orderedEventRows(const TimeBin *bin) const
    {
        if (bin)
            return bin->first >= 0 ? std::vector<RangeAnalysis::EventRowRange>{{bin->first, bin->last}} :
                std::vector<RangeAnalysis::EventRowRange>{};
        const auto *distribution = instanceSnapshot().instances->distribution(instanceGroup);
        if (!distribution || !distribution->isEvents() || distribution->seen != instanceCount() || distribution->outside)
            return {};
        std::vector<RangeAnalysis::EventRowRange> ranges;
        ranges.reserve(distribution->bins.size());
        for (const auto &bucket : distribution->bins) {
            if (bucket.first < 0)
                continue;
            if (!ranges.empty() && bucket.first < ranges.back().first)
                return {};
            if (!ranges.empty() && bucket.first - 1 <= ranges.back().last) {
                ranges.back().last = std::max(ranges.back().last, bucket.last);
            } else {
                ranges.push_back({bucket.first, bucket.last});
            }
        }
        return ranges;
    }

    void changeEventInstanceOrder()
    {
        if (const auto origin = std::exchange(pendingEventOrderOrigin, {})) {
            startInstances(*origin);
            return;
        }
        const auto origin = currentInstancePosition();
        const bool pageReady = instances->isEnabled();
        startInstances(reversedEventPosition(origin));
        if (instanceCursor && pageReady)
            pendingEventOrderOrigin = origin;
    }

    InstancePosition reversedEventPosition(const InstancePosition &visible) const
    {
        InstancePosition position{visible.row};
        position.selectedByUser = visible.selectedByUser;
        if (!snapshot || !instances->isEnabled() || !visible.selectedByUser || visible.row < 0 || !orderedEvents())
            return position;
        const auto count = instanceCount();
        const auto selectedRank = visible.offset + instances->currentRow();
        if (selectedRank >= count)
            return position;
        const auto reversedRank = count - 1 - selectedRank;
        const auto offset = reversedRank - reversedRank % shownLimit;
        if (!offset)
            return position;
        const auto visibleEnd = visible.offset + instances->rowCount();
        const auto first = count - 1 - offset;
        const auto last = count - offset - std::min<quint64>(shownLimit, count - offset);
        const bool backwards = first >= visibleEnd;
        const auto edge = backwards ? last : first;
        if (edge < visible.offset || edge >= visibleEnd)
            return position;
        const auto *item = instances->item(int(edge - visible.offset), 0);
        if (!item)
            return position;
        position.anchor = item->data(rowRole).toLongLong();
        position.offset = offset;
        position.includeBoundary = true;
        position.backwards = backwards;
        return position;
    }

    InstanceOrder instancePageOrder() const
    {
        return {resultMetric == Metric::Events || instanceOrder->currentIndex() == 1, latestInstances(),
                resultMetric != Metric::Events && instancePosition.backwards};
    }

    quint64 instanceCount() const
    {
        if (const auto *bin = instanceBin())
            return bin->count;
        const auto &groups = instanceGroups();
        const auto group = groups.constFind(instanceGroup);
        return group == groups.cend() ? 0 : group->count;
    }

    QString instancePageSeries() const
    {
        return instanceKey() + QChar::Null + QString::number(instanceOrder->currentIndex());
    }

    size_t instancePageLimit(bool events) const
    {
        const auto offset = instancePosition.offset;
        if (!events && instancePosition.backwards)
            return std::min<quint64>(nearbyInstanceLimit, offset);
        return std::min<quint64>(events ? shownLimit : nearbyInstanceLimit, instanceCount() - offset);
    }

    void changeInstancePage(bool backwards)
    {
        if (instanceCursor || !snapshot || !canPageInstances())
            return;
        const auto *samples = instanceSamples();
        if (!samples || samples->empty())
            return;
        const auto offset = instancePosition.offset;
        if ((backwards && !offset) || (!backwards && offset + samples->size() >= instanceCount()))
            return;
        const auto origin = currentInstancePosition();
        InstancePosition target{origin.row, origin.scroll};
        target.selectedSample = origin.selectedSample;
        target.selectedByUser = origin.selectedByUser;
        target.turn = InstancePageTurn{{samples->front(), samples->back()}, backwards};
        target.offset = backwards ? offset - shownLimit : offset + shownLimit;
        if (target.offset) {
            const auto &boundary = backwards ? samples->front() : samples->back();
            if (resultMetric == Metric::Events) {
                target.anchor = boundary.row;
            } else {
                target.rankBoundary = boundary;
            }
            target.backwards = backwards;
        }
        startInstances(target, true, true);
    }

    void startInstances() { startInstances({}); }

    void startInstances(InstancePosition previous, bool allowStartScan = true, bool paging = false)
    {
        pendingEventOrderOrigin.reset();
        if (std::exchange(eventBinReading, {}))
            restoreDistributionBin = -1;
        instanceTimer.cancel();
        instanceCursor.reset();
        pendingInstances.reset();
        pendingInstancePage.clear();
        if (previous.offset) {
            const bool validBoundary = resultMetric == Metric::Events ? orderedEvents() && previous.anchor >= 0 : previous.rankBoundary.has_value();
            if (!validBoundary || previous.offset >= instanceCount())
                previous = InstancePosition{previous.row};
        }
        instancePosition = previous;
        const auto &groups = instanceGroups();
        const auto group = groups.constFind(instanceGroup);
        if (group == groups.cend() || instanceSamples()) {
            publishInstances(previous);
            return;
        }
        const bool hasPreviousPage = instances->rowCount() > 0;
        instances->setEnabled(false);
        if (!paging)
            instancePager->setEnabled(false);
        instanceLocate->setEnabled(false);
        const auto loading = (resultMetric == Metric::Events ? QStringLiteral("Finding events for %1…") :
            QStringLiteral("Finding intervals for %1…")).arg(instanceGroup);
        instanceStatus->setText(hasPreviousPage ? QStringLiteral("Loading… · Previous results (read-only)") : loading);
        instanceStatus->setToolTip(loading);
        const auto &query = instanceQuery();
        const bool ordered = orderedEvents();
        const bool latest = latestInstances();
        using EventOrder = RangeAnalysis::EventOrder;
        const auto *bin = instanceBin();
        instanceTarget = ordered ? std::min<quint64>(shownLimit, instanceCount() - previous.offset) : (bin ? bin->count : 0);
        instanceMatches = 0;
        const auto firstRow = bin ? bin->first : group->row;
        const auto lastRow = bin ? bin->last : group->lastEventRow;
        scopedInstanceScan = !ordered && bin && allowStartScan && query.makeStartScan;
        const bool scanLatest = latest != previous.backwards;
        const int seekStep = ordered && !previous.includeBoundary ? (scanLatest ? -1 : 1) : 0;
        const auto start = previous.offset ? previous.anchor + seekStep : latest ? lastRow : firstRow;
        const auto direction = scanLatest ? EventOrder::LatestFirst : EventOrder::EarliestFirst;
        const auto rows = ordered && query.makeOrderedEventScanInRows ? orderedEventRows(bin) :
            std::vector<RangeAnalysis::EventRowRange>{};
        auto scan = !rows.empty() ? query.makeOrderedEventScanInRows(start, direction, rows) :
            ordered ? query.makeOrderedEventScanFrom(start, direction) :
            scopedInstanceScan ? query.makeStartScan(bin->interval, group->category) : query.makeScan();
        instanceCursor.emplace(ScanCursor{std::move(scan)});
        if (!previous.offset)
            pendingInstances = std::make_unique<InstanceLists>();
        instanceTimer.schedule(0);
    }

    const std::vector<Instance> *instanceSamples() const
    {
        if (!snapshot)
            return nullptr;
        const auto &cache = *instanceSnapshot().instances;
        if (instancePosition.offset)
            return cache.page(instancePageSeries(), instancePosition.offset);
        const auto key = instanceKey();
        if (latestInstances())
            return cache.getLatest(key);
        const auto *lists = cache.get(key);
        if (!lists)
            return nullptr;
        return resultMetric == Metric::Events || instanceOrder->currentIndex() == 1 ? &lists->earliest : &lists->longest;
    }

    void advanceInstances()
    {
        const bool latest = latestInstances();
        const auto *bin = instanceBin();
        const auto &request = instanceQuery();
        const bool events = resultMetric == Metric::Events;
        const auto order = instancePageOrder();
        const bool paged = instancePosition.offset != 0;
        const auto pageLimit = paged ? instancePageLimit(events) : 0;
        const auto interval = bin && events ? bin->interval : RangeAnalysis::Interval{request.start, request.end};
        const bool complete = instanceCursor->advance(interval, [&](const Sample &source, const Instance &sample) {
            if (source.group != instanceGroup || (bin && !bin->contains(sample.start)))
                return false;
            if (paged) {
                const auto &boundary = instancePosition.rankBoundary;
                if (!boundary || order(*boundary, sample) || (instancePosition.includeBoundary && !order(sample, *boundary)))
                    InstanceLists::retain(pendingInstancePage, sample, order, pageLimit);
            } else if (latest) {
                InstanceLists::retain(pendingInstances->latest, sample, {true, true});
            } else {
                pendingInstances->add(sample, events);
            }
            return ++instanceMatches == instanceTarget;
        });
        if (!complete) {
            instanceTimer.schedule(1);
            return;
        }
        if (scopedInstanceScan && instanceMatches != instanceTarget) {
            startInstances(instancePosition, false);
            return;
        }
        instanceCursor.reset();
        auto &cache = *instanceSnapshot().instances;
        const auto key = instanceKey();
        if (paged) {
            if (pendingInstancePage.size() != pageLimit) {
                startInstances({instancePosition.row});
                return;
            }
            cache.storePages(instancePageSeries(), instancePosition.offset, std::move(pendingInstancePage), order);
        } else if (latest) {
            cache.storeLatest(key, std::move(pendingInstances->latest));
            pendingInstances.reset();
        } else {
            cache.store(key, std::move(pendingInstances));
        }
        publishInstances(instancePosition);
    }

    void publishInstances(InstancePosition previous)
    {
        pendingEventOrderOrigin.reset();
        const QSignalBlocker blocker(instances);
        instances->setUpdatesEnabled(false);
        const auto *samples = instanceSamples();
        instancePosition.turn.reset();
        if (instancePosition.offset && samples && !samples->empty()) {
            if (resultMetric == Metric::Events) {
                instancePosition.anchor = samples->front().row;
            } else {
                instancePosition.rankBoundary = samples->front();
            }
            instancePosition.includeBoundary = true;
            instancePosition.backwards = false;
        }
        instances->setRowCount(samples ? int(samples->size()) : 0);
        const bool eventMode = resultMetric == Metric::Events;
        auto *model = instances->model();
        int selected = 0;
        {
            const QSignalBlocker modelBatch(model);
            for (int row = 0; row < instances->rowCount(); ++row) {
                const auto &sample = (*samples)[row];
                if (!previous.turn && sample.row == previous.row)
                    selected = row;
                auto *timestamp = new QTableWidgetItem(timestampText(sample.start));
                timestamp->setData(rowRole, qlonglong(sample.row));
                timestamp->setToolTip(timestamp->text());
                instances->setItem(row, 0, timestamp);
                if (eventMode) {
                    instances->setItem(row, 1, new QTableWidgetItem(QString::number(sample.cpu)));
                    instances->setItem(row, 2, new QTableWidgetItem(QString::number(sample.pid)));
                } else {
                    auto *end = new QTableWidgetItem(timestampText(sample.end));
                    end->setToolTip(end->text());
                    instances->setItem(row, 1, end);
                    instances->setItem(row, 2, new NumberItem(durationText(sample.duration), sample.duration));
                }
            }
        }
        if (instances->rowCount())
            emit model->dataChanged(model->index(0, 0), model->index(instances->rowCount() - 1, instances->columnCount() - 1));
        const auto *bin = instanceBin();
        const auto count = instanceCount();
        const bool paged = canPageInstances() && count > shownLimit;
        auto summary = paged ? (eventMode ? QStringLiteral("%1 · %2 recorded events") : QStringLiteral("%1 · %2 intervals"))
            .arg(instanceGroup).arg(count) :
            (eventMode ? QStringLiteral("%1 · %2 of %3 events") : QStringLiteral("%1 · %2 of %3 intervals")).arg(instanceGroup)
                .arg(instances->rowCount()).arg(count);
        if (bin)
            summary += QStringLiteral(" · %1 → %2 s").arg(timestampText(bin->interval.first), timestampText(bin->interval.second));
        instanceStatus->setText(comparing() ? QStringLiteral("%1 · %2").arg(instanceSide->currentText(), summary) : summary);
        instanceStatus->setToolTip(instanceQuery().description);
        if (instances->rowCount())
            instances->selectRow(selected);
        else
            instances->clearSelection();
        instancePosition.selectedByUser = !previous.turn && previous.selectedByUser && instances->rowCount() &&
            (*samples)[selected].row == previous.row;
        if (previous.turn)
            instances->verticalScrollBar()->setValue(0);
        else if (previous.scroll >= 0)
            instances->verticalScrollBar()->setValue(previous.scroll);
        else if (eventMode && instancePosition.selectedByUser && selected > 0)
            instances->scrollToItem(instances->item(selected, 0));
        instances->setEnabled(true);
        instances->setUpdatesEnabled(true);
        instanceLocate->setEnabled(instances->rowCount() > 0);
        instancePager->showRange(instancePosition.offset, instances->rowCount(), paged ? count : 0);
        instancePager->setEnabled(true);
    }

    void locateInstance(Destination destination)
    {
        if (instanceCursor || !instances->isEnabled())
            return;
        const auto index = instances->currentRow();
        const auto *item = instances->item(index, 0);
        const auto *samples = instanceSamples();
        if (!samples || !item || !item->isSelected())
            return;
        const auto &sample = (*samples)[size_t(index)];
        std::optional<Selection> selection;
        if (destination == Destination::MatchingEvents) {
            const auto &request = instanceQuery();
            const auto *bin = instanceBin();
            selection = Selection{bin ? bin->interval : Interval{request.start, request.end}, request.comparisonCpu, request.clockStream};
        }
        locate(resultMetric, sample.row, {sample.start, sample.end}, destination, selection);
    }

    void locateSelected(Destination destination, int column = -1)
    {
        const auto target = selectedGroup(column < 0 ? table->currentColumn() : column);
        if (!target)
            return;
        std::optional<Selection> selection;
        if (destination == Destination::MatchingEvents) {
            const auto &request = sideSnapshot(target->baseline).request;
            selection = Selection{{request.start, request.end}, request.comparisonCpu, request.clockStream};
        }
        locate(resultMetric, target->group->row, target->group->interval, destination, selection);
    }

    Prepare prepare;
    Locate locate;
    RangesChanged rangesChanged;
    ZoomInterval zoomInterval;
    BrowseInterval browseInterval;
    CanOpenCallTree canOpenCallTree;
    OpenCallTree openCallTree;
    const PanelKind kind;
    QComboBox *metric, *scope, *eventSource, *eventCpu, *activityCpu, *category, *comparisonUnits, *groupDuration;
    std::function<void(int)> selectEventSource;
    QPushButton *analyze, *browse, *baselineButton;
    QPushButton *browseRange = nullptr;
    QPushButton *callTreeRange = nullptr;
    LocateButton *showLongest, *instanceLocate;
    QLineEdit *search;
    QLabel *status, *overviewScope;
    AnalysisSummary *summary;
    QToolButton *fitBaselineRange = nullptr, *fitCurrentRange = nullptr;
    QPushButton *overviewBack, *backToGroups;
    QAction *backAction;
    AnalysisGroupTable *table;
    QWidget *groupResults;
    PageFooter *groupPager, *instancePager;
    qsizetype groupOffset = 0;
    QStackedWidget *pages, *results;
    QWidget *groupPage, *instancePage;
    QScrollArea *overviewPage;
    struct OverviewRow { QLabel *body; QPushButton *open; };
    std::array<OverviewRow, overviewMetrics.size()> overviewRows;
    std::optional<Overview> overview;
    QComboBox *instanceOrder, *instanceSide;
    QComboBox *distributionBin;
    QPushButton *distributionButton, *zoomBin, *analyzeBin;
    QToolButton *peakBin;
    QCheckBox *compareRates;
    QWidget *distributionPanel;
    TimeBars *eventBars;
    QLabel *distributionStatus, *comparisonStatus;
    std::array<BinPanel, 2> binPanels;
    QLabel *instanceStatus;
    AnalysisInstanceTable *instances;
    std::optional<int> closedInstanceScroll;
    AnalysisTimer timer, rankTimer, instanceTimer, distributionTimer;
    Metric resultMetric = Metric::Calls;
    Metric categoryMetric = Metric::Calls;
    Category categoryFilter;
    std::vector<Category> categoryOptions;
    Categories collectingCategories;
    std::optional<Query> query;
    std::optional<ScanCursor> cursor, instanceCursor;
    std::shared_ptr<InstanceCache> collectingInstances;
    std::optional<Selection> selection;
    struct Reorder {
        std::optional<Selection> request;
        std::optional<int64_t> requestOffset, selectionOffset;
        std::optional<EventView> view = {};
        struct Anchors {
            const kshark_entry *selected = nullptr, *pageStart = nullptr, *rankBoundary = nullptr;
            std::array<const kshark_entry *, 2> turn{};
        };
        std::array<Anchors, 2> anchors = {};
        std::optional<int64_t> countedOffset = {};
        std::optional<Selection> baseline = {};
        std::optional<int64_t> baselineOffset = {};
        bool wholeCurrent = false, wholeBaseline = false;
        bool resumeCurrent = false, resumeBaseline = false;
        struct OverviewView {
            struct MetricView {
                std::optional<TaskScope> scope;
                std::optional<int> cpu;
                std::optional<GroupView> view;
                bool resumeCpu = false;
            };
            std::array<MetricView, overviewMetrics.size()> metrics;
            QString previousFilter;
            std::optional<Metric> drill;
            int scroll = 0;
        };
        std::optional<OverviewView> overview = {};
    };
    std::optional<Reorder> eventReorder;
    std::optional<EventView> eventViewToRestore;
    std::optional<EventInstanceView> deferredEventInstances;
    std::optional<InstancePosition> eventBinReading;
    Groups groups;
    std::vector<CachedQuery> recentEventQueries, recentTaskQueries;
    std::optional<Snapshot> snapshot;
    std::optional<Baseline> baseline;
    std::optional<BaselineRefresh> eventBaselineRefresh;
    std::optional<Ranking> ranking;
    std::vector<GroupWindow> groupWindows;
    QString groupCountSummary;
    QString instanceGroup;
    std::unique_ptr<InstanceLists> pendingInstances;
    std::vector<Instance> pendingInstancePage;
    std::optional<ScanCursor> distributionCursor;
    std::optional<TimeDistribution> displayedDistribution, comparedDistribution;
    std::unique_ptr<TimeDistribution> pendingDistribution;
    quint64 distributionTarget = 0;
    int restoreDistributionBin = -1;
    bool scanningBaseline = false, eventsOnly = false;
    bool focusEventResults = false;
    Metric timelineMetric = Metric::Calls;
    quint64 instanceTarget = 0, instanceMatches = 0;
    bool scopedInstanceScan = false;
    InstancePosition instancePosition;
    std::optional<InstancePosition> pendingEventOrderOrigin;
    std::array<InstanceReading, 2> readings;
    size_t readingSide = 0;
    bool eventInstanceOrder = false;
    Columns columns = Columns::Intervals;
    int eventCpuStream = -1;
    QVector<int> eventCpus;
    int activityCpuStream = -1, selectedActivityCpu = followTimelineCpu, selectedResumeCpu = followTimelineCpu;
    std::vector<int> activityCpus;
    int sortColumn = 2;
    Qt::SortOrder sortOrder = Qt::DescendingOrder;
};

RangeAnalysis::RangeAnalysis(QWidget *parent, Prepare prepare, Locate locate, RangesChanged rangesChanged, ZoomInterval zoomInterval,
                             BrowseInterval browseInterval)
    : RangeAnalysis(parent, std::move(prepare), std::move(locate), std::move(rangesChanged), std::move(zoomInterval),
                    std::move(browseInterval), PanelKind::Workspace)
{}

RangeAnalysis::RangeAnalysis(QWidget *parent, Prepare prepare, Locate locate, RangesChanged rangesChanged, ZoomInterval zoomInterval,
                             BrowseInterval browseInterval, PanelKind kind)
    : QWidget(parent), state(std::make_unique<State>(this, std::move(prepare), std::move(locate), std::move(rangesChanged),
                                                   std::move(zoomInterval), std::move(browseInterval), kind))
{
    setObjectName(kind == PanelKind::Workspace ? QStringLiteral("funcgraph-range-analysis") : QStringLiteral("funcgraph-range-bin-analysis"));
}

RangeAnalysis::~RangeAnalysis() = default;

void RangeAnalysis::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    state->setWorkSuspended(false);
}

void RangeAnalysis::hideEvent(QHideEvent *event)
{
    state->setWorkSuspended(true);
    QWidget::hideEvent(event);
}

QAction *RangeAnalysis::localBackAction() const { return state->backAction; }

void RangeAnalysis::setDistributionHover(DistributionHover hover) { state->eventBars->setHoverCallback(std::move(hover)); }

void RangeAnalysis::setCallTreeNavigation(CanOpenCallTree available, OpenCallTree open)
{
    state->setCallTreeNavigation(std::move(available), std::move(open));
}

void RangeAnalysis::clearTask(const QString &message) { state->clearTask(message); }
void RangeAnalysis::setEventsOnly(bool enabled) { state->setEventsOnly(enabled); }
bool RangeAnalysis::prepareReorder(const ClockOffset &offset, const EventAnchor &anchor) { return state->prepareReorder(offset, anchor); }
void RangeAnalysis::restoreReorder(const ClockOffset &offset, const EventRow &row) { state->restoreReorder(offset, row); }
void RangeAnalysis::setEventSources(const std::vector<EventSource> &sources, int selected, std::function<void(int)> select)
{
    state->setEventSources(sources, selected, std::move(select));
}
void RangeAnalysis::setEventCpus(int stream, const QVector<int> &cpus) { state->setEventCpus(stream, cpus); }
void RangeAnalysis::setActivityCpus(int stream, std::vector<int> cpus) { state->setActivityCpus(stream, std::move(cpus)); }
void RangeAnalysis::analyzeViewport(std::optional<Metric> preferredMetric) { state->analyzeViewport(preferredMetric); }
void RangeAnalysis::analyzeEventCpu(int cpu, Scope scope) { state->analyzeEventCpu(cpu, scope); }
void RangeAnalysis::analyzeSelection(Interval interval, const QString &label, std::optional<Metric> preferredMetric,
                                     std::optional<int> cpu, std::optional<int> clockStream)
{
    state->analyzeSelection(interval, label, preferredMetric, cpu, clockStream);
}

} // namespace fg
