/* SPDX-License-Identifier: LGPL-2.1 */

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsMainWindow.hpp
 *  @brief   KernelShark GUI main window.
 */

#ifndef _KS_MAINWINDOW_H
#define _KS_MAINWINDOW_H

#include <optional>

// Qt
#include <QComboBox>
#include <QHash>
#include <QMainWindow>
#include <QLocalServer>
#include <QPointer>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QVector>

// KernelShark
#include "KsTraceViewer.hpp"
#include "KsTraceGraph.hpp"
#include "KsWidgetsLib.hpp"
#include "KsPlugins.hpp"
#include "KsSession.hpp"
#include "KsUtils.hpp"

class QListWidget;
class QLabel;
class QHBoxLayout;

/**
 * The KsMainWindow class provides Main window for the KernelShark GUI.
 */
class KsMainWindow : public QMainWindow
{
	Q_OBJECT
public:
	explicit KsMainWindow(QWidget *parent = nullptr);

	~KsMainWindow();

	void loadDataFile(const QString &fileName);

	void appendDataFile(const QString &fileName);

	void loadSession(const QString &fileName);

	void restoreLastSession();

	QString lastSessionFile();

	/**
	 * @brief Register a list of plugins.
	 *
	 * @param plugins: Provide here the names of the plugin (as in the
 *			   CMake-generated header file) or the names of the
 *			   plugin's library files (.so including path).
 * 			   The names must be comma separated.
	 */
	void registerPlugins(const QString &plugins)
	{
		_plugins.registerPlugins(plugins);
	}

	/**
	 * @brief Unregister a list pf plugins.
	 *
	 * @param pluginNames: Provide here a comma separated list of plugin
	 *		       names (as in the CMake-generated header file).
	 */
	void unregisterPlugins(const QString &pluginNames)
	{
		_plugins.unregisterPlugins(pluginNames);
	}

	/**
	 * @brief Register a given plugin to given Data streams.
	 *
	 * @param pluginName: The name of the plugin to register.
	 * @param streamIds: Vector of Data stream identifiers.
	 */
	void registerPluginToStream(const QString &pluginName, QVector<int> streamIds)
	{
		_plugins.registerPluginToStream(pluginName, streamIds);
	}

	/**
	 * @brief Unregister a given plugin from given Data streams.
	 *
	 * @param pluginName: The name of the plugin to unregister.
	 * @param streamIds: Vector of Data stream identifiers.
	 */
	void unregisterPluginFromStream(const QString &pluginName, QVector<int> streamIds)
	{
		_plugins.unregisterPluginFromStream(pluginName, streamIds);
	}

	void setCPUPlots(int sd, QVector<int> cpus);

	void setTaskPlots(int sd, QVector<int> pids);

	void resizeEvent(QResizeEvent* event);

	/** Set the Full Screen mode. */
	void setFullScreenMode(bool f) {
		if ((!isFullScreen() && f) || (isFullScreen() && !f) )
			_changeScreenMode();
	}

	void addPluginMenu(QString place, pluginActionFunc action);

#define KS_HAS_COMMAND_PALETTE 1
	void registerPaletteCommand(QAction *action, const QString &area,
				    const QString &keywords = {}, const QString &label = {},
				    bool needsTrace = true);

	/** Get the KsTraceGraph object. */
	KsTraceGraph *graphPtr() {return &_graph;}

	/** Get the KsTraceViewer object. */
	KsTraceViewer *viewPtr() {return &_view;}

	/** Get the KsWorkInProgress object. */
	KsWidgetsLib::KsWorkInProgress *wipPtr() {return &_workInProgress;}

	void markEntry(ssize_t row, DualMarkerState st);

	void markEntry(const kshark_entry *e, DualMarkerState st);

#define KS_HAS_FUNCGRAPH_BRIDGE 1
	const KsDataStore *traceDataStore() const {return &_data;}
	KsDualMarkerSM *traceMarkers() {return &_mState;}
	void revealTraceRow(size_t row);
#define KS_HAS_VIEWPORT_NEUTRAL_SELECTION 1
	void selectTraceRow(size_t row);

#define KS_HAS_TRACE_DETAILS 1
#define KS_HAS_TRACE_DETAILS_GROW 1
#define KS_HAS_TRACE_WORKSPACE_FOCUS 1
#define KS_HAS_TRACE_DETAILS_SESSION_PAGE 1
	void addTraceDetailsTab(QWidget *page, const QString &title, const QString &sessionKey = {});
#define KS_HAS_ADAPTIVE_TRACE_DETAILS 1
	void setTraceDetailsFillSpace(QWidget *page);
#define KS_HAS_CAPPED_TRACE_DETAILS 1
	void setTraceDetailsFillSpace(QWidget *page, int maximumPercent);
	void showTraceDetailsTab(QWidget *page);
#define KS_HAS_TIMELINE_DETAILS_RETURN 1
	void showTraceDetailsFromTimeline(QWidget *page, bool focusPage = true);

#define KS_HAS_TRACE_DETAILS_RETURN 1
	void visitOriginalTraceRow(size_t row, QWidget *origin);
	void visitOriginalTraceRow(size_t row, QWidget *origin, bool moveViewport);
	void visitAnalysisTraceRow(size_t row, QWidget *analysis);
#define KS_HAS_EVENT_ORIGIN_PRESERVATION 1
	void visitTraceRowPreservingEventOrigin(size_t row, QWidget *origin, QWidget *returnFocus = nullptr);
#define KS_HAS_TRACE_SLICE_EVENTS 1
	void visitTraceSliceEvents(int64_t first, int64_t last);
	void visitTraceSliceEvents(int64_t first, int64_t last, int clockStream);
#define KS_HAS_TRACE_RANGE_EVENTS 1
	void visitTraceRangeEvents(int64_t first, int64_t last, QWidget *origin = nullptr);
#define KS_HAS_CLOCK_BOUND_EVENTS_RANGE 1
	void visitTraceRangeEvents(int64_t first, int64_t last, QWidget *origin, int clockStream);
#define KS_HAS_TRACE_TASK_SLICE_EVENTS 1
	void visitTraceTaskSliceEvents(int64_t first, int64_t last, int stream, int pid);
	void clearTraceDetailsReturn(QWidget *origin = nullptr);

#define KS_HAS_RETURN_TO_EVENT 1
#define KS_HAS_TRACE_DETAILS_KEYBOARD_RETURN 1
#define KS_HAS_TRACE_DETAILS_LOCAL_BACK 1
	void setTraceDetailsLocalBack(QWidget *page, QAction *action);
#define KS_HAS_TRACE_DETAILS_COLUMN_ACTION 1
	void setTraceDetailsColumnsAction(QWidget *page, const QString &key, QAction *action);
	void offerReturnToEvent(size_t row, QWidget *destination);
#define KS_HAS_EVENT_RETURN_SCROLL 1
	struct EventScroll {
		ssize_t top;
		int horizontal;
		int clippedPixels = 0;
		int wideHorizontal = -1;
	};
	EventScroll eventScroll() const;
	void offerReturnToEvent(size_t row, QWidget *destination, EventScroll scroll);
#define KS_HAS_EVENT_FIELDS_RETURN 1
	void offerReturnToEventFields(size_t row, QWidget *destination, EventScroll scroll,
				      const KsTraceViewer::EventFieldsReading &fields);
#define KS_HAS_TRACE_DETAILS_NAVIGATION 1
#define KS_HAS_TRACE_DETAILS_ROW_RETURN 1
	void offerReturnToTraceDetails(QWidget *origin, QWidget *destination, QWidget *focus, ssize_t row = -1);
#define KS_HAS_TRACE_DETAILS_LINK_HISTORY 1
	void showLinkedTraceDetailsTab(QWidget *origin, QWidget *destination, QWidget *focus);
	void showLinkedTraceDetailsTab(QWidget *origin, QWidget *destination, QWidget *focus, ssize_t row);

#define KS_HAS_START_PAGE_SESSION_RESTORE 1
#define KS_HAS_SESSION_EXTENSIONS 1
#define KS_HAS_TRACE_APPEND_NOTIFICATION 1
#define KS_HAS_STARTUP_MODES 1
#define KS_HAS_EVENT_LOCATE_VIEW_ORIGIN 1
#define KS_HAS_EVENT_SCOPE_VIEW_ORIGIN 1

signals:
	void traceSessionSaving(QJsonObject &extensions);
	void traceSessionRestored(const QJsonObject &extensions);
	void traceRowsAppending();
	void traceRowsLoading();
	void traceRowsLoaded();
	void traceWindowClosing();
	void traceRowRevealed(size_t row);
	void traceRowRestored(size_t row);
	void traceEventLocated(size_t row, int64_t previousMin, int64_t previousMax, int previousScroll);
	void traceEventScopePanned(int64_t previousMin, int64_t previousMax, int previousScroll);

protected:
	bool eventFilter(QObject *object, QEvent *event) override;
	void dragEnterEvent(QDragEnterEvent *event) override;
	void dragMoveEvent(QDragMoveEvent *event) override;
	void dropEvent(QDropEvent *event) override;

private:
	class WorkspaceSplitter : public QSplitter {
	public:
		using QSplitter::QSplitter;
		void stepDivider(int delta);
	protected:
		QSplitterHandle *createHandle() override;
	};

	QStackedWidget	_workspace;
	QWidget		_startPage;
	QPushButton	*_startOpen = nullptr;
	QListWidget	*_recentTraces = nullptr;
	QLabel		*_recentHint = nullptr;
	QMenu		*_recentMenu = nullptr;
	bool		_loadingTrace = false;
	WorkspaceSplitter _splitter;
	QWidget		_traceDetails;
	QTabBar		_traceDetailsTabs;
	class DetailsPagePicker : public QComboBox {
	public:
		bool browsing() const { return _browsing; }

	protected:
		void keyPressEvent(QKeyEvent *event) override;
		void wheelEvent(QWheelEvent *event) override;

	private:
		bool _browsing = false;
	};
	DetailsPagePicker _traceDetailsPicker;
	QHBoxLayout	*_traceDetailsHeader = nullptr;
	class TraceDetailsStack : public QStackedWidget {
	public:
		TraceDetailsStack();
		QSize minimumSizeHint() const override;
	};
	TraceDetailsStack _traceDetailsPages;
	QToolButton	_traceDetailsToggle;
	QAction		_traceWorkspaceFocus;
	struct PaletteCommand {
		QPointer<QAction> action;
		QString area, keywords, label;
		bool needsTrace;
	};
	QVector<PaletteCommand> _paletteCommands;
	QAction		_traceDetailsPreviousPage;
	QAction		_traceDetailsNextPage;
	QToolButton	_traceDetailsGrowButton;
	QAction		_traceDetailsGrowAction;
	QToolButton	_traceDetailsSideButton;
	QAction		_traceDetailsSideAction;
	QToolButton	_traceDetailsReturn;
	QAction		_traceDetailsBack;
	struct EventReturnScroll {
		const kshark_entry *top;
		int horizontal, clippedPixels, wideHorizontal;
	};
	struct TraceDetailsReturn {
		QPointer<QWidget> page, destination, focus;
		const kshark_entry *entry;
		std::optional<EventReturnScroll> scroll;
		std::optional<KsTraceViewer::EventFieldsReading> fields;
		std::optional<bool> timelineWasCollapsed = {};
	};
	QVector<TraceDetailsReturn> _traceDetailsReturns;
	QHash<QWidget *, QPointer<QAction>> _traceDetailsLocalBack;
	struct TraceDetailsColumns {
		QString key;
		QPointer<QAction> action;
	};
	QHash<QWidget *, TraceDetailsColumns> _traceDetailsColumns;
	QJsonObject _traceDetailsSessionColumns;
	inline static const QList<int> defaultTraceDetailsSplit = {2, 1};
	inline static constexpr double defaultTraceDetailsSidePercent = 38.0;
	inline static constexpr auto traceDetailsFillSpaceProperty = "ksTraceDetailsFillSpace";
	inline static constexpr auto traceDetailsSessionKeyProperty = "ksTraceDetailsSessionKey";
	QList<int>	_traceDetailsSplit = defaultTraceDetailsSplit;
	double		_traceDetailsSidePercent = defaultTraceDetailsSidePercent;
	bool		_traceDetailsFitPending = false;
	bool		_traceDetailsInitialized = false;
	bool		_traceDetailsGrown = false;
	bool		_traceDetailsSessionLayout = false;
	QTimer		_traceDetailsPreferenceWrite;
	void _visitOriginalTraceRow(size_t row, QWidget *origin, bool moveViewport, bool preserveEventOrigin,
				   QWidget *returnFocus = nullptr);
	void _visitTraceSliceEvents(int64_t first, int64_t last, std::optional<KsFilterProxyModel::TaskKey> task, int clockStream = -1);
	void _focusEventsFromTimeline();
	void _showLinkedTraceDetailsTab(QWidget *origin, QWidget *destination, QWidget *focus,
					bool preserveEventOrigin, ssize_t row = -1);
	void _offerTraceDetailsReturn(QWidget *page, QWidget *destination, QWidget *focus, ssize_t row = -1,
				     bool preserveEventOrigin = false, std::optional<EventScroll> scroll = {},
				     std::optional<KsTraceViewer::EventFieldsReading> fields = {});
	bool _trimTraceDetailsReturns(QWidget *page);
	void _updateTraceDetailsReturn();
	void _updateTraceDetailsBackShortcut();
	void _adaptTraceDetailsHeader(int availableWidth);

	/** GUI session. */
	KsSession	_session;

	/** Data Manager. */
	KsDataStore	_data;
	struct RowAnchors {
		const kshark_entry *markerA;
		const kshark_entry *markerB;
		KsTraceViewer::ReadingPosition events;
	};
	std::optional<RowAnchors> _reorderAnchors;

	/** Widget for reading and searching in the trace data. */
	KsTraceViewer	_view;

	/** Widget for graphical visualization of the trace data. */
	KsTraceGraph	_graph;

	/** Dual Marker State Machine. */
	KsDualMarkerSM	_mState;

	/** Plugin manager. */
	KsPluginManager	_plugins;

	/** The process used to record trace data. */
	QProcess	_capture;

	/** Local Server used for comunucation with the Capture process. */
	QLocalServer	_captureLocalServer;

	// File menu.
	QAction		_openAction;

	QAction		_appendAction;

	QAction		_restoreSessionAction;

	QAction		_importSessionAction;

	QAction		_exportSessionAction;

	QAction		_quitAction;

	// Filter menu.
	QCheckBox	*_graphFilterSyncCBox;

	QCheckBox	*_listFilterSyncCBox;

	QAction		_showEventsAction;

	QAction		_showTasksAction;

	QAction		_showCPUsAction;

	QAction		_advanceFilterAction;

	QAction		_clearAllFilters;

	// Plots menu.
	QAction		_cpuSelectAction;

	QAction		_taskSelectAction;

	// Tools menu.
	QAction		_managePluginsAction;

	QAction		_addPluginsAction;

	QAction		_captureAction;

	QAction		_addOffcetAction;

	QWidgetAction	_colorAction;

	QWidget		_colSlider;

	QSlider		_colorPhaseSlider;

	QAction		_fullScreenModeAction;

	// Help menu.
	QAction		_aboutAction;

	QAction		_contentsAction;

	QAction		_bugReportAction;

	QShortcut	_deselectShortcut;

	QString		_lastDataFilePath, _lastConfFilePath, _lastPluginFilePath;

	QSettings	_settings;
	QSettings	_workspacePreferences;

	QMetaObject::Connection		_captureErrorConnection;

	// Status bar.
	KsWidgetsLib::KsWorkInProgress	_workInProgress;

	bool	_updateSessionSize;

	bool _load(const QString& fileName, bool append);
	const kshark_entry *_entryAtTraceRow(ssize_t row) const;
	RowAnchors _captureRowAnchors();
	void _restoreRowAnchors(const RowAnchors &anchors);
	void _initStartPage();
	void _focusStartPage();
	void _showTraceWorkspace(bool hasTrace);
	void _initWorkspaceSplit();
	QStringList _recentTracePaths();
	void _refreshRecentTraces();
	void _openRecentTrace(const QString &path);
	void _rememberTrace(const QString &path);

	void _open();

	void _append();

	void _importSession();

	void _exportSession();

	void _listFilterSync(int state);

	void _graphFilterSync(int state);

	void _presetCBWidget(kshark_hash_id *showFilter,
			     kshark_hash_id *hideFilter,
			     KsWidgetsLib::KsCheckBoxWidget *cbw);

	void _applyFilter(int sd, QVector<int> all, QVector<int> show,
			  std::function<void(int, QVector<int>)> posFilter,
			  std::function<void(int, QVector<int>)> negFilter);

	void _showEvents();

	void _showTasks();

	void _showCPUs();

	void _advancedFiltering();

	void _clearFilters();

	void _cpuSelect();

	void _taskSelect();

	void _pluginSelect();

	void _pluginAdd();

	void _record();

	void _offset();

	void _setColorPhase(int);

	void _changeScreenMode();

	void _aboutInfo();

	void _contents();

	void _bugReport();

	void _captureStarted();

	void _captureError(QProcess::ProcessError error);

	void _captureErrorMessage(QProcess *capture);

	void _readSocket();

	void _splitterMoved(int pos, int index);
	void _initTraceDetails();
	void _loadTraceDetailsPreferences(bool defaultRight);
	void _saveTraceDetailsPreferences();
	void _flushTraceDetailsPreferences();
	bool _fullTraceDetailsColumns(const QString &key) const;
	void _restoreTraceDetailsColumns(const QJsonObject &columns = {});
	void _restoreTraceDetailsPage(const QJsonObject &layout);
	void _switchTraceWorkspaceFocus();
	void _stepTraceDetailsPage(int step);
	void _focusTraceDetailsPage();
	void _focusTraceDetailsPage(QWidget *target);
	void _focusChosenTraceDetailsPage(int index);
	void _updateTraceDetailsPageActions();
	void _resetTraceDetailsSplit();
	void _setTraceDetailsExpanded(bool expanded);
	void _setTraceDetailsGrown(bool grown);
	void _updateTraceDetailsGrowControl(bool grown);
	void _updateTraceDetailsPlacement();
	int _traceDetailsExtent() const;
	int _traceDetailsAvailable() const;
	int _preferredTraceDetailsExtent(int available) const;
	int _grownTraceDetailsExtent(int available) const;
	int _regularTraceDetailsHeight(int available) const;
	int _preferredTraceDetailsHeight(int available) const;
	bool _traceDetailsFillsSpace() const;
	int _traceDetailsFillLimit() const;
	void _scheduleTraceDetailsSplit();
	void _applyTraceDetailsSplit();
	void showEvent(QShowEvent *event) override;
	void closeEvent(QCloseEvent *event) override;

	void _createActions();

	void _createMenus();

	void _showCommandPalette();

	void _initCapture();

	void _updateSession();

	void _resizeEmpty();

	void _error(const QString &text,
		    const QString &errCode,
		    bool resize);

	void _deselectActive();

	void _deselectA();

	void _deselectB();

	void _rootWarning();

	void _updateFilterMenu();

	void _filterSyncCBoxUpdate(kshark_context *kshark_ctx);

	QString _getCacheDir(bool create = true);

private slots:
	void _captureFinished(int, QProcess::ExitStatus);
};

#endif // _KS_MAINWINDOW_H
