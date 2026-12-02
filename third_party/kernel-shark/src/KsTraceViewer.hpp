/* SPDX-License-Identifier: LGPL-2.1 */

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsTraceViewer.hpp
 *  @brief   KernelShark Trace Viewer widget.
 */

#ifndef _KS_TRACEVIEW_H
#define _KS_TRACEVIEW_H

// Qt
#include <QTableView>

class QMenu;
#define KS_HAS_EVENT_MENU_EXTENSION 1
#define KS_HAS_EVENT_TOOLBAR_EXTENSION 1

// KernelShark
#include "KsUtils.hpp"
#include "KsModels.hpp"
#include "KsSearchFSM.hpp"
#include "KsDualMarker.hpp"
#include "KsWidgetsLib.hpp"

/**
 * Class used to customize the display of the data items from the model.
 */
class KsTableItemDelegate : public QItemDelegate
{
public:
	/** Create KsTableItemDelegate. */
	explicit KsTableItemDelegate(QWidget *parent = nullptr)
	: QItemDelegate(parent) {};

private:
	QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option,
			      const QModelIndex &index) const override;

	void setEditorData(QWidget *editor, const QModelIndex &index) const override;
};

/**
 * Table View class, needed in order to reimplemented the handler for mouse
 * press events.
 */
class KsTableView : public QTableView
{
	Q_OBJECT
public:
	/** Create KsTableView. */
	explicit KsTableView(QWidget *parent = nullptr)
	: QTableView(parent) {};

	void mousePressEvent(QMouseEvent *event) override;

	void scrollTo(const QModelIndex &index, ScrollHint hint) override;

signals:
	void rowNavigated(const QModelIndex &index);
	void copyRequested();

protected:
	void keyPressEvent(QKeyEvent *event) override;
};

/**
 * The KsTraceViewer class provides a widget for browsing in the trace data
 * shown in a text form.
 */
class KsTraceViewer : public KsWidgetsLib::KsDataWidget
{
	Q_OBJECT
public:
	explicit KsTraceViewer(QWidget *parent = nullptr);

	void loadData(KsDataStore *data, int cpu = -1, const QString &eventType = {});
	struct ReadingPosition {
		const kshark_entry *selected = nullptr;
		const kshark_entry *top = nullptr;
		int horizontal = 0;
	};
	ReadingPosition readingPosition() const;
	void loadAppendedData(KsDataStore *data, const ReadingPosition &position);
	QPair<int, QString> localFilters() const;
	void restoreLocalFilters(int cpu, const QString &eventType);
	void restoreReadingPosition(ssize_t selected, ssize_t top, int horizontal);
	void resetRows();

	void setMarkerSM(KsDualMarkerSM *m);

	void reset();

	size_t getTopRow() const;

	void setTopRow(size_t r);

	void resizeEvent(QResizeEvent* event) override;

	void markSwitch();

	void showRow(size_t r, bool mark);
	void revealRow(size_t row);

	void clearSelection();

	void passiveMarkerSelectRow(int row);

	int selectedRow() const;
	ssize_t originalSelectedRow() const { return _filteredRow >= 0 ? _filteredRow : selectedRow(); }
	KsTableView *eventTable() { return &_view; }
	void addEventToolbarWidget(QWidget *widget);

	void update(KsDataStore *data, KsDataStore::UpdateKind kind = KsDataStore::UpdateKind::Rows);

	/** Update the color scheme used by the model. */
	void loadColors()
	{
		_model.loadColors();
	}

signals:
	/** Move the active marker to the event when following is enabled. */
	void select(size_t);
#define KS_HAS_EVENT_BROWSE_SELECTION 1
	void eventBrowsed(size_t row, bool followTimeline);
#define KS_HAS_EVENT_CLEAR_SELECTION 1
	void eventSelectionCleared();
	void showInTimeline(size_t row);

	void prepareEventContextMenu(QMenu *menu, size_t row);

	/**
	 * This signal is used to re-emitted the addTaskPlot signal of the
	 * KsQuickContextMenu.
	 */
	void addTaskPlot(int sd, int pid);

	/**
	 * This signal is used to re-emitted the deselect signal of the
	 * KsQuickMarkerMenu.
	 */
	void deselect();

private:
	QVBoxLayout	_layout;

	KsTableView	_view;

	KsViewModel		_model;

	KsFilterProxyModel	_proxyModel;

	QItemSelectionModel 	_selectionModel;

	KsTableItemDelegate	_itemDelegate;

	QWidget		_searchBar, _searchCriteria, _eventFilters, _searchQuery, _searchActions;
	QWidget		_searchResults, _eventActions;
	QBoxLayout	_searchLayout{QBoxLayout::LeftToRight};
	QBoxLayout	_criteriaLayout{QBoxLayout::LeftToRight};
	QBoxLayout	_actionLayout{QBoxLayout::LeftToRight};
	QLabel		_labelSearch;
	QComboBox	_cpuFilter, _eventTypeFilter;
	QVector<QSet<quint32>> _eventTypeKeys;

	KsSearchFSM	_searchFSM;

	QCheckBox	_graphFollowsCheckBox;

	bool		_graphFollows;

	QTimer		_searchTimer;
	QVector<int>	_matchList;
	int		_searchCursor = 0;
	int		_searchColumn = -1;
	QString		_searchText;
	bool		_searchBackward = false;

	KsDualMarkerSM		*_mState;

	KsDataStore		*_data;
	int			_infoContentWidth = 0;
	ssize_t			_filteredRow = -1;
	QWidget			_filteredEvent;
	QLabel			_filteredEventTitle;
	QLineEdit		_filteredEventFields;
	QPushButton		_filteredEventReveal;
	QPushButton		_filteredEventCopy;
	QPushButton		_filteredEventDismiss;

	void _searchReset();
	void _refreshVisibility(bool nativeChanged = false);
	void _populateLocalFilters(const KsDataStore *data, int cpu, const QString &eventType);
	void _syncLocalFilters();

	void _resizeToContents();
	void _arrangeEventToolbar(int viewerWidth);
	void _fitInfoColumn();
	void _dismissFilteredEvent();
	void _previewFilteredEvent(size_t row);
	void _revealWithLocalFiltersCleared();
	QStringList _eventFields(ssize_t row) const;
	void _copyEvent(ssize_t row) const;

	void _searchBatch();
	void _startSearch(bool backward);
	void _showSearchMatch(bool backward);

	void _searchEditText(const QString &);

	void _graphFollowsChanged(int);

	void _search();

	void _next();

	void _prev();

	void _updateSearchCount();

	void _searchStop();

	void _searchContinue();

	void _eventActivated(const QModelIndex &index);
	void _followEvent(int row);

	void _onCustomContextMenu(const QPoint &);

private slots:
	void _searchEdit(int);
};

#endif // _KS_TRACEVIEW_H
