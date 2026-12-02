// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsTraceGraph.cpp
 *  @brief   KernelShark Trace Graph widget.
 */

#include <algorithm>
#include <functional>
#include <limits>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMetaMethod>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSet>
#include <QShortcut>
#include <QToolButton>
#include <QToolTip>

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

class TrackFinderModel final : public QAbstractListModel {
public:
	struct Entry {
		KsGLWidget::NativeTrack track;
		QString label, tooltip, searchable;
		bool addTask;
	};

	TrackFinderModel(QVector<Entry> entries, QObject *parent)
	: QAbstractListModel(parent), _entries(std::move(entries)), _plottedCount(_entries.size())
	{
		search({});
	}

	int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : _matches.size(); }

	QVariant data(const QModelIndex &index, int role) const override
	{
		if (!index.isValid() || index.row() >= _matches.size())
			return {};
		const auto &entry = _entries[_matches[index.row()]];
		if (role == Qt::DisplayRole)
			return entry.label;
		if (role == Qt::ToolTipRole)
			return entry.tooltip;
		return {};
	}

	const Entry &entryAt(const QModelIndex &index) const { return _entries[_matches[index.row()]]; }

	void appendTasks(QVector<Entry> tasks)
	{
		QVector<int> addedMatches;
		for (auto &entry : tasks) {
			if (_includeTasks && matches(entry))
				addedMatches.append(_entries.size());
			_entries.append(std::move(entry));
		}
		if (addedMatches.isEmpty())
			return;
		const int first = _matches.size();
		beginInsertRows({}, first, first + addedMatches.size() - 1);
		_matches += addedMatches;
		endInsertRows();
	}

	void search(const QString &text, bool includeTasks = false)
	{
		static const QRegularExpression whitespace(QStringLiteral("\\s+"));
		_includeTasks = includeTasks;
		_terms.clear();
		for (const auto &word : text.toCaseFolded().split(whitespace, Qt::SkipEmptyParts)) {
			bool numeric = false;
			const int id = word.toInt(&numeric);
			if (numeric) {
				_terms.append({Field::Id, id, {}});
				continue;
			}
			const auto prefix = word.left(3);
			if (prefix == QStringLiteral("cpu") || prefix == QStringLiteral("pid")) {
				const int typedId = word.mid(3).toInt(&numeric);
				if (numeric || word.size() == 3) {
					_terms.append({prefix == QStringLiteral("cpu") ? Field::Cpu : Field::Task, typedId,
						       numeric ? word : QString()});
					continue;
				}
			}
			_terms.append({Field::Text, 0, word});
		}
		beginResetModel();
		_matches.clear();
		const int eligible = _includeTasks ? _entries.size() : _plottedCount;
		_matches.reserve(eligible);
		for (int position = 0; position < eligible; ++position) {
			if (matches(_entries[position]))
				_matches.append(position);
		}
		endResetModel();
	}

private:
	enum class Field { Text, Id, Cpu, Task };
	struct Term { Field field; int id; QString text; };

	bool matches(const Entry &entry) const
	{
		const auto &track = entry.track;
		return std::all_of(_terms.cbegin(), _terms.cend(), [&](const Term &term) {
			switch (term.field) {
			case Field::Id:
				return term.id >= 0 && (term.id == track.cpu || term.id == track.pid);
			case Field::Cpu:
				return track.cpu >= 0 && (term.text.isEmpty() || track.cpu == term.id);
			case Field::Task:
				return track.pid >= 0 && (term.text.isEmpty() || track.pid == term.id);
			case Field::Text:
				return entry.searchable.contains(term.text);
			}
			return false;
		});
	}

	QVector<Entry> _entries;
	const int _plottedCount;
	QVector<int> _matches;
	QVector<Term> _terms;
	bool _includeTasks = false;
};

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
	using VisibleEventsMode = KsTraceGraph::VisibleEventsMode;
	TimeRuler(KsGLWidget *graph, QWidget *parent,
		  std::function<void(VisibleEventsMode, int64_t, int64_t)> browseEvents)
	: QWidget(parent), _graph(graph), _browseEvents(std::move(browseEvents))
	{
		setObjectName(QStringLiteral("trace-time-ruler"));
		setAccessibleName(tr("Trace time ruler"));
		setAccessibleDescription(tr("Right-click to copy time or browse events in the visible range."));
		setFixedHeight(fontMetrics().height() + 14);
	}

protected:
	void contextMenuEvent(QContextMenuEvent *event) override
	{
		const auto *histo = _graph->model()->histo();
		if (_graph->isEmpty() || histo->n_bins <= 0 || histo->bin_size <= 0 || !rect().contains(event->pos())) {
			event->ignore();
			return;
		}
		const auto first = histo->min, last = histo->max;
		const auto range = KsUtils::timelineTimestamp(first) + QLatin1Char('\t') + KsUtils::timelineTimestamp(last);
		const int column = event->pos().x() - plotLeft();
		QMenu menu(this);
		menu.setObjectName(QStringLiteral("trace-time-ruler-menu"));
		QAction *copyTime = nullptr;
		QString time;
		if (event->reason() == QContextMenuEvent::Mouse && column >= 0 && column < histo->n_bins) {
			time = KsUtils::timelineTimestamp(ksmodel_bin_ts(histo, column));
			copyTime = menu.addAction(tr("Copy cursor time · %1 s").arg(time));
			copyTime->setObjectName(QStringLiteral("trace-time-ruler-copy-time"));
		}
		auto *copyRange = menu.addAction(tr("Copy visible time range"));
		copyRange->setObjectName(QStringLiteral("trace-time-ruler-copy-range"));
		menu.addSeparator();
		auto *browseEvents = menu.addAction(tr("Browse events in visible range"));
		browseEvents->setObjectName(QStringLiteral("trace-time-ruler-browse-events"));
		auto *followEvents = menu.addAction(tr("Follow timeline in Events"));
		followEvents->setObjectName(QStringLiteral("trace-time-ruler-follow-events"));
		event->accept();
		const auto *selected = menu.exec(event->globalPos());
		if (selected == copyRange)
			QApplication::clipboard()->setText(range);
		else if (copyTime && selected == copyTime)
			QApplication::clipboard()->setText(time);
		else if (selected == browseEvents)
			_browseEvents(VisibleEventsMode::FixedRange, first, last);
		else if (selected == followEvents)
			_browseEvents(VisibleEventsMode::FollowTimeline, first, last);
	}

	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.fillRect(rect(), palette().color(QPalette::Base));
		const auto *histo = _graph->model()->histo();
		if (_graph->isEmpty() || !histo->n_bins || histo->bin_size <= 0)
			return;

		const int left = plotLeft();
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
	int plotLeft() const
	{
		return mapFromGlobal(_graph->mapToGlobal(QPoint(_graph->timePlotLeft(), 0))).x();
	}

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
	std::function<void(VisibleEventsMode, int64_t, int64_t)> _browseEvents;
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
  _findTrackAction(this),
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
  _timeRuler(new TimeRuler(&_glWindow, this, [this](VisibleEventsMode mode, int64_t first, int64_t last) {
	  emit browseVisibleEventsRequested(mode, first, last);
  })),
  _mState(nullptr),
  _data(nullptr)
{
	auto lamMakeNavButton = [&](QPushButton *b) {
		b->setMaximumWidth(qMax(34, b->fontMetrics().horizontalAdvance(b->text()) + 12));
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
	_findTrackAction.setObjectName(QStringLiteral("trace-find-track"));
	_findTrackAction.setText(tr("Find track…"));
	_findTrackAction.setShortcut(QKeySequence(Qt::CTRL | Qt::Key_K));
	_findTrackAction.setEnabled(false);
	connect(&_findTrackAction, &QAction::triggered, this, &KsTraceGraph::_findTrack);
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
	_labelP2.setAccessibleName(tr("Pointer time in seconds"));
	KsUtils::sizeTimeReadout(_labelP2, KsUtils::timelineTimestamp(0));
	pointerLayout->addWidget(&_labelP2);
	pointerLayout->addWidget(_pointerInfo, 1);

	_glWindow.installEventFilter(this);

	connect(&_glWindow,	&KsGLWidget::select,
		this,		&KsTraceGraph::markEntry);

	connect(&_glWindow,	&KsGLWidget::found,
		this,		&KsTraceGraph::_setPointerInfo);

	connect(&_glWindow,	&KsGLWidget::notFound,
		this,		&KsTraceGraph::_resetPointer);
	connect(&_glWindow, &KsGLWidget::toggleTrackPin, this, &KsTraceGraph::_toggleTrackPin);

	_glWindow.setContextMenuPolicy(Qt::CustomContextMenu);
	connect(&_glWindow,	&QWidget::customContextMenuRequested,
		this,		&KsTraceGraph::_onCustomContextMenu);

	_scrollArea.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	_scrollArea.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
	_scrollArea.setWidget(&_scrollCanvas);
	_glWindow.hide();
	_surfaceResizeTimer.setSingleShot(true);
	connect(&_surfaceResizeTimer, &QTimer::timeout, this, [this] { _resizePlotSurface(); });
	_scrollArea.viewport()->installEventFilter(this);
	_timeRuler->installEventFilter(this);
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
	_scrollArea.clearResizeAnchor();
	_data = data;
	const int64_t first = data && data->size() > 0 ? data->rows()[0]->ts : 0;
	const int64_t last = data && data->size() > 0 ? data->rows()[data->size() - 1]->ts : 0;
	KsUtils::sizeTimeReadout(_labelP2, KsUtils::timelineTimestampSample(first, last));
	if (_mState)
		_mState->setTimestampRange(first, last);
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
	_scrollArea.clearResizeAnchor();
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
	_pointerRow = -1;

	entry.cpu = cpu;
	entry.pid = pid;
	entry.stream_id = sd;

	_labelP2.setText(KsUtils::timelineTimestamp(ts));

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
	_labelP2.setText(KsUtils::timelineTimestamp(entry->ts));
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
	else if (_mState->activeMarker()._mark.taskIsVisible()) {
		const auto *entry = _data->rows()[row];
		if (!_glWindow.isPinnedTrack(entry->stream_id, -1, entry->pid))
			yPosVis = _mState->activeMarker()._mark.taskY();
	} else if (_mState->activeMarker()._mark.cpuIsVisible()) {
		const auto *entry = _data->rows()[row];
		if (!_glWindow.isPinnedTrack(entry->stream_id, entry->cpu, -1))
			yPosVis = _mState->activeMarker()._mark.cpuY();
	}

	if (yPosVis > 0)
		_scrollArea.ensureVisible(0, yPosVis);
	_glWindow.QWidget::update();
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
		_glWindow.invalidateTaskIndexes();
		_glWindow.invalidateTaskLabels();
	}

	_glWindow.model()->update(data);
	_markerReDraw();
	updateGeom();
}

int KsTraceGraph::timelineScrollTop() const
{
	return _scrollArea.verticalScrollBar()->value();
}

KsGraphScrollArea::KsGraphScrollArea(QWidget *parent)
: QScrollArea(parent)
{
	connect(verticalScrollBar(), &QScrollBar::actionTriggered, this, [this] { clearResizeAnchor(); });
}

void KsGraphScrollArea::resizeEvent(QResizeEvent *event)
{
	if (_resizingViewport || event->oldSize().height() == event->size().height()) {
		QScrollArea::resizeEvent(event);
		return;
	}

	auto *scroll = verticalScrollBar();
	const int top = _resizeAnchor >= 0 ? _resizeAnchor : scroll->value();
	const QScopedValueRollback<bool> resizing(_resizingViewport, true);
	QScrollArea::resizeEvent(event);
	_resizeAnchor = top > scroll->maximum() ? top : -1;
	scroll->setValue(top);
}

void KsGraphScrollArea::scrollContentsBy(int dx, int dy)
{
	if (dy && !_resizingViewport)
		clearResizeAnchor();
	QScrollArea::scrollContentsBy(dx, dy);
}

void KsTraceGraph::_findTrack()
{
	kshark_context *context = nullptr;
	if (isBusy() || !_data || !_data->size() || !kshark_instance(&context))
		return;

	QVector<TrackFinderModel::Entry> entries;
	QHash<int, QPair<QString, QString>> sources;
	const auto streams = KsUtils::getStreamIdList(context);
	for (const int streamId : streams) {
		if (auto *input = kshark_get_data_stream(context, streamId)) {
			const auto source = KsUtils::streamDescription(input);
			sources.insert(streamId, {QFileInfo(source).fileName(), source});
		}
	}
	const auto makeEntry = [&](const KsGLWidget::NativeTrack &track, bool addTask) -> TrackFinderModel::Entry {
		const auto source = sources.value(track.stream);
		auto name = addTask ? KsUtils::taskPlotName(track.stream, track.pid) : _glWindow.nativeTrackLabel(track);
		if (name.isEmpty())
			name = tr("PID %1").arg(track.pid);
		const bool pinned = _glWindow.isPinnedTrack(track.stream, track.cpu, track.pid);
		const bool collapsed = track.cpu >= 0 && !_glWindow.cpuTracksExpanded() && !pinned;
		QString label = name;
		if (context->n_streams > 1)
			label += tr("  ·  %1 (stream %2)").arg(source.first).arg(track.stream);
		if (pinned)
			label += tr("  ·  Pinned");
		else if (collapsed)
			label += tr("  ·  Collapsed");
		else if (addTask)
			label += tr("  ·  Not plotted");
		const auto searchable = (name + QLatin1Char(' ') + source.first).toCaseFolded();
		return {track, label, name + QLatin1Char('\n') + source.second, searchable, addTask};
	};
	QSet<QPair<int, int>> plottedTasks;
	for (const auto &track : _glWindow.nativeTracks()) {
		if (!sources.contains(track.stream))
			continue;
		entries.append(makeEntry(track, false));
		if (track.pid >= 0)
			plottedTasks.insert({track.stream, track.pid});
	}
	const bool noTracks = entries.isEmpty();

	QDialog dialog(this);
	dialog.setObjectName(QStringLiteral("trace-track-finder"));
	dialog.setWindowTitle(tr("Find a timeline track"));
	QVBoxLayout layout(&dialog);
	auto *search = new QLineEdit(&dialog);
	search->setObjectName(QStringLiteral("trace-track-query"));
	search->setAccessibleName(tr("Search timeline tracks"));
	search->setPlaceholderText(tr("Task name, PID, or CPU (e.g. cpu 4)"));
	search->setClearButtonEnabled(true);
	layout.addWidget(search);
	auto *include = new QCheckBox(tr("Include unplotted tasks"), &dialog);
	include->setObjectName(QStringLiteral("trace-track-unplotted"));
	include->setToolTip(tr("Search tasks in the recording that do not have their own timeline track yet."));
	layout.addWidget(include);
	auto *list = new QListView(&dialog);
	list->setObjectName(QStringLiteral("trace-track-results"));
	list->setAccessibleName(tr("Matching timeline tracks"));
	list->setUniformItemSizes(true);
	list->setEditTriggers(QAbstractItemView::NoEditTriggers);
	auto *model = new TrackFinderModel(std::move(entries), &dialog);
	list->setModel(model);
	layout.addWidget(list);
	auto *status = new QLabel(&dialog);
	status->setObjectName(QStringLiteral("trace-track-status"));
	layout.addWidget(status);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
	auto *show = buttons->addButton(tr("Show track"), QDialogButtonBox::AcceptRole);
	show->setObjectName(QStringLiteral("trace-track-show"));
	QPushButton *analyze = nullptr;
	if (isSignalConnected(QMetaMethod::fromSignal(&KsTraceGraph::openTaskAnalysisRequested))) {
		analyze = buttons->addButton(tr("Open FuncGraph Timeline"), QDialogButtonBox::ActionRole);
		analyze->setObjectName(QStringLiteral("trace-track-analyze"));
		analyze->setAutoDefault(false);
		analyze->setToolTip(tr("Ctrl+Enter · Analyze this task without adding a permanent track."));
	}
	layout.addWidget(buttons);
	bool catalogReady = false;
	QTimer catalogTimer;
	catalogTimer.setInterval(1);
	int streamIndex = 0, pidIndex = 0;
	QVector<int> recordedPids;
	const auto updateAction = [&] {
		const auto selected = list->currentIndex();
		show->setEnabled(selected.isValid());
		show->setText(selected.isValid() && model->entryAt(selected).addTask ? tr("Add and show track") : tr("Show track"));
		if (analyze)
			analyze->setVisible(selected.isValid() && model->entryAt(selected).track.pid > 0);
	};
	const auto updateStatus = [&] {
		const int count = model->rowCount();
		if (include->isChecked() && !catalogReady) {
			status->setText(count ? tr("Reading recorded tasks… %n match(es) so far", nullptr, count) :
					       tr("Reading recorded tasks…"));
		} else if (count) {
			status->setText(tr("%n matching track(s) · ↑/↓ to choose", nullptr, count));
		} else {
			status->setText(include->isChecked() ? tr("No matching tracks") : tr("No plotted matches. Try including unplotted tasks."));
		}
		updateAction();
	};
	const auto refreshResults = [&] {
		const int previousRow = qMax(0, list->currentIndex().row());
		model->search(search->text(), include->isChecked());
		list->setCurrentIndex(model->index(qMin(previousRow, model->rowCount() - 1), 0));
		updateStatus();
	};
	const auto choose = [&] { if (list->currentIndex().isValid()) dialog.accept(); };
	bool openAnalysis = false;
	if (analyze) {
		const auto chooseAnalysis = [&] {
			const auto selected = list->currentIndex();
			if (selected.isValid() && model->entryAt(selected).track.pid > 0) {
				openAnalysis = true;
				dialog.accept();
			}
		};
		connect(analyze, &QPushButton::clicked, &dialog, chooseAnalysis);
		for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
			auto *shortcut = new QShortcut(QKeySequence(Qt::CTRL + key), &dialog);
			connect(shortcut, &QShortcut::activated, &dialog, chooseAnalysis);
		}
	}
	connect(search, &QLineEdit::textChanged, &dialog, [&] {
		list->setCurrentIndex({});
		refreshResults();
	});
	connect(include, &QCheckBox::toggled, &dialog, [&](bool enabled) {
		if (enabled && !catalogReady)
			catalogTimer.start();
		else
			catalogTimer.stop();
		refreshResults();
	});
	connect(&catalogTimer, &QTimer::timeout, &dialog, [&] {
		constexpr int batchSize = 256;
		QVector<TrackFinderModel::Entry> unplotted;
		unplotted.reserve(batchSize);
		for (int processed = 0; processed < batchSize && streamIndex < streams.size(); ++processed) {
			const int streamId = streams[streamIndex];
			if (pidIndex == 0 && recordedPids.isEmpty())
				recordedPids = KsUtils::getPidList(streamId);
			if (pidIndex < recordedPids.size()) {
				const int pid = recordedPids[pidIndex++];
				if (pid >= 0 && !plottedTasks.contains({streamId, pid}))
					unplotted.append(makeEntry({streamId, -1, pid}, true));
			}
			if (pidIndex == recordedPids.size()) {
				++streamIndex;
				pidIndex = 0;
				recordedPids.clear();
			}
		}
		if (streamIndex == streams.size()) {
			catalogTimer.stop();
			catalogReady = true;
		}
		model->appendTasks(std::move(unplotted));
		if (!list->currentIndex().isValid() && model->rowCount() > 0)
			list->setCurrentIndex(model->index(0, 0));
		updateStatus();
	});
	connect(list->selectionModel(), &QItemSelectionModel::currentChanged, &dialog, updateAction);
	connect(search, &QLineEdit::returnPressed, &dialog, choose);
	connect(list, &QListView::activated, &dialog, choose);
	connect(buttons, &QDialogButtonBox::accepted, &dialog, choose);
	connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	for (const auto key : {Qt::Key_Up, Qt::Key_Down}) {
		auto *shortcut = new QShortcut(QKeySequence(key), search);
		shortcut->setContext(Qt::WidgetShortcut);
		connect(shortcut, &QShortcut::activated, &dialog, [&, key] {
			if (model->rowCount() > 0) {
				const int next = qBound(0, list->currentIndex().row() + (key == Qt::Key_Up ? -1 : 1), model->rowCount() - 1);
				list->setCurrentIndex(model->index(next, 0));
			}
		});
	}
	if (noTracks)
		include->setChecked(true);
	else
		refreshResults();
	search->setFocus();
	dialog.resize(520, 345);
	if (dialog.exec() != QDialog::Accepted)
		return;

	catalogTimer.stop();
	const auto &entry = model->entryAt(list->currentIndex());
	const auto track = entry.track;
	if (openAnalysis) {
		_glWindow.setFocus(Qt::OtherFocusReason);
		emit openTaskAnalysisRequested(track.stream, track.pid);
		return;
	}
	if (entry.addTask)
		addTaskPlot(track.stream, track.pid);
	if (!_glWindow.isPinnedTrack(track.stream, track.cpu, track.pid)) {
		if (track.cpu >= 0 && !_glWindow.cpuTracksExpanded())
			_setCpuTracksExpanded(true);
		const int top = _glWindow.nativeTrackTop(track);
		if (top < 0)
			return;
		auto *scroll = _scrollArea.verticalScrollBar();
		const int pinned = _glWindow.pinnedTrackBandHeight();
		const int height = _scrollArea.viewport()->height();
		if (top < scroll->value() + pinned || top + KS_GRAPH_HEIGHT > scroll->value() + height) {
			const int inset = qMax(0, (height - pinned - KS_GRAPH_HEIGHT) / 2);
			scroll->setValue(top - pinned - inset);
		}
	}
	_glWindow.highlightNativeTrack(track);
	_glWindow.setFocus(Qt::OtherFocusReason);
}

void KsTraceGraph::scrollToTaskExtension()
{
	const int top = _glWindow.taskExtensionTop();
	if (top >= 0) {
		_scrollArea.clearResizeAnchor();
		_scrollArea.verticalScrollBar()->setValue(top - KS_GRAPH_HEIGHT - 10 - _glWindow.pinnedTrackBandHeight());
	}
}

void KsTraceGraph::scrollToTaskExtensionLane(int offset)
{
	const int top = _glWindow.taskExtensionTop();
	if (top < 0)
		return;
	_scrollArea.clearResizeAnchor();
	const int target = top + qBound(0, offset, _glWindow.taskExtensionHeight() - 1);
	const int pinned = _glWindow.pinnedTrackBandHeight();
	if (!pinned) {
		_scrollArea.ensureVisible(0, target, 0, 14);
		return;
	}
	auto *scroll = _scrollArea.verticalScrollBar();
	const int height = _scrollArea.viewport()->height();
	const int margin = qBound(0, (height - pinned - 1) / 2, 14);
	if (target < scroll->value() + pinned + margin)
		scroll->setValue(target - pinned - margin);
	else if (target >= scroll->value() + height - margin)
		scroll->setValue(target - height + margin + 1);
}

void KsTraceGraph::addTimelineToolbarAction(QAction *action)
{
	_navigationBar.insertAction(&_cpuTracksAction, action);
	if (auto *button = qobject_cast<QToolButton *>(_navigationBar.widgetForAction(action)))
		button->setFocusPolicy(Qt::StrongFocus);
	connect(action, &QAction::changed, this, [this, action, visible = action->isVisible()]() mutable {
		if (visible == action->isVisible())
			return;
		visible = action->isVisible();
		QTimer::singleShot(0, this, [this] { updateGeom(); });
	});
	updateGeom();
}

void KsTraceGraph::addLabeledTimelineToolbarAction(QAction *action)
{
	_labeledNavigationAction = action;
	addTimelineToolbarAction(action);
	if (auto *button = qobject_cast<QToolButton *>(_navigationBar.widgetForAction(action)))
		button->setAccessibleName(action->text());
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
	const bool taskSurface = _taskTimelineSurface && _data && _data->size() > 0;
	const int backingHeight = _glWindow.QWidget::height();
	const bool pinned = _glWindow.hasPinnedTrack();
	const bool reuseFittingSurface = !pinned && taskSurface && width == _glWindow.width() &&
		logicalHeight <= qMin(viewportHeight, backingHeight) && backingHeight <= viewportHeight * 2;
	const int surfaceHeight = pinned ? qMin(logicalHeight, viewportHeight) :
				  reuseFittingSurface ? backingHeight : taskSurface ? viewportHeight :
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
	const int markerWidth = _markerBar.sizeHint().width();
	const int deltaWidth = _markerDeltaBar.sizeHint().width();
	const int markerRowWidth = markerWidth + _markerRows.spacing() + deltaWidth;
	const int pointerWidth = _pointerBar.minimumSizeHint().width();
	const int available = width() - _layout.contentsMargins().left() - _layout.contentsMargins().right();
	const int gap = _navigationRows.spacing();
	const bool markersWrap = available < markerRowWidth;
	const int pointerRowWidth = pointerWidth + FONT_WIDTH * 8;
	const auto fitsWith = [&](int tools, int readouts) { return tools + gap + readouts <= available; };
	int compactNavigationWidth = _navigationBar.sizeHint().width();
	if (_labeledNavigationAction && _labeledNavigationAction->isVisible()) {
		if (auto *button = qobject_cast<QToolButton *>(_navigationBar.widgetForAction(_labeledNavigationAction))) {
			const int others = _navigationBar.sizeHint().width() - button->sizeHint().width();
			const int iconWidth = button->toolButtonStyle() == Qt::ToolButtonIconOnly ? button->sizeHint().width() :
				button->iconSize().width() + 2 * button->style()->pixelMetric(QStyle::PM_ButtonMargin, nullptr, button) + 4;
			compactNavigationWidth = others + iconWidth;
			const int labelWidth = button->fontMetrics().horizontalAdvance(button->text()) + button->iconSize().width() +
					       2 * button->style()->pixelMetric(QStyle::PM_ButtonMargin, nullptr, button) + 8;
			const int labeledWidth = others + labelWidth;
			const bool labelFits = fitsWith(labeledWidth, markerRowWidth) ||
				(!markersWrap && fitsWith(labeledWidth, pointerRowWidth));
			const auto style = labelFits ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly;
			if (button->toolButtonStyle() != style)
				button->setToolButtonStyle(style);
		}
	}
	const int navigationWidth = _navigationBar.sizeHint().width();
	const int minWidth = std::max({compactNavigationWidth, markerWidth, deltaWidth, pointerWidth});
	const bool sharedReadouts = markersWrap && available >= pointerWidth + gap + deltaWidth;
	const auto layout = fitsWith(navigationWidth, markerRowWidth) ? NavigationLayout::Wide
		: sharedReadouts ? NavigationLayout::SharedReadouts
		: fitsWith(navigationWidth, pointerRowWidth) ? NavigationLayout::Compact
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

QWidget *KsTraceGraph::timelineNoticeAnchor()
{
	return _collapsedCpuHint.isHidden() ? _scrollArea.viewport() : &_collapsedCpuHint;
}

void KsTraceGraph::setTimelinePlaceholderCovered(bool covered)
{
	if (covered == _collapsedCpuHint.text().isEmpty())
		return;
	_collapsedCpuHint.setText(covered ? QString() :
		tr("CPU tracks are collapsed. Expand CPUs or add a task plot from Events."));
}

void KsTraceGraph::updateGeomAndPosition(const std::function<void()> &positionScroll)
{
	if (!updatesEnabled())
		return;
	if (positionScroll || _scrollCanvas.height() != _glWindow.height())
		_scrollArea.clearResizeAnchor();
	_glWindow.discardRemovedPinnedTrack();
	const bool showRuler = !_glWindow.isEmpty();
	const int cpuTracks = _glWindow.configuredCpuTrackCount();
	_findTrackAction.setEnabled(_data && _data->size() > 0);
	const bool expanded = _glWindow.cpuTracksExpanded();
	_cpuTracksAction.setEnabled(cpuTracks > 0);
	_cpuTracksAction.setChecked(expanded);
	_cpuTracksAction.setText(expanded ? tr("Collapse CPUs") : tr("Expand CPUs"));
	_cpuTracksAction.setToolTip(expanded ? tr("Collapse %n CPU track(s) without filtering events", nullptr, cpuTracks) :
				  tr("Expand %n CPU track(s)", nullptr, cpuTracks));
	const int navigationHeight = _updateNavigationRows();
	const bool showHint = !expanded && cpuTracks > 0 && !showRuler;
	const bool anchorChanged = showHint == _collapsedCpuHint.isHidden();
	_collapsedCpuHint.setVisible(showHint);
	_scrollArea.setVisible(!showHint);
	_timeRuler->setVisible(showRuler);
	const int rulerHeight = showRuler ? _timeRuler->height() : 0;

	/* Set the minimum height of the Graph widget. */
	const int chromeHeight = navigationHeight + rulerHeight + _layout.spacing() +
				 _layout.contentsMargins().top() + _layout.contentsMargins().bottom();
	const int plotHeight = _glWindow.height();
	const int minimumHeight = qMin(plotHeight, KS_GRAPH_HEIGHT + _glWindow.vSpacing() + _glWindow.pinnedTrackBandHeight()) + chromeHeight;
	setMinimumHeight(minimumHeight);
	_layout.activate();
	_resizePlotSurface(positionScroll);

	_glWindow.rebinForPlotWidth();
	if (showRuler && _glWindow.isHidden())
		_glWindow.show();
	else
		_glWindow.update();
	_timeRuler->update();
	const int fullHeight = showRuler ? chromeHeight + plotHeight + 2 * _scrollArea.frameWidth() : 0;
	if (_fullTimelineHeight != fullHeight) {
		_fullTimelineHeight = fullHeight;
		emit fullTimelineHeightChanged();
	}
	if (anchorChanged)
		emit timelineNoticeAnchorChanged();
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

	if ((obj == &_glWindow || obj == _timeRuler) && evt->type() == QEvent::Wheel) {
		auto *wheel = static_cast<QWheelEvent *>(evt);
		const bool busy = isBusy();
		if ((busy || obj == _timeRuler) && _glWindow.handleTimelineWheel(wheel, busy)) {
			wheel->accept();
			return true;
		}
	}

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

void KsTraceGraph::_toggleTrackPin(int stream, int cpu, int pid)
{
	if (isBusy())
		return;
	if (!_glWindow.isPinnedTrack(stream, cpu, pid) && _glWindow.pinnedTrackCount() >= KsGLWidget::MaxPinnedTracks) {
		QToolTip::showText(QCursor::pos(), tr("Pinned area is full. Unpin a track first."), &_glWindow);
		return;
	}
	auto *scroll = _scrollArea.verticalScrollBar();
	const auto top = _glWindow.togglePinnedTrack({stream, cpu, pid}, scroll->value());
	if (!top)
		return;
	_clearPointer();
	updateGeomAndPosition([&] { scroll->setValue(*top); });
	_glWindow.setFocus(Qt::OtherFocusReason);
}

void KsTraceGraph::_onCustomContextMenu(const QPoint &point)
{
	KsQuickMarkerMenu *menu(nullptr);
	int sd = -1, cpu = -1, pid = -1;
	int trackStream, trackCpu, trackPid;
	bool combo;
	const bool trackHit = _glWindow.getPlotInfo(point, &trackStream, &trackCpu, &trackPid, &combo);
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
		if (trackStream < 0)
			return;
		sd = trackStream;
		cpu = trackCpu;
		pid = trackPid;
		if (combo)
			menu = new KsQuickMarkerMenu(_mState, this);

		if (!combo && cpu >= 0) {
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

		if (!combo && pid >= 0 && (_glWindow.isTaskPreview(sd, pid) ||
		    (_glWindow.isPinnedTrack(sd, -1, pid) && !_glWindow._streamPlots.value(sd)._taskList.contains(pid)))) {
			menu = new KsQuickMarkerMenu(_mState, this);
			menu->addAction(tr("Keep task plot"), this, [this, sd, pid] { addTaskPlot(sd, pid); });
		} else if (!combo && pid >= 0) {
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
		const auto *histo = _glWindow.model()->histo();
		const int column = point.x() - _glWindow.timePlotLeft();
		QAction *browseColumn = nullptr;
		int64_t first = 0, last = 0;
		if (trackHit && column >= 0 && column < histo->n_bins && histo->bin_size > 0) {
			first = ksmodel_bin_ts(histo, column);
			const bool finalColumn = column == histo->n_bins - 1;
			const auto edge = finalColumn ? histo->max : ksmodel_bin_ts(histo, column + 1);
			if (edge > first || (finalColumn && edge == first)) {
				last = finalColumn ? edge : edge - 1;
				browseColumn = new QAction(tr("Browse events in this column"), menu);
				browseColumn->setObjectName(QStringLiteral("trace-browse-track-column"));
				browseColumn->setToolTip(tr("Show recorded events on this track in the time column under the pointer."));
				menu->insertAction(menu->actions().value(0), browseColumn);
			}
		}
		const auto plots = _glWindow._streamPlots.constFind(trackStream);
		if (trackHit && !combo && plots != _glWindow._streamPlots.cend() &&
		    (trackCpu >= 0 ? plots->_cpuList.contains(trackCpu) :
		     plots->_taskList.contains(trackPid) || _glWindow.isTaskPreview(trackStream, trackPid) ||
		     _glWindow.isPinnedTrack(trackStream, trackCpu, trackPid))) {
			const bool unpin = _glWindow.isPinnedTrack(trackStream, trackCpu, trackPid);
			const bool full = _glWindow.pinnedTrackCount() >= KsGLWidget::MaxPinnedTracks;
			const auto label = unpin ? tr("Unpin track") :
				(full ? tr("Pinned area is full") : tr("Pin track to top"));
			auto *pin = new QAction(label, menu);
			pin->setObjectName(QStringLiteral("trace-pin-track"));
			pin->setEnabled(unpin || !full);
			menu->insertAction(menu->actions().value(0), pin);
			connect(pin, &QAction::triggered, this, [this, trackStream, trackCpu, trackPid] {
				_toggleTrackPin(trackStream, trackCpu, trackPid);
			});
		}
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

		const auto *chosen = menu->exec(global);
		menu->deleteLater();
		if (chosen && chosen == browseColumn)
			emit browseTrackColumnRequested(first, last, trackStream, trackCpu, trackPid);
	}
}
