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

// KernelShark
#include "KsWidgetsLib.hpp"
#include "KsGLWidget.hpp"

/**
 * Scroll Area class, needed in order to reimplemented the handler for mouse
 * wheel events.
 */
class KsGraphScrollArea : public QScrollArea {
public:
	/** Create a default Scroll Area. */
	explicit KsGraphScrollArea(QWidget *parent = nullptr)
	: QScrollArea(parent) {}

	/**
	 * Reimplemented handler for mouse wheel events. All mouse wheel
	 * events will be ignored.
	 */
	void wheelEvent(QWheelEvent *evt) {
		if (QApplication::keyboardModifiers() != Qt::ControlModifier)
			QScrollArea::wheelEvent(evt);
	}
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
#define KS_HAS_COMPACT_POINTER_NAVIGATION 1
#define KS_HAS_SHARED_TIMELINE_READOUTS 1
#define KS_HAS_STABLE_TASK_TIMELINE_SURFACE 1
	void setTaskTimelineSurface(bool enabled) { _taskTimelineSurface = enabled; }
	void scrollToTaskExtension();
	void scrollToTaskExtensionLane(int offset);
	QAction *cpuTracksAction() { return &_cpuTracksAction; }
#define KS_HAS_TIMELINE_TOOLBAR_EXTENSION 1
	void addTimelineToolbarAction(QAction *action);

	void resizeEvent(QResizeEvent* event) override;
	void hideEvent(QHideEvent *event) override;

	bool eventFilter(QObject* obj, QEvent* evt) override;

signals:
	void prepareTaskContextMenu(QMenu *menu, int stream, int pid);
	/**
	 * This signal is emitted in the case of a right mouse button click or
	 * in the case of a double click over an empty area (no visible
	 * KernelShark entries).
	 */
	void deselect();

private:
	void _setCpuTracksExpanded(bool expanded);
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
	int _updateNavigationRows();

	QString _t2str(uint64_t sec, uint64_t usec);

	enum class NavigationLayout { Unknown, Wide, Compact, Stacked, SharedReadouts };
	NavigationLayout _navigationLayout = NavigationLayout::Unknown;
	QWidget		_navigationControls, _markerControls, _pointerBar;
	QGridLayout	_navigationRows;
	QBoxLayout	_markerRows;
	QToolBar	_navigationBar, _markerBar, _markerDeltaBar;
	QAction		_cpuTracksAction;
	QLabel		_collapsedCpuHint;

	QPushButton	_zoomInButton, _quickZoomInButton;

	QPushButton	_zoomOutButton, _quickZoomOutButton;

	QPushButton	_scrollLeftButton, _scrollRightButton;

	QLabel	_labelP1, _labelP2;
	QLabel	*_pointerInfo;
	ssize_t _pointerRow = -1;

	QTimer			_surfaceResizeTimer;
	bool			_taskTimelineSurface = false;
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
