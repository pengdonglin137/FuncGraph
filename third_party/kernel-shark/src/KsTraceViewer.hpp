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

#include <array>

// Qt
#include <QItemDelegate>
#include <QBitArray>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QMap>
#include <QTableView>
#include <QToolButton>

class QDialog;
class QLineEdit;
class QMenu;
#define KS_HAS_EVENT_MENU_EXTENSION 1
#define KS_HAS_EVENT_TOOLBAR_EXTENSION 1
#define KS_HAS_EVENT_FIELDS_INSPECTION 1
#define KS_HAS_EVENT_TIME_MENU 1

// KernelShark
#include "KsUtils.hpp"
#include "KsModels.hpp"
#include "KsSearchFSM.hpp"
#include "KsDualMarker.hpp"
#include "KsWidgetsLib.hpp"

/**
 * Table View class, needed in order to reimplemented the handler for mouse
 * press events.
 */
class KsTableView : public QTableView
{
	Q_OBJECT
public:
	explicit KsTableView(QWidget *parent = nullptr);

	void mousePressEvent(QMouseEvent *event) override;

	enum class EventScroll { Keep, Top, Center, RevealMatch };
	void scrollTo(const QModelIndex &index, ScrollHint hint) override;
	void scrollToEventRow(int row, EventScroll mode);
	bool revealCurrentRow();
	void setLinkedHoverRow(int row);
	void reset() override;
	void beginTimelineHoverUpdate() { _updatingTimelineHover = true; }
	void finishTimelineHoverUpdate(bool rowsSlid);
#define KS_HAS_EVENT_POINTER_HOVER 1
	std::optional<int> pointerHoverRow() const { return _pointerHoverRow; }
#define KS_HAS_EVENT_POINTER_SOURCE_ROW 1
	std::optional<int> pointerHoverSourceRow() const { return _pointerHoverSourceRow; }
	void clearPointerHover();

signals:
	void rowNavigated(const QModelIndex &index);
	void copyRequested();
	void pointerHoverChanged();
	void readingPositionRequested();

protected:
	void keyPressEvent(QKeyEvent *event) override;
	void moveEvent(QMoveEvent *event) override;
	bool viewportEvent(QEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	void scrollContentsBy(int dx, int dy) override;
	void selectionChanged(const QItemSelection &selected, const QItemSelection &deselected) override;

private:
	int _selectedCurrentRow() const;
	void _ensureEventRowVisible(int row);
	void _queueReturnToEventUpdate();
	void _updateReturnToEvent();
	void _dismissInfoPreview();
	void _updateHoverRow(std::optional<QPoint> local = std::nullopt, bool rowsRemapped = false);
	void _setHoverRow(int row);
	QRect _hoverRowRect(int row) const;
	QPushButton _returnToEvent;
	QTimer _returnToEventRefresh;
	QString _infoPreviewText;
	QPersistentModelIndex _infoPreviewCell;
	QRect _infoPreviewRect;
	std::optional<QPoint> _hoverScreenPoint;
	std::optional<int> _pointerHoverRow;
	std::optional<int> _pointerHoverSourceRow;
	int _hoverRow = -1;
	int _linkedHoverRow = -1;
	bool _updatingTimelineHover = false;
	bool _browsingRows = false;
};

#define KS_HAS_SCOPED_EVENT_TYPE_COUNTS 1
class KsEventFacetComboBox : public QComboBox
{
	Q_OBJECT
public:
	void showPopup() override;
	void hidePopup() override;

signals:
	void popupOpening();
	void popupClosed();

protected:
	virtual void preparePopup() {}
};

class KsEventTypeComboBox : public KsEventFacetComboBox
{
	Q_OBJECT
public:
	KsEventTypeComboBox();
	QSize minimumSizeHint() const override;
	void addType(const QString &name);
	void setTypeCounts(const QVector<int> &counts);
	const QSet<int> &typeIndexes() const { return _types; }
	void setTypeIndexes(const QSet<int> &types);
	QStringList typeNames() const;
	QSet<int> indexesForNames(const QString &names) const;

signals:
	void checkedTypesChanged();

protected:
	void preparePopup() override;
	void paintEvent(QPaintEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	bool eventFilter(QObject *object, QEvent *event) override;

private:
	QSet<int> _types;
	QPersistentModelIndex _pressedType;
	QLineEdit *_choiceSearch;
	QVector<int> _matchingTypes;
	void _filterChoices(const QString &text);
	void _refreshTypeSearch();
	void _updateAddMatches();
	void _addMatches();
	void _toggleType(const QModelIndex &index);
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

	struct CapturedTime {
		enum class Source { Timeline, Markers, Slice, Analysis, Custom, VisibleTimeline, TrackColumn };
		struct Clock {
			int stream;
			int64_t offset;
			bool operator==(const Clock &other) const { return stream == other.stream && offset == other.offset; }
		};
		Source source;
		KsFilterProxyModel::TimeRange range;
		std::optional<KsFilterProxyModel::TaskKey> task = {};
		std::optional<Clock> clock = {};
	};
	void loadData(KsDataStore *data, int cpu = -1, const QString &eventType = {},
		      std::optional<CapturedTime> time = {}, int stream = -1,
		      std::optional<KsFilterProxyModel::TaskKey> task = {});
	using EventColumnWidths = std::array<int, KsViewModel::TRACE_VIEW_N_COLUMNS>;
	struct ReadingPosition {
		const kshark_entry *selected = nullptr;
		const kshark_entry *top = nullptr;
		int horizontal = 0;
		int clippedPixels = 0;
		int wideHorizontal = -1;
		EventColumnWidths columnWidths{};
	};
	ReadingPosition readingPosition() const;
	struct BrowseOptions {
		QString searchColumn;
		int matchMode = 0;
		bool searchOpen = false;
		bool followTimeline = true;
	};
	BrowseOptions browseOptions() const;
	void restoreBrowseOptions(const BrowseOptions &options);
	void loadReorderedData(KsDataStore *data, const ReadingPosition &position);
	QPair<int, QString> localFilters() const;
	QStringList eventTypeFilters() const { return _eventTypeFilter.typeNames(); }
	void focusEventSearch() { _focusSearch(); }
	void openEventTypeFilter() { _eventTypeFilter.showPopup(); }
	void openEventCpuFilter() { _cpuFilter.showPopup(); }
	int streamFilter() const { return _streamFilter.currentData().toInt(); }
	std::optional<KsFilterProxyModel::TaskKey> taskFilter() const { return _taskFilter; }
	std::optional<CapturedTime> capturedTimeFilter() const { return _capturedTime; }
	void restoreLocalFilters(int cpu, const QString &eventType);
	void filterToEventType(size_t row);
	bool filterToAnalysis(size_t row, int cpu, int64_t first, int64_t last);
	bool filterToAnalysis(size_t row, int cpu, int64_t first, int64_t last, int clockStream);
	void filterToTimelineWindow(int64_t first, int64_t last, int clockStream = -1);
	bool filterToTrackColumn(int64_t first, int64_t last, int stream, int cpu, int pid);
	void followTimelineWindow();
	void showAllEventTimes();
	void updateTimelineWindow(std::optional<KsFilterProxyModel::TimeRange> range);
#define KS_HAS_LIVE_EVENTS_TIME_SCOPE 1
	bool followsTimelineWindow() const
	{
		return _capturedTime && _capturedTime->source == CapturedTime::Source::VisibleTimeline;
	}
	void filterToSlice(int64_t first, int64_t last, std::optional<KsFilterProxyModel::TaskKey> task = {});
	void filterToSlice(int64_t first, int64_t last, std::optional<KsFilterProxyModel::TaskKey> task, int clockStream);
#define KS_HAS_CALL_EVENT_INTERVAL 1
	void filterToCallInterval(int64_t first, int64_t last);
	void filterToCallInterval(int64_t first, int64_t last, int clockStream);
	void restoreReadingPosition(ssize_t selected, ssize_t top, int horizontal, int clippedPixels = 0,
				    int wideHorizontal = -1);
	struct EventFieldsReading {
		QSize size;
		int anchor, position, vertical;
		quint64 revision;
		QString infoQuery;
		bool infoFindOpen;
	};
	std::optional<EventFieldsReading> eventFieldsReading(QDialog *dialog) const;
	void restoreEventFields(ssize_t row, const EventFieldsReading &reading);
#define KS_HAS_EVENT_FIELDS_INSPECTION_STATUS 1
	void showEventFieldsInspectionStatus(QDialog *dialog, const QString &message);
	void prepareRowReorder();
	void resetRows();

	void setMarkerSM(KsDualMarkerSM *m);

	void reset();

	size_t getTopRow() const;

	void setTopRow(size_t r);

	void resizeEvent(QResizeEvent* event) override;
	bool eventFilter(QObject *object, QEvent *event) override;

	void markSwitch();

	void showRow(size_t r, bool mark);
	void revealRow(size_t row);
#define KS_HAS_TIMELINE_EVENT_HOVER 1
	void setTimelineHoveredEvent(ssize_t row);

	void clearSelection();

	void passiveMarkerSelectRow(int row);

	int selectedRow() const;
	ssize_t originalSelectedRow() const { return _filteredRow >= 0 ? _filteredRow : selectedRow(); }
#define KS_HAS_EVENT_BROWSE_MARKER_SCOPE 1
	bool followingEventBrowse() const { return _followingEventBrowse; }
	KsTableView *eventTable() { return &_view; }
	QAction *eventColumnsAction() const { return _eventColumnsAction; }
	QMenu *eventTimeMenu() const { return _timeFilterButton.menu(); }
	int unfilteredTableHeight(int limit) const;
	int detailsMinimumHeight() const;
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
	void panToMatchingEvent(int64_t timestamp);
	void filterVisibleTimeRequested();

	void prepareEventContextMenu(QMenu *menu, size_t row);
	void prepareEventFieldsInspectionMenu(QMenu *menu, size_t row, QDialog *reader);
	void eventToolbarHeightChanged();
#define KS_HAS_LIVE_EVENT_ROW_CHANGES 1
	void liveEventRowsChanged();
	void eventRowsReordered();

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

protected:
	void changeEvent(QEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	QVBoxLayout	_layout;

	KsTableView	_view;

	KsViewModel		_model;

	KsFilterProxyModel	_proxyModel;

	QItemSelectionModel 	_selectionModel;

	QItemDelegate		_itemDelegate;

	QWidget		_searchBar, _searchCriteria, _eventFilters, _searchQuery, _searchActions;
	QWidget		_searchResults, _eventFacets, _eventScope, _eventActions;
	QWidget		_eventPrimaryActions, _eventContextActions;
	QBoxLayout	_searchLayout{QBoxLayout::LeftToRight};
	QBoxLayout	_criteriaLayout{QBoxLayout::LeftToRight};
	QGridLayout	_filterLayout;
	enum class EventFilterRows { Inline, BreakScope, BreakStream, Separate };
	EventFilterRows _eventFilterRows = EventFilterRows::Inline;
	QBoxLayout	_actionLayout{QBoxLayout::LeftToRight};
	QComboBox	_streamFilter;
	KsEventFacetComboBox _cpuFilter;
	KsEventTypeComboBox _eventTypeFilter;
	QToolButton	_timeFilterButton, _timeFollowButton, _taskFilterButton;
	QMenu		*_eventTaskMenu = nullptr;
	class ScopeSummaryLabel final : public QLabel {
	public:
		void setSummary(const QString &preferred, const QString &compact);
		QSize sizeHint() const override;
		QSize minimumSizeHint() const override;

	protected:
		void resizeEvent(QResizeEvent *event) override;

	private:
		int _textWidth(const QString &text) const;
		void _updateText();
		QString _preferred, _compact;
	};
	ScopeSummaryLabel _scopeSummary;
	QString		_scopeSummaryText, _scopeCountText;
	QToolButton	_clearFiltersButton;
	QToolButton	_undoScopeButton;
	QToolButton	_searchToggle;
	QLabel		_emptyEvents;
	QToolButton	_recoverEvents;
	QWidget		_emptyEventNavigation;
	QToolButton	_previousEventMatch, _nextEventMatch;
	struct EventMatchSeek {
		int row, limit, step;
	};
	std::optional<EventMatchSeek> _eventMatchSeek;
	QTimer _eventMatchTimer;
	QString _eventMatchMessage;
	std::optional<CapturedTime> _capturedTime;
	QLabel *_timeMenuSummary = nullptr;
	QAction *_copyTimeRange = nullptr;
	std::optional<KsFilterProxyModel::TimeRange> _timelineWindow;
	QTimer _timelineWindowRefresh;
	bool _refreshingTimelineRows = false;
	bool _reorderingRows = false;
	struct EventReadingAnchor {
		int originalTop, clippedPixels, horizontal;
		int wideHorizontal = -1;
	};
	std::optional<EventReadingAnchor> _deferredTimelineReading;
	std::optional<KsFilterProxyModel::TaskKey> _taskFilter;
	struct RecordedTaskCatalog {
		int stream;
		QVector<KsFilterProxyModel::TaskKey> tasks;
	};
	std::optional<RecordedTaskCatalog> _taskCatalog;
	struct MatchingTaskCatalog {
		QPair<int, QString> filters;
		int stream;
		std::optional<KsFilterProxyModel::TimeRange> range;
		QVector<KsFilterProxyModel::TaskKey> tasks;
	};
	std::optional<MatchingTaskCatalog> _matchingTaskCatalog;
	quint64 _taskCatalogRevision = 0;
	struct LocalFilterState {
		int cpu, stream;
		QString eventType;
		std::optional<CapturedTime> time;
		std::optional<KsFilterProxyModel::TaskKey> task;
		ReadingPosition reading;
		bool followedSelection;
	};
	std::optional<LocalFilterState> _beforeLinkedFilters;
	std::optional<LocalFilterState> _beforeRowFilters;
	std::optional<LocalFilterState> _beforeRevealFilters;
	QVector<QSet<quint32>> _eventTypeKeys;
	QHash<quint32, int> _eventTypeByKey;
	struct CpuChoiceScope {
		int stream;
		QSet<int> types;
		std::optional<KsFilterProxyModel::TimeRange> time;
		std::optional<KsFilterProxyModel::TaskKey> task;
		bool operator==(const CpuChoiceScope &other) const
		{
			return stream == other.stream && types == other.types && time == other.time && task == other.task;
		}
	};
	struct CpuChoices {
		CpuChoiceScope scope;
		int offset, remaining;
		QBitArray missing;
	};
	std::optional<CpuChoices> _cpuChoices;
	QVector<CpuChoices> _recentCpuChoices;
	QTimer _cpuChoiceTimer;
	struct EventTypeScope {
		int cpu, stream;
		std::optional<KsFilterProxyModel::TimeRange> time;
		std::optional<KsFilterProxyModel::TaskKey> task;

		bool operator==(const EventTypeScope &other) const
		{
			return cpu == other.cpu && stream == other.stream && time == other.time && task == other.task;
		}
	};
	struct EventTypeCounts {
		EventTypeScope scope;
		int offset;
		QVector<int> counts;
	};
	std::optional<EventTypeCounts> _eventTypeCounts;
	QVector<EventTypeCounts> _recentEventTypeCounts;
	QTimer _eventTypeCountTimer;

	KsSearchFSM	_searchFSM;

	QCheckBox	_graphFollowsCheckBox;

	bool		_graphFollows;
	bool		_followingEventBrowse = false;

	QTimer		_searchTimer;
	QElapsedTimer	_searchFeedbackTime;
	QTimer		_liveSearchRefresh;
	bool		_liveSearchPending = false;
	enum class SearchStart { SelectMatch, CountOnly, Paused };
	std::optional<SearchStart> _searchAfterReorder;
	QVector<int>	_matchList;
	std::optional<QPair<int, int>> _exactTimeMatches;
	struct SearchCandidates {
		QString query;
		QVector<int> rows;
	};
	std::optional<SearchCandidates> _searchCandidates;
	struct LiveSearchResults {
		int firstRow;
		int endRow;
		QVector<int> matches;
	};
	std::optional<LiveSearchResults> _liveSearchResults;
	std::optional<QPair<int, int>> _cachedSearchMatchRange;
	struct NearbySearchMatches {
		int anchor = -1;
		int previous = -1;
		int next = -1;
	};
	NearbySearchMatches _nearbySearchMatches;
	int		_searchCursor = 0;
	int		_searchScannedThrough = -1;
	int		_searchColumn = -1;
	QString		_searchText;
	int		_searchCachedColumn = -1;
	QBitArray	_searchTepStreams;
	QHash<quint64, bool> _searchValueMatches;
	QMap<int, bool> _searchProbeResults;
	bool		_searchBackward = false;
	bool		_searchAutoSelect = false;

	KsDualMarkerSM		*_mState;

	KsDataStore		*_data;
	int			_infoContentWidth = 0;
	std::optional<EventColumnWidths> _wideColumnWidths;
	int			_wideEventScroll = 0;
	bool			_fullEventColumns = false;
	QAction			*_eventColumnsAction = nullptr;
	ssize_t			_filteredRow = -1;
	ssize_t			_filteredPreviewRow = -1;
	QWidget			_filteredEvent;
	QWidget			_filteredEventActions;
	QBoxLayout		_filteredEventHeading{QBoxLayout::LeftToRight};
	QBoxLayout		_filteredEventControls{QBoxLayout::LeftToRight};
	QLabel			_filteredEventTitle;
	QLineEdit		_filteredEventFields;
	QPushButton		_filteredEventReveal;
	QPushButton		_filteredEventRead;
	QPushButton		_filteredEventLocate;
	QPushButton		_filteredEventCopy;
	QPushButton		_filteredEventDismiss;
	QToolButton		_filteredEventInspect;
	QToolButton		_filteredEventMore;
	QPushButton		_filteredEventInclude;
	QAction			*_includeFilteredTypeAction;
	QAction			*_locateFilteredEventAction;

	void _searchReset();
	void _resetSearchProgress();
	void _updateFilterFeedback();
	void _refreshTimeMenuSummary();
	QPair<int, int> _eventMatchBounds() const;
	void _seekEventMatch(bool forward);
	void _scanEventMatch();
	void _clearEventMatchSeek();
	enum class VisibilityRefresh { RevealSelection, EnableTimelineFollow, TimelineMoved, ExpandTimeScope };
	EventReadingAnchor _readingAnchor() const;
	void _restoreReadingTop(const EventReadingAnchor &anchor, int visibleTop);
	void _restoreReadingHorizontal(int horizontal, int wideHorizontal);
	void _refreshVisibility(bool nativeChanged = false, ssize_t selected = -1,
				VisibilityRefresh reason = VisibilityRefresh::RevealSelection);
	void _selectEventRow(const QModelIndex &index, KsTableView::EventScroll scroll);
	void _refreshTimelineWindow();
	void _syncTimeFollowButton();
	void _applyLinkedFilters(CapturedTime time, int cpu, int type, int stream, ssize_t selected = -1,
				 std::optional<KsFilterProxyModel::TaskKey> task = {});
	void _applyRowFilters(int row, int cpu, int type, int stream = -1,
			      std::optional<KsFilterProxyModel::TaskKey> task = {});
	LocalFilterState _localFilterState(bool followedSelection) const;
	bool _hasFilterHistory() const { return _beforeRevealFilters || _beforeRowFilters || _beforeLinkedFilters; }
	void _clearFilterHistory();
	void _markFilterHistoryFollowed();
	void _restoreFiltersBeforeLink();
	enum class EventFilter { Stream, Cpu, Type, Time, Task };
	QString _clearEventFilterLabel(EventFilter filter) const;
	std::optional<EventFilter> _primaryEmptyEventFilter() const;
	bool _hasEventFilter(EventFilter filter) const;
	void _clearEventFilter(EventFilter filter);
	enum class TimeUpdate { Keep, Clear, IncludeAllTasks, RevealOutsideScope };
	void _applyLocalFilterIndexes(int cpu, int type, ssize_t selected = -1, TimeUpdate update = TimeUpdate::Keep, int stream = -1);
	bool _setLocalFilterIndexes(int cpu, int type, int stream);
	bool _setLocalFilterIndexes(int cpu, const QSet<int> &types, int stream);
	std::optional<KsFilterProxyModel::TimeRange> _markerTimeRange() const;
	void _captureTimeFilter(std::optional<CapturedTime> time = {}, ssize_t selected = -1);
	struct TimeAnchor {
		enum class Edge { Start, End };
		Edge edge;
		int64_t timestamp;
	};
	void _editTimeFilter(std::optional<TimeAnchor> anchor = {});
	bool _syncScope(std::optional<CapturedTime> time = {}, std::optional<KsFilterProxyModel::TaskKey> task = {});
	void _chooseEventTask();
	int _eventTypeIndex(size_t row) const;
	void _populateEventFilters(QMenu *filters, size_t row);
	void _populateLocalFilters(const KsDataStore *data, int cpu, const QString &eventType, int stream = -1);
	void _syncLocalFilters();
	void _syncCpuChoices(bool compact = true);
	void _prepareCpuChoices(bool opening);
	void _scanCpuChoices(bool opening);
	void _publishCpuChoices(bool compact);
	void _resetCpuChoices(bool sync = true);
	void _invalidateCpuChoices();
	void _prepareEventTypeCounts(bool opening);
	EventTypeScope _eventTypeScope() const;
	bool _moveEventTypeCounts(EventTypeCounts &counts, const EventTypeScope &scope);
	void _cacheEventTypeCounts();
	void _countEventTypes(bool opening);
	void _publishEventTypeCounts();
	void _resetEventTypeCounts();
	void _invalidateEventTypeCounts();
	void _refreshOpenEventFacets();

	EventColumnWidths _eventColumnWidths() const;
	void _resizeToContents(const EventColumnWidths &widths = {});
	void _arrangeEventToolbar(int viewerWidth);
	void _fitInfoColumn();
	void _restoreEventColumns();
	void _setEventMetadataHidden(bool hidden);
	void _dismissFilteredEvent();
	void _previewFilteredEvent(size_t row);
	void _renderFilteredEvent();
	void _arrangeFilteredEvent(int viewerWidth);
	int _filteredTypeToInclude() const;
	void _includeFilteredType();
	void _revealWithLocalFiltersCleared();
	QStringList _eventFields(ssize_t row, QString *payload = nullptr) const;
	void _copyEvent(ssize_t row) const;
	void _readEventFields(ssize_t row, std::optional<EventFieldsReading> saved = {});

	void _searchBatch();
	std::optional<LiveSearchResults> _takeLiveSearchResults();
	bool _useCachedLiveSearchPrefix(bool requireComplete);
	bool _showCachedLiveSearch();
	QPair<const int *, const int *> _searchMatches() const;
	void _prepareSearchValueCache();
	bool _matchesSearchRow(int row, search_condition_func condition);
	bool _probeSearchMatch(int row, search_condition_func condition);
	int _probeSearchRows(int start, bool backward, search_condition_func condition, qint64 budgetNs);
	int _searchNearSelection(search_condition_func condition);
	void _prepareNearbySearchMatches(int row);
	void _setSearchExpanded(bool expanded, bool returnFocus = true);
	void _focusSearch();
	void _queueSearchRecount();
	void _startSearch(bool backward, SearchStart mode = SearchStart::SelectMatch);
	bool _isExactTimestampSearch() const;
	bool _isExactRowSearch() const;
	void _updateSearchInputHint();
	void _searchExactTimestamp(bool backward, bool selectMatch);
	void _searchExactRow(bool selectMatch);
	int _adjacentSearchMatch(int row, bool backward, bool complete) const;
	void _selectSearchMatch(int row);

	void _searchEditText(const QString &);

	void _graphFollowsChanged(int);

	void _search();

	void _next();

	void _prev();

	void _updateSearchCount(bool updateLabel = true);
	void _publishSearchFeedback();

	void _searchStop(bool publishFeedback);

	void _searchContinue();

	void _eventActivated(const QModelIndex &index);
	void _browseEvent(int row, bool followTimeline);

	void _onCustomContextMenu(const QPoint &);
	void _openSelectedEventContextMenu();
	void _openEventContextMenu(int proxyRow, const QPoint &point);

private slots:
	void _searchEdit(int);
};

#endif // _KS_TRACEVIEW_H
