// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

 /**
 *  @file    KsGLWidget.cpp
 *  @brief   OpenGL widget for plotting trace graphs.
 */

// OpenGL
#include <GL/glut.h>
#include <GL/gl.h>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <QComboBox>
#include <QCursor>
#include <QDialogButtonBox>
#include <QFile>
#include <QFormLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QOpenGLFunctions>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTabBar>
#include <QTabWidget>
#include <QToolTip>
#include <QVBoxLayout>

// KernelShark
#include "libkshark-plugin.h"
#include "KsGLWidget.hpp"
#include "KsUtils.hpp"
#include "KsPlugins.hpp"

namespace {
constexpr int PinButtonSize = 22;
constexpr int PinButtonSpace = PinButtonSize + 4;
}

/** A stream operator for converting vector of integers into KsPlotEntry. */
KsPlotEntry &operator <<(KsPlotEntry &plot, QVector<int> &v)
{
	plot._streamId = v.takeFirst();
	plot._type = v.takeFirst();
	plot._id = v.takeFirst();

	return plot;
}

/** A stream operator for converting KsPlotEntry into vector of integers. */
void operator >>(const KsPlotEntry &plot, QVector<int> &v)
{
	v.append(plot._streamId);
	v.append(plot._type);
	v.append(plot._id);
}

/** Create a default (empty) OpenGL widget. */
KsGLWidget::KsGLWidget(QWidget *parent)
: QOpenGLWidget(parent),
  _labelSize(100),
  _hMargin(15),
  _vMargin(25),
  _vSpacing(20),
  _mState(nullptr),
  _data(nullptr),
  _rubberBand(QRubberBand::Rectangle, this),
  _rubberBandOrigin(0, 0),
  _dpr(1)
{
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
	setAccessibleName(tr("Trace timeline"));
	setAccessibleDescription(tr("Use W and S to zoom, A and D to pan, or press ? for timeline shortcuts."));
	_trackHighlightTimer.setSingleShot(true);
	connect(&_trackHighlightTimer, &QTimer::timeout, this, [this] {
		_highlightedTrack = {-1, -1, -1};
		update();
	});

	connect(&_model, &QAbstractItemModel::modelReset, this, [this] {
		_cpuPlotBins.clear();
		_taskPlotBins.clear();
		_pointerTask = {};
		_pointerCpu = {};
		update();
	});
}

void KsGLWidget::_freeGraphs()
{
	_plotHits.clear();
	for (auto &pin : _pins)
		pin.graph = nullptr;
	for (auto &stream: _graphs) {
		for (auto &g: stream)
			delete g;
		stream.resize(0);
	}
}

void KsGLWidget::freePluginShapes()
{
	for (auto *shapes : {&_shapes, &_pinnedShapes})
		while (!shapes->empty()) {
			delete shapes->front();
			shapes->pop_front();
		}
}

KsGLWidget::~KsGLWidget()
{
	if (context())
		disconnect(context(), &QOpenGLContext::aboutToBeDestroyed, this, &KsGLWidget::_releaseTaskRaster);
	_releaseTaskRaster();
	_freeGraphs();
	freePluginShapes();
	invalidateTaskPreviewData();
}

/** Reimplemented function used to set up all required OpenGL resources. */
void KsGLWidget::initializeGL()
{
	connect(context(), &QOpenGLContext::aboutToBeDestroyed, this, &KsGLWidget::_releaseTaskRaster, Qt::DirectConnection);
	_dpr = QApplication::desktop()->devicePixelRatio();
	ksplot_init_opengl(_dpr);

	const QString bundledFont = QCoreApplication::applicationDirPath() +
				    QStringLiteral("/../share/fonts/FreeSans.ttf");
	const QByteArray fontFile = QFile::encodeName(bundledFont);
	ksplot_init_font(&_font, 15, QFile::exists(bundledFont) ? fontFile.constData() : TT_FONT_FILE);

	_updateLabelSize();
	update();
}

void KsGLWidget::_releaseTaskRaster()
{
	if (_taskRasterTexture && context() && context()->isValid()) {
		makeCurrent();
		glDeleteTextures(1, &_taskRasterTexture);
		doneCurrent();
	}
	_taskRasterTexture = 0;
	_taskRasterSize = {};
	_taskRasterKey = 0;
}

bool KsGLWidget::drawTaskRaster(QPainter *painter, const QPointF &origin, const QImage &image)
{
	return drawTaskRaster(painter, origin, image, 0, 0, 0);
}

bool KsGLWidget::drawTaskRaster(QPainter *painter, const QPointF &origin, const QImage &image,
			       qint64 previousKey, int firstRow, int endRow)
{
	const qreal ratio = devicePixelRatioF();
	if (Q_BYTE_ORDER != Q_LITTLE_ENDIAN || !context() || context()->isOpenGLES() ||
	    context()->format().profile() == QSurfaceFormat::CoreProfile || painter->device() != this ||
	    image.format() != QImage::Format_ARGB32_Premultiplied || !painter->worldTransform().isIdentity() ||
	    image.devicePixelRatioF() != ratio ||
	    painter->opacity() != 1 || painter->compositionMode() != QPainter::CompositionMode_SourceOver)
		return false;

	const QRectF clip = painter->clipBoundingRect();
	painter->beginNativePainting();
	GLint textureLimit = 0;
	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &textureLimit);
	if (image.width() > textureLimit || image.height() > textureLimit) {
		painter->endNativePainting();
		return false;
	}

	const int pixelWidth = qRound(width() * ratio), pixelHeight = qRound(QWidget::height() * ratio);
	const int imageLeft = qRound(origin.x() * ratio), imageTop = qRound(origin.y() * ratio);
	const int imageRight = imageLeft + image.width(), imageBottom = imageTop + image.height();
	auto *functions = context()->functions();
	functions->glUseProgram(0);
	functions->glActiveTexture(GL_TEXTURE0);
	glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_CURRENT_BIT | GL_TEXTURE_BIT |
		     GL_VIEWPORT_BIT | GL_TRANSFORM_BIT | GL_SCISSOR_BIT);
	glViewport(0, 0, pixelWidth, pixelHeight);
	glMatrixMode(GL_PROJECTION);
	glPushMatrix();
	glLoadIdentity();
	glOrtho(0, pixelWidth, pixelHeight, 0, -1, 1);
	glMatrixMode(GL_MODELVIEW);
	glPushMatrix();
	glLoadIdentity();
	if (!clip.isEmpty()) {
		const int left = qRound(clip.left() * ratio), top = qRound(clip.top() * ratio);
		const int clipWidth = qRound(clip.right() * ratio) - left;
		const int clipBottom = qRound(clip.bottom() * ratio);
		glEnable(GL_SCISSOR_TEST);
		glScissor(left, pixelHeight - clipBottom, clipWidth, clipBottom - top);
	}
	glDisable(GL_ALPHA_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_POLYGON_SMOOTH);
	glEnable(GL_TEXTURE_2D);
	glEnable(GL_BLEND);
	functions->glBlendEquation(GL_FUNC_ADD);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	if (!_taskRasterTexture)
		glGenTextures(1, &_taskRasterTexture);
	glBindTexture(GL_TEXTURE_2D, _taskRasterTexture);
	if (_taskRasterKey != image.cacheKey()) {
		glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
		glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
		glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
		glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
		if (_taskRasterSize == image.size()) {
			const bool partial = previousKey && previousKey == _taskRasterKey &&
					     firstRow >= 0 && firstRow < endRow && endRow <= image.height();
			const int top = partial ? firstRow : 0;
			const int rows = partial ? endRow - firstRow : image.height();
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, top, image.width(), rows,
					GL_BGRA, GL_UNSIGNED_BYTE, image.constScanLine(top));
		} else {
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, image.width(), image.height(), 0,
				     GL_BGRA, GL_UNSIGNED_BYTE, image.constBits());
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			_taskRasterSize = image.size();
		}
		glPopClientAttrib();
		_taskRasterKey = image.cacheKey();
	}
	glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	glBegin(GL_QUADS);
	glTexCoord2i(0, 0);
	glVertex2i(imageLeft, imageTop);
	glTexCoord2i(1, 0);
	glVertex2i(imageRight, imageTop);
	glTexCoord2i(1, 1);
	glVertex2i(imageRight, imageBottom);
	glTexCoord2i(0, 1);
	glVertex2i(imageLeft, imageBottom);
	glEnd();
	glPopMatrix();
	glMatrixMode(GL_PROJECTION);
	glPopMatrix();
	glPopAttrib();
	painter->endNativePainting();
	return true;
}

/**
 * Reimplemented function used to reprocess all graphs whene the widget has
 * been resized.
 */
void KsGLWidget::resizeGL(int w, int h)
{
	if (!updatesEnabled())
		return;
	ksplot_resize_opengl(w, h);
	rebinForPlotWidth();
}

void KsGLWidget::rebinForPlotWidth()
{
	if (!updatesEnabled() || !_data)
		return;
	if (_fitInitialPlot && !isValid())
		return;

	_updateLabelSize();
	/*
	 * From the size of the widget, calculate the number of bins.
	 * One bin will correspond to one pixel.
	 */
	int nBins = width() - _bin0Offset() - _hMargin;
	if (nBins <= 0 || (!_fitInitialPlot && size_t(nBins) == _model.histo()->n_bins))
		return;

	/*
	 * Reload the data. The range of the histogram is the same
	 * but the number of bins changes.
	 */
	if (_fitInitialPlot) {
		_fitInitialPlot = false;
		ksmodel_set_full_binning(_model.histo(), nBins, _data->rows()[0]->ts,
					 _data->rows()[_data->size() - 1]->ts);
	} else {
		ksmodel_set_exact_binning(_model.histo(), nBins,
					 _model.histo()->min, _model.histo()->max);
	}

	_model.fill(_data);
}

/** Reimplemented function used to plot trace graphs. */
void KsGLWidget::paintGL()
{
	float size = 1.5 * _dpr;
	auto restorePlotState = [this] {
		auto *functions = context()->functions();
		functions->glUseProgram(0);
		functions->glActiveTexture(GL_TEXTURE0);
		glDisable(GL_SCISSOR_TEST);
		ksplot_init_opengl(_dpr);
		ksplot_resize_opengl(width(), QWidget::height());
		glViewport(0, 0, qRound(width() * devicePixelRatioF()),
			   qRound(QWidget::height() * devicePixelRatioF()));
		glTranslatef(0, -_renderTop, 0);
	};
	restorePlotState();

	glClear(GL_COLOR_BUFFER_BIT);

	if (isEmpty())
		return;

	render();

	const auto pinHeight = qMin(QWidget::height(), pinnedTrackBandHeight());
	const auto extension = taskExtensionRect();
	const QRect body(0, pinHeight, width(), QWidget::height() - pinHeight);
	if (extension.intersects(body)) {
		QPainter painter(this);
		const QRect extensionClip(0, extension.y(), width(), extension.height());
		painter.setClipRect(pinHeight ? body.intersected(extensionClip) : extensionClip);
		emit paintTaskExtension(&painter, extension);
		painter.end();
		restorePlotState();
	}

	const int deviceHeight = qRound(QWidget::height() * devicePixelRatioF());
	const int deviceWidth = qRound(width() * devicePixelRatioF());
	const int devicePinHeight = qRound(pinHeight * devicePixelRatioF());
	if (pinHeight) {
		glEnable(GL_SCISSOR_TEST);
		glScissor(0, 0, deviceWidth, deviceHeight - devicePinHeight);
	}

	/* Draw the time axis. */
	if (!_externalTimeRuler)
		_drawAxisX(size);

	for (auto const &stream: _graphs)
		for (auto const &g: stream)
			if (std::none_of(_pins.cbegin(), _pins.cend(), [g](const auto &pin) { return pin.graph == g; }))
				g->draw(size);

	const auto drawShapes = [size](const auto &shapes) {
		for (auto *shape : shapes) {
			if (!shape)
				continue;
			if (shape->_size < 0)
				shape->_size = size + abs(shape->_size + 1);
			shape->draw();
		}
	};
	drawShapes(_shapes);

	if (pinHeight) {
		glScissor(0, deviceHeight - devicePinHeight, deviceWidth, devicePinHeight);
		glClearColor(0.94f, 0.96f, 0.99f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		for (const auto &pin : qAsConst(_pins))
			if (pin.graph)
				pin.graph->draw(size);
		drawShapes(_pinnedShapes);
		glDisable(GL_SCISSOR_TEST);
	}

	if (extension.intersects(body)) {
		QPainter painter;
		emit prepareTimelineOverlay(&painter, extension);
		if (painter.isActive()) {
			painter.end();
			restorePlotState();
		}
	}

	/*
	 * Update and draw the markers. Make sure that the active marker
	 * is drawn on top.
	 */
	_mState->updateMarkers(*_data, this);
	_mState->passiveMarker().draw();
	_mState->activeMarker().draw();
	_drawPinButtons(pinHeight);
	emit timelinePainted();
}

/** Process and draw all graphs. */
void KsGLWidget::render()
{
	/* Process and draw all graphs by using the built-in logic. */
	_makeGraphs();

	/* Process and draw all plugin-specific shapes. */
	_makePluginShapes();
};

bool KsGLWidget::event(QEvent *event)
{
	if (event->type() == QEvent::ToolTip) {
		const auto *help = static_cast<QHelpEvent *>(event);
		NativeTrack track;
		if (_pinButtonAt(help->pos(), &track)) {
			const auto text = isPinnedTrack(track.stream, track.cpu, track.pid) ? tr("Unpin track") :
				(pinnedTrackCount() == MaxPinnedTracks ? tr("Pinned area is full. Unpin a track first.") : tr("Pin track to top"));
			QToolTip::showText(help->globalPos(), text, this);
			return true;
		}
	}
	return QOpenGLWidget::event(event);
}

/** Reset (empty) the widget. */
void KsGLWidget::reset()
{
	_plotHits.clear();
	_pressedPin = {-1, -1, -1};
	invalidateTaskLabels();
	_fitInitialPlot = false;
	_cpuTracksExpanded = true;
	_trackHighlightTimer.stop();
	_highlightedTrack = {-1, -1, -1};
	clearPinnedTrack();
	setTaskExtension(-1, -1, 0);
	_streamPlots.clear();
	_comboPlots.clear();
	_data = nullptr;
	_model.reset();
}

int KsGLWidget::configuredCpuTrackCount() const
{
	int count = 0;
	for (const auto &plots : _streamPlots)
		count += plots._cpuList.count();
	return count;
}

int KsGLWidget::setCpuTracksExpanded(bool expanded, int scrollTop)
{
	if (_cpuTracksExpanded == expanded)
		return scrollTop;

	const bool wasExpanded = _cpuTracksExpanded;
	_cpuTracksExpanded = expanded;
	int previousTop = _plotTopMargin() + _pinnedStride(), nextTop = previousTop;
	if (scrollTop <= previousTop)
		return scrollTop;

	const int stride = KS_GRAPH_HEIGHT + _vSpacing;
	for (auto it = _streamPlots.cbegin(); it != _streamPlots.cend(); ++it) {
		const int cpuHeight = (it->_cpuList.count() - _pinnedCpuCount(it.key())) * stride;
		if (wasExpanded && scrollTop < previousTop + cpuHeight)
			return nextTop;

		if (wasExpanded)
			previousTop += cpuHeight;
		else
			nextTop += cpuHeight;

		const int tasksHeight = _taskRows(it.key(), it.value()).body.size() * stride +
			(it.key() == _extensionStream ? taskExtensionHeight() : 0);
		if (scrollTop < previousTop + tasksHeight)
			break;
		previousTop += tasksHeight;
		nextTop += tasksHeight;
	}
	return nextTop + scrollTop - previousTop;
}

bool KsGLWidget::isPinnedTrack(int stream, int cpu, int pid) const
{
	return _pinIndex(stream, cpu, pid) >= 0;
}

int KsGLWidget::_pinIndex(int stream, int cpu, int pid) const
{
	for (int index = 0; index < _pins.size(); ++index) {
		const auto &track = _pins.at(index).track;
		if (track.stream == stream && track.cpu == cpu && track.pid == pid)
			return index;
	}
	return -1;
}

int KsGLWidget::_pinnedCpuCount(int stream) const
{
	return std::count_if(_pins.cbegin(), _pins.cend(), [stream](const auto &pin) {
		return pin.track.stream == stream && pin.track.cpu >= 0;
	});
}

bool KsGLWidget::_isTemporaryPin(int stream, int pid) const
{
	const int index = _pinIndex(stream, -1, pid);
	return index >= 0 && _pins.at(index).temporary;
}

QVector<KsGLWidget::NativeTrack> KsGLWidget::nativeTracks() const
{
	QVector<NativeTrack> tracks;
	for (const auto &pin : _pins)
		tracks.append(pin.track);
	for (auto plots = _streamPlots.cbegin(); plots != _streamPlots.cend(); ++plots) {
		for (const int cpu : plots->_cpuList)
			if (!isPinnedTrack(plots.key(), cpu, -1))
				tracks.append({plots.key(), cpu, -1});
		for (const int pid : _taskRows(plots.key(), plots.value()).body)
			tracks.append({plots.key(), -1, pid});
	}
	return tracks;
}

QString KsGLWidget::nativeTrackLabel(const NativeTrack &track)
{
	if (track.cpu >= 0)
		return tr("CPU %1").arg(track.cpu);
	const auto label = _taskPlotLabel(track.stream, track.pid);
	return label.isEmpty() ? tr("PID %1").arg(track.pid) : label;
}

int KsGLWidget::nativeTrackTop(const NativeTrack &track) const
{
	const int pinIndex = _pinIndex(track.stream, track.cpu, track.pid);
	if (pinIndex >= 0)
		return _pinnedBase(pinIndex) - KS_GRAPH_HEIGHT;
	int top = _plotTopMargin() + _pinnedStride();
	const int stride = KS_GRAPH_HEIGHT + _vSpacing;
	for (auto plots = _streamPlots.cbegin(); plots != _streamPlots.cend(); ++plots) {
		const int stream = plots.key();
		if (stream == track.stream && track.cpu >= 0) {
			const int position = plots->_cpuList.indexOf(track.cpu);
			if (!_cpuTracksExpanded || position < 0)
				return -1;
			int before = position;
			for (const auto &pin : _pins) {
				const int pinnedPosition = pin.track.stream == stream && pin.track.cpu >= 0 ? plots->_cpuList.indexOf(pin.track.cpu) : -1;
				if (pinnedPosition >= 0 && pinnedPosition < position)
					--before;
			}
			return top + before * stride;
		}
		top += (_visibleCpuCount(plots.value()) - (_cpuTracksExpanded ? _pinnedCpuCount(stream) : 0)) * stride;
		const auto &rows = _taskRows(stream, plots.value());
		if (stream == track.stream) {
			const int index = rows.body.indexOf(track.pid);
			if (index < 0)
				return -1;
			return top + index * stride + (rows.extensionAfter >= 0 && index >= rows.extensionAfter ? _extensionHeight : 0);
		}
		top += rows.body.size() * stride + (rows.extensionAfter >= 0 ? _extensionHeight : 0);
	}
	return -1;
}

std::optional<int> KsGLWidget::nativeTrackViewportBaseline(const NativeTrack &track) const
{
	const int top = nativeTrackTop(track);
	if (top < 0)
		return {};
	const int baseline = top + KS_GRAPH_HEIGHT - _renderTop;
	const int clipTop = isPinnedTrack(track.stream, track.cpu, track.pid) ? 0 : pinnedTrackBandHeight();
	if (baseline < clipTop || baseline >= QWidget::height())
		return {};
	return baseline;
}

void KsGLWidget::highlightNativeTrack(const NativeTrack &track)
{
	_highlightedTrack = track;
	_trackHighlightTimer.start(1600);
	update();
}

bool KsGLWidget::setPinnedTrack(int stream, int cpu, int pid)
{
	return _setPinnedTrack(stream, cpu, pid, cpu < 0 && isTaskPreview(stream, pid));
}

bool KsGLWidget::_setPinnedTrack(int stream, int cpu, int pid, bool temporary)
{
	const auto plots = _streamPlots.constFind(stream);
	if (_pins.size() >= MaxPinnedTracks || plots == _streamPlots.cend() || isPinnedTrack(stream, cpu, pid) ||
	    (cpu >= 0 ? pid >= 0 || !plots->_cpuList.contains(cpu) : pid < 0 || (!temporary && !plots->_taskList.contains(pid))))
		return false;
	_pins.append({{stream, cpu, pid}, temporary && !plots->_taskList.contains(pid)});
	return true;
}

bool KsGLWidget::unpinTrack(int stream, int cpu, int pid)
{
	const int index = _pinIndex(stream, cpu, pid);
	if (index < 0)
		return false;
	_pins.removeAt(index);
	return true;
}

std::optional<int> KsGLWidget::togglePinnedTrack(const NativeTrack &track, int scrollTop)
{
	const bool pinning = !isPinnedTrack(track.stream, track.cpu, track.pid);
	const auto toggle = [&] {
		return pinning ? setPinnedTrack(track.stream, track.cpu, track.pid) :
				 unpinTrack(track.stream, track.cpu, track.pid);
	};
	if (!scrollTop)
		return toggle() ? std::optional<int>{0} : std::nullopt;

	const int visibleTop = scrollTop + pinnedTrackBandHeight();
	const int extensionTop = taskExtensionTop();
	const int oldHeight = height();
	auto hit = _plotHitAfter(visibleTop);
	const bool movedFirstRow = pinning && hit != _plotHits.cend() && !hit->combo &&
		hit->track.stream == track.stream && hit->track.cpu == track.cpu && hit->track.pid == track.pid;
	if (movedFirstRow)
		++hit;
	const bool inExtension = extensionTop >= 0 && visibleTop < extensionTop + taskExtensionHeight() &&
		(hit == _plotHits.cend() || extensionTop < hit->base - KS_GRAPH_HEIGHT);
	const int previousAnchor = inExtension ? extensionTop :
		(hit == _plotHits.cend() ? -1 : hit->base - KS_GRAPH_HEIGHT);
	const int offset = movedFirstRow ? qMax(0, visibleTop - previousAnchor) : visibleTop - previousAnchor;

	if (!toggle())
		return std::nullopt;
	if (previousAnchor < 0)
		return scrollTop;
	const int nextAnchor = inExtension ? taskExtensionTop() :
		(hit->combo ? previousAnchor + height() - oldHeight : nativeTrackTop(hit->track));
	return nextAnchor < 0 ? scrollTop : nextAnchor + offset - pinnedTrackBandHeight();
}

void KsGLWidget::clearPinnedTrack()
{
	_pins.clear();
}

void KsGLWidget::discardRemovedPinnedTrack()
{
	for (int index = _pins.size() - 1; index >= 0; --index) {
		auto &pin = _pins[index];
		const auto &track = pin.track;
		const auto plots = _streamPlots.constFind(track.stream);
		if (plots == _streamPlots.cend() || (track.cpu >= 0 ? !plots->_cpuList.contains(track.cpu) :
						    !pin.temporary && !plots->_taskList.contains(track.pid)))
			_pins.removeAt(index);
		else if (pin.temporary && plots->_taskList.contains(track.pid))
			pin.temporary = false;
	}
}

void KsGLWidget::setTaskExtension(int stream, int pid, int height)
{
	if (_previewIndexBytes > _previewIndexBytesLimit &&
	    (stream != _extensionStream || pid != _extensionPid || height <= 0))
		invalidateTaskPreviewData();
	_extensionStream = stream;
	_extensionPid = pid;
	_extensionHeight = height;
	_taskExtensionRect = {};
}

bool KsGLWidget::isTaskPreview(int stream, int pid) const
{
	if (_extensionHeight <= 0 || pid <= 0 || stream != _extensionStream || pid != _extensionPid)
		return false;
	const auto plots = _streamPlots.constFind(stream);
	return plots != _streamPlots.cend() && _taskRows(stream, plots.value()).preview;
}

bool KsGLWidget::taskPreviewNeedsIndex(int stream, int pid)
{
	constexpr auto minDeferredRows = 100000;
	if (!_data || _data->size() < minDeferredRows || pid <= 0)
		return false;
	const auto plots = _streamPlots.constFind(stream);
	if (plots == _streamPlots.cend() || plots->_taskList.contains(pid))
		return false;
	kshark_context *context = nullptr;
	return kshark_instance(&context) &&
		!kshark_find_data_collection(context->collections, kshark_match_pid, stream, &pid, 1) &&
		!_findPreviewIndex(stream, pid);
}

void KsGLWidget::prepareTaskPreviewIndex(int stream, int pid)
{
	prepareTaskPreviewIndex(stream, pid, 0, 0);
}

void KsGLWidget::prepareTaskPreviewIndex(int stream, int pid, size_t matchBegin, size_t matchEnd)
{
	kshark_context *context = nullptr;
	if (taskPreviewNeedsIndex(stream, pid) && kshark_instance(&context))
		_loadPreviewIndex(context, stream, pid, matchBegin, matchEnd);
}

int KsGLWidget::_visibleTaskCount(int stream, const KsPerStreamPlots &plots) const
{
	const auto &rows = _taskRows(stream, plots);
	return rows.body.size() + rows.pinned.size();
}

const KsPerStreamPlots::TaskRows &KsGLWidget::_taskRows(int stream, const KsPerStreamPlots &plots) const
{
	std::array<int, MaxPinnedTracks> pinned{};
	int count = 0;
	for (const auto &pin : _pins)
		if (pin.track.stream == stream && pin.track.pid >= 0)
			pinned[count++] = pin.track.pid;
	const int extension = _extensionHeight > 0 && stream == _extensionStream && _extensionPid > 0 ? _extensionPid : -1;
	auto &rows = plots._taskRows;
	if (rows.extensionPid == extension && rows.configured == plots._taskList && rows.pinned.size() == count &&
	    std::equal(rows.pinned.cbegin(), rows.pinned.cend(), pinned.cbegin()))
		return rows;

	rows.configured = plots._taskList;
	rows.pinned.clear();
	for (int index = 0; index < count; ++index)
		rows.pinned.append(pinned[index]);
	rows.extensionPid = extension;
	const int extensionIndex = extension < 0 ? -1 : plots._taskList.indexOf(extension);
	rows.preview = extension >= 0 && extensionIndex < 0;
	rows.extensionPinned = extension >= 0 && rows.pinned.contains(extension);
	rows.extensionAfter = -1;
	if (!count) {
		rows.body = plots._taskList;
		if (rows.preview)
			rows.body.append(extension);
		if (extension >= 0)
			rows.extensionAfter = rows.preview ? rows.body.size() : extensionIndex + 1;
		return rows;
	}

	rows.body.clear();
	rows.body.reserve(plots._taskList.size() + int(rows.preview && !rows.extensionPinned));
	for (int index = 0; index < plots._taskList.size(); ++index) {
		const int pid = plots._taskList.at(index);
		if (!rows.pinned.contains(pid))
			rows.body.append(pid);
		if (index == extensionIndex)
			rows.extensionAfter = rows.body.size();
	}
	if (rows.preview) {
		if (!rows.extensionPinned)
			rows.body.append(extension);
		rows.extensionAfter = rows.body.size();
	}
	return rows;
}

void KsGLWidget::invalidateTaskPreviewData()
{
	for (const auto &index: qAsConst(_previewIndexes))
		kshark_free_collection_list(index.collection);
	_previewIndexes.clear();
	_previewIndexBytes = 0;
}

void KsGLWidget::invalidateTaskIndexes()
{
	_taskPlotBins.clear();
	invalidateTaskPreviewData();
	kshark_context *context = nullptr;
	if (!kshark_instance(&context))
		return;
	for (auto **link = &context->collections; *link;) {
		auto *collection = *link;
		if (collection->cond != kshark_match_pid) {
			link = &collection->next;
			continue;
		}
		*link = collection->next;
		collection->next = nullptr;
		kshark_free_collection_list(collection);
	}
}

kshark_entry_collection *KsGLWidget::_buildTaskIndex(kshark_context *context, kshark_entry_collection **list,
						       int stream, int pid, size_t matchBegin, size_t matchEnd)
{
	const auto bounds = _data->taskRows(stream, pid);
	if (bounds.first < bounds.second) {
		matchBegin = bounds.first;
		matchEnd = bounds.second;
	} else if (matchBegin >= matchEnd) {
		const auto streamRows = _data->eventStreamRows(stream);
		matchBegin = streamRows.first;
		matchEnd = streamRows.second;
	}
	return kshark_add_collection_with_bounds(context, list, _data->rows(), _data->size(), kshark_match_pid,
						 stream, &pid, 1, 25, matchBegin, matchEnd);
}

kshark_entry_collection *KsGLWidget::_findPreviewIndex(int stream, int pid)
{
	for (int position = 0; position < _previewIndexes.size(); ++position) {
		const auto &index = _previewIndexes.at(position);
		if (index.stream == stream && index.pid == pid) {
			if (position > 0)
				_previewIndexes.move(position, 0);
			return _previewIndexes.first().collection;
		}
	}
	return nullptr;
}

kshark_entry_collection *KsGLWidget::_loadPreviewIndex(kshark_context *context, int stream, int pid,
							       size_t matchBegin, size_t matchEnd)
{
	if (auto *index = _findPreviewIndex(stream, pid))
		return index;

	kshark_entry_collection *list = nullptr;
	auto *collection = _buildTaskIndex(context, &list, stream, pid, matchBegin, matchEnd);
	if (!collection)
		return nullptr;

	const size_t bytes = sizeof(*collection) + sizeof(pid) + 2 * sizeof(size_t) * collection->size;
	_previewIndexes.prepend({stream, pid, collection, bytes});
	_previewIndexBytes += bytes;
	while (_previewIndexes.size() > _previewIndexLimit ||
	       (_previewIndexes.size() > 1 && _previewIndexBytes > _previewIndexBytesLimit)) {
		const auto expired = _previewIndexes.takeLast();
		_previewIndexBytes -= expired.bytes;
		kshark_free_collection_list(expired.collection);
	}
	return collection;
}

void KsGLWidget::setRenderTop(int top)
{
	if (_renderTop != top) {
		_renderTop = top;
		QWidget::update();
	}
}

int KsGLWidget::taskExtensionHeight() const
{
	auto stream = _streamPlots.constFind(_extensionStream);
	return _extensionPid > 0 && stream != _streamPlots.constEnd()
	       ? _extensionHeight : 0;
}

int KsGLWidget::_taskExtensionY(int firstBase, const KsPerStreamPlots::TaskRows &rows) const
{
	const int stride = KS_GRAPH_HEIGHT + _vSpacing;
	return firstBase + rows.extensionAfter * stride + 4 - (rows.extensionPinned ? KS_GRAPH_HEIGHT : stride);
}

int KsGLWidget::taskExtensionTop() const
{
	kshark_context *context = nullptr;
	if (!_data || !_data->size() || _extensionHeight <= 0 || !kshark_instance(&context))
		return -1;

	int base = _plotTopMargin() + KS_GRAPH_HEIGHT + _pinnedStride();
	const int stride = KS_GRAPH_HEIGHT + _vSpacing;
	for (auto plots = _streamPlots.cbegin(); plots != _streamPlots.cend(); ++plots) {
		if (!kshark_get_data_stream(context, plots.key()))
			continue;

		base += (_visibleCpuCount(plots.value()) - (_cpuTracksExpanded ? _pinnedCpuCount(plots.key()) : 0)) * stride;
		const auto &rows = _taskRows(plots.key(), plots.value());
		if (rows.extensionAfter >= 0)
			return _taskExtensionY(base, rows);
		base += rows.body.size() * stride;
	}
	return -1;
}

/** Reimplemented event handler used to receive mouse press events. */
void KsGLWidget::mousePressEvent(QMouseEvent *event)
{
	if (event->button() == Qt::LeftButton && !isEmpty()) {
		_pressedPin = {-1, -1, -1};
		if (_pinButtonAt(event->pos(), &_pressedPin))
			return;
		_posMousePress = _posInRange(event->pos().x());
		_rangeBoundInit(_posMousePress);
	}
}

int KsGLWidget::_pointerHistory(PointerHistory &history, int bin, int stream, int id,
				matching_condition_func collectionMatch,
				decltype(&ksmodel_get_pid_back) lookup)
{
	auto *histo = _model.histo();
	bin = std::clamp(bin, -1, int(histo->n_bins) - 1);
	const bool canExtend = history.stream == stream && history.id == id && bin >= history.first;
	if (canExtend && bin <= history.last)
		return history.value;

	kshark_context *kshark_ctx(nullptr);
	if (!kshark_instance(&kshark_ctx))
		return KS_EMPTY_BIN;

	auto *collection = kshark_find_data_collection(kshark_ctx->collections, collectionMatch, stream, &id, 1);
	const int limit = canExtend ? history.last + 1 : 0;
	for (int current = bin; current >= limit; --current) {
		if (!histo->bin_count[current])
			continue;
		const int value = lookup(histo, current, stream, id, false, collection, nullptr);
		if (value >= 0) {
			history = {stream, id, current, bin, value};
			return value;
		}
	}

	if (canExtend)
		history.last = bin;
	else
		history = {stream, id, -1, bin, lookup(histo, LOWER_OVERFLOW_BIN, stream, id, false, collection, nullptr)};
	return history.value;
}

/** Reimplemented event handler used to receive mouse move events. */
void KsGLWidget::mouseMoveEvent(QMouseEvent *event)
{
	int bin, sd, cpu, pid;
	size_t row;
	bool ret;

	if (isEmpty())
		return;

	if (event->buttons() & Qt::LeftButton) {
		if (_rubberBand.isVisible())
			_rangeBoundStretched(_posInRange(event->pos().x()));
		return;
	}
	if (_rubberBand.isVisible())
		_rubberBand.hide();

	bin = event->pos().x() - _bin0Offset();
	getPlotInfo(event->pos(), &sd, &cpu, &pid);

	ret = _find(bin, sd, cpu, pid, 5, false, &row);
	if (ret) {
		emit found(row);
	} else {
		if (cpu >= 0) {
			pid = _pointerHistory(_pointerTask, bin, sd, cpu, KsUtils::matchCPUVisible, ksmodel_get_pid_back);
		}

		if (pid > 0) {
			cpu = _pointerHistory(_pointerCpu, bin, sd, pid, kshark_match_pid, ksmodel_get_cpu_back);
		}

		emit notFound(ksmodel_bin_ts(_model.histo(), bin), sd, cpu, pid);
	}
}

/** Reimplemented event handler used to receive mouse release events. */
void KsGLWidget::mouseReleaseEvent(QMouseEvent *event)
{
	if (event->button() != Qt::LeftButton)
		return;
	if (_pressedPin.stream >= 0) {
		const auto pressed = _pressedPin;
		_pressedPin = {-1, -1, -1};
		NativeTrack track;
		if (_pinButtonAt(event->pos(), &track) && track.stream == pressed.stream &&
		    track.cpu == pressed.cpu && track.pid == pressed.pid)
			emit toggleTrackPin(track.stream, track.cpu, track.pid);
		return;
	}
	if (!_rubberBand.isVisible())
		return;
	if (isEmpty()) {
		_rubberBand.hide();
		return;
	}

	const auto origin = static_cast<int>(_posMousePress);
	const auto release = _posInRange(event->pos().x());
	const auto offset = _bin0Offset();
	_rangeChanged(qMin(origin, release) - offset, qMax(origin, release) - offset);
}

/** Reimplemented event handler used to receive mouse double click events. */
void KsGLWidget::mouseDoubleClickEvent(QMouseEvent *event)
{
	NativeTrack track;
	if (event->button() == Qt::LeftButton && _pinButtonAt(event->pos(), &track))
		return;

	KsPlot::PlotObject *pluginClicked(nullptr);
	double distance, distanceMin = FONT_HEIGHT;

	for (auto const &s: _shapes) {
		distance = s->distance(event->pos().x(), event->pos().y() + _renderTop);
		if (distance < distanceMin) {
			distanceMin = distance;
			pluginClicked = s;
		}
	}

	if (pluginClicked)
		pluginClicked->doubleClick();

	else if (event->button() == Qt::LeftButton)
		_findAndSelect(event);
}

/** Reimplemented event handler used to receive mouse wheel events. */
void KsGLWidget::wheelEvent(QWheelEvent *event)
{
	event->setAccepted(handleTimelineWheel(event));
}

bool KsGLWidget::handleTimelineWheel(const QWheelEvent *event, bool blocked)
{
	const auto modifiers = event->modifiers();
	if (blocked && modifiers == Qt::ControlModifier)
		return true;
	if (isEmpty() || (modifiers != Qt::ControlModifier &&
			  modifiers != Qt::ShiftModifier && modifiers != Qt::NoModifier))
		return false;

#ifdef QT_VERSION_LESS_5_15
	const int zoomFocus = _zoomBinAt(event->globalPos());
#else
	const int zoomFocus = _zoomBinAt(event->globalPosition().toPoint());
#endif

	if (zoomFocus < 0)
		return false;

	constexpr int notch = 120;
	const auto angle = event->angleDelta();
	const auto pixels = event->pixelDelta();
	if (modifiers == Qt::ControlModifier) {
		const int delta = angle.y() ? angle.y() : pixels.y();
		if (!delta)
			return false;
		constexpr long double scalePerNotch = 0.95L;
		_model.zoomBy(std::pow(scalePerNotch, static_cast<long double>(delta) / notch), zoomFocus);
		return true;
	}

	const auto motion = pixels.isNull() ? angle : pixels;
	const bool horizontal = qAbs(qint64(motion.x())) > qAbs(qint64(motion.y()));
	if (motion.isNull() || (!horizontal && modifiers != Qt::ShiftModifier))
		return false;
	if (blocked || event->buttons() != Qt::NoButton)
		return true;
	const qint64 delta = horizontal ? motion.x() : motion.y();
	const int bins = _model.histo()->n_bins;
	const auto binsPerNotch = qMax(1, bins * 15 / 100);
	const auto distance = qBound<qint64>(1, pixels.isNull() ? qRound64(qAbs(delta) * double(binsPerNotch) / notch)
							       : qAbs(delta), bins);
	if (delta < 0)
		_model.shiftForward(distance);
	else
		_model.shiftBackward(distance);
	return true;
}

int KsGLWidget::_zoomBinAt(const QPoint &globalPos, bool clampToPlot)
{
	const auto *histo = _model.histo();
	const int bins = histo->n_bins;
	const int bin = mapFromGlobal(globalPos).x() - _bin0Offset();
	if (bins <= 0 || !histo->data_size || histo->bin_size <= 0 || (!clampToPlot && (bin < 0 || bin > bins)))
		return -1;
	return qBound(0, bin, bins - 1);
}

/** Reimplemented event handler used to receive key press events. */
void KsGLWidget::keyPressEvent(QKeyEvent *event)
{
	if (handleTimelineKey(event))
		event->accept();
	else
		QOpenGLWidget::keyPressEvent(event);
}

bool KsGLWidget::handleTimelineKey(QKeyEvent *event, bool preserveReadingKeys)
{
	return handleTimelineKey(event, preserveReadingKeys ? KeyArea::Details : KeyArea::Timeline);
}

bool KsGLWidget::handleTimelineKey(QKeyEvent *event, KeyArea area)
{
	if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
		return false;
	if (area != KeyArea::Timeline && (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right ||
				       event->key() == Qt::Key_Home))
		return false;
	if (area == KeyArea::CallTree && (event->key() == Qt::Key_Plus || event->key() == Qt::Key_Minus ||
					 event->key() == Qt::Key_Equal))
		return false;

	if (event->key() == Qt::Key_Question) {
		if (!event->isAutoRepeat())
			showShortcuts(area);
		return true;
	}

	const auto *histo = _model.histo();
	if (isEmpty() || !histo->n_bins || !histo->data_size || histo->bin_size <= 0)
		return false;

	const auto zoomFocus = [this] {
		const QPoint cursor = QCursor::pos();
		const auto *underCursor = QApplication::widgetAt(cursor);
		return underCursor && (underCursor == this || underCursor == _externalTimeRuler) ?
		       _zoomBinAt(cursor, true) : -1;
	};
	const auto pan = qMax<size_t>(1, histo->n_bins * 15 / 100);
	switch (event->key()) {
	case Qt::Key_W:
	case Qt::Key_Plus:
	case Qt::Key_Equal:
		_model.zoomIn(.20, zoomFocus());
		break;
	case Qt::Key_S:
	case Qt::Key_Minus:
		_model.zoomOut(.25, zoomFocus());
		break;
	case Qt::Key_A:
	case Qt::Key_Left:
		_model.shiftBackward(pan);
		break;
	case Qt::Key_D:
	case Qt::Key_Right:
		_model.shiftForward(pan);
		break;
	case Qt::Key_0:
	case Qt::Key_Home:
		if (!event->isAutoRepeat())
			_model.quickZoomOut();
		break;
	case Qt::Key_F:
		if (!event->isAutoRepeat()) {
			bool handled = false;
			emit fitTimelineSelection(handled);
			if (!handled && _mState->markerAPos() >= 0 &&
			    _mState->markerBPos() >= 0)
				zoomToTimeRange(_mState->markerA()._ts, _mState->markerB()._ts);
		}
		break;
	case Qt::Key_G:
		if (!event->isAutoRepeat())
			showGoToTime();
		break;

	default:
		return false;
	}
	return true;
}

bool KsGLWidget::zoomToTimeRange(int64_t first, int64_t last)
{
	auto *histo = _model.histo();
	if (isEmpty() || !histo->n_bins || !histo->data_size)
		return false;

	if (last < first)
		qSwap(first, last);
	const auto start = histo->data[0]->ts;
	const auto end = ksmodel_data_end(histo);
	const int64_t bins = histo->n_bins;
	if (ksmodel_has_extended_end(histo)) {
		first = qBound(start, first, end);
		last = qBound(first, last, end);
		if (first == last) {
			if (last < end)
				++last;
			else
				--first;
		}
		const auto padding = (last - first) / 20;
		const auto min = first - qMin(padding, first - start);
		const auto max = last + qMin(padding, end - last);
		if (histo->min != min || histo->max != max) {
			ksmodel_set_exact_binning(histo, bins, min, max);
			_model.fill(_data);
			QWidget::update();
		}
		return true;
	}
	const auto duration = last - first;
	const auto padding = duration / 20;
	const auto wanted = duration + qMin(padding, first - start) + qMin(padding, end - last);
	const auto span = wanted < bins ? qMax<int64_t>(1, wanted) :
					 ((wanted + bins - 1) / bins) * bins;
	const auto min = qMax(start, qMin(first - (span - duration) / 2, end - span));
	const auto max = min + span;
	if (histo->min == min && histo->max == max)
		return true;

	ksmodel_set_bining(histo, bins, min, max);
	_model.fill(_data);
	QWidget::update();
	return true;
}

void KsGLWidget::showGoToTime()
{
	auto *histo = _model.histo();
	if (isEmpty() || !histo->n_bins || !histo->data_size)
		return;
	auto **traceRows = histo->data;
	const auto rowCount = histo->data_size;
	const auto first = traceRows[0]->ts, last = ksmodel_data_end(histo);
	if (quint64(last) - quint64(first) > quint64(std::numeric_limits<int64_t>::max()))
		return;
	const int64_t extent = last - first;
	const int64_t width = qMin(histo->max - histo->min, extent);
	const auto timeText = [](int64_t time) { return QStringLiteral("%1 ns").arg(time); };

	QDialog dialog(window());
	dialog.setObjectName(QStringLiteral("trace-go-to-time"));
	dialog.setWindowTitle(tr("Go to time"));
	QFormLayout layout(&dialog);
	layout.setRowWrapPolicy(QFormLayout::WrapLongRows);
	QComboBox basis(&dialog);
	basis.setObjectName(QStringLiteral("trace-go-to-time-basis"));
	basis.addItems({tr("Offset from trace start"), tr("Recorded timestamp")});
	layout.addRow(tr("&Time basis:"), &basis);
	QLineEdit start(&dialog), end(&dialog);
	start.setObjectName(QStringLiteral("trace-go-to-time-start"));
	end.setObjectName(QStringLiteral("trace-go-to-time-end"));
	start.setText(timeText(qBound(first, histo->min + width / 2, last) - first));
	end.setPlaceholderText(tr("Optional — leave blank to keep zoom"));
	layout.addRow(tr("&Time / Start:"), &start);
	layout.addRow(tr("&End:"), &end);
	QLabel hint(&dialog), error(&dialog);
	hint.setWordWrap(true);
	error.setObjectName(QStringLiteral("trace-go-to-time-error"));
	error.setWordWrap(true);
	error.hide();
	layout.addRow(&hint);
	layout.addRow(&error);
	QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	auto *go = buttons.button(QDialogButtonBox::Ok);
	go->setText(tr("&Go"));
	go->setDefault(true);
	layout.addRow(&buttons);
	bool recorded = false;
	const auto updateHint = [&] {
		hint.setText(tr("Units: ns, us, ms, s (default: %1). Range: %2 to %3.\n"
				"Leave End blank to center without changing zoom.")
			     .arg(recorded ? tr("s") : tr("ns"), timeText(recorded ? first : 0), timeText(recorded ? last : extent)));
	};
	updateHint();
	const auto fail = [&](QLineEdit &field, const QString &message) {
		error.setText(message);
		error.show();
		field.setFocus();
	};
	const auto readTime = [&](QLineEdit &field) -> std::optional<int64_t> {
		const auto value = KsUtils::parseTraceTime(field.text(), recorded);
		if (!value) {
			fail(field, tr("Enter a decimal time in whole nanoseconds. Example: 1.25 ms."));
			return {};
		}
		if (*value < (recorded ? first : 0) || *value > (recorded ? last : extent)) {
			fail(field, tr("Time is outside the recorded range."));
			return {};
		}
		return recorded ? *value : first + *value;
	};
	for (auto *field : {&start, &end})
		connect(field, &QLineEdit::textEdited, &error, &QLabel::hide);
	connect(&basis, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [&](int index) {
		const auto from = readTime(start);
		const bool hasEnd = !end.text().trimmed().isEmpty();
		const auto to = from && hasEnd ? readTime(end) : std::nullopt;
		if (!from || (hasEnd && !to)) {
			const QSignalBlocker block(&basis);
			basis.setCurrentIndex(recorded ? 1 : 0);
			return;
		}
		recorded = index == 1;
		start.setText(timeText(recorded ? *from : *from - first));
		if (to)
			end.setText(timeText(recorded ? *to : *to - first));
		updateHint();
		error.hide();
	});
	int64_t viewStart = histo->min, viewEnd = histo->max;
	connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	connect(&buttons, &QDialogButtonBox::accepted, &dialog, [&] {
		const auto from = readTime(start);
		if (!from)
			return;
		if (end.text().trimmed().isEmpty()) {
			viewStart = first + qBound(int64_t(0), *from - first - width / 2, extent - width);
			viewEnd = viewStart + width;
			if (!width) {
				viewStart = histo->min;
				viewEnd = histo->max;
			}
		} else {
			const auto to = readTime(end);
			if (!to)
				return;
			if (*to <= *from) {
				fail(end, tr("End must be later than Start."));
				return;
			}
			viewStart = *from;
			viewEnd = *to;
		}
		dialog.accept();
	});
	dialog.resize(454, dialog.sizeHint().height());
	start.setFocus();
	start.selectAll();
	if (dialog.exec() != QDialog::Accepted || !histo->n_bins || histo->data != traceRows || histo->data_size != rowCount ||
	    histo->data[0]->ts != first || ksmodel_data_end(histo) != last ||
	    (histo->min == viewStart && histo->max == viewEnd))
		return;
	ksmodel_set_exact_binning(histo, histo->n_bins, viewStart, viewEnd);
	_model.fill(_data);
	QWidget::update();
}

void KsGLWidget::showTimelineShortcuts()
{
	showShortcuts(KeyArea::Timeline);
}

void KsGLWidget::showShortcuts(KeyArea area)
{
	QDialog dialog(window());
	dialog.setObjectName(QStringLiteral("trace-keyboard-shortcuts"));
	dialog.setWindowTitle(tr("Keyboard Shortcuts"));
	QVBoxLayout layout(&dialog);
	QTabWidget tabs(&dialog);
	tabs.setObjectName(QStringLiteral("trace-shortcut-sections"));
	tabs.setAccessibleName(tr("Shortcut categories"));
	layout.addWidget(&tabs);

	using Shortcut = QPair<QString, QString>;
	const auto addSection = [&](const QString &title, const QString &intro,
				    std::initializer_list<Shortcut> shortcuts) {
		auto *scroll = new QScrollArea(&tabs);
		scroll->setWidgetResizable(true);
		scroll->setFrameShape(QFrame::NoFrame);
		auto *page = new QWidget;
		auto *form = new QFormLayout(page);
		form->setRowWrapPolicy(QFormLayout::WrapLongRows);
		form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
		form->setHorizontalSpacing(16);
		form->setVerticalSpacing(8);
		const auto label = [page](const QString &text) {
			auto *item = new QLabel(text, page);
			item->setTextFormat(Qt::PlainText);
			item->setWordWrap(true);
			item->setAlignment(Qt::AlignLeft | Qt::AlignTop);
			return item;
		};
		form->addRow(label(intro));
		for (const auto &shortcut : shortcuts) {
			auto *keys = label(shortcut.first);
			keys->setWordWrap(false);
			auto font = keys->font();
			font.setBold(true);
			keys->setFont(font);
			form->addRow(keys, label(shortcut.second));
		}
		scroll->setWidget(page);
		return tabs.addTab(scroll, title);
	};

	const auto fit = tr("Fit the inspected call or wait phase, or the range between markers A and B.");
	const auto time = tr("Go to a time or range.");
	const auto stepFind = tr("Next or previous match while Find is open.");
	const int timeline = addSection(tr("Timeline"),
		tr("Zoom or pan without moving the selection or markers. Keys zoom at the pointer over the tracks or ruler, including their edges; elsewhere they zoom at the center."), {
		{tr("W / + / ="), tr("Zoom in.")},
		{tr("S / −"), tr("Zoom out.")},
		{tr("A / ← · D / →"), tr("Pan left or right.")},
		{tr("0 / Home"), tr("Fit the entire trace.")},
		{tr("F"), fit},
		{tr("R"), tr("Set markers A and B to the selected FuncGraph call or wait phase.")},
		{tr("G"), time},
		{tr("Enter"), tr("Open Selection Details for the selected call or wait phase.")},
		{tr("Comma / Period"), tr("Select the previous or next function slice on the same depth lane, respecting the CPU filter.")},
		{tr("↑ / ↓ · [ / ]"), tr("Navigate to the parent, first child, or previous/next sibling call.")},
		{tr("Shift+F10 / Menu"), tr("Open the menu for the selected call or wait phase.")},
		{tr("Ctrl+F"), tr("Find calls in the timeline.")},
		{tr("Ctrl+K"), tr("Find a CPU or task track without moving time.")},
		{tr("F3 / Shift+F3"), stepFind},
		{tr("Ctrl+wheel"), tr("Zoom at the pointer. The wheel alone scrolls tracks.")},
		{tr("Horizontal scroll / Shift+wheel"), tr("Pan the visible time range without changing zoom.")},
		{tr("Drag across plot"), tr("Zoom into the indicated time range.")},
	});
	const int events = addSection(tr("Events"),
		tr("Use these keys with focus in the event table. Search fields keep normal text entry."), {
		{tr("Arrows / Home / End"), tr("Navigate the event table, not the timeline.")},
		{tr("C"), tr("Bring the selected event into view. If it is filtered out, locate it in the timeline without clearing filters.")},
		{tr("Enter"), tr("Inspect the selected event in FuncGraph when available.")},
		{tr("Shift+Enter"), tr("Read the selected event’s original fields.")},
		{tr("Shift+F10 / Menu"), tr("Open the menu for the selected event.")},
		{tr("Ctrl+F"), tr("Find events in the table.")},
		{tr("F3 / Shift+F3"), stepFind},
		{tr("W / S"), tr("Zoom the timeline in or out.")},
		{tr("A / D"), tr("Pan the timeline left or right.")},
		{tr("0"), tr("Fit the entire trace in the timeline.")},
		{tr("F"), fit},
		{tr("G"), time},
	});
	const int callTree = addSection(tr("Call Tree"),
		tr("Use these keys in the call list. Browsing pages or branches does not move the timeline or markers."), {
		{tr("↑ / ↓"), tr("Move between calls.")},
		{tr("← / → · − / +"), tr("Collapse or expand calls.")},
		{tr("Page Up / Page Down"), tr("Scroll within the current page.")},
		{tr("Alt+Page Up / Alt+Page Down"), tr("Load the previous or next recording page.")},
		{tr("C"), tr("Bring the selected call into view or return to its page without moving the timeline.")},
		{tr("Enter"), tr("Inspect the selected call in Selection Details and on the timeline.")},
		{tr("Shift+F10 / Menu"), tr("Open the menu for the selected call, including its original events.")},
		{tr("Ctrl+Shift+Enter"), tr("Focus the selected branch.")},
		{tr("Alt+↑"), tr("Show the parent of the focused branch.")},
		{tr("W / S"), tr("Zoom the timeline in or out.")},
		{tr("A / D"), tr("Pan the timeline left or right.")},
		{tr("0"), tr("Fit the entire trace in the timeline.")},
		{tr("F"), fit},
		{tr("G"), time},
	});
	const int workspace = addSection(tr("Workspace"),
		tr("Move between the timeline, details, and the place you were reading before a jump."), {
		{tr("Ctrl+Shift+P"), tr("Search available navigation, Events, and analysis commands.")},
		{tr("F6 / Shift+F6"), tr("Switch focus between the timeline and the current details page. Reopen details if hidden.")},
		{tr("Ctrl+PgUp / Ctrl+PgDn"), tr("Switch to the previous or next details page without moving the time window.")},
		{tr("Alt+←"), tr("Use the visible Back to … action in Events or Selection Details.")},
		{tr("Alt+Shift+←"), tr("Restore the timeline view from before a FuncGraph jump, when Back to view is available.")},
		{tr("W / S · A / D · 0"), tr("From Selection Details text, zoom, pan, or fit the entire trace without leaving the pane.")},
		{tr("F"), tr("From Selection Details text, fit the call or wait shown there.")},
		{tr("?"), tr("Open this guide from the timeline, Events table, Call Tree list, or Selection Details text.")},
	});
	switch (area) {
	case KeyArea::Timeline: tabs.setCurrentIndex(timeline); break;
	case KeyArea::Events: tabs.setCurrentIndex(events); break;
	case KeyArea::CallTree: tabs.setCurrentIndex(callTree); break;
	case KeyArea::Details: tabs.setCurrentIndex(workspace); break;
	}
	QDialogButtonBox buttons(QDialogButtonBox::Close, &dialog);
	connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	layout.addWidget(&buttons);
	dialog.resize(qBound(360, window()->width() - 32, 620), 460);
	tabs.tabBar()->setFocus(Qt::OtherFocusReason);
	dialog.exec();
}

/**
 * The maximum number of CPU plots to be shown by default when the GUI starts.
 */
#define KS_MAX_START_PLOTS 16

void KsGLWidget::_defaultPlots(kshark_context *kshark_ctx)
{
	struct kshark_data_stream *stream;
	QVector<int> streamIds, plotVec;
	uint64_t tMin, tMax;
	int nCPUs, nBins;

	_model.reset();
	_fitInitialPlot = !isValid();
	_streamPlots.clear();

	/*
	 * Make default CPU and Task lists. All CPUs from all Data streams will
	 * be plotted. No tasks will be plotted.
	 */
	streamIds = KsUtils::getStreamIdList(kshark_ctx);
	for (auto const &sd: streamIds) {
		stream = kshark_ctx->stream[sd];
		nCPUs = stream->n_cpus;
		plotVec.clear();

		/* If the number of CPUs is too big show only the first 16. */
		if (nCPUs > KS_MAX_START_PLOTS / kshark_ctx->n_streams)
			nCPUs = KS_MAX_START_PLOTS / kshark_ctx->n_streams;

		for (int cpu{0}; cpu < stream->n_cpus && plotVec.count() < nCPUs; ++cpu) {
			/* Do not add plots for idle CPUs. */
			if (!kshark_hash_id_find(stream->idle_cpus, cpu))
				plotVec.append(cpu);
		}

		_streamPlots[sd]._cpuList = plotVec;
		_streamPlots[sd]._taskList = {};
	}

	/*
	 * From the size of the widget, calculate the number of bins.
	 * One bin will correspond to one pixel.
	 */
	nBins = width() - _bin0Offset() - _hMargin;
	if (nBins < 0)
		nBins = 0;

	/* Now load the entire set of trace data. */
	tMin = _data->rows()[0]->ts;
	tMax = _data->rows()[_data->size() - 1]->ts;
	_model.histo()->data_end = _data->timelineEnd();
	ksmodel_set_full_binning(_model.histo(), nBins, tMin, tMax);
}

/**
 * @brief Load and show trace data.
 *
 * @param data: Input location for the KsDataStore object.
 *		KsDataStore::loadDataFile() must be called first.
 * @param resetPlots: If true, all existing graphs are closed
 *		      and a default configuration of graphs is displayed
 *		      (all CPU plots). If false, the current set of graphs
 *		      is preserved.
 */
void KsGLWidget::loadData(KsDataStore *data, bool resetPlots)
{
	_plotHits.clear();
	invalidateTaskIndexes();
	invalidateTaskLabels();
	kshark_context *kshark_ctx(nullptr);

	if (!kshark_instance(&kshark_ctx) || !kshark_ctx->n_streams)
		return;

	loadColors();

	_data = data;
	if (resetPlots) {
		clearPinnedTrack();
		_defaultPlots(kshark_ctx);
	}

	_model.fill(_data);
}

/**
 * Create a Hash table of Rainbow colors. The sorted Pid values are mapped to
 * the palette of Rainbow colors.
 */
void KsGLWidget::loadColors()
{
	_cpuPlotBins.clear();
	_taskPlotBins.clear();
	_pidColors.clear();
	_pidColors = KsPlot::taskColorTable();
	_cpuColors.clear();
	_cpuColors = KsPlot::CPUColorTable();
	_streamColors.clear();
	_streamColors = KsPlot::streamColorTable();
}

/**
 * Position the graphical elements of the marker according to the current
 * position of the graphs inside the GL widget.
 */
void KsGLWidget::setMarkPoints(const KsDataStore &data, KsGraphMark *mark)
{
	const kshark_entry *e = data.rows()[mark->_pos];
	int sd = e->stream_id;

	mark->_mark.setDPR(_dpr);
	mark->_mark.setX(mark->_bin + _bin0Offset());
	mark->_mark.setY(markerLineTop(), height() - _vMargin / 4);

	mark->_mark.setCPUVisible(false);
	mark->_mark.setTaskVisible(false);
	mark->_mark.setComboVisible(false);

	const auto markerFits = [this](int base, bool pinned) {
		return !hasPinnedTrack() || pinned || base - _renderTop >= pinnedTrackBandHeight();
	};
	const int cpuTop = e->cpu >= 0 ? nativeTrackTop({sd, e->cpu, -1}) : -1;
	if (cpuTop >= 0 && _model.histo()->n_bins && markerFits(cpuTop + KS_GRAPH_HEIGHT, isPinnedTrack(sd, e->cpu, -1))) {
		mark->_mark.setCPUY(cpuTop + KS_GRAPH_HEIGHT);
		mark->_mark.setCPUVisible(true);
	}

	if (const auto plots = _streamPlots.constFind(sd); plots != _streamPlots.cend()) {
		for (int index = 0; index < plots->_taskGraphPids.size(); ++index) {
			if (plots->_taskGraphPids[index] == e->pid && plots->_taskGraphs[index] &&
			    markerFits(plots->_taskGraphs[index]->base(), isPinnedTrack(sd, -1, e->pid))) {
				mark->_mark.setTaskY(plots->_taskGraphs[index]->base());
				mark->_mark.setTaskVisible(true);
			}
		}
	}

	for (auto const &c: _comboPlots)
		for (auto const &p: c) {
			if (p._streamId != e->stream_id || !p._graph || !markerFits(p.base(), false))
				continue;

			if (p._type & KSHARK_CPU_DRAW &&
			    p._id == e->cpu) {
				mark->_mark.setComboY(p.base());
				mark->_mark.setComboVisible(true);
			} else if (p._type & KSHARK_TASK_DRAW &&
				   p._id == e->pid) {
				mark->_mark.setComboY(p.base());
				mark->_mark.setComboVisible(true);
			}
		}
}

void KsGLWidget::_drawAxisX(float size)
{
	int64_t model_min = model()->histo()->min;
	int64_t model_max = model()->histo()->max;
	uint64_t sec, usec, tsMid;
	char *tMin, *tMid, *tMax;
	int mid = (width() - _bin0Offset() - _hMargin) / 2;
	int y_1 = _vMargin * 5 / 4;
	int y_2 = _vMargin * 6 / 4;
	int count;

	KsPlot::Point a0(_bin0Offset(), y_1);
	KsPlot::Point a1(_bin0Offset(), y_2);
	KsPlot::Point b0(_bin0Offset() + mid, y_1);
	KsPlot::Point b1(_bin0Offset() + mid, y_2);
	KsPlot::Point c0(width() - _hMargin, y_1);
	KsPlot::Point c1(width() - _hMargin, y_2);

	a0._size = c0._size = _dpr;

	a0.draw();
	c0.draw();
	KsPlot::drawLine(a0, a1, {}, size);
	KsPlot::drawLine(b0, b1, {}, size);
	KsPlot::drawLine(c0, c1, {}, size);
	KsPlot::drawLine(a0, c0, {}, size);

	if (model_min < 0)
		model_min = 0;

	kshark_convert_nano(model_min, &sec, &usec);
	count = asprintf(&tMin,"%" PRIu64 ".%06" PRIu64 "", sec, usec);
	if (count <= 0)
		return;

	tsMid = (model_min + model_max) / 2;
	kshark_convert_nano(tsMid, &sec, &usec);
	count = asprintf(&tMid, "%" PRIu64 ".%06" PRIu64 "", sec, usec);
	if (count <= 0)
		return;

	kshark_convert_nano(model_max, &sec, &usec);
	count = asprintf(&tMax, "%" PRIu64 ".%06" PRIu64 "", sec, usec);
	if (count <= 0)
		return;

	ksplot_print_text(&_font, nullptr,
			  a0.x(),
			  a0.y() - _hMargin / 2,
			  tMin);

	ksplot_print_text(&_font, nullptr,
			  b0.x() - _font.char_width * count / 2,
			  b0.y() - _hMargin / 2,
			  tMid);

	ksplot_print_text(&_font, nullptr,
			  c0.x() - _font.char_width * count,
			  c0.y() - _hMargin / 2,
			  tMax);

	free(tMin);
	free(tMid);
	free(tMax);
}

QString KsGLWidget::_taskPlotLabel(int stream, int pid)
{
	const auto key = qMakePair(stream, pid);
	const auto found = _taskPlotLabels.constFind(key);
	if (found != _taskPlotLabels.cend())
		return found.value();

	const auto label = KsUtils::taskPlotName(stream, pid);
	if (!label.isEmpty() && _taskPlotLabels.size() < 4096)
		_taskPlotLabels.insert(key, label);
	return label;
}

void KsGLWidget::invalidateTaskLabels()
{
	_taskPlotLabels.clear();
	_labelLists.clear();
	_comboLabels.clear();
	_maxLabelChars = 0;
}

bool KsGLWidget::_labelListsMatch() const
{
	if (!_maxLabelChars || _labelLists.size() != _streamPlots.size())
		return false;

	auto saved = _labelLists.cbegin();
	for (auto stream = _streamPlots.cbegin(); stream != _streamPlots.cend(); ++stream, ++saved) {
		if (saved.key() != stream.key() || saved->cpus != stream->_cpuList || saved->tasks != stream->_taskList)
			return false;
	}

	int index = 0;
	for (const auto &combo : _comboPlots) {
		for (const auto &plot : combo) {
			if (index == _comboLabels.size() ||
			    _comboLabels[index++] != std::array<int, 3>{plot._streamId, plot._type, plot._id})
				return false;
		}
	}
	return index == _comboLabels.size();
}

void KsGLWidget::_updateLabelSize()
{
	if (!_labelListsMatch()) {
		_labelLists.clear();
		_comboLabels.clear();
		_maxLabelChars = 10;
		for (auto stream = _streamPlots.cbegin(); stream != _streamPlots.cend(); ++stream) {
			_labelLists.insert(stream.key(), {stream->_cpuList, stream->_taskList});
			for (const int pid : stream->_taskList)
				_maxLabelChars = qMax(_maxLabelChars, _taskPlotLabel(stream.key(), pid).size());
			for (const int cpu : stream->_cpuList)
				_maxLabelChars = qMax(_maxLabelChars, KsUtils::cpuPlotName(cpu).size());
		}
		for (const auto &combo : qAsConst(_comboPlots)) {
			for (const auto &plot : combo) {
				_comboLabels.append({plot._streamId, plot._type, plot._id});
				if (plot._type & KSHARK_TASK_DRAW)
					_maxLabelChars = qMax(_maxLabelChars, _taskPlotLabel(plot._streamId, plot._id).size());
				else if (plot._type & KSHARK_CPU_DRAW)
					_maxLabelChars = qMax(_maxLabelChars, KsUtils::cpuPlotName(plot._id).size());
			}
		}
	}

	_labelSize = _maxLabelChars * _font.char_width + FONT_WIDTH * 2 + PinButtonSpace;
}

void KsGLWidget::_makeGraphs()
{
	int base(_plotTopMargin() + KS_GRAPH_HEIGHT + _pinnedStride()), sd;

	/* The very first thing to do is to clean up. */
	_freeGraphs();
	_taskExtensionRect = {};

	if (!_data || !_data->size())
		return;

	_updateLabelSize();
	const int stride = KS_GRAPH_HEIGHT + _vSpacing;
	const int firstPlotY = _renderTop - stride;
	const int lastPlotY = _renderTop + QWidget::height() + stride;
	const auto offscreen = [&](int plotBase) {
		return plotBase < firstPlotY || plotBase - KS_GRAPH_HEIGHT > lastPlotY;
	};
	const auto drawVisibleRun = [&](int begin, int end, const auto &addTrack) {
		const int runBase = base;
		const int count = end - begin;
		const int lastBase = lastPlotY + KS_GRAPH_HEIGHT;
		if (runBase <= lastBase) {
			const int first = qMax(0, (firstPlotY - runBase + stride - 1) / stride);
			const int limit = qMin(count, (lastBase - runBase) / stride + 1);
			for (int index = first; index < limit; ++index) {
				base = runBase + index * stride;
				addTrack(begin + index);
			}
		}
		base = runBase + count * stride;
	};

	auto lamAddGraph = [&](int sd, KsPlot::Graph *graph, int vSpace=0, int pinIndex=-1, bool highlighted=false) {
		if (!graph)
			return graph;

		KsPlot::Color color = {255, 255, 255}; // White
		/*
		 * Calculate the base level of the CPU graph inside the widget.
		 * Remember that the "Y" coordinate is inverted.
		 */

		graph->setBase(pinIndex >= 0 ? _pinnedBase(pinIndex) : base);

		/*
		 * If we have multiple Data streams use the color of the stream
		 * for the label of the graph.
		 */
		if (KsUtils::getNStreams() > 1)
			color = KsPlot::getColor(&_streamColors, sd);
		else if (pinIndex >= 0)
			color = {222, 232, 248};
		if (highlighted)
			color = {255, 225, 153};

		graph->setLabelAppearance(&_font,
					  color,
					  _labelSize,
					  _hMargin);

		_graphs[sd].append(graph);
		if (pinIndex >= 0)
			_pins[pinIndex].graph = graph;
		else
			base += graph->height() + vSpace;

		return graph;
	};

	for (auto it = _streamPlots.begin(); it != _streamPlots.end(); ++it) {
		sd = it.key();
		const auto highlighted = [&](int cpu, int pid) {
			return _highlightedTrack.stream == sd && _highlightedTrack.cpu == cpu && _highlightedTrack.pid == pid;
		};
		it->_cpuGraphs.clear();
		const auto &cpus = it->_cpuList;
		const auto addCpu = [&](int index, int pinIndex) {
			const int cpu = cpus.at(index);
			auto *graph = lamAddGraph(sd, _newCPUGraph(sd, cpu), _vSpacing, pinIndex, highlighted(cpu, -1));
			if (graph) {
				it->_cpuGraphs.append({cpu, graph});
				if (pinIndex < 0)
					_plotHits.push_back({graph->base(), {sd, cpu, -1}, false});
			}
		};
		std::array<std::pair<int, int>, MaxPinnedTracks> cpuPins;
		int pinCount = 0;
		for (int pinIndex = 0; pinIndex < _pins.size(); ++pinIndex) {
			const auto &track = _pins.at(pinIndex).track;
			if (track.stream == sd && track.cpu >= 0) {
				const int index = cpus.indexOf(track.cpu);
				if (index >= 0)
					cpuPins[pinCount++] = {index, pinIndex};
			}
		}
		std::sort(cpuPins.begin(), cpuPins.begin() + pinCount);
		const auto addBodyCpu = [&](int index) { addCpu(index, -1); };
		int firstCpu = 0;
		for (int pin = 0; pin < pinCount; ++pin) {
			const auto [index, pinIndex] = cpuPins[pin];
			if (_cpuTracksExpanded)
				drawVisibleRun(firstCpu, index, addBodyCpu);
			addCpu(index, pinIndex);
			firstCpu = index + 1;
		}
		if (_cpuTracksExpanded)
			drawVisibleRun(firstCpu, cpus.size(), addBodyCpu);

		const auto &rows = _taskRows(sd, it.value());
		it->_taskGraphPids.clear();
		it->_taskGraphs.clear();
		const auto addTask = [&](int pid, int pinIndex) {
			auto *graph = lamAddGraph(sd, _newTaskGraph(sd, pid), _vSpacing, pinIndex, highlighted(-1, pid));
			if (graph) {
				it->_taskGraphPids.append(pid);
				it->_taskGraphs.append(graph);
				if (pinIndex < 0)
					_plotHits.push_back({graph->base(), {sd, -1, pid}, false});
			}
		};
		for (const int pid : rows.pinned)
			addTask(pid, _pinIndex(sd, -1, pid));

		const auto addBodyTask = [&](int index) { addTask(rows.body.at(index), -1); };
		if (rows.extensionAfter >= 0) {
			_taskExtensionRect = QRect(_bin0Offset(), _taskExtensionY(base, rows), _model.histo()->n_bins, _extensionHeight);
			drawVisibleRun(0, rows.extensionAfter, addBodyTask);
			base += _extensionHeight;
			drawVisibleRun(rows.extensionAfter, rows.body.size(), addBodyTask);
		} else {
			drawVisibleRun(0, rows.body.size(), addBodyTask);
		}
	}

	kshark_context *comboContext = nullptr;
	if (!_comboPlots.isEmpty())
		kshark_instance(&comboContext);
	for (auto &combo: _comboPlots) {
		for (auto &plot: combo) {
			plot._graph = nullptr;
			const bool task = plot._type & KSHARK_TASK_DRAW;
			const bool cpu = plot._type & KSHARK_CPU_DRAW;
			if (!comboContext || (!task && (!cpu || !_model.histo()->n_bins)) ||
			    !kshark_get_data_stream(comboContext, plot._streamId))
				continue;
			if (offscreen(base)) {
				base += KS_GRAPH_HEIGHT;
				continue;
			}
			sd = plot._streamId;
			plot._graph = lamAddGraph(sd, task ? _newTaskGraph(sd, plot._id) : _newCPUGraph(sd, plot._id));
			if (plot._graph) {
				_plotHits.push_back({plot.base(), {sd, cpu ? plot._id : -1, !cpu && task ? plot._id : -1}, true});
				if (&plot != &combo.last())
					plot._graph->setDrawBase(false);
			}
		}

		base += _vSpacing;
	}
}

void KsGLWidget::_makePluginShapes()
{
	kshark_context *kshark_ctx(nullptr);
	kshark_draw_handler *draw_handlers;
	struct kshark_data_stream *stream;
	KsCppArgV cppArgv;
	int sd;

	if (!kshark_instance(&kshark_ctx))
		return;

	/* The very first thing to do is to clean up. */
	freePluginShapes();

	cppArgv._histo = _model.histo();
	cppArgv._shapes = &_shapes;

	for (auto it = _streamPlots.constBegin(); it != _streamPlots.constEnd(); ++it) {
		sd = it.key();
		stream = kshark_get_data_stream(kshark_ctx, sd);
		if (!stream)
			continue;

		for (const auto &[cpu, graph] : it->_cpuGraphs) {
			cppArgv._graph = graph;
			cppArgv._shapes = isPinnedTrack(sd, cpu, -1) ? &_pinnedShapes : &_shapes;
			draw_handlers = stream->draw_handlers;
			while (draw_handlers) {
				draw_handlers->draw_func(cppArgv.toC(),
							sd,
							cpu,
							KSHARK_CPU_DRAW);

				draw_handlers = draw_handlers->next;
			}
		}

		for (int g = 0; g < it->_taskGraphPids.count(); ++g) {
			cppArgv._graph = it.value()._taskGraphs[g];
			if (!cppArgv._graph)
				continue;
			cppArgv._shapes = isPinnedTrack(sd, -1, it->_taskGraphPids[g]) ? &_pinnedShapes : &_shapes;
			draw_handlers = stream->draw_handlers;
			while (draw_handlers) {
				draw_handlers->draw_func(cppArgv.toC(),
							sd,
							it->_taskGraphPids[g],
							KSHARK_TASK_DRAW);

				draw_handlers = draw_handlers->next;
			}
		}
	}

	cppArgv._shapes = &_shapes;
	for (auto const &c: _comboPlots) {
		for (auto const &p: c) {
			if (!p._graph)
				continue;
			stream = kshark_get_data_stream(kshark_ctx, p._streamId);
			if (!stream)
				continue;
			draw_handlers = stream->draw_handlers;
			cppArgv._graph = p._graph;
			while (draw_handlers) {
				draw_handlers->draw_func(cppArgv.toC(),
							 p._streamId,
							 p._id,
							 p._type);

				draw_handlers = draw_handlers->next;
			}
		}
	}
}

KsPlot::Graph *KsGLWidget::_newCPUGraph(int sd, int cpu)
{
	kshark_context *kshark_ctx(nullptr);
	if (!kshark_instance(&kshark_ctx))
		return nullptr;

	const auto *stream = kshark_get_data_stream(kshark_ctx, sd);
	if (!stream)
		return nullptr;

	auto graph = std::make_unique<KsPlot::Graph>(_model.histo(), &_pidColors, &_pidColors);
	if (!graph->size())
		return nullptr;

	graph->setIdleSuppressed(true, stream->idle_pid);
	graph->setHeight(KS_GRAPH_HEIGHT);
	graph->setLabelText(KsUtils::cpuPlotName(cpu).toStdString());
	auto *col = kshark_find_data_collection(kshark_ctx->collections,
					       KsUtils::matchCPUVisible,
					       sd, &cpu, 1);
	graph->setDataCollectionPtr(col);

	_fillPlotBins(*graph, sd, cpu, false);
	return graph.release();
}

KsPlot::Graph *KsGLWidget::_newTaskGraph(int sd, int pid)
{
	/*
	 * The Task graph needs to know the colors of the tasks and the colors
	 * of the CPUs.
	 */
	kshark_context *kshark_ctx(nullptr);
	if (!kshark_instance(&kshark_ctx) || !kshark_get_data_stream(kshark_ctx, sd))
		return nullptr;

	auto graph = std::make_unique<KsPlot::Graph>(_model.histo(), &_pidColors, &_cpuColors);
	if (!graph->size())
		return nullptr;

	graph->setHeight(KS_GRAPH_HEIGHT);
	const bool preview = isTaskPreview(sd, pid) || _isTemporaryPin(sd, pid);
	QString name = _taskPlotLabel(sd, pid);
	if (preview && _font.char_width > 0) {
		const int maxChars = _maxLabelChars;
		if (name.size() > maxChars) {
			const QString pidText = QString::number(pid);
			const int prefixChars = maxChars - pidText.size() - 4;
			name = prefixChars > 0 ? name.left(prefixChars) + QStringLiteral("...-") + pidText : pidText;
		}
	}
	graph->setLabelText(name.toStdString());

	auto *col = kshark_find_data_collection(kshark_ctx->collections, kshark_match_pid, sd, &pid, 1);

	if (!col && preview) {
		col = _loadPreviewIndex(kshark_ctx, sd, pid);
	} else if (!col) {
		/*
		 * If a data collection for this task does not exist,
		 * register a new one.
		 */
		col = _buildTaskIndex(kshark_ctx, &kshark_ctx->collections, sd, pid);
	}

	/*
	 * Data collections are efficient only when used on graphs, having a
	 * lot of empty bins.
	 * TODO: Determine the optimal criteria to decide whether to use or
	 * not use data collection for this graph.
	 */
	if (_data->size() < 1e6 &&
	    col && col->size &&
	    _data->size() / col->size < 100) {
		/*
		 * No need to use collection in this case. Free the collection
		 * data, but keep the collection registered. This will prevent
		 * from recalculating the same collection next time when this
		 * task is ploted.
		 */
		kshark_reset_data_collection(col);
	}

	graph->setDataCollectionPtr(col);
	_fillPlotBins(*graph, sd, pid, true);
	return graph.release();
}

void KsGLWidget::_fillPlotBins(KsPlot::Graph &graph, int stream, int id, bool isTask)
{
	auto &cache = isTask ? _taskPlotBins : _cpuPlotBins;
	const auto key = qMakePair(stream, id);
	if (const auto *cached = cache.object(key); cached && graph.restorePlotBins(cached->bins))
		return;
	KsPlot::Graph::DenseCpuEvents hoverEvents;
	if (isTask)
		graph.fillTaskGraph(stream, id);
	else
		graph.fillCPUGraph(stream, id, &hoverEvents);
	const size_t cost = sizeof(CachedPlotBins) + size_t(graph.size()) * sizeof(KsPlot::Graph::PlotBin) +
			    hoverEvents.capacity() * sizeof(KsPlot::Graph::DenseCpuEvents::value_type);
	if (cost <= size_t(cache.maxCost()))
		cache.insert(key, new CachedPlotBins{graph.savePlotBins(), std::move(hoverEvents)}, int(cost));
}

ssize_t KsGLWidget::denseCpuHoverRow(int stream, int cpu, int column) const
{
	const auto *cached = _cpuPlotBins.object(qMakePair(stream, cpu));
	if (!cached)
		return -1;
	const auto &events = cached->hoverEvents;
	const auto found = std::lower_bound(events.cbegin(), events.cend(), column,
		[](const auto &event, int target) { return event.first < target; });
	return found != events.cend() && found->first == column ? found->second : -1;
}

/**
 * @brief Find the KernelShark entry under the the cursor.
 *
 * @param point: The position of the cursor.
 * @param variance: The variance of the position (range) in which an entry will
 *		    be searched.
 * @param joined: It True, search also in the associated CPU/Task graph.
 * @param index: Output location for the index of the entry under the cursor.
 * 		 If no entry has been found, the outputted value is zero.
 *
 * @returns True, if an entry has been found, otherwise False.
 */
bool KsGLWidget::find(const QPoint &point, int variance, bool joined,
		      size_t *index)
{
	int bin, sd, cpu, pid;

	/*
	 * Get the bin, pid and cpu numbers.
	 * Remember that one bin corresponds to one pixel.
	 */
	bin = point.x() - _bin0Offset();
	getPlotInfo(point, &sd, &cpu, &pid);

	return _find(bin, sd, cpu, pid, variance, joined, index);
}

int KsGLWidget::_getNextCPU(int bin, int sd, int pid)
{
	kshark_context *kshark_ctx(nullptr);
	kshark_entry_collection *col;
	int cpu;

	if (!kshark_instance(&kshark_ctx))
		return KS_EMPTY_BIN;

	col = kshark_find_data_collection(kshark_ctx->collections,
					  kshark_match_pid,
					  sd, &pid, 1);
	if (!col && (isTaskPreview(sd, pid) || _isTemporaryPin(sd, pid)))
		col = _findPreviewIndex(sd, pid);
	if (!col)
		return KS_EMPTY_BIN;

	for (int i = bin; i < _model.histo()->n_bins; ++i) {
		cpu = ksmodel_get_cpu_front(_model.histo(), i, sd, pid,
					    false, col, nullptr);
		if (cpu >= 0)
			return cpu;
	}

	return KS_EMPTY_BIN;
}

bool KsGLWidget::_find(int bin, int sd, int cpu, int pid,
		       int variance, bool joined, size_t *row)
{
	int hSize = _model.histo()->n_bins;
	ssize_t found;

	if (bin < 0 || bin > hSize || (cpu < 0 && pid < 0)) {
		/*
		 * The click is outside of the range of the histogram.
		 * Do nothing.
		 */
		*row = 0;
		return false;
	}

	auto lamGetEntryByCPU = [&](int b) {
		/* Get the first data entry in this bin. */
		found = ksmodel_first_index_at_cpu(_model.histo(),
						   b, sd, cpu);
		if (found < 0) {
			/*
			 * The bin is empty or the entire connect of the bin
			 * has been filtered.
			 */
			return false;
		}

		*row = found;
		return true;
	};

	auto lamGetEntryByPid = [&](int b) {
		/* Get the first data entry in this bin. */
		found = ksmodel_first_index_at_pid(_model.histo(),
						   b, sd, pid);
		if (found < 0) {
			/*
			 * The bin is empty or the entire connect of the bin
			 * has been filtered.
			 */
			return false;
		}

		*row = found;
		return true;
	};

	auto lamFindEntryByCPU = [&](int b) {
		/*
		 * The click is over the CPU graphs. First try the exact
		 * match.
		 */
		if (lamGetEntryByCPU(bin))
			return true;

		/* Now look for a match, nearby the position of the click. */
		for (int i = 1; i < variance; ++i) {
			if (bin + i <= hSize && lamGetEntryByCPU(bin + i))
				return true;

			if (bin - i >= 0 && lamGetEntryByCPU(bin - i))
				return true;
		}

		*row = 0;
		return false;
	};

	auto lamFindEntryByPid = [&](int b) {
		/*
		 * The click is over the Task graphs. First try the exact
		 * match.
		 */
		if (lamGetEntryByPid(bin))
			return true;

		/* Now look for a match, nearby the position of the click. */
		for (int i = 1; i < variance; ++i) {
			if ((bin + i <= hSize) && lamGetEntryByPid(bin + i))
				return true;

			if ((bin - i >= 0) && lamGetEntryByPid(bin - i))
				return true;
		}

		*row = 0;
		return false;
	};

	if (cpu >= 0)
		return lamFindEntryByCPU(bin);

	if (pid >= 0) {
		bool ret = lamFindEntryByPid(bin);

		/*
		 * If no entry has been found and we have a joined search, look
		 * for an entry on the next CPU used by this task.
		 */
		if (!ret && joined) {
			cpu = _getNextCPU(sd, bin, pid);
			ret = lamFindEntryByCPU(bin);
		}

		return ret;
	}

	*row = 0;
	return false;
}

bool KsGLWidget::_findAndSelect(QMouseEvent *event)
{
	size_t row;
	bool found = find(event->pos(), 10, true, &row);

	if (found) {
		emit select(row);
		emit updateView(row, true);
	}

	return found;
}

void KsGLWidget::_rangeBoundInit(int x)
{
	/*
	 * Set the origin of the rubber band that shows the new range. Only
	 * the X coordinate of the origin matters. The Y coordinate will be
	 * set to zero.
	 */
	_rubberBandOrigin.rx() = x;
	_rubberBandOrigin.ry() = 0;

	_rubberBand.setGeometry(_rubberBandOrigin.x(),
				_rubberBandOrigin.y(),
				0, 0);

	/* Make the rubber band visible, although its size is zero. */
	_rubberBand.show();
}

void KsGLWidget::_rangeBoundStretched(int x)
{
	QPoint pos;

	pos.rx() = x;
	pos.ry() = QWidget::height();

	/*
	 * Stretch the rubber band between the origin position and the current
	 * position of the mouse. Only the X coordinate matters. The Y
	 * coordinate will be the height of the widget.
	 */
	if (_rubberBandOrigin.x() < pos.x()) {
		_rubberBand.setGeometry(QRect(_rubberBandOrigin.x(),
					      _rubberBandOrigin.y(),
					      pos.x() - _rubberBandOrigin.x(),
					      pos.y() - _rubberBandOrigin.y()));
	} else {
		_rubberBand.setGeometry(QRect(pos.x(),
					      _rubberBandOrigin.y(),
					      _rubberBandOrigin.x() - pos.x(),
					      pos.y() - _rubberBandOrigin.y()));
	}
}

void KsGLWidget::_rangeChanged(int binMin, int binMax)
{
	/* The rubber band is no longer needed. Make it invisible. */
	_rubberBand.hide();

	if ( (binMax - binMin) < 4) {
		/* Most likely this is an accidental click. Do nothing. */
		return;
	}

	/*
	 * Calculate the new range of the histogram. The number of bins will
	 * stay the same.
	 */

	auto *histo = _model.histo();
	const auto min = ksmodel_bin_ts(histo, binMin);
	const auto max = ksmodel_bin_ts(histo, binMax);
	if (min >= max)
		return;

	/* Recalculate the model and update the markers. */
	ksmodel_set_bining(histo, histo->n_bins, min, max);
	_model.fill(_data);
	_mState->updateMarkers(*_data, this);
}

int KsGLWidget::_posInRange(int x)
{
	int posX;
	if (x < _bin0Offset())
		posX = _bin0Offset();
	else if (x > (width() - _hMargin))
		posX = width() - _hMargin;
	else
		posX = x;

	return posX;
}

/**
 * @brief Get information about the graph plotted at given position (under the mouse).
 *
 * @param point: The position to be inspected.
 * @param sd: Output location for the Data stream Identifier of the graph.
 * @param cpu: Output location for the CPU Id of the graph, or -1 if this is
 *	       a Task graph.
 * @param pid: Output location for the Process Id of the graph, or -1 if this is
 *	       a CPU graph.
 */
std::vector<KsGLWidget::PlotHit>::const_iterator KsGLWidget::_plotHitAfter(int contentY) const
{
	return std::upper_bound(_plotHits.cbegin(), _plotHits.cend(), contentY,
		[](int position, const PlotHit &candidate) { return position < candidate.base; });
}

QRect KsGLWidget::_pinButtonRect(int base) const
{
	return {_hMargin + _labelSize - PinButtonSize - 2,
		base - _renderTop - (KS_GRAPH_HEIGHT + PinButtonSize) / 2,
		PinButtonSize, PinButtonSize};
}

bool KsGLWidget::_pinButtonAt(const QPoint &point, NativeTrack *track) const
{
	const auto column = _pinButtonRect(_renderTop);
	if (point.x() < column.left() || point.x() > column.right() || !rect().contains(point) || isEmpty())
		return false;

	if (point.y() < pinnedTrackBandHeight()) {
		const int index = _pinAtY(point.y());
		if (index < 0 || !_pins.at(index).graph || !_pinButtonRect(_pinnedBase(index)).contains(point))
			return false;
		*track = _pins.at(index).track;
		return true;
	}

	const auto hit = _plotHitAfter(point.y() + _renderTop);
	if (hit == _plotHits.cend() || hit->combo || !_pinButtonRect(hit->base).contains(point))
		return false;
	*track = hit->track;
	return true;
}

void KsGLWidget::_drawPinButtons(int pinHeight)
{
	static const QPolygon glyph(QVector<QPoint>{{-4, -6}, {4, -6}, {2, -5}, {2, -1}, {4, 1},
						     {-4, 1}, {-2, -1}, {-2, -5}, {-4, -6}});
	QPainter painter(this);
	painter.setRenderHint(QPainter::Antialiasing);
	const auto draw = [&](const QRect &button, bool pinned) {
		painter.save();
		painter.translate(button.center());
		if (pinned) {
			painter.setPen(Qt::NoPen);
			painter.setBrush(QColor(36, 78, 140));
			painter.drawRoundedRect(QRect(-9, -9, 19, 19), 4, 4);
		} else {
			painter.rotate(32);
		}
		painter.setPen(QPen(pinned ? QColor(Qt::white) : QColor(73, 90, 110), 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		painter.setBrush(Qt::NoBrush);
		painter.drawPolyline(glyph);
		painter.drawLine(0, 1, 0, 6);
		painter.restore();
	};

	for (int index = 0; index < _pins.size(); ++index)
		if (_pins.at(index).graph)
			draw(_pinButtonRect(_pinnedBase(index)), true);
	painter.setClipRect(QRect(0, pinHeight, width(), QWidget::height() - pinHeight));
	for (auto hit = _plotHitAfter(_renderTop + pinHeight); hit != _plotHits.cend(); ++hit) {
		const auto button = _pinButtonRect(hit->base);
		if (button.top() >= QWidget::height())
			break;
		if (!hit->combo && button.bottom() >= pinHeight)
			draw(button, false);
	}
}

int KsGLWidget::_pinAtY(int viewportY) const
{
	const int relative = viewportY - _plotTopMargin();
	if (relative <= 0)
		return -1;
	const int index = relative / _pinRowStride(), offset = relative % _pinRowStride();
	return index < _pins.size() && offset > 0 && offset < KS_GRAPH_HEIGHT ? index : -1;
}

bool KsGLWidget::getPlotInfo(const QPoint &point, int *sd, int *cpu, int *pid, bool *combo)
{
	const int contentY = point.y() + _renderTop;

	*sd = *cpu = *pid = -1;
	if (combo)
		*combo = false;
	if (hasPinnedTrack() && point.y() < pinnedTrackBandHeight()) {
		const int index = _pinAtY(point.y());
		if (index < 0)
			return false;
		const auto &track = _pins.at(index).track;
		*sd = track.stream;
		*cpu = track.cpu;
		*pid = track.pid;
		return true;
	}

	const auto hit = _plotHitAfter(contentY);
	if (hit == _plotHits.cend() || contentY <= hit->base - KS_GRAPH_HEIGHT)
		return false;

	const auto &track = hit->track;
	if (!hit->combo && ((!_cpuTracksExpanded && track.cpu >= 0) || isPinnedTrack(track.stream, track.cpu, track.pid)))
		return false;
	*sd = track.stream;
	*cpu = track.cpu;
	*pid = track.pid;
	if (combo)
		*combo = hit->combo;
	return true;
}
