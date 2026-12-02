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

// Qt
#include <QAbstractTableModel>
#include <QAbstractProxyModel>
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

	void setCpuFilter(int cpu) { _cpuFilter = cpu; }
	void setEventTypes(const QSet<quint32> &types)
	{
		_eventTypes = types;
		_singleEventType = types.size() == 1 ? *types.cbegin() : 0;
	}

	bool acceptsCpu(const kshark_entry &entry) const
	{
		return _cpuFilter < 0 || entry.cpu == _cpuFilter;
	}

	bool acceptsEventType(const kshark_entry &entry) const
	{
		return _eventTypes.isEmpty() ||
		       (_eventTypes.size() == 1 ? _singleEventType == KsDataStore::eventKey(entry) :
						 _eventTypes.contains(KsDataStore::eventKey(entry)));
	}

	/** Map a visible table row to its original trace row. */
	int mapRowFromSource(int row) const;
	int nearestVisibleRow(int original) const;

private:
	class RowMap {
	public:
		RowMap() = default;
		RowMap(int sourceRows, int reserveHint);
		void append(int sourceRow);
		void buildIndex();
		int size() const;
		int sourceRow(int index) const;
		int position(int sourceRow, bool exact) const;
		size_t bytes() const;

		template <typename Visit>
		void forEach(Visit visit) const
		{
			if (_words.isEmpty()) {
				for (int row : _sparse)
					visit(row);
				return;
			}
			for (int word = 0; word < _words.size(); ++word) {
				for (auto bits = _words.at(word); bits; bits &= bits - 1)
					visit(word * 64 + __builtin_ctzll(bits));
			}
		}

	private:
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
		QSet<quint32> eventTypes;
		RowMap rows;
	};

	void _rebuildRows(bool nativeChanged);
	void _rememberProjection();

	KsViewModel *_source = nullptr;
	RowMap _visibleRows;
	QVector<RowProjection> _recentProjections;
	size_t _projectionBytes = 0;
	bool _allNativeVisible = true;
	bool _identity = true;
	int _cpuFilter = -1;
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
