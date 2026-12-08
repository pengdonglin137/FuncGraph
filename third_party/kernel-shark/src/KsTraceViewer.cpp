// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsTraceViewer.cpp
 *  @brief   KernelShark Trace Viewer widget.
 */

// C++
#include <algorithm>
#include <cstdlib>
#include <memory>

#include <QActionGroup>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMetaMethod>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScopedValueRollback>
#include <QScreen>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QStylePainter>
#include <QToolTip>
#include <QWheelEvent>
#include <QWidgetAction>

// KernelShark
#include "KsQuickContextMenu.hpp"
#include "KsTraceViewer.hpp"
#include "KsWidgetsLib.hpp"
#include "libkshark-tepdata.h"
#include "libkshark-text.h"

namespace {

using EventTaskKey = KsFilterProxyModel::TaskKey;
constexpr auto eventFieldsRevision = "ksEventFieldsRevision";
constexpr int eventTypeCountText = Qt::UserRole + 1;
constexpr int eventTypeUnavailable = Qt::UserRole + 2;

class EmptyEventActions : public QWidget {
public:
	EmptyEventActions(QWidget *navigation, QWidget *recovery)
	{
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		_layout.setContentsMargins(0, 0, 0, 0);
		_layout.setAlignment(Qt::AlignHCenter);
		_layout.addWidget(navigation, 0, Qt::AlignHCenter);
		_layout.addWidget(recovery, 0, Qt::AlignHCenter);
	}

protected:
	bool event(QEvent *event) override
	{
		if ((event->type() == QEvent::Resize || event->type() == QEvent::Show ||
		     event->type() == QEvent::LayoutRequest) && _layout.count() == 2) {
			const auto *navigation = _layout.itemAt(0);
			const auto *recovery = _layout.itemAt(1);
			const int inlineWidth = navigation->sizeHint().width() + _layout.spacing() + recovery->sizeHint().width();
			const bool stack = !navigation->isEmpty() && !recovery->isEmpty() && contentsRect().width() < inlineWidth;
			_layout.setDirection(stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
		}
		return QWidget::event(event);
	}

private:
	QBoxLayout _layout{QBoxLayout::LeftToRight, this};
};

QString eventTypePickerHint()
{
	return KsTraceViewer::tr("Check one or more event types");
}

QString eventTypeSelectionLabel(int selected)
{
	if (!selected)
		return eventTypePickerHint();
	if (selected == 1)
		return KsTraceViewer::tr("1 event type selected");
	return KsTraceViewer::tr("%L1 event types selected").arg(selected);
}

class EventTypeChoiceList final : public QListView
{
public:
	EventTypeChoiceList() : header(this), hint(eventTypePickerHint(), &header), search(&header), addMatches(&header)
	{
		setUniformItemSizes(true);
		auto *layout = new QGridLayout(&header);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(4);
		layout->setColumnStretch(0, 1);
		layout->addWidget(&hint, 0, 0, 1, 2);
		layout->addWidget(&search, 1, 0);
		layout->addWidget(&addMatches, 1, 1);
		hint.setObjectName(QStringLiteral("trace-events-type-hint"));
		search.setObjectName(QStringLiteral("trace-events-type-search"));
		search.setPlaceholderText(KsTraceViewer::tr("Find event types…"));
		search.setAccessibleName(KsTraceViewer::tr("Find event types in this menu"));
		search.setClearButtonEnabled(true);
		addMatches.setObjectName(QStringLiteral("trace-events-type-add-matches"));
		addMatches.setToolTip(KsTraceViewer::tr("Add matching event types without clearing the current selection (Ctrl+Enter)"));
		addMatches.hide();
		QStyleOptionToolButton button;
		const QSize label(addMatches.fontMetrics().horizontalAdvance(KsTraceViewer::tr("Add %L1 matches").arg(99999)),
				  addMatches.fontMetrics().height());
		const auto action = addMatches.style()->sizeFromContents(QStyle::CT_ToolButton, &button, label, &addMatches);
		const int searchWidth = search.minimumSizeHint().width() + action.width() + layout->spacing();
		minSearchWidth = std::max(searchWidth, hint.sizeHint().width()) + 2 * padding;
		setViewportMargins(0, hint.sizeHint().height() + layout->spacing() +
				      std::max(search.sizeHint().height(), action.height()) + 2 * padding, 0, 0);
	}

	QWidget header;
	QLabel hint;
	QLineEdit search;
	QToolButton addMatches;
	int minSearchWidth;

protected:
	void resizeEvent(QResizeEvent *event) override
	{
		QListView::resizeEvent(event);
		const auto bounds = contentsRect().adjusted(padding, padding, -padding, 0);
		header.setGeometry(bounds.x(), bounds.y(), bounds.width(), viewportMargins().top() - 2 * padding);
	}

private:
	static constexpr int padding = 3;
};

class EventTypeChoiceDelegate final : public QStyledItemDelegate
{
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		auto size = QStyledItemDelegate::sizeHint(option, index);
		size.setHeight(std::max(size.height(), option.fontMetrics.height() + 8));
		return size;
	}

	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		QStyleOptionViewItem item(option);
		initStyleOption(&item, index);
		const auto *style = item.widget ? item.widget->style() : QApplication::style();
		const auto content = style->subElementRect(QStyle::SE_ItemViewItemText, &item, item.widget).adjusted(5, 0, -5, 0);
		const auto name = index.row() ? index.data(Qt::UserRole).toString() : KsTraceViewer::tr("All events");
		const auto count = index.data(eventTypeCountText).toString();
		const int countWidth = std::clamp(item.fontMetrics.horizontalAdvance(count), 0, std::max(0, content.width()));
		const int gap = countWidth ? 12 : 0;
		auto nameRect = content;
		nameRect.setWidth(std::max(0, content.width() - countWidth - gap));
		const QRect countRect(content.right() - countWidth + 1, content.top(), countWidth, content.height());
		const bool enabled = item.state.testFlag(QStyle::State_Enabled);
		const auto role = item.state.testFlag(QStyle::State_Selected) ? QPalette::HighlightedText : QPalette::Text;
		item.text.clear();
		painter->save();
		style->drawControl(QStyle::CE_ItemViewItem, &item, painter, item.widget);
		painter->setFont(item.font);
		style->drawItemText(painter, QStyle::visualRect(item.direction, content, nameRect),
				    QStyle::visualAlignment(item.direction, Qt::AlignLeading | Qt::AlignVCenter),
				    item.palette, enabled, item.fontMetrics.elidedText(name, Qt::ElideMiddle, nameRect.width()), role);
		if (countWidth > 0)
			style->drawItemText(painter, QStyle::visualRect(item.direction, content, countRect),
					    QStyle::visualAlignment(item.direction, Qt::AlignTrailing | Qt::AlignVCenter),
					    item.palette, enabled, count, role);
		painter->restore();
	}
};

class EventInfoDelegate final : public QStyledItemDelegate
{
public:
	using QStyledItemDelegate::QStyledItemDelegate;

protected:
	void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
	{
		const auto preview = index.data(KsViewModel::InfoPreviewRole);
		if (!preview.isValid()) {
			QStyledItemDelegate::initStyleOption(option, index);
			option->text = KsViewModel::boundedInfoPreview(option->text);
			return;
		}
		option->index = index;
		option->text = preview.toString();
		if (!option->text.isNull())
			option->features |= QStyleOptionViewItem::HasDisplay;
		const auto foreground = index.data(Qt::ForegroundRole);
		if (foreground.canConvert<QBrush>())
			option->palette.setBrush(QPalette::Text, foreground.value<QBrush>());
		option->backgroundBrush = index.data(Qt::BackgroundRole).value<QBrush>();
		option->styleObject = nullptr;
	}
};

class EventNameDelegate final : public QItemDelegate
{
public:
	using QItemDelegate::QItemDelegate;

protected:
	void drawDisplay(QPainter *painter, const QStyleOptionViewItem &option,
			 const QRect &rect, const QString &text) const override
	{
		const auto *style = option.widget ? option.widget->style() : QApplication::style();
		const int padding = 2 * (style->pixelMetric(QStyle::PM_FocusFrameHMargin, &option, option.widget) + 1);
		const int width = std::max(0, rect.width() - padding);
		if (option.fontMetrics.horizontalAdvance(text) <= width) {
			QItemDelegate::drawDisplay(painter, option, rect, text);
			return;
		}

		const int separator = text.indexOf(QLatin1Char('/'));
		const auto name = separator > 0 && separator + 1 < text.size() ? text.mid(separator + 1) : text;
		const auto label = option.fontMetrics.elidedText(name, Qt::ElideMiddle, width);
		QItemDelegate::drawDisplay(painter, option, rect, label);
	}
};

class EventFieldsActionRow final : public QWidget
{
public:
	EventFieldsActionRow(QWidget *leading, QWidget *trailing, QWidget *parent)
	: QWidget(parent), _leading(leading), _trailing(trailing)
	{
		_layout.setContentsMargins(0, 0, 0, 0);
		_layout.addWidget(leading, 1);
		_layout.addWidget(trailing, 0, Qt::AlignRight);
	}

	QSize minimumSizeHint() const override
	{
		return {qMax(_leading->minimumSizeHint().width(), _trailing->minimumSizeHint().width()),
			_layout.minimumSize().height()};
	}

protected:
	bool event(QEvent *event) override
	{
		if (event->type() == QEvent::Resize || event->type() == QEvent::Show || event->type() == QEvent::LayoutRequest) {
			const int inlineWidth = _leading->sizeHint().width() + _layout.spacing() + _trailing->sizeHint().width();
			const bool stack = width() < inlineWidth;
			const auto direction = stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
			if (direction != _layout.direction()) {
				_layout.setDirection(direction);
				_layout.setStretch(0, stack ? 0 : 1);
				updateGeometry();
			}
		}
		return QWidget::event(event);
	}

private:
	QWidget *_leading;
	QWidget *_trailing;
	QBoxLayout _layout{QBoxLayout::LeftToRight, this};
};

class EventInfoFindBar final : public QWidget
{
public:
	EventInfoFindBar(QPlainTextEdit *body, QDialog *dialog)
	: QWidget(dialog), _body(body), _query(new QLineEdit(this)), _status(new QLabel(this)),
	  _previous(new QToolButton(this)), _next(new QToolButton(this))
	{
		setObjectName(QStringLiteral("trace-event-info-find"));
		_query->setObjectName(QStringLiteral("trace-event-info-query"));
		_query->setPlaceholderText(KsTraceViewer::tr("Find in Info"));
		_query->setAccessibleName(_query->placeholderText());
	_query->setClearButtonEnabled(true);
	_status->setObjectName(QStringLiteral("trace-event-info-find-status"));
	_previous->setObjectName(QStringLiteral("trace-event-info-find-previous"));
	_previous->setArrowType(Qt::UpArrow);
	_previous->setAccessibleName(KsTraceViewer::tr("Previous match"));
	_previous->setToolTip(KsTraceViewer::tr("Previous match (Shift+F3)"));
	_next->setObjectName(QStringLiteral("trace-event-info-find-next"));
	_next->setArrowType(Qt::DownArrow);
	_next->setAccessibleName(KsTraceViewer::tr("Next match"));
		_next->setToolTip(KsTraceViewer::tr("Next match (Enter or F3)"));
		auto *close = new QToolButton(this);
		close->setObjectName(QStringLiteral("trace-event-info-find-close"));
		close->setIcon(style()->standardIcon(QStyle::SP_TitleBarCloseButton));
		close->setAccessibleName(KsTraceViewer::tr("Close Info search"));
		close->setToolTip(close->accessibleName());
		auto *layout = new QHBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->addWidget(_query, 1);
		layout->addWidget(_status);
		layout->addWidget(_previous);
		layout->addWidget(_next);
		layout->addWidget(close);
		connect(_query, &QLineEdit::textChanged, this, [this] { _refresh(true); });
		connect(_query, &QLineEdit::returnPressed, _next, &QToolButton::click);
		connect(_previous, &QToolButton::clicked, this, [this] { _step(true); });
		connect(_next, &QToolButton::clicked, this, [this] { _step(false); });
		const auto closeFind = [this] {
			hide();
			_body->setFocus(Qt::OtherFocusReason);
		};
		connect(close, &QToolButton::clicked, this, closeFind);
		new QShortcut(QKeySequence(Qt::Key_Escape), this, this, closeFind, Qt::WidgetWithChildrenShortcut);
		new QShortcut(QKeySequence::Find, dialog, this, &EventInfoFindBar::reveal);
		new QShortcut(QKeySequence(Qt::Key_F3), dialog, this, [this] { _step(false); });
		new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F3), dialog, this, [this] { _step(true); });
		hide();
	}

	QString query() const { return _query->text(); }

	void reveal()
	{
		if (isHidden()) {
			show();
			_refresh(true);
		}
		_query->setFocus(Qt::ShortcutFocusReason);
		_query->selectAll();
	}

	void documentChanged()
	{
		_match = {};
		_refresh(true);
	}

	void restore(const QString &query, bool open)
	{
		const QSignalBlocker noRefresh(_query);
		_query->setText(query);
		setVisible(open);
		_refresh(false);
	}

private:
	void _refresh(bool select)
	{
		if (isHidden())
			return;
		const auto text = query();
		const auto found = text.isEmpty() ? QTextCursor() : _body->document()->find(text);
		_previous->setEnabled(!found.isNull());
		_next->setEnabled(!found.isNull());
		_status->setText(!text.isEmpty() && found.isNull() ? KsTraceViewer::tr("No matches") : QString());
		if (!select)
			return;
		if (!found.isNull()) {
			_select(found);
		} else if (!_match.isNull()) {
			auto cursor = _body->textCursor();
			if (cursor.selectionStart() == _match.selectionStart() && cursor.selectionEnd() == _match.selectionEnd()) {
				cursor.clearSelection();
				_body->setTextCursor(cursor);
			}
			_match = {};
		}
	}

	void _step(bool backwards)
	{
		if (isHidden() || !_next->isEnabled())
			return;
		auto *document = _body->document();
		const auto cursor = _body->textCursor();
		const auto flags = backwards ? QTextDocument::FindFlags(QTextDocument::FindBackward) : QTextDocument::FindFlags();
		const auto text = query();
		auto found = document->find(text, backwards ? cursor.selectionStart() : cursor.selectionEnd(), flags);
		if (found.isNull())
			found = document->find(text, backwards ? document->characterCount() - 1 : 0, flags);
		if (!found.isNull())
			_select(found);
	}

	void _select(const QTextCursor &match)
	{
		_match = match;
		_body->setTextCursor(match);
		_body->ensureCursorVisible();
	}

	QPlainTextEdit *_body;
	QLineEdit *_query;
	QLabel *_status;
	QToolButton *_previous, *_next;
	QTextCursor _match;
};

class EventTaskList : public QAbstractListModel
{
public:
	explicit EventTaskList(bool multipleStreams) : _multipleStreams(multipleStreams) {}
	static constexpr int SearchMatchRole = Qt::UserRole + 1;

	int rowCount(const QModelIndex &parent = {}) const override
	{
		return parent.isValid() ? 0 : _entries.size();
	}

	QVariant data(const QModelIndex &index, int role) const override
	{
		if (!index.isValid())
			return {};
		if (role == SearchMatchRole)
			return matchesQuery(index.row());
		return role == Qt::DisplayRole ? QVariant(label(index.row())) : QVariant{};
	}

	const QString &label(int row) const
	{
		const auto &entry = _entries.at(row);
		if (entry.label.isNull()) {
			char *comm = kshark_comm_from_pid(entry.key.first, entry.key.second);
			const auto name = comm ? QString::fromLocal8Bit(comm) : KsTraceViewer::tr("Unknown task");
			free(comm);
			entry.label = KsTraceViewer::tr("%1 · PID %2").arg(name).arg(entry.key.second);
			if (_multipleStreams)
				entry.label += KsTraceViewer::tr(" · Stream %1").arg(entry.key.first);
		}
		return entry.label;
	}

	EventTaskKey key(int row) const { return _entries.at(row).key; }

	void setQuery(const QString &text)
	{
		_query = text.trimmed();
		bool valid = false;
		const int pid = _query.toInt(&valid);
		_pid = valid && pid >= 0 ? pid : -1;
		_nameThrough = std::min(searchBatchSize, rowCount());
	}

	bool matchesQuery(int row) const
	{
		if (_query.isEmpty())
			return true;
		return _pid >= 0 ? key(row).second == _pid :
		       row < _nameThrough && label(row).contains(_query, Qt::CaseInsensitive);
	}

	bool nameSearchPending() const
	{
		return _pid < 0 && !_query.isEmpty() && _nameThrough < rowCount();
	}

	void advanceNameSearch()
	{
		if (!nameSearchPending())
			return;
		const int first = _nameThrough;
		_nameThrough += std::min(searchBatchSize, rowCount() - _nameThrough);
		emit dataChanged(index(first), index(_nameThrough - 1), {SearchMatchRole});
	}

	void append(QVector<EventTaskKey>::const_iterator first, QVector<EventTaskKey>::const_iterator last, int stream)
	{
		QVector<Entry> batch;
		batch.reserve(last - first);
		for (; first != last; ++first) {
			const auto &key = *first;
			if (stream >= 0 && stream != key.first)
				continue;
			batch.append({key, {}});
		}
		if (batch.isEmpty())
			return;
		beginInsertRows({}, _entries.size(), _entries.size() + batch.size() - 1);
		_entries += batch;
		endInsertRows();
	}

	void clear()
	{
		beginResetModel();
		_entries.clear();
		_nameThrough = 0;
		endResetModel();
	}

private:
	static constexpr int searchBatchSize = 1024;
	struct Entry { EventTaskKey key; mutable QString label; };
	QVector<Entry> _entries;
	bool _multipleStreams;
	QString _query;
	int _pid = -1;
	int _nameThrough = 0;
};

class EventTaskMatches : public QSortFilterProxyModel
{
public:
	explicit EventTaskMatches(EventTaskList &tasks) : _tasks(tasks)
	{
		setFilterRole(EventTaskList::SearchMatchRole);
		setSourceModel(&tasks);
		sort(0);
	}

	void setQuery(const QString &text)
	{
		_tasks.setQuery(text);
		invalidateFilter();
	}

protected:
	bool filterAcceptsRow(int row, const QModelIndex &) const override
	{
		return _tasks.matchesQuery(row);
	}

	bool lessThan(const QModelIndex &left, const QModelIndex &right) const override
	{
		return _tasks.key(left.row()) < _tasks.key(right.row());
	}

private:
	EventTaskList &_tasks;
};

}

KsEventTypeComboBox::KsEventTypeComboBox()
{
	auto *choices = new EventTypeChoiceList;
	_choiceSearch = &choices->search;
	setView(choices);
	_choiceSearch->installEventFilter(this);
	connect(_choiceSearch, &QLineEdit::textChanged, this, &KsEventTypeComboBox::_filterChoices);
	connect(&choices->addMatches, &QToolButton::clicked, this, &KsEventTypeComboBox::_addMatches);
}

QSize KsEventTypeComboBox::minimumSizeHint() const
{
	auto size = QComboBox::minimumSizeHint();
	QStyleOptionComboBox option;
	initStyleOption(&option);
	const auto metrics = fontMetrics();
	const QSize label(metrics.horizontalAdvance(tr("All events")), metrics.height());
	const int width = style()->sizeFromContents(QStyle::CT_ComboBox, &option, label, this).width();
	size.setWidth(std::min(size.width(), width));
	return size;
}

void KsEventTypeComboBox::paintEvent(QPaintEvent *)
{
	QStyleOptionComboBox option;
	initStyleOption(&option);
	const auto label = _types.isEmpty() ? tr("All events") : _types.size() == 1 ?
		itemData(*_types.cbegin()).toString() : tr("%1 event types").arg(_types.size());
	const int width = style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, this).width();
	const auto metrics = fontMetrics();
	const int separator = label.indexOf(QLatin1Char('/'));
	const bool compact = separator > 0 && metrics.horizontalAdvance(label) > width - 4;
	option.currentText = metrics.elidedText(compact ? label.mid(separator + 1) : label, Qt::ElideMiddle, std::max(0, width - 4));
	QStylePainter painter(this);
	painter.drawComplexControl(QStyle::CC_ComboBox, option);
	painter.drawControl(QStyle::CE_ComboBoxLabel, option);
}

void KsEventFacetComboBox::showPopup()
{
	emit popupOpening();
	preparePopup();
	QComboBox::showPopup();
	if (!view()->isVisible())
		emit popupClosed();
}

void KsEventFacetComboBox::hidePopup()
{
	QComboBox::hidePopup();
	emit popupClosed();
}

void KsEventTypeComboBox::preparePopup()
{
	_pressedType = QPersistentModelIndex();
	const QSignalBlocker block(_choiceSearch);
	_choiceSearch->clear();
	_matchingTypes.clear();
	_updateAddMatches();
	auto *list = static_cast<EventTypeChoiceList *>(view());
	list->installEventFilter(this);
	list->viewport()->installEventFilter(this);
	const auto metrics = list->fontMetrics();
	const int roomForCount = metrics.horizontalAdvance(QStringLiteral(" · 0,000,000,000"));
	int longest = 0;
	for (int index = 0; index < count(); ++index) {
		const bool hidden = !_types.contains(index) &&
		                    !model()->index(index, modelColumn(), rootModelIndex()).flags().testFlag(Qt::ItemIsEnabled);
		if (list->isRowHidden(index) != hidden)
			list->setRowHidden(index, hidden);
		if (!hidden) {
			const auto label = index ? itemData(index).toString() : tr("All events");
			const auto countLabel = itemData(index, eventTypeCountText).toString();
			const int countWidth = countLabel.isEmpty() ? roomForCount : metrics.horizontalAdvance(countLabel) + 12;
			longest = std::max(longest, metrics.horizontalAdvance(label) + countWidth);
		}
	}
	const int padding = style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this) +
		style()->pixelMetric(QStyle::PM_IndicatorWidth, nullptr, this) + 28;
	const int available = screen()->availableGeometry().width() - padding;
	const auto hintMetrics = list->hint.fontMetrics();
	const int summaryWidth = std::max(hintMetrics.horizontalAdvance(eventTypeSelectionLabel(1)),
					  hintMetrics.horizontalAdvance(eventTypeSelectionLabel(std::max(2, count() - 1))));
	list->setMinimumWidth(std::min(available, std::max({list->minSearchWidth, longest + padding, summaryWidth + padding})));
}

void KsEventTypeComboBox::_filterChoices(const QString &text)
{
	auto *list = static_cast<EventTypeChoiceList *>(view());
	const auto query = text.trimmed();
	const auto current = list->currentIndex();
	const int rowCount = count();
	_matchingTypes.clear();
	for (int row = 1; row < rowCount; ++row) {
		const auto index = model()->index(row, modelColumn(), rootModelIndex());
		const bool available = _types.contains(row) || index.flags().testFlag(Qt::ItemIsEnabled);
		const bool hidden = !available || !itemData(row).toString().contains(query, Qt::CaseInsensitive);
		if (list->isRowHidden(row) != hidden)
			list->setRowHidden(row, hidden);
		if (!query.isEmpty() && !hidden)
			_matchingTypes.append(row);
	}
	if (current.isValid() && list->isRowHidden(current.row()))
		list->setCurrentIndex(model()->index(0, modelColumn(), rootModelIndex()));
	_updateAddMatches();
}

void KsEventTypeComboBox::_refreshTypeSearch()
{
	if (!view()->isVisible())
		return;
	if (!_choiceSearch->text().trimmed().isEmpty()) {
		_filterChoices(_choiceSearch->text());
		return;
	}
	auto *list = static_cast<EventTypeChoiceList *>(view());
	for (int row = 1; row < count(); ++row)
		if (list->isRowHidden(row) && model()->index(row, modelColumn(), rootModelIndex()).flags().testFlag(Qt::ItemIsEnabled))
			list->setRowHidden(row, false);
}

void KsEventTypeComboBox::_updateAddMatches()
{
	auto &button = static_cast<EventTypeChoiceList *>(view())->addMatches;
	const bool searching = !_choiceSearch->text().trimmed().isEmpty();
	button.setVisible(searching);
	if (!searching)
		return;
	const auto missing = std::count_if(_matchingTypes.cbegin(), _matchingTypes.cend(),
					   [this](int row) { return !_types.contains(row); });
	button.setEnabled(missing > 0);
	button.setText(_matchingTypes.isEmpty() ? tr("No matches") : missing == 0 ? tr("Matches added") :
		       missing == 1 ? tr("Add 1 match") : tr("Add %L1 matches").arg(missing));
}

void KsEventTypeComboBox::_addMatches()
{
	if (!view()->isVisible() || _matchingTypes.isEmpty())
		return;
	auto types = _types;
	for (int row : _matchingTypes)
		types.insert(row);
	if (types != _types) {
		setTypeIndexes(types);
		emit checkedTypesChanged();
	}
	_choiceSearch->setFocus(Qt::OtherFocusReason);
}

QStringList KsEventTypeComboBox::typeNames() const
{
	QStringList names;
	for (int index : _types)
		names.append(itemData(index).toString());
	names.sort();
	return names;
}

QSet<int> KsEventTypeComboBox::indexesForNames(const QString &names) const
{
	QSet<int> result;
	for (const auto &name : names.split(QLatin1Char('\n'))) {
		const int index = findData(name);
		if (index > 0)
			result.insert(index);
	}
	return result;
}

void KsEventTypeComboBox::addType(const QString &name)
{
	const int index = count();
	addItem(index ? name : tr("All events"), name);
	if (auto *items = qobject_cast<QStandardItemModel *>(model())) {
		auto *item = items->item(index);
		item->setCheckable(true);
		item->setCheckState(index ? Qt::Unchecked : Qt::Checked);
	}
}

void KsEventTypeComboBox::setTypeCounts(const QVector<int> &counts)
{
	auto *items = qobject_cast<QStandardItemModel *>(model());
	const int rows = count();
	if (!items || !rows || (!counts.isEmpty() && counts.size() != rows))
		return;

	const auto countLabel = tr("%1 · %2");
	const auto unavailableHint = tr("No events of this type match the other Events filters");
	{
		const QSignalBlocker block(items);
		for (int index = 0; index < rows; ++index) {
			auto *item = items->itemFromIndex(items->index(index, modelColumn(), rootModelIndex()));
			const auto name = index ? item->data(Qt::UserRole).toString() : tr("All events");
			const bool unavailable = index && !counts.isEmpty() && !counts[index];
			const auto number = counts.isEmpty() ? QString() : QStringLiteral("%L1").arg(counts[index]);
			const auto text = number.isEmpty() ? name : countLabel.arg(name, number);
			item->setText(text);
			item->setData(number.isEmpty() ? QVariant() : QVariant(number), eventTypeCountText);
			item->setData(unavailable ? QVariant(true) : QVariant(), eventTypeUnavailable);
			item->setEnabled(!unavailable || _types.contains(index));
			item->setToolTip(unavailable ? text + QLatin1Char('\n') + unavailableHint : text);
		}
	}
	emit items->dataChanged(items->index(0, modelColumn(), rootModelIndex()),
				items->index(rows - 1, modelColumn(), rootModelIndex()));
	if (!counts.isEmpty())
		_refreshTypeSearch();
}

void KsEventTypeComboBox::setTypeIndexes(const QSet<int> &types)
{
	if (_types == types)
		return;
	const auto previous = _types;
	_types = types;
	const QSignalBlocker block(this);
	bool lostUnavailableType = false;
	if (auto *items = qobject_cast<QStandardItemModel *>(model())) {
		const auto setChecked = [items, &lostUnavailableType](int index, bool checked) {
			auto *item = items->item(index);
			const bool unavailable = item->data(eventTypeUnavailable).toBool();
			item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
			item->setEnabled(checked || !unavailable);
			lostUnavailableType |= !checked && unavailable;
		};
		if (previous.isEmpty() != _types.isEmpty())
			setChecked(0, _types.isEmpty());
		for (int index : previous)
			if (!_types.contains(index))
				setChecked(index, false);
		for (int index : _types)
			if (!previous.contains(index))
				setChecked(index, true);
	}
	setCurrentIndex(_types.isEmpty() ? 0 : *std::min_element(_types.cbegin(), _types.cend()));
	setToolTip(_types.isEmpty() ? eventTypePickerHint() : typeNames().join(QLatin1Char('\n')));
	setAccessibleDescription(toolTip());
	static_cast<EventTypeChoiceList *>(view())->hint.setText(eventTypeSelectionLabel(_types.size()));
	if (view()->isVisible()) {
		if (lostUnavailableType)
			_refreshTypeSearch();
		else
			_updateAddMatches();
	}
	update();
}

void KsEventTypeComboBox::_toggleType(const QModelIndex &index)
{
	if (!index.isValid() || !index.flags().testFlag(Qt::ItemIsEnabled))
		return;
	auto types = _types;
	if (index.row() == 0)
		types.clear();
	else if (!types.remove(index.row()))
		types.insert(index.row());
	if (types != _types) {
		setTypeIndexes(types);
		emit checkedTypesChanged();
	}
	if (!static_cast<EventTypeChoiceList *>(view())->isRowHidden(index.row()))
		view()->setCurrentIndex(index);
}

void KsEventTypeComboBox::keyPressEvent(QKeyEvent *event)
{
	const auto modifiers = event->modifiers() & ~Qt::KeypadModifier;
	const int key = event->key();
	const bool arrow = key == Qt::Key_Up || key == Qt::Key_Down;
	if ((modifiers == Qt::NoModifier &&
	     (arrow || key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter ||
	      key == Qt::Key_F4 || key == Qt::Key_Home || key == Qt::Key_End ||
	      key == Qt::Key_PageUp || key == Qt::Key_PageDown)) || (modifiers == Qt::AltModifier && arrow)) {
		event->accept();
		if (!event->isAutoRepeat() && !view()->isVisible())
			showPopup();
		return;
	}
	QWidget::keyPressEvent(event);
}

void KsEventTypeComboBox::wheelEvent(QWheelEvent *event)
{
	event->ignore();
}

bool KsEventTypeComboBox::eventFilter(QObject *object, QEvent *event)
{
	if (object == _choiceSearch && event->type() == QEvent::KeyPress) {
		const auto *key = static_cast<QKeyEvent *>(event);
		if (key->key() == Qt::Key_Escape) {
			hidePopup();
			return true;
		}
		if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
		    key->modifiers().testFlag(Qt::ControlModifier)) {
			if (!key->isAutoRepeat())
				_addMatches();
			return true;
		}
		if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
			auto *list = static_cast<QListView *>(view());
			for (int row = 1; row < count(); ++row) {
				const auto index = model()->index(row, modelColumn(), rootModelIndex());
				if (list->isRowHidden(row) || !index.flags().testFlag(Qt::ItemIsEnabled))
					continue;
				list->setCurrentIndex(index);
				list->scrollTo(index);
				list->setFocus(Qt::TabFocusReason);
				break;
			}
			return true;
		}
	}
	if (view()->isVisible() && (object == view() || object == view()->viewport())) {
		if (object == view()->viewport() && (event->type() == QEvent::MouseButtonPress ||
		    event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick)) {
			const auto *mouse = static_cast<QMouseEvent *>(event);
			if (mouse->button() == Qt::LeftButton) {
				const auto index = view()->indexAt(mouse->pos());
				if (event->type() == QEvent::MouseButtonRelease) {
					const bool sameChoice = index.isValid() && _pressedType == index;
					_pressedType = QPersistentModelIndex();
					if (sameChoice)
						_toggleType(index);
				} else {
					_pressedType = index;
				}
				return true;
			}
		} else if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease ||
			   event->type() == QEvent::ShortcutOverride) {
			const auto *key = static_cast<QKeyEvent *>(event);
			if (key->key() == Qt::Key_F && key->modifiers() == Qt::ControlModifier) {
				event->accept();
				if (event->type() == QEvent::KeyPress) {
					_choiceSearch->setFocus(Qt::ShortcutFocusReason);
					_choiceSearch->selectAll();
				}
				return true;
			}
			if (key->key() == Qt::Key_Space || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
				event->accept();
				if (event->type() == QEvent::KeyPress && !key->isAutoRepeat())
					_toggleType(view()->currentIndex());
				return true;
			}
		}
	}
	return KsEventFacetComboBox::eventFilter(object, event);
}

/**
 * Reimplemented handler for mouse press events. Right mouse click events will
 * be ignored. This is done because we want the Right click is being used to
 * open a Context menu.
 */
void KsTableView::mousePressEvent(QMouseEvent *e) {
	if(e->button() == Qt::RightButton)
		return;

	QTableView::mousePressEvent(e);
}

KsTableView::KsTableView(QWidget *parent)
: QTableView(parent),
  _returnToEvent(tr("Bring selected event into view"), this)
{
	viewport()->setMouseTracking(true);
	_returnToEvent.setObjectName(QStringLiteral("trace-events-return-selection"));
	_returnToEvent.setToolTip(tr("Scroll back to the selected event without moving the timeline or markers (C in Events)."));
	_returnToEvent.hide();
	_returnToEventRefresh.setSingleShot(true);
	connect(&_returnToEventRefresh, &QTimer::timeout, this, &KsTableView::_updateReturnToEvent);
	connect(&_returnToEventRefresh, &QTimer::timeout, this, [this] { _updateHoverRow(); });
	connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
		if (_hoverScreenPoint)
			_updateHoverRow();
		_queueReturnToEventUpdate();
	});
	connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, &KsTableView::_queueReturnToEventUpdate);
	connect(&_returnToEvent, &QPushButton::clicked, this, [this] {
		if (revealCurrentRow())
			setFocus(Qt::OtherFocusReason);
	});
}

bool KsTableView::revealCurrentRow()
{
	const int row = _selectedCurrentRow();
	if (row < 0)
		return false;
	emit readingPositionRequested();
	const int top = rowViewportPosition(row);
	if (top < 0 || top + rowHeight(row) > viewport()->height()) {
		const int horizontal = horizontalScrollBar()->value();
		scrollToEventRow(row, EventScroll::Center);
		horizontalScrollBar()->setValue(horizontal);
		_queueReturnToEventUpdate();
	}
	return true;
}

int KsTableView::_selectedCurrentRow() const
{
	const auto index = currentIndex();
	return index.isValid() && selectionModel() && selectionModel()->isSelected(index) ? index.row() : -1;
}

void KsTableView::_queueReturnToEventUpdate()
{
	if (isVisible() && !_returnToEventRefresh.isActive())
		_returnToEventRefresh.start(0);
}

void KsTableView::_updateReturnToEvent()
{
	const int row = _selectedCurrentRow();
	const auto bounds = viewport()->rect();
	const int top = row >= 0 ? rowViewportPosition(row) : 0;
	const bool visible = row >= 0 && top < bounds.height() && top + rowHeight(row) > 0;
	if (!isVisible() || row < 0 || visible) {
		_returnToEvent.hide();
		return;
	}
	constexpr int margin = 6;
	const auto size = _returnToEvent.sizeHint();
	if (size.width() + 2 * margin > bounds.width() || size.height() + 2 * margin > bounds.height()) {
		_returnToEvent.hide();
		return;
	}
	const auto corner = viewport()->mapTo(this, bounds.bottomRight());
	const QRect geometry(corner - QPoint(size.width() + margin - 1, size.height() + margin - 1), size);
	if (geometry != _returnToEvent.geometry())
		_returnToEvent.setGeometry(geometry);
	if (_returnToEvent.isHidden()) {
		_returnToEvent.show();
		_returnToEvent.raise();
	}
}

void KsTableView::reset()
{
	_dismissInfoPreview();
	_linkedHoverRow = -1;
	_setHoverRow(-1);
	QTableView::reset();
	_updateHoverRow(std::nullopt, true);
	_queueReturnToEventUpdate();
}

void KsTableView::finishTimelineHoverUpdate(bool rowsSlid)
{
	_updatingTimelineHover = false;
	if (rowsSlid) {
		if (!_infoPreviewText.isEmpty()) {
			const auto visible = visualRect(_infoPreviewCell).intersected(viewport()->rect());
			if (!_infoPreviewCell.isValid() || visible != _infoPreviewRect ||
			    !visible.contains(viewport()->mapFromGlobal(QCursor::pos())))
				_dismissInfoPreview();
		}
		_linkedHoverRow = -1;
	}
	_updateHoverRow(std::nullopt, true);
	_queueReturnToEventUpdate();
}

void KsTableView::selectionChanged(const QItemSelection &selected, const QItemSelection &deselected)
{
	QTableView::selectionChanged(selected, deselected);
	_queueReturnToEventUpdate();
}

void KsTableView::keyPressEvent(QKeyEvent *event)
{
	if (hasFocus() && event->matches(QKeySequence::Copy) &&
	    selectionModel() && selectionModel()->hasSelection()) {
		emit copyRequested();
		event->accept();
		return;
	}

	const auto previous = currentIndex();
	const bool wasSelected = selectionModel() && selectionModel()->isSelected(previous);
	{
		const auto key = event->key();
		const bool vertical = key == Qt::Key_Up || key == Qt::Key_Down ||
		                      key == Qt::Key_PageUp || key == Qt::Key_PageDown;
		const QScopedValueRollback<bool> browsing(_browsingRows, vertical);
		QTableView::keyPressEvent(event);
	}
	switch (event->key()) {
	case Qt::Key_Up:
	case Qt::Key_Down:
	case Qt::Key_Home:
	case Qt::Key_End:
	case Qt::Key_PageUp:
	case Qt::Key_PageDown: {
		const auto current = currentIndex();
		if (current.isValid() && selectionModel()->isSelected(current) &&
		    (!wasSelected || previous.row() != current.row()))
			emit rowNavigated(current);
		break;
	}
	default:
		break;
	}
}

bool KsTableView::viewportEvent(QEvent *event)
{
	switch (event->type()) {
	case QEvent::Enter: {
		const auto global = QCursor::pos();
		const auto point = viewport()->mapFromGlobal(global);
		if (QApplication::mouseButtons() == Qt::NoButton && viewport()->rect().contains(point)) {
			_hoverScreenPoint = global;
			_updateHoverRow(point);
		}
		break;
	}
	case QEvent::MouseMove:
	case QEvent::MouseButtonRelease: {
		const auto *mouse = static_cast<QMouseEvent *>(event);
		if (mouse->buttons() == Qt::NoButton) {
			_hoverScreenPoint = mouse->spontaneous() ? mouse->globalPos() : viewport()->mapToGlobal(mouse->pos());
			_updateHoverRow(mouse->pos());
			if (event->type() == QEvent::MouseMove)
				return true;
		}
		break;
	}
	case QEvent::HoverEnter:
	case QEvent::HoverMove:
		return true;
	case QEvent::MouseButtonPress:
	case QEvent::ContextMenu:
	case QEvent::Leave:
	case QEvent::Hide:
		_dismissInfoPreview();
		clearPointerHover();
		break;
	case QEvent::Move:
	case QEvent::Resize:
		_dismissInfoPreview();
		break;
	default:
		break;
	}
	if (event->type() == QEvent::Show || event->type() == QEvent::Move || event->type() == QEvent::Resize)
		_queueReturnToEventUpdate();

	if (event->type() != QEvent::ToolTip)
		return QTableView::viewportEvent(event);

	auto *help = static_cast<QHelpEvent *>(event);
	const auto index = indexAt(help->pos());
	if (!index.isValid() || index.column() != model()->columnCount() - 1)
		return QTableView::viewportEvent(event);

	const auto cachedPreview = index.data(KsViewModel::InfoPreviewRole);
	const QString text = (cachedPreview.isValid() ? cachedPreview : index.data()).toString();
	const QRect cell = visualRect(index);
	const QRect visible = cell.intersected(viewport()->rect());
	const int margin = style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, this) + 1;
	constexpr int maxChars = 480;
	constexpr int maxLines = 6;
	QString preview = text.left(maxChars);
	const bool multiline = preview.contains(QLatin1Char('\n'));
	if (text.isEmpty() ||
	    (text.size() <= maxChars && !multiline && visible.left() == cell.left() &&
	     fontMetrics().horizontalAdvance(text) <= visible.width() - 2 * margin)) {
		_infoPreviewText.clear();
		_infoPreviewCell = QPersistentModelIndex();
		QToolTip::hideText();
		event->ignore();
		return true;
	}

	int newline = -1;
	for (int line = 0; line < maxLines; ++line) {
		newline = preview.indexOf(QLatin1Char('\n'), newline + 1);
		if (newline < 0)
			break;
	}
	if (newline >= 0)
		preview.truncate(newline);
	if (preview.size() < text.size()) {
		if (!preview.isEmpty() && preview.at(preview.size() - 1).isHighSurrogate())
			preview.chop(1);
		preview += QChar(0x2026);
	}
	const auto html = preview.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
	const auto hint = tr("Double-click to read all recorded fields.").toHtmlEscaped();
	_infoPreviewText = QStringLiteral("<p>%1</p><small>%2</small>").arg(html, hint);
	_infoPreviewCell = index;
	_infoPreviewRect = visible;
	QToolTip::showText(help->globalPos(), _infoPreviewText, viewport(), visible);
	return true;
}

void KsTableView::_dismissInfoPreview()
{
	if (!_infoPreviewText.isEmpty() && QToolTip::text() == _infoPreviewText)
		QToolTip::hideText();
	_infoPreviewText.clear();
	_infoPreviewCell = QPersistentModelIndex();
}

void KsTableView::moveEvent(QMoveEvent *event)
{
	_dismissInfoPreview();
	QTableView::moveEvent(event);
	_queueReturnToEventUpdate();
}

void KsTableView::_updateHoverRow(std::optional<QPoint> local, bool rowsRemapped)
{
	if (_updatingTimelineHover)
		return;
	std::optional<int> row;
	if (_hoverScreenPoint) {
		const auto point = local ? *local : viewport()->mapFromGlobal(*_hoverScreenPoint);
		if (viewport()->rect().contains(point))
			row = rowAt(point.y());
	}
	_setHoverRow(row.value_or(_linkedHoverRow));
	if (_pointerHoverRow == row && !rowsRemapped)
		return;
	_pointerHoverRow = row;
	auto sourceRow = row;
	if (row && *row >= 0)
		if (const auto *proxy = qobject_cast<const QAbstractProxyModel *>(model()))
			sourceRow = proxy->mapToSource(proxy->index(*row, 0)).row();
	if (_pointerHoverSourceRow != sourceRow) {
		_pointerHoverSourceRow = sourceRow;
		emit pointerHoverChanged();
	}
}

void KsTableView::clearPointerHover()
{
	_hoverScreenPoint.reset();
	_updateHoverRow();
}

void KsTableView::setLinkedHoverRow(int row)
{
	if (_linkedHoverRow == row)
		return;
	_linkedHoverRow = row;
	_updateHoverRow();
}

void KsTableView::_setHoverRow(int row)
{
	if (row == _hoverRow)
		return;
	viewport()->update(_hoverRowRect(_hoverRow));
	_hoverRow = row;
	viewport()->update(_hoverRowRect(_hoverRow));
}

QRect KsTableView::_hoverRowRect(int row) const
{
	if (!model() || row < 0 || row >= model()->rowCount())
		return {};
	return {0, rowViewportPosition(row), viewport()->width(), rowHeight(row)};
}

void KsTableView::scrollContentsBy(int dx, int dy)
{
	if ((dx || dy) && !_updatingTimelineHover)
		_dismissInfoPreview();
	QTableView::scrollContentsBy(dx, dy);
	if (dx && _hoverRow >= 0)
		viewport()->update(_hoverRowRect(_hoverRow));
}

void KsTableView::paintEvent(QPaintEvent *event)
{
	QTableView::paintEvent(event);
	const QRect row = _hoverRowRect(_hoverRow);
	if (!event->region().intersects(row))
		return;

	const bool selected = selectionModel() && selectionModel()->isRowSelected(_hoverRow, rootIndex());
	const auto info = model()->index(_hoverRow, model()->columnCount() - 1, rootIndex());
	const auto markerBackground = info.data(Qt::BackgroundRole).value<QColor>();
	auto accent = QApplication::palette().color(QPalette::Active, QPalette::Highlight);
	constexpr int accentWidth = 2;
	QPainter painter(viewport());
	if (selected || markerBackground.isValid()) {
		const auto background = selected ? palette().color(QPalette::Highlight) : markerBackground;
		accent = qGray(background.rgb()) < 128 ? Qt::white : Qt::black;
		if (row.height() > 1 && row.width() > accentWidth) {
			auto outline = accent;
			outline.setAlphaF(0.42);
			painter.fillRect(row.left() + accentWidth, row.bottom() - 1,
					 row.width() - accentWidth, 1, outline);
		}
	} else {
		auto tint = accent;
		tint.setAlphaF(0.16);
		painter.fillRect(row, tint);
	}
	accent.setAlphaF(0.85);
	painter.fillRect(QRect(row.topLeft(), QSize(accentWidth, row.height())), accent);
}

void KsTableView::scrollTo(const QModelIndex &index, ScrollHint hint)
{
	if (!_browsingRows || hint != EnsureVisible) {
		QTableView::scrollTo(index, hint);
		return;
	}

	executeDelayedItemsLayout();
	if (index.isValid() && !isRowHidden(index.row()))
		_ensureEventRowVisible(index.row());
}

void KsTableView::_ensureEventRowVisible(int row)
{
	const int height = rowHeight(row);
	if (height <= 0)
		return;

	const int top = rowViewportPosition(row);
	const int viewportHeight = viewport()->height();
	const int overflow = top + height - viewportHeight;
	if (top >= 0 && overflow <= 0)
		return;

	const bool alignTop = top < 0 || height >= viewportHeight;
	auto *scroll = verticalScrollBar();
	if (verticalScrollMode() == ScrollPerPixel) {
		scroll->setValue(scroll->value() + (alignTop ? top : overflow));
		return;
	}

	const auto *header = verticalHeader();
	int firstVisible = header->visualIndex(row);
	if (!alignTop) {
		const int clipped = header->logicalIndexAt(overflow);
		if (clipped >= 0) {
			const int roundUp = header->sectionViewportPosition(clipped) < overflow ? 1 : 0;
			firstVisible = std::min(firstVisible, header->visualIndex(clipped) + roundUp);
		}
	}
	scroll->setValue(firstVisible);
}

void KsTableView::scrollToEventRow(int row, EventScroll mode)
{
	if (mode == EventScroll::Keep)
		return;

	executeDelayedItemsLayout();
	const auto *header = verticalHeader();
	const int height = header->sectionSize(row);
	if (height <= 0)
		return;
	const int available = viewport()->height();
	if (mode == EventScroll::RevealMatch) {
		const int top = header->sectionViewportPosition(row);
		if (top >= -2 * height && top <= available + height) {
			_ensureEventRowVisible(row);
			return;
		}
	}
	const int inset = mode != EventScroll::Top ? std::max(0, (available - height) / 2) : 0;
	const int offset = verticalScrollMode() == ScrollPerPixel ?
		header->sectionPosition(row) - inset : header->visualIndex(row) - inset / height;
	verticalScrollBar()->setValue(offset);
}

/** Create a default (empty) Trace viewer widget. */
KsTraceViewer::KsTraceViewer(QWidget *parent)
: KsWidgetsLib::KsDataWidget(parent),
  _view(this),
  _model(this),
  _proxyModel(this),
  _itemDelegate(this),
  _searchBar(this),
  _searchCriteria(&_searchBar),
  _eventFilters(&_searchCriteria),
  _searchQuery(&_searchCriteria),
  _searchActions(&_searchBar),
  _searchResults(&_searchActions),
  _eventActions(&_searchActions),
  _searchFSM(this),
  _graphFollowsCheckBox(tr("Move timeline"), this),
  _graphFollows(true),
  _mState(nullptr),
  _data(nullptr)
{
	this->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
	this->setMinimumHeight(FONT_HEIGHT * 7);

	_searchBar.setObjectName(QStringLiteral("trace-events-search"));
	_searchBar.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	_searchBar.setLayout(&_searchLayout);
	_searchCriteria.setLayout(&_criteriaLayout);
	_searchActions.setLayout(&_actionLayout);
	_eventFilters.setLayout(&_filterLayout);
	for (QLayout *layout : QList<QLayout *>{&_searchLayout, &_criteriaLayout, &_actionLayout, &_filterLayout}) {
		layout->setSizeConstraint(QLayout::SetNoConstraint);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(6);
	}
	_searchLayout.addWidget(&_searchCriteria, 1);
	_searchLayout.addWidget(&_searchActions);
	_criteriaLayout.addWidget(&_eventFilters);
	_criteriaLayout.addWidget(&_searchQuery, 1);
	_actionLayout.addWidget(&_searchResults, 0, Qt::AlignLeft);
	_actionLayout.addWidget(&_eventActions);
	auto *facets = new QHBoxLayout(&_eventFacets);
	auto *scope = new QHBoxLayout(&_eventScope);
	_filterLayout.addWidget(&_streamFilter, 0, 0, Qt::AlignLeft);
	_filterLayout.addWidget(&_eventFacets, 0, 1, Qt::AlignLeft);
	_filterLayout.addWidget(&_eventScope, 0, 2, Qt::AlignLeft);
	_filterLayout.setColumnStretch(3, 1);
	auto *query = new QBoxLayout(QBoxLayout::LeftToRight, &_searchQuery);
	auto *results = new QBoxLayout(QBoxLayout::LeftToRight, &_searchResults);
	auto *actions = new QBoxLayout(QBoxLayout::LeftToRight, &_eventActions);
	auto *primaryActions = new QBoxLayout(QBoxLayout::LeftToRight, &_eventPrimaryActions);
	auto *contextActions = new QBoxLayout(QBoxLayout::LeftToRight, &_eventContextActions);
	actions->addWidget(&_eventPrimaryActions, 0, Qt::AlignLeft);
	actions->addWidget(&_eventContextActions, 0, Qt::AlignLeft);
	actions->addStretch();
	const QList<QBoxLayout *> rows{facets, scope, query, results, actions, primaryActions, contextActions};
	for (auto *row : rows) {
		row->setContentsMargins(0, 0, 0, 0);
		row->setSpacing(6);
	}
	_searchFSM._searchLineEdit.setMinimumWidth(_searchFSM._searchLineEdit.sizeHint().width());
	_searchFSM.placeControls(query, results);
	_streamFilter.setObjectName(QStringLiteral("trace-events-stream"));
	_streamFilter.setAccessibleName(tr("Filter Events by recording stream"));
	_streamFilter.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	_streamFilter.setMinimumContentsLength(13);
	_streamFilter.setMaxVisibleItems(18);
	_cpuFilter.setObjectName(QStringLiteral("trace-events-cpu"));
	_cpuFilter.setAccessibleName(tr("Filter Events by CPU"));
	_cpuFilter.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	_cpuFilter.setMinimumContentsLength(8);
	_cpuFilter.setMaxVisibleItems(18);
	_cpuChoiceTimer.setInterval(1);
	connect(&_cpuFilter, &KsEventFacetComboBox::popupOpening, this, [this] {
		_refreshTimelineWindow();
		_prepareCpuChoices(true);
	});
	connect(&_cpuFilter, &KsEventFacetComboBox::popupClosed, &_cpuChoiceTimer, &QTimer::stop);
	connect(&_cpuChoiceTimer, &QTimer::timeout, this, [this] { _scanCpuChoices(false); });
	_eventTypeFilter.setObjectName(QStringLiteral("trace-events-type"));
	_eventTypeFilter.setAccessibleName(tr("Filter Events by one or more event types"));
	_eventTypeFilter.setToolTip(eventTypePickerHint());
	_eventTypeFilter.setAccessibleDescription(_eventTypeFilter.toolTip());
	_eventTypeFilter.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	_eventTypeFilter.setMinimumContentsLength(13);
	_eventTypeFilter.setMaxVisibleItems(18);
	_eventTypeFilter.setItemDelegate(new EventTypeChoiceDelegate(&_eventTypeFilter));
	_eventTypeCountTimer.setInterval(1);
	connect(&_eventTypeFilter, &KsEventTypeComboBox::popupOpening, this, [this] {
		_refreshTimelineWindow();
		_prepareEventTypeCounts(true);
	});
	connect(&_eventTypeFilter, &KsEventTypeComboBox::popupClosed, &_eventTypeCountTimer, &QTimer::stop);
	connect(&_eventTypeCountTimer, &QTimer::timeout, this, [this] { _countEventTypes(false); });
	_timeFilterButton.setObjectName(QStringLiteral("trace-events-time"));
	_timeFilterButton.setPopupMode(QToolButton::InstantPopup);
	_timeFilterButton.setToolButtonStyle(Qt::ToolButtonTextOnly);
	_timelineWindowRefresh.setSingleShot(true);
	_timelineWindowRefresh.setTimerType(Qt::PreciseTimer);
	_timelineWindowRefresh.setInterval(16);
	connect(&_timelineWindowRefresh, &QTimer::timeout, this, &KsTraceViewer::_refreshTimelineWindow);
	auto *timeMenu = new QMenu(&_timeFilterButton);
	timeMenu->addSection(tr("Events time scope"));
	_timeMenuSummary = new QLabel(timeMenu);
	_timeMenuSummary->setObjectName(QStringLiteral("trace-events-time-menu-summary"));
	_timeMenuSummary->setTextFormat(Qt::PlainText);
	_timeMenuSummary->setContentsMargins(12, 3, 12, 5);
	auto summaryPalette = _timeMenuSummary->palette();
	summaryPalette.setColor(QPalette::Disabled, QPalette::WindowText, summaryPalette.color(QPalette::Active, QPalette::WindowText));
	_timeMenuSummary->setPalette(summaryPalette);
	auto *summaryAction = new QWidgetAction(timeMenu);
	summaryAction->setDefaultWidget(_timeMenuSummary);
	summaryAction->setEnabled(false);
	timeMenu->addAction(summaryAction);
	auto *timeModes = new QActionGroup(timeMenu);
	auto *allTime = timeMenu->addAction(tr("All time"), this, &KsTraceViewer::showAllEventTimes);
	allTime->setObjectName(QStringLiteral("trace-events-time-all"));
	allTime->setCheckable(true);
	allTime->setToolTip(tr("Remove the time limit from Events. CPU, event type and task filters stay applied."));
	timeModes->addAction(allTime);
	auto *followWindow = timeMenu->addAction(tr("Follow visible timeline"), this, &KsTraceViewer::followTimelineWindow);
	followWindow->setObjectName(QStringLiteral("trace-events-time-follow-window"));
	followWindow->setCheckable(true);
	followWindow->setToolTip(tr("Keep only events in the visible time range as you zoom or pan. Does not move the timeline."));
	timeModes->addAction(followWindow);
	_copyTimeRange = timeMenu->addAction(tr("Copy time range"), this, [this] {
		_refreshTimelineWindow();
		if (_capturedTime) {
			const auto [first, last] = _capturedTime->range;
			QApplication::clipboard()->setText(KsUtils::timelineTimestamp(first) + QLatin1Char('\t') +
							  KsUtils::timelineTimestamp(last));
		}
	});
	_copyTimeRange->setObjectName(QStringLiteral("trace-events-time-copy-range"));
	_copyTimeRange->setToolTip(tr("Copy the inclusive start and end in seconds, separated by a tab."));
	_copyTimeRange->setVisible(false);
	timeMenu->addSection(tr("Set a fixed interval"));
	auto *visible = timeMenu->addAction(tr("Capture visible range"), this, &KsTraceViewer::filterVisibleTimeRequested);
	visible->setObjectName(QStringLiteral("trace-events-time-visible"));
	visible->setToolTip(tr("Capture the current time range once. It stays fixed when you zoom or pan."));
	auto *markers = timeMenu->addAction(tr("Use A/B interval"), this, [this] {
		if (const auto range = _markerTimeRange())
			_captureTimeFilter(CapturedTime{CapturedTime::Source::Markers, *range});
	});
	markers->setObjectName(QStringLiteral("trace-events-time-markers"));
	auto *custom = timeMenu->addAction(tr("Custom range…"), this, [this] { _editTimeFilter(); });
	custom->setObjectName(QStringLiteral("trace-events-time-custom"));
	auto *allTasks = timeMenu->addAction(tr("Include all tasks in this interval"), this, [this] {
		auto time = _capturedTime;
		if (!time || !time->task)
			return;
		time->task.reset();
		if (_syncScope(time))
			_refreshVisibility();
	});
	allTasks->setObjectName(QStringLiteral("trace-events-time-all-tasks"));
	allTasks->setVisible(false);
	auto *restore = timeMenu->addAction(tr("Restore previous filters"), this, &KsTraceViewer::_restoreFiltersBeforeLink);
	restore->setObjectName(QStringLiteral("trace-events-restore-linked-filters"));
	restore->setToolTip(tr("Restore the Events filters and reading position from before the last reveal or linked scope. Native filters are kept."));
	restore->setVisible(false);
	timeMenu->setToolTipsVisible(true);
	markers->setToolTip(tr("Set both A and B to capture the interval between them."));
	connect(timeMenu, &QMenu::aboutToShow, this, [this, allTime, followWindow, visible, markers, allTasks, restore] {
		_refreshTimelineWindow();
		_refreshTimeMenuSummary();
		allTime->setChecked(!_capturedTime);
		followWindow->setChecked(followsTimelineWindow());
		followWindow->setEnabled(_timelineWindow.has_value());
		visible->setEnabled(_timelineWindow.has_value());
		markers->setEnabled(_markerTimeRange().has_value());
		allTasks->setVisible(_capturedTime && _capturedTime->task);
		restore->setVisible(_hasFilterHistory());
	});
	_timeFilterButton.setMenu(timeMenu);
	_timeFilterButton.setEnabled(false);
	_timeFollowButton.setObjectName(QStringLiteral("trace-events-follow-time"));
	_timeFollowButton.setText(tr("Follow"));
	_timeFollowButton.setAccessibleName(tr("Follow visible timeline in Events"));
	_timeFollowButton.setCheckable(true);
	_timeFollowButton.setFocusPolicy(Qt::StrongFocus);
	_timeFollowButton.setToolButtonStyle(Qt::ToolButtonTextOnly);
	connect(&_timeFollowButton, &QToolButton::clicked, this, [this](bool checked) {
		if (checked) {
			followTimelineWindow();
		} else if (followsTimelineWindow() && _timelineWindow) {
			_refreshTimelineWindow();
			filterToTimelineWindow(_timelineWindow->first, _timelineWindow->second);
		}
	});
	_taskFilterButton.setObjectName(QStringLiteral("trace-events-task-filter"));
	_taskFilterButton.setToolButtonStyle(Qt::ToolButtonTextOnly);
	_eventTaskMenu = new QMenu(&_taskFilterButton);
	auto *chooseTask = _eventTaskMenu->addAction(tr("Change task…"), this, &KsTraceViewer::_chooseEventTask);
	chooseTask->setObjectName(QStringLiteral("trace-events-change-task"));
	_taskFilterButton.hide();
	connect(&_taskFilterButton, &QToolButton::clicked, this, [this] {
		if (!_taskFilter) {
			_chooseEventTask();
			return;
		}
		if (_syncScope(_capturedTime))
			_refreshVisibility();
		_view.setFocus(Qt::OtherFocusReason);
	});
	_syncScope();
	_populateLocalFilters(nullptr, -1, {});
	facets->addWidget(&_cpuFilter);
	facets->addWidget(&_eventTypeFilter);
	scope->addWidget(&_timeFilterButton);
	scope->addWidget(&_timeFollowButton);
	scope->addWidget(&_taskFilterButton);
	_scopeSummary.setObjectName(QStringLiteral("trace-events-scope-summary"));
	_scopeSummary.setTextFormat(Qt::PlainText);
	_scopeSummary.setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
	_scopeSummary.hide();
	scope->addWidget(&_scopeSummary);
	auto applyLocalFilters = [this] {
		_syncLocalFilters();
		_refreshVisibility();
	};
	connect(&_cpuFilter, qOverload<int>(&QComboBox::currentIndexChanged), this, applyLocalFilters);
	connect(&_streamFilter, qOverload<int>(&QComboBox::currentIndexChanged), this, applyLocalFilters);
	connect(&_eventTypeFilter, &KsEventTypeComboBox::checkedTypesChanged, this, applyLocalFilters);
	connect(&_eventTypeFilter, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, applyLocalFilters](int index) {
		_eventTypeFilter.setTypeIndexes(index > 0 ? QSet<int>{index} : QSet<int>{});
		applyLocalFilters();
	});
	_searchToggle.setObjectName(QStringLiteral("trace-event-search-toggle"));
	_searchToggle.setText(tr("Find events"));
	_searchToggle.setCheckable(true);
	_searchToggle.setToolButtonStyle(Qt::ToolButtonTextOnly);
	_searchToggle.setToolTip(tr("Show or hide Events search (%1)").arg(QKeySequence(QKeySequence::Find).toString(QKeySequence::NativeText)));
	primaryActions->addWidget(&_searchToggle);
	connect(&_searchToggle, &QToolButton::clicked, this, [this](bool expanded) {
		if (expanded)
			_focusSearch();
		else
			_setSearchExpanded(false);
	});
	new QShortcut(QKeySequence::Find, this, this, &KsTraceViewer::_focusSearch, Qt::WidgetWithChildrenShortcut);
	new QShortcut(QKeySequence(Qt::Key_Escape), &_searchFSM._searchLineEdit, this,
		      [this] { _setSearchExpanded(false); }, Qt::WidgetShortcut);
	primaryActions->addWidget(&_graphFollowsCheckBox);
	_clearFiltersButton.setObjectName(QStringLiteral("trace-events-clear-filters"));
	_clearFiltersButton.setText(tr("Clear filters"));
	_clearFiltersButton.setAccessibleName(tr("Clear Events filters"));
	_clearFiltersButton.hide();
	contextActions->addWidget(&_clearFiltersButton);
	const auto clearLocalFilters = [this] {
		_applyLocalFilterIndexes(0, 0, -1, TimeUpdate::Clear, 0);
		_view.setFocus(Qt::OtherFocusReason);
	};
	connect(&_clearFiltersButton, &QToolButton::clicked, this, clearLocalFilters);
	_undoScopeButton.setObjectName(QStringLiteral("trace-events-undo-scope"));
	_undoScopeButton.setText(tr("Undo scope"));
	_undoScopeButton.setAccessibleName(tr("Undo Events scope"));
	_undoScopeButton.setToolTip(tr("Restore the filters, selected event, and scroll position from before opening this scope."));
	_undoScopeButton.setToolButtonStyle(Qt::ToolButtonTextOnly);
	_undoScopeButton.setPopupMode(QToolButton::MenuButtonPopup);
	auto *scopeMenu = new QMenu(this);
	scopeMenu->setObjectName(QStringLiteral("trace-events-clear-filter-menu"));
	const auto addClearFilter = [this, scopeMenu](EventFilter filter, const char *name) {
		auto *action = scopeMenu->addAction(_clearEventFilterLabel(filter), this, [this, filter] { _clearEventFilter(filter); });
		action->setObjectName(QString::fromLatin1(name));
		connect(scopeMenu, &QMenu::aboutToShow, action, [this, filter, action] {
			action->setVisible(_hasEventFilter(filter));
		});
	};
	addClearFilter(EventFilter::Stream, "trace-events-clear-stream");
	addClearFilter(EventFilter::Cpu, "trace-events-clear-cpu");
	addClearFilter(EventFilter::Type, "trace-events-clear-type");
	addClearFilter(EventFilter::Time, "trace-events-clear-time");
	addClearFilter(EventFilter::Task, "trace-events-clear-task");
	scopeMenu->addSeparator();
	auto *clearScope = scopeMenu->addAction(tr("Clear filters"), this, clearLocalFilters);
	clearScope->setObjectName(QStringLiteral("trace-events-clear-scoped-filters"));
	_clearFiltersButton.setPopupMode(QToolButton::MenuButtonPopup);
	_clearFiltersButton.setMenu(scopeMenu);
	_undoScopeButton.setMenu(scopeMenu);
	connect(&_undoScopeButton, &QToolButton::clicked, this, &KsTraceViewer::_restoreFiltersBeforeLink);
	_undoScopeButton.hide();
	contextActions->addWidget(&_undoScopeButton);
	_searchFSM._columnComboBox.addItems(_model.header());
	_setSearchExpanded(false);
	connect(&_searchFSM, &KsSearchFSM::feedbackVisibilityChanged, this, [this] {
		if (!_searchResults.isHidden())
			_arrangeEventToolbar(width());
	});

	/*
	 * Using the old Signal-Slot syntax because
	 * QComboBox::currentIndexChanged has overloads.
	 */
	connect(&_searchFSM._columnComboBox,	SIGNAL(currentIndexChanged(int)),
		this,				SLOT(_searchEdit(int)));

	/*
	 * Using the old Signal-Slot syntax because
	 * QComboBox::currentIndexChanged has overloads.
	 */
	connect(&_searchFSM._selectComboBox,	SIGNAL(currentIndexChanged(int)),
		this,				SLOT(_searchEdit(int)));

	connect(&_searchFSM._searchLineEdit,	&QLineEdit::returnPressed,
		this,				&KsTraceViewer::_search);

	connect(&_searchFSM._searchLineEdit,	&QLineEdit::textChanged,
		this,				&KsTraceViewer::_searchEditText);
	_searchTimer.setSingleShot(true);
	_searchTimer.setInterval(1);
	connect(&_searchTimer, &QTimer::timeout, this, &KsTraceViewer::_searchBatch);
	_liveSearchRefresh.setSingleShot(true);
	_liveSearchRefresh.setInterval(80);
	connect(&_liveSearchRefresh, &QTimer::timeout, this, [this] {
		if (_liveSearchPending && isVisible())
			_startSearch(_searchBackward, SearchStart::CountOnly);
	});

	/* On the toolbar, add Prev & Next buttons. */
	connect(&_searchFSM._nextButton,	&QPushButton::pressed,
		this,				&KsTraceViewer::_next);

	connect(&_searchFSM._prevButton,	&QPushButton::pressed,
		this,				&KsTraceViewer::_prev);

	for (const bool backward : {false, true}) {
		const auto shortcut = backward ? QKeySequence(Qt::SHIFT | Qt::Key_F3) : QKeySequence(Qt::Key_F3);
		auto *step = new QShortcut(shortcut, this);
		step->setContext(Qt::WidgetWithChildrenShortcut);
		step->setEnabled(_searchToggle.isChecked());
		connect(&_searchToggle, &QToolButton::toggled, step, &QShortcut::setEnabled);
		connect(step, &QShortcut::activated, this, [this, backward] {
			if (!QApplication::activePopupWidget())
				_startSearch(backward);
		});
	}

	connect(&_searchFSM._searchStopButton,	&QPushButton::pressed,
		this, [this] { _searchStop(true); });

	connect(&_searchFSM._searchRestartButton,	&QPushButton::pressed,
		this,				&KsTraceViewer::_searchContinue);

	_graphFollowsCheckBox.setObjectName(QStringLiteral("trace-events-move-timeline"));
	_graphFollowsCheckBox.setAccessibleName(tr("Move timeline when selecting an event"));
	_graphFollowsCheckBox.setToolTip(tr("When selecting an event, move the active marker and pan the timeline if needed. "
					  "Linked highlights still update when this is off. To limit the list, use the Events time menu."));
	_graphFollowsCheckBox.setCheckState(Qt::Checked);
	connect(&_graphFollowsCheckBox,	&QCheckBox::stateChanged,
		this,			&KsTraceViewer::_graphFollowsChanged);

	/* Initialize the trace viewer. */
	_view.horizontalHeader()->setDefaultAlignment(Qt::AlignLeft);
	_view.verticalHeader()->setVisible(false);
	_view.setEditTriggers(QAbstractItemView::NoEditTriggers);
	_view.setWordWrap(false);
	_view.setSelectionBehavior(QAbstractItemView::SelectRows);
	_view.setSelectionMode(QAbstractItemView::SingleSelection);
	_view.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	_view.verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
	_view.verticalHeader()->setDefaultSectionSize(std::max(int(FONT_HEIGHT * 1.25), _view.fontMetrics().height() + 3));
	_view.horizontalHeader()->setFont(
		QFontDatabase::systemFont(QFontDatabase::GeneralFont));
	auto *eventHeader = _view.horizontalHeader();
	auto *fullColumns = new QAction(tr("Show all columns"), eventHeader);
	_eventColumnsAction = fullColumns;
	fullColumns->setObjectName(QStringLiteral("trace-events-full-columns"));
	fullColumns->setCheckable(true);
	eventHeader->setContextMenuPolicy(Qt::ActionsContextMenu);
	eventHeader->addAction(fullColumns);
	connect(fullColumns, &QAction::toggled, this, [this](bool enabled) {
		_fullEventColumns = enabled;
		_fitInfoColumn();
	});

	_view.setItemDelegate(&_itemDelegate);
	_proxyModel.setSource(&_model);
	_selectionModel.setModel(&_proxyModel);
	_view.setModel(&_proxyModel);
	_view.setSelectionModel(&_selectionModel);
	auto *eventNameDelegate = new EventNameDelegate(&_view);
	auto *infoDelegate = new EventInfoDelegate(&_view);
	const auto updateCellDelegates = [this, eventNameDelegate, infoDelegate] {
		const int offset = _model.singleStream();
		const int eventColumn = KsViewModel::TRACE_VIEW_COL_EVENT - offset;
		if (_view.itemDelegateForColumn(eventColumn) == eventNameDelegate)
			return;
		_view.setItemDelegateForColumn(KsViewModel::TRACE_VIEW_COL_EVENT - !offset, nullptr);
		_view.setItemDelegateForColumn(KsViewModel::TRACE_VIEW_COL_INFO - !offset, nullptr);
		_view.setItemDelegateForColumn(eventColumn, eventNameDelegate);
		_view.setItemDelegateForColumn(KsViewModel::TRACE_VIEW_COL_INFO - offset, infoDelegate);
	};
	updateCellDelegates();
	connect(&_proxyModel, &QAbstractItemModel::modelReset, this, updateCellDelegates);
	_emptyEvents.setObjectName(QStringLiteral("trace-events-empty"));
	_emptyEvents.setWordWrap(true);
	_emptyEvents.setAlignment(Qt::AlignCenter);
	_emptyEvents.setAttribute(Qt::WA_TransparentForMouseEvents);
	auto *emptyLayout = new QVBoxLayout(_view.viewport());
	emptyLayout->setContentsMargins(0, 0, 0, 0);
	auto *emptyState = new QWidget(_view.viewport());
	auto *emptyContent = new QVBoxLayout(emptyState);
	emptyContent->setContentsMargins(8, 0, 8, 0);
	emptyContent->setSpacing(4);
	emptyContent->addStretch();
	emptyContent->addWidget(&_emptyEvents);
	auto *navigation = new QHBoxLayout(&_emptyEventNavigation);
	navigation->setContentsMargins(0, 0, 0, 0);
	navigation->setAlignment(Qt::AlignHCenter);
	for (auto *button : {&_previousEventMatch, &_nextEventMatch}) {
		const bool forward = button == &_nextEventMatch;
		button->setObjectName(forward ? QStringLiteral("trace-events-next-match") : QStringLiteral("trace-events-previous-match"));
		button->setText(forward ? tr("Next match") : tr("Previous match"));
		button->setToolTip(forward ? tr("Pan to the next event matching these filters without changing A/B.") :
		                            tr("Pan to the previous event matching these filters without changing A/B."));
		button->setFocusPolicy(Qt::StrongFocus);
		navigation->addWidget(button);
		connect(button, &QToolButton::clicked, this, [this, forward] { _seekEventMatch(forward); });
	}
	_eventMatchTimer.setInterval(1);
	connect(&_eventMatchTimer, &QTimer::timeout, this, &KsTraceViewer::_scanEventMatch);
	_recoverEvents.setObjectName(QStringLiteral("trace-events-empty-recover"));
	_recoverEvents.setFocusPolicy(Qt::StrongFocus);
	_recoverEvents.setMenu(scopeMenu);
	connect(&_recoverEvents, &QToolButton::clicked, this, [this] {
		if (const auto filter = _primaryEmptyEventFilter())
			_clearEventFilter(*filter);
	});
	emptyContent->addWidget(new EmptyEventActions(&_emptyEventNavigation, &_recoverEvents));
	emptyContent->addStretch();
	emptyLayout->addWidget(emptyState);
	emptyState->hide();
	connect(&_proxyModel, &QAbstractItemModel::modelAboutToBeReset, this, [this] {
		_clearEventMatchSeek();
		_deferredTimelineReading.reset();
	});
	connect(&_proxyModel, &QAbstractItemModel::modelReset,
		this, &KsTraceViewer::_searchReset);
	connect(&_proxyModel, &QAbstractItemModel::modelReset,
		this, &KsTraceViewer::_updateFilterFeedback);
	connect(&_proxyModel, &QAbstractItemModel::modelReset,
		this, &KsTraceViewer::_refreshOpenEventFacets);

	_view.setContextMenuPolicy(Qt::CustomContextMenu);
	connect(&_view,	&QWidget::customContextMenuRequested,
		this,	&KsTraceViewer::_onCustomContextMenu);
	for (const auto &key : {QKeySequence(Qt::SHIFT | Qt::Key_F10), QKeySequence(Qt::Key_Menu)}) {
		auto *shortcut = new QShortcut(key, &_view, this, &KsTraceViewer::_openSelectedEventContextMenu,
					       Qt::WidgetShortcut);
		shortcut->setAutoRepeat(false);
	}

	connect(&_view, &QTableView::clicked, this, &KsTraceViewer::_eventActivated);
	connect(&_view, &QTableView::doubleClicked, this, [this](const QModelIndex &index) {
		_readEventFields(_proxyModel.mapRowFromSource(index.row()));
	});
	connect(&_view, &KsTableView::rowNavigated, this, &KsTraceViewer::_eventActivated);
	const auto forgetTimelineReading = [this] { _deferredTimelineReading.reset(); };
	connect(_view.verticalScrollBar(), &QScrollBar::actionTriggered, this, forgetTimelineReading);
	connect(&_view, &KsTableView::readingPositionRequested, this, forgetTimelineReading);
	connect(&_view, &KsTableView::copyRequested, this, [this] { _copyEvent(selectedRow()); });
	const auto readSelected = [this] { _readEventFields(selectedRow()); };
	new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Return), &_view, this, readSelected, Qt::WidgetShortcut);
	new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Enter), &_view, this, readSelected, Qt::WidgetShortcut);

	/* Set the layout. */
	_layout.addWidget(&_searchBar);
	_filteredEvent.setObjectName(QStringLiteral("trace-filtered-event"));
	_filteredEventTitle.setObjectName(QStringLiteral("trace-filtered-event-title"));
	_filteredEventTitle.setWordWrap(true);
	_filteredEventTitle.setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
	_filteredEventFields.setObjectName(QStringLiteral("trace-filtered-event-fields"));
	_filteredEventFields.setReadOnly(true);
	_filteredEventFields.setAccessibleName(tr("Filtered event fields"));
	_filteredEventReveal.setObjectName(QStringLiteral("trace-filtered-event-reveal"));
	_filteredEventReveal.setText(tr("Show in Events"));
	_filteredEventReveal.setToolTip(tr("Temporarily remove the Events filters hiding this row. Use Undo reveal to restore them."));
	_filteredEventInclude.setObjectName(QStringLiteral("trace-filtered-event-include-type"));
	_filteredEventInclude.setText(tr("Include this type"));
	_filteredEventInclude.setToolTip(tr("Add this event type to the checked types without clearing other Events filters."));
	_filteredEventCopy.setObjectName(QStringLiteral("trace-filtered-event-copy"));
	_filteredEventCopy.setText(tr("Copy event"));
	_filteredEventRead.setText(tr("Fields…"));
	_filteredEventRead.setObjectName(QStringLiteral("trace-filtered-event-read-fields"));
	_filteredEventRead.setAccessibleName(tr("Read filtered event fields"));
	connect(&_filteredEventRead, &QPushButton::clicked, this, [this] { _readEventFields(_filteredRow); });
	_filteredEventLocate.setText(tr("Locate"));
	_filteredEventLocate.setObjectName(QStringLiteral("trace-filtered-event-locate"));
	_filteredEventLocate.setAccessibleName(tr("Show filtered event in timeline"));
	_filteredEventLocate.setToolTip(tr("Show this event in the timeline without clearing Events filters or moving A/B (C in Events)."));
	const auto locateFiltered = [this] {
		if (_filteredRow < 0)
			return;
		_view.setFocus(Qt::OtherFocusReason);
		emit showInTimeline(_filteredRow);
	};
	connect(&_filteredEventLocate, &QPushButton::clicked, this, locateFiltered);
	auto *revealSelection = new QShortcut(QKeySequence(Qt::Key_C), &_view, this, [this, locateFiltered] {
		if (isBusy())
			return;
		if (_timelineWindowRefresh.isActive())
			_refreshTimelineWindow();
		if (!_view.revealCurrentRow())
			locateFiltered();
	}, Qt::WidgetShortcut);
	revealSelection->setAutoRepeat(false);
	_filteredEventDismiss.setObjectName(QStringLiteral("trace-filtered-event-dismiss"));
	_filteredEventDismiss.setText(tr("Dismiss"));
	_filteredEventDismiss.setAccessibleName(tr("Dismiss filtered event preview"));
	_filteredEventInspect.setObjectName(QStringLiteral("trace-filtered-event-inspect"));
	_filteredEventInspect.setText(tr("Inspect"));
	_filteredEventInspect.setAccessibleName(tr("Inspect filtered event in FuncGraph"));
	_filteredEventInspect.setToolTip(tr("Inspect this event without changing the Events filters."));
	_filteredEventInspect.setPopupMode(QToolButton::InstantPopup);
	auto *inspection = new QMenu(_filteredEventInspect.text(), &_filteredEventInspect);
	inspection->setObjectName(QStringLiteral("trace-filtered-event-inspection-destinations"));
	inspection->addAction(tr("No related call or wait"))->setEnabled(false);
	_filteredEventInspect.setMenu(inspection);
	_filteredEventInspect.hide();
	connect(inspection, &QMenu::aboutToShow, this, [this, inspection] {
		inspection->clear();
		if (_filteredRow >= 0 && _filteredEvent.isVisible())
			emit prepareEventFieldsInspectionMenu(inspection, _filteredRow, nullptr);
		if (inspection->isEmpty())
			inspection->addAction(tr("No related call or wait"))->setEnabled(false);
	});
	_filteredEventMore.setObjectName(QStringLiteral("trace-filtered-event-more"));
	_filteredEventMore.setText(tr("More"));
	_filteredEventMore.setAccessibleName(tr("More filtered event actions"));
	_filteredEventMore.setPopupMode(QToolButton::InstantPopup);
	auto *moreActions = new QMenu(&_filteredEventMore);
	_locateFilteredEventAction = moreActions->addAction(tr("Show in timeline"), this, locateFiltered);
	_locateFilteredEventAction->setObjectName(QStringLiteral("trace-filtered-event-locate-action"));
	_includeFilteredTypeAction = moreActions->addAction(_filteredEventInclude.text(), this, &KsTraceViewer::_includeFilteredType);
	_includeFilteredTypeAction->setObjectName(QStringLiteral("trace-filtered-event-include-type-action"));
	_includeFilteredTypeAction->setVisible(false);
	const auto copyFiltered = [this] { _copyEvent(_filteredRow); };
	const auto dismissFiltered = [this] {
		clearSelection();
		_view.setFocus(Qt::OtherFocusReason);
	};
	moreActions->addMenu(inspection)->setVisible(false);
	moreActions->addAction(_filteredEventCopy.text(), this, copyFiltered);
	moreActions->addAction(_filteredEventDismiss.text(), this, dismissFiltered);
	_filteredEventMore.setMenu(moreActions);
	_filteredEventMore.hide();
	auto *preview = new QVBoxLayout(&_filteredEvent);
	preview->setContentsMargins(0, 0, 0, 0);
	preview->setSpacing(3);
	_filteredEvent.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	_filteredEventControls.setContentsMargins(0, 0, 0, 0);
	_filteredEventControls.setSpacing(6);
	_filteredEventHeading.setSpacing(4);
	_filteredEventActions.setLayout(&_filteredEventControls);
	_filteredEventActions.installEventFilter(this);
	_filteredEventHeading.addWidget(&_filteredEventTitle, 1);
	_filteredEventHeading.addWidget(&_filteredEventActions, 0, Qt::AlignLeft | Qt::AlignVCenter);
	_filteredEventControls.addWidget(&_filteredEventReveal);
	_filteredEventControls.addWidget(&_filteredEventInclude);
	_filteredEventControls.addWidget(&_filteredEventRead);
	_filteredEventControls.addWidget(&_filteredEventLocate);
	_filteredEventControls.addWidget(&_filteredEventInspect);
	_filteredEventControls.addWidget(&_filteredEventCopy);
	_filteredEventControls.addWidget(&_filteredEventDismiss);
	_filteredEventControls.addWidget(&_filteredEventMore);
	preview->addLayout(&_filteredEventHeading);
	preview->addWidget(&_filteredEventFields);
	_filteredEvent.hide();
	connect(&_filteredEventReveal, &QPushButton::clicked, this, &KsTraceViewer::_revealWithLocalFiltersCleared);
	connect(&_filteredEventInclude, &QPushButton::clicked, this, &KsTraceViewer::_includeFilteredType);
	connect(&_filteredEventCopy, &QPushButton::clicked, this, copyFiltered);
	connect(&_filteredEventDismiss, &QPushButton::clicked, this, dismissFiltered);
	connect(&_selectionModel, &QItemSelectionModel::selectionChanged, this,
		[this](const QItemSelection &selection) {
			if (!selection.isEmpty() && _filteredRow >= 0)
				_dismissFilteredEvent();
			_searchAutoSelect = false;
			if (_searchFSM.getState() != search_state_t::NotDone_s)
				_updateSearchCount();
		});
	_layout.addWidget(&_filteredEvent);
	_layout.addWidget(&_view, 1);
	this->setLayout(&_layout);
}

/**
 * @brief Load and show trace data.
 *
 * @param data: Input location for the KsDataStore object.
 *	  KsDataStore::loadDataFile() must be called first.
 */
void KsTraceViewer::loadData(KsDataStore *data, int cpu, const QString &eventType,
			     std::optional<CapturedTime> time, int stream, std::optional<KsFilterProxyModel::TaskKey> task)
{
	_reorderingRows = false;
	_searchAfterReorder.reset();
	_dismissFilteredEvent();
	_data = data;
	_syncScope(time, task);
	_timeFilterButton.setEnabled(data && data->size() > 0);
	_syncTimeFollowButton();
	_populateLocalFilters(data, cpu, eventType, stream);
	_restoreEventColumns();
	_model.fill(data);
	this->_resizeToContents();

	_searchFSM._columnComboBox.clear();
	_searchFSM._columnComboBox.addItems(_model.header());
}

KsTraceViewer::ReadingPosition KsTraceViewer::readingPosition() const
{
	if (!_data || _data->size() <= 0)
		return {};
	const auto selected = _filteredRow >= 0 ? _filteredRow : selectedRow();
	const auto anchor = _readingAnchor();
	return {selected >= 0 ? _data->rows()[selected] : nullptr,
		anchor.originalTop >= 0 ? _data->rows()[anchor.originalTop] : nullptr,
		anchor.horizontal, anchor.clippedPixels, anchor.wideHorizontal, _eventColumnWidths()};
}

KsTraceViewer::BrowseOptions KsTraceViewer::browseOptions() const
{
	return {_searchFSM._columnComboBox.currentText(), _searchFSM._selectComboBox.currentIndex(),
		!_searchQuery.isHidden(), _graphFollows};
}

void KsTraceViewer::restoreBrowseOptions(const BrowseOptions &options)
{
	_searchReset();
	const QSignalBlocker column(&_searchFSM._columnComboBox), mode(&_searchFSM._selectComboBox),
			     query(&_searchFSM._searchLineEdit), follow(&_graphFollowsCheckBox);
	_searchFSM._columnComboBox.setCurrentIndex(std::max(0, _searchFSM._columnComboBox.findText(options.searchColumn)));
	_searchFSM._selectComboBox.setCurrentIndex(options.matchMode >= 0 &&
						   options.matchMode < _searchFSM._selectComboBox.count() ? options.matchMode : 0);
	_searchFSM._searchLineEdit.clear();
	_updateSearchInputHint();
	_graphFollows = options.followTimeline;
	_graphFollowsCheckBox.setChecked(_graphFollows);
	_setSearchExpanded(options.searchOpen, false);
	_layout.activate();
}

static std::optional<KsTraceViewer::CapturedTime::Clock> eventRangeClock(int stream)
{
	kshark_context *context = nullptr;
	if (stream < 0 || !kshark_instance(&context))
		return {};
	const auto *recording = kshark_get_data_stream(context, stream);
	if (!recording)
		return {};
	return KsTraceViewer::CapturedTime::Clock{stream,
		recording->calib_array && recording->calib_array_size > 0 ? recording->calib_array[0] : 0};
}

static bool updateEventRangeClock(std::optional<KsTraceViewer::CapturedTime> &time)
{
	if (!time || !time->clock)
		return false;
	const auto clock = eventRangeClock(time->clock->stream);
	if (!clock || clock == time->clock)
		return false;
	auto &[first, last] = time->range;
	const auto shift = std::clamp(__int128(clock->offset) - time->clock->offset,
				     __int128(INT64_MIN) - first, __int128(INT64_MAX) - last);
	first = int64_t(first + shift);
	last = int64_t(last + shift);
	time->clock = clock;
	return true;
}

void KsTraceViewer::loadReorderedData(KsDataStore *data, const ReadingPosition &position)
{
	const auto searchColumn = _searchFSM._columnComboBox.currentText();
	_data = data;
	for (auto *history : {&_beforeLinkedFilters, &_beforeRowFilters, &_beforeRevealFilters})
		if (*history)
			updateEventRangeClock((*history)->time);
	auto time = _capturedTime;
	if (updateEventRangeClock(time))
		_syncScope(time, _taskFilter);
	const auto [cpu, types] = localFilters();
	_populateLocalFilters(data, cpu, types, streamFilter());
	_restoreEventColumns();
	_model.fill(data);
	if (_mState) {
		const auto state = _mState->getState();
		const auto &passive = _mState->getMarker(!state);
		_model.selectRow(!state, passive._isSet ? passive._pos : KS_NO_ROW_SELECTED);
	}
	_resizeToContents(position.columnWidths);

	_searchFSM._columnComboBox.clear();
	_searchFSM._columnComboBox.addItems(_model.header());
	_searchFSM._columnComboBox.setCurrentIndex(std::max(0, _searchFSM._columnComboBox.findText(searchColumn)));

	restoreReadingPosition(data->rowOf(position.selected), data->rowOf(position.top),
			       position.horizontal, position.clippedPixels, position.wideHorizontal);
	const auto search = _searchAfterReorder;
	_searchAfterReorder.reset();
	_reorderingRows = false;
	if (search == SearchStart::Paused)
		_startSearch(_searchBackward, SearchStart::Paused);
	else if (search == SearchStart::CountOnly)
		_queueSearchRecount();
	emit eventRowsReordered();
}

QPair<int, QString> KsTraceViewer::localFilters() const
{
	return {_cpuFilter.currentData().toInt(), eventTypeFilters().join(QLatin1Char('\n'))};
}

int KsTraceViewer::unfilteredTableHeight(int limit) const
{
	if (!_data || _data->size() <= 0 || limit <= 0)
		return 0;
	const auto margins = _layout.contentsMargins();
	const int chrome = margins.top() + margins.bottom() + _layout.spacing() +
		_searchBar.sizeHint().height() + _view.horizontalHeader()->sizeHint().height() +
		_view.horizontalScrollBar()->sizeHint().height() + 2 * _view.frameWidth();
	const int rowHeight = _view.verticalHeader()->defaultSectionSize();
	const int rows = std::min<ssize_t>(_data->size(), limit / rowHeight + 1);
	return qMin(limit, chrome + rows * rowHeight);
}

int KsTraceViewer::detailsMinimumHeight() const
{
	return _layout.minimumSize().height();
}

void KsTraceViewer::restoreLocalFilters(int cpu, const QString &eventType)
{
	if (_setLocalFilterIndexes(std::max(0, _cpuFilter.findData(cpu)), _eventTypeFilter.indexesForNames(eventType), -1))
		_refreshVisibility();
}

void KsTraceViewer::filterToEventType(size_t row)
{
	const int type = _eventTypeIndex(row);
	if (type > 0)
		_applyLocalFilterIndexes(_cpuFilter.currentIndex(), type, row);
}

bool KsTraceViewer::filterToAnalysis(size_t row, int cpu, int64_t first, int64_t last)
{
	return filterToAnalysis(row, cpu, first, last, -1);
}

bool KsTraceViewer::filterToAnalysis(size_t row, int cpu, int64_t first, int64_t last, int clockStream)
{
	const int type = _eventTypeIndex(row);
	if (type < 1 || first > last)
		return false;
	const auto &entry = *_data->rows()[row];
	const int stream = _streamFilter.findData(entry.stream_id);
	const int cpuIndex = _cpuFilter.findData(cpu);
	if (stream < 1 || cpuIndex < 0 || (cpu >= 0 && cpu != entry.cpu) || entry.ts < first || entry.ts > last)
		return false;
	_applyLinkedFilters({CapturedTime::Source::Analysis, {first, last}, {}, eventRangeClock(clockStream)}, cpuIndex, type, stream, row);
	return true;
}

KsTraceViewer::LocalFilterState KsTraceViewer::_localFilterState(bool followedSelection) const
{
	const auto [previousCpu, previousType] = localFilters();
	return {previousCpu, streamFilter(), previousType, _capturedTime, _taskFilter, readingPosition(), followedSelection};
}

void KsTraceViewer::_clearFilterHistory()
{
	_beforeLinkedFilters.reset();
	_beforeRowFilters.reset();
	_beforeRevealFilters.reset();
}

void KsTraceViewer::_applyLinkedFilters(CapturedTime time, int cpu, int type, int stream, ssize_t selected,
				       std::optional<KsFilterProxyModel::TaskKey> task)
{
	const bool browse = time.source == CapturedTime::Source::Slice || time.source == CapturedTime::Source::TrackColumn;
	auto previous = _localFilterState(!browse);
	const int horizontal = previous.reading.horizontal, wideHorizontal = previous.reading.wideHorizontal;
	const bool filtersChanged = _setLocalFilterIndexes(cpu, type, stream);
	const bool timeChanged = _syncScope(time, task);
	const bool newScope = filtersChanged || timeChanged || !previous.time || previous.time->source != time.source;
	if (newScope) {
		_beforeRevealFilters.reset();
		_beforeRowFilters.reset();
		_beforeLinkedFilters = std::move(previous);
	}
	if (browse) {
		if (!newScope)
			return;
		_dismissFilteredEvent();
		if (filtersChanged || timeChanged)
			_proxyModel.refreshVisibility(false);
		else
			_updateFilterFeedback();
		_layout.activate();
		_view.setFocus(Qt::OtherFocusReason);
		_selectionModel.clearSelection();
		_selectionModel.setCurrentIndex(_proxyModel.index(0, _view.columnAt(0)), QItemSelectionModel::NoUpdate);
		if (_proxyModel.rowCount() > 0) {
			_view.doItemsLayout();
			setTopRow(0);
		}
		_restoreReadingHorizontal(horizontal, wideHorizontal);
		return;
	}
	if (filtersChanged || timeChanged)
		_refreshVisibility(false, selected);
	else
		_updateFilterFeedback();
}

void KsTraceViewer::_applyRowFilters(int row, int cpu, int type, int stream,
				     std::optional<KsFilterProxyModel::TaskKey> task)
{
	auto previous = _localFilterState(true);
	const bool filtersChanged = _setLocalFilterIndexes(cpu, type, stream);
	const bool taskChanged = task && _syncScope(_capturedTime, task);
	if (!filtersChanged && !taskChanged)
		return;
	_beforeRevealFilters.reset();
	_beforeRowFilters = std::move(previous);
	_refreshVisibility(false, row);
	_view.setFocus(Qt::OtherFocusReason);
	_browseEvent(row, false);
}

void KsTraceViewer::_restoreFiltersBeforeLink()
{
	auto &history = _beforeRevealFilters ? _beforeRevealFilters :
			_beforeRowFilters ? _beforeRowFilters : _beforeLinkedFilters;
	if (!history || !_data)
		return;
	const auto previous = std::move(*history);
	history.reset();
	const auto selected = originalSelectedRow();
	const auto restoredRow = _data->rowOf(previous.reading.selected);
	const bool filtersChanged = _setLocalFilterIndexes(std::max(0, _cpuFilter.findData(previous.cpu)),
							   _eventTypeFilter.indexesForNames(previous.eventType),
							   std::max(0, _streamFilter.findData(previous.stream)));
	auto time = previous.time;
	if (time && time->source == CapturedTime::Source::VisibleTimeline && _timelineWindow)
		time->range = *_timelineWindow;
	const bool timeChanged = _syncScope(time, previous.task);
	if (filtersChanged || timeChanged)
		_proxyModel.refreshVisibility(false);
	else
		_updateFilterFeedback();
	if (restoredRow < 0) {
		_dismissFilteredEvent();
		_view.clearSelection();
	}
	_layout.activate();
	_view.setFocus(Qt::OtherFocusReason);
	restoreReadingPosition(restoredRow, _data->rowOf(previous.reading.top), previous.reading.horizontal,
			       previous.reading.clippedPixels, previous.reading.wideHorizontal);
	if (previous.followedSelection && restoredRow != selected) {
		if (restoredRow >= 0)
			emit eventBrowsed(restoredRow, false);
		else
			emit eventSelectionCleared();
	}
}

KsTraceViewer::EventReadingAnchor KsTraceViewer::_readingAnchor() const
{
	const int topRow = _view.rowAt(0);
	const int clipped = topRow >= 0 && _view.verticalScrollMode() == QAbstractItemView::ScrollPerPixel ?
			    std::max(0, -_view.rowViewportPosition(topRow)) : 0;
	return {_proxyModel.mapRowFromSource(topRow), clipped, _view.horizontalScrollBar()->value(),
		_wideColumnWidths ? _wideEventScroll : -1};
}

void KsTraceViewer::_restoreReadingTop(const EventReadingAnchor &anchor, int visibleTop)
{
	if (visibleTop < 0)
		return;
	_view.doItemsLayout();
	if (anchor.clippedPixels > 0 && _view.verticalScrollMode() == QAbstractItemView::ScrollPerPixel &&
	    _proxyModel.mapRowFromSource(visibleTop) == anchor.originalTop) {
		const auto *header = _view.verticalHeader();
		const int offset = std::min(anchor.clippedPixels, std::max(0, header->sectionSize(visibleTop) - 1));
		_view.verticalScrollBar()->setValue(header->sectionPosition(visibleTop) + offset);
	} else {
		_view.scrollToEventRow(visibleTop, KsTableView::EventScroll::Top);
	}
}

void KsTraceViewer::_restoreReadingHorizontal(int horizontal, int wideHorizontal)
{
	const int wideOffset = wideHorizontal < 0 ? horizontal : wideHorizontal;
	if (!_wideColumnWidths) {
		_view.horizontalScrollBar()->setValue(wideOffset);
		return;
	}
	_wideEventScroll = std::max(0, wideOffset);
	_view.horizontalScrollBar()->setValue(wideHorizontal >= 0 ? horizontal : 0);
}

void KsTraceViewer::restoreReadingPosition(ssize_t selected, ssize_t top, int horizontal, int clippedPixels, int wideHorizontal)
{
	_deferredTimelineReading.reset();
	if (!isVisible() || _timelineWindowRefresh.isActive())
		_refreshTimelineWindow();
	const int rows = _model.rowCount({});
	const int originalTop = top >= 0 && top < rows ? int(top) : -1;
	const int visibleTop = originalTop >= 0 ? _proxyModel.nearestVisibleRow(originalTop) : -1;
	if (selected >= 0 && selected < rows) {
		const auto index = _proxyModel.mapFromSource(_model.index(selected, 0));
		if (index.isValid() && visibleTop >= 0)
			_selectEventRow(index, KsTableView::EventScroll::Keep);
		else
			showRow(selected, true);
	}
	const EventReadingAnchor anchor{originalTop, clippedPixels, horizontal, wideHorizontal};
	_restoreReadingTop(anchor, visibleTop);
	_restoreReadingHorizontal(horizontal, wideHorizontal);
}

/** Connect the QTableView widget and the State machine of the Dual marker. */
void KsTraceViewer::setMarkerSM(KsDualMarkerSM *m)
{
	QString styleSheetA, styleSheetB;

	_mState = m;
	_model.setMarkerColors(_mState->markerA()._color,
			       _mState->markerB()._color);

	/*
	 * Assign a property to State A of the Dual marker state machine. When
	 * the marker is in State A the background color of the selected row
	 * will be the same as the color of Marker A.
	 */
	styleSheetA = "selection-background-color : " +
		      _mState->markerA()._color.name() + ";";

	_mState->stateAPtr()->assignProperty(&_view, "styleSheet",
						     styleSheetA);

	/*
	 * Assign a property to State B. When the marker is in State B the
	 * background color of the selected row will be the same as the color
	 * of Marker B.
	 */
	styleSheetB = "selection-background-color : " +
		      _mState->markerB()._color.name() + ";";

	_mState->stateBPtr()->assignProperty(&_view, "styleSheet",
						     styleSheetB);
}

/** Reset (empty) the table. */
void KsTraceViewer::reset()
{
	_reorderingRows = false;
	_searchAfterReorder.reset();
	_syncScope();
	_timeFilterButton.setEnabled(false);
	_syncTimeFollowButton();
	resetRows();
	_populateLocalFilters(nullptr, -1, {});
	_resizeToContents();
}

void KsTraceViewer::prepareRowReorder()
{
	_searchAfterReorder.reset();
	if (!_searchQuery.isHidden()) {
		const auto state = _searchFSM.getState();
		if (state == search_state_t::Paused_s)
			_searchAfterReorder = SearchStart::Paused;
		else if (_liveSearchPending || state == search_state_t::InProgress_s || state == search_state_t::Done_s)
			_searchAfterReorder = SearchStart::CountOnly;
	}
	_reorderingRows = true;
	resetRows();
}

void KsTraceViewer::resetRows()
{
	_invalidateCpuChoices();
	_invalidateEventTypeCounts();
	if (!_reorderingRows)
		_clearFilterHistory();
	_dismissFilteredEvent();
	_searchReset();
	_restoreEventColumns();
	_model.reset();
}

void KsTraceViewer::_searchReset()
{
	_searchCandidates.reset();
	_resetSearchProgress();
}

void KsTraceViewer::_resetSearchProgress()
{
	_searchTimer.stop();
	_searchFeedbackTime.invalidate();
	_liveSearchRefresh.stop();
	_liveSearchPending = false;
	_cachedSearchMatchRange.reset();
	_liveSearchResults.reset();
	_searchCursor = 0;
	_searchScannedThrough = -1;
	_searchAutoSelect = false;
	_nearbySearchMatches = {};
	_matchList.clear();
	_exactTimeMatches.reset();
	_searchTepStreams.clear();
	_searchValueMatches.clear();
	_searchProbeResults.clear();
	_searchFSM.handleInput(sm_input_t::Change);
	_searchFSM.setResultText({});
	_searchFSM._prevButton.setEnabled(true);
	_searchFSM._nextButton.setEnabled(true);
}

void KsTraceViewer::_updateFilterFeedback()
{
	const auto total = _model.rowCount({});
	const auto visible = _proxyModel.rowCount();
	if (_timeFilterButton.menu() && _timeFilterButton.menu()->isVisible())
		_refreshTimeMenuSummary();
	const bool localFilters = _cpuFilter.currentIndex() > 0 || !_eventTypeFilter.typeIndexes().isEmpty() ||
				  _streamFilter.currentIndex() > 0 || _capturedTime || _taskFilter;
	const bool undoReveal = _beforeRevealFilters.has_value();
	const bool showUndo = total > 0 && _hasFilterHistory();
	const bool showClear = total > 0 && localFilters && !showUndo;
	QString summary, count, summaryHelp;
	QString description = tr("Show all time, follow the visible timeline, or use a fixed time range.");
	if (total > 0 && (localFilters || visible < total)) {
		summary = count = tr("%L1 shown").arg(visible);
		summaryHelp = tr("Showing %L1 of %L2 recorded events after filtering.").arg(visible).arg(total);
	}
	if (_capturedTime && total > 0) {
		const auto &[first, last] = _capturedTime->range;
		const auto &task = _capturedTime->task;
		description = task ? tr("Events recorded under PID %1 in stream %2, %3–%4 ns inclusive. Other tasks' events can still refer to this PID.")
				     .arg(task->second).arg(task->first).arg(first).arg(last) :
			tr("Events only: %1–%2 ns, inclusive. Select a command to capture a new range or clear it.").arg(first).arg(last);
		if (followsTimelineWindow())
			description = tr("Follows the visible timeline: %1–%2 ns, inclusive. Choose All time to stop following.").arg(first).arg(last);
		const quint64 span = quint64(last) - quint64(first);
		const auto duration = span >= 1000000000 ? tr("%L1 s").arg(double(span) / 1.e9, 0, 'g', 4) :
			span >= 1000000 ? tr("%L1 ms").arg(double(span) / 1.e6, 0, 'g', 4) :
			span >= 1000 ? tr("%L1 µs").arg(double(span) / 1.e3, 0, 'g', 4) : tr("%L1 ns").arg(span);
		summary = tr("%L1 shown · %2").arg(visible).arg(duration);
		description += QLatin1Char('\n') + tr("Showing %L1 of %L2 recorded events after filtering. Interval: %3.")
				      .arg(visible).arg(total).arg(duration);
	}
	_timeFilterButton.setToolTip(description);
	_timeFilterButton.setAccessibleDescription(description);
	_scopeSummary.setToolTip(_capturedTime ? description : summaryHelp);
	_scopeSummary.setAccessibleDescription(_scopeSummary.toolTip());
	const bool scopeSummaryChanged = summary != _scopeSummaryText || count != _scopeCountText;
	_scopeSummaryText = std::move(summary);
	_scopeCountText = std::move(count);
	const bool actionsChanged = showClear == _clearFiltersButton.isHidden() || showUndo == _undoScopeButton.isHidden();
	if (actionsChanged) {
		_clearFiltersButton.setVisible(showClear);
		_undoScopeButton.setVisible(showUndo);
	}
	const auto undoText = undoReveal ? tr("Undo reveal") :
			      _beforeRowFilters ? tr("Undo filter") : tr("Undo scope");
	const bool undoTextChanged = undoText != _undoScopeButton.text();
	if (undoTextChanged) {
		_undoScopeButton.setText(undoText);
		_undoScopeButton.setAccessibleName(undoReveal ? tr("Undo Events reveal") :
						  _beforeRowFilters ? tr("Undo Events filter") : tr("Undo Events scope"));
	}
	if (actionsChanged || scopeSummaryChanged || undoTextChanged)
		_arrangeEventToolbar(width());
	if (showClear)
		_clearFiltersButton.setToolTip(tr("Showing %L1 of %L2 recorded events. Click to clear all Events filters, or use the arrow to clear one. Native filters are kept.")
					      .arg(visible).arg(total));
	if (showUndo)
		_undoScopeButton.setToolTip(tr("Showing %L1 of %L2 recorded events. Restore the previous Events filters and reading position. Use the arrow to clear one or all Events filters instead.")
					   .arg(visible).arg(total));
	auto *emptyState = _emptyEvents.parentWidget();
	if (total > 0 && visible == 0) {
		const auto unavailableCpu = _cpuFilter.currentData(Qt::ToolTipRole).toString();
		if (followsTimelineWindow())
			_emptyEvents.setText(_eventMatchMessage.isEmpty() ? tr("No matching events in the visible time window.") : _eventMatchMessage);
		else if (!unavailableCpu.isEmpty())
			_emptyEvents.setText(unavailableCpu);
		else if (showUndo)
			_emptyEvents.setText(undoReveal ? tr("No events match. Use Undo reveal to return to the previous Events view.") :
					     _beforeRowFilters ? tr("No events match. Use Undo filter to return to the previous Events view.") :
					     tr("No events match. Use Undo scope to return to the previous Events view."));
		else if (localFilters)
			_emptyEvents.setText(tr("No events match the current filters."));
		else
			_emptyEvents.setText(tr("Native filters hide all events. Review the Filter menu."));
		if (localFilters) {
			const auto primary = _primaryEmptyEventFilter();
			const auto label = primary ? _clearEventFilterLabel(*primary) : tr("Adjust filters…");
			_recoverEvents.setText(label);
			_recoverEvents.setAccessibleName(label);
			_recoverEvents.setPopupMode(primary ? QToolButton::MenuButtonPopup : QToolButton::InstantPopup);
		}
		_recoverEvents.setVisible(localFilters);
		_emptyEventNavigation.setVisible(followsTimelineWindow());
		if (followsTimelineWindow()) {
			const auto [first, last] = _eventMatchBounds();
			const auto [start, end] = _model.rowsBetween(_capturedTime->range.first, _capturedTime->range.second);
			_previousEventMatch.setEnabled(!_eventMatchSeek && first < std::min(start, last));
			_nextEventMatch.setEnabled(!_eventMatchSeek && std::max(end, first) < last);
		}
		emptyState->show();
	} else {
		emptyState->hide();
	}
}

void KsTraceViewer::_refreshTimeMenuSummary()
{
	QString summary = tr("Showing %L1 of %L2 events").arg(_proxyModel.rowCount()).arg(_model.rowCount({}));
	if (_capturedTime) {
		const auto [first, last] = _capturedTime->range;
		summary += QLatin1Char('\n') + tr("Start: %1 s").arg(KsUtils::timelineTimestamp(first)) +
			   QLatin1Char('\n') + tr("End: %1 s").arg(KsUtils::timelineTimestamp(last));
	}
	if (summary != _timeMenuSummary->text())
		_timeMenuSummary->setText(summary);
	_copyTimeRange->setVisible(_capturedTime.has_value());
}

QPair<int, int> KsTraceViewer::_eventMatchBounds() const
{
	const auto task = _taskFilter ? _taskFilter : _capturedTime ? _capturedTime->task : std::nullopt;
	const int stream = streamFilter();
	if (task && stream >= 0 && task->first != stream)
		return {};
	const int source = task ? task->first : stream;
	return source >= 0 ? _model.rowsInStream(source) : qMakePair(0, _model.rowCount({}));
}

void KsTraceViewer::_seekEventMatch(bool forward)
{
	if (_timelineWindowRefresh.isActive())
		_refreshTimelineWindow();
	if (!followsTimelineWindow() || _proxyModel.rowCount() || _eventMatchSeek || _timelineWindow != _capturedTime->range)
		return;
	const auto [first, last] = _eventMatchBounds();
	const auto [start, end] = _model.rowsBetween(_capturedTime->range.first, _capturedTime->range.second);
	const int row = forward ? std::max(end, first) : std::min(start, last) - 1;
	if (row < first || row >= last)
		return;
	_eventMatchSeek = EventMatchSeek{row, forward ? last : first - 1, forward ? 1 : -1};
	_eventMatchMessage = forward ? tr("Looking for the next matching event…") : tr("Looking for the previous matching event…");
	_view.setFocus(Qt::OtherFocusReason);
	_updateFilterFeedback();
	_eventMatchTimer.start();
}

void KsTraceViewer::_scanEventMatch()
{
	if (!_eventMatchSeek || !followsTimelineWindow() || _timelineWindow != _capturedTime->range || !isVisible()) {
		_clearEventMatchSeek();
		return;
	}
	constexpr int batchSize = 32768;
	constexpr int sliceMs = 2;
	auto &seek = *_eventMatchSeek;
	QElapsedTimer budget;
	budget.start();
	do {
		const int match = _proxyModel.scanEventMatch(seek.row, seek.limit, seek.step, batchSize);
		if (match >= 0) {
			const int64_t timestamp = _model.entry(match).ts;
			_clearEventMatchSeek();
			_updateFilterFeedback();
			emit panToMatchingEvent(timestamp);
			return;
		}
	} while (seek.row != seek.limit && !budget.hasExpired(sliceMs));
	if (seek.row == seek.limit) {
		const bool forward = seek.step > 0;
		_clearEventMatchSeek();
		_eventMatchMessage = forward ? tr("No later events match these filters.") : tr("No earlier events match these filters.");
		_updateFilterFeedback();
	}
}

void KsTraceViewer::_clearEventMatchSeek()
{
	_eventMatchTimer.stop();
	_eventMatchSeek.reset();
	_eventMatchMessage.clear();
}

/** Get the index of the first (top) visible row. */
size_t  KsTraceViewer::getTopRow() const
{
	return _view.indexAt(_view.rect().topLeft()).row();
}

/** Position given row at the top of the table. */
void  KsTraceViewer::setTopRow(size_t row)
{
	if (row < static_cast<size_t>(_proxyModel.rowCount())) {
		_deferredTimelineReading.reset();
		_view.scrollToEventRow(row, KsTableView::EventScroll::Top);
	}
}

/** Update the content of the table. */
void KsTraceViewer::update(KsDataStore *data, KsDataStore::UpdateKind kind)
{
	if (kind == KsDataStore::UpdateKind::Visibility) {
		_refreshVisibility(true);
		return;
	}

	_dismissFilteredEvent();
	_data = data;
	const auto [cpu, types] = localFilters();
	_populateLocalFilters(data, cpu, types, streamFilter());
	_restoreEventColumns();
	_model.fill(data);
	if (_mState->activeMarker()._isSet)
		showRow(_mState->activeMarker()._pos, true);
	_resizeToContents();
}

void KsTraceViewer::_refreshVisibility(bool nativeChanged, ssize_t selected, VisibilityRefresh reason)
{
	const auto searchState = _searchFSM.getState();
	const bool keepLiveContext = reason == VisibilityRefresh::TimelineMoved || reason == VisibilityRefresh::EnableTimelineFollow;
	const bool timeOnly = keepLiveContext && !nativeChanged;
	const bool keepPaused = timeOnly && searchState == search_state_t::Paused_s;
	const bool refreshSearch = keepPaused || (followsTimelineWindow() && !_searchQuery.isHidden() &&
		(_liveSearchPending || searchState == search_state_t::InProgress_s || searchState == search_state_t::Done_s));
	auto reusableSearch = refreshSearch && timeOnly ? _takeLiveSearchResults() : std::nullopt;
	if (nativeChanged) {
		_matchingTaskCatalog.reset();
		_invalidateCpuChoices();
		_invalidateEventTypeCounts();
	}
	if (selected < 0)
		selected = originalSelectedRow();
	const auto currentAnchor = _readingAnchor();
	const bool restoreLiveReading = keepLiveContext || reason == VisibilityRefresh::ExpandTimeScope;
	auto wanted = restoreLiveReading ? _deferredTimelineReading.value_or(currentAnchor) : currentAnchor;
	if (currentAnchor.originalTop >= 0) {
		wanted.horizontal = currentAnchor.horizontal;
		wanted.wideHorizontal = currentAnchor.wideHorizontal;
	}
	_deferredTimelineReading.reset();
	if (timeOnly)
		_view.beginTimelineHoverUpdate();
	bool slid = false;
	{
		const QScopedValueRollback<bool> liveRows(_refreshingTimelineRows, timeOnly);
		slid = _refreshingTimelineRows && _proxyModel.slideTimelineRows();
		if (slid) {
			_searchReset();
			_updateFilterFeedback();
			_refreshOpenEventFacets();
		} else {
			_proxyModel.refreshVisibility(nativeChanged);
		}
	}
	const int wantedTop = wanted.originalTop >= 0 ? _proxyModel.nearestVisibleRow(wanted.originalTop) : -1;
	const bool wantedIsVisible = wantedTop >= 0 && _proxyModel.mapRowFromSource(wantedTop) == wanted.originalTop;
	if (wantedIsVisible) {
		_restoreReadingTop(wanted, wantedTop);
	} else if (currentAnchor.originalTop >= 0) {
		const int fallbackTop = currentAnchor.originalTop == wanted.originalTop ? wantedTop :
							     _proxyModel.nearestVisibleRow(currentAnchor.originalTop);
		_restoreReadingTop(currentAnchor, fallbackTop);
	}
	if (reason != VisibilityRefresh::RevealSelection) {
		const auto source = selected >= 0 ? _model.index(selected, 0) : QModelIndex{};
		const auto index = _proxyModel.mapFromSource(source);
		if (index.isValid()) {
			if (!slid || originalSelectedRow() != selected || _filteredRow >= 0)
				_selectEventRow(index, KsTableView::EventScroll::Keep);
		} else if (reason == VisibilityRefresh::ExpandTimeScope && selected >= 0)
			showRow(selected, true);
		else if (keepLiveContext && source.isValid() &&
			 (selected == _filteredRow || !_proxyModel.acceptsTime(_model.entry(selected)))) {
			if (selected != _filteredRow || reason == VisibilityRefresh::EnableTimelineFollow)
				_previewFilteredEvent(selected);
		} else {
			_dismissFilteredEvent();
		}
	} else if (selected >= 0) {
		showRow(selected, true);
	}
	_restoreReadingHorizontal(wanted.horizontal, wanted.wideHorizontal);
	if (keepLiveContext && wanted.originalTop >= 0) {
		const int inset = _view.verticalScrollMode() == QAbstractItemView::ScrollPerPixel ? wanted.clippedPixels : 0;
		if (!wantedIsVisible || _view.rowViewportPosition(wantedTop) != -inset)
			_deferredTimelineReading = wanted;
	}
	if (refreshSearch) {
		_liveSearchResults = std::move(reusableSearch);
		if (keepPaused)
			_startSearch(_searchBackward, SearchStart::Paused);
		else if (!isVisible() || !_showCachedLiveSearch())
			_queueSearchRecount();
	}
	if (timeOnly)
		_view.finishTimelineHoverUpdate(slid);
	if (slid)
		emit liveEventRowsChanged();
}

void KsTraceViewer::_populateLocalFilters(const KsDataStore *data, int cpu, const QString &eventType, int stream)
{
	_invalidateCpuChoices();
	_invalidateEventTypeCounts();
	_taskCatalog.reset();
	_matchingTaskCatalog.reset();
	++_taskCatalogRevision;
	_taskFilterButton.setVisible(data && data->size() > 0 && !(_capturedTime && _capturedTime->task));
	if (!_reorderingRows)
		_clearFilterHistory();
	const QSignalBlocker blockCpu(&_cpuFilter), blockEvent(&_eventTypeFilter), blockStream(&_streamFilter);
	_streamFilter.clear();
	_streamFilter.addItem(tr("All streams"), -1);
	kshark_context *context = nullptr;
	if (data && data->size() > 0 && kshark_instance(&context)) {
		for (int id : KsUtils::getStreamIdList(context)) {
			const auto bounds = data->eventStreamRows(id);
			if (bounds.first == bounds.second)
				continue;
			auto *input = kshark_get_data_stream(context, id);
			const auto path = input->file ? QFile::decodeName(input->file) : QString();
			const auto buffer = kshark_is_tep(input) && !kshark_tep_is_top_stream(input) && input->name ?
					    QString::fromLocal8Bit(input->name) : QString();
			auto label = tr("Stream %1").arg(id);
			if (!path.isEmpty())
				label += QStringLiteral(" · ") + QFileInfo(path).fileName();
			if (!buffer.isEmpty())
				label += QStringLiteral(" / ") + buffer;
			_streamFilter.addItem(label, id);
			_streamFilter.setItemData(_streamFilter.count() - 1,
						  buffer.isEmpty() ? path : path + QStringLiteral(" / ") + buffer,
						  Qt::ToolTipRole);
		}
	}
	_streamFilter.setCurrentIndex(std::max(0, _streamFilter.findData(stream)));
	_cpuFilter.clear();
	_cpuFilter.addItem(tr("All CPUs"), -1);
	_eventTypeKeys = {QSet<quint32>()};
	_eventTypeByKey.clear();
	_eventTypeFilter.setTypeIndexes({});
	_eventTypeFilter.clear();
	_eventTypeFilter.addType({});
	if (data) {
		const auto &catalog = data->eventCatalog();
		for (int recorded: catalog.cpus)
			_cpuFilter.addItem(tr("CPU %1").arg(recorded), recorded);
		for (auto option = catalog.types.cbegin(); option != catalog.types.cend(); ++option) {
			for (quint32 key : option.value())
				_eventTypeByKey.insert(key, _eventTypeFilter.count());
			_eventTypeFilter.addType(option.key());
			_eventTypeKeys.append(option.value());
		}
	}
	_cpuFilter.setCurrentIndex(std::max(0, _cpuFilter.findData(cpu)));
	_cpuFilter.setEnabled(_cpuFilter.count() > 2);
	_eventTypeFilter.setTypeIndexes(_eventTypeFilter.indexesForNames(eventType));
	_eventTypeFilter.setEnabled(_eventTypeKeys.size() > 1);
	_syncLocalFilters();
	_arrangeEventToolbar(width());
}

void KsTraceViewer::_syncLocalFilters()
{
	if (_cpuChoices && (_cpuChoices->scope.stream != streamFilter() || _cpuChoices->scope.types != _eventTypeFilter.typeIndexes()))
		_resetCpuChoices();
	_syncCpuChoices();
	if (_eventTypeCounts && (_eventTypeCounts->scope.cpu != _cpuFilter.currentData().toInt() ||
				 _eventTypeCounts->scope.stream != streamFilter()))
		_resetEventTypeCounts();
	_proxyModel.setCpuFilter(_cpuFilter.currentData().toInt());
	_proxyModel.setStreamFilter(streamFilter());
	const bool showStream = _streamFilter.count() > 2 || streamFilter() >= 0;
	if (showStream == _streamFilter.isHidden()) {
		_streamFilter.setVisible(showStream);
		_arrangeEventToolbar(width());
	}
	_streamFilter.setToolTip(_streamFilter.currentIndex() > 0 ?
		_streamFilter.currentData(Qt::ToolTipRole).toString() : tr("Show events from all loaded recording streams"));
	QSet<quint32> types;
	for (int index : _eventTypeFilter.typeIndexes())
		types.unite(_eventTypeKeys.at(index));
	_proxyModel.setEventTypes(types);
}

void KsTraceViewer::_syncCpuChoices(bool compact)
{
	auto *list = qobject_cast<QListView *>(_cpuFilter.view());
	auto *model = qobject_cast<QStandardItemModel *>(_cpuFilter.model());
	if (!list || !model)
		return;
	const int stream = streamFilter();
	const auto cpus = _data && stream >= 0 ? _data->eventStreamCpus(stream) : QVector<int>();
	const int selected = _cpuFilter.currentIndex();
	QString currentHint;
	for (int index = 1; index < _cpuFilter.count(); ++index) {
		const int cpu = _cpuFilter.itemData(index).toInt();
		const bool recorded = stream < 0 || std::binary_search(cpus.cbegin(), cpus.cend(), cpu);
		const bool excluded = _cpuChoices && _cpuChoices->offset < 0 && _cpuChoices->missing.testBit(cpu);
		const bool available = recorded && !excluded;
		const bool show = available || index == selected;
		auto *item = model->item(index);
		if ((compact || show) && list->isRowHidden(index) == show)
			list->setRowHidden(index, !show);
		if (item->isEnabled() != show)
			item->setEnabled(show);
		const auto hint = !recorded && index == selected ?
			tr("CPU %1 has no events in this stream. Choose another CPU or All CPUs.").arg(cpu) :
			excluded ? tr("CPU %1 has no events matching the other Events filters. Choose another CPU or All CPUs.").arg(cpu) : QString();
		if (item->toolTip() != hint)
			item->setToolTip(hint);
		if (index == selected)
			currentHint = hint;
	}
	_cpuFilter.setToolTip(currentHint.isEmpty() ?
		tr("Filter Events by recorded CPU in the selected stream without changing the timeline") : currentHint);
	_cpuFilter.setAccessibleDescription(_cpuFilter.toolTip());
}

void KsTraceViewer::_prepareCpuChoices(bool opening)
{
	if (!_data || _cpuFilter.count() < 2 ||
	    (!_capturedTime && !_taskFilter && _eventTypeFilter.typeIndexes().isEmpty() && _data->allTextRowsVisible()))
		return;
	if (!_cpuChoices) {
		const CpuChoiceScope scope{streamFilter(), _eventTypeFilter.typeIndexes(),
					   _capturedTime ? std::optional{_capturedTime->range} : std::nullopt,
					   _taskFilter ? _taskFilter : _capturedTime ? _capturedTime->task : std::nullopt};
		for (int index = _recentCpuChoices.size() - 1; index >= 0; --index) {
			if (_recentCpuChoices.at(index).scope == scope) {
				_cpuChoices = _recentCpuChoices.takeAt(index);
				_recentCpuChoices.append(*_cpuChoices);
				_syncCpuChoices(opening);
				if (_cpuFilter.currentIndex() > 0 && !_proxyModel.rowCount())
					_updateFilterFeedback();
				return;
			}
		}
		const auto &recorded = _data->eventCatalog().cpus;
		const auto candidates = scope.stream < 0 ? recorded : _data->eventStreamCpus(scope.stream);
		_cpuChoices = CpuChoices{scope, 0, candidates.size(),
					 QBitArray(recorded.isEmpty() ? 0 : recorded.constLast() + 1)};
		for (int cpu : candidates)
			_cpuChoices->missing.setBit(cpu);
		if (scope.time && followsTimelineWindow()) {
			const auto nearby = std::find_if(_recentCpuChoices.crbegin(), _recentCpuChoices.crend(), [&](const CpuChoices &previous) {
				return previous.scope.time && previous.scope.stream == scope.stream &&
				       previous.scope.types == scope.types && previous.scope.task == scope.task;
			});
			if (nearby != _recentCpuChoices.crend()) {
				auto missing = _proxyModel.nearbyMissingCpus(*nearby->scope.time, _cpuChoices->missing, nearby->missing);
				if (missing) {
					_cpuChoices->offset = -1;
					_cpuChoices->remaining = missing->count(true);
					_cpuChoices->missing = std::move(*missing);
					_publishCpuChoices(opening);
					return;
				}
			}
		}
	}
	if (opening) {
		if (_cpuChoices->offset >= 0)
			_scanCpuChoices(true);
		_syncCpuChoices();
	} else
		_syncCpuChoices(false);
	if (_cpuChoices->offset >= 0)
		_cpuChoiceTimer.start();
}

void KsTraceViewer::_scanCpuChoices(bool opening)
{
	constexpr int batchSize = 16384;
	constexpr int sliceMs = 2;
	if (!opening && !_cpuFilter.view()->isVisible()) {
		_cpuChoiceTimer.stop();
		return;
	}
	auto &choices = *_cpuChoices;
	QElapsedTimer budget;
	if (!opening)
		budget.start();
	do {
		choices.offset = _proxyModel.scanAvailableCpus(choices.offset, batchSize, choices.missing, choices.remaining);
	} while (!opening && choices.offset >= 0 && !budget.hasExpired(sliceMs));
	if (choices.offset < 0)
		_publishCpuChoices(opening);
}

void KsTraceViewer::_publishCpuChoices(bool compact)
{
	_cpuChoiceTimer.stop();
	constexpr int scopeLimit = 6;
	if (_recentCpuChoices.size() == scopeLimit)
		_recentCpuChoices.removeFirst();
	_recentCpuChoices.append(*_cpuChoices);
	_syncCpuChoices(compact);
	if (_cpuFilter.currentIndex() > 0 && !_proxyModel.rowCount())
		_updateFilterFeedback();
}

void KsTraceViewer::_resetCpuChoices(bool sync)
{
	if (!_cpuChoices)
		return;
	_cpuChoiceTimer.stop();
	_cpuChoices.reset();
	if (sync)
		_syncCpuChoices();
}

void KsTraceViewer::_invalidateCpuChoices()
{
	_recentCpuChoices.clear();
	_resetCpuChoices();
}

KsTraceViewer::EventTypeScope KsTraceViewer::_eventTypeScope() const
{
	return {_cpuFilter.currentData().toInt(), streamFilter(),
		_capturedTime ? std::optional{_capturedTime->range} : std::nullopt,
		_taskFilter ? _taskFilter : _capturedTime ? _capturedTime->task : std::nullopt};
}

bool KsTraceViewer::_moveEventTypeCounts(EventTypeCounts &counts, const EventTypeScope &scope)
{
	if (counts.offset >= 0 || !counts.scope.time || !scope.time || counts.scope.cpu != scope.cpu ||
	    counts.scope.stream != scope.stream || counts.scope.task != scope.task)
		return false;
	if (!_proxyModel.adjustEventTypeCounts(*counts.scope.time, *scope.time, _eventTypeByKey, counts.counts))
		return false;
	counts.scope = scope;
	return true;
}

void KsTraceViewer::_prepareEventTypeCounts(bool opening)
{
	if (!_data || _eventTypeFilter.count() < 2)
		return;
	if (!_eventTypeCounts) {
		const auto scope = _eventTypeScope();
		const auto &catalog = _data->eventCatalog();
		if (!scope.time && !scope.task && scope.cpu < 0 && _data->allTextRowsVisible() && !catalog.streamCounts.isEmpty()) {
			_eventTypeCounts = EventTypeCounts{scope, -1, QVector<int>(_eventTypeFilter.count(), 0)};
			auto &totals = _eventTypeCounts->counts;
			totals[0] = scope.stream < 0 ? _data->size() : catalog.streamCounts.value(scope.stream);
			for (auto type = catalog.typeCounts.cbegin(); type != catalog.typeCounts.cend(); ++type)
				if (scope.stream < 0 || (type.key() >> 16) == quint32(scope.stream))
					if (const int index = _eventTypeByKey.value(type.key(), -1); index > 0)
						totals[index] += type.value();
			_publishEventTypeCounts();
			return;
		}
		for (int index = _recentEventTypeCounts.size() - 1; index >= 0; --index) {
			if (_recentEventTypeCounts.at(index).scope == scope) {
				_eventTypeCounts = _recentEventTypeCounts.takeAt(index);
				_recentEventTypeCounts.append(*_eventTypeCounts);
				_publishEventTypeCounts();
				return;
			}
		}
		if (followsTimelineWindow()) {
			for (int index = _recentEventTypeCounts.size() - 1; index >= 0; --index) {
				auto nearby = _recentEventTypeCounts.at(index);
				if (_moveEventTypeCounts(nearby, scope)) {
					_eventTypeCounts = std::move(nearby);
					_cacheEventTypeCounts();
					_publishEventTypeCounts();
					return;
				}
			}
		}
		_eventTypeCounts = EventTypeCounts{scope, 0, QVector<int>(_eventTypeFilter.count(), 0)};
		if (opening)
			_countEventTypes(true);
		if (_eventTypeCounts->offset >= 0) {
			_eventTypeFilter.setItemText(0, tr("All events · counting…"));
			_eventTypeFilter.setItemData(0, tr("counting…"), eventTypeCountText);
		}
	}
	if (_eventTypeCounts->offset >= 0)
		_eventTypeCountTimer.start();
}

void KsTraceViewer::_countEventTypes(bool opening)
{
	constexpr int batchSize = 16384;
	constexpr int sliceMs = 2;
	if (!opening && !_eventTypeFilter.view()->isVisible()) {
		_eventTypeCountTimer.stop();
		return;
	}
	QElapsedTimer budget;
	if (!opening)
		budget.start();

	auto &count = *_eventTypeCounts;
	do {
		count.offset = _proxyModel.countEventTypes(count.offset, batchSize, _eventTypeByKey, count.counts);
	} while (!opening && count.offset >= 0 && !budget.hasExpired(sliceMs));
	if (count.offset >= 0)
		return;
	_eventTypeCountTimer.stop();
	_cacheEventTypeCounts();
	_publishEventTypeCounts();
}

void KsTraceViewer::_cacheEventTypeCounts()
{
	const auto &count = *_eventTypeCounts;
	constexpr int scopeLimit = 6;
	constexpr int catalogLimit = 32768;
	if (count.counts.size() <= catalogLimit) {
		if (_recentEventTypeCounts.size() == scopeLimit)
			_recentEventTypeCounts.removeFirst();
		_recentEventTypeCounts.append(count);
	}
}

void KsTraceViewer::_publishEventTypeCounts()
{
	_eventTypeFilter.setTypeCounts(_eventTypeCounts->counts);
}

void KsTraceViewer::_resetEventTypeCounts()
{
	if (!_eventTypeCounts)
		return;
	_eventTypeCountTimer.stop();
	_eventTypeCounts.reset();
	_eventTypeFilter.setTypeCounts({});
}

void KsTraceViewer::_invalidateEventTypeCounts()
{
	_recentEventTypeCounts.clear();
	_resetEventTypeCounts();
}

void KsTraceViewer::_refreshOpenEventFacets()
{
	if (!_cpuChoices && _cpuFilter.view()->isVisible())
		_prepareCpuChoices(false);
	if (!_eventTypeCounts && _eventTypeFilter.view()->isVisible())
		_prepareEventTypeCounts(false);
}

bool KsTraceViewer::_hasEventFilter(EventFilter filter) const
{
	switch (filter) {
	case EventFilter::Stream: return _streamFilter.currentIndex() > 0;
	case EventFilter::Cpu: return _cpuFilter.currentIndex() > 0;
	case EventFilter::Type: return !_eventTypeFilter.typeIndexes().isEmpty();
	case EventFilter::Time: return _capturedTime.has_value();
	case EventFilter::Task: return _taskFilter || (_capturedTime && _capturedTime->task);
	}
	return false;
}

QString KsTraceViewer::_clearEventFilterLabel(EventFilter filter) const
{
	switch (filter) {
	case EventFilter::Stream: return tr("Clear recording stream filter");
	case EventFilter::Cpu: return tr("Clear CPU filter");
	case EventFilter::Type: return tr("Clear event type filter");
	case EventFilter::Time: return tr("Clear time filter");
	case EventFilter::Task: return tr("Clear task filter");
	}
	return {};
}

std::optional<KsTraceViewer::EventFilter> KsTraceViewer::_primaryEmptyEventFilter() const
{
	if (_hasEventFilter(EventFilter::Cpu) && !_cpuFilter.currentData(Qt::ToolTipRole).toString().isEmpty())
		return EventFilter::Cpu;
	std::optional<EventFilter> only;
	for (auto filter : {EventFilter::Stream, EventFilter::Cpu, EventFilter::Type, EventFilter::Time, EventFilter::Task}) {
		if (!_hasEventFilter(filter))
			continue;
		if (only)
			return {};
		only = filter;
	}
	return only;
}

void KsTraceViewer::_clearEventFilter(EventFilter filter)
{
	if (!_hasEventFilter(filter))
		return;
	bool changed;
	if (filter == EventFilter::Time) {
		changed = _syncScope({}, _taskFilter ? _taskFilter : _capturedTime->task);
	} else if (filter == EventFilter::Task) {
		auto time = _capturedTime;
		if (time)
			time->task.reset();
		changed = _syncScope(time);
	} else {
		changed = _setLocalFilterIndexes(filter == EventFilter::Cpu ? 0 : _cpuFilter.currentIndex(),
						filter == EventFilter::Type ? 0 : -1,
						filter == EventFilter::Stream ? 0 : _streamFilter.currentIndex());
	}
	if (changed)
		_refreshVisibility();
	_view.setFocus(Qt::OtherFocusReason);
}

void KsTraceViewer::_applyLocalFilterIndexes(int cpu, int type, ssize_t selected, TimeUpdate update, int stream)
{
	const bool filtersChanged = _setLocalFilterIndexes(cpu, type, stream);
	bool timeChanged = false;
	const bool discardedScope = update == TimeUpdate::Clear && _hasFilterHistory();
	if (update == TimeUpdate::Clear) {
		_clearFilterHistory();
		timeChanged = _syncScope();
	} else if (update == TimeUpdate::RevealOutsideScope) {
		const auto task = selected >= 0 && _proxyModel.acceptsTask(*_data->rows()[selected]) ? _taskFilter : std::nullopt;
		timeChanged = _syncScope({}, task);
	} else if (update == TimeUpdate::IncludeAllTasks) {
		auto time = _capturedTime;
		if (time)
			time->task.reset();
		timeChanged = _syncScope(time);
	}
	if (filtersChanged || timeChanged)
		_refreshVisibility(false, selected);
	else if (discardedScope)
		_updateFilterFeedback();
}

bool KsTraceViewer::_setLocalFilterIndexes(int cpu, int type, int stream)
{
	return _setLocalFilterIndexes(cpu, type < 0 ? _eventTypeFilter.typeIndexes() :
				      type > 0 ? QSet<int>{type} : QSet<int>{}, stream);
}

bool KsTraceViewer::_setLocalFilterIndexes(int cpu, const QSet<int> &types, int stream)
{
	if (stream < 0)
		stream = _streamFilter.currentIndex();
	if (cpu == _cpuFilter.currentIndex() && types == _eventTypeFilter.typeIndexes() &&
	    stream == _streamFilter.currentIndex())
		return false;
	const QSignalBlocker blockCpu(&_cpuFilter), blockType(&_eventTypeFilter), blockStream(&_streamFilter);
	_cpuFilter.setCurrentIndex(cpu);
	_eventTypeFilter.setTypeIndexes(types);
	_streamFilter.setCurrentIndex(stream);
	_syncLocalFilters();
	return true;
}

std::optional<KsFilterProxyModel::TimeRange> KsTraceViewer::_markerTimeRange() const
{
	if (!_mState || !_data)
		return {};
	const auto first = _mState->markerAPos(), last = _mState->markerBPos();
	if (first < 0 || last < 0 || first >= _data->size() || last >= _data->size())
		return {};
	const auto firstTime = _data->rows()[first]->ts, lastTime = _data->rows()[last]->ts;
	return KsFilterProxyModel::TimeRange{std::min(firstTime, lastTime), std::max(firstTime, lastTime)};
}

void KsTraceViewer::filterToTimelineWindow(int64_t first, int64_t last, int clockStream)
{
	if (_data && _data->size() > 0 && first <= last)
		_captureTimeFilter(CapturedTime{CapturedTime::Source::Timeline, {first, last}, {}, eventRangeClock(clockStream)});
}

bool KsTraceViewer::filterToTrackColumn(int64_t first, int64_t last, int stream, int cpu, int pid)
{
	if (!_data || _data->size() <= 0 || first > last || stream < 0 || (cpu < 0 && pid < 0))
		return false;
	const int streamIndex = _streamFilter.findData(stream);
	const int cpuIndex = cpu < 0 ? 0 : _cpuFilter.findData(cpu);
	if (streamIndex < 0 || cpuIndex < 0)
		return false;
	CapturedTime time{CapturedTime::Source::TrackColumn, {first, last}, {}, eventRangeClock(stream)};
	if (cpu < 0)
		time.task = qMakePair(stream, pid);
	_applyLinkedFilters(time, cpuIndex, -1, streamIndex);
	return true;
}

void KsTraceViewer::followTimelineWindow()
{
	if (_timelineWindow && !followsTimelineWindow())
		_captureTimeFilter(CapturedTime{CapturedTime::Source::VisibleTimeline, *_timelineWindow});
}

void KsTraceViewer::showAllEventTimes()
{
	if (_capturedTime)
		_captureTimeFilter();
}

void KsTraceViewer::updateTimelineWindow(std::optional<KsFilterProxyModel::TimeRange> range)
{
	const bool availableChanged = _timelineWindow.has_value() != range.has_value();
	_timelineWindow = range;
	if (availableChanged)
		_syncTimeFollowButton();
	if (isVisible() && followsTimelineWindow() && range && _capturedTime->range != *range &&
	    !_timelineWindowRefresh.isActive())
		_timelineWindowRefresh.start();
}

void KsTraceViewer::_syncTimeFollowButton()
{
	const bool following = followsTimelineWindow();
	_timeFollowButton.setEnabled(_timeFilterButton.isEnabled() && _timelineWindow.has_value());
	_timeFollowButton.setChecked(following);
	const auto hint = following ? tr("Freeze Events at the current timeline range. Other filters stay applied.") :
				     tr("Update Events as you zoom or pan the timeline. Other filters stay applied.");
	_timeFollowButton.setToolTip(hint);
	_timeFollowButton.setAccessibleDescription(hint);
}

void KsTraceViewer::_refreshTimelineWindow()
{
	_timelineWindowRefresh.stop();
	if (!followsTimelineWindow() || !_timelineWindow || _capturedTime->range == *_timelineWindow)
		return;
	_clearEventMatchSeek();
	const auto *previewEntry = _filteredRow >= 0 && _data && _filteredRow < _data->size() ?
				   _data->rows()[_filteredRow] : nullptr;
	const bool previewWasInTime = previewEntry && _proxyModel.acceptsTime(*previewEntry);
	_capturedTime->range = *_timelineWindow;
	const auto change = _proxyModel.updateTimelineScope(*_timelineWindow);
	const bool previewTimeChanged = previewEntry && previewWasInTime != _proxyModel.acceptsTime(*previewEntry);
	if (change != KsFilterProxyModel::TimelineScopeChange::BoundsOnly) {
		_resetCpuChoices(!_cpuFilter.view()->isVisible());
		if (_eventTypeCounts && _eventTypeFilter.view()->isVisible() &&
		    _moveEventTypeCounts(*_eventTypeCounts, _eventTypeScope())) {
			_cacheEventTypeCounts();
			_publishEventTypeCounts();
		} else {
			_resetEventTypeCounts();
		}
	}
	if (change == KsFilterProxyModel::TimelineScopeChange::Rows)
		_refreshVisibility(false, -1, VisibilityRefresh::TimelineMoved);
	else {
		_updateFilterFeedback();
		if (change == KsFilterProxyModel::TimelineScopeChange::Facets)
			_refreshOpenEventFacets();
	}
	if (previewTimeChanged && isVisible())
		_renderFilteredEvent();
}

void KsTraceViewer::filterToSlice(int64_t first, int64_t last, std::optional<KsFilterProxyModel::TaskKey> task)
{
	filterToSlice(first, last, task, -1);
}

void KsTraceViewer::filterToSlice(int64_t first, int64_t last, std::optional<KsFilterProxyModel::TaskKey> task, int clockStream)
{
	if (!_data || _data->size() <= 0 || first > last)
		return;
	_applyLinkedFilters({CapturedTime::Source::Slice, {first, last}, task, eventRangeClock(task ? task->first : clockStream)},
			    _cpuFilter.currentIndex(), -1, _streamFilter.currentIndex());
}

void KsTraceViewer::filterToCallInterval(int64_t first, int64_t last)
{
	filterToCallInterval(first, last, -1);
}

void KsTraceViewer::filterToCallInterval(int64_t first, int64_t last, int clockStream)
{
	if (!_data || _data->size() <= 0 || first > last)
		return;
	_applyLinkedFilters({CapturedTime::Source::Slice, {first, last}, _capturedTime ? _capturedTime->task : std::nullopt,
			     eventRangeClock(clockStream)},
			    _cpuFilter.currentIndex(), -1, _streamFilter.currentIndex(), -1, _taskFilter);
}

void KsTraceViewer::_captureTimeFilter(std::optional<CapturedTime> time, ssize_t selected)
{
	const auto task = _taskFilter ? _taskFilter : _capturedTime ? _capturedTime->task : std::nullopt;
	auto previous = time ? std::optional{_localFilterState(false)} : std::nullopt;
	const bool sourceChanged = time && _capturedTime && time->source != _capturedTime->source;
	const bool wasFollowing = followsTimelineWindow();
	const bool changed = _syncScope(time, task);
	if (changed || !time || sourceChanged) {
		_beforeRevealFilters.reset();
		_beforeRowFilters.reset();
		_beforeLinkedFilters = changed || wasFollowing != followsTimelineWindow() ? std::move(previous) : std::nullopt;
	}
	if (!changed) {
		_updateFilterFeedback();
	} else if (followsTimelineWindow()) {
		_clearEventMatchSeek();
		if (_proxyModel.updateTimelineScope(time->range) == KsFilterProxyModel::TimelineScopeChange::Rows) {
			_refreshVisibility(false, selected, VisibilityRefresh::EnableTimelineFollow);
		} else {
			_updateFilterFeedback();
			_refreshOpenEventFacets();
			if (isVisible())
				_renderFilteredEvent();
		}
	} else {
		_refreshVisibility(false, selected, time ? VisibilityRefresh::RevealSelection : VisibilityRefresh::ExpandTimeScope);
	}
}

void KsTraceViewer::_editTimeFilter(std::optional<TimeAnchor> anchor)
{
	if (!_data || _data->size() <= 0)
		return;

	const auto first = _data->rows()[0]->ts, last = _data->rows()[_data->size() - 1]->ts;
	auto range = _capturedTime ? _capturedTime->range : qMakePair(first, last);
	if (anchor) {
		if (anchor->edge == TimeAnchor::Edge::Start)
			range.first = anchor->timestamp;
		else
			range.second = anchor->timestamp;
	}
	QDialog dialog(window());
	dialog.setObjectName(QStringLiteral("trace-events-custom-time-dialog"));
	dialog.setWindowTitle(tr("Filter Events by time"));
	connect(&_proxyModel, &QAbstractItemModel::modelAboutToBeReset, &dialog, &QDialog::reject);

	QFormLayout layout(&dialog);
	layout.setRowWrapPolicy(QFormLayout::WrapLongRows);
	QLabel hint(tr("Enter recorded timestamps, including both endpoints. Paste a timestamp from Events, or add ns, µs, ms or s. Without a unit, use seconds."), &dialog);
	hint.setWordWrap(true);
	layout.addRow(&hint);
	QLineEdit start(KsUtils::timelineTimestamp(range.first), &dialog), end(KsUtils::timelineTimestamp(range.second), &dialog);
	start.setObjectName(QStringLiteral("trace-events-custom-time-start"));
	end.setObjectName(QStringLiteral("trace-events-custom-time-end"));
	QLabel error(&dialog);
	error.setObjectName(QStringLiteral("trace-events-custom-time-error"));
	error.setWordWrap(true);
	error.hide();
	const auto fillRange = [&](const KsFilterProxyModel::TimeRange &bounds) {
		start.setText(KsUtils::timelineTimestamp(bounds.first));
		end.setText(KsUtils::timelineTimestamp(bounds.second));
		error.hide();
		start.setFocus(Qt::OtherFocusReason);
		start.selectAll();
	};
	if (!anchor) {
		auto *sources = new QHBoxLayout;
		const auto addSource = [&](const QString &label, const char *name, const QString &unavailable,
					   std::optional<KsFilterProxyModel::TimeRange> bounds) {
			auto *button = new QPushButton(label, &dialog);
			button->setObjectName(QString::fromLatin1(name));
			button->setAutoDefault(false);
			button->setEnabled(bounds.has_value());
			button->setToolTip(bounds ? tr("Fill Start and End without applying the filter.") : unavailable);
			button->setAccessibleDescription(button->toolTip());
			if (bounds) {
				connect(button, &QPushButton::clicked, &dialog, [&fillRange, bounds = *bounds] {
					fillRange(bounds);
				});
			}
			sources->addWidget(button);
		};
		addSource(tr("Visible timeline"), "trace-events-custom-time-from-timeline",
			  tr("No visible timeline range is available."), _timelineWindow);
		addSource(tr("A/B markers"), "trace-events-custom-time-from-markers",
			  tr("Set both markers in the timeline first."), _markerTimeRange());
		sources->addStretch();
		layout.addRow(tr("Fill from:"), sources);
	}
	layout.addRow(tr("&Start:"), &start);
	layout.addRow(tr("&End:"), &end);
	layout.addRow(&error);
	QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	const auto showError = [&](const QString &message) {
		error.setText(message);
		error.show();
	};
	if (!anchor) {
		auto *paste = buttons.addButton(tr("&Paste range"), QDialogButtonBox::ActionRole);
		paste->setObjectName(QStringLiteral("trace-events-custom-time-paste"));
		paste->setAutoDefault(false);
		paste->setToolTip(tr("Fill both endpoints with a range from Copy time range. Does not apply the filter."));
		connect(paste, &QPushButton::clicked, &dialog, [&] {
			const auto text = QApplication::clipboard()->text();
			const auto separator = text.indexOf(QLatin1Char('\t'));
			if (separator < 0 || text.indexOf(QLatin1Char('\t'), separator + 1) >= 0) {
				showError(tr("Use Copy time range, or copy two timestamps separated by a tab."));
				return;
			}
			const auto from = KsUtils::parseTraceTime(text.left(separator), true);
			const auto to = KsUtils::parseTraceTime(text.mid(separator + 1), true);
			if (!from || !to) {
				showError(tr("Both pasted timestamps must be precise to whole nanoseconds."));
				return;
			}
			if (*from > *to) {
				showError(tr("End cannot be earlier than Start."));
				return;
			}
			fillRange(qMakePair(*from, *to));
		});
	}
	auto *apply = buttons.button(QDialogButtonBox::Ok);
	apply->setObjectName(QStringLiteral("trace-events-custom-time-apply"));
	apply->setText(tr("&Filter"));
	apply->setDefault(true);
	layout.addRow(&buttons);
	connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	for (auto *field : {&start, &end})
		connect(field, &QLineEdit::textChanged, &error, &QLabel::hide);
	const auto fail = [&](QLineEdit &field, const QString &message) {
		showError(message);
		field.setFocus();
	};
	KsFilterProxyModel::TimeRange entered;
	connect(&buttons, &QDialogButtonBox::accepted, &dialog, [&] {
		const auto from = KsUtils::parseTraceTime(start.text(), true);
		if (!from) {
			fail(start, tr("Enter a start timestamp precise to whole nanoseconds."));
			return;
		}
		const auto to = KsUtils::parseTraceTime(end.text(), true);
		if (!to) {
			fail(end, tr("Enter an end timestamp precise to whole nanoseconds."));
			return;
		}
		if (*from > *to) {
			fail(end, tr("End cannot be earlier than Start."));
			return;
		}
		entered = qMakePair(*from, *to);
		dialog.accept();
	});
	dialog.resize(430, dialog.sizeHint().height());
	auto &input = anchor && anchor->edge == TimeAnchor::Edge::Start ? end : start;
	input.setFocus();
	input.selectAll();
	if (dialog.exec() == QDialog::Accepted) {
		_captureTimeFilter(CapturedTime{CapturedTime::Source::Custom, entered});
		_view.setFocus(Qt::OtherFocusReason);
	}
}

bool KsTraceViewer::_syncScope(std::optional<CapturedTime> time, std::optional<KsFilterProxyModel::TaskKey> task)
{
	if (time && time->task)
		task.reset();
	const bool changed = time.has_value() != _capturedTime.has_value() ||
			     (time && (time->range != _capturedTime->range || time->task != _capturedTime->task ||
				       !(time->clock == _capturedTime->clock))) ||
			     task != _taskFilter;
	if (changed) {
		_resetCpuChoices();
		_resetEventTypeCounts();
	}
	_capturedTime = time;
	_taskFilter = task;
	_proxyModel.setTimeFilter(time ? std::optional{time->range} : std::nullopt, followsTimelineWindow());
	_proxyModel.setTaskFilter(task ? task : time ? time->task : std::nullopt);
	_taskFilterButton.setMenu(task ? _eventTaskMenu : nullptr);
	_taskFilterButton.setPopupMode(task ? QToolButton::MenuButtonPopup : QToolButton::DelayedPopup);
	if (task) {
		_taskFilterButton.setText(tr("PID %1 ×").arg(task->second));
		_taskFilterButton.setAccessibleName(tr("Clear task filter for PID %1").arg(task->second));
		_taskFilterButton.setToolTip(tr("Events recorded under PID %1 in stream %2. Click to clear the task filter, or use the arrow to change tasks.")
					    .arg(task->second).arg(task->first));
	} else {
		_taskFilterButton.setText(tr("All tasks…"));
		_taskFilterButton.setAccessibleName(tr("Filter Events by recorded task"));
		_taskFilterButton.setToolTip(tr("Choose a recorded task without changing the CPU, event type, or time filters."));
	}
	_taskFilterButton.setVisible(_data && _data->size() > 0 && !(time && time->task));
	QString label = tr("All time");
	if (time) {
		switch (time->source) {
		case CapturedTime::Source::Timeline: label = tr("Timeline range"); break;
		case CapturedTime::Source::VisibleTimeline: label = tr("Visible time"); break;
		case CapturedTime::Source::Markers: label = tr("A/B range"); break;
		case CapturedTime::Source::Slice:
			label = time->task ? tr("PID %1 range").arg(time->task->second) : tr("Slice range");
			break;
		case CapturedTime::Source::Analysis: label = tr("Analysis range"); break;
		case CapturedTime::Source::Custom: label = tr("Custom range"); break;
		case CapturedTime::Source::TrackColumn:
			label = time->task ? tr("PID %1 column").arg(time->task->second) : tr("Track column");
			break;
		}
	}
	_timeFilterButton.setText(label);
	_timeFilterButton.setAccessibleName(tr("Filter Events by time: %1").arg(_timeFilterButton.text()));
	_syncTimeFollowButton();
	_arrangeEventToolbar(width());
	return changed;
}

void KsTraceViewer::_chooseEventTask()
{
	if (!_data || _data->size() <= 0 || (_capturedTime && _capturedTime->task))
		return;
	using TaskKey = KsFilterProxyModel::TaskKey;
	const auto revision = _taskCatalogRevision;
	const int stream = streamFilter();
	const auto filters = localFilters();
	const auto range = _capturedTime ? std::optional{_capturedTime->range} : std::nullopt;
	if (_matchingTaskCatalog && (_matchingTaskCatalog->filters != filters || _matchingTaskCatalog->stream != stream ||
				    _matchingTaskCatalog->range != range))
		_matchingTaskCatalog.reset();
	const bool multipleStreams = _streamFilter.count() > 2;
	QDialog picker(this);
	picker.setObjectName(QStringLiteral("trace-events-task-picker"));
	picker.setWindowTitle(tr("Filter Events by task"));
	auto *layout = new QVBoxLayout(&picker);
	auto *status = new QLabel(tr("Reading recorded tasks…"), &picker);
	status->setObjectName(QStringLiteral("trace-events-task-status"));
	status->setWordWrap(true);
	layout->addWidget(status);
	auto *onlyMatching = new QCheckBox(tr("Only tasks matching current filters"), &picker);
	onlyMatching->setObjectName(QStringLiteral("trace-events-task-matching"));
	const bool hasScope = _proxyModel.taskPickerHasFilters();
	onlyMatching->setChecked(hasScope);
	onlyMatching->setVisible(hasScope);
	layout->addWidget(onlyMatching);
	auto *search = new QLineEdit(&picker);
	search->setObjectName(QStringLiteral("trace-events-task-search"));
	search->setPlaceholderText(tr("Find by task name or PID"));
	search->setAccessibleName(tr("Find by task name or PID"));
	layout->addWidget(search);
	auto *searchStatus = new QLabel(&picker);
	searchStatus->setObjectName(QStringLiteral("trace-events-task-search-status"));
	searchStatus->hide();
	layout->addWidget(searchStatus);
	auto *list = new QListView(&picker);
	list->setObjectName(QStringLiteral("trace-events-task-list"));
	list->setAccessibleName(tr("Recorded tasks"));
	list->setUniformItemSizes(true);
	list->setEditTriggers(QAbstractItemView::NoEditTriggers);
	layout->addWidget(list, 1);
	EventTaskList items(multipleStreams);
	EventTaskMatches matches(items);
	list->setModel(&matches);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &picker);
	auto *confirm = buttons->button(QDialogButtonBox::Ok);
	confirm->setText(tr("Filter"));
	confirm->setEnabled(false);
	layout->addWidget(buttons);
	connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
	connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
	connect(list, &QListView::activated, &picker, &QDialog::accept);
	bool preferCurrent = _taskFilter.has_value(), populating = false;
	connect(list->selectionModel(), &QItemSelectionModel::currentChanged, &picker, [&](const QModelIndex &index) {
		if (index.isValid() && !populating)
			preferCurrent = false;
		confirm->setEnabled(index.isValid());
	});
	const auto ensureSelection = [&] {
		if (!preferCurrent && !list->currentIndex().isValid())
			list->setCurrentIndex(matches.index(0, 0));
		confirm->setEnabled(list->currentIndex().isValid());
	};
	QTimer scanner, matcher;
	const auto updateSearch = [&] {
		const bool pending = items.nameSearchPending();
		if (pending && !matcher.isActive())
			matcher.start(0);
		else if (!pending)
			matcher.stop();
		const bool searching = !search->text().trimmed().isEmpty();
		if (searching) {
			const int count = matches.rowCount();
			if (pending || scanner.isActive())
				searchStatus->setText(tr("Searching tasks… Found: %L1").arg(count));
			else if (count)
				searchStatus->setText(tr("Matching tasks: %L1").arg(count));
			else
				searchStatus->setText(tr("No matching tasks. Try another name or PID."));
		}
		searchStatus->setVisible(searching);
	};
	connect(&matcher, &QTimer::timeout, &picker, [&] {
		items.advanceNameSearch();
		ensureSelection();
		updateSearch();
	});
	connect(&picker, &QDialog::finished, &scanner, &QTimer::stop);
	connect(&picker, &QDialog::finished, &matcher, &QTimer::stop);
	connect(list, &QListView::clicked, &picker, [&](const QModelIndex &) { preferCurrent = false; });
	connect(search, &QLineEdit::textChanged, &picker, [&](const QString &text) {
		preferCurrent = false;
		matches.setQuery(text);
		ensureSelection();
		updateSearch();
	});
	const auto populate = [&](QVector<TaskKey>::const_iterator begin, QVector<TaskKey>::const_iterator end) {
		QScopedValueRollback<bool> updating(populating, true);
		const int first = items.rowCount();
		items.append(begin, end, stream);
		if (preferCurrent) {
			for (int row = first; row < items.rowCount(); ++row) {
				if (items.key(row) != _taskFilter)
					continue;
				const auto index = matches.mapFromSource(items.index(row));
				if (index.isValid())
					list->setCurrentIndex(index);
				preferCurrent = false;
				break;
			}
		}
		ensureSelection();
		updateSearch();
	};
	const auto showCount = [&] {
		if (items.rowCount() > 0)
			status->setText(onlyMatching->isChecked() ? tr("Tasks matching Events filters: %L1").arg(items.rowCount())
							 : tr("Recorded tasks: %L1").arg(items.rowCount()));
		else if (onlyMatching->isChecked())
			status->setText(tr("No tasks match. Uncheck the box to browse recorded tasks."));
		else
			status->setText(tr("No recorded tasks in this stream."));
	};
	QSet<TaskKey> keys;
	int cursor = 0, cachedCursor = 0;
	constexpr int cachedBatchSize = 1024;
	connect(&_proxyModel, &QAbstractItemModel::modelAboutToBeReset, &picker, [&] {
		if (picker.isVisible())
			picker.reject();
	});
	connect(onlyMatching, &QCheckBox::toggled, &picker, [&] {
		keys.clear();
		cursor = 0;
		cachedCursor = 0;
		items.clear();
		preferCurrent = _taskFilter.has_value() && search->text().isEmpty();
		confirm->setEnabled(false);
		status->setText(tr("Reading recorded tasks…"));
		scanner.start(1);
		updateSearch();
	});
	connect(&scanner, &QTimer::timeout, &picker, [&] {
		if (revision != _taskCatalogRevision) {
			picker.reject();
			return;
		}
		const bool matching = onlyMatching->isChecked();
		const bool hasRecordedCatalog = _taskCatalog && (_taskCatalog->stream < 0 || _taskCatalog->stream == stream);
		const auto *catalog = matching ? (_matchingTaskCatalog ? &_matchingTaskCatalog->tasks : nullptr)
					       : (hasRecordedCatalog ? &_taskCatalog->tasks : nullptr);
		if (catalog) {
			auto first = catalog->cbegin(), last = catalog->cend();
			if (stream >= 0) {
				first = std::lower_bound(first, last, TaskKey{stream, 0});
				last = std::lower_bound(first, last, TaskKey{stream + 1, 0});
			}
			const auto begin = first + cachedCursor;
			const auto end = begin + std::min<qsizetype>(cachedBatchSize, last - begin);
			populate(begin, end);
			cachedCursor = end - first;
			if (end != last) {
				status->setText(tr("Reading recorded tasks… %L1 found so far").arg(items.rowCount()));
				return;
			}
		} else {
			QVector<TaskKey> discovered;
			QElapsedTimer slice;
			slice.start();
			do {
				cursor = _proxyModel.scanTaskKeys(cursor, 1024, matching, keys, &discovered);
			} while (cursor >= 0 && discovered.size() < 512 && !slice.hasExpired(4));
			populate(discovered.cbegin(), discovered.cend());
			if (cursor >= 0) {
				status->setText(tr("Reading recorded tasks… %L1 found so far").arg(items.rowCount()));
				return;
			}
			QVector<TaskKey> collected(keys.cbegin(), keys.cend());
			keys.clear();
			std::sort(collected.begin(), collected.end());
			if (matching)
				_matchingTaskCatalog = MatchingTaskCatalog{filters, stream, range, std::move(collected)};
			else
				_taskCatalog = RecordedTaskCatalog{stream, std::move(collected)};
		}
		scanner.stop();
		preferCurrent = false;
		ensureSelection();
		showCount();
		updateSearch();
	});
	picker.resize(440, 340);
	search->setFocus(Qt::OtherFocusReason);
	scanner.start(1);
	if (picker.exec() != QDialog::Accepted || revision != _taskCatalogRevision)
		return;
	const int selected = matches.mapToSource(list->currentIndex()).row();
	if (selected >= 0 && selected < items.rowCount() && _syncScope(_capturedTime, items.key(selected)))
		_refreshVisibility();
	_view.setFocus(Qt::OtherFocusReason);
}

int KsTraceViewer::_eventTypeIndex(size_t row) const
{
	if (!_data || row >= static_cast<size_t>(_data->size()))
		return -1;
	const auto &entry = *_data->rows()[row];
	if (entry.event_id < 0)
		return -1;
	return _eventTypeByKey.value(KsDataStore::eventKey(entry), -1);
}

void KsTraceViewer::_populateEventFilters(QMenu *filters, size_t row)
{
	if (!_data || row >= static_cast<size_t>(_data->size()))
		return;
	const QPersistentModelIndex source(_model.index(row, 0));
	auto *type = filters->addAction(tr("This event type"), this, [this, source] {
		if (!source.isValid())
			return;
		const int typeIndex = _eventTypeIndex(source.row());
		if (typeIndex > 0)
			_applyRowFilters(source.row(), _cpuFilter.currentIndex(), typeIndex);
	});
	type->setObjectName(QStringLiteral("trace-event-filter-this-type"));
	const int typeIndex = _eventTypeIndex(row);
	const bool changeType = typeIndex > 0 && _eventTypeFilter.typeIndexes() != QSet<int>{typeIndex};
	type->setEnabled(changeType);
	auto *cpu = filters->addAction(tr("This CPU"), this, [this, source] {
		if (!source.isValid())
			return;
		const int cpuIndex = _cpuFilter.findData(_data->rows()[source.row()]->cpu);
		if (cpuIndex > 0)
			_applyRowFilters(source.row(), cpuIndex, -1);
	});
	cpu->setObjectName(QStringLiteral("trace-event-filter-this-cpu"));
	const int cpuIndex = _cpuFilter.findData(_data->rows()[row]->cpu);
	const bool changeCpu = _cpuFilter.isEnabled() && cpuIndex > 0 && cpuIndex != _cpuFilter.currentIndex();
	cpu->setEnabled(changeCpu);
	if (changeType && changeCpu) {
		auto *both = filters->addAction(tr("This CPU and event type"), this, [this, source] {
			if (!source.isValid())
				return;
			const int row = source.row();
			const int cpu = _cpuFilter.findData(_model.entry(row).cpu);
			const int type = _eventTypeIndex(row);
			if (cpu > 0 && type > 0)
				_applyRowFilters(row, cpu, type);
		});
		both->setObjectName(QStringLiteral("trace-event-filter-this-cpu-and-type"));
	}
	auto *stream = filters->addAction(tr("This stream"), this, [this, source] {
		if (!source.isValid())
			return;
		const int streamIndex = _streamFilter.findData(_data->rows()[source.row()]->stream_id);
		if (streamIndex > 0)
			_applyRowFilters(source.row(), _cpuFilter.currentIndex(), -1, streamIndex);
	});
	stream->setObjectName(QStringLiteral("trace-event-filter-this-stream"));
	const int streamIndex = _streamFilter.findData(_data->rows()[row]->stream_id);
	stream->setEnabled(!_streamFilter.isHidden() && streamIndex > 0 && streamIndex != _streamFilter.currentIndex());
	const auto *entry = _data->rows()[row];
	const auto pid = KsFilterProxyModel::originalPid(*entry);
	const auto taskKey = qMakePair(int(entry->stream_id), pid);
	auto *task = filters->addAction(pid >= 0 ? tr("This task (PID %1)").arg(pid) : tr("This task"), this, [this, source, taskKey] {
		if (!source.isValid() || (_capturedTime && _capturedTime->task))
			return;
		_applyRowFilters(source.row(), _cpuFilter.currentIndex(), -1, -1, taskKey);
	});
	task->setObjectName(QStringLiteral("trace-event-filter-this-task"));
	task->setEnabled(pid >= 0 && entry->stream_id >= 0 && _taskFilter != taskKey && !(_capturedTime && _capturedTime->task));
	filters->addSeparator();
	auto *atTime = filters->addAction(tr("Only this timestamp"), this, [this, source] {
		if (!source.isValid())
			return;
		const auto timestamp = _model.entry(source.row()).ts;
		_captureTimeFilter(CapturedTime{CapturedTime::Source::Custom, {timestamp, timestamp}}, source.row());
		_view.setFocus(Qt::OtherFocusReason);
	});
	atTime->setObjectName(QStringLiteral("trace-event-range-exact"));
	atTime->setToolTip(tr("Keep all events at this exact nanosecond that match the other filters."));
	atTime->setEnabled(!_capturedTime || _capturedTime->range != qMakePair(entry->ts, entry->ts));
	const QPersistentModelIndex selection(_model.index(selectedRow(), 0));
	auto *between = filters->addAction(tr("Between selected and this event"), this, [this, source, selection] {
		if (!source.isValid() || !selection.isValid() || source == selection)
			return;
		const auto clicked = _model.entry(source.row()).ts;
		const auto selected = _model.entry(selection.row()).ts;
		_captureTimeFilter(CapturedTime{CapturedTime::Source::Custom,
					       {std::min(clicked, selected), std::max(clicked, selected)}});
		_view.setFocus(Qt::OtherFocusReason);
	});
	between->setObjectName(QStringLiteral("trace-event-range-between"));
	between->setEnabled(selection.isValid() && selection != source);
	const auto addRangeEdge = [this, filters, source](const QString &label, const char *name, TimeAnchor::Edge edge) {
		auto *action = filters->addAction(label, this, [this, source, edge] {
			if (source.isValid())
				_editTimeFilter(TimeAnchor{edge, _model.entry(source.row()).ts});
		});
		action->setObjectName(QString::fromLatin1(name));
	};
	addRangeEdge(tr("Start range at this event…"), "trace-event-range-start", TimeAnchor::Edge::Start);
	addRangeEdge(tr("End range at this event…"), "trace-event-range-end", TimeAnchor::Edge::End);
}

void KsTraceViewer::_onCustomContextMenu(const QPoint &point)
{
	const auto index = _view.indexAt(point);
	if (index.isValid())
		_openEventContextMenu(index.row(), point);
}

void KsTraceViewer::_openSelectedEventContextMenu()
{
	const auto index = _view.currentIndex();
	if (!index.isValid() || !_selectionModel.isSelected(index))
		return;
	const int proxyRow = index.row();
	const auto bounds = _view.viewport()->rect();
	const auto rowInViewport = [&] {
		return bounds.intersected(QRect(bounds.left(), _view.rowViewportPosition(proxyRow),
					       bounds.width(), _view.rowHeight(proxyRow)));
	};
	auto visible = rowInViewport();
	if (visible.isEmpty()) {
		_view.scrollToEventRow(proxyRow, KsTableView::EventScroll::Center);
		visible = rowInViewport();
	}
	if (visible.isEmpty())
		return;
	const auto cell = visible.intersected(_view.visualRect(index));
	_openEventContextMenu(proxyRow, QPoint(cell.isEmpty() ? visible.left() : cell.center().x(), visible.center().y()));
}

void KsTraceViewer::_openEventContextMenu(int proxyRow, const QPoint &point)
{
	const int row = _proxyModel.mapRowFromSource(proxyRow);
	const QPersistentModelIndex source(_model.index(row, 0));
	if (!source.isValid())
		return;
	QMenu menu(this);
	menu.setObjectName(QStringLiteral("trace-event-context-menu"));
	connect(&_model, &QAbstractItemModel::modelAboutToBeReset, &menu, &QMenu::close);
	emit prepareEventContextMenu(&menu, row);
	if (!menu.isEmpty())
		menu.addSeparator();

	auto *show = menu.addAction(tr("Show in timeline"), this, [this, source] {
		if (source.isValid())
			emit showInTimeline(source.row());
	});
	show->setObjectName(QStringLiteral("trace-event-show-in-timeline"));
	auto *fields = menu.addAction(tr("Read event fields…"), this, [this, source] { _readEventFields(source.row()); });
	fields->setObjectName(QStringLiteral("trace-event-read-fields"));
	auto *copy = menu.addAction(tr("Copy event"), this, [this, source] { _copyEvent(source.row()); });
	copy->setObjectName(QStringLiteral("trace-event-copy"));
	menu.addSeparator();
	auto *filters = menu.addMenu(tr("Filter Events"));
	filters->setObjectName(QStringLiteral("trace-event-filter-menu"));
	_populateEventFilters(filters, row);
	auto *tools = new KsQuickContextMenu(_mState, _data, row, KsQuickContextMenu::Content::EventTableTools, &menu);
	tools->setTitle(tr("Trace filters and plot tools"));
	tools->setObjectName(QStringLiteral("trace-event-native-tools"));
	menu.addMenu(tools);
	connect(tools, &KsQuickContextMenu::addTaskPlot, this, &KsTraceViewer::addTaskPlot);
	connect(tools, &KsQuickMarkerMenu::deselect, this, &KsTraceViewer::deselect);
	menu.exec(_view.viewport()->mapToGlobal(point + QPoint(FONT_WIDTH, 0)));
}

void KsTraceViewer::_searchEdit(int index)
{
	_searchReset(); // The search has been modified.
	_updateSearchInputHint();
}

void KsTraceViewer::_searchEditText(const QString &text)
{
	constexpr int maxCandidates = 65536;
	if (_searchFSM.getState() == search_state_t::Done_s && _searchFSM.containsMode() &&
	    !_searchText.isEmpty() && _searchText.isValidUtf16()) {
		const auto [begin, end] = _searchMatches();
		if (end - begin <= std::min(maxCandidates, _proxyModel.rowCount() / 4))
			_searchCandidates = SearchCandidates{_searchText, _cachedSearchMatchRange ?
							     QVector<int>(begin, end) : std::move(_matchList)};
	}
	_resetSearchProgress();
}

void KsTraceViewer::_graphFollowsChanged(int state)
{
	_graphFollows = (bool) state;
	if (_graphFollows)
		_browseEvent(selectedRow(), _graphFollows);
}

void KsTraceViewer::_search()
{
	_next();
}

void KsTraceViewer::_next()
{
	_startSearch(false);
}

void KsTraceViewer::_prev()
{
	_startSearch(true);
}

void KsTraceViewer::_setSearchExpanded(bool expanded, bool returnFocus)
{
	const bool wasExpanded = !_searchQuery.isHidden();
	if (!expanded && _liveSearchPending)
		_resetSearchProgress();
	if (!expanded && _searchFSM.getState() == search_state_t::InProgress_s)
		_searchStop(false);
	auto *location = static_cast<QBoxLayout *>(expanded ? _searchFSM._columnComboBox.parentWidget()->layout() :
							      _eventPrimaryActions.layout());
	if (location->indexOf(&_searchToggle) < 0)
		location->insertWidget(0, &_searchToggle);
	_searchToggle.setText(expanded ? tr("Find") : tr("Find events"));
	_searchToggle.setChecked(expanded);
	_searchQuery.setVisible(expanded);
	_searchResults.setVisible(expanded);
	_searchToggle.show();
	_arrangeEventToolbar(width());
	if (returnFocus && !expanded && wasExpanded && isVisible())
		_view.setFocus(Qt::OtherFocusReason);
}

void KsTraceViewer::_focusSearch()
{
	_setSearchExpanded(true);
	_searchFSM._searchLineEdit.setFocus(Qt::ShortcutFocusReason);
}

void KsTraceViewer::_queueSearchRecount()
{
	_liveSearchPending = true;
	_searchFSM.setResultText(tr("Updating…"));
	if (isVisible())
		_liveSearchRefresh.start();
}

void KsTraceViewer::_startSearch(bool backward, SearchStart mode)
{
	if (mode == SearchStart::SelectMatch && _timelineWindowRefresh.isActive())
		_refreshTimelineWindow();
	_liveSearchRefresh.stop();
	_liveSearchPending = false;
	switch (_searchFSM.getState()) {
	case search_state_t::NotDone_s:
		_searchText = _searchFSM.searchText();
		_searchColumn = _searchFSM.column();
		if (_searchText.isEmpty() || _searchColumn < 0)
			return;
		if (_searchCandidates && (!_searchFSM.containsMode() || !_searchText.isValidUtf16() ||
					  !_searchText.contains(_searchCandidates->query, Qt::CaseInsensitive)))
			_searchCandidates.reset();
		if (_searchQuery.isHidden() && mode != SearchStart::Paused)
			_setSearchExpanded(true);
		_searchBackward = backward;
		if (_isExactTimestampSearch()) {
			_searchExactTimestamp(backward, mode == SearchStart::SelectMatch);
			return;
		}
		if (_isExactRowSearch()) {
			_searchExactRow(mode == SearchStart::SelectMatch);
			return;
		}
		_searchAutoSelect = mode == SearchStart::SelectMatch;
		_prepareSearchValueCache();
		_searchFSM.handleInput(sm_input_t::Start);
		if (mode == SearchStart::Paused) {
			_searchFSM.handleInput(sm_input_t::Stop);
			if (_useCachedLiveSearchPrefix(false)) {
				_publishSearchFeedback();
			} else {
				_updateSearchCount(false);
				_searchFSM.setResultText(tr("Paused"));
			}
		} else {
			_updateSearchCount();
			_searchTimer.start();
		}
		break;
	case search_state_t::InProgress_s:
	case search_state_t::Done_s:
	case search_state_t::Paused_s:
		if (const int match = _adjacentSearchMatch(selectedRow(), backward,
							 _searchFSM.getState() == search_state_t::Done_s); match >= 0)
			_selectSearchMatch(match);
		break;
	}
}

bool KsTraceViewer::_isExactTimestampSearch() const
{
	return _searchFSM.fullMatchMode() &&
	       _searchFSM.column() == KsViewModel::TRACE_VIEW_COL_TS - _model.singleStream();
}

bool KsTraceViewer::_isExactRowSearch() const
{
	return _searchFSM.fullMatchMode() &&
	       _searchFSM.column() == KsViewModel::TRACE_VIEW_COL_INDEX - _model.singleStream();
}

void KsTraceViewer::_updateSearchInputHint()
{
	if (_isExactTimestampSearch())
		_searchFSM._searchLineEdit.setPlaceholderText(tr("Timestamp in seconds (or ns, us, ms)"));
	else if (_isExactRowSearch())
		_searchFSM._searchLineEdit.setPlaceholderText(tr("Original event row number"));
	else
		_searchFSM._searchLineEdit.setPlaceholderText(tr("Search visible events"));
}

void KsTraceViewer::_searchExactTimestamp(bool backward, bool selectMatch)
{
	const auto timestamp = KsUtils::parseTraceTime(_searchText, true);
	if (!timestamp) {
		_searchFSM.setResultText(tr("Invalid timestamp"));
		return;
	}
	const auto [first, end] = _model.rowsBetween(*timestamp, *timestamp);
	_exactTimeMatches = qMakePair(_proxyModel.visibleRowLowerBound(first), _proxyModel.visibleRowLowerBound(end));
	_searchFSM.handleInput(sm_input_t::Finish);
	const int row = selectedRow();
	if (selectMatch && (row < first || row >= end))
		if (const int match = _adjacentSearchMatch(row, backward, true); match >= 0)
			_selectSearchMatch(match);
	_updateSearchCount();
}

void KsTraceViewer::_searchExactRow(bool selectMatch)
{
	bool numeric = false;
	const int row = _searchText.toInt(&numeric);
	if (numeric && row >= 0 && _searchText == QString::number(row) &&
	    _proxyModel.mapFromSource(_model.index(row, 0)).isValid())
		_matchList.append(row);
	_searchFSM.handleInput(sm_input_t::Finish);
	if (selectMatch && !_matchList.isEmpty() && selectedRow() != row)
		_selectSearchMatch(row);
	_updateSearchCount();
}

int KsTraceViewer::_adjacentSearchMatch(int row, bool backward, bool complete) const
{
	if (_exactTimeMatches) {
		const auto [first, end] = *_exactTimeMatches;
		if (first == end)
			return -1;
		const int selection = _proxyModel.mapFromSource(_model.index(row, 0)).row();
		const int adjacent = selection + (backward ? -1 : 1);
		const int target = adjacent >= first && adjacent < end ? adjacent : backward ? end - 1 : first;
		return _proxyModel.mapRowFromSource(target);
	}
	if (!complete && row >= 0 && row == _nearbySearchMatches.anchor) {
		const int nearby = backward ? _nearbySearchMatches.previous : _nearbySearchMatches.next;
		if (nearby >= 0)
			return nearby;
	}
	const auto [begin, end] = _searchMatches();
	if (begin == end)
		return -1;

	if (backward) {
		if (!complete && row > _searchScannedThrough)
			return -1;
		const auto match = std::lower_bound(begin, end, row);
		return match != begin ? *(match - 1) : complete ? *(end - 1) : -1;
	}
	const auto match = std::upper_bound(begin, end, row);
	return match != end ? *match : complete ? *begin : -1;
}

void KsTraceViewer::_selectSearchMatch(int row)
{
	const auto index = _proxyModel.mapFromSource(_model.index(row, 0));
	if (!index.isValid())
		return;

	_searchAutoSelect = false;
	_prepareNearbySearchMatches(row);
	_selectEventRow(index, KsTableView::EventScroll::RevealMatch);
	_browseEvent(row, _graphFollows);
}

void KsTraceViewer::_updateSearchCount(bool updateLabel)
{
	const bool complete = _searchFSM.getState() == search_state_t::Done_s;
	const int row = selectedRow();
	_searchFSM._prevButton.setEnabled(_adjacentSearchMatch(row, true, complete) >= 0);
	_searchFSM._nextButton.setEnabled(_adjacentSearchMatch(row, false, complete) >= 0);
	if (!updateLabel)
		return;
	if (_exactTimeMatches) {
		const auto [first, end] = *_exactTimeMatches;
		const int selection = _proxyModel.mapFromSource(_model.index(row, 0)).row();
		const int total = end - first;
		_searchFSM.setResultText(total == 0 ? tr("No matches") :
			selection >= first && selection < end ? tr("%1 / %2").arg(selection - first + 1).arg(total) :
			tr("%1 found").arg(total));
		return;
	}
	const auto [begin, end] = _searchMatches();
	if (begin == end && complete) {
		_searchFSM.setResultText(tr("No matches"));
		return;
	}
	const auto match = std::lower_bound(begin, end, row);
	if (match != end && *match == row) {
		const auto label = complete ? tr("%1 / %2") : tr("%1 / %2…");
		_searchFSM.setResultText(label.arg(match - begin + 1).arg(end - begin));
	} else {
		const auto label = complete ? tr("%1 found") : tr("%1 found…");
		_searchFSM.setResultText(label.arg(end - begin));
	}
}

void KsTraceViewer::_publishSearchFeedback()
{
	const int total = _searchCandidates ? _searchCandidates->rows.size() : _proxyModel.rowCount();
	_searchFeedbackTime.start();
	if (total > 0)
		_searchFSM.setProgress(qint64(_searchCursor) * KS_PROGRESS_BAR_MAX / total);
	_updateSearchCount();
}

void KsTraceViewer::_searchStop(bool publishFeedback)
{
	_searchTimer.stop();
	_searchFSM.handleInput(sm_input_t::Stop);
	if (publishFeedback)
		_publishSearchFeedback();
}

void KsTraceViewer::_searchContinue()
{
	if (_timelineWindowRefresh.isActive())
		_refreshTimelineWindow();
	if (_searchFSM.getState() != search_state_t::Paused_s)
		return;
	_searchFSM.handleInput(sm_input_t::Start);
	const int total = _searchCandidates ? _searchCandidates->rows.size() : _proxyModel.rowCount();
	if (_searchCursor == total) {
		_searchFSM.handleInput(sm_input_t::Finish);
		_updateSearchCount();
		return;
	}
	if (_cachedSearchMatchRange) {
		const auto [begin, end] = _searchMatches();
		if (begin != end)
			_matchList = QVector<int>(begin, end);
		_cachedSearchMatchRange.reset();
	}
	_searchFeedbackTime.invalidate();
	_searchTimer.start();
}

void KsTraceViewer::_eventActivated(const QModelIndex &index)
{
	_browseEvent(_proxyModel.mapRowFromSource(index.row()), _graphFollows);
}

void KsTraceViewer::_browseEvent(int row, bool followTimeline)
{
	if (row < 0)
		return;
	_deferredTimelineReading.reset();
	_markFilterHistoryFollowed();
	if (followTimeline) {
		const QScopedValueRollback<bool> following(_followingEventBrowse, true);
		emit select(row);
	}
	emit eventBrowsed(row, followTimeline);
}

void KsTraceViewer::_selectEventRow(const QModelIndex &index, KsTableView::EventScroll scroll)
{
	_dismissFilteredEvent();
	if (scroll != KsTableView::EventScroll::Keep) {
		const int top = _view.rowViewportPosition(index.row());
		if (top < 0 || top + _view.rowHeight(index.row()) > _view.viewport()->height())
			_view.scrollToEventRow(index.row(), scroll);
	}

	const bool autoScroll = _view.hasAutoScroll();
	_view.setAutoScroll(false);
	_view.selectRow(index.row());
	_view.setAutoScroll(autoScroll);
}

/** Make a given row of the table visible. */
void KsTraceViewer::showRow(size_t r, bool mark)
{
	if (!_data || _data->size() <= 0 || r >= static_cast<size_t>(_data->size()))
		return;
	if (mark)
		_deferredTimelineReading.reset();
	if (!isVisible() || _timelineWindowRefresh.isActive())
		_refreshTimelineWindow();

	/*
	 * Use the index in the source model to retrieve the value of the row number
	 * in the proxy model.
	 */
	QModelIndex index = _proxyModel.mapFromSource(_model.index(r, 0));

	if (mark) { // The row will be selected (colored).
		if (!index.isValid()) {
			_previewFilteredEvent(r);
			return;
		}
		_selectEventRow(index, KsTableView::EventScroll::Center);
	} else {
		/*
		 * Just make sure that the row is visible. It will show up at
		 * the top of the visible part of the table.
		 */
		if (index.isValid()) {
			_deferredTimelineReading.reset();
			_view.scrollToEventRow(index.row(), KsTableView::EventScroll::Top);
		}
	}
}

/** Deselects the selected items (row) if any. */
void KsTraceViewer::setTimelineHoveredEvent(ssize_t row)
{
	const auto index = row >= 0 && row < _model.rowCount({}) ? _proxyModel.mapFromSource(_model.index(row, 0)) : QModelIndex{};
	_view.setLinkedHoverRow(index.row());
}

void KsTraceViewer::clearSelection()
{
	_markFilterHistoryFollowed();
	_dismissFilteredEvent();
	_view.clearSelection();
	emit eventSelectionCleared();
}

void KsTraceViewer::revealRow(size_t row)
{
	_markFilterHistoryFollowed();
	showRow(row, true);
}

void KsTraceViewer::_markFilterHistoryFollowed()
{
	if (_beforeRevealFilters)
		_beforeRevealFilters->followedSelection = true;
	if (_beforeRowFilters)
		_beforeRowFilters->followedSelection = true;
	if (_beforeLinkedFilters)
		_beforeLinkedFilters->followedSelection = true;
}

void KsTraceViewer::_previewFilteredEvent(size_t row)
{
	_searchAutoSelect = false;
	_view.clearSelection();
	_filteredRow = row;
	if (isVisible())
		_renderFilteredEvent();
}

void KsTraceViewer::_renderFilteredEvent()
{
	const auto row = _filteredRow;
	if (row < 0)
		return;

	if (_filteredPreviewRow != row) {
		_filteredEventInspect.menu()->hide();
		_filteredEventMore.menu()->hide();
		_filteredPreviewRow = row;
		_filteredEventFields.setText(_eventFields(row).join(QStringLiteral("  ·  ")));
		_filteredEventFields.setCursorPosition(0);
	}
	const auto &entry = *_data->rows()[row];
	const bool native = !(entry.visible & KS_TEXT_VIEW_FILTER_MASK);
	const bool cpu = !_proxyModel.acceptsCpu(entry);
	const bool type = !_proxyModel.acceptsEventType(entry);
	const bool stream = !_proxyModel.acceptsStream(entry);
	const bool time = !_proxyModel.acceptsTime(entry);
	const bool task = !_proxyModel.acceptsTask(entry);
	QStringList reasons;
	if (cpu)
		reasons << tr("CPU filter");
	if (type)
		reasons << tr("event type filter");
	if (stream)
		reasons << tr("stream filter");
	if (time)
		reasons << tr("time range filter");
	if (task)
		reasons << tr("task filter");
	if (native)
		reasons << tr("native event filters");
	_filteredEventTitle.setText(reasons.isEmpty() ? tr("Event #%1 is hidden").arg(row)
		: tr("Event #%1 is hidden by %2").arg(row).arg(reasons.join(tr(", "))));
	_filteredEventReveal.setVisible(!native && (cpu || type || time || stream || task));
	const bool opening = _filteredEvent.isHidden();
	_arrangeFilteredEvent(width());
	_filteredEvent.show();
	if (opening)
		emit eventToolbarHeightChanged();
}

void KsTraceViewer::_arrangeFilteredEvent(int viewerWidth)
{
	const auto margins = _layout.contentsMargins();
	const int available = viewerWidth - margins.left() - margins.right();
	const int gap = _filteredEventControls.spacing();
	int primaryWidth = _filteredEventRead.sizeHint().width();
	if (!_filteredEventReveal.isHidden())
		primaryWidth += gap + _filteredEventReveal.sizeHint().width();
	const int titleWidth = _filteredEventTitle.fontMetrics().horizontalAdvance(_filteredEventTitle.text());
	const int headingGap = _filteredEventHeading.spacing();
	const bool inspectable = isSignalConnected(QMetaMethod::fromSignal(&KsTraceViewer::prepareEventFieldsInspectionMenu));
	const int inspectWidth = inspectable ? gap + _filteredEventInspect.sizeHint().width() : 0;
	const bool canInclude = _filteredTypeToInclude() > 0;
	const int includeWidth = canInclude ? gap + _filteredEventInclude.sizeHint().width() : 0;
	const int locateWidth = gap + _filteredEventLocate.sizeHint().width();
	const int allActions = primaryWidth + includeWidth + inspectWidth + locateWidth + 2 * gap +
		_filteredEventCopy.sizeHint().width() + _filteredEventDismiss.sizeHint().width();
	const bool compact = available < allActions;
	const int withMore = primaryWidth + gap + _filteredEventMore.sizeHint().width();
	const bool inlineInclude = canInclude && (!compact || withMore + includeWidth <= available);
	const int withInclude = withMore + (inlineInclude ? includeWidth : 0);
	const bool inlineLocate = !compact || withInclude + locateWidth <= available;
	const int compactActions = withInclude + (inlineLocate ? locateWidth : 0);
	const bool inlineInspection = inspectable && (!compact || compactActions + inspectWidth <= available);
	const bool transferToMenu = compact && ((!inlineLocate && _filteredEventLocate.hasFocus()) || _filteredEventCopy.hasFocus() ||
					       _filteredEventDismiss.hasFocus() ||
					       (canInclude && !inlineInclude && _filteredEventInclude.hasFocus()) ||
					       (!inlineInspection && _filteredEventInspect.hasFocus()));
	const bool transferFromMenu = !compact && _filteredEventMore.hasFocus();
	_filteredEventMore.setVisible(compact);
	_filteredEventLocate.setVisible(inlineLocate);
	_locateFilteredEventAction->setVisible(!inlineLocate);
	_filteredEventInclude.setVisible(inlineInclude);
	_includeFilteredTypeAction->setVisible(canInclude && !inlineInclude);
	_filteredEventInspect.setVisible(inlineInspection);
	_filteredEventInspect.menu()->menuAction()->setVisible(inspectable && !inlineInspection);
	_filteredEventCopy.setVisible(!compact);
	_filteredEventDismiss.setVisible(!compact);
	if (transferToMenu)
		_filteredEventMore.setFocus(Qt::OtherFocusReason);
	if (transferFromMenu)
		_filteredEventCopy.setFocus(Qt::OtherFocusReason);

	const int actions = compact ? compactActions + (inlineInspection ? inspectWidth : 0) : allActions;
	const bool stackTitle = available < titleWidth + headingGap + actions;
	_filteredEventHeading.setDirection(stackTitle ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
	const int titleAvailable = std::max(1, stackTitle ? available : available - headingGap - actions);
	const int titleHeight = _filteredEventTitle.heightForWidth(titleAvailable);
	_filteredEventTitle.setFixedHeight(titleHeight);
	_filteredEventControls.setDirection(available < actions ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
	const int actionHeight = _filteredEventControls.minimumSize().height();
	_filteredEventActions.setMinimumHeight(actionHeight);
	const int headingHeight = stackTitle ? titleHeight + headingGap + actionHeight :
		std::max(titleHeight, actionHeight);
	const int previewHeight = headingHeight + _filteredEvent.layout()->spacing() + _filteredEventFields.sizeHint().height();
	if (previewHeight != _filteredEvent.minimumHeight()) {
		_filteredEvent.setFixedHeight(previewHeight);
		if (!_filteredEvent.isHidden())
			emit eventToolbarHeightChanged();
	}
}

int KsTraceViewer::_filteredTypeToInclude() const
{
	if (_filteredRow < 0 || !_data || _filteredRow >= _data->size() || _eventTypeFilter.typeIndexes().isEmpty())
		return -1;
	const auto &entry = *_data->rows()[_filteredRow];
	if (!(entry.visible & KS_TEXT_VIEW_FILTER_MASK) || _proxyModel.acceptsEventType(entry) ||
	    !_proxyModel.acceptsCpu(entry) || !_proxyModel.acceptsTime(entry) ||
	    !_proxyModel.acceptsStream(entry) || !_proxyModel.acceptsTask(entry))
		return -1;
	return _eventTypeIndex(_filteredRow);
}

void KsTraceViewer::_includeFilteredType()
{
	const int type = _filteredTypeToInclude();
	if (type <= 0)
		return;
	const auto row = _filteredRow;
	auto types = _eventTypeFilter.typeIndexes();
	types.insert(type);
	if (!_beforeRevealFilters)
		_beforeRevealFilters = _localFilterState(false);
	if (_setLocalFilterIndexes(_cpuFilter.currentIndex(), types, _streamFilter.currentIndex()))
		_refreshVisibility(false, row);
	_view.setFocus(Qt::OtherFocusReason);
}

void KsTraceViewer::_revealWithLocalFiltersCleared()
{
	if (!_data || _filteredRow < 0 || _filteredRow >= _data->size())
		return;
	const auto &entry = *_data->rows()[_filteredRow];
	if (!(entry.visible & KS_TEXT_VIEW_FILTER_MASK))
		return;
	if (!_beforeRevealFilters)
		_beforeRevealFilters = _localFilterState(false);
	const auto update = !_proxyModel.acceptsTime(entry) ? TimeUpdate::RevealOutsideScope :
			    !_proxyModel.acceptsTask(entry) ? TimeUpdate::IncludeAllTasks : TimeUpdate::Keep;
	_applyLocalFilterIndexes(_proxyModel.acceptsCpu(entry) ? _cpuFilter.currentIndex() : 0,
				 _proxyModel.acceptsEventType(entry) ? -1 : 0,
				 _filteredRow, update,
				 _proxyModel.acceptsStream(entry) ? _streamFilter.currentIndex() : 0);
}

QStringList KsTraceViewer::_eventFields(ssize_t row, QString *payload) const
{
	if (!_data || row < 0 || row >= _data->size())
		return {};

	const auto *entry = _data->rows()[row];
	QStringList fields{tr("Timestamp: %1 ns").arg(entry->ts),
			   tr("Stream: %1").arg(entry->stream_id)};
	const auto headers = _model.header();
	const int hiddenColumns = KsViewModel::TRACE_VIEW_COL_INFO + 1 - headers.size();
	for (int column = KsViewModel::TRACE_VIEW_COL_CPU - hiddenColumns; column < headers.size(); ++column) {
		if (column + hiddenColumns == KsViewModel::TRACE_VIEW_COL_TS)
			continue;
		const auto value = _model.getValueStr(column, row);
		if (payload && column + hiddenColumns == KsViewModel::TRACE_VIEW_COL_INFO)
			*payload = value;
		else if (!value.isEmpty())
			fields << QStringLiteral("%1: %2").arg(headers[column], value);
	}
	return fields;
}

void KsTraceViewer::_copyEvent(ssize_t row) const
{
	auto fields = _eventFields(row);
	if (!fields.isEmpty()) {
		fields.prepend(tr("Event #%1").arg(row));
		QApplication::clipboard()->setText(fields.join(QLatin1Char('\n')));
	}
}

std::optional<KsTraceViewer::EventFieldsReading> KsTraceViewer::eventFieldsReading(QDialog *dialog) const
{
	if (!dialog || dialog->parentWidget() != this)
		return std::nullopt;
	const auto *body = dialog->findChild<QPlainTextEdit *>(QStringLiteral("trace-event-fields-info"));
	const auto *bar = static_cast<const EventInfoFindBar *>(dialog->findChild<QWidget *>(QStringLiteral("trace-event-info-find")));
	if (!body || !bar)
		return std::nullopt;
	const auto cursor = body->textCursor();
	return EventFieldsReading{dialog->size(), cursor.anchor(), cursor.position(), body->verticalScrollBar()->value(),
				  dialog->property(eventFieldsRevision).toULongLong(), bar->query(), !bar->isHidden()};
}

void KsTraceViewer::showEventFieldsInspectionStatus(QDialog *dialog, const QString &message)
{
	if (!dialog || dialog->parentWidget() != this)
		return;
	auto *label = dialog->findChild<QLabel *>(QStringLiteral("trace-event-fields-inspect-status"));
	if (label) {
		label->setText(message);
		label->setVisible(!message.isEmpty());
	}
}

void KsTraceViewer::restoreEventFields(ssize_t row, const EventFieldsReading &reading)
{
	_readEventFields(row, reading);
}

static QStringList printedSchedulingFields(const kshark_entry *entry)
{
	kshark_context *context = nullptr;
	if (!kshark_instance(&context))
		return {};
	auto *stream = kshark_get_data_stream(context, entry->stream_id);
	kshark_text_sched_fields fields;
	if (!kshark_text_read_sched_fields(stream, entry, &fields))
		return {};
	const auto task = [](int pid, kshark_text_span comm) {
		return comm.size ? KsTraceViewer::tr("%1 (PID %2)").arg(QString::fromLocal8Bit(comm.data, int(comm.size))).arg(pid)
				 : KsTraceViewer::tr("PID %1").arg(pid);
	};
	const auto &route = fields.route;
	QStringList values;
	const auto addPriority = [&values](const QString &label, kshark_text_span priority) {
		if (priority.size)
			values << label.arg(QString::fromLatin1(priority.data, int(priority.size)));
	};
	if (route.prev_pid >= 0) {
		values << KsTraceViewer::tr("Switch out: %1").arg(task(route.prev_pid, fields.prev_comm))
		       << KsTraceViewer::tr("Switch in: %1").arg(task(route.next_pid, fields.next_comm));
		if (route.prev_state[0])
			values << KsTraceViewer::tr("State: %1").arg(QString::fromLatin1(route.prev_state));
		addPriority(KsTraceViewer::tr("Outgoing priority: %1"), fields.prev_prio);
		addPriority(KsTraceViewer::tr("Incoming priority: %1"), fields.next_prio);
	} else {
		values << KsTraceViewer::tr("Target: %1").arg(task(route.target_pid, fields.target_comm));
		if (fields.target_cpu >= 0)
			values << KsTraceViewer::tr("Target CPU: %1").arg(fields.target_cpu);
		addPriority(KsTraceViewer::tr("Target priority: %1"), fields.target_prio);
		if (route.io_wait == 0 || route.io_wait == 1)
			values << KsTraceViewer::tr("I/O wait: %1").arg(route.io_wait ? KsTraceViewer::tr("Yes") : KsTraceViewer::tr("No"));
		if (route.caller_size)
			values << KsTraceViewer::tr("Caller: %1").arg(QString::fromLocal8Bit(route.caller, int(route.caller_size)));
	}
	return values;
}

void KsTraceViewer::_readEventFields(ssize_t row, std::optional<EventFieldsReading> saved)
{
	if (!_data || row < 0 || row >= _data->size())
		return;

	auto *dialog = new QDialog(this);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->setObjectName(QStringLiteral("trace-event-fields-dialog"));
	dialog->setWindowTitle(tr("Recorded event fields"));
	connect(&_proxyModel, &QAbstractItemModel::modelAboutToBeReset, dialog, [this, dialog] {
		if (!_refreshingTimelineRows && !_reorderingRows)
			dialog->reject();
	});
	const QPointer<QWidget> focusBefore(window()->focusWidget());
	connect(dialog, &QDialog::finished, this, [this, focusBefore] {
		QTimer::singleShot(0, this, [this, focusBefore] {
			if (!isVisible() || QApplication::activeModalWidget())
				return;
			auto *focus = focusBefore && isAncestorOf(focusBefore) && focusBefore->isVisible() ? focusBefore.data() : &_view;
			window()->activateWindow();
			focus->setFocus(Qt::OtherFocusReason);
		});
	});
	auto *layout = new QVBoxLayout(dialog);
	auto *heading = new QLabel(dialog);
	QFont headingFont = heading->font();
	headingFont.setBold(true);
	heading->setFont(headingFont);
	heading->setObjectName(QStringLiteral("trace-event-fields-title"));
	auto *previous = new QPushButton(tr("Previous event"), dialog);
	previous->setObjectName(QStringLiteral("trace-event-fields-previous"));
	previous->setToolTip(tr("Read the previous event in the current Events filters (Alt+Up)."));
	previous->setAutoDefault(false);
	auto *next = new QPushButton(tr("Next event"), dialog);
	next->setObjectName(QStringLiteral("trace-event-fields-next"));
	next->setToolTip(tr("Read the next event in the current Events filters (Alt+Down)."));
	next->setAutoDefault(false);
	auto *navigation = new QHBoxLayout;
	navigation->addWidget(heading, 1);
	navigation->addWidget(previous);
	navigation->addWidget(next);
	layout->addLayout(navigation);
	auto *summary = new QLabel(dialog);
	summary->setObjectName(QStringLiteral("trace-event-fields-metadata"));
	summary->setTextFormat(Qt::PlainText);
	summary->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
	summary->setWordWrap(true);
	layout->addWidget(summary);
	auto *printedFields = new QLabel(dialog);
	printedFields->setObjectName(QStringLiteral("trace-event-fields-parsed-text"));
	printedFields->setTextFormat(Qt::PlainText);
	printedFields->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
	printedFields->setWordWrap(true);
	printedFields->setAccessibleName(tr("Scheduling fields parsed from text"));
	layout->addWidget(printedFields);
	auto *body = new QPlainTextEdit(dialog);
	body->setObjectName(QStringLiteral("trace-event-fields-info"));
	body->setReadOnly(true);
	body->setFont(_view.font());
	body->setLineWrapMode(QPlainTextEdit::WidgetWidth);
	body->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
	body->setPlaceholderText(tr("No Info recorded for this event."));
	auto *readingActions = new QWidget(dialog);
	auto *info = new QLabel(tr("&Info"), readingActions);
	info->setBuddy(body);
	auto *locate = new QPushButton(tr("Show in timeline"), readingActions);
	locate->setObjectName(QStringLiteral("trace-event-fields-locate"));
	locate->setToolTip(tr("Close this window and locate the displayed event without changing A/B or filters."));
	locate->setAutoDefault(false);
	auto *infoActions = new QHBoxLayout(readingActions);
	infoActions->setContentsMargins(0, 0, 0, 0);
	infoActions->addWidget(info, 1);
	auto *findBar = new EventInfoFindBar(body, dialog);
	auto *findInfo = new QToolButton(readingActions);
	findInfo->setObjectName(QStringLiteral("trace-event-fields-find"));
	findInfo->setText(tr("Find in Info"));
	findInfo->setToolTip(tr("Find text within this event's Info (Ctrl+F)."));
	connect(findInfo, &QToolButton::clicked, findBar, &EventInfoFindBar::reveal);
	infoActions->addWidget(findInfo);
	infoActions->addWidget(locate);
	auto *eventActions = new QWidget(dialog);
	auto *eventButtons = new QHBoxLayout(eventActions);
	eventButtons->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(new EventFieldsActionRow(readingActions, eventActions, dialog));
	auto *inspectionStatus = new QLabel(dialog);
	inspectionStatus->setObjectName(QStringLiteral("trace-event-fields-inspect-status"));
	inspectionStatus->setTextFormat(Qt::PlainText);
	inspectionStatus->setWordWrap(true);
	inspectionStatus->hide();
	layout->addWidget(inspectionStatus);
	layout->addWidget(findBar);
	layout->addWidget(body, 1);
	auto *closeButtons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
	auto *close = closeButtons->button(QDialogButtonBox::Close);
	close->setObjectName(QStringLiteral("trace-event-fields-close"));
	close->setAutoDefault(false);
	auto *copyButtons = new QDialogButtonBox(dialog);
	auto *copyTime = copyButtons->addButton(tr("Copy timestamp"), QDialogButtonBox::ActionRole);
	copyTime->setObjectName(QStringLiteral("trace-event-fields-copy-time"));
	copyTime->setToolTip(tr("Copy the exact timestamp in seconds for Events search or Go to time."));
	copyTime->setAutoDefault(false);
	auto *copyEvent = copyButtons->addButton(tr("Copy event"), QDialogButtonBox::ActionRole);
	copyEvent->setObjectName(QStringLiteral("trace-event-fields-copy-event"));
	copyEvent->setAutoDefault(false);
	struct ReadingEvent {
		const kshark_entry *entry = nullptr;
		int row = -1;
		int previousRow = -1;
		int nextRow = -1;
		QString timestamp;
		QStringList fields;
	};
	const auto reading = std::make_shared<ReadingEvent>();
	auto *scope = new QToolButton(eventActions);
	scope->setObjectName(QStringLiteral("trace-event-fields-filter"));
	scope->setText(tr("Filter Events"));
	scope->setToolTip(tr("Use the displayed event to filter Events without moving the timeline or A/B."));
	scope->setPopupMode(QToolButton::InstantPopup);
	auto *filterMenu = new QMenu(scope);
	scope->setMenu(filterMenu);
	connect(filterMenu, &QMenu::aboutToShow, dialog, [this, filterMenu, reading] {
		filterMenu->clear();
		if (reading->row >= 0)
			_populateEventFilters(filterMenu, reading->row);
	});
	eventButtons->addWidget(scope);
	if (isSignalConnected(QMetaMethod::fromSignal(&KsTraceViewer::prepareEventFieldsInspectionMenu))) {
		auto *inspect = new QToolButton(eventActions);
		inspect->setObjectName(QStringLiteral("trace-event-fields-inspect"));
		inspect->setText(tr("Inspect"));
		inspect->setToolTip(tr("Inspect a call or wait related to the displayed event."));
		inspect->setPopupMode(QToolButton::InstantPopup);
		auto *menu = new QMenu(inspect);
		menu->addAction(tr("No related call or wait"))->setEnabled(false);
		inspect->setMenu(menu);
		connect(menu, &QMenu::aboutToShow, dialog, [this, dialog, menu, reading] {
			menu->clear();
			if (reading->row >= 0)
				emit prepareEventFieldsInspectionMenu(menu, reading->row, dialog);
			if (menu->isEmpty())
				menu->addAction(tr("No related call or wait"))->setEnabled(false);
		});
		eventButtons->addWidget(inspect);
	}
	const auto updateNeighbors = [this, reading, previous, next] {
		const int lower = _proxyModel.visibleRowLowerBound(reading->row);
		const bool visible = _proxyModel.mapRowFromSource(lower) == reading->row;
		reading->previousRow = _proxyModel.mapRowFromSource(lower - 1);
		reading->nextRow = _proxyModel.mapRowFromSource(lower + visible);
		previous->setEnabled(reading->previousRow >= 0);
		next->setEnabled(reading->nextRow >= 0);
	};
	connect(&_proxyModel, &QAbstractItemModel::modelReset, dialog, [this, updateNeighbors] {
		if (_refreshingTimelineRows)
			updateNeighbors();
	});
	connect(this, &KsTraceViewer::liveEventRowsChanged, dialog, updateNeighbors);
	const auto showEvent = [this, dialog, reading, heading, summary, printedFields, body, findBar, updateNeighbors](int originalRow) {
		if (originalRow < 0)
			return;
		const auto *entry = _data->rows()[originalRow];
		const bool sameEvent = entry == reading->entry;
		reading->row = originalRow;
		reading->entry = entry;
		dialog->setProperty(eventFieldsRevision, dialog->property(eventFieldsRevision).toULongLong() + 1);
		showEventFieldsInspectionStatus(dialog, {});
		QString payload;
		const auto metadata = _eventFields(originalRow, &payload);
		const auto title = tr("Event #%1").arg(originalRow);
		reading->timestamp = KsUtils::timelineTimestamp(entry->ts);
		reading->fields = QStringList{title} + metadata;
		if (!payload.isEmpty())
			reading->fields << QStringLiteral("Info: %1").arg(payload);
		heading->setText(title);
		summary->setText(metadata.join(QStringLiteral("  ·  ")));
		if (!sameEvent) {
			const auto fields = printedSchedulingFields(entry);
			printedFields->setText(fields.join(QStringLiteral("  ·  ")));
			printedFields->setVisible(!fields.isEmpty());
			body->setPlainText(payload);
			findBar->documentChanged();
		}
		updateNeighbors();
	};
	connect(this, &KsTraceViewer::eventRowsReordered, dialog, [this, dialog, reading, showEvent] {
		if (!dialog->isVisible())
			return;
		const auto row = _data->rowOf(reading->entry);
		if (row < 0)
			dialog->reject();
		else
			showEvent(row);
	});
	const auto stepEvent = [this, reading, showEvent](bool forward) {
		if (_timelineWindowRefresh.isActive())
			_refreshTimelineWindow();
		showEvent(forward ? reading->nextRow : reading->previousRow);
	};
	const auto stepPrevious = [stepEvent] { stepEvent(false); };
	const auto stepNext = [stepEvent] { stepEvent(true); };
	connect(previous, &QPushButton::clicked, dialog, stepPrevious);
	connect(next, &QPushButton::clicked, dialog, stepNext);
	new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Up), dialog, dialog, stepPrevious);
	new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Down), dialog, dialog, stepNext);
	connect(locate, &QPushButton::clicked, dialog, [this, dialog, reading] {
		const QPersistentModelIndex source(_model.index(reading->row, 0));
		dialog->accept();
		if (source.isValid())
			emit showInTimeline(source.row());
	});
	connect(copyTime, &QPushButton::clicked, dialog, [reading] { QApplication::clipboard()->setText(reading->timestamp); });
	connect(copyEvent, &QPushButton::clicked, dialog, [reading] {
		QApplication::clipboard()->setText(reading->fields.join(QLatin1Char('\n')));
	});
	connect(closeButtons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
	layout->addWidget(new EventFieldsActionRow(copyButtons, closeButtons, dialog));
	showEvent(row);
	if (saved)
		findBar->restore(saved->infoQuery, saved->infoFindOpen);
	const auto available = screen()->availableGeometry().size() - QSize(24, 48);
	dialog->resize((saved ? saved->size : QSize(qMin(width(), 640), 310)).boundedTo(available));
	if (saved) {
		auto cursor = body->textCursor();
		const int limit = body->document()->characterCount() - 1;
		cursor.setPosition(qBound(0, saved->anchor, limit));
		cursor.setPosition(qBound(0, saved->position, limit), QTextCursor::KeepAnchor);
		body->setTextCursor(cursor);
	}
	body->setFocus(Qt::OtherFocusReason);
	dialog->open();
	if (saved)
		body->verticalScrollBar()->setValue(saved->vertical);
}

void KsTraceViewer::_dismissFilteredEvent()
{
	if (_filteredRow < 0)
		return;
	_filteredRow = -1;
	_filteredPreviewRow = -1;
	_filteredEventInspect.menu()->hide();
	_filteredEventMore.menu()->hide();
	const bool wasOpen = !_filteredEvent.isHidden();
	_filteredEvent.hide();
	_filteredEventTitle.clear();
	_filteredEventFields.clear();
	if (wasOpen)
		emit eventToolbarHeightChanged();
}

/** Switch the Dual marker. */
void KsTraceViewer::markSwitch()
{
	ssize_t row;

	/* The state of the Dual marker has changed. Get the new active marker. */
	DualMarkerState state = _mState->getState();

	/* First deal with the passive marker. */
	if (_mState->getMarker(!state)._isSet) {
		/*
		 * The passive marker is set. Use the model to color the row of
		 * the passive marker.
		 */
		_model.selectRow(!state, _mState->getMarker(!state)._pos);
	}
	else {
		/*
		 * The passive marker is not set.
		 * Make sure that the model colors nothing.
		 */
		_model.selectRow(!state, KS_NO_ROW_SELECTED);
	}

	/*
	 * Now deal with the active marker. This has to be done after dealing
	 *  with the model, because changing the model clears the selection.
	 */
	if (_mState->getMarker(state)._isSet) {
		/*
		 * The active marker is set. Use QTableView to select its row.
		 * The index in the source model is used to retrieve the value
		 * of the row number in the proxy model.
		 */
		row =_mState->getMarker(state)._pos;

		QModelIndex index =
			_proxyModel.mapFromSource(_model.index(row, 0));

		if (index.isValid()) {
			/*
			 * The row of the active marker will be colored according to
			 * the assigned property of the current state of the Dual
			 * marker. Auto-scrolling is temporarily disabled because we
			 * do not want to scroll to the position of the marker yet.
			 */
			_dismissFilteredEvent();
			_view.setAutoScroll(false);
			_view.selectRow(index.row());
			_view.setAutoScroll(true);
		} else {
			revealRow(row);
		}
	} else {
		_dismissFilteredEvent();
		_view.clearSelection();
	}

}

void KsTraceViewer::changeEvent(QEvent *event)
{
	KsDataWidget::changeEvent(event);
	if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
		QTimer::singleShot(0, this, [this] {
			_arrangeEventToolbar(width());
		});
	}
}

bool KsTraceViewer::eventFilter(QObject *object, QEvent *event)
{
	if (object == &_filteredEventActions && event->type() == QEvent::LayoutRequest && !_filteredEvent.isHidden())
		_arrangeFilteredEvent(width());
	return KsDataWidget::eventFilter(object, event);
}

void KsTraceViewer::showEvent(QShowEvent *event)
{
	KsDataWidget::showEvent(event);
	_refreshTimelineWindow();
	if (_liveSearchPending)
		_liveSearchRefresh.start();
	_renderFilteredEvent();
}

void KsTraceViewer::hideEvent(QHideEvent *event)
{
	_timelineWindowRefresh.stop();
	if (_searchFSM.getState() == search_state_t::InProgress_s)
		_searchStop(false);
	if (_eventMatchSeek || !_eventMatchMessage.isEmpty()) {
		_clearEventMatchSeek();
		_updateFilterFeedback();
	}
	KsDataWidget::hideEvent(event);
}

/**
 * Reimplemented event handler used to update the geometry of the widget on
 * resize events.
 */
void KsTraceViewer::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	if (event->size().width() != event->oldSize().width()) {
		_arrangeEventToolbar(event->size().width());
		if (!_filteredEvent.isHidden())
			_arrangeFilteredEvent(event->size().width());
		_fitInfoColumn();
	}
}

void KsTraceViewer::addEventToolbarWidget(QWidget *widget)
{
	_eventContextActions.layout()->addWidget(widget);
	_arrangeEventToolbar(width());
}

void KsTraceViewer::ScopeSummaryLabel::setSummary(const QString &preferred, const QString &compact)
{
	if (_preferred == preferred && _compact == compact) {
		_updateText();
		return;
	}
	_preferred = preferred;
	_compact = compact;
	_updateText();
	updateGeometry();
}

int KsTraceViewer::ScopeSummaryLabel::_textWidth(const QString &text) const
{
	return fontMetrics().size(Qt::TextSingleLine, text).width();
}

QSize KsTraceViewer::ScopeSummaryLabel::sizeHint() const
{
	const auto padding = frameWidth() + margin();
	return {_textWidth(_preferred) + 2 * padding, QLabel::sizeHint().height()};
}

QSize KsTraceViewer::ScopeSummaryLabel::minimumSizeHint() const
{
	const auto padding = frameWidth() + margin();
	return {_textWidth(_compact) + 2 * padding, QLabel::minimumSizeHint().height()};
}

void KsTraceViewer::ScopeSummaryLabel::resizeEvent(QResizeEvent *event)
{
	QLabel::resizeEvent(event);
	_updateText();
}

void KsTraceViewer::ScopeSummaryLabel::_updateText()
{
	const int available = std::max(0, contentsRect().width() - 2 * margin());
	const auto display = _textWidth(_preferred) <= available ? _preferred :
			     _textWidth(_compact) <= available ? _compact :
			     fontMetrics().elidedText(_compact, Qt::ElideRight, available);
	if (display != text())
		setText(display);
}

void KsTraceViewer::_arrangeEventToolbar(int viewerWidth)
{
	const auto margins = _layout.contentsMargins();
	const int width = viewerWidth - margins.left() - margins.right();
	bool arrangementChanged = false;
	const auto orient = [&](QBoxLayout *layout, bool vertical) {
		const auto direction = vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
		if (layout->direction() != direction) {
			layout->setDirection(direction);
			arrangementChanged = true;
		}
	};
	auto *actionButtons = static_cast<QBoxLayout *>(_eventActions.layout());
	int actionRowWidth = 0, actionMinWidth = 0;
	for (auto *group : {&_eventPrimaryActions, &_eventContextActions}) {
		auto *groupLayout = static_cast<QBoxLayout *>(group->layout());
		int groupWidth = 0, groupMinWidth = 0;
		for (int index = 0; index < groupLayout->count(); ++index) {
			const auto *item = groupLayout->itemAt(index);
			if (item->isEmpty())
				continue;
			const int itemWidth = item->minimumSize().width();
			groupWidth += (groupWidth ? groupLayout->spacing() : 0) + itemWidth;
			groupMinWidth = std::max(groupMinWidth, itemWidth);
		}
		group->setVisible(groupWidth > 0);
		if (!groupWidth)
			continue;
		orient(groupLayout, width < groupWidth);
		actionRowWidth += (actionRowWidth ? actionButtons->spacing() : 0) + groupWidth;
		actionMinWidth = std::max(actionMinWidth, groupMinWidth);
	}
	orient(actionButtons, width < actionRowWidth);
	auto *scopeLayout = static_cast<QBoxLayout *>(_eventScope.layout());
	const int facets = _eventFacets.minimumSizeHint().width();
	int scope = 0;
	for (int index = 0; index < scopeLayout->count(); ++index) {
		auto *item = scopeLayout->itemAt(index);
		if (item->isEmpty() || item->widget() == &_scopeSummary || item->widget() == &_eventActions)
			continue;
		scope += (scope ? scopeLayout->spacing() : 0) + item->minimumSize().width();
	}
	const int filterWidth = facets + scope + _filterLayout.spacing();
	const int source = _streamFilter.isHidden() ? 0 : _streamFilter.minimumSizeHint().width();
	const int sourceWidth = source ? _filterLayout.spacing() + source : 0;
	const int filterMinWidth = std::max({facets, scope, source});
	const int actions = _eventActions.minimumSizeHint().width();
	const bool wrapSource = source && width < facets + sourceWidth;
	const int facetRow = facets + (wrapSource ? 0 : sourceWidth);
	const bool wrapScope = width < facetRow + scope + _filterLayout.spacing();
	const int scopeRow = wrapScope ? scope : filterWidth + (wrapSource ? 0 : sourceWidth);
	const int filters = std::max({scopeRow, facetRow, wrapSource ? source : 0});
	const bool searching = !_searchQuery.isHidden();
	const int packedActionSpace = scopeLayout->spacing() + actionRowWidth;
	const bool packActions = !searching && wrapScope && actionRowWidth > 0 && width >= scope + packedActionSpace;
	QWidget *restoreFocus = nullptr;
	if (packActions != (_eventActions.parentWidget() == &_eventScope)) {
		auto *focused = QApplication::focusWidget();
		if (focused && _eventActions.isAncestorOf(focused))
			restoreFocus = focused;
		(packActions ? scopeLayout : &_actionLayout)->addWidget(&_eventActions);
		_eventActions.show();
		arrangementChanged = true;
	}
	_searchActions.setVisible(!packActions);
	if (searching) {
		auto &label = _searchFSM._searchCountLabel;
		const auto metrics = label.fontMetrics();
		const auto digits = QStringLiteral("0123456789");
		const auto widest = std::max_element(digits.cbegin(), digits.cend(), [&](QChar left, QChar right) {
			return metrics.horizontalAdvance(left) < metrics.horizontalAdvance(right);
		});
		const auto rows = _data ? _data->size() : 0;
		const QString sample(QString::number(rows).size(), *widest);
		const int countWidth = 6 + std::max({
			metrics.horizontalAdvance(tr("%1 / %2…").arg(sample, sample)),
			metrics.horizontalAdvance(tr("%1 found…").arg(sample)),
			metrics.horizontalAdvance(tr("No matches")),
			metrics.horizontalAdvance(tr("Paused")),
			metrics.horizontalAdvance(tr("Invalid timestamp")),
			metrics.horizontalAdvance(tr("Updating…"))});
		if (label.minimumWidth() != countWidth)
			label.setFixedWidth(countWidth);
	}
	auto *searchQuery = static_cast<QBoxLayout *>(_searchQuery.layout());
	auto *searchResults = static_cast<QBoxLayout *>(_searchResults.layout());
	const auto searchWidths = [searching](QBoxLayout *layout) {
		int fullWidth = 0, minWidth = 0;
		if (searching) {
			for (int index = 0; index < layout->count(); ++index) {
				const auto *item = layout->itemAt(index);
				if (item->isEmpty())
					continue;
				const int groupWidth = item->minimumSize().width();
				fullWidth += (fullWidth ? layout->spacing() : 0) + groupWidth;
				minWidth = std::max(minWidth, groupWidth);
			}
		}
		return qMakePair(fullWidth, minWidth);
	};
	const auto [queryWidth, queryMinWidth] = searchWidths(searchQuery);
	const auto [resultWidth, resultMinWidth] = searchWidths(searchResults);
	const bool wrapQuery = searching && width < queryWidth;
	const bool wrapFeedback = searching && width < resultWidth;
	const int query = wrapQuery ? queryMinWidth : queryWidth;
	const int results = wrapFeedback ? resultMinWidth : resultWidth;
	const int querySpace = searching ? _criteriaLayout.spacing() + query : 0;
	const int criteria = filters + querySpace;
	const int resultRow = searching ? results + _actionLayout.spacing() + actions : actionRowWidth;
	const int actionSpace = _searchLayout.spacing() + resultRow;
	const bool wrapCriteria = searching && width < criteria;
	const bool wrapResults = searching && width < resultRow;
	const int scopeSpace = width - scopeRow - scopeLayout->spacing() - (wrapCriteria ? 0 : querySpace);
	const auto fitSummary = [this](const QString &text, int available) {
		return !text.isEmpty() && _scopeSummary.fontMetrics().horizontalAdvance(text) +
		       2 * (_scopeSummary.frameWidth() + _scopeSummary.margin()) <= available;
	};
	const bool wrapForSummary = searching && !fitSummary(_scopeSummaryText, scopeSpace - actionSpace) &&
				    fitSummary(_scopeSummaryText, scopeSpace);
	const bool wrapToolbar = !packActions && (width < criteria + actionSpace || wrapForSummary);
	const int summarySpace = scopeSpace - (packActions ? packedActionSpace : wrapToolbar ? 0 : actionSpace);
	const bool showSummary = fitSummary(_scopeSummaryText, summarySpace);
	const bool showCount = !showSummary && fitSummary(_scopeCountText, summarySpace);
	_scopeSummary.setSummary(showCount ? _scopeCountText : _scopeSummaryText, _scopeCountText);
	_scopeSummary.setVisible(showSummary || showCount);
	const auto rows = wrapSource ? (wrapScope ? EventFilterRows::Separate : EventFilterRows::BreakStream) :
				       (wrapScope ? EventFilterRows::BreakScope : EventFilterRows::Inline);
	if (rows != _eventFilterRows) {
		_eventFilterRows = rows;
		arrangementChanged = true;
		const int facetLine = wrapSource ? 1 : 0;
		_filterLayout.addWidget(&_streamFilter, 0, 0, 1, wrapSource ? 3 : 1, Qt::AlignLeft);
		_filterLayout.addWidget(&_eventFacets, facetLine, wrapSource ? 0 : 1, 1,
					wrapSource && wrapScope ? 3 : 1, Qt::AlignLeft);
		_filterLayout.addWidget(&_eventScope, facetLine + int(wrapScope), wrapScope ? 0 : wrapSource ? 1 : 2,
					1, wrapScope ? 3 : 1, Qt::AlignLeft);
	}
	const int minimum = std::max({filterMinWidth, queryMinWidth, resultMinWidth, actionMinWidth});
	if (_searchBar.minimumWidth() != minimum)
		_searchBar.setMinimumWidth(minimum);
	orient(&_criteriaLayout, wrapCriteria);
	orient(searchQuery, wrapQuery);
	orient(searchResults, wrapFeedback);
	orient(&_actionLayout, wrapResults);
	orient(&_searchLayout, wrapToolbar);
	if (arrangementChanged) {
		for (auto *group : {&_eventFacets, &_eventScope, &_eventPrimaryActions, &_eventContextActions, &_eventActions,
				    &_eventFilters, &_searchQuery, &_searchCriteria, &_searchResults, &_searchActions})
			group->updateGeometry();
	}
	if (restoreFocus)
		restoreFocus->setFocus(Qt::OtherFocusReason);
	const int height = _searchLayout.sizeHint().height();
	if (_searchBar.minimumHeight() != height) {
		_searchBar.setFixedHeight(height);
		emit eventToolbarHeightChanged();
	}
}

void KsTraceViewer::_fitInfoColumn()
{
	const int offset = _model.singleStream();
	const int column = KsViewModel::TRACE_VIEW_COL_INFO - offset;
	const auto *header = _view.horizontalHeader();
	if (header->count() <= column || header->isSectionHidden(column))
		return;

	const int width = _view.width() - _view.style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, &_view) - 2;
	const int em = _view.fontMetrics().horizontalAdvance(QLatin1Char('0'));
	if (!_fullEventColumns && _model.rowCount({}) > 0 && width < std::max(700, 62 * em)) {
		const int event = KsViewModel::TRACE_VIEW_COL_EVENT - offset;
		const int index = KsViewModel::TRACE_VIEW_COL_INDEX - offset;
		const int timestamp = KsViewModel::TRACE_VIEW_COL_TS - offset;
		const bool enteringCompact = !_wideColumnWidths;
		if (enteringCompact) {
			_wideColumnWidths = _eventColumnWidths();
			_wideEventScroll = _view.horizontalScrollBar()->value();
			_setEventMetadataHidden(true);
		}
		const int wideIndexWidth = (*_wideColumnWidths)[KsViewModel::TRACE_VIEW_COL_INDEX];
		const int wideEventWidth = (*_wideColumnWidths)[KsViewModel::TRACE_VIEW_COL_EVENT];
		const int freeWidth = width - _view.columnWidth(timestamp);
		const bool showIndex = freeWidth - wideIndexWidth >= 24 * em;
		_view.setColumnHidden(index, !showIndex);
		const int messageWidth = freeWidth - (showIndex ? wideIndexWidth : 0);
		const int eventWidth = std::min(wideEventWidth, std::max(10 * em, 3 * messageWidth / 5));
		_view.setColumnWidth(event, eventWidth);
		_view.setColumnWidth(column, std::max(10 * em, messageWidth - eventWidth));
		if (enteringCompact)
			_view.horizontalScrollBar()->setValue(0);
		return;
	}

	const int restoreScroll = _wideColumnWidths ? _wideEventScroll : -1;
	_restoreEventColumns();
	const int otherColumns = header->length() - header->sectionSize(column);
	_view.setColumnWidth(column, std::max(_infoContentWidth, width - otherColumns));
	if (restoreScroll >= 0) {
		_view.doItemsLayout();
		_view.horizontalScrollBar()->setValue(restoreScroll);
	}
}

void KsTraceViewer::_restoreEventColumns()
{
	if (!_wideColumnWidths)
		return;
	_setEventMetadataHidden(false);
	const int offset = _model.singleStream();
	_view.setColumnHidden(KsViewModel::TRACE_VIEW_COL_INDEX - offset, false);
	_view.setColumnWidth(KsViewModel::TRACE_VIEW_COL_EVENT - offset, (*_wideColumnWidths)[KsViewModel::TRACE_VIEW_COL_EVENT]);
	_wideColumnWidths.reset();
}

void KsTraceViewer::_setEventMetadataHidden(bool hidden)
{
	const int offset = _model.singleStream();
	for (const int column : {KsViewModel::TRACE_VIEW_COL_STREAM, KsViewModel::TRACE_VIEW_COL_CPU,
		KsViewModel::TRACE_VIEW_COL_COMM, KsViewModel::TRACE_VIEW_COL_PID, KsViewModel::TRACE_VIEW_COL_AUX}) {
		if (column >= offset)
			_view.setColumnHidden(column - offset, hidden);
	}
}

KsTraceViewer::EventColumnWidths KsTraceViewer::_eventColumnWidths() const
{
	EventColumnWidths widths = _wideColumnWidths.value_or(EventColumnWidths{});
	const int offset = _model.singleStream();
	for (int column = offset; column < KsViewModel::TRACE_VIEW_COL_INFO; ++column) {
		if (_wideColumnWidths && (column == KsViewModel::TRACE_VIEW_COL_EVENT || _view.isColumnHidden(column - offset)))
			continue;
		widths[column] = _view.columnWidth(column - offset);
	}
	widths[KsViewModel::TRACE_VIEW_COL_INFO] = _infoContentWidth;
	return widths;
}

void KsTraceViewer::_resizeToContents(const EventColumnWidths &widths)
{
	const auto markRow = selectedRow();
	_restoreEventColumns();

	constexpr int initialRows = 96;
	auto *header = _view.horizontalHeader();
	const int manualPrecision = header->resizeContentsPrecision();
	header->setResizeContentsPrecision(initialRows);
	_view.setVisible(false);
	const int hiddenColumns = _model.singleStream();
	if (widths[KsViewModel::TRACE_VIEW_COL_INFO] > 0) {
		for (int column = hiddenColumns; column < KsViewModel::TRACE_VIEW_N_COLUMNS; ++column) {
			if (widths[column] > 0)
				_view.setColumnWidth(column - hiddenColumns, widths[column]);
			else
				_view.resizeColumnToContents(column - hiddenColumns);
		}
	} else {
		_view.resizeColumnsToContents();
	}
	_view.setVisible(true);
	header->setResizeContentsPrecision(manualPrecision);

	/*
	 * It looks like a Qt bug, but sometimes when no row is selected in
	 * the table, the automatic resize of the widget (the lines above) has
	 * the parasitic effect to select the first row of the table.
	 */
	if (markRow == KS_NO_ROW_SELECTED)
		_view.clearSelection();

	const int rows = _model.rowCount({});
	if (rows > 0) {
		QStyleOptionViewItem option;
		option.initFrom(&_view);
		option.widget = &_view;
		option.font = _view.font();
		const auto cellWidth = [&](int row, int column) {
			return _itemDelegate.sizeHint(option, _model.index(row, column)).width() + _view.showGrid();
		};
		const auto reserveColumnWidth = [&](int column, int width) {
			if (_view.columnWidth(column) < width)
				_view.setColumnWidth(column, width);
		};
		const int originalRow = KsViewModel::TRACE_VIEW_COL_INDEX - hiddenColumns;
		const int timestamp = KsViewModel::TRACE_VIEW_COL_TS - hiddenColumns;
		reserveColumnWidth(originalRow, cellWidth(rows - 1, originalRow));
		reserveColumnWidth(timestamp, std::max(cellWidth(0, timestamp), cellWidth(rows - 1, timestamp)));
	}

	_infoContentWidth = _view.columnWidth(KsViewModel::TRACE_VIEW_COL_INFO - hiddenColumns);
	_fitInfoColumn();
}

void KsTraceViewer::_prepareSearchValueCache()
{
	_searchCachedColumn = _searchColumn + _model.singleStream();
	if (_searchCachedColumn != KsViewModel::TRACE_VIEW_COL_EVENT &&
	    _searchCachedColumn != KsViewModel::TRACE_VIEW_COL_COMM &&
	    _searchCachedColumn != KsViewModel::TRACE_VIEW_COL_PID)
		return;

	kshark_context *context = nullptr;
	if (!kshark_instance(&context))
		return;
	QBitArray streams(context->stream_info.max_stream_id + 1);
	for (int streamId = 0; streamId < streams.size(); ++streamId) {
		auto *stream = kshark_get_data_stream(context, streamId);
		if (stream && kshark_is_tep(stream))
			streams.setBit(streamId);
	}
	if (streams.count(true))
		_searchTepStreams = std::move(streams);
}

bool KsTraceViewer::_matchesSearchRow(int row, search_condition_func condition)
{
	const auto matchDisplayedValue = [&] { return condition(_searchText, _model.getValueStr(_searchColumn, row)); };
	if (_searchTepStreams.isEmpty())
		return matchDisplayedValue();

	const auto &entry = _model.entry(row);
	if (entry.stream_id < 0 || entry.stream_id >= _searchTepStreams.size() || !_searchTepStreams.testBit(entry.stream_id))
		return matchDisplayedValue();

	quint64 key;
	if (_searchCachedColumn == KsViewModel::TRACE_VIEW_COL_EVENT) {
		if (entry.event_id < 0 || !(entry.visible & (KS_PLUGIN_UNTOUCHED_MASK | KS_RAW_EVENT_ID_VALID_MASK)))
			return matchDisplayedValue();
		key = KsDataStore::eventKey(entry);
	} else {
		int32_t pid;
		if (entry.visible & KS_PLUGIN_UNTOUCHED_MASK)
			pid = entry.pid;
#ifdef __LP64__
		else if (entry.visible & KS_RAW_EVENT_ID_VALID_MASK)
			pid = entry.raw_pid;
#endif
		else
			return matchDisplayedValue();
		key = (quint64(quint16(entry.stream_id)) << 32) | quint32(pid);
	}
	const auto known = _searchValueMatches.constFind(key);
	if (known != _searchValueMatches.cend())
		return known.value();
	const bool match = matchDisplayedValue();
	if (_searchValueMatches.size() < 65536)
		_searchValueMatches.insert(key, match);
	return match;
}

static constexpr int initialSearchBatch = 8192;

bool KsTraceViewer::_probeSearchMatch(int row, search_condition_func condition)
{
	if (row <= _searchScannedThrough)
		return std::binary_search(_matchList.cbegin(), _matchList.cend(), row);
	if (_liveSearchResults && _liveSearchResults->firstRow <= row && row < _liveSearchResults->endRow)
		return std::binary_search(_liveSearchResults->matches.cbegin(), _liveSearchResults->matches.cend(), row);
	const auto cached = _searchProbeResults.constFind(row);
	if (cached != _searchProbeResults.cend())
		return cached.value();
	const bool matches = _matchesSearchRow(row, condition);
	constexpr int probeCacheLimit = 2048;
	if (_searchProbeResults.size() < probeCacheLimit)
		_searchProbeResults.insert(row, matches);
	return matches;
}

int KsTraceViewer::_probeSearchRows(int start, bool backward, search_condition_func condition, qint64 budgetNs)
{
	const int step = backward ? -1 : 1;
	const int total = _proxyModel.rowCount();
	QElapsedTimer budget;
	budget.start();
	for (int index = start, examined = 0; index >= 0 && index < total && examined < 256; index += step, ++examined) {
		const int row = _proxyModel.mapRowFromSource(index);
		if (_probeSearchMatch(row, condition))
			return row;
		if (budget.nsecsElapsed() >= budgetNs)
			break;
	}
	return -1;
}

int KsTraceViewer::_searchNearSelection(search_condition_func condition)
{
	const int selected = selectedRow();
	if (selected < 0 || _searchCandidates)
		return -1;
	const int start = _proxyModel.mapFromSource(_model.index(selected, 0)).row();
	return start >= initialSearchBatch ? _probeSearchRows(start, _searchBackward, condition, 2000000) : -1;
}

void KsTraceViewer::_prepareNearbySearchMatches(int row)
{
	_nearbySearchMatches = {};
	if (row <= _searchScannedThrough || _searchCandidates || _searchFSM.getState() == search_state_t::Done_s)
		return;
	const int start = _proxyModel.mapFromSource(_model.index(row, 0)).row();
	if (start < 0)
		return;
	const auto condition = _searchFSM.condition();
	_nearbySearchMatches = {row, _probeSearchRows(start - 1, true, condition, 1000000),
				     _probeSearchRows(start + 1, false, condition, 1000000)};
}

std::optional<KsTraceViewer::LiveSearchResults> KsTraceViewer::_takeLiveSearchResults()
{
	if (_cachedSearchMatchRange) {
		_cachedSearchMatchRange.reset();
		return std::move(_liveSearchResults);
	}
	constexpr int maxCachedMatches = 1 << 20;
	const int visible = _proxyModel.rowCount();
	const auto state = _searchFSM.getState();
	const bool complete = state == search_state_t::Done_s;
	const bool scannedPrefix = (state == search_state_t::InProgress_s || state == search_state_t::Paused_s) &&
				   _searchCursor > 0 && !_searchCandidates;
	if (!visible || (!complete && !scannedPrefix) || _isExactTimestampSearch() || _isExactRowSearch() ||
	    _matchList.capacity() > maxCachedMatches)
		return std::move(_liveSearchResults);

	const int first = _proxyModel.mapRowFromSource(0);
	const int end = (complete ? _proxyModel.mapRowFromSource(visible - 1) : _searchScannedThrough) + 1;
	if (!_liveSearchResults || (first <= _liveSearchResults->firstRow && end >= _liveSearchResults->endRow))
		return LiveSearchResults{first, end, std::move(_matchList)};

	auto &cached = *_liveSearchResults;
	if (first >= cached.firstRow && end <= cached.endRow)
		return std::move(_liveSearchResults);

	if (first <= cached.endRow && end >= cached.firstRow) {
		const bool extendsLeft = first < cached.firstRow;
		auto &prefix = extendsLeft ? _matchList : cached.matches;
		const auto &suffix = extendsLeft ? cached.matches : _matchList;
		const int prefixEnd = extendsLeft ? end : cached.endRow;
		const auto tail = std::lower_bound(suffix.cbegin(), suffix.cend(), prefixEnd);
		const int prefixSize = prefix.size();
		const int mergedSize = prefixSize + int(suffix.cend() - tail);
		if (mergedSize <= maxCachedMatches) {
			if (mergedSize > prefix.capacity())
				prefix.reserve(std::min(maxCachedMatches, std::max(mergedSize, 2 * prefix.capacity())));
			if (mergedSize > prefixSize) {
				prefix.resize(mergedSize);
				std::copy(tail, suffix.cend(), prefix.data() + prefixSize);
			}
			if (extendsLeft)
				return LiveSearchResults{first, cached.endRow, std::move(_matchList)};
			cached.endRow = end;
			return std::move(_liveSearchResults);
		}
	}

	if (complete)
		return LiveSearchResults{first, end, std::move(_matchList)};
	return std::move(_liveSearchResults);
}

QPair<const int *, const int *> KsTraceViewer::_searchMatches() const
{
	if (!_cachedSearchMatchRange)
		return {_matchList.cbegin(), _matchList.cend()};
	const auto &matches = _liveSearchResults->matches;
	const auto [first, end] = *_cachedSearchMatchRange;
	return {matches.cbegin() + first, matches.cbegin() + end};
}

bool KsTraceViewer::_useCachedLiveSearchPrefix(bool requireComplete)
{
	const int visible = _proxyModel.rowCount();
	if (!_liveSearchResults || !visible)
		return false;
	const auto &cached = *_liveSearchResults;
	const int first = _proxyModel.mapRowFromSource(0);
	if (first < cached.firstRow || first >= cached.endRow)
		return false;
	const int covered = _proxyModel.visibleRowLowerBound(cached.endRow);
	if (requireComplete && covered != visible)
		return false;
	const int last = _proxyModel.mapRowFromSource(covered - 1);
	const auto begin = std::lower_bound(cached.matches.cbegin(), cached.matches.cend(), first);
	const auto end = std::upper_bound(begin, cached.matches.cend(), last);
	_cachedSearchMatchRange = qMakePair(int(begin - cached.matches.cbegin()), int(end - cached.matches.cbegin()));
	_searchCursor = covered;
	_searchScannedThrough = last;
	return true;
}

bool KsTraceViewer::_showCachedLiveSearch()
{
	if (!_useCachedLiveSearchPrefix(true))
		return false;
	_searchFSM.handleInput(sm_input_t::Finish);
	_updateSearchCount();
	return true;
}

void KsTraceViewer::_searchBatch()
{
	if (_searchFSM.getState() != search_state_t::InProgress_s)
		return;

	const int total = _searchCandidates ? _searchCandidates->rows.size() : _proxyModel.rowCount();
	const int batchSize = _searchCursor && !_searchTepStreams.isEmpty() ? 65536 : initialSearchBatch;
	const int limit = _searchCursor + std::min(batchSize, total - _searchCursor);
	const int reusableEnd = _liveSearchResults && !_searchCandidates ?
				_proxyModel.visibleRowLowerBound(_liveSearchResults->endRow) : 0;
	const auto matches = _searchFSM.condition();
	QElapsedTimer budget;
	budget.start();
	const int nearby = !_searchCursor && _searchAutoSelect ? _searchNearSelection(matches) : -1;
	while (_searchCursor < limit) {
		const int index = _searchCursor;
		const int sourceRow = _searchCandidates ? _searchCandidates->rows.at(index) : _proxyModel.mapRowFromSource(index);
		if (index < reusableEnd && sourceRow >= _liveSearchResults->firstRow) {
			constexpr int cachedBatchSize = 262144;
			_searchCursor += std::min(cachedBatchSize, reusableEnd - _searchCursor);
			_searchScannedThrough = _proxyModel.mapRowFromSource(_searchCursor - 1);
			const auto &known = _liveSearchResults->matches;
			const auto first = std::lower_bound(known.cbegin(), known.cend(), sourceRow);
			const auto end = std::upper_bound(first, known.cend(), _searchScannedThrough);
			if (first != end) {
				const int offset = _matchList.size();
				_matchList.resize(offset + int(end - first));
				std::copy(first, end, _matchList.data() + offset);
			}
			if (budget.hasExpired(4))
				break;
			continue;
		}
		++_searchCursor;
		_searchScannedThrough = sourceRow;
		const auto cached = _searchProbeResults.cbegin();
		bool match;
		if (cached == _searchProbeResults.cend() || cached.key() != sourceRow) {
			match = _matchesSearchRow(sourceRow, matches);
		} else {
			match = cached.value();
			_searchProbeResults.erase(_searchProbeResults.begin());
		}
		if (match)
			_matchList.append(sourceRow);
		if (_searchCursor % 32 == 0 && budget.hasExpired(4))
			break;
	}
	const bool complete = _searchCursor == total;
	if (complete)
		_searchFSM.handleInput(sm_input_t::Finish);
	if (_searchAutoSelect) {
		const int row = selectedRow();
		if (nearby >= 0 && nearby != row)
			_selectSearchMatch(nearby);
		else if (nearby >= 0) {
			_searchAutoSelect = false;
			_prepareNearbySearchMatches(row);
		} else if (std::binary_search(_matchList.cbegin(), _matchList.cend(), row))
			_searchAutoSelect = false;
		else if (const int match = _adjacentSearchMatch(row, _searchBackward, complete); match >= 0)
			_selectSearchMatch(match);
	}
	if (_searchFSM.getState() == search_state_t::InProgress_s) {
		constexpr int feedbackIntervalMs = 33;
		if (!_searchFeedbackTime.isValid() || _searchFeedbackTime.hasExpired(feedbackIntervalMs))
			_publishSearchFeedback();
		else
			_updateSearchCount(false);
		_searchTimer.start();
	} else if (_searchFSM.getState() == search_state_t::Done_s) {
		_updateSearchCount();
	}
}

/** Color the event row associated with the passive marker. */
void KsTraceViewer::passiveMarkerSelectRow(int row)
{
	DualMarkerState state = _mState->getState();

	_view.setVisible(false);
	_model.selectRow(!state, row);
	_view.setVisible(true);
}

/**
 * Get the currently selected row. If no row is selected the function
 * returns KS_NO_ROW_SELECTED (-1).
 */
int KsTraceViewer::selectedRow() const
{
	QItemSelectionModel *sm = _view.selectionModel();
	int dataRow = KS_NO_ROW_SELECTED;

	if (sm->hasSelection()) {
		/* Only one row at the time can be selected. */
		QModelIndex  i = sm->selectedRows()[0];
		dataRow = _proxyModel.mapRowFromSource(i.row());
	}

	return dataRow;
}
