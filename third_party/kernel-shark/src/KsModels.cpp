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
#include <array>
#include <bitset>
#include <cmath>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

KsFilterProxyModel::RowMap::RowMap(int sourceRows, int reserveHint)
{
	_wordCount = sourceRows / 64 + (sourceRows % 64 != 0);
	_sparseLimit = std::max(256, 2 * _wordCount + _wordCount / wordsPerBlock + 2);
	_sparse.reserve(std::min(reserveHint, _sparseLimit));
}

void KsFilterProxyModel::RowMap::_allocateBitmap()
{
	_words.fill(0, _wordCount);
	auto *words = _words.data();
	for (int row : std::as_const(_sparse))
		words[row / 64] |= quint64(1) << (row % 64);
	_sparse = {};
}

void KsFilterProxyModel::RowMap::append(int sourceRow)
{
	if (_words.isEmpty()) {
		if (_sparse.size() < _sparseLimit) {
			_sparse.push_back(sourceRow);
			return;
		}
		_allocateBitmap();
	}
	_words[sourceRow / 64] |= quint64(1) << (sourceRow % 64);
}

void KsFilterProxyModel::RowMap::appendWord(int word, quint64 bits)
{
	while (bits && _words.isEmpty()) {
		append(word * 64 + __builtin_ctzll(bits));
		bits &= bits - 1;
	}
	if (bits)
		_words[word] |= bits;
}

void KsFilterProxyModel::RowMap::appendAlignedRange(const RowMap &source, int first, int last, int offset)
{
	Q_ASSERT(first < last && offset % 64 == 0);
	if (source._words.isEmpty()) {
		source.forEach(first, last, [&](int row) { append(row + offset); });
		return;
	}
	first = std::max(0, first);
	last = std::min<int64_t>(last, int64_t(source._wordCount) * 64);
	if (first >= last)
		return;
	if (_words.isEmpty() && source.position(last, false) - source.position(first, false) > _sparseLimit - _sparse.size())
		_allocateBitmap();
	const int firstWord = first / 64, lastWord = (last - 1) / 64;
	const quint64 firstMask = ~quint64(0) << (first % 64);
	const quint64 lastMask = ~quint64(0) >> (63 - (last - 1) % 64);
	if (!_words.isEmpty()) {
		const auto *cached = source._words.constData() + firstWord;
		auto *target = _words.data() + (firstWord + offset / 64);
		const int final = lastWord - firstWord;
		target[0] |= cached[0] & firstMask & (final ? ~quint64(0) : lastMask);
		if (final) {
			std::copy(cached + 1, cached + final, target + 1);
			target[final] |= cached[final] & lastMask;
		}
		return;
	}
	for (int word = firstWord; word <= lastWord; ++word) {
		auto bits = source._words.at(word);
		if (word == firstWord)
			bits &= firstMask;
		if (word == lastWord)
			bits &= lastMask;
		appendWord(word + offset / 64, bits);
	}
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
	const int row = index.row();
	if (row < _rowsInScope.first || row >= _rowsInScope.second)
		return {};
	const int visible = _contiguous ? row - _rowsInScope.first :
			    _visibleRows.position(row - _rowMapOrigin, true) - _visibleInMap.first;
	return this->index(visible, index.column());
}

QModelIndex KsFilterProxyModel::index(int row, int column, const QModelIndex &parent) const
{
	return hasIndex(row, column, parent) ? createIndex(row, column) : QModelIndex{};
}

int KsFilterProxyModel::rowCount(const QModelIndex &parent) const
{
	if (parent.isValid() || !_source)
		return 0;
	return _contiguous ? _rowsInScope.second - _rowsInScope.first : _visibleInMap.second - _visibleInMap.first;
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

KsFilterProxyModel::TimelineScopeChange KsFilterProxyModel::updateTimelineScope(TimeRange range)
{
	setTimeFilter(range, true);
	const auto scope = _sourceRowScope();
	if (_rowsInScope == scope)
		return TimelineScopeChange::BoundsOnly;
	const auto [first, last] = scope;
	const int visible = rowCount();
	if (first == last) {
		if (visible)
			return TimelineScopeChange::Rows;
		_rowsInScope = scope;
		return TimelineScopeChange::Facets;
	}
	if (_contiguous && visible)
		return TimelineScopeChange::Rows;
	for (auto projection = _recentProjections.crbegin(); projection != _recentProjections.crend(); ++projection) {
		if (projection->window.first > first || projection->window.second < last ||
		    projection->cpu != _cpuFilter || projection->stream != _streamFilter ||
		    projection->task != _taskFilter || projection->eventTypes != _eventTypes)
			continue;
		const int origin = projection->window.first;
		const int begin = projection->rows.position(first - origin, false);
		const int end = projection->rows.position(last - origin, false);
		if (end - begin != visible || (visible &&
		    (origin + projection->rows.sourceRow(begin) != mapRowFromSource(0) ||
		     origin + projection->rows.sourceRow(end - 1) != mapRowFromSource(visible - 1))))
			return TimelineScopeChange::Rows;
		_rowsInScope = scope;
		_contiguous = false;
		_visibleRows = projection->rows;
		_rowMapOrigin = origin;
		_visibleInMap = {begin, end};
		return TimelineScopeChange::Facets;
	}
	if (visible && (mapRowFromSource(0) < first || mapRowFromSource(visible - 1) >= last))
		return TimelineScopeChange::Rows;
	const int leftEnd = std::min(last, _rowsInScope.first);
	const int rightStart = std::max(first, _rowsInScope.second);
	constexpr int edgeBudget = 64;
	if (std::max(0, leftEnd - first) + std::max(0, last - rightStart) > edgeBudget)
		return TimelineScopeChange::Rows;
	const auto addsMatch = [&](int begin, int end) {
		for (int row = begin; row < end; ++row) {
			const auto &entry = _source->entry(row);
			if ((_allNativeVisible || (entry.visible & KS_TEXT_VIEW_FILTER_MASK)) &&
			    acceptsCpu(entry) && acceptsStream(entry) && acceptsTask(entry) && acceptsEventType(entry))
				return true;
		}
		return false;
	};
	if (addsMatch(first, leftEnd) || addsMatch(rightStart, last))
		return TimelineScopeChange::Rows;
	_rowsInScope = scope;
	_contiguous = false;
	return TimelineScopeChange::Facets;
}

bool KsFilterProxyModel::slideTimelineRows()
{
	constexpr int maxChangedRows = 512;
	if (!_followTimeline || !rowCount())
		return false;
	const auto scope = _sourceRowScope();
	if (std::max(scope.first, _rowsInScope.first) >= std::min(scope.second, _rowsInScope.second))
		return false;

	const RowProjection *covering = nullptr;
	std::optional<RowProjection> extended;
	auto previous = _rowsInScope, next = scope;
	if (!_contiguous) {
		const int firstRequired = std::min(scope.first, _rowsInScope.first);
		const int lastRequired = std::max(scope.second, _rowsInScope.second);
		const auto found = std::find_if(_recentProjections.crbegin(), _recentProjections.crend(), [&](const auto &projection) {
			return projection.window.first <= firstRequired && projection.window.second >= lastRequired &&
			       projection.cpu == _cpuFilter && projection.stream == _streamFilter &&
			       projection.task == _taskFilter && projection.eventTypes == _eventTypes;
		});
		if (found != _recentProjections.crend()) {
			covering = &*found;
		} else {
			constexpr int maxCopySpan = 2 * 1024 * 1024;
			if (lastRequired - firstRequired > maxCopySpan ||
			    qAbs(int64_t(scope.first) - _rowsInScope.first) +
			    qAbs(int64_t(scope.second) - _rowsInScope.second) > maxChangedRows)
				return false;

			const int padding = std::min((lastRequired - firstRequired) / 32, 4096);
			const int firstPadded = std::max(0, firstRequired - padding);
			const int last = lastRequired + std::min(padding, _source->rowCount({}) - lastRequired);
			const int first = firstPadded - firstPadded % 64;
			constexpr int maxUnalignedRows = 8192;
			const RowMap *cachedRows = &_visibleRows;
			int cachedOrigin = _rowMapOrigin;
			int reuseFirst = _rowsInScope.first, reuseLast = _rowsInScope.second;
			for (const auto &cached : std::as_const(_recentProjections)) {
				if (cached.window.first > _rowsInScope.first || cached.window.second < _rowsInScope.second ||
				    cached.cpu != _cpuFilter || cached.stream != _streamFilter || cached.task != _taskFilter ||
				    cached.eventTypes != _eventTypes)
					continue;
				const int begin = std::max(first, cached.window.first);
				const int end = std::min(last, cached.window.second);
				if (end - begin <= reuseLast - reuseFirst ||
				    ((cached.window.first - first) % 64 && end - begin > maxUnalignedRows))
					continue;
				cachedRows = &cached.rows;
				cachedOrigin = cached.window.first;
				reuseFirst = begin;
				reuseLast = end;
			}
			const int offset = cachedOrigin - first;
			if (offset % 64 && reuseLast - reuseFirst > maxUnalignedRows)
				return false;

			RowMap rows(last - first, rowCount());
			const auto addEdge = [&](int begin, int end) {
				for (int row = begin; row < end; ++row) {
					const auto &entry = _source->entry(row);
					if ((_allNativeVisible || (entry.visible & KS_TEXT_VIEW_FILTER_MASK)) &&
					    acceptsCpu(entry) && acceptsStream(entry) && acceptsTask(entry) && acceptsEventType(entry))
						rows.append(row - first);
				}
			};
			addEdge(first, reuseFirst);
			if (offset % 64)
				cachedRows->forEach(reuseFirst - cachedOrigin, reuseLast - cachedOrigin,
						   [&](int row) { rows.append(row + offset); });
			else
				rows.appendAlignedRange(*cachedRows, reuseFirst - cachedOrigin, reuseLast - cachedOrigin, offset);
			addEdge(reuseLast, last);
			rows.buildIndex();
			extended = RowProjection{_cpuFilter, _streamFilter, _taskFilter, _eventTypes,
						 {first, last}, std::move(rows)};
			covering = &*extended;
		}
		const auto position = [&](int row) { return covering->rows.position(row - covering->window.first, false); };
		previous = {position(_rowsInScope.first), position(_rowsInScope.second)};
		next = {position(scope.first), position(scope.second)};
		if (previous.second - previous.first != rowCount())
			return false;
	}
	const auto [first, last] = next;
	const auto [oldFirst, oldLast] = previous;
	if (std::max(first, oldFirst) >= std::min(last, oldLast) ||
	    qAbs(int64_t(first) - oldFirst) + qAbs(int64_t(last) - oldLast) > maxChangedRows)
		return false;

	if (covering) {
		_visibleRows = covering->rows;
		_rowMapOrigin = covering->window.first;
		_visibleInMap = previous;
	}
	auto &positions = _contiguous ? _rowsInScope : _visibleInMap;
	if (first > oldFirst) {
		beginRemoveRows({}, 0, first - oldFirst - 1);
		positions.first = first;
		_rowsInScope.first = scope.first;
		endRemoveRows();
	}
	if (last < oldLast) {
		beginRemoveRows({}, last - positions.first, rowCount() - 1);
		positions.second = last;
		_rowsInScope.second = scope.second;
		endRemoveRows();
	}
	if (first < oldFirst) {
		beginInsertRows({}, 0, oldFirst - first - 1);
		positions.first = first;
		_rowsInScope.first = scope.first;
		endInsertRows();
	}
	if (last > oldLast) {
		beginInsertRows({}, rowCount(), last - first - 1);
		positions.second = last;
		_rowsInScope.second = scope.second;
		endInsertRows();
	}
	_rowsInScope = scope;
	if (extended)
		_rememberProjection(extended->window);
	return true;
}

int KsFilterProxyModel::scanAvailableCpus(int offset, int batchSize, QBitArray &missing, int &remaining) const
{
	if (!remaining || (_taskFilter && _streamFilter >= 0 && _taskFilter->first != _streamFilter))
		return -1;
	const auto [first, last] = _rowsInScope;
	const int start = first + offset, end = start + std::min(batchSize, last - start);
	_scanAvailableCpus({start, end}, missing, remaining);
	return end == last || !remaining ? -1 : end - first;
}

std::optional<QBitArray> KsFilterProxyModel::nearbyMissingCpus(TimeRange previous, const QBitArray &candidates,
							   const QBitArray &absent) const
{
	constexpr int minWindow = 8192, edgeBudget = 4096, confirmationBudget = 2048;
	const auto [first, last] = _rowsInScope;
	if (last - first < minWindow || absent.size() != candidates.size() || !absent.count(true))
		return std::nullopt;
	const auto [oldFirst, oldLast] = _sourceRowScope(previous);
	const int overlapFirst = std::max(first, oldFirst), overlapLast = std::min(last, oldLast);
	const int addedRows = (overlapFirst - first) + (last - overlapLast);
	if (overlapFirst >= overlapLast || addedRows > edgeBudget)
		return std::nullopt;

	auto confirmPresent = candidates & ~absent;
	int unconfirmed = confirmPresent.count(true);
	_scanAvailableCpus({first, first + confirmationBudget}, confirmPresent, unconfirmed);
	if (unconfirmed)
		return std::nullopt;

	auto missing = absent;
	int remaining = missing.count(true);
	_scanAvailableCpus({first, overlapFirst}, missing, remaining);
	_scanAvailableCpus({overlapLast, last}, missing, remaining);
	return missing;
}

void KsFilterProxyModel::_scanAvailableCpus(QPair<int, int> scope, QBitArray &missing, int &remaining) const
{
	const auto [start, end] = scope;
	if (start >= end || !remaining || (_taskFilter && _streamFilter >= 0 && _taskFilter->first != _streamFilter))
		return;
	const auto *keys = _source->eventFilterKeys();
	const auto markCpu = [&](int cpu) {
		if (cpu >= 0 && cpu < missing.size() && missing.testBit(cpu)) {
			missing.clearBit(cpu);
			--remaining;
		}
	};
	if (_cpuFilter < 0 && !_contiguous) {
		_visibleRows.forEach(start - _rowMapOrigin, end - _rowMapOrigin, [&](int mapped) {
			const int row = _rowMapOrigin + mapped;
			markCpu(keys ? int(keys[row] >> KsDataStore::EventFilterCpuShift) : _source->entry(row).cpu);
		});
	} else {
		const int stream = _taskFilter ? _taskFilter->first : _streamFilter;
		for (int row = start; row < end && remaining; ++row) {
			if (keys) {
				const auto packed = keys[row];
				const int cpu = packed >> KsDataStore::EventFilterCpuShift;
				const auto type = packed & KsDataStore::EventFilterTypeMask;
				if (cpu >= missing.size() || !missing.testBit(cpu) ||
				    (stream >= 0 && (type >> 16) != quint32(stream)) ||
				    (!_eventTypes.isEmpty() && (_eventTypes.size() == 1 ? type != _singleEventType : !_eventTypes.contains(type))))
					continue;
				if (!_allNativeVisible || _taskFilter) {
					const auto &entry = _source->entry(row);
					if (!(_allNativeVisible || (entry.visible & KS_TEXT_VIEW_FILTER_MASK)) ||
					    (_taskFilter && originalPid(entry) != _taskFilter->second))
						continue;
				}
				markCpu(cpu);
			} else {
				const auto &entry = _source->entry(row);
				if ((_allNativeVisible || (entry.visible & KS_TEXT_VIEW_FILTER_MASK)) &&
				    acceptsStream(entry) && acceptsTask(entry) && acceptsEventType(entry))
					markCpu(entry.cpu);
			}
		}
	}
}

int KsFilterProxyModel::countEventTypes(int offset, int batchSize, const QHash<quint32, int> &byKey,
				       QVector<int> &counts) const
{
	return _countEventTypesInScope(_rowsInScope, offset, batchSize, byKey, counts, 1, true);
}

bool KsFilterProxyModel::adjustEventTypeCounts(TimeRange previous, TimeRange next,
					      const QHash<quint32, int> &byKey, QVector<int> &counts) const
{
	const auto [oldFirst, oldLast] = _sourceRowScope(previous);
	const auto [newFirst, newLast] = _sourceRowScope(next);
	if (oldFirst == newFirst && oldLast == newLast)
		return true;
	const int sharedFirst = std::max(oldFirst, newFirst);
	const int sharedLast = std::min(oldLast, newLast);
	constexpr int edgeBudget = 4096;
	if (sharedFirst >= sharedLast)
		return false;
	const int edgeRows = (sharedFirst - std::min(oldFirst, newFirst)) + (std::max(oldLast, newLast) - sharedLast);
	if (edgeRows > edgeBudget || edgeRows >= newLast - newFirst)
		return false;
	const auto adjust = [&](int first, int last, int delta) {
		if (first < last)
			_countEventTypesInScope({first, last}, 0, last - first, byKey, counts, delta, false);
	};
	adjust(oldFirst, sharedFirst, -1);
	adjust(sharedLast, oldLast, -1);
	adjust(newFirst, sharedFirst, 1);
	adjust(sharedLast, newLast, 1);
	return true;
}

int KsFilterProxyModel::_countEventTypesInScope(QPair<int, int> scope, int offset, int batchSize,
					       const QHash<quint32, int> &byKey, QVector<int> &counts,
					       int adjustment, bool useProjection) const
{
	if (_taskFilter && _streamFilter >= 0 && _taskFilter->first != _streamFilter)
		return -1;
	const auto [first, last] = scope;
	const int start = first + offset;
	const auto *keys = _source->eventFilterKeys();
	struct CachedIndex {
		quint32 key = 0;
		int index = -1;
	};
	std::array<CachedIndex, 16> cache;
	auto *totals = counts.data();
	const auto count = [&](quint32 eventKey) {
		auto &cached = cache[(eventKey ^ (eventKey >> 16)) & (cache.size() - 1)];
		if (cached.key != eventKey || cached.index < 0)
			cached = {eventKey, byKey.value(eventKey)};
		if (cached.index > 0)
			totals[cached.index] += adjustment;
	};
	const RowMap *projection = nullptr;
	int origin = _rowMapOrigin;
	if (useProjection && _eventTypes.isEmpty() && !_contiguous) {
		projection = &_visibleRows;
	} else if (useProjection && !_eventTypes.isEmpty()) {
		for (auto candidate = _recentProjections.crbegin(); candidate != _recentProjections.crend(); ++candidate) {
			if (candidate->eventTypes.isEmpty() && candidate->cpu == _cpuFilter &&
			    candidate->stream == _streamFilter && candidate->task == _taskFilter &&
			    candidate->window.first <= first && candidate->window.second >= last) {
				projection = &candidate->rows;
				origin = candidate->window.first;
				break;
			}
		}
	}
	if (projection) {
		const int firstRank = projection->position(first - origin, false);
		const int limit = projection->position(last - origin, false);
		if (limit - firstRank <= (last - first) / 4) {
			const int begin = offset ? projection->position(start - origin, false) : firstRank;
			const int end = begin + std::min(batchSize, limit - begin);
			const int stop = end == limit ? last : origin + projection->sourceRow(end);
			projection->forEach(start - origin, stop - origin, [&](int mapped) {
				const int row = origin + mapped;
				count(keys ? keys[row] & KsDataStore::EventFilterTypeMask : KsDataStore::eventKey(_source->entry(row)));
			});
			totals[0] += end - begin;
			return end == limit ? -1 : stop - first;
		}
	}
	const int end = start + std::min(batchSize, last - start);
	const int stream = _taskFilter ? _taskFilter->first : _streamFilter;
	int matched = 0;
	for (int row = start; row < end; ++row) {
		quint32 eventKey;
		if (keys) {
			const auto packed = keys[row];
			eventKey = packed & KsDataStore::EventFilterTypeMask;
			if ((_cpuFilter >= 0 && (packed >> KsDataStore::EventFilterCpuShift) != quint32(_cpuFilter)) ||
			    (stream >= 0 && (eventKey >> 16) != quint32(stream)))
				continue;
			if (!_allNativeVisible || _taskFilter) {
				const auto &entry = _source->entry(row);
				if (!(_allNativeVisible || (entry.visible & KS_TEXT_VIEW_FILTER_MASK)) ||
				    (_taskFilter && originalPid(entry) != _taskFilter->second))
					continue;
			}
		} else {
			const auto &entry = _source->entry(row);
			if (!(_allNativeVisible || (entry.visible & KS_TEXT_VIEW_FILTER_MASK)) ||
			    !acceptsCpu(entry) || !acceptsStream(entry) || !acceptsTask(entry))
				continue;
			eventKey = KsDataStore::eventKey(entry);
		}
		count(eventKey);
		++matched;
	}
	totals[0] += adjustment * matched;
	return end == last ? -1 : end - first;
}

bool KsFilterProxyModel::taskPickerHasFilters() const
{
	return !_allNativeVisible || _cpuFilter >= 0 || !_eventTypes.isEmpty() ||
	       (_timeFilter && _source->rowsBetween(_timeFilter->first, _timeFilter->second) !=
			       qMakePair(0, _source->rowCount({})));
}

int KsFilterProxyModel::scanTaskKeys(int offset, int batchSize, bool matching, QSet<TaskKey> &tasks,
				     QVector<TaskKey> *discovered) const
{
	const auto [first, last] = matching ? _rowsInScope :
		(_streamFilter >= 0 ? _source->rowsInStream(_streamFilter) : qMakePair(0, _source->rowCount({})));
	const auto collect = [&](const kshark_entry &entry) {
		if (entry.event_id >= 0 && entry.stream_id >= 0) {
			const int pid = originalPid(entry);
			if (pid >= 0) {
				const TaskKey key{entry.stream_id, pid};
				const int previousSize = tasks.size();
				tasks.insert(key);
				if (discovered && tasks.size() != previousSize)
					discovered->append(key);
			}
		}
	};
	const int visible = _visibleInMap.second - _visibleInMap.first;
	if (matching && !_taskFilter && !_contiguous && visible <= (last - first) / 4) {
		const int end = offset + std::min(batchSize, visible - offset);
		for (int row = offset; row < end; ++row)
			collect(_source->entry(mapRowFromSource(row)));
		return end == visible ? -1 : end;
	}
	const int start = first + offset;
	const int end = start + std::min(batchSize, last - start);
	const auto *keys = matching ? _source->eventFilterKeys() : nullptr;
	for (int row = start; row < end; ++row) {
		if (keys) {
			const auto packed = keys[row];
			const auto type = packed & KsDataStore::EventFilterTypeMask;
			if ((_cpuFilter >= 0 && (packed >> KsDataStore::EventFilterCpuShift) != quint32(_cpuFilter)) ||
			    (_streamFilter >= 0 && (type >> 16) != quint32(_streamFilter)) ||
			    (!_eventTypes.isEmpty() && (_eventTypes.size() == 1 ? type != _singleEventType : !_eventTypes.contains(type))))
				continue;
		}
		const auto &entry = _source->entry(row);
		if ((!keys && !acceptsStream(entry)) ||
		    (matching && ((!_allNativeVisible && !(entry.visible & KS_TEXT_VIEW_FILTER_MASK)) ||
		                  (!keys && (!acceptsCpu(entry) || !acceptsEventType(entry))))))
			continue;
		collect(entry);
	}
	return end == last ? -1 : end - first;
}

int KsFilterProxyModel::scanEventMatch(int &row, int limit, int step, int batchSize) const
{
	if (row == limit)
		return -1;
	const bool forward = step > 0;
	const RowProjection *covered = nullptr;
	int boundary = row;
	for (const auto &projection : _recentProjections) {
		if (row < projection.window.first || row >= projection.window.second ||
		    projection.cpu != _cpuFilter || projection.stream != _streamFilter ||
		    projection.task != _taskFilter || projection.eventTypes != _eventTypes)
			continue;
		const int end = forward ? std::min(limit, projection.window.second) :
					  std::max(limit, projection.window.first - 1);
		if (forward ? end > boundary : end < boundary) {
			covered = &projection;
			boundary = end;
		}
	}
	if (covered) {
		const int origin = covered->window.first;
		const int index = forward ? covered->rows.position(row - origin, false) :
					    covered->rows.position(row - origin + 1, false) - 1;
		if (index >= 0 && index < covered->rows.size()) {
			const int match = origin + covered->rows.sourceRow(index);
			if (forward ? match < boundary : match > boundary)
				return match;
		}
		row = boundary;
		return -1;
	}

	const int stop = row + step * std::min(batchSize, std::abs(limit - row));
	for (; row != stop; row += step) {
		const auto &entry = _source->entry(row);
		if ((entry.visible & KS_TEXT_VIEW_FILTER_MASK) && acceptsStream(entry) &&
		    acceptsCpu(entry) && acceptsEventType(entry) && acceptsTask(entry))
			return row;
	}
	return -1;
}

QPair<int, int> KsFilterProxyModel::_sourceRowScope() const
{
	return _sourceRowScope(_timeFilter);
}

QPair<int, int> KsFilterProxyModel::_sourceRowScope(std::optional<TimeRange> time) const
{
	auto scope = time ? _source->rowsBetween(time->first, time->second) : qMakePair(0, _source->rowCount({}));
	if (_streamFilter >= 0) {
		const auto [streamFirst, streamLast] = _source->rowsInStream(_streamFilter);
		scope.first = std::clamp(streamFirst, scope.first, scope.second);
		scope.second = std::clamp(streamLast, scope.first, scope.second);
	}
	return scope;
}

void KsFilterProxyModel::_rebuildRows(bool nativeChanged)
{
	if (nativeChanged) {
		_allNativeVisible = _source->allTextRowsVisible();
		_recentProjections.clear();
		_projectionBytes = 0;
	}
	_rowsInScope = _sourceRowScope();
	const auto [first, last] = _rowsInScope;
	const int scopeCount = last - first;
	_rowMapOrigin = first;
	_visibleInMap = {0, 0};
	_contiguous = !scopeCount || (_allNativeVisible && _cpuFilter < 0 && _streamFilter < 0 && !_taskFilter && _eventTypes.isEmpty());
	if (_contiguous) {
		_visibleRows = {};
		return;
	}
	const int taskStream = _taskFilter ? _taskFilter->first : -1;
	const int effectiveStream = _streamFilter >= 0 ? _streamFilter : taskStream;
	if ((_streamFilter >= 0 && taskStream >= 0 && _streamFilter != taskStream) ||
	    (effectiveStream >= 0 && _eventTypes.size() == 1 && (_singleEventType >> 16) != quint32(effectiveStream))) {
		_visibleRows = {};
		return;
	}

	const RowProjection *candidate = nullptr;
	int candidateRows = scopeCount;
	int reusable = -1;
	int reusableSpan = std::numeric_limits<int>::max();
	for (int index = 0; index < _recentProjections.size(); ++index) {
		const auto &projection = _recentProjections.at(index);
		if (projection.window.first > first || projection.window.second < last)
			continue;
		const bool sameCpu = projection.cpu == _cpuFilter;
		const bool sameStream = projection.stream == _streamFilter;
		const bool sameTask = projection.task == _taskFilter;
		const bool sameTypes = projection.eventTypes == _eventTypes;
		if (sameCpu && sameStream && sameTask && sameTypes) {
			const int span = projection.window.second - projection.window.first;
			if (span <= reusableSpan) {
				reusable = index;
				reusableSpan = span;
			}
			if (span == scopeCount)
				break;
		}
		if ((sameCpu || projection.cpu < 0) && (sameStream || projection.stream < 0) &&
		    (sameTask || !projection.task) && (sameTypes || projection.eventTypes.isEmpty())) {
			const bool sameWindow = projection.window == _rowsInScope;
			const int origin = projection.window.first;
			const int matching = sameWindow ? projection.rows.size() :
				projection.rows.position(last - origin, false) - projection.rows.position(first - origin, false);
			if ((sameWindow || matching <= scopeCount / 2) && (!candidate || matching < candidateRows)) {
				candidate = &projection;
				candidateRows = matching;
			}
		}
	}
	if (reusable >= 0) {
		const auto &projection = _recentProjections.at(reusable);
		_visibleRows = projection.rows;
		_rowMapOrigin = projection.window.first;
		_visibleInMap = reusableSpan == scopeCount ? qMakePair(0, _visibleRows.size()) :
				qMakePair(_visibleRows.position(first - _rowMapOrigin, false),
					  _visibleRows.position(last - _rowMapOrigin, false));
		_recentProjections.move(reusable, _recentProjections.size() - 1);
		return;
	}
	int scanFirst = first, scanLast = last;
	const RowProjection *overlap = nullptr;
	int overlapFirst = 0, overlapLast = 0;
	const bool taskOnly = _taskFilter && _cpuFilter < 0 && _streamFilter < 0 && _eventTypes.isEmpty();
	const bool padScope = (_followTimeline && scopeCount >= 8192) || (taskOnly && scopeCount >= 262144);
	if (!candidate && _timeFilter && padScope) {
		const auto bounds = effectiveStream < 0 ? qMakePair(0, _source->rowCount({})) :
							  _source->rowsInStream(effectiveStream);
		const int padding = std::min(scopeCount / 32, 16384);
		scanFirst -= std::clamp(first - bounds.first, 0, padding);
		scanLast += std::clamp(bounds.second - last, 0, padding);
		if (_followTimeline) {
			scanFirst -= scanFirst % 64;
			int bestSpan = (scanLast - scanFirst) - (scanLast - scanFirst) / 4;
			for (auto cached = _recentProjections.crbegin(); cached != _recentProjections.crend(); ++cached) {
				if (cached->cpu != _cpuFilter || cached->stream != _streamFilter || cached->task != _taskFilter ||
				    cached->eventTypes != _eventTypes || (cached->window.first - scanFirst) % 64 != 0)
					continue;
				const int begin = std::max(scanFirst, cached->window.first);
				const int end = std::min(scanLast, cached->window.second);
				if (end - begin <= bestSpan)
					continue;
				overlap = &*cached;
				overlapFirst = begin;
				overlapLast = end;
				bestSpan = end - begin;
			}
		}
	}
	const int count = scanLast - scanFirst;

	const auto *keys = _source->eventFilterKeys();
	constexpr auto typeMask = KsDataStore::EventFilterTypeMask;
	std::array<quint32, 4> compactTypes{};
	int compactTypeCount = 0;
	if (keys && !_eventTypes.isEmpty()) {
		for (quint32 key : _eventTypes) {
			if (key > typeMask || (effectiveStream >= 0 && (key >> 16) != quint32(effectiveStream)))
				continue;
			if (compactTypeCount < int(compactTypes.size()))
				compactTypes[compactTypeCount] = key;
			if (++compactTypeCount > int(compactTypes.size()))
				break;
		}
		if (!compactTypeCount) {
			_visibleRows = {};
			return;
		}
	}
	const bool simplePackedTypes =
#if defined(__SSE2__)
		_eventTypes.isEmpty() ||
#endif
		(compactTypeCount > 0 && compactTypeCount <= int(compactTypes.size()));
	const bool batchPackedKeys = keys && simplePackedTypes && count >= 4096 && _allNativeVisible && !_taskFilter;
	if (batchPackedKeys && candidate && candidateRows > count / 4)
		candidate = nullptr;
	RowMap rows(count, candidate ? candidateRows / 2 : std::min(count / 4, 262144));
	const auto scanCandidate = [&](auto visit) {
		const int origin = candidate->window.first;
		candidate->rows.forEach(first - origin, last - origin, [&](int offset) { visit(origin + offset); });
	};
	const auto scanUncovered = [&](auto scan) {
		if (!overlap) {
			scan(scanFirst, scanLast);
			return;
		}
		scan(scanFirst, overlapFirst);
		const int origin = overlap->window.first;
		rows.appendAlignedRange(overlap->rows, overlapFirst - origin, overlapLast - origin, origin - scanFirst);
		scan(overlapLast, scanLast);
	};
	if (keys && (_cpuFilter >= 0 || _streamFilter >= 0 || !_eventTypes.isEmpty())) {
		const bool checkCpu = _cpuFilter >= 0 && (!candidate || candidate->cpu != _cpuFilter);
		const bool checkStream = effectiveStream >= 0 && (!candidate || candidate->stream != effectiveStream);
		const bool checkType = !_eventTypes.isEmpty() && (!candidate || candidate->eventTypes.isEmpty());
		const bool checkTask = _taskFilter && (!candidate || candidate->task != _taskFilter);
		const bool checkVisibility = !candidate && !_allNativeVisible;
		constexpr auto cpuShift = KsDataStore::EventFilterCpuShift;
		constexpr quint32 streamMask = typeMask & ~quint32(0xffff);
		const bool singleType = checkType && compactTypeCount == 1;
		const quint32 mask = (checkCpu ? ~typeMask : 0) | (singleType ? typeMask : 0) | (checkStream ? streamMask : 0);
		const quint32 match = (checkCpu ? quint32(_cpuFilter) << cpuShift : 0) |
				      (singleType ? compactTypes[0] : 0) | (checkStream ? quint32(effectiveStream) << 16 : 0);
		const auto scanPacked = [&](auto accepts) {
			const auto scanRows = [&](auto acceptsRow) {
				const auto append = [&](int sourceRow) {
					if (accepts(keys[sourceRow]) && acceptsRow(sourceRow))
						rows.append(sourceRow - scanFirst);
				};
				if (candidate)
					scanCandidate(append);
				else
					scanUncovered([&](int begin, int end) {
						for (int row = begin; row < end; ++row)
							append(row);
					});
			};
			if (checkTask) {
				const int pid = _taskFilter->second;
				scanRows([&](int row) {
					const auto &entry = _source->entry(row);
					return (!checkVisibility || (entry.visible & KS_TEXT_VIEW_FILTER_MASK)) && originalPid(entry) == pid;
				});
			} else if (checkVisibility) {
				scanRows([&](int row) { return _source->entry(row).visible & KS_TEXT_VIEW_FILTER_MASK; });
			} else {
				scanRows([](int) { return true; });
			}
		};
		const auto scanWords = [&](quint32 mask, auto... matches) {
			const auto *packed = keys + scanFirst;
			const auto accepts = [=](quint32 key) {
				const quint32 masked = key & mask;
				return ((masked == matches) | ...);
			};
#if defined(__SSE2__)
			const auto mask4 = _mm_set1_epi32(mask);
			const __m128i matches4[] = {_mm_set1_epi32(matches)...};
#endif
			const auto scan = [&](int begin, int end) {
				int offset = begin - scanFirst;
				const int limit = end - scanFirst;
				for (; offset < limit && offset % 64; ++offset)
					if (accepts(packed[offset]))
						rows.append(offset);
				for (; offset <= limit - 64; offset += 64) {
					quint64 bits = 0;
#if defined(__SSE2__)
					for (int lane = 0; lane < 64; lane += 4) {
						const auto keys4 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(packed + offset + lane));
						const auto masked = _mm_and_si128(keys4, mask4);
						auto matching = _mm_cmpeq_epi32(masked, matches4[0]);
						for (size_t index = 1; index < sizeof...(matches); ++index)
							matching = _mm_or_si128(matching, _mm_cmpeq_epi32(masked, matches4[index]));
						bits |= quint64(_mm_movemask_ps(_mm_castsi128_ps(matching))) << lane;
					}
#else
					for (int lane = 0; lane < 64; ++lane)
						bits |= quint64(accepts(packed[offset + lane])) << lane;
#endif
					rows.appendWord(offset / 64, bits);
				}
				for (; offset < limit; ++offset)
					if (accepts(packed[offset]))
						rows.append(offset);
			};
			scanUncovered(scan);
		};
		const auto scanTypes = [&](auto... types) {
			const quint32 typeBits = mask | typeMask;
			if (batchPackedKeys && !candidate) {
				scanWords(typeBits, (match | types)...);
			} else {
				scanPacked([=](quint32 key) {
					const auto masked = key & typeBits;
					return ((masked == (match | types)) | ...);
				});
			}
		};
		if (!checkType || singleType) {
			const auto accepts = [mask, match](quint32 key) { return (key & mask) == match; };
			if (batchPackedKeys && !candidate)
				scanWords(mask, match);
			else
				scanPacked(accepts);
		} else if (compactTypeCount == 2) {
			scanTypes(compactTypes[0], compactTypes[1]);
		} else if (compactTypeCount == 3) {
			scanTypes(compactTypes[0], compactTypes[1], compactTypes[2]);
		} else if (compactTypeCount == 4) {
			scanTypes(compactTypes[0], compactTypes[1], compactTypes[2], compactTypes[3]);
		} else {
			constexpr auto missingType = std::numeric_limits<quint32>::max();
			std::array<quint32, 256> typeByStream;
			typeByStream.fill(missingType);
			const auto streamOf = [streamMask](quint32 key) { return (key & streamMask) >> 16; };
			const bool simple = std::all_of(_eventTypes.cbegin(), _eventTypes.cend(), [&](quint32 key) {
				auto &slot = typeByStream[streamOf(key)];
				if (slot != missingType || key > typeMask)
					return false;
				slot = key;
				return true;
			});
			if (simple) {
				scanPacked([&](quint32 key) {
					return (key & mask) == match && typeByStream[streamOf(key)] == (key & typeMask);
				});
			} else {
				using TypeBits = std::bitset<1u << 16>;
				std::array<std::unique_ptr<TypeBits>, 256> selectedTypes;
				const auto buildTypeBits = [&] {
					if ((candidate ? candidateRows : count) < 4096)
						return false;
					for (const quint32 key : _eventTypes) {
						const quint32 stream = streamOf(key);
						if (key > typeMask || (effectiveStream >= 0 && stream != quint32(effectiveStream)))
							continue;
						auto &bits = selectedTypes[stream];
						if (!bits) {
							bits.reset(new (std::nothrow) TypeBits{});
							if (!bits)
								return false;
						}
						bits->set(quint16(key));
					}
					return true;
				};
				if (buildTypeBits()) {
					scanPacked([&](quint32 key) {
						const TypeBits *bits = selectedTypes[streamOf(key)].get();
						return (key & mask) == match && bits && (*bits)[quint16(key)];
					});
				} else {
					scanPacked([&](quint32 key) { return (key & mask) == match && _eventTypes.contains(key & typeMask); });
				}
			}
		}
	} else if (candidate) {
		const bool checkCpu = candidate->cpu != _cpuFilter;
		const bool checkStream = candidate->stream != _streamFilter;
		const bool checkTask = candidate->task != _taskFilter;
		const bool checkTypes = candidate->eventTypes != _eventTypes;
		scanCandidate([&](int row) {
			const auto &entry = _source->entry(row);
			if ((!checkCpu || acceptsCpu(entry)) && (!checkStream || acceptsStream(entry)) &&
			    (!checkTypes || acceptsEventType(entry)) && (!checkTask || acceptsTask(entry)))
				rows.append(row - first);
		});
	} else if (_allNativeVisible && _cpuFilter < 0 && _streamFilter < 0 && !_taskFilter && _eventTypes.size() == 1) {
		const auto key = _singleEventType;
		scanUncovered([&](int begin, int end) {
			for (int row = begin; row < end; ++row)
				if (KsDataStore::eventKey(_source->entry(row)) == key)
					rows.append(row - scanFirst);
		});
	} else {
		scanUncovered([&](int begin, int end) {
			for (int row = begin; row < end; ++row) {
				const auto &entry = _source->entry(row);
				if ((_allNativeVisible || (entry.visible & KS_TEXT_VIEW_FILTER_MASK)) &&
				    acceptsCpu(entry) && acceptsStream(entry) && acceptsEventType(entry) && acceptsTask(entry))
					rows.append(row - scanFirst);
			}
		});
	}
	rows.buildIndex();
	_visibleRows = std::move(rows);
	_rowMapOrigin = scanFirst;
	_visibleInMap = {scanFirst == first ? 0 : _visibleRows.position(first - scanFirst, false),
			 scanLast == last ? _visibleRows.size() : _visibleRows.position(last - scanFirst, false)};
	_rememberProjection({scanFirst, scanLast});
}

void KsFilterProxyModel::_rememberProjection(QPair<int, int> window)
{
	constexpr int maxProjections = 6;
	constexpr size_t byteLimit = 16 * 1024 * 1024;
	RowProjection projection{_cpuFilter, _streamFilter, _taskFilter, _eventTypes, window, _visibleRows};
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
	return _contiguous ? _rowsInScope.first + row :
	       _rowMapOrigin + _visibleRows.sourceRow(row + _visibleInMap.first);
}

int KsFilterProxyModel::visibleRowLowerBound(int original) const
{
	const int offset = _contiguous ? original - _rowsInScope.first :
			   _visibleRows.position(original - _rowMapOrigin, false) - _visibleInMap.first;
	return std::clamp(offset, 0, rowCount());
}

int KsFilterProxyModel::nearestVisibleRow(int original) const
{
	return std::min(visibleRowLowerBound(original), rowCount() - 1);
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

QPair<int, int> KsViewModel::rowsBetween(int64_t first, int64_t last) const
{
	if (!_nRows)
		return {0, 0};
	const auto begin = std::lower_bound(_data, _data + _nRows, first,
		[](const kshark_entry *entry, int64_t time) { return entry->ts < time; });
	const auto end = std::upper_bound(begin, _data + _nRows, last,
		[](int64_t time, const kshark_entry *entry) { return time < entry->ts; });
	return {begin - _data, end - _data};
}

QPair<int, int> KsViewModel::rowsInStream(int stream) const
{
	if (!_dataStore)
		return {};
	const auto [first, last] = _dataStore->eventStreamRows(stream);
	return {static_cast<int>(first), static_cast<int>(last)};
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

QString KsViewModel::boundedInfoPreview(const QString &text)
{
	constexpr int maxChars = 512;
	if (text.size() <= maxChars)
		return text;
	const int length = maxChars - int(text.at(maxChars - 1).isHighSurrogate());
	return text.left(length) + QChar(0x2026);
}

/**
 * Get the data stored under the given role for the item referred to by
 * the index. This is an implementation of the pure virtual method of the
 * abstract model class.
 */
QVariant KsViewModel::data(const QModelIndex &index, int role) const
{
	if (!index.isValid())
		return {};

	const int column = index.column() + _singleStream;
	const bool infoPreview = role == InfoPreviewRole && column == TRACE_VIEW_COL_INFO;
	if (infoPreview || role == Qt::DisplayRole || (role == Qt::ToolTipRole && column == TRACE_VIEW_COL_EVENT)) {
		const auto row = index.row();
		const bool identityColumn = column == TRACE_VIEW_COL_COMM || column == TRACE_VIEW_COL_PID || column == TRACE_VIEW_COL_EVENT;
		const bool decode = column == TRACE_VIEW_COL_INFO || column == TRACE_VIEW_COL_AUX ||
				    (identityColumn && !(_data[row]->visible & KS_PLUGIN_UNTOUCHED_MASK));
		if (!decode)
			return getValue(index.column(), row);

		const auto cell = qint64(row) * TRACE_VIEW_N_COLUMNS + column;
		auto &cache = infoPreview ? _infoPreviewCache : _decodedDisplayCache;
		if (const auto *cached = cache.object(cell))
			return *cached;
		const auto *full = infoPreview ? _decodedDisplayCache.object(cell) : nullptr;
		auto text = full ? *full : getValueStr(index.column(), row);
		if (infoPreview)
			text = boundedInfoPreview(text);
		const auto cost = sizeof(QString) + sizeof(QChar) * size_t(text.size()) + 64;
		if (cost <= size_t(cache.maxCost()))
			cache.insert(cell, new QString(text), int(cost));
		return text;
	}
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
			return KsUtils::timelineTimestamp(_data[row]->ts);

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
	if (orientation != Qt::Horizontal || column < 0 || column >= _header.count())
		return {};

	if (role == Qt::ToolTipRole && column + _singleStream == TRACE_VIEW_COL_INFO)
		return tr("Double-click an event to read all recorded fields.");
	if (role == Qt::DisplayRole)
		return _header.at(column);

	return {};
}

/** Provide the model with data. */
void KsViewModel::fill(KsDataStore *data)
{
	beginResetModel();
	_decodedDisplayCache.clear();
	_infoPreviewCache.clear();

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
	_decodedDisplayCache.clear();
	_infoPreviewCache.clear();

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

	_histo.data_end = data->timelineEnd();
	if (_histo.n_bins == 0)
		ksmodel_set_full_binning(&_histo,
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
	if (!n || !ksmodel_can_shift(&_histo, true))
		return;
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
	if (!n || !ksmodel_can_shift(&_histo, false))
		return;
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
	if (!_histo.data_size || !_histo.n_bins || (_histo.min <= time && time <= _histo.max))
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
	if (!ksmodel_can_zoom_out(&_histo, r, mark))
		return;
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

void KsGraphModel::zoomBy(long double scale, int mark)
{
	if (!_histo.data_size || mark < 0 || static_cast<size_t>(mark) >= _histo.n_bins || scale == 1)
		return;

	const auto current = _histo.max - _histo.min;
	const auto available = ksmodel_data_end(&_histo) - _histo.data[0]->ts;
	if (available <= 0 || (scale >= 1 && current >= available))
		return;

	const auto scaled = std::round(current * scale);
	const auto next = scaled == current ? scaled + (scale < 1 ? -1 : 1) : scaled;
	const auto span = static_cast<int64_t>(std::clamp(next, 1.L, static_cast<long double>(available)));
	if (span == current)
		return;

	beginResetModel();
	ksmodel_zoom_to_span(&_histo, span, mark);
	endResetModel();
}

/** Quick zoom out. The entire data-set will be visualized. */
void KsGraphModel::quickZoomOut()
{
	if (!_histo.data_size || !_histo.n_bins || ksmodel_has_full_range(&_histo))
		return;
	beginResetModel();

	ksmodel_set_full_binning(&_histo,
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
	if (data) {
		_histo.data_end = data->timelineEnd();
		ksmodel_fill(&_histo, data->rows(), data->size());
	}
	endResetModel();
}
