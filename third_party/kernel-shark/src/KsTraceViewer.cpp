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

#include <QClipboard>
#include <QElapsedTimer>
#include <QScrollBar>
#include <QSignalBlocker>

// KernelShark
#include "KsQuickContextMenu.hpp"
#include "KsTraceViewer.hpp"
#include "KsWidgetsLib.hpp"

/**
 * Reimplemented handler for creating delegate widget.
 */
QWidget *KsTableItemDelegate::createEditor(QWidget *parent,
					   const QStyleOptionViewItem &option,
					   const QModelIndex &index) const {
	QTextEdit *edit = new QTextEdit(parent);
	edit->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	edit->setReadOnly(true);
	return edit;
}

/**
 * Reimplemented handler setting the data shown by the delegate widget.
 */
void KsTableItemDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const {
	QTextEdit *textEditor = qobject_cast<QTextEdit *>(editor);
	textEditor->setPlainText(index.data(Qt::DisplayRole).toString());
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
	QTableView::keyPressEvent(event);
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

/**
 * Reimplemented the handler for Auto-scrolling. With this we disable
 * the Horizontal Auto-scrolling.
 */
void KsTableView::scrollTo(const QModelIndex &index, ScrollHint hint)
{
	int bottomMargin(2);

	if (hint == QAbstractItemView::EnsureVisible &&
	    index.row() > indexAt(rect().topLeft()).row() &&
	    index.row() < indexAt(rect().bottomLeft()).row() - bottomMargin)
		return;

	QTableView::scrollTo(index, hint);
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
  _labelSearch(tr("Find"), this),
  _searchFSM(this),
  _graphFollowsCheckBox(tr("Follow in timeline"), this),
  _graphFollows(true),
  _mState(nullptr),
  _data(nullptr)
{
	this->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
	this->setMinimumHeight(FONT_HEIGHT * 7);

	_searchBar.setObjectName(QStringLiteral("trace-events-search"));
	_searchBar.setLayout(&_searchLayout);
	_searchCriteria.setLayout(&_criteriaLayout);
	_searchActions.setLayout(&_actionLayout);
	for (auto *layout : {&_searchLayout, &_criteriaLayout, &_actionLayout}) {
		layout->setSizeConstraint(QLayout::SetNoConstraint);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(6);
	}
	_searchLayout.addWidget(&_searchCriteria, 1);
	_searchLayout.addWidget(&_searchActions);
	_criteriaLayout.addWidget(&_eventFilters);
	_criteriaLayout.addWidget(&_searchQuery, 1);
	_actionLayout.addWidget(&_searchResults);
	_actionLayout.addWidget(&_eventActions);
	auto *filters = new QHBoxLayout(&_eventFilters);
	auto *query = new QHBoxLayout(&_searchQuery);
	auto *results = new QHBoxLayout(&_searchResults);
	auto *actions = new QHBoxLayout(&_eventActions);
	for (auto *row : {filters, query, results, actions}) {
		row->setContentsMargins(0, 0, 0, 0);
		row->setSpacing(6);
	}
	_labelSearch.setBuddy(&_searchFSM._searchLineEdit);
	_searchFSM._searchLineEdit.setMinimumWidth(_searchFSM._searchLineEdit.sizeHint().width());
	query->addWidget(&_labelSearch);
	_searchFSM.placeControls(query, results);
	_cpuFilter.setObjectName(QStringLiteral("trace-events-cpu"));
	_cpuFilter.setAccessibleName(tr("Filter Events by CPU"));
	_cpuFilter.setToolTip(tr("Filter the Events table by recorded CPU; does not change the timeline"));
	_cpuFilter.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	_cpuFilter.setMinimumContentsLength(8);
	_eventTypeFilter.setObjectName(QStringLiteral("trace-events-type"));
	_eventTypeFilter.setAccessibleName(tr("Filter Events by event type"));
	_eventTypeFilter.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	_eventTypeFilter.setMinimumContentsLength(13);
	_eventTypeFilter.setMaxVisibleItems(18);
	_populateLocalFilters(nullptr, -1, {});
	filters->addWidget(&_cpuFilter);
	filters->addWidget(&_eventTypeFilter);
	filters->addStretch();
	auto applyLocalFilters = [this] {
		_syncLocalFilters();
		_refreshVisibility();
	};
	connect(&_cpuFilter, qOverload<int>(&QComboBox::currentIndexChanged), this, applyLocalFilters);
	connect(&_eventTypeFilter, qOverload<int>(&QComboBox::currentIndexChanged), this, applyLocalFilters);
	actions->addWidget(&_graphFollowsCheckBox);
	actions->addStretch();
	_searchFSM._columnComboBox.addItems(_model.header());
	_arrangeEventToolbar(width());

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

	/* On the toolbar, add Prev & Next buttons. */
	connect(&_searchFSM._nextButton,	&QPushButton::pressed,
		this,				&KsTraceViewer::_next);

	connect(&_searchFSM._prevButton,	&QPushButton::pressed,
		this,				&KsTraceViewer::_prev);


	connect(&_searchFSM._searchStopButton,	&QPushButton::pressed,
		this,				&KsTraceViewer::_searchStop);

	connect(&_searchFSM._searchRestartButton,	&QPushButton::pressed,
		this,				&KsTraceViewer::_searchContinue);

	int defaultRowHeight = FONT_HEIGHT * 1.25;
	auto lamSelectionChanged = [this, defaultRowHeight] (const QItemSelection &selected,
							     const QItemSelection &deselected) {
		if (deselected.count()) {
			_view.verticalHeader()->resizeSection(deselected.indexes().first().row(),
							      defaultRowHeight);
		}
		if (selected.count()) {
			_view.resizeRowToContents(selected.indexes().first().row());
		}

		if (_mState->passiveMarker().isVisible()) {
			QModelIndex index = _model.index(_mState->passiveMarker()._pos, 0);
			_view.resizeRowToContents(_proxyModel.mapFromSource(index).row());
		}
	};
	connect(&_selectionModel,	&QItemSelectionModel::selectionChanged,
		lamSelectionChanged);

	_graphFollowsCheckBox.setToolTip(tr("Move the active marker and timeline to the selected event. "
					  "Linked highlights update even when this is off."));
	_graphFollowsCheckBox.setCheckState(Qt::Checked);
	connect(&_graphFollowsCheckBox,	&QCheckBox::stateChanged,
		this,			&KsTraceViewer::_graphFollowsChanged);

	/* Initialize the trace viewer. */
	_view.horizontalHeader()->setDefaultAlignment(Qt::AlignLeft);
	_view.verticalHeader()->setVisible(false);
	_view.setEditTriggers(QAbstractItemView::DoubleClicked);
	_view.setSelectionBehavior(QAbstractItemView::SelectRows);
	_view.setSelectionMode(QAbstractItemView::SingleSelection);
	_view.verticalHeader()->setDefaultSectionSize(defaultRowHeight);
	_view.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	_view.horizontalHeader()->setFont(
		QFontDatabase::systemFont(QFontDatabase::GeneralFont));

	_view.setItemDelegate(&_itemDelegate);
	_proxyModel.setSource(&_model);
	_selectionModel.setModel(&_proxyModel);
	_view.setModel(&_proxyModel);
	_view.setSelectionModel(&_selectionModel);
	connect(&_proxyModel, &QAbstractItemModel::modelReset,
		this, &KsTraceViewer::_searchReset);

	_view.setContextMenuPolicy(Qt::CustomContextMenu);
	connect(&_view,	&QWidget::customContextMenuRequested,
		this,	&KsTraceViewer::_onCustomContextMenu);

	connect(&_view, &QTableView::clicked, this, &KsTraceViewer::_eventActivated);
	connect(&_view, &KsTableView::rowNavigated, this, &KsTraceViewer::_eventActivated);
	connect(&_view, &KsTableView::copyRequested, this, [this] { _copyEvent(selectedRow()); });

	/* Set the layout. */
	_layout.addWidget(&_searchBar);
	_filteredEvent.setObjectName(QStringLiteral("trace-filtered-event"));
	_filteredEventTitle.setObjectName(QStringLiteral("trace-filtered-event-title"));
	_filteredEventTitle.setWordWrap(true);
	_filteredEventFields.setObjectName(QStringLiteral("trace-filtered-event-fields"));
	_filteredEventFields.setReadOnly(true);
	_filteredEventFields.setAccessibleName(tr("Filtered event fields"));
	_filteredEventReveal.setObjectName(QStringLiteral("trace-filtered-event-reveal"));
	_filteredEventReveal.setText(tr("Show in Events"));
	_filteredEventReveal.setToolTip(tr("Clear only the Events toolbar filters hiding this row"));
	_filteredEventCopy.setObjectName(QStringLiteral("trace-filtered-event-copy"));
	_filteredEventCopy.setText(tr("Copy event"));
	_filteredEventDismiss.setObjectName(QStringLiteral("trace-filtered-event-dismiss"));
	_filteredEventDismiss.setText(tr("Dismiss"));
	_filteredEventDismiss.setAccessibleName(tr("Dismiss filtered event preview"));
	auto *preview = new QVBoxLayout(&_filteredEvent);
	preview->setContentsMargins(0, 0, 0, 0);
	preview->setSpacing(3);
	auto *previewHeading = new QHBoxLayout;
	previewHeading->addWidget(&_filteredEventTitle, 1);
	previewHeading->addWidget(&_filteredEventReveal);
	previewHeading->addWidget(&_filteredEventCopy);
	previewHeading->addWidget(&_filteredEventDismiss);
	preview->addLayout(previewHeading);
	preview->addWidget(&_filteredEventFields);
	_filteredEvent.hide();
	connect(&_filteredEventReveal, &QPushButton::clicked, this, &KsTraceViewer::_revealWithLocalFiltersCleared);
	connect(&_filteredEventCopy, &QPushButton::clicked, this, [this] { _copyEvent(_filteredRow); });
	connect(&_filteredEventDismiss, &QPushButton::clicked, this, &KsTraceViewer::clearSelection);
	connect(&_selectionModel, &QItemSelectionModel::selectionChanged, this,
		[this](const QItemSelection &selection) {
			if (!selection.isEmpty() && _filteredRow >= 0)
				_dismissFilteredEvent();
			if (_searchFSM.getState() == search_state_t::Done_s ||
			    _searchFSM.getState() == search_state_t::Paused_s)
				_updateSearchCount();
		});
	_layout.addWidget(&_filteredEvent);
	_layout.addWidget(&_view);
	this->setLayout(&_layout);
}

/**
 * @brief Load and show trace data.
 *
 * @param data: Input location for the KsDataStore object.
 *	  KsDataStore::loadDataFile() must be called first.
 */
void KsTraceViewer::loadData(KsDataStore *data, int cpu, const QString &eventType)
{
	_dismissFilteredEvent();
	_data = data;
	_populateLocalFilters(data, cpu, eventType);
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
	const auto top = _proxyModel.mapRowFromSource(_view.rowAt(0));
	return {selected >= 0 ? _data->rows()[selected] : nullptr,
		top >= 0 ? _data->rows()[top] : nullptr,
		_view.horizontalScrollBar()->value()};
}

void KsTraceViewer::loadAppendedData(KsDataStore *data, const ReadingPosition &position)
{
	const auto searchColumn = _searchFSM._columnComboBox.currentText();
	_data = data;
	_populateLocalFilters(data, _cpuFilter.currentData().toInt(), _eventTypeFilter.currentData().toString());
	_model.fill(data);
	_resizeToContents();

	_searchFSM._columnComboBox.clear();
	_searchFSM._columnComboBox.addItems(_model.header());
	_searchFSM._columnComboBox.setCurrentIndex(std::max(0, _searchFSM._columnComboBox.findText(searchColumn)));

	restoreReadingPosition(data->rowOf(position.selected), data->rowOf(position.top), position.horizontal);
}

QPair<int, QString> KsTraceViewer::localFilters() const
{
	return {_cpuFilter.currentData().toInt(), _eventTypeFilter.currentData().toString()};
}

void KsTraceViewer::restoreLocalFilters(int cpu, const QString &eventType)
{
	if (localFilters() == qMakePair(cpu, eventType))
		return;
	_populateLocalFilters(_data, cpu, eventType);
	_refreshVisibility(false);
}

void KsTraceViewer::restoreReadingPosition(ssize_t selected, ssize_t top, int horizontal)
{
	if (selected >= 0)
		revealRow(selected);
	if (top >= 0) {
		_view.doItemsLayout();
		const int visibleTop = _proxyModel.nearestVisibleRow(top);
		if (visibleTop >= 0)
			setTopRow(visibleTop);
	}
	_view.horizontalScrollBar()->setValue(horizontal);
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
	resetRows();
	_populateLocalFilters(nullptr, -1, {});
	_resizeToContents();
}

void KsTraceViewer::resetRows()
{
	_dismissFilteredEvent();
	_searchReset();
	_model.reset();
}

void KsTraceViewer::_searchReset()
{
	_searchTimer.stop();
	_searchCursor = 0;
	_matchList.clear();
	_searchFSM.handleInput(sm_input_t::Change);
}

/** Get the index of the first (top) visible row. */
size_t  KsTraceViewer::getTopRow() const
{
	return _view.indexAt(_view.rect().topLeft()).row();
}

/** Position given row at the top of the table. */
void  KsTraceViewer::setTopRow(size_t r)
{
	_view.scrollTo(_proxyModel.index(r, 0),
		       QAbstractItemView::PositionAtTop);
}

/** Update the content of the table. */
void KsTraceViewer::update(KsDataStore *data, KsDataStore::UpdateKind kind)
{
	if (kind == KsDataStore::UpdateKind::Visibility) {
		_refreshVisibility(true);
		return;
	}

	_dismissFilteredEvent();
	_populateLocalFilters(data, _cpuFilter.currentData().toInt(), _eventTypeFilter.currentData().toString());
	_data = data;
	_model.fill(data);
	if (_mState->activeMarker()._isSet)
		showRow(_mState->activeMarker()._pos, true);
	_resizeToContents();
}

void KsTraceViewer::_refreshVisibility(bool nativeChanged)
{
	const ssize_t selected = _filteredRow >= 0 ? _filteredRow : selectedRow();
	const int originalTop = _proxyModel.mapRowFromSource(_view.rowAt(0));
	const int horizontal = _view.horizontalScrollBar()->value();
	_proxyModel.refreshVisibility(nativeChanged);
	if (originalTop >= 0) {
		_view.doItemsLayout();
		const int visibleTop = _proxyModel.nearestVisibleRow(originalTop);
		if (visibleTop >= 0)
			setTopRow(visibleTop);
	}
	if (selected >= 0)
		revealRow(selected);
	_view.horizontalScrollBar()->setValue(horizontal);
}

void KsTraceViewer::_populateLocalFilters(const KsDataStore *data, int cpu, const QString &eventType)
{
	const QSignalBlocker blockCpu(&_cpuFilter), blockEvent(&_eventTypeFilter);
	_cpuFilter.clear();
	_cpuFilter.addItem(tr("All CPUs"), -1);
	_eventTypeKeys = {QSet<quint32>()};
	_eventTypeFilter.clear();
	_eventTypeFilter.addItem(tr("All events"), QString());
	if (data) {
		const auto &catalog = data->eventCatalog();
		for (int recorded: catalog.cpus)
			_cpuFilter.addItem(tr("CPU %1").arg(recorded), recorded);
		for (auto option = catalog.types.cbegin(); option != catalog.types.cend(); ++option) {
			_eventTypeFilter.addItem(option.key(), option.key());
			_eventTypeKeys.append(option.value());
		}
	}
	_cpuFilter.setCurrentIndex(std::max(0, _cpuFilter.findData(cpu)));
	_cpuFilter.setEnabled(_cpuFilter.count() > 2);
	const int typeIndex = std::max(0, _eventTypeFilter.findData(eventType));
	_eventTypeFilter.setCurrentIndex(typeIndex);
	_eventTypeFilter.setEnabled(_eventTypeKeys.size() > 1);
	_syncLocalFilters();
}

void KsTraceViewer::_syncLocalFilters()
{
	_proxyModel.setCpuFilter(_cpuFilter.currentData().toInt());
	_eventTypeFilter.setToolTip(_eventTypeFilter.currentText());
	_proxyModel.setEventTypes(_eventTypeKeys.value(_eventTypeFilter.currentIndex()));
}

void KsTraceViewer::_onCustomContextMenu(const QPoint &point)
{
	QModelIndex i = _view.indexAt(point);

	if (i.isValid()) {
		/*
		 * Use the index of the proxy model to retrieve the value
		 * of the row number in the source model.
		 */
		size_t row = _proxyModel.mapRowFromSource(i.row());
		KsQuickContextMenu menu(_mState, _data, row, this);
		auto *show = menu.addAction(tr("Show in timeline"), this, [this, row] { emit showInTimeline(row); });
		show->setObjectName(QStringLiteral("trace-event-show-in-timeline"));
		const QPersistentModelIndex source(_model.index(row, 0));
		auto *copy = menu.addAction(tr("Copy event"), this, [this, source] { _copyEvent(source.row()); });
		copy->setObjectName(QStringLiteral("trace-event-copy"));
		emit prepareEventContextMenu(&menu, row);

		/*
		 * Note that this slot was connected to the
		 * customContextMenuRequested signal of the Table widget.
		 * Because of this the coordinates of the point are given with
		 * respect to the frame of this widget.
		 */
		QPoint global = _view.mapToGlobal(point);
		global.ry() -= menu.sizeHint().height() / 2;

		/*
		 * Shift the menu so that it is not positioned under the mouse.
		 * This will prevent from an accidental selection of the menu
		 * item under the mouse.
		 */
		global.rx() += FONT_WIDTH;

		connect(&menu,	&KsQuickContextMenu::addTaskPlot,
			this,	&KsTraceViewer::addTaskPlot);

		connect(&menu,	&KsQuickMarkerMenu::deselect,
			this,	&KsTraceViewer::deselect);

		menu.exec(global);
	}
}

void KsTraceViewer::_searchEdit(int index)
{
	_searchReset(); // The search has been modified.
}

void KsTraceViewer::_searchEditText(const QString &text)
{
	_searchReset(); // The search has been modified.
}

void KsTraceViewer::_graphFollowsChanged(int state)
{
	_graphFollows = (bool) state;
	if (_graphFollows)
		_followEvent(selectedRow());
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

void KsTraceViewer::_startSearch(bool backward)
{
	switch (_searchFSM.getState()) {
	case search_state_t::NotDone_s:
		_searchText = _searchFSM.searchText();
		_searchColumn = _searchFSM.column();
		if (_searchText.isEmpty() || _searchColumn < 0)
			return;
		_searchBackward = backward;
		_searchFSM.handleInput(sm_input_t::Start);
		_searchTimer.start();
		break;
	case search_state_t::Done_s:
	case search_state_t::Paused_s:
		_showSearchMatch(backward);
		break;
	default:
		break;
	}
}

void KsTraceViewer::_showSearchMatch(bool backward)
{
	if (_matchList.isEmpty())
		return;

	const int row = selectedRow();
	auto begin = _matchList.cbegin(), end = _matchList.cend();
	auto match = backward ? std::lower_bound(begin, end, row) :
				std::upper_bound(begin, end, row);
	if (backward)
		match = (match == begin ? end : match) - 1;
	else if (match == end)
		match = begin;
	const int found = *match;
	showRow(found, true);
	_followEvent(found);
}

void KsTraceViewer::_updateSearchCount()
{
	if (_matchList.isEmpty() && _searchFSM.getState() == search_state_t::Done_s) {
		_searchFSM._searchCountLabel.setText(tr("No matches"));
		return;
	}
	const int row = selectedRow();
	const auto begin = _matchList.cbegin(), end = _matchList.cend();
	const auto match = std::lower_bound(begin, end, row);
	if (match != end && *match == row) {
		_searchFSM._searchCountLabel.setText(QStringLiteral("%1 / %2").arg(match - begin + 1).arg(_matchList.size()));
	} else {
		_searchFSM._searchCountLabel.setText(tr("%1 found").arg(_matchList.size()));
	}
}

void KsTraceViewer::_searchStop()
{
	_searchTimer.stop();
	_searchFSM.handleInput(sm_input_t::Stop);
	_updateSearchCount();
}

void KsTraceViewer::_searchContinue()
{
	if (_searchFSM.getState() != search_state_t::Paused_s)
		return;
	_searchFSM.handleInput(sm_input_t::Start);
	_searchTimer.start();
}

void KsTraceViewer::_eventActivated(const QModelIndex &index)
{
	_followEvent(_proxyModel.mapRowFromSource(index.row()));
}

void KsTraceViewer::_followEvent(int row)
{
	if (row < 0)
		return;
	if (_graphFollows)
		emit select(row);
	emit eventBrowsed(row, _graphFollows);
}

/** Make a given row of the table visible. */
void KsTraceViewer::showRow(size_t r, bool mark)
{
	if (!_data || _data->size() <= 0 || r >= static_cast<size_t>(_data->size()))
		return;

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
		_dismissFilteredEvent();
		/* Get the first and the last visible rows of the table. */
		int visiTot = _view.indexAt(_view.rect().topLeft()).row();
		int visiBottom = _view.indexAt(_view.rect().bottomLeft()).row() - 2;

		/* Scroll only if the row to be shown in not vizible. */
		if (index.row() < visiTot || index.row() > visiBottom)
			_view.scrollTo(index, QAbstractItemView::PositionAtCenter);

		_view.selectRow(index.row());
	} else {
		/*
		 * Just make sure that the row is visible. It will show up at
		 * the top of the visible part of the table.
		 */
		_view.scrollTo(index, QAbstractItemView::PositionAtTop);
	}
}

/** Deselects the selected items (row) if any. */
void KsTraceViewer::clearSelection()
{
	_dismissFilteredEvent();
	_view.clearSelection();
	emit eventSelectionCleared();
}

void KsTraceViewer::revealRow(size_t row)
{
	showRow(row, true);
}

void KsTraceViewer::_previewFilteredEvent(size_t row)
{
	_view.clearSelection();
	if (_filteredRow != static_cast<ssize_t>(row)) {
		_filteredRow = row;
		_filteredEventFields.setText(_eventFields(row).join(QStringLiteral("  ·  ")));
		_filteredEventFields.setCursorPosition(0);
	}
	const auto &entry = *_data->rows()[row];
	const bool native = !(entry.visible & KS_TEXT_VIEW_FILTER_MASK);
	const bool cpu = !_proxyModel.acceptsCpu(entry);
	const bool type = !_proxyModel.acceptsEventType(entry);
	QStringList reasons;
	if (cpu)
		reasons << tr("CPU filter");
	if (type)
		reasons << tr("event type filter");
	if (native)
		reasons << tr("native event filters");
	_filteredEventTitle.setText(reasons.isEmpty() ? tr("Event #%1 is hidden").arg(row)
		: tr("Event #%1 is hidden by %2").arg(row).arg(reasons.join(tr(", "))));
	_filteredEventReveal.setVisible(!native && (cpu || type));
	_filteredEvent.show();
}

void KsTraceViewer::_revealWithLocalFiltersCleared()
{
	if (!_data || _filteredRow < 0 || _filteredRow >= _data->size())
		return;
	const auto &entry = *_data->rows()[_filteredRow];
	if (!(entry.visible & KS_TEXT_VIEW_FILTER_MASK))
		return;
	const QSignalBlocker blockCpu(&_cpuFilter), blockType(&_eventTypeFilter);
	if (!_proxyModel.acceptsCpu(entry))
		_cpuFilter.setCurrentIndex(0);
	if (!_proxyModel.acceptsEventType(entry))
		_eventTypeFilter.setCurrentIndex(0);
	_syncLocalFilters();
	_refreshVisibility();
}

QStringList KsTraceViewer::_eventFields(ssize_t row) const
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
		if (!value.isEmpty())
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

void KsTraceViewer::_dismissFilteredEvent()
{
	if (_filteredRow < 0)
		return;
	_filteredRow = -1;
	_filteredEvent.hide();
	_filteredEventTitle.clear();
	_filteredEventFields.clear();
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

/**
 * Reimplemented event handler used to update the geometry of the widget on
 * resize events.
 */
void KsTraceViewer::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	_arrangeEventToolbar(event->size().width());
	if (event->size().width() != event->oldSize().width())
		_fitInfoColumn();
}

void KsTraceViewer::addEventToolbarWidget(QWidget *widget)
{
	auto *actions = static_cast<QHBoxLayout *>(_eventActions.layout());
	actions->insertWidget(actions->count() - 1, widget);
	_arrangeEventToolbar(width());
}

void KsTraceViewer::_arrangeEventToolbar(int viewerWidth)
{
	const auto margins = _layout.contentsMargins();
	const int width = viewerWidth - margins.left() - margins.right();
	const int filters = _eventFilters.minimumSizeHint().width();
	const int query = _searchQuery.minimumSizeHint().width();
	const int results = _searchResults.minimumSizeHint().width();
	const int actions = _eventActions.minimumSizeHint().width();
	const int resultRow = results + _actionLayout.spacing() + actions;
	const int criteria = filters + _criteriaLayout.spacing() + query;
	const int inlineWidth = criteria + _searchLayout.spacing() + resultRow;
	const int minimum = std::max({filters, query, results, actions});
	if (_searchBar.minimumWidth() != minimum)
		_searchBar.setMinimumWidth(minimum);
	_criteriaLayout.setDirection(width < criteria ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
	_actionLayout.setDirection(width < resultRow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
	_searchLayout.setDirection(width < inlineWidth ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
}

void KsTraceViewer::_fitInfoColumn()
{
	const int column = KsViewModel::TRACE_VIEW_COL_INFO - _model.singleStream();
	const auto *header = _view.horizontalHeader();
	if (header->count() <= column || header->isSectionHidden(column))
		return;

	const int width = _view.width() - qApp->style()->pixelMetric(QStyle::PM_ScrollBarExtent) - 2;
	const int otherColumns = header->length() - header->sectionSize(column);
	_view.setColumnWidth(column, std::max(_infoContentWidth, width - otherColumns));
}

void KsTraceViewer::_resizeToContents()
{
	int col, rows, columnSize, markRow = selectedRow();

	constexpr int initialRows = 96;
	auto *header = _view.horizontalHeader();
	const int manualPrecision = header->resizeContentsPrecision();
	header->setResizeContentsPrecision(initialRows);
	_view.setVisible(false);
	_view.resizeColumnsToContents();
	_view.setVisible(true);
	header->setResizeContentsPrecision(manualPrecision);

	/*
	 * It looks like a Qt bug, but sometimes when no row is selected in
	 * the table, the automatic resize of the widget (the lines above) has
	 * the parasitic effect to select the first row of the table.
	 */
	if (markRow == KS_NO_ROW_SELECTED)
		_view.clearSelection();

	/*
	 * Because of some unknown reason some of the columns doesn't get
	 * resized properly by the code above. We will resize this
	 * column by hand.
	 */
	col = KsViewModel::TRACE_VIEW_COL_STREAM;
	columnSize = STRING_WIDTH(_model.header()[col]) + FONT_WIDTH;
	_view.setColumnWidth(col, columnSize);

	col = KsViewModel::TRACE_VIEW_COL_CPU;
	columnSize = STRING_WIDTH(_model.header()[col]) + FONT_WIDTH * 2;
	_view.setColumnWidth(col, columnSize);

	col = KsViewModel::TRACE_VIEW_COL_INDEX;
	rows = _model.rowCount({});
	columnSize = STRING_WIDTH(QString("%1").arg(rows)) + FONT_WIDTH;
	_view.setColumnWidth(col, columnSize);

	_infoContentWidth = _view.columnWidth(KsViewModel::TRACE_VIEW_COL_INFO - _model.singleStream());
	_fitInfoColumn();
}

void KsTraceViewer::_searchBatch()
{
	if (_searchFSM.getState() != search_state_t::InProgress_s)
		return;

	const int total = _proxyModel.rowCount();
	const int limit = _searchCursor + std::min(8192, total - _searchCursor);
	const auto matches = _searchFSM.condition();
	QElapsedTimer budget;
	budget.start();
	while (_searchCursor < limit) {
		const int sourceRow = _proxyModel.mapRowFromSource(_searchCursor++);
		if (matches(_searchText, _model.getValueStr(_searchColumn, sourceRow)))
			_matchList.append(sourceRow);
		if (_searchCursor % 32 == 0 && budget.hasExpired(4))
			break;
	}
	if (_searchCursor < total) {
		_searchFSM.setProgress(qint64(_searchCursor) * KS_PROGRESS_BAR_MAX / total);
		_searchFSM._searchCountLabel.setText(tr("%1 found").arg(_matchList.size()));
		_searchTimer.start();
		return;
	}

	_searchFSM.handleInput(sm_input_t::Finish);
	if (_matchList.isEmpty()) {
		_updateSearchCount();
		return;
	}

	const auto begin = _matchList.cbegin(), end = _matchList.cend();
	const int row = selectedRow();
	const auto current = std::lower_bound(begin, end, row);
	if (current != end && *current == row) {
		_updateSearchCount();
		return;
	}
	_showSearchMatch(_searchBackward);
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
