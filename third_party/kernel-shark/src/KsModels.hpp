/* SPDX-License-Identifier: LGPL-2.1 */

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsModels.hpp
 *  @brief   Models for data representation.
 */

#ifndef _KS_MODELS_H
#define _KS_MODELS_H

#include <algorithm>
#include <optional>

// Qt
#include <QAbstractTableModel>
#include <QAbstractProxyModel>
#include <QBitArray>
#include <QCache>
#include <QProgressBar>
#include <QLabel>
#include <QColor>
#include <QSet>
#include <QVector>

// KernelShark
#include "libkshark.h"
#include "libkshark-model.h"
#include "KsPlotTools.hpp"
#include "KsSearchFSM.hpp"
#include "KsUtils.hpp"

/** A negative row index, to be used for deselecting the Passive Marker. */
#define KS_NO_ROW_SELECTED -1

enum class DualMarkerState;

/**
 * Class KsViewModel provides models for trace data representation in a
 * table view.
 */
class KsViewModel : public QAbstractTableModel
{
public:
	explicit KsViewModel(QObject *parent = nullptr);

	/** Set the colors of the two markers. */
	void setMarkerColors(const QColor &colA, const QColor &colB) {
		_colorMarkA = colA;
		_colorMarkB = colB;
	};

	/**
	 * Get the number of rows. This is an implementation of the pure
	 * virtual method of the abstract model class.
	 */
	int rowCount(const QModelIndex &) const override {return _nRows;}
	const kshark_entry &entry(int row) const { return *_data[row]; }
	bool allTextRowsVisible() const { return !_dataStore || _dataStore->allTextRowsVisible(); }
	const quint32 *eventFilterKeys() const { return _dataStore ? _dataStore->eventFilterKeys() : nullptr; }
	QPair<int, int> rowsBetween(int64_t first, int64_t last) const;
	QPair<int, int> rowsInStream(int stream) const;

	/**
	 * Get the number of columns. This is an implementation of the pure
	 * virtual method of the abstract model class.
	 */
	int columnCount(const QModelIndex &) const override
	{
		return _header.count();
	}

	QVariant headerData(int section,
			    Qt::Orientation orientation,
			    int role) const override;

	QVariant data(const QModelIndex &index, int role) const override;
	static constexpr int InfoPreviewRole = Qt::UserRole + 1;
	static QString boundedInfoPreview(const QString &text);

	void fill(KsDataStore *data);

	void selectRow(DualMarkerState state, int row);

	void reset();

	/** Get the list of column's headers. */
	QStringList header() const {return _header;}

	QString getValueStr(int column, int row) const;

	QVariant getValue(int column, int row) const;

	size_t search(int column,
		      const QString &searchText,
		      search_condition_func cond,
		      QList<size_t> *matchList);

	void loadColors();

	/** Returns True is only one Data stream is open. */
	bool singleStream() const {return _singleStream;}

	/** Table columns Identifiers. */
	enum {
		/** Identifier of the Data stream. */
		TRACE_VIEW_COL_STREAM,

		/** Identifier of the Index column. */
		TRACE_VIEW_COL_INDEX,

		/** Identifier of the CPU column. */
		TRACE_VIEW_COL_CPU,

		/** Identifier of the Timestamp column. */
		TRACE_VIEW_COL_TS,

		/** Identifier of the Task name (command) column. */
		TRACE_VIEW_COL_COMM,

		/** Identifier of the Process Id column. */
		TRACE_VIEW_COL_PID,

		/** Identifier of the Latency Id column. */
		TRACE_VIEW_COL_AUX,

		/** Identifier of the Event name Id column. */
		TRACE_VIEW_COL_EVENT,

		/** Identifier of the Event name Id column. */
		TRACE_VIEW_COL_INFO,

		/** Number of column. */
		TRACE_VIEW_N_COLUMNS,
	};

	Qt::ItemFlags flags(const QModelIndex &index) const;

private:
	void _updateHeader();

	/** Trace data array. */
	kshark_entry		**_data;
	const KsDataStore	*_dataStore = nullptr;
	mutable QCache<qint64, QString> _decodedDisplayCache{384 * 1024};
	mutable QCache<qint64, QString> _infoPreviewCache{128 * 1024};

	/** The size of the data array. */
	size_t			_nRows;

	/** The headers of the individual columns. */
	QStringList		_header;

	/** The index of marker A inside the data array. */
	int	_markA;

	/** The index of marker A inside the data array. */
	int	_markB;

	/** The color of the row selected by marker A. */
	QColor	_colorMarkA;

	/** The color of the row selected by marker B. */
	QColor	_colorMarkB;

	/** True if only one Data stream is open. */
	bool	_singleStream;

	KsPlot::ColorTable	_streamColors;
};

/**
 * Class KsFilterProxyModel provides support for filtering trace data in
 * table view.
 */
class KsFilterProxyModel : public QAbstractProxyModel
{
	Q_OBJECT
public:
	explicit KsFilterProxyModel(QObject *parent = nullptr);
	using TimeRange = QPair<int64_t, int64_t>;
	using TaskKey = QPair<int, int>;
	enum class TimelineScopeChange { BoundsOnly, Facets, Rows };

	QModelIndex mapToSource(const QModelIndex &index) const override;
	QModelIndex mapFromSource(const QModelIndex &index) const override;
	QModelIndex index(int row, int column, const QModelIndex &parent = {}) const override;
	QModelIndex parent(const QModelIndex &) const override { return {}; }
	int rowCount(const QModelIndex &parent = {}) const override;
	int columnCount(const QModelIndex &parent = {}) const override;
	bool hasChildren(const QModelIndex &parent = {}) const override;
	QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
	void setSource(KsViewModel *s);
	void refreshVisibility(bool nativeChanged);
	TimelineScopeChange updateTimelineScope(TimeRange range);
	bool slideTimelineRows();
	int countEventTypes(int offset, int batchSize, const QHash<quint32, int> &byKey,
			    QVector<int> &counts) const;
	bool adjustEventTypeCounts(TimeRange previous, TimeRange next, const QHash<quint32, int> &byKey,
				   QVector<int> &counts) const;
	int scanAvailableCpus(int offset, int batchSize, QBitArray &missing, int &remaining) const;
	std::optional<QBitArray> nearbyMissingCpus(TimeRange previous, const QBitArray &candidates,
						const QBitArray &absent) const;
	bool taskPickerHasFilters() const;
	int scanTaskKeys(int offset, int batchSize, bool matching, QSet<TaskKey> &keys,
			 QVector<TaskKey> *discovered = nullptr) const;
	int scanEventMatch(int &row, int limit, int step, int batchSize) const;

	void setCpuFilter(int cpu) { _cpuFilter = cpu; }
	void setStreamFilter(int stream) { _streamFilter = stream; }
	void setTimeFilter(std::optional<TimeRange> range, bool followTimeline = false)
	{
		_timeFilter = range;
		_followTimeline = followTimeline;
	}
	void setTaskFilter(std::optional<TaskKey> task) { _taskFilter = task; }
	void setEventTypes(const QSet<quint32> &types)
	{
		_eventTypes = types;
		_singleEventType = types.size() == 1 ? *types.cbegin() : 0;
	}

	bool acceptsCpu(const kshark_entry &entry) const
	{
		return _cpuFilter < 0 || entry.cpu == _cpuFilter;
	}
	bool acceptsStream(const kshark_entry &entry) const
	{
		return _streamFilter < 0 || entry.stream_id == _streamFilter;
	}

	bool acceptsEventType(const kshark_entry &entry) const
	{
		return _eventTypes.isEmpty() ||
		       (_eventTypes.size() == 1 ? _singleEventType == KsDataStore::eventKey(entry) :
						 _eventTypes.contains(KsDataStore::eventKey(entry)));
	}
	bool acceptsTime(const kshark_entry &entry) const
	{
		return !_timeFilter || (_timeFilter->first <= entry.ts && entry.ts <= _timeFilter->second);
	}
	bool acceptsTask(const kshark_entry &entry) const
	{
		return !_taskFilter || (_taskFilter->first == entry.stream_id && _taskFilter->second == originalPid(entry));
	}

	/** Map a visible table row to its original trace row. */
	int mapRowFromSource(int row) const;
	int visibleRowLowerBound(int original) const;
	int nearestVisibleRow(int original) const;

	static int originalPid(const kshark_entry &entry)
	{
		if (entry.visible & KS_PLUGIN_UNTOUCHED_MASK)
			return entry.pid;
#ifdef __LP64__
		if (entry.visible & KS_RAW_EVENT_ID_VALID_MASK)
			return entry.raw_pid;
#endif
		return kshark_get_pid(&entry);
	}

private:
	class RowMap {
	public:
		RowMap() = default;
		RowMap(int sourceRows, int reserveHint);
		void append(int sourceRow);
		void appendWord(int word, quint64 bits);
		void appendAlignedRange(const RowMap &source, int first, int last, int offset);
		void buildIndex();
		int size() const;
		int sourceRow(int index) const;
		int position(int sourceRow, bool exact) const;
		size_t bytes() const;

		template <typename Visit>
		void forEach(int first, int last, Visit visit) const
		{
			if (first >= last)
				return;
			if (_words.isEmpty()) {
				const auto begin = std::lower_bound(_sparse.cbegin(), _sparse.cend(), first);
				const auto end = std::lower_bound(begin, _sparse.cend(), last);
				for (auto row = begin; row != end; ++row)
					visit(*row);
				return;
			}
			first = std::max(0, first);
			last = std::min<int64_t>(last, int64_t(_wordCount) * 64);
			if (first >= last)
				return;
			const int firstWord = first / 64, lastWord = (last - 1) / 64;
			for (int word = firstWord; word <= lastWord; ++word) {
				auto bits = _words.at(word);
				if (word == firstWord)
					bits &= ~quint64(0) << (first % 64);
				if (word == lastWord)
					bits &= ~quint64(0) >> (63 - (last - 1) % 64);
				for (; bits; bits &= bits - 1)
					visit(word * 64 + __builtin_ctzll(bits));
			}
		}

	private:
		void _allocateBitmap();
		static constexpr int wordsPerBlock = 8;
		int _wordCount = 0;
		int _sparseLimit = 0;
		QVector<int> _sparse;
		QVector<quint64> _words;
		QVector<int> _prefix;
		mutable int _lastIndex = -1;
		mutable int _lastSource = -1;
	};

	struct RowProjection {
		int cpu;
		int stream;
		std::optional<TaskKey> task;
		QSet<quint32> eventTypes;
		QPair<int, int> window;
		RowMap rows;
	};

	QPair<int, int> _sourceRowScope() const;
	QPair<int, int> _sourceRowScope(std::optional<TimeRange> time) const;
	void _scanAvailableCpus(QPair<int, int> scope, QBitArray &missing, int &remaining) const;
	int _countEventTypesInScope(QPair<int, int> scope, int offset, int batchSize,
				    const QHash<quint32, int> &byKey, QVector<int> &counts,
				    int adjustment, bool useProjection) const;
	void _rebuildRows(bool nativeChanged);
	void _rememberProjection(QPair<int, int> window);

	KsViewModel *_source = nullptr;
	RowMap _visibleRows;
	int _rowMapOrigin = 0;
	QPair<int, int> _visibleInMap{0, 0};
	QVector<RowProjection> _recentProjections;
	size_t _projectionBytes = 0;
	bool _allNativeVisible = true;
	bool _contiguous = true;
	bool _followTimeline = false;
	std::optional<TimeRange> _timeFilter;
	std::optional<TaskKey> _taskFilter;
	QPair<int, int> _rowsInScope{0, 0};
	int _cpuFilter = -1;
	int _streamFilter = -1;
	QSet<quint32> _eventTypes;
	quint32 _singleEventType = 0;
};

/**
 * Class KsGraphModel provides a model for visualization of trace data. This
 * class is a wrapper of kshark_trace_histo and is needed only because we want
 * to use the signals defined in QAbstractTableModel.
 */
class KsGraphModel : public QAbstractTableModel
{
public:
	explicit KsGraphModel(QObject *parent = nullptr);

	virtual ~KsGraphModel();

	/**
	 * This dummy function is an implementation of the pure
	 * virtual method of the abstract model class.
	 */
	int rowCount(const QModelIndex &) const override
	{
		return _histo.n_bins;
	}

	/**
	 * This dummy function is an implementation of the pure
	 * virtual method of the abstract model class.
	 */
	int columnCount(const QModelIndex &) const override {return 0;}

	/**
	 * This dummy function is an implementation of the pure
	 * virtual method of the abstract model class.
	 */
	QVariant data(const QModelIndex &index, int role) const override
	{
		return {};
	}

	/** Get the kshark_trace_histo object. */
	kshark_trace_histo *histo() {return &_histo;}

	void fill(KsDataStore *data);

	void shiftForward(size_t n);

	void shiftBackward(size_t n);

	void jumpTo(size_t ts);

	void zoomOut(double r, int mark = -1);

	void zoomIn(double r, int mark = -1);

	void zoomBy(long double scale, int mark);

	void quickZoomOut();

	void quickZoomIn(uint64_t binSize);

	void reset();

	void update(KsDataStore *data = nullptr);

private:
	kshark_trace_histo	_histo;
};

/** Defines a default number of bins to be used by the visualization model. */
#define KS_DEFAULT_NBUNS	1024

#endif // _KS_MODELS_H
