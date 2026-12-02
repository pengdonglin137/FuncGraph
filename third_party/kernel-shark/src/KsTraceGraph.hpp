/* SPDX-License-Identifier: LGPL-2.1 */

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsTraceGraph.hpp
 *  @brief   KernelShark Trace Graph widget.
 */
#ifndef _KS_TRACEGRAPH_H
#define _KS_TRACEGRAPH_H

#include <functional>
#include <QGridLayout>
#include <QTimer>

#include <QPointer>

// KernelShark
#include "KsWidgetsLib.hpp"
#include "KsGLWidget.hpp"

/** Scroll area for the timeline tracks. */
class KsGraphScrollArea : public QScrollArea {
public:
	explicit KsGraphScrollArea(QWidget *parent = nullptr);
	void clearResizeAnchor() { _resizeAnchor = -1; }

	/**
	 * Scroll the tracks only when the wheel gesture is not for zooming.
	 */
	void wheelEvent(QWheelEvent *evt) override {
		if (evt->modifiers() == Qt::ControlModifier)
			evt->ignore();
		else
			QScrollArea::wheelEvent(evt);
	}

protected:
	void resizeEvent(QResizeEvent *event) override;
	void scrollContentsBy(int dx, int dy) override;

private:
	int _resizeAnchor = -1;
	bool _resizingViewport = false;
};

/**
 * The KsTraceViewer class provides a widget for interactive visualization of
 * trace data shown as time-series.
 */
class KsTraceGraph : public KsWidgetsLib::KsDataWidget
{
	Q_OBJECT
public:
	explicit KsTraceGraph(QWidget *parent = nullptr);
	enum class VisibleEventsMode { FixedRange, FollowTimeline };

	void loadData(KsDataStore *data, bool resetPlots);

	void setMarkerSM(KsDualMarkerSM *m);

	void reset();

	/** Get the KsGLWidget object. */
	KsGLWidget *glPtr() {return &_glWindow;}

	void markEntry(size_t);

	void cpuReDraw(int sd, QVector<int> cpus);

	void taskReDraw(int sd, QVector<int> pids);

	void comboReDraw(int sd, QVector<int> v);

	void addCPUPlot(int sd, int cpu);

	void addTaskPlot(int sd, int pid);

	void removeCPUPlot(int sd, int cpu);

	void removeTaskPlot(int sd, int pid);

	void update(KsDataStore *data,
		    KsDataStore::UpdateKind kind = KsDataStore::UpdateKind::Rows);

	void updateGeom();
#define KS_HAS_TASK_TIMELINE_POSITIONED_LAYOUT 1
	void updateGeomAndPosition(const std::function<void()> &positionScroll);
	int fullTimelineHeight() const { return _fullTimelineHeight; }
	bool showsCollapsedCpuHint() const { return !_collapsedCpuHint.isHidden(); }
#define KS_HAS_COMPACT_POINTER_NAVIGATION 1
#define KS_HAS_SHARED_TIMELINE_READOUTS 1
#define KS_HAS_STABLE_TASK_TIMELINE_SURFACE 1
	void setTaskTimelineSurface(bool enabled) { _taskTimelineSurface = enabled; }
	void scrollToTaskExtension();
	void scrollToTaskExtensionLane(int offset);
	int timelineScrollTop() const;
	QAction *cpuTracksAction() { return &_cpuTracksAction; }
#define KS_HAS_NATIVE_TRACK_FINDER 1
	QAction *findTrackAction() { return &_findTrackAction; }
#define KS_HAS_TASK_FINDER_ANALYSIS 1
#define KS_HAS_TIMELINE_NOTICE_ANCHOR 1
	QWidget *timelineNoticeAnchor();
	void setTimelinePlaceholderCovered(bool covered);
#define KS_HAS_TIMELINE_TOOLBAR_EXTENSION 1
	void addTimelineToolbarAction(QAction *action);
#define KS_HAS_LABELED_TIMELINE_ACTION 1
	void addLabeledTimelineToolbarAction(QAction *action);

	void resizeEvent(QResizeEvent* event) override;
	void hideEvent(QHideEvent *event) override;

	bool eventFilter(QObject* obj, QEvent* evt) override;

signals:
	void fullTimelineHeightChanged();
	void timelineNoticeAnchorChanged();
	void browseVisibleEventsRequested(VisibleEventsMode mode, int64_t first, int64_t last);
	void browseTrackColumnRequested(int64_t first, int64_t last, int stream, int cpu, int pid);
	void prepareTaskContextMenu(QMenu *menu, int stream, int pid);
	void openTaskAnalysisRequested(int stream, int pid);
	/**
	 * This signal is emitted in the case of a right mouse button click or
	 * in the case of a double click over an empty area (no visible
	 * KernelShark entries).
	 */
	void deselect();

private:
	void _setCpuTracksExpanded(bool expanded);
	void _findTrack();
	void _resizePlotSurface(const std::function<void()> &positionScroll = {});
	void _movePlotSurface();
	void _movePlotSurfaceForHeight(int surfaceHeight);

	enum class Navigation { ZoomIn, ZoomOut, PanLeft, PanRight };
	void _startNavigation(QPushButton *button, Navigation action);
	bool _stepNavigation();
	void _stopNavigation();

	void _quickZoomIn();

	void _quickZoomOut();

	void _resetPointer(int64_t ts, int sd, int cpu, int pid);

	void _setPointerInfo(size_t);

	void _clearPointer();
	void _setPointerSummary(const QString &summary);

	void _selfUpdate();

	void _markerReDraw();

	void _onCustomContextMenu(const QPoint &point);
	void _toggleTrackPin(int stream, int cpu, int pid);
	int _updateNavigationRows();


	enum class NavigationLayout { Unknown, Wide, Compact, Stacked, SharedReadouts };
	NavigationLayout _navigationLayout = NavigationLayout::Unknown;
	QWidget		_navigationControls, _markerControls, _pointerBar;
	QGridLayout	_navigationRows;
	QBoxLayout	_markerRows;
	QToolBar	_navigationBar, _markerBar, _markerDeltaBar;
	QPointer<QAction> _labeledNavigationAction;
	QAction		_cpuTracksAction;
	QAction		_findTrackAction;
	QLabel		_collapsedCpuHint;

	QPushButton	_zoomInButton, _quickZoomInButton;

	QPushButton	_zoomOutButton, _quickZoomOutButton;

	QPushButton	_scrollLeftButton, _scrollRightButton;

	QLabel	_labelP1, _labelP2;
	QLabel	*_pointerInfo;
	ssize_t _pointerRow = -1;

	QTimer			_surfaceResizeTimer;
	bool			_taskTimelineSurface = false;
	int			_fullTimelineHeight = 0;
	KsGraphScrollArea	_scrollArea;
	QWidget			_scrollCanvas;

	KsGLWidget	_glWindow;

	QWidget		*_timeRuler;

	QVBoxLayout	_layout;

	KsDualMarkerSM	*_mState;

	KsDataStore 	*_data;

	QTimer _navigationRepeat;
	QPushButton *_heldNavigation = nullptr;
	Navigation _navigationAction = Navigation::ZoomIn;
	double _navigationZoom = .01;
};

#endif // _KS_TRACEGRAPH_H
