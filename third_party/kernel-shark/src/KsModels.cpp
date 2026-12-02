// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsModels.cpp
 *  @brief   Models for data representation.
 */

// KernelShark
#include "KsModels.hpp"
#include "KsWidgetsLib.hpp"
#include "KsUtils.hpp"

#include <algorithm>

KsFilterProxyModel::RowMap::RowMap(int sourceRows, int reserveHint)
{
	_wordCount = sourceRows / 64 + (sourceRows % 64 != 0);
	_sparseLimit = std::max(256, 2 * _wordCount + _wordCount / wordsPerBlock + 2);
	_sparse.reserve(std::min(reserveHint, _sparseLimit));
}

void KsFilterProxyModel::RowMap::append(int sourceRow)
{
	if (_words.isEmpty()) {
		if (_sparse.size() < _sparseLimit) {
			_sparse.push_back(sourceRow);
			return;
		}
		_words.fill(0, _wordCount);
		auto *words = _words.data();
		for (int row : std::as_const(_sparse))
			words[row / 64] |= quint64(1) << (row % 64);
		_sparse = {};
	}
	_words[sourceRow / 64] |= quint64(1) << (sourceRow % 64);
}

void KsFilterProxyModel::RowMap::buildIndex()
{
	if (_words.isEmpty())
		return;
	_prefix.reserve((_wordCount + wordsPerBlock - 1) / wordsPerBlock + 1);
	int count = 0;
	for (int word = 0; word < _wordCount; ++word) {
		if (word % wordsPerBlock == 0)
			_prefix.push_back(count);
		count += __builtin_popcountll(_words.at(word));
	}
	_prefix.push_back(count);
}

int KsFilterProxyModel::RowMap::size() const
{
	return _words.isEmpty() ? _sparse.size() : _prefix.constLast();
}

size_t KsFilterProxyModel::RowMap::bytes() const
{
	return size_t(_sparse.capacity()) * sizeof(int) + size_t(_words.capacity()) * sizeof(quint64) +
	       size_t(_prefix.capacity()) * sizeof(int);
}

int KsFilterProxyModel::RowMap::sourceRow(int index) const
{
	if (_words.isEmpty())
		return _sparse.at(index);
	if (index == _lastIndex)
		return _lastSource;
	if (_lastIndex >= 0 && index == _lastIndex + 1) {
		const int start = _lastSource + 1;
		const int first = start / 64;
		const int end = std::min(first + wordsPerBlock, _wordCount);
		quint64 mask = ~quint64(0) << (start % 64);
		for (int word = first; word < end; ++word, mask = ~quint64(0)) {
			if (const auto bits = _words.at(word) & mask) {
				_lastIndex = index;
				return _lastSource = word * 64 + __builtin_ctzll(bits);
			}
		}
	}
	const int block = std::upper_bound(_prefix.cbegin(), _prefix.cend(), index) - _prefix.cbegin() - 1;
	int remaining = index - _prefix.at(block);
	const int end = std::min((block + 1) * wordsPerBlock, _wordCount);
	for (int word = block * wordsPerBlock; word < end; ++word) {
		auto bits = _words.at(word);
		const int present = __builtin_popcountll(bits);
		if (remaining >= present) {
			remaining -= present;
			continue;
		}
		while (remaining-- > 0)
			bits &= bits - 1;
		_lastIndex = index;
		return _lastSource = word * 64 + __builtin_ctzll(bits);
	}
	return -1;
}

int KsFilterProxyModel::RowMap::position(int sourceRow, bool exact) const
{
	if (_words.isEmpty()) {
		const auto at = std::lower_bound(_sparse.cbegin(), _sparse.cend(), sourceRow);
		if (exact && (at == _sparse.cend() || *at != sourceRow))
			return -1;
		return at - _sparse.cbegin();
	}
	if (sourceRow < 0 || sourceRow / 64 >= _wordCount)
		return exact ? -1 : sourceRow < 0 ? 0 : size();
	const int word = sourceRow / 64, block = word / wordsPerBlock;
	const quint64 bit = quint64(1) << (sourceRow % 64);
	const auto bits = _words.at(word);
	if (exact && !(bits & bit))
		return -1;
	int rank = _prefix.at(block) + __builtin_popcountll(bits & (bit - 1));
	for (int lane = block * wordsPerBlock; lane < word; ++lane)
		rank += __builtin_popcountll(_words.at(lane));
	return rank;
}

/** Create a default (empty) KsFilterProxyModel object. */
KsFilterProxyModel::KsFilterProxyModel(QObject *parent)
: QAbstractProxyModel(parent)
{}

QModelIndex KsFilterProxyModel::mapToSource(const QModelIndex &index) const
{
	if (!index.isValid() || index.model() != this)
		return {};
	return _source->index(mapRowFromSource(index.row()), index.column());
}

QModelIndex KsFilterProxyModel::mapFromSource(const QModelIndex &index) const
{
	if (!index.isValid() || index.model() != _source)
		return {};
	if (_identity)
		return this->index(index.row(), index.column());
	return this->index(_visibleRows.position(index.row(), true), index.column());
}

QModelIndex KsFilterProxyModel::index(int row, int column, const QModelIndex &parent) const
{
	return hasIndex(row, column, parent) ? createIndex(row, column) : QModelIndex{};
}

int KsFilterProxyModel::rowCount(const QModelIndex &parent) const
{
	if (parent.isValid() || !_source)
		return 0;
	return _identity ? _source->rowCount({}) : _visibleRows.size();
}

int KsFilterProxyModel::columnCount(const QModelIndex &parent) const
{
	return parent.isValid() || !_source ? 0 : _source->columnCount({});
}

bool KsFilterProxyModel::hasChildren(const QModelIndex &parent) const
{
	return rowCount(parent) > 0 && columnCount(parent) > 0;
}

QVariant KsFilterProxyModel::headerData(int section, Qt::Orientation orientation, int role) const
{
	if (!_source || orientation != Qt::Horizontal || section < 0 || section >= columnCount())
		return {};
	return _source->headerData(section, orientation, role);
}

void KsFilterProxyModel::setSource(KsViewModel *source)
{
	_source = source;
	setSourceModel(source);
	connect(source, &QAbstractTableModel::modelAboutToBeReset, this, [this] {
		beginResetModel();
	});
	connect(source, &QAbstractTableModel::modelReset, this, [this] {
		_rebuildRows(true);
		endResetModel();
	});
}

void KsFilterProxyModel::refreshVisibility(bool nativeChanged)
{
	beginResetModel();
	_rebuildRows(nativeChanged);
	endResetModel();
}

void KsFilterProxyModel::_rebuildRows(bool nativeChanged)
{
	const int count = _source->rowCount({});
	if (nativeChanged) {
		_allNativeVisible = _source->allTextRowsVisible();
		_recentProjections.clear();
		_projectionBytes = 0;
	}
	_identity = _allNativeVisible && _cpuFilter < 0 && _eventTypes.isEmpty();
	if (_identity) {
		_visibleRows = {};
		return;
	}

	const RowProjection *candidate = nullptr;
	for (int index = 0; index < _recentProjections.size(); ++index) {
		const auto &projection = _recentProjections.at(index);
		const bool sameCpu = projection.cpu == _cpuFilter;
		const bool sameTypes = projection.eventTypes == _eventTypes;
		if (sameCpu && sameTypes) {
			_visibleRows = projection.rows;
			_recentProjections.move(index, _recentProjections.size() - 1);
			return;
		}
		if ((sameCpu || projection.cpu < 0) && (sameTypes || projection.eventTypes.isEmpty()) &&
		    (!candidate || projection.rows.size() < candidate->rows.size()))
			candidate = &projection;
	}

	RowMap rows(count, candidate ? candidate->rows.size() / 2 : std::min(count / 4, 262144));
	if (candidate) {
		const bool checkCpu = candidate->cpu != _cpuFilter;
		const bool checkTypes = candidate->eventTypes != _eventTypes;
		candidate->rows.forEach([&](int row) {
			const auto &entry = _source->entry(row);
			if ((!checkCpu || acceptsCpu(entry)) && (!checkTypes || acceptsEventType(entry)))
				rows.append(row);
		});
	} else if (_allNativeVisible && _cpuFilter < 0 && _eventTypes.size() == 1) {
		const auto key = _singleEventType;
		for (int row = 0; row < count; ++row)
			if (KsDataStore::eventKey(_source->entry(row)) == key)
				rows.append(row);
	} else {
		for (int row = 0; row < count; ++row) {
			const auto &entry = _source->entry(row);
			if ((_allNativeVisible || (entry.visible & KS_TEXT_VIEW_FILTER_MASK)) &&
			    acceptsCpu(entry) && acceptsEventType(entry))
				rows.append(row);
		}
	}
	rows.buildIndex();
	_visibleRows = std::move(rows);
	_rememberProjection();
}

void KsFilterProxyModel::_rememberProjection()
{
	constexpr int maxProjections = 6;
	constexpr size_t byteLimit = 16 * 1024 * 1024;
	RowProjection projection{_cpuFilter, _eventTypes, _visibleRows};
	const auto bytes = projection.rows.bytes();
	if (bytes > byteLimit)
		return;
	while (_recentProjections.size() >= maxProjections || _projectionBytes + bytes > byteLimit) {
		_projectionBytes -= _recentProjections.constFirst().rows.bytes();
		_recentProjections.removeFirst();
	}
	_projectionBytes += bytes;
	_recentProjections.push_back(std::move(projection));
}

int KsFilterProxyModel::mapRowFromSource(int row) const
{
	if (row < 0 || row >= rowCount())
		return -1;
	return _identity ? row : _visibleRows.sourceRow(row);
}

int KsFilterProxyModel::nearestVisibleRow(int original) const
{
	if (_identity)
		return original < rowCount() ? original : rowCount() - 1;
	return std::min(_visibleRows.position(original, false), rowCount() - 1);
}

/** Create default (empty) KsViewModel object. */
KsViewModel::KsViewModel(QObject *parent)
: QAbstractTableModel(parent),
  _data(nullptr),
  _nRows(0),
  _markA(KS_NO_ROW_SELECTED),
  _markB(KS_NO_ROW_SELECTED),
  _singleStream(true)
{
	_updateHeader();
}

/** Update the list of table headers. */
void KsViewModel::_updateHeader()
{
	_header.clear();

	if (KsUtils::getNStreams() > 1) {
		_header << " >> ";
		_singleStream = false;
	} else {
		_singleStream = true;
	}

	_header << "#" << "CPU" << "Time Stamp" << "Task" << "PID"
		<< "Latency" << "Event" << "Info";
}

/**
 * Get the data stored under the given role for the item referred to by
 * the index. This is an implementation of the pure virtual method of the
 * abstract model class.
 */
QVariant KsViewModel::data(const QModelIndex &index, int role) const
{
	if (role == Qt::ForegroundRole) {
		if (index.row() == _markA && index.column() != 0)
			return QVariant::fromValue(QColor(Qt::white));

		if (index.row() == _markB && index.column() != 0)
			return QVariant::fromValue(QColor(Qt::white));
	}

	if (role == Qt::BackgroundRole) {
		if (index.row() == _markA)
			return QVariant::fromValue(QColor(_colorMarkA));

		if (index.row() == _markB)
			return QVariant::fromValue(QColor(_colorMarkB));

		if (index.column() == TRACE_VIEW_COL_STREAM &&
		    !_singleStream) {
			int sd = _data[index.row()]->stream_id;
			QColor col;
			col << KsPlot::getColor(&_streamColors, sd);

			return QVariant::fromValue(col);
		}
	}

	if (role == Qt::DisplayRole)
		return this->getValue(index.column(), index.row());

	return {};
}

/** Get the string data stored in a given cell of the table. */
QString KsViewModel::getValueStr(int column, int row) const
{
	char *buffer;
	int pid;

	/*
	 * If only one Data stream (file) is loaded, the first column
	 * (TRACE_VIEW_COL_STREAM) is not shown.
	 */
	if(_singleStream)
		column++;

	auto lanMakeString = [&buffer] () {
		QString str(buffer);
		free(buffer);
		return str;
	};

	switch (column) {
		case TRACE_VIEW_COL_STREAM :
			return QString("%1").arg(_data[row]->stream_id);

		case TRACE_VIEW_COL_INDEX :
			return QString("%1").arg(row);

		case TRACE_VIEW_COL_CPU:
			return QString("%1").arg(_data[row]->cpu);

		case TRACE_VIEW_COL_TS:
			return KsUtils::Ts2String(_data[row]->ts, 6);

		case TRACE_VIEW_COL_COMM:
			buffer = kshark_get_task(_data[row]);
			return lanMakeString();

		case TRACE_VIEW_COL_PID:
			pid = kshark_get_pid(_data[row]);
			return QString("%1").arg(pid);

		case TRACE_VIEW_COL_AUX:
			buffer = kshark_get_aux_info(_data[row]);
			return lanMakeString();

		case TRACE_VIEW_COL_EVENT:
			buffer = kshark_get_event_name(_data[row]);
			return lanMakeString();

		case TRACE_VIEW_COL_INFO :
			buffer = kshark_get_info(_data[row]);
			return lanMakeString();

		default:
			return {};
	}
}

/** Get the data stored in a given cell of the table. */
QVariant KsViewModel::getValue(int column, int row) const
{
	return getValueStr(column, row);
}

/**
 * Get the header of a column. This is an implementation of the pure virtual
 * method of the abstract model class.
 */
QVariant KsViewModel::headerData(int column,
				 Qt::Orientation orientation,
				 int role) const
{
	if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
		return {};

	if (column < _header.count())
		return _header.at(column);

	return {};
}

/** Provide the model with data. */
void KsViewModel::fill(KsDataStore *data)
{
	beginResetModel();

	_data = data->rows();
	_dataStore = data;
	_nRows = data->size();
	_streamColors = KsPlot::streamColorTable();

	_updateHeader();
	endResetModel();
}

/** @brief Select a row in the table.
 *
 * @param state: Identifier of the marker used to select the row.
 * @param row: Row index.
 */
void KsViewModel::selectRow(DualMarkerState state, int row)
{
	if (state == DualMarkerState::A) {
		_markA = row;
		_markB = KS_NO_ROW_SELECTED;
	} else {
		_markB = row;
		_markA = KS_NO_ROW_SELECTED;
	}
}

/** Reset the model. */
void KsViewModel::reset()
{
	beginResetModel();

	_data = nullptr;
	_dataStore = nullptr;
	_nRows = 0;

	endResetModel();
}

/** Update the color scheme used by the model. */
void KsViewModel::loadColors()
{
	beginResetModel();
	_streamColors = KsPlot::streamColorTable();
	endResetModel();
}

/** @brief Search the content of the table for a data satisfying an abstract
 *	   condition.
 *
 * @param column: The number of the column to search in.
 * @param searchText: The text to search for.
 * @param cond: Matching condition function.
 * @param matchList: Output location for a list containing the row indexes of
 *		     the cells satisfying the matching condition.
 *
 * @returns The number of cells satisfying the matching condition.
 */
size_t KsViewModel::search(int column,
			   const QString &searchText,
			   search_condition_func cond,
			   QList<size_t> *matchList)
{
	int nRows = rowCount({});
	QVariant item;

	for (int r = 0; r < nRows; ++r) {
		item = getValue(r, column);
		if (cond(searchText, item.toString())) {
			matchList->append(r);
		}
	}

	return matchList->count();
}

/** @brief Reimplements handler to return a flags that enables the item
 *	   (ItemIsEnabled) and allows it to be selecte.
 *
 * @param index: The index of the item.
 *
 * @returns Returns the item flags for the given index.
 */
Qt::ItemFlags KsViewModel::flags(const QModelIndex &index) const {
	if (!index.isValid())
	    return Qt::ItemIsEnabled;

	return QAbstractItemModel::flags(index) | Qt::ItemIsEditable;
}

/** Create a default (empty) KsFilterProxyModel object. */
KsGraphModel::KsGraphModel(QObject *parent)
: QAbstractTableModel(parent)
{
	ksmodel_init(&_histo);
}

/** Destroy KsFilterProxyModel object. */
KsGraphModel::~KsGraphModel()
{
	ksmodel_clear(&_histo);
}

/**
 * @brief Provide the Visualization model with data. Calculate the current
 *	  state of the model.
 */
void KsGraphModel::fill(KsDataStore *data)
{
	kshark_entry **entries = data->rows();
	size_t n = data->size();

	if (n == 0)
		return;

	beginResetModel();

	if (_histo.n_bins == 0)
		ksmodel_set_bining(&_histo,
				   KS_DEFAULT_NBUNS,
				   entries[0]->ts,
				   entries[n - 1]->ts);

	ksmodel_fill(&_histo, entries, n);

	endResetModel();
}

/**
 * @brief Shift the time-window of the model forward. Recalculate the current
 *	  state of the model.
 *
 * @param n: Number of bins to shift.
 */
void KsGraphModel::shiftForward(size_t n)
{
	beginResetModel();
	ksmodel_shift_forward(&_histo, n);
	endResetModel();
}

/**
 * @brief Shift the time-window of the model backward. Recalculate the current
 *	  state of the model.
 *
 * @param n: Number of bins to shift.
 */
void KsGraphModel::shiftBackward(size_t n)
{
	beginResetModel();
	ksmodel_shift_backward(&_histo, n);
	endResetModel();
}

/**
 * @brief Move the time-window of the model to a given location. Recalculate
 *	  the current state of the model.
 *
 * @param ts: position in time to be visualized.
 */
void KsGraphModel::jumpTo(size_t ts)
{
	const auto time = static_cast<int64_t>(ts);
	if (_histo.min < time && time < _histo.max)
		return;

	beginResetModel();
	ksmodel_jump_to(&_histo, ts);
	endResetModel();
}

/**
 * @brief Extend the time-window of the model. Recalculate the current state
 *	  of the model.
 *
 * @param r: Scale factor of the zoom-out.
 * @param mark: Focus point of the zoom-out.
 */
void KsGraphModel::zoomOut(double r, int mark)
{
	beginResetModel();
	ksmodel_zoom_out(&_histo, r, mark);
	endResetModel();
}

/**
 * @brief Shrink the time-window of the model. Recalculate the current state
 *	  of the model.
 *
 * @param r: Scale factor of the zoom-in.
 * @param mark: Focus point of the zoom-in.
 */
void KsGraphModel::zoomIn(double r, int mark)
{
	if (!ksmodel_can_zoom_in(&_histo))
		return;

	beginResetModel();
	ksmodel_zoom_in(&_histo, r, mark);
	endResetModel();
}

/** Quick zoom out. The entire data-set will be visualized. */
void KsGraphModel::quickZoomOut()
{
	beginResetModel();

	ksmodel_set_bining(&_histo,
			   _histo.n_bins,
			   _histo.data[0]->ts,
			   _histo.data[_histo.data_size - 1]->ts);

	ksmodel_fill(&_histo, _histo.data, _histo.data_size);

	endResetModel();
}

/**
 * @brief Quick zoom in to a state of the Visualization model which has the
 * given bin size. The actual value of the bin size may en up being slightly
 * different because of the fine tuning performed by the model.
 *
 * @param binSize: an approximate value for the new size of the bins.
 */
void KsGraphModel::quickZoomIn(uint64_t binSize)
{
	double range, r;

	range =  _histo.max - _histo.min;
	r = 1 - (binSize * _histo.n_bins) / range;
	zoomIn(r);
}

/** Reset the model. */
void KsGraphModel::reset()
{
	beginResetModel();
	ksmodel_clear(&_histo);
	endResetModel();
}

/** Update the model. Use this function if the data has changed. */
void KsGraphModel::update(KsDataStore *data)
{
	beginResetModel();
	if (data)
		ksmodel_fill(&_histo, data->rows(), data->size());
	endResetModel();
}
