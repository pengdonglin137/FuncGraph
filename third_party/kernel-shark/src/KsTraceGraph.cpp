// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsTraceGraph.cpp
 *  @brief   KernelShark Trace Graph widget.
 */

#include <algorithm>
#include <limits>

#include <QApplication>
#include <QPainter>
#include <QScrollBar>
#include <QToolButton>

// KernelShark
#include "KsUtils.hpp"
#include "KsDualMarker.hpp"
#include "KsTraceGraph.hpp"
#include "KsQuickContextMenu.hpp"

namespace {
constexpr int navigationHoldDelay = 200;
constexpr int navigationStepDelay = 33;

QString traceEntryText(char *value)
{
	const auto text = QString::fromLocal8Bit(value);
	free(value);
	return text;
}

class PointerInfoLabel final : public QLabel {
public:
	explicit PointerInfoLabel(QWidget *parent) : QLabel(parent)
	{
		setObjectName(QStringLiteral("trace-pointer-event-info"));
		setAccessibleName(tr("Hovered event info"));
		setTextFormat(Qt::PlainText);
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.setPen(palette().color(QPalette::WindowText));
		const auto area = contentsRect();
		painter.drawText(area, Qt::AlignLeft | Qt::AlignVCenter,
				 painter.fontMetrics().elidedText(text(), Qt::ElideRight, area.width()));
	}
};

class TimeRuler final : public QWidget {
public:
	TimeRuler(KsGLWidget *graph, QWidget *parent) : QWidget(parent), _graph(graph)
	{
		setObjectName(QStringLiteral("trace-time-ruler"));
		setAccessibleName(tr("Trace time ruler"));
		setFixedHeight(fontMetrics().height() + 14);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.fillRect(rect(), palette().color(QPalette::Base));
		const auto *histo = _graph->model()->histo();
		if (_graph->isEmpty() || !histo->n_bins || histo->bin_size <= 0)
			return;

		const int left = mapFromGlobal(_graph->mapToGlobal(QPoint(_graph->timePlotLeft(), 0))).x();
		const int plotWidth = histo->n_bins;
		const int baseline = height() - 7;
		const auto textColor = palette().color(QPalette::Text);
		const auto lineColor = palette().color(QPalette::Mid);
		const auto metrics = painter.fontMetrics();
		const int right = left + plotWidth;
		const int labelGap = metrics.horizontalAdvance(QLatin1Char('0')) * 2;
		const int64_t span = histo->max - histo->min;
		if (span <= 0)
			return;
		const int64_t step = readableTickStep(metrics, histo, labelGap);
		const int decimals = tickDecimals(step);
		paintTitle(painter, left, baseline - 5, !ksmodel_can_zoom_in(histo));

		painter.setPen(lineColor);
		painter.drawLine(left, baseline, right, baseline);
		painter.drawLine(left, baseline, left, baseline + 5);
		painter.drawLine(right, baseline, right, baseline + 5);
		const auto remainder = histo->min % step;
		const auto first = remainder > 0 ? step - remainder : -remainder;
		int nextLabel = left;
		for (auto offset = first; offset < span;) {
			const int tickX = left + ksmodel_time_to_bin(histo, histo->min + offset);
			const auto label = formatTime(histo->min + offset, decimals);
			const auto ink = metrics.boundingRect(label);
			const int labelLeft = tickX - ink.width() / 2;
			if (labelLeft >= nextLabel && labelLeft + ink.width() <= right) {
				painter.setPen(lineColor);
				painter.drawLine(tickX, baseline, tickX, baseline + 5);
				painter.setPen(textColor);
				painter.drawText(labelLeft - ink.left(), baseline - 5, label);
				nextLabel = labelLeft + ink.width() + labelGap;
			}
			if (step >= span - offset)
				break;
			offset += step;
		}
		if (nextLabel == left) {
			const auto label = formatTime(histo->min, 9);
			const auto ink = metrics.boundingRect(label);
			if (ink.width() <= plotWidth) {
				painter.setPen(textColor);
				painter.drawText(left - ink.left(), baseline - 5, label);
			}
		}
	}

private:
	void paintTitle(QPainter &painter, int left, int baseline, bool maxZoom)
	{
		const auto unitLabel = tr("Time (s)");
		constexpr int margin = 8;
		const int available = left - 2 * margin;
		painter.setPen(palette().color(QPalette::Text));
		if (maxZoom) {
			auto compactFont = painter.font();
			compactFont.setPixelSize(qMax(1, (height() - 5) * 2 / 5));
			const QFontMetrics compactMetrics(compactFont, painter.device());
			const int titleHeight = 2 * compactMetrics.height() + 1;
			const auto zoomLabel = tr("Max · 1 ns window");
			const auto scale = compactMetrics.horizontalAdvance(zoomLabel) <= available ? zoomLabel : tr("Max · 1 ns");
			if (titleHeight <= height() &&
			    qMax(compactMetrics.horizontalAdvance(unitLabel), compactMetrics.horizontalAdvance(scale)) <= available) {
				const int topBaseline = (height() - titleHeight) / 2 + compactMetrics.ascent();
				painter.save();
				painter.setFont(compactFont);
				painter.drawText(margin, topBaseline, unitLabel);
				painter.drawText(margin, topBaseline + compactMetrics.height() + 1, scale);
				painter.restore();
				return;
			}
		}
		if (painter.fontMetrics().horizontalAdvance(unitLabel) <= available)
			painter.drawText(margin, baseline, unitLabel);
	}

	static int64_t tickStep(int64_t target)
	{
		int64_t factor = 1;
		while (factor <= target / 10)
			factor *= 10;
		for (const int scale : {1, 2, 5, 10})
			if (factor <= std::numeric_limits<int64_t>::max() / scale && factor * scale >= target)
				return factor * scale;
		return target;
	}

	static int tickDecimals(int64_t step)
	{
		int decimals = 9;
		for (; decimals > 0 && step % 10 == 0; step /= 10)
			--decimals;
		return decimals;
	}

	static int64_t readableTickStep(const QFontMetrics &metrics,
					const kshark_trace_histo *histo, int labelGap)
	{
		auto widestDigit = QLatin1Char('0');
		for (char digit = '1'; digit <= '9'; ++digit)
			if (metrics.horizontalAdvance(QLatin1Char(digit)) > metrics.horizontalAdvance(widestDigit))
				widestDigit = QLatin1Char(digit);
		const auto units = [widestDigit](int64_t time) {
			auto sample = formatTime(time, 0);
			for (int index = 0; index < sample.size(); ++index)
				if (sample.at(index).isDigit())
					sample[index] = widestDigit;
			return sample;
		};
		const auto firstUnits = units(histo->min), lastUnits = units(histo->max);
		const auto span = histo->max - histo->min;
		constexpr int maxIntervals = 10;
		auto step = tickStep(1 + (span - 1) / maxIntervals);
		while (step < span) {
			const int decimals = tickDecimals(step);
			const auto fraction = decimals ? QLatin1Char('.') + QString(decimals, widestDigit) : QString();
			const int width = qMax(metrics.boundingRect(firstUnits + fraction).width(),
					       metrics.boundingRect(lastUnits + fraction).width());
			if (ksmodel_time_to_bin(histo, histo->min + step) >= width + labelGap)
				break;
			step = tickStep(step + 1);
		}
		return step;
	}

	static QString formatTime(int64_t time, int decimals)
	{
		const auto magnitude = time < 0 ? uint64_t(-(time + 1)) + 1 : uint64_t(time);
		constexpr uint64_t nsPerSecond = 1000000000;
		const auto seconds = (time < 0 ? QStringLiteral("−") : QString()) + QString::number(magnitude / nsPerSecond);
		if (!decimals)
			return seconds;
		const auto fraction = QStringLiteral("%1").arg(magnitude % nsPerSecond, 9, 10, QLatin1Char('0'));
		return seconds + QLatin1Char('.') + fraction.left(decimals);
	}

	KsGLWidget *_graph;
};
}

/** Create a default (empty) Trace graph widget. */
KsTraceGraph::KsTraceGraph(QWidget *parent)
: KsWidgetsLib::KsDataWidget(parent),
  _navigationControls(this),
  _markerControls(&_navigationControls),
  _pointerBar(&_navigationControls),
  _navigationRows(&_navigationControls),
  _markerRows(QBoxLayout::LeftToRight, &_markerControls),
  _navigationBar(&_navigationControls),
  _markerBar(&_markerControls),
  _markerDeltaBar(&_markerControls),
  _cpuTracksAction(this),
  _collapsedCpuHint(this),
  _zoomInButton("+", this),
  _quickZoomInButton("++", this),
  _zoomOutButton("-", this),
  _quickZoomOutButton("- -", this),
  _scrollLeftButton("<", this),
  _scrollRightButton(">", this),
  _labelP1("Pointer: ", this),
  _labelP2("", this),
  _pointerInfo(new PointerInfoLabel(&_pointerBar)),
  _scrollArea(this),
  _glWindow(&_scrollCanvas),
  _timeRuler(new TimeRuler(&_glWindow, this)),
  _mState(nullptr),
  _data(nullptr)
{
	auto lamMakeNavButton = [&](QPushButton *b) {
		b->setMaximumWidth(FONT_WIDTH * 5);
		b->setFocusPolicy(Qt::TabFocus);
		_navigationBar.addWidget(b);
	};
	auto addHoldButton = [&](QPushButton *button, Navigation action, const QString &label) {
		lamMakeNavButton(button);
		button->setAccessibleName(label);
		button->setToolTip(tr("%1 (hold to repeat)").arg(label));
		button->installEventFilter(this);
		connect(button, &QPushButton::pressed, this, [=] { _startNavigation(button, action); });
		connect(button, &QPushButton::released, this, [=] {
			if (_heldNavigation == button)
				_stopNavigation();
		});
	};
	_navigationRepeat.setSingleShot(true);
	_navigationRepeat.setTimerType(Qt::PreciseTimer);
	connect(&_navigationRepeat, &QTimer::timeout, this, [this] {
		if (_stepNavigation() && _heldNavigation)
			_navigationRepeat.start(navigationStepDelay);
		else
			_stopNavigation();
	});

	_navigationControls.setObjectName(QStringLiteral("trace-navigation-controls"));
	_navigationRows.setContentsMargins(0, 0, 0, 0);
	_navigationRows.setSpacing(2);
	_navigationRows.setSizeConstraint(QLayout::SetNoConstraint);
	_navigationBar.setObjectName(QStringLiteral("trace-navigation-tools"));
	_navigationBar.setMaximumHeight(FONT_HEIGHT * 1.75);
	_navigationBar.setOrientation(Qt::Horizontal);
	_markerBar.setObjectName(QStringLiteral("trace-marker-tools"));
	_markerBar.setMaximumHeight(_navigationBar.maximumHeight());
	_markerBar.setOrientation(Qt::Horizontal);
	_markerDeltaBar.setObjectName(QStringLiteral("trace-marker-delta"));
	_markerDeltaBar.setMaximumHeight(_navigationBar.maximumHeight());
	_markerDeltaBar.setOrientation(Qt::Horizontal);
	_markerRows.setContentsMargins(0, 0, 0, 0);
	_markerRows.setSpacing(2);
	_markerRows.addWidget(&_markerBar, 0, Qt::AlignLeft);
	_markerRows.addWidget(&_markerDeltaBar, 0, Qt::AlignLeft);
	_cpuTracksAction.setObjectName(QStringLiteral("trace-cpu-tracks"));
	_cpuTracksAction.setCheckable(true);
	_navigationBar.addAction(&_cpuTracksAction);
	_navigationBar.addSeparator();
	connect(&_cpuTracksAction, &QAction::triggered, this, &KsTraceGraph::_setCpuTracksExpanded);
	_collapsedCpuHint.setObjectName(QStringLiteral("trace-cpu-tracks-hint"));
	_collapsedCpuHint.setText(tr("CPU tracks are collapsed. Expand CPUs or add a task plot from Events."));
	_collapsedCpuHint.setAlignment(Qt::AlignCenter);
	_collapsedCpuHint.setWordWrap(true);

	_pointerBar.setObjectName(QStringLiteral("trace-pointer-tools"));
	auto *pointerLayout = new QHBoxLayout(&_pointerBar);
	pointerLayout->setContentsMargins(4, 0, 4, 0);
	pointerLayout->setSpacing(4);
	pointerLayout->addWidget(&_labelP1);
	_labelP2.setObjectName(QStringLiteral("trace-pointer-time"));
	_labelP2.setFrameStyle(QFrame::Panel | QFrame::Sunken);
	_labelP2.setStyleSheet("QLabel {background-color : white; color: black}");
	_labelP2.setTextInteractionFlags(Qt::TextSelectableByMouse);
	_labelP2.setFixedWidth(FONT_WIDTH * 16);
	pointerLayout->addWidget(&_labelP2);
	pointerLayout->addWidget(_pointerInfo, 1);

	_glWindow.installEventFilter(this);

	connect(&_glWindow,	&KsGLWidget::select,
		this,		&KsTraceGraph::markEntry);

	connect(&_glWindow,	&KsGLWidget::found,
		this,		&KsTraceGraph::_setPointerInfo);

	connect(&_glWindow,	&KsGLWidget::notFound,
		this,		&KsTraceGraph::_resetPointer);

	_glWindow.setContextMenuPolicy(Qt::CustomContextMenu);
	connect(&_glWindow,	&QWidget::customContextMenuRequested,
		this,		&KsTraceGraph::_onCustomContextMenu);

	_scrollArea.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	_scrollArea.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
	_scrollArea.setWidget(&_scrollCanvas);
	_surfaceResizeTimer.setSingleShot(true);
	connect(&_surfaceResizeTimer, &QTimer::timeout, this, [this] { _resizePlotSurface(); });
	_scrollArea.viewport()->installEventFilter(this);
	connect(_scrollArea.verticalScrollBar(), &QScrollBar::valueChanged,
		this, &KsTraceGraph::_movePlotSurface);
	_glWindow.setExternalTimeRuler(_timeRuler);
	connect(_glWindow.model(), &QAbstractItemModel::modelReset, _timeRuler,
		[this] { _timeRuler->update(); });

	addHoldButton(&_scrollLeftButton, Navigation::PanLeft, tr("Pan left"));
	addHoldButton(&_zoomInButton, Navigation::ZoomIn, tr("Zoom in"));
	addHoldButton(&_zoomOutButton, Navigation::ZoomOut, tr("Zoom out"));
	addHoldButton(&_scrollRightButton, Navigation::PanRight, tr("Pan right"));

	_navigationBar.addSeparator();

	lamMakeNavButton(&_quickZoomInButton);
	_quickZoomInButton.setAccessibleName(tr("Zoom to 100 ns per bin"));
	_quickZoomInButton.setToolTip(_quickZoomInButton.accessibleName());
	connect(&_quickZoomInButton,	&QPushButton::pressed,
		this,			&KsTraceGraph::_quickZoomIn);

	lamMakeNavButton(&_quickZoomOutButton);
	_quickZoomOutButton.setAccessibleName(tr("Show the entire recording"));
	_quickZoomOutButton.setToolTip(_quickZoomOutButton.accessibleName());
	connect(&_quickZoomOutButton,	&QPushButton::pressed,
		this,			&KsTraceGraph::_quickZoomOut);

	_layout.addWidget(&_navigationControls);
	auto *plotLayout = new QVBoxLayout;
	plotLayout->setSpacing(0);
	plotLayout->addWidget(_timeRuler);
	plotLayout->addWidget(&_scrollArea, 1);
	plotLayout->addWidget(&_collapsedCpuHint, 1);
	_layout.addLayout(plotLayout);
	this->setLayout(&_layout);
	updateGeom();
}

/**
 * @brief Load and show trace data.
 *
 * @param data: Input location for the KsDataStore object.
 *	  	KsDataStore::loadDataFile() must be called first.
 * @param resetPlots: If true, all existing graphs are closed
 *		      and a default configuration of graphs is displayed
 *		      (all CPU plots). If false, the current set of graphs
 *		      is preserved.
 */
void KsTraceGraph::loadData(KsDataStore *data, bool resetPlots)
{
	_stopNavigation();
	_clearPointer();
	_data = data;
	_glWindow.loadData(data, resetPlots);
	updateGeom();
}

/** Connect the KsGLWidget widget and the State machine of the Dual marker. */
void KsTraceGraph::setMarkerSM(KsDualMarkerSM *m)
{
	_mState = m;
	_mState->placeInToolBar(&_markerBar, &_markerDeltaBar);
	_glWindow.setMarkerSM(m);
	_updateNavigationRows();
}

/** Reset (empty) the widget. */
void KsTraceGraph::reset()
{
	_stopNavigation();
	/* Reset (empty) the OpenGL widget. */
	_glWindow.reset();

	_clearPointer();

	_selfUpdate();
}

void KsTraceGraph::_selfUpdate()
{
	_markerReDraw();
	_glWindow.model()->update();
	updateGeom();
}

void KsTraceGraph::_quickZoomIn()
{
	_stopNavigation();
	if (_glWindow.isEmpty() || isBusy())
		return;

	/* Bin size will be 100 ns. */
	_glWindow.model()->quickZoomIn(100);
	if (_mState->activeMarker()._isSet &&
	    _mState->activeMarker().isVisible()) {
		/*
		 * Use the position of the active marker as
		 * a focus point of the zoom.
		 */
		uint64_t ts = _mState->activeMarker()._ts;
		_glWindow.model()->jumpTo(ts);
	}
}

void KsTraceGraph::_quickZoomOut()
{
	_stopNavigation();
	if (_glWindow.isEmpty() || isBusy())
		return;
	_glWindow.model()->quickZoomOut();
}

void KsTraceGraph::_startNavigation(QPushButton *button, Navigation action)
{
	_stopNavigation();
	_heldNavigation = button;
	_navigationAction = action;
	_navigationZoom = .01;
	if (_stepNavigation() && _heldNavigation)
		_navigationRepeat.start(navigationHoldDelay);
	else
		_stopNavigation();
}

void KsTraceGraph::_stopNavigation()
{
	_navigationRepeat.stop();
	if (_heldNavigation) {
		_heldNavigation->setDown(false);
		_heldNavigation = nullptr;
	}
}

QString KsTraceGraph::_t2str(uint64_t sec, uint64_t usec) {
	return QStringLiteral("%1.%2").arg(sec).arg(usec, 6, 10, QLatin1Char('0'));
}

void KsTraceGraph::_clearPointer()
{
	_pointerRow = -1;
	_labelP2.clear();
	_setPointerSummary({});
}

void KsTraceGraph::_setPointerSummary(const QString &summary)
{
	_pointerInfo->setText(summary);
	_pointerInfo->setAccessibleDescription(summary);
	_pointerInfo->setToolTip(summary.isEmpty() ? QString() : QStringLiteral("<qt>%1</qt>").arg(summary.toHtmlEscaped()));
}

void KsTraceGraph::_resetPointer(int64_t ts, int sd, int cpu, int pid)
{
	kshark_entry entry{};
	uint64_t sec, usec;
	_pointerRow = -1;

	entry.cpu = cpu;
	entry.pid = pid;
	entry.stream_id = sd;

	if (ts < 0)
		ts = 0;

	kshark_convert_nano(ts, &sec, &usec);
	_labelP2.setText(_t2str(sec, usec));

	if (pid > 0 && cpu >= 0) {
		struct kshark_context *kshark_ctx(NULL);

		if (!kshark_instance(&kshark_ctx))
			return;

		_setPointerSummary(QStringLiteral("%1-%2 · CPU %3").arg(traceEntryText(kshark_get_task(&entry))).arg(pid).arg(cpu));
	} else {
		_setPointerSummary({});
	}
}

void KsTraceGraph::_setPointerInfo(size_t row)
{
	if (!_data || row >= size_t(_data->size()) || ssize_t(row) == _pointerRow)
		return;
	_pointerRow = row;
	const auto *entry = _data->rows()[row];
	uint64_t sec, usec;
	kshark_convert_nano(entry->ts, &sec, &usec);
	_labelP2.setText(_t2str(sec, usec));
	QStringList summary{QStringLiteral("%1-%2").arg(traceEntryText(kshark_get_task(entry))).arg(kshark_get_pid(entry)),
			    QStringLiteral("CPU %1").arg(entry->cpu), traceEntryText(kshark_get_aux_info(entry)),
			    traceEntryText(kshark_get_event_name(entry)), traceEntryText(kshark_get_info(entry))};
	summary.removeAll(QString());
	_setPointerSummary(summary.join(QStringLiteral(" · ")));
}

/**
 * @brief Use the active marker to select particular entry.
 *
 * @param row: The index of the entry to be selected by the marker.
 */
void KsTraceGraph::markEntry(size_t row)
{
	int yPosVis(-1);

	_glWindow.model()->jumpTo(_data->rows()[row]->ts);
	_mState->activeMarker().set(*_data, _glWindow.model()->histo(),
				    row, _data->rows()[row]->stream_id);

	_mState->updateMarkers(*_data, &_glWindow);

	/*
	 * If a Combo graph has been found, this Combo graph will be visible.
	 * Else the Task graph will be shown. If no Combo and no Task graph
	 * has been found, make visible the corresponding CPU graph.
	 */
	if (_mState->activeMarker()._mark.comboIsVisible())
		yPosVis = _mState->activeMarker()._mark.comboY();
	else if (_mState->activeMarker()._mark.taskIsVisible())
		yPosVis = _mState->activeMarker()._mark.taskY();
	else if (_mState->activeMarker()._mark.cpuIsVisible())
		yPosVis = _mState->activeMarker()._mark.cpuY();

	if (yPosVis > 0)
		_scrollArea.ensureVisible(0, yPosVis);
}

void KsTraceGraph::_markerReDraw()
{
	size_t row;

	if (_mState->markerA()._isSet) {
		row = _mState->markerA()._pos;
		_mState->markerA().set(*_data, _glWindow.model()->histo(),
				       row, _data->rows()[row]->stream_id);
	}

	if (_mState->markerB()._isSet) {
		row = _mState->markerB()._pos;
		_mState->markerB().set(*_data, _glWindow.model()->histo(),
				       row, _data->rows()[row]->stream_id);
	}
}

/**
 * @brief Redreaw all CPU graphs.
 *
 * @param sd: Data stream identifier.
 * @param v: CPU ids to be plotted.
 */
void KsTraceGraph::cpuReDraw(int sd, QVector<int> v)
{
	startOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
	if (_glWindow._streamPlots.contains(sd))
		_glWindow._streamPlots[sd]._cpuList = v;

	_selfUpdate();
	endOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
}

/**
 * @brief Redreaw all Task graphs.
 *
 * @param sd: Data stream identifier.
 * @param v: Process ids of the tasks to be plotted.
 */
void KsTraceGraph::taskReDraw(int sd, QVector<int> v)
{
	startOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
	if (_glWindow._streamPlots.contains(sd))
		_glWindow._streamPlots[sd]._taskList = v;

	_selfUpdate();
	endOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
}

/**
 * @brief Redreaw all virtCombo graphs.
 *
 * @param nCombos: Numver of Combo plots.
 * @param v: Descriptor of the Combo to be plotted.
 */
void KsTraceGraph::comboReDraw(int nCombos, QVector<int> v)
{
	KsComboPlot combo;

	startOfWork(KsWidgetsLib::KsDataWork::EditPlotList);

	_glWindow._comboPlots.clear();

	for (int i = 0; i < nCombos; ++i) {
		combo.resize(v.takeFirst());
		for (auto &p: combo)
			p << v;

		_glWindow._comboPlots.append(combo);
	}

	_selfUpdate();
	endOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
}

/** Add (and plot) a CPU graph to the existing list of CPU graphs. */
void KsTraceGraph::addCPUPlot(int sd, int cpu)
{
	startOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
	QVector<int> &list = _glWindow._streamPlots[sd]._cpuList;
	if (list.contains(cpu))
		return;

	list.append(cpu);
	std::sort(list.begin(), list.end());

	_selfUpdate();
	endOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
}

/** Add (and plot) a Task graph to the existing list of Task graphs. */
void KsTraceGraph::addTaskPlot(int sd, int pid)
{
	startOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
	QVector<int> &list = _glWindow._streamPlots[sd]._taskList;
	if (list.contains(pid))
		return;

	list.append(pid);
	std::sort(list.begin(), list.end());

	_selfUpdate();
	endOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
}

/** Remove a CPU graph from the existing list of CPU graphs. */
void KsTraceGraph::removeCPUPlot(int sd, int cpu)
{
	startOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
	if (!_glWindow._streamPlots[sd]._cpuList.contains(cpu))
		return;

	_glWindow._streamPlots[sd]._cpuList.removeAll(cpu);
	_selfUpdate();
	endOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
}

/** Remove a Task graph from the existing list of Task graphs. */
void KsTraceGraph::removeTaskPlot(int sd, int pid)
{
	startOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
	if (!_glWindow._streamPlots[sd]._taskList.contains(pid))
		return;

	_glWindow._streamPlots[sd]._taskList.removeAll(pid);
	_selfUpdate();
	endOfWork(KsWidgetsLib::KsDataWork::EditPlotList);
}

/** Update the content of all graphs. */
void KsTraceGraph::update(KsDataStore *data, KsDataStore::UpdateKind kind)
{
	_stopNavigation();
	_clearPointer();
	if (kind == KsDataStore::UpdateKind::Rows) {
		_glWindow.invalidateTaskPreviewData();
		kshark_context *kshark_ctx(nullptr);
		if (!kshark_instance(&kshark_ctx))
			return;

		for (const int sd: KsUtils::getStreamIdList(kshark_ctx)) {
			for (auto &pid: _glWindow._streamPlots[sd]._taskList) {
				kshark_unregister_data_collection(&kshark_ctx->collections,
								  kshark_match_pid,
								  sd, &pid, 1);
				kshark_register_data_collection(kshark_ctx,
								data->rows(), data->size(),
								kshark_match_pid, sd, &pid, 1, 25);
			}
		}
	}

	_glWindow.model()->update(data);
	_markerReDraw();
	updateGeom();
}

void KsTraceGraph::scrollToTaskExtension()
{
	const int top = _glWindow.taskExtensionTop();
	if (top >= 0)
		_scrollArea.verticalScrollBar()->setValue(top - KS_GRAPH_HEIGHT - 10);
}

void KsTraceGraph::scrollToTaskExtensionLane(int offset)
{
	const int top = _glWindow.taskExtensionTop();
	if (top >= 0)
		_scrollArea.ensureVisible(0, top + qBound(0, offset, _glWindow.taskExtensionHeight() - 1),
					  0, 14);
}

void KsTraceGraph::addTimelineToolbarAction(QAction *action)
{
	_navigationBar.insertAction(&_cpuTracksAction, action);
	if (auto *button = qobject_cast<QToolButton *>(_navigationBar.widgetForAction(action)))
		button->setFocusPolicy(Qt::StrongFocus);
	updateGeom();
}

void KsTraceGraph::_setCpuTracksExpanded(bool expanded)
{
	auto *scroll = _scrollArea.verticalScrollBar();
	const int top = _glWindow.setCpuTracksExpanded(expanded, scroll->value());
	_clearPointer();
	updateGeom();
	scroll->setValue(top);
	_glWindow.QWidget::update();
}

void KsTraceGraph::_resizePlotSurface(const std::function<void()> &positionScroll)
{
	_surfaceResizeTimer.stop();
	const int logicalHeight = _glWindow.height();
	const int viewportHeight = qMax(1, _scrollArea.viewport()->height());
	const int width = _scrollArea.maximumViewportSize().width();
	const int cpuHeight = _glWindow.cpuTracksExpanded() ?
		_glWindow.configuredCpuTrackCount() * (KS_GRAPH_HEIGHT + _glWindow.vSpacing()) : 0;
	const bool largeSurface = logicalHeight * _glWindow.devicePixelRatioF() > 2048 ||
				  cpuHeight > viewportHeight;
	const int surfaceHeight = _taskTimelineSurface && _data && _data->size() > 0 ? viewportHeight :
				  largeSurface ? qMin(logicalHeight, viewportHeight) : logicalHeight;
	if (positionScroll) {
		_scrollCanvas.resize(width, logicalHeight);
		positionScroll();
		_movePlotSurfaceForHeight(surfaceHeight);
		_glWindow.resize(width, surfaceHeight);
		return;
	}
	_glWindow.resize(width, surfaceHeight);
	_scrollCanvas.resize(width, logicalHeight);
	_movePlotSurface();
}

void KsTraceGraph::_movePlotSurface()
{
	_movePlotSurfaceForHeight(_glWindow.QWidget::height());
}

void KsTraceGraph::_movePlotSurfaceForHeight(int surfaceHeight)
{
	const int maxTop = qMax(0, _scrollCanvas.height() - surfaceHeight);
	const int top = qBound(0, _scrollArea.verticalScrollBar()->value(), maxTop);
	_glWindow.setRenderTop(top);
	_glWindow.move(0, top);
}

int KsTraceGraph::_updateNavigationRows()
{
	const int navigationWidth = _navigationBar.sizeHint().width();
	const int markerWidth = _markerBar.sizeHint().width();
	const int deltaWidth = _markerDeltaBar.sizeHint().width();
	const int markerRowWidth = markerWidth + _markerRows.spacing() + deltaWidth;
	const int pointerWidth = _pointerBar.minimumSizeHint().width();
	const int minWidth = std::max({navigationWidth, markerWidth, deltaWidth, pointerWidth});
	const int available = width() - _layout.contentsMargins().left() - _layout.contentsMargins().right();
	const int gap = _navigationRows.spacing();
	const bool markersWrap = available < markerRowWidth;
	const bool sharedReadouts = markersWrap && available >= pointerWidth + gap + deltaWidth;
	const auto layout = available >= navigationWidth + gap + markerRowWidth ? NavigationLayout::Wide
		: sharedReadouts ? NavigationLayout::SharedReadouts
		: available >= pointerWidth + FONT_WIDTH * 8 + gap + navigationWidth ? NavigationLayout::Compact
		: NavigationLayout::Stacked;
	if (_navigationLayout != layout) {
		const bool movedDelta = (_navigationLayout == NavigationLayout::SharedReadouts) != sharedReadouts;
		auto *focus = QApplication::focusWidget();
		const bool restoreFocus = movedDelta && focus && _markerDeltaBar.isAncestorOf(focus);
		if (sharedReadouts)
			_markerRows.removeWidget(&_markerDeltaBar);
		else if (movedDelta) {
			_navigationRows.removeWidget(&_markerDeltaBar);
			_markerRows.addWidget(&_markerDeltaBar, 0, Qt::AlignLeft);
		}
		_navigationLayout = layout;
		for (auto *group : {&_pointerBar, static_cast<QWidget *>(&_navigationBar), &_markerControls})
			_navigationRows.removeWidget(group);
		_navigationRows.setColumnStretch(0, layout == NavigationLayout::Compact || sharedReadouts ? 1 : 0);
		_navigationRows.setColumnStretch(1, layout == NavigationLayout::Wide ? 1 : 0);
		if (layout == NavigationLayout::Wide) {
			_navigationRows.addWidget(&_pointerBar, 0, 0, 1, 2);
			_navigationRows.addWidget(&_navigationBar, 1, 0, Qt::AlignLeft);
			_navigationRows.addWidget(&_markerControls, 1, 1, Qt::AlignLeft);
		} else if (layout == NavigationLayout::Compact) {
			_navigationRows.addWidget(&_pointerBar, 0, 0);
			_navigationRows.addWidget(&_navigationBar, 0, 1, Qt::AlignRight);
			_navigationRows.addWidget(&_markerControls, 1, 0, 1, 2, Qt::AlignLeft);
		} else {
			if (sharedReadouts) {
				_navigationRows.addWidget(&_pointerBar, 0, 0);
				_navigationRows.addWidget(&_markerDeltaBar, 0, 1, Qt::AlignRight);
			} else {
				_navigationRows.addWidget(&_pointerBar, 0, 0, 1, 2);
			}
			_navigationRows.addWidget(&_navigationBar, 1, 0, 1, 2, Qt::AlignLeft);
			_navigationRows.addWidget(&_markerControls, 2, 0, 1, 2, Qt::AlignLeft);
		}
		if (movedDelta) {
			_markerDeltaBar.show();
			if (restoreFocus)
				focus->setFocus(Qt::OtherFocusReason);
		}
	}
	_markerRows.setDirection(markersWrap && !sharedReadouts ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
	const int markerHeight = _markerBar.sizeHint().height();
	const int deltaHeight = _markerDeltaBar.sizeHint().height();
	const int markerGroupHeight = sharedReadouts ? markerHeight : markersWrap ? markerHeight + _markerRows.spacing() + deltaHeight
									 : qMax(markerHeight, deltaHeight);
	if (_markerControls.minimumHeight() != markerGroupHeight)
		_markerControls.setFixedHeight(markerGroupHeight);
	if (_navigationControls.minimumWidth() != minWidth)
		_navigationControls.setMinimumWidth(minWidth);
	const int toolHeight = _navigationBar.sizeHint().height();
	const int pointerHeight = _pointerBar.sizeHint().height();
	const int navigationHeight = (layout == NavigationLayout::Wide ? pointerHeight + gap + qMax(toolHeight, markerGroupHeight)
		: layout == NavigationLayout::Compact ? qMax(pointerHeight, toolHeight) + gap + markerGroupHeight
		: sharedReadouts ? qMax(pointerHeight, deltaHeight) + toolHeight + markerGroupHeight + 2 * gap
		: pointerHeight + toolHeight + markerGroupHeight + 2 * gap);
	if (_navigationControls.height() != navigationHeight || _navigationControls.maximumHeight() != navigationHeight)
		_navigationControls.setFixedHeight(navigationHeight);
	return navigationHeight;
}

/** Update the geometry of the widget. */
void KsTraceGraph::updateGeom()
{
	updateGeomAndPosition({});
}

void KsTraceGraph::updateGeomAndPosition(const std::function<void()> &positionScroll)
{
	if (!updatesEnabled())
		return;
	const bool showRuler = !_glWindow.isEmpty();
	const int cpuTracks = _glWindow.configuredCpuTrackCount();
	const bool expanded = _glWindow.cpuTracksExpanded();
	_cpuTracksAction.setEnabled(cpuTracks > 0);
	_cpuTracksAction.setChecked(expanded);
	_cpuTracksAction.setText(expanded ? tr("Collapse CPUs") : tr("Expand CPUs"));
	_cpuTracksAction.setToolTip(expanded ? tr("Collapse %n CPU track(s) without filtering events", nullptr, cpuTracks) :
				  tr("Expand %n CPU track(s)", nullptr, cpuTracks));
	const int navigationHeight = _updateNavigationRows();
	const bool showHint = !expanded && cpuTracks > 0 && !showRuler;
	_collapsedCpuHint.setVisible(showHint);
	_scrollArea.setVisible(!showHint);
	_timeRuler->setVisible(showRuler);
	const int rulerHeight = showRuler ? _timeRuler->height() : 0;

	/* Set the minimum height of the Graph widget. */
	const int minimumHeight = qMin(_glWindow.height(), KS_GRAPH_HEIGHT + _glWindow.vSpacing()) +
				  navigationHeight + rulerHeight + _layout.spacing() + _layout.contentsMargins().top() +
				  _layout.contentsMargins().bottom();
	setMinimumHeight(minimumHeight);
	_layout.activate();
	_resizePlotSurface(positionScroll);

	_glWindow.update();
	_timeRuler->update();
}

/**
 * Reimplemented event handler used to update the geometry of the widget on
 * resize events.
 */
void KsTraceGraph::resizeEvent(QResizeEvent* event)
{
	updateGeom();
}

void KsTraceGraph::hideEvent(QHideEvent *event)
{
	_stopNavigation();
	QWidget::hideEvent(event);
}

/**
 * Reimplemented event handler (overriding a virtual function from QObject)
 * used to block graph interaction while the graph is busy.
 */
bool KsTraceGraph::eventFilter(QObject* obj, QEvent* evt)
{
	if (obj == _heldNavigation &&
	    (evt->type() == QEvent::Hide || evt->type() == QEvent::UngrabMouse ||
	     evt->type() == QEvent::FocusOut || evt->type() == QEvent::WindowDeactivate ||
	     evt->type() == QEvent::EnabledChange))
		_stopNavigation();

	if (obj == _scrollArea.viewport() && evt->type() == QEvent::Resize)
		_surfaceResizeTimer.start(0);

	/* Desable all mouse events for the OpenGL wiget when busy. */
	if (obj == &_glWindow && this->isBusy() &&
	    (evt->type() == QEvent::MouseButtonDblClick ||
	     evt->type() == QEvent::MouseButtonPress ||
	     evt->type() == QEvent::MouseButtonRelease ||
	     evt->type() == QEvent::MouseMove ||
	     evt->type() == QEvent::KeyPress)
	)
		return true;

	return QWidget::eventFilter(obj, evt);
}

bool KsTraceGraph::_stepNavigation()
{
	if (!_heldNavigation || !_heldNavigation->isDown() || !_heldNavigation->isVisible() ||
	    isBusy() || _glWindow.isEmpty())
		return false;

	auto *model = _glWindow.model();
	const auto *histo = model->histo();
	const auto beforeMin = histo->min, beforeMax = histo->max;
	const auto &marker = _mState->activeMarker();
	const int bin = marker._isSet && beforeMin <= marker._ts && marker._ts <= beforeMax
		? ksmodel_time_to_bin(histo, marker._ts) : -1;
	switch (_navigationAction) {
	case Navigation::ZoomIn:
		if (!ksmodel_can_zoom_in(histo))
			return false;
		model->zoomIn(_navigationZoom, bin);
		break;
	case Navigation::ZoomOut:
		model->zoomOut(_navigationZoom, bin);
		break;
	case Navigation::PanLeft:
		model->shiftBackward(10);
		break;
	case Navigation::PanRight:
		model->shiftForward(10);
		break;
	}
	_navigationZoom = std::min(.25, _navigationZoom * 1.15);
	return beforeMin != histo->min || beforeMax != histo->max;
}

void KsTraceGraph::_onCustomContextMenu(const QPoint &point)
{
	KsQuickMarkerMenu *menu(nullptr);
	int sd = -1, cpu = -1, pid = -1;
	size_t row;
	bool found;

	found = _glWindow.find(point, 20, true, &row);
	if (found) {
		sd = _data->rows()[row]->stream_id;
		pid = _data->rows()[row]->pid;
		/* KernelShark entry has been found under the cursor. */
		KsQuickContextMenu *entryMenu;
		menu = entryMenu = new KsQuickContextMenu(_mState, _data, row,
							  this);

		connect(entryMenu,	&KsQuickContextMenu::addTaskPlot,
			this,		&KsTraceGraph::addTaskPlot);

		connect(entryMenu,	&KsQuickContextMenu::addCPUPlot,
			this,		&KsTraceGraph::addCPUPlot);

		connect(entryMenu,	&KsQuickContextMenu::removeTaskPlot,
			this,		&KsTraceGraph::removeTaskPlot);

		connect(entryMenu,	&KsQuickContextMenu::removeCPUPlot,
			this,		&KsTraceGraph::removeCPUPlot);
	} else {
		if (!_glWindow.getPlotInfo(point, &sd, &cpu, &pid))
			return;

		if (cpu >= 0) {
			/*
			 * This is a CPU plot, but we do not have an entry
			 * under the cursor.
			 */
			KsRmCPUPlotMenu *rmMenu;
			menu = rmMenu = new KsRmCPUPlotMenu(_mState, sd, cpu, this);

			auto lamRmPlot = [&sd, &cpu, this] () {
				removeCPUPlot(sd, cpu);
			};

			connect(rmMenu, &KsRmPlotContextMenu::removePlot,
				lamRmPlot);
		}

		if (pid >= 0 && _glWindow.isTaskPreview(sd, pid)) {
			menu = new KsQuickMarkerMenu(_mState, this);
			menu->addAction(tr("Keep task plot"), this, [this, sd, pid] { addTaskPlot(sd, pid); });
		} else if (pid >= 0) {
			/*
			 * This is a Task plot, but we do not have an entry
			 * under the cursor.
			 */
			KsRmTaskPlotMenu *rmMenu;
			menu = rmMenu = new KsRmTaskPlotMenu(_mState, sd, pid, this);

			auto lamRmPlot = [&sd, &pid, this] () {
				removeTaskPlot(sd, pid);
			};

			connect(rmMenu, &KsRmPlotContextMenu::removePlot,
				lamRmPlot);
		}
	}

	if (menu) {
		if (pid > 0)
			emit prepareTaskContextMenu(menu, sd, pid);
		connect(menu,	&KsQuickMarkerMenu::deselect,
			this,	&KsTraceGraph::deselect);

		/*
		 * Note that this slot was connected to the
		 * customContextMenuRequested signal of the OpenGL widget.
		 * Because of this the coordinates of the point are given with
		 * respect to the frame of this widget.
		 */
		QPoint global = _glWindow.mapToGlobal(point);
		global.ry() -= menu->sizeHint().height() / 2;

		/*
		 * Shift the menu so that it is not positioned under the mouse.
		 * This will prevent from an accidental selection of the menu
		 * item under the mouse.
		 */
		global.rx() += FONT_WIDTH;

		menu->exec(global);
	}
}
