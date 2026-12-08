// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsMainWindow.cpp
 *  @brief   KernelShark GUI main window.
 */

// C
#include <sys/stat.h>
#include <unistd.h>
#include <pwd.h>
#include <algorithm>
#include <memory>

// Qt
#include <QClipboard>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QAbstractItemView>
#include <QEventLoop>
#include <QMenu>
#include <QFileDialog>
#include <QHash>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenuBar>
#include <QLabel>
#include <QListWidget>
#include <QLocalSocket>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScopedValueRollback>
#include <QSet>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>

// KernelShark
#include "libkshark.h"
#include "libkshark-tepdata.h"
#include "KsCmakeDef.hpp"
#include "KsMainWindow.hpp"
#include "KsAdvFilteringDialog.hpp"

using namespace KsWidgetsLib;

static constexpr int RecentTraceLimit = 8;
static const auto RecentTraceKey = QStringLiteral("funcgraph/recentTraces");
static const auto EventsStartVisibleKey = QStringLiteral("workspace/eventsStartVisible");

namespace {
constexpr int RecentTraceDirectoryRole = Qt::UserRole + 1;

class WorkspaceDivider : public QSplitterHandle {
public:
	using QSplitterHandle::QSplitterHandle;

protected:
	void paintEvent(QPaintEvent *event) override
	{
		if (hasFocus()) {
			QPainter painter(this);
			painter.fillRect(rect(), palette().brush(QPalette::Highlight));
		} else {
			QSplitterHandle::paintEvent(event);
		}
	}
};

class RecentTraceDelegate : public QStyledItemDelegate {
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		QStyleOptionViewItem item(option);
		initStyleOption(&item, index);
		auto titleFont = item.font;
		titleFont.setBold(true);
		return {0, QFontMetrics(titleFont).height() + item.fontMetrics.height() + 2 * VerticalPadding + LineGap};
	}

	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		QStyleOptionViewItem item(option);
		initStyleOption(&item, index);
		const auto title = item.text;
		item.text.clear();
		item.showDecorationSelected = true;
		const auto *style = item.widget ? item.widget->style() : QApplication::style();
		style->drawControl(QStyle::CE_ItemViewItem, &item, painter, item.widget);

		const auto content = item.rect.adjusted(HorizontalPadding, VerticalPadding, -HorizontalPadding, -VerticalPadding);
		if (content.isEmpty())
			return;
		const auto group = !(item.state & QStyle::State_Enabled) ? QPalette::Disabled :
				   item.state & QStyle::State_Active ? QPalette::Active : QPalette::Inactive;
		const auto color = item.state & QStyle::State_Selected ? QPalette::HighlightedText : QPalette::Text;
		const auto alignment = QStyle::visualAlignment(item.direction, Qt::AlignLeading | Qt::AlignVCenter);
		auto titleFont = item.font;
		titleFont.setBold(true);
		const QFontMetrics titleMetrics(titleFont);
		const QRect titleRect(content.topLeft(), QSize(content.width(), titleMetrics.height()));
		const QRect directoryRect(content.left(), titleRect.bottom() + 1 + LineGap, content.width(), item.fontMetrics.height());
		painter->save();
		painter->setClipRect(item.rect, Qt::IntersectClip);
		painter->setPen(item.palette.color(group, color));
		painter->setFont(titleFont);
		painter->drawText(titleRect, alignment | Qt::TextSingleLine, titleMetrics.elidedText(title, Qt::ElideMiddle, content.width()));
		painter->setFont(item.font);
		painter->drawText(directoryRect, alignment | Qt::TextSingleLine,
				  item.fontMetrics.elidedText(index.data(RecentTraceDirectoryRole).toString(), Qt::ElideMiddle, content.width()));
		painter->restore();
	}

private:
	static constexpr int HorizontalPadding = 8;
	static constexpr int VerticalPadding = 4;
	static constexpr int LineGap = 2;
};

QString droppedTracePath(const QDropEvent &event)
{
	if (!event.possibleActions().testFlag(Qt::CopyAction) || !event.mimeData()->hasUrls())
		return {};

	const auto urls = event.mimeData()->urls();
	if (urls.size() != 1)
		return {};

	const auto &url = urls.front();
	if (!url.isLocalFile() || !url.host().isEmpty())
		return {};

	const auto path = url.toLocalFile();
	return QDir::isAbsolutePath(path) ? path : QString();
}

class TraceReadJob : public QThread {
public:
	explicit TraceReadJob(const std::function<void()> &read) : _read(read) {}

protected:
	void run() override { _read(); }

private:
	std::function<void()> _read;
};

void runTraceRead(QWidget *window, const QString &label, const std::function<void()> &read)
{
	QDialog progress(window, Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint);
	progress.setObjectName(QStringLiteral("trace-loading-progress"));
	progress.setWindowTitle(QObject::tr("KernelShark"));
	progress.setWindowModality(Qt::WindowModal);
	auto *layout = new QVBoxLayout(&progress);
	auto *message = new QLabel(label, &progress);
	message->setTextFormat(Qt::PlainText);
	message->setWordWrap(true);
	layout->addWidget(message);
	auto *indicator = new QProgressBar(&progress);
	indicator->setRange(0, 0);
	layout->addWidget(indicator);
	progress.setMinimumWidth(320);

	TraceReadJob job(read);
	QEventLoop loop;
	QObject::connect(&job, &QThread::finished, &loop, &QEventLoop::quit, Qt::QueuedConnection);
	QTimer::singleShot(120, &progress, [&] {
		if (job.isRunning())
			progress.show();
	});
	const bool updatesEnabled = window->updatesEnabled();
	window->setUpdatesEnabled(false);
	job.start();
	loop.exec(QEventLoop::ExcludeUserInputEvents);
	job.wait();
	const bool restoreActivation = progress.isActiveWindow();
	progress.hide();
	if (restoreActivation)
		window->activateWindow();
	window->setUpdatesEnabled(updatesEnabled);
}
}

QSplitterHandle *KsMainWindow::WorkspaceSplitter::createHandle()
{
	return new WorkspaceDivider(orientation(), this);
}

void KsMainWindow::WorkspaceSplitter::stepDivider(int delta)
{
	if (orientation() == Qt::Horizontal && isRightToLeft())
		delta = -delta;
	const int position = sizes().value(0);
	const int target = closestLegalPosition(position + delta, 1);
	if (target != position)
		moveSplitter(target, 1);
}

/** Create KernelShark Main window. */
KsMainWindow::KsMainWindow(QWidget *parent)
: QMainWindow(parent),
  _splitter(Qt::Vertical, this),
  _traceWorkspaceFocus(this),
  _traceDetailsPreviousPage(this),
  _traceDetailsNextPage(this),
  _data(this),
  _view(this),
  _graph(this),
  _mState(this),
  _plugins(this),
  _capture(this),
  _captureLocalServer(this),
  _openAction("Open Trace File", this),
  _appendAction("Append Trace File", this),
  _restoreSessionAction("Restore Last Session", this),
  _importSessionAction(tr("Open Saved Session…"), this),
  _exportSessionAction("Export Session", this),
  _quitAction("Quit", this),
  _graphFilterSyncCBox(nullptr),
  _listFilterSyncCBox(nullptr),
  _showEventsAction("Show events", this),
  _showTasksAction("Show tasks", this),
  _showCPUsAction("Show CPUs", this),
  _advanceFilterAction("TEP Advance Filtering", this),
  _clearAllFilters("Clear all filters", this),
  _cpuSelectAction("CPUs", this),
  _taskSelectAction("Tasks", this),
  _managePluginsAction("Manage Plotting plugins", this),
  _addPluginsAction("Add plugins", this),
  _captureAction("Record", this),
  _addOffcetAction("Add Time Offset", this),
  _colorAction(this),
  _colSlider(this),
  _colorPhaseSlider(Qt::Horizontal, this),
  _fullScreenModeAction("Full Screen Mode", this),
  _aboutAction("About", this),
  _contentsAction("Contents", this),
  _bugReportAction("Report a bug", this),
  _deselectShortcut(this),
  _settings(_getCacheDir() + "/setting.ini", QSettings::IniFormat),
  _workspacePreferences(QSettings::IniFormat, QSettings::UserScope,
			QStringLiteral("funcgraph"), QStringLiteral("kernelshark")),
  _workInProgress(this),
  _updateSessionSize(true)
{
	setWindowTitle(QStringLiteral("FuncGraph"));
	setAcceptDrops(true);
	_createActions();
	_createMenus();
	_initCapture();
	_plugins.registerPluginMenues();

	if (geteuid() == 0)
		_rootWarning();

	_splitter.addWidget(&_graph);
	_initTraceDetails();
	_initStartPage();
	_workspace.addWidget(&_startPage);
	_workspace.addWidget(&_splitter);
	setCentralWidget(&_workspace);

	/*
	 * Add Status bar. First of all remove the bottom margins of the table
	 * so that the Status bar can nicely stick to it.
	 */
	QMargins m = _view.layout()->contentsMargins();
	m.setBottom(0);
	_view.layout()->setContentsMargins(m);

	/* Now create the Status bar and the "Work In Progress" Widget. */
	QStatusBar *sb = statusBar();
	sb->setFixedHeight(1.2 * FONT_HEIGHT);
	_workInProgress.addToStatusBar(sb);

	_graph.setWipPtr(&_workInProgress);
	_graph.glPtr()->setWipPtr(&_workInProgress);
	_view.setWipPtr(&_workInProgress);

	connect(&_splitter,	&QSplitter::splitterMoved,
		this,		&KsMainWindow::_splitterMoved);

	_view.setMarkerSM(&_mState);
	_view.eventTable()->installEventFilter(this);
	connect(&_mState,	&KsDualMarkerSM::markSwitchForView,
		&_view,		&KsTraceViewer::markSwitch);

	_graph.setMarkerSM(&_mState);

	connect(&_mState,	&KsDualMarkerSM::updateGraph,
		&_graph,	&KsTraceGraph::markEntry);

	connect(&_mState,	&KsDualMarkerSM::updateView,
		&_view,		&KsTraceViewer::showRow);

	connect(&_view,		&KsTraceViewer::select,
		&_graph,	&KsTraceGraph::markEntry);
	connect(&_view, &KsTraceViewer::showInTimeline, this, [this](size_t row) {
		if (_graph.isBusy() || row >= static_cast<size_t>(_data.size()))
			return;
		const auto *histo = _graph.glPtr()->model()->histo();
		const int64_t previousMin = histo->min, previousMax = histo->max;
		const int previousScroll = _graph.timelineScrollTop();
		revealTraceRow(row);
		emit traceEventLocated(row, previousMin, previousMax, previousScroll);
	});
	connect(&_view, &KsTraceViewer::panToMatchingEvent, this, [this](int64_t timestamp) {
		if (_graph.isBusy())
			return;
		auto *model = _graph.glPtr()->model();
		const auto *histo = model->histo();
		const int64_t previousMin = histo->min, previousMax = histo->max;
		const int previousScroll = _graph.timelineScrollTop();
		model->jumpTo(timestamp);
		if (histo->min == previousMin && histo->max == previousMax)
			return;
		_mState.updateMarkers(_data, _graph.glPtr());
		emit traceEventScopePanned(previousMin, previousMax, previousScroll);
	});
	connect(&_view, &KsTraceViewer::filterVisibleTimeRequested, this, [this] {
		if (_graph.isBusy())
			return;
		const auto *histogram = _graph.glPtr()->model()->histo();
		if (histogram->n_bins)
			_view.filterToTimelineWindow(histogram->min, histogram->max);
	});
	auto *eventTimeMenu = _view.eventTimeMenu();
	eventTimeMenu->addSection(tr("For new recordings"));
	auto *startVisible = eventTimeMenu->addAction(tr("Start with visible time"));
	startVisible->setObjectName(QStringLiteral("trace-events-start-visible"));
	startVisible->setCheckable(true);
	startVisible->setToolTip(tr("For newly opened recordings, Events follows the timeline. The current recording and saved sessions keep their own time scope."));
	connect(eventTimeMenu, &QMenu::aboutToShow, this, [this, startVisible] {
		startVisible->setChecked(_workspacePreferences.value(EventsStartVisibleKey, true).toBool());
	});
	connect(startVisible, &QAction::triggered, this, [this](bool checked) {
		_workspacePreferences.setValue(EventsStartVisibleKey, checked);
		_workspacePreferences.sync();
	});
	connect(&_graph, &KsTraceGraph::browseVisibleEventsRequested, this,
		[this](KsTraceGraph::VisibleEventsMode mode, int64_t first, int64_t last) {
		if (_graph.isBusy() || _data.size() <= 0 || first > last)
			return;
		if (mode == KsTraceGraph::VisibleEventsMode::FixedRange) {
			visitTraceRangeEvents(first, last);
			return;
		}
		_view.followTimelineWindow();
		_focusEventsFromTimeline();
	});
	connect(&_graph, &KsTraceGraph::browseTrackColumnRequested, this,
		[this](int64_t first, int64_t last, int stream, int cpu, int pid) {
		if (!_graph.isBusy() && _view.filterToTrackColumn(first, last, stream, cpu, pid))
			_focusEventsFromTimeline();
	});
	auto *timelineModel = _graph.glPtr()->model();
	connect(timelineModel, &QAbstractItemModel::modelReset, this, [this, timelineModel] {
		const auto *histogram = timelineModel->histo();
		if (histogram->n_bins && histogram->data_size)
			_view.updateTimelineWindow(qMakePair(histogram->min, histogram->max));
		else
			_view.updateTimelineWindow(std::nullopt);
	});

	connect(&_view,		&KsTraceViewer::addTaskPlot,
		&_graph,	&KsTraceGraph::addTaskPlot);

	connect(_graph.glPtr(), &KsGLWidget::updateView,
		&_view,		&KsTraceViewer::showRow);

	connect(&_graph,	&KsTraceGraph::deselect,
		this,		&KsMainWindow::_deselectActive);

	connect(&_view,		&KsTraceViewer::deselect,
		this,		&KsMainWindow::_deselectActive);

	connect(&_data, &KsDataStore::rowsAboutToReorder, this, [this] {
		_reorderAnchors = _captureRowAnchors();
		_view.prepareRowReorder();
	});
	connect(&_data, &KsDataStore::updateWidgets, this, [this](KsDataStore *data, KsDataStore::UpdateKind kind) {
		if (kind == KsDataStore::UpdateKind::Rows && _reorderAnchors) {
			const auto anchors = std::move(*_reorderAnchors);
			_reorderAnchors.reset();
			_restoreRowAnchors(anchors);
		} else {
			if (kind == KsDataStore::UpdateKind::Rows)
				clearTraceDetailsReturn();
			_view.update(data, kind);
		}
	});

	connect(&_data,		&KsDataStore::updateWidgets,
		&_graph,	&KsTraceGraph::update);

	connect(&_plugins,	&KsPluginManager::dataReload,
		&_data,		&KsDataStore::reload);

	_deselectShortcut.setKey(Qt::CTRL + Qt::Key_D);
	connect(&_deselectShortcut,	&QShortcut::activated,
		this,			&KsMainWindow::_deselectActive);

	connect(&_mState,	&KsDualMarkerSM::deselectA,
		this,		&KsMainWindow::_deselectA);

	connect(&_mState,	&KsDualMarkerSM::deselectB,
		this,		&KsMainWindow::_deselectB);

	_lastDataFilePath = _settings.value("dataPath").toString();
	_lastConfFilePath = _settings.value("confPath").toString();
	_lastPluginFilePath = _settings.value("pluginPath").toString();

	_refreshRecentTraces();
	_resizeEmpty();
	_focusStartPage();
}

void KsMainWindow::_initStartPage()
{
	_startPage.setObjectName(QStringLiteral("trace-start-page"));
	auto *layout = new QVBoxLayout(&_startPage);
	const int margin = FONT_HEIGHT;
	layout->setContentsMargins(margin, margin, margin, margin);
	layout->setSpacing(qMax(6, margin / 2));
	auto *title = new QLabel(tr("Start analysis"), &_startPage);
	auto font = title->font();
	font.setPixelSize(qMax(22, margin * 3 / 2));
	font.setBold(true);
	title->setFont(font);
	layout->addWidget(title);
	auto *description = new QLabel(tr("Open or drop a trace-cmd recording, or reopen a saved session to continue your analysis."), &_startPage);
	description->setWordWrap(true);
	layout->addWidget(description);
	_startOpen = new QPushButton(tr("Open Trace File…"), &_startPage);
	_startOpen->setObjectName(QStringLiteral("trace-start-open"));
	_startOpen->setIcon(style()->standardIcon(QStyle::SP_DialogOpenButton));
	_startOpen->setAutoDefault(true);
	connect(_startOpen, &QPushButton::clicked, &_openAction, &QAction::trigger);
	layout->addWidget(_startOpen, 0, Qt::AlignLeft);
	auto *sessions = new QHBoxLayout;
	auto *openSession = new QPushButton(_importSessionAction.text(), &_startPage);
	openSession->setObjectName(QStringLiteral("trace-start-open-session"));
	openSession->setIcon(_importSessionAction.icon());
	openSession->setToolTip(tr("Open a workspace saved with Export Session"));
	connect(openSession, &QPushButton::clicked, &_importSessionAction, &QAction::trigger);
	sessions->addWidget(openSession);
	const auto cacheDir = _getCacheDir(false);
	const QFileInfo lastSession(QDir(cacheDir).filePath(QStringLiteral("lastsession.json")));
	if (lastSession.isFile() && lastSession.isReadable()) {
		auto *restore = new QPushButton(tr("Restore Last Session"), &_startPage);
		restore->setObjectName(QStringLiteral("trace-start-restore"));
		restore->setIcon(_restoreSessionAction.icon());
		restore->setToolTip(tr("Reopen the recordings with the last timeline, markers and Events view"));
		connect(restore, &QPushButton::clicked, &_restoreSessionAction, &QAction::trigger);
		sessions->addWidget(restore);
	}
	sessions->addStretch();
	layout->addLayout(sessions);
	auto *recentTitle = new QLabel(tr("Recent traces"), &_startPage);
	font = recentTitle->font();
	font.setBold(true);
	recentTitle->setFont(font);
	layout->addWidget(recentTitle);
	_recentHint = new QLabel(&_startPage);
	_recentHint->setWordWrap(true);
	layout->addWidget(_recentHint);
	_recentTraces = new QListWidget(&_startPage);
	_recentTraces->setObjectName(QStringLiteral("trace-start-recent"));
	_recentTraces->setAccessibleName(tr("Recent traces"));
	_recentTraces->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	_recentTraces->setItemDelegate(new RecentTraceDelegate(_recentTraces));
	layout->addWidget(_recentTraces, 1);
	connect(_recentTraces, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
		_openRecentTrace(item->data(Qt::UserRole).toString());
	});
}

QStringList KsMainWindow::_recentTracePaths()
{
	_settings.sync();
	return QStringList(_settings.value(RecentTraceKey).toStringList().mid(0, RecentTraceLimit));
}

void KsMainWindow::_refreshRecentTraces()
{
	const auto paths = _recentTracePaths();
	const bool browsing = _recentTraces->hasFocus();
	const auto *selected = _recentTraces->currentItem();
	const auto selectedPath = browsing && selected ? selected->data(Qt::UserRole).toString() : QString();
	const int selectedRow = _recentTraces->currentRow();
	_recentTraces->clear();
	_recentTraces->setEnabled(!paths.isEmpty());
	_recentHint->setText(paths.isEmpty() ? tr("Recordings you open will appear here.") :
			     tr("Use the arrow keys and Enter, or double-click a recording."));
	if (_recentMenu) {
		_recentMenu->clear();
		if (paths.isEmpty())
			_recentMenu->addAction(tr("No recent traces"))->setEnabled(false);
	}
	for (const auto &path : paths) {
		const QFileInfo file(path);
		const auto label = tr("%1  —  %2").arg(file.fileName(), file.absolutePath());
		auto *item = new QListWidgetItem(file.fileName(), _recentTraces);
		item->setData(Qt::UserRole, path);
		item->setData(RecentTraceDirectoryRole, file.absolutePath());
		item->setData(Qt::AccessibleTextRole, label);
		item->setToolTip(path);
		if (_recentMenu) {
			auto actionText = label;
			actionText.replace(QLatin1Char('&'), QStringLiteral("&&"));
			auto *action = _recentMenu->addAction(actionText);
			connect(action, &QAction::triggered, this, [this, path] { _openRecentTrace(path); }, Qt::QueuedConnection);
			action->setToolTip(path);
		}
	}
	if (!paths.isEmpty()) {
		const int samePath = paths.indexOf(selectedPath);
		_recentTraces->setCurrentRow(samePath >= 0 ? samePath : browsing ? qBound(0, selectedRow, paths.size() - 1) : 0);
	} else if (browsing) {
		_focusStartPage();
	}
	if (_recentMenu && !paths.isEmpty()) {
		_recentMenu->addSeparator();
		auto *clear = _recentMenu->addAction(tr("Clear Recent Traces"));
		connect(clear, &QAction::triggered, this, [this] {
			_settings.sync();
			_settings.remove(RecentTraceKey);
			_refreshRecentTraces();
		}, Qt::QueuedConnection);
	}
}

void KsMainWindow::_openRecentTrace(const QString &path)
{
	if (_loadingTrace)
		return;

	if (QFileInfo(path).isFile()) {
		loadDataFile(path);
		return;
	}
	auto paths = _recentTracePaths();
	if (paths.removeAll(path))
		_settings.setValue(RecentTraceKey, paths);
	_refreshRecentTraces();
	statusBar()->showMessage(tr("Trace file not found: %1").arg(path), 10000);
}

void KsMainWindow::_rememberTrace(const QString &path)
{
	auto paths = _recentTracePaths();
	paths.removeAll(path);
	paths.prepend(path);
	_settings.setValue(RecentTraceKey, QStringList(paths.mid(0, RecentTraceLimit)));
	_lastDataFilePath = QFileInfo(path).absolutePath();
	_refreshRecentTraces();
}

void KsMainWindow::_showTraceWorkspace(bool hasTrace)
{
	_workspace.setCurrentWidget(hasTrace ? static_cast<QWidget *>(&_splitter) : &_startPage);
	_traceWorkspaceFocus.setEnabled(hasTrace);
	_updateTraceDetailsPageActions();
	_initWorkspaceSplit();
	if (!hasTrace)
		_focusStartPage();
}

void KsMainWindow::_focusStartPage()
{
	if (_recentTraces->count())
		_recentTraces->setFocus(Qt::OtherFocusReason);
	else
		_startOpen->setFocus(Qt::OtherFocusReason);
}

void KsMainWindow::_initTraceDetails()
{
	_traceDetailsTabs.setObjectName(QStringLiteral("trace-details-tabs"));
	_traceDetailsTabs.setAccessibleName(tr("Trace details tabs"));
	_traceDetailsTabs.setExpanding(false);
	_traceDetailsTabs.setDrawBase(false);
	_traceDetailsTabs.installEventFilter(this);
	_traceDetailsPicker.setObjectName(QStringLiteral("trace-details-picker"));
	_traceDetailsPicker.setAccessibleName(tr("Trace details page"));
	_traceDetailsPicker.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	_traceDetailsPicker.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	_traceDetailsPicker.hide();
	_traceDetailsToggle.setObjectName(QStringLiteral("trace-details-toggle"));
	_traceDetailsToggle.setText(tr("Hide details"));
	_traceWorkspaceFocus.setObjectName(QStringLiteral("trace-workspace-focus"));
	_traceWorkspaceFocus.setText(tr("Switch Focus: Timeline / Details"));
	_traceWorkspaceFocus.setShortcuts({QKeySequence(Qt::Key_F6), QKeySequence(Qt::SHIFT | Qt::Key_F6)});
	_traceWorkspaceFocus.setShortcutContext(Qt::WindowShortcut);
	_traceWorkspaceFocus.setAutoRepeat(false);
	_traceWorkspaceFocus.setEnabled(false);
	addAction(&_traceWorkspaceFocus);
	connect(&_traceWorkspaceFocus, &QAction::triggered, this, &KsMainWindow::_switchTraceWorkspaceFocus);
	_traceDetailsPreviousPage.setText(tr("Previous Details Page"));
	_traceDetailsPreviousPage.setShortcut(QKeySequence(Qt::CTRL | Qt::Key_PageUp));
	_traceDetailsPreviousPage.setObjectName(QStringLiteral("trace-details-previous-page"));
	_traceDetailsNextPage.setText(tr("Next Details Page"));
	_traceDetailsNextPage.setShortcut(QKeySequence(Qt::CTRL | Qt::Key_PageDown));
	_traceDetailsNextPage.setObjectName(QStringLiteral("trace-details-next-page"));
	for (auto *action : {&_traceDetailsPreviousPage, &_traceDetailsNextPage}) {
		action->setAutoRepeat(false);
		action->setEnabled(false);
		addAction(action);
	}
	connect(&_traceDetailsPreviousPage, &QAction::triggered, this, [this] { _stepTraceDetailsPage(-1); });
	connect(&_traceDetailsNextPage, &QAction::triggered, this, [this] { _stepTraceDetailsPage(1); });
	_traceDetailsGrowAction.setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
	_traceDetailsGrowAction.setShortcutContext(Qt::WindowShortcut);
	_traceDetailsGrowAction.setAutoRepeat(false);
	addAction(&_traceDetailsGrowAction);
	_updateTraceDetailsGrowControl(false);
	_traceDetailsGrowButton.setObjectName(QStringLiteral("trace-details-grow"));
	_traceDetailsGrowButton.setDefaultAction(&_traceDetailsGrowAction);
	_traceDetailsGrowButton.setToolButtonStyle(Qt::ToolButtonIconOnly);
	_traceDetailsGrowButton.setFocusPolicy(Qt::TabFocus);
	_traceDetailsSideAction.setObjectName(QStringLiteral("trace-details-side-action"));
	_traceDetailsSideAction.setText(tr("Details on the right"));
	_traceDetailsSideAction.setCheckable(true);
	_traceDetailsSideAction.setEnabled(false);
	_traceDetailsSideAction.setIcon(style()->standardIcon(QStyle::SP_ArrowRight));
	_traceDetailsSideButton.setObjectName(QStringLiteral("trace-details-side"));
	_traceDetailsSideButton.setDefaultAction(&_traceDetailsSideAction);
	_traceDetailsSideButton.setToolButtonStyle(Qt::ToolButtonIconOnly);
	_traceDetailsSideButton.setFocusPolicy(Qt::TabFocus);
	_traceDetailsSideButton.hide();
	_traceDetailsPreferenceWrite.setInterval(180);
	_traceDetailsPreferenceWrite.setSingleShot(true);
	connect(&_traceDetailsPreferenceWrite, &QTimer::timeout, this, &KsMainWindow::_saveTraceDetailsPreferences);
	connect(&_traceDetailsSideAction, &QAction::triggered, this, [this] {
		_saveTraceDetailsPreferences();
		_applyTraceDetailsSplit();
	});
	connect(&_traceDetailsGrowAction, &QAction::triggered, this, [this] {
		_setTraceDetailsGrown(!_traceDetailsGrown);
	});
	_traceDetailsReturn.setObjectName(QStringLiteral("trace-details-return"));
	_traceDetailsReturn.setIcon(style()->standardIcon(QStyle::SP_ArrowBack));
	_traceDetailsReturn.setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	_traceDetailsReturn.hide();
	_traceDetailsBack.setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
	_traceDetailsBack.setShortcutContext(Qt::WindowShortcut);
	_traceDetailsBack.setAutoRepeat(false);
	_traceDetailsBack.setEnabled(false);
	addAction(&_traceDetailsBack);
	connect(&_traceDetailsBack, &QAction::triggered, this, [this] {
		if (!_traceDetailsReturns.isEmpty() && _traceDetailsReturns.constLast().page) {
			_traceDetailsReturn.click();
		} else if (!_traceDetailsPages.isHidden()) {
			const auto action = _traceDetailsLocalBack.value(_traceDetailsPages.currentWidget());
			if (action && action->isEnabled())
				action->trigger();
		}
	});
	_traceDetailsHeader = new QHBoxLayout;
	_traceDetailsHeader->setContentsMargins(0, 0, 4, 0);
	_traceDetailsHeader->addWidget(&_traceDetailsTabs, 1, Qt::AlignBottom);
	_traceDetailsHeader->addWidget(&_traceDetailsPicker, 1, Qt::AlignVCenter);
	_traceDetailsHeader->addWidget(&_traceDetailsReturn);
	_traceDetailsHeader->addWidget(&_traceDetailsGrowButton);
	_traceDetailsHeader->addWidget(&_traceDetailsSideButton);
	_traceDetailsHeader->addWidget(&_traceDetailsToggle);
	auto *layout = new QVBoxLayout(&_traceDetails);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	layout->addLayout(_traceDetailsHeader);
	layout->addWidget(&_traceDetailsPages, 1);
	_traceDetails.setObjectName(QStringLiteral("trace-details"));
	_traceDetails.installEventFilter(this);
	addTraceDetailsTab(&_view, tr("Events"), QStringLiteral("events"));
	setTraceDetailsColumnsAction(&_view, QStringLiteral("events"), _view.eventColumnsAction());
	setTraceDetailsFillSpace(&_view, 50);
	connect(this, &KsMainWindow::traceRowsLoaded, this, [this] {
		if (_traceDetailsPages.currentWidget() == &_view && _traceDetailsFillsSpace())
			_scheduleTraceDetailsSplit();
	});
	connect(&_view, &KsTraceViewer::eventToolbarHeightChanged, this, [this] {
		if (_traceDetailsPages.currentWidget() == &_view)
			_scheduleTraceDetailsSplit();
	});
	connect(&_traceDetailsTabs, &QTabBar::currentChanged, this, [this](int index) {
		const auto *previous = _traceDetailsPages.currentWidget();
		const auto *focus = focusWidget();
		const bool transferFocus = previous && (focus == previous || previous->isAncestorOf(focus));
		const QPointer<QWidget> page = _traceDetailsPages.widget(index);
		const QPointer<QWidget> remembered = transferFocus && page ? page->focusWidget() : nullptr;
		_traceDetailsPicker.setCurrentIndex(index);
		_traceDetailsPages.setCurrentIndex(index);
		if (!_traceDetailsReturns.isEmpty() && _traceDetailsPages.currentWidget() != _traceDetailsReturns.constLast().destination)
			clearTraceDetailsReturn();
		_setTraceDetailsExpanded(true);
		_updateTraceDetailsBackShortcut();
		_applyTraceDetailsSplit();
		if (transferFocus && page && page == _traceDetailsPages.currentWidget())
			_focusTraceDetailsPage(remembered);
	});
	connect(&_traceDetailsPicker, qOverload<int>(&QComboBox::activated), this, [this](int index) {
		_traceDetailsTabs.setCurrentIndex(index);
		_setTraceDetailsExpanded(true);
		if (!_traceDetailsPicker.browsing())
			_focusChosenTraceDetailsPage(index);
	});
	connect(&_traceDetailsReturn, &QToolButton::clicked, this, [this] {
		if (_traceDetailsReturns.isEmpty())
			return;
		const auto [page, destination, focus, entry, scroll, fields, timelineWasCollapsed] = _traceDetailsReturns.takeLast();
		if (!page || _traceDetailsPages.indexOf(page) < 0) {
			clearTraceDetailsReturn();
			return;
		}
		showTraceDetailsTab(page);
		_updateTraceDetailsReturn();
		if (timelineWasCollapsed) {
			if (*timelineWasCollapsed)
				_setTraceDetailsExpanded(false);
			_graph.glPtr()->setFocus(Qt::OtherFocusReason);
			return;
		}
		const auto row = _data.rowOf(entry);
		if (row >= 0 || (scroll && page == &_view)) {
			const bool changed = _view.originalSelectedRow() != row;
			if (changed && row < 0)
				_view.clearSelection();
			if (scroll)
				_view.restoreReadingPosition(row, _data.rowOf(scroll->top), scroll->horizontal,
							     scroll->clippedPixels, scroll->wideHorizontal);
			else
				_view.revealRow(row);
			if (changed && row >= 0)
				emit traceRowRestored(row);
		}
		if (focus && focus->isVisible() && focus->isEnabled() && focus->focusPolicy() != Qt::NoFocus)
			focus->setFocus(Qt::OtherFocusReason);
		else
			_focusTraceDetailsPage();
		if (fields && row >= 0 && row < _data.size())
			_view.restoreEventFields(row, *fields);
	});
	connect(this, &KsMainWindow::traceRowsLoading, this, [this] {
		_setTraceDetailsGrown(false);
	});
	connect(&_traceDetailsTabs, &QTabBar::tabBarClicked, this, [this](int index) {
		if (index >= 0)
			_setTraceDetailsExpanded(true);
	});
	connect(&_traceDetailsToggle, &QToolButton::clicked, this, [this] {
		const bool opening = _traceDetailsPages.isHidden();
		if (!opening && !_traceDetailsReturns.isEmpty() && _traceDetailsReturns.constLast().timelineWasCollapsed)
			clearTraceDetailsReturn();
		_setTraceDetailsExpanded(opening);
	});
	_splitter.addWidget(&_traceDetails);
	_splitter.setChildrenCollapsible(false);
	_splitter.setStretchFactor(0, 1);
	_splitter.setStretchFactor(1, 1);
	auto *divider = _splitter.handle(1);
	divider->setObjectName(QStringLiteral("trace-workspace-divider"));
	divider->setAccessibleName(tr("Timeline and details divider"));
	divider->setFocusPolicy(Qt::TabFocus);
	divider->installEventFilter(this);
	setTabOrder(_graph.glPtr(), divider);
	setTabOrder(divider, &_traceDetailsTabs);
	setTabOrder(&_traceDetailsTabs, &_traceDetailsPicker);
	connect(&_graph, &KsTraceGraph::fullTimelineHeightChanged, this, [this] {
		if (_splitter.orientation() != Qt::Vertical || _traceDetailsPages.isHidden())
			return;
		if (_traceDetailsGrown || _traceDetailsFillsSpace())
			_scheduleTraceDetailsSplit();
		else
			_traceDetailsGrowAction.setEnabled(_traceDetailsExtent() < _grownTraceDetailsExtent(_traceDetailsAvailable()));
	});
}

void KsMainWindow::addTraceDetailsTab(QWidget *page, const QString &title, const QString &sessionKey)
{
	if (_traceDetailsPages.indexOf(page) < 0) {
		if (!sessionKey.isEmpty())
			page->setProperty(traceDetailsSessionKeyProperty, sessionKey);
		_traceDetailsPages.addWidget(page);
		_traceDetailsTabs.addTab(title);
		_traceDetailsPicker.addItem(title);
		_updateTraceDetailsPageActions();
		_adaptTraceDetailsHeader(width());
	}
}

void KsMainWindow::setTraceDetailsLocalBack(QWidget *page, QAction *action)
{
	if (!action || _traceDetailsPages.indexOf(page) < 0)
		return;
	_traceDetailsLocalBack.insert(page, action);
	connect(action, &QAction::changed, this, &KsMainWindow::_updateTraceDetailsBackShortcut, Qt::UniqueConnection);
	_updateTraceDetailsBackShortcut();
}

void KsMainWindow::setTraceDetailsColumnsAction(QWidget *page, const QString &key, QAction *action)
{
	if (!action || _traceDetailsPages.indexOf(page) < 0)
		return;
	_traceDetailsColumns.insert(page, TraceDetailsColumns{key, action});
	action->setChecked(_fullTraceDetailsColumns(key));
	connect(action, &QAction::triggered, this, [this, key](bool full) {
		if (_traceDetailsSessionLayout)
			_traceDetailsSessionColumns.insert(key, full);
		else
			_workspacePreferences.setValue(QStringLiteral("workspace/detailsFullColumns/") + key, full);
	});
}

void KsMainWindow::setTraceDetailsFillSpace(QWidget *page)
{
	setTraceDetailsFillSpace(page, 100);
}

void KsMainWindow::setTraceDetailsFillSpace(QWidget *page, int maximumPercent)
{
	const int limit = qBound(0, maximumPercent, 100);
	if (_traceDetailsPages.indexOf(page) < 0 || page->property(traceDetailsFillSpaceProperty).toInt() == limit)
		return;
	page->setProperty(traceDetailsFillSpaceProperty, limit);
	if (_traceDetailsPages.currentWidget() == page && !_traceDetailsPages.isHidden() && _traceDetailsSplit == defaultTraceDetailsSplit)
		_scheduleTraceDetailsSplit();
}

void KsMainWindow::showTraceDetailsTab(QWidget *page)
{
	const int index = _traceDetailsPages.indexOf(page);
	if (index < 0)
		return;
	_traceDetailsTabs.setCurrentIndex(index);
	_setTraceDetailsExpanded(true);
}

void KsMainWindow::showTraceDetailsFromTimeline(QWidget *page, bool focusPage)
{
	auto *origin = _traceDetailsPages.currentWidget();
	if (!origin || _traceDetailsPages.indexOf(page) < 0)
		return;
	const bool collapsed = _traceDetailsPages.isHidden();
	showTraceDetailsTab(page);
	if (collapsed || origin != page) {
		if (collapsed)
			_traceDetailsReturns.clear();
		_traceDetailsReturns.append({origin, page, _graph.glPtr(), nullptr, {}, {}, collapsed});
		_updateTraceDetailsReturn();
	}
	if (focusPage)
		_focusTraceDetailsPage();
}

void KsMainWindow::_switchTraceWorkspaceFocus()
{
	if (_loadingTrace || !_splitter.isVisible() || QApplication::activePopupWidget())
		return;

	if (_traceDetails.isAncestorOf(focusWidget())) {
		_graph.glPtr()->setFocus(Qt::OtherFocusReason);
		return;
	}

	_setTraceDetailsExpanded(true);
	_focusTraceDetailsPage();
}

void KsMainWindow::_stepTraceDetailsPage(int step)
{
	const int count = _traceDetailsTabs.count();
	if (count < 2 || _loadingTrace || !_splitter.isVisible() || QApplication::activePopupWidget())
		return;

	_traceDetailsTabs.setCurrentIndex((_traceDetailsTabs.currentIndex() + step + count) % count);
}

void KsMainWindow::_updateTraceDetailsPageActions()
{
	const bool enabled = _traceWorkspaceFocus.isEnabled() && _traceDetailsTabs.count() > 1;
	_traceDetailsPreviousPage.setEnabled(enabled);
	_traceDetailsNextPage.setEnabled(enabled);
}

void KsMainWindow::DetailsPagePicker::keyPressEvent(QKeyEvent *event)
{
	const bool popupOpen = view()->isVisible();
	if (!popupOpen && event->modifiers() == Qt::NoModifier &&
	    (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && currentIndex() >= 0) {
		event->accept();
		emit activated(currentIndex());
		return;
	}
	const QScopedValueRollback<bool> browsing(_browsing, !popupOpen);
	QComboBox::keyPressEvent(event);
}

void KsMainWindow::DetailsPagePicker::wheelEvent(QWheelEvent *event)
{
	event->ignore();
}

KsMainWindow::TraceDetailsStack::TraceDetailsStack()
{
	connect(this, &QStackedWidget::currentChanged, this, &QWidget::updateGeometry);
}

QSize KsMainWindow::TraceDetailsStack::minimumSizeHint() const
{
	auto hint = QStackedWidget::minimumSizeHint();
	if (auto *page = currentWidget()) {
		const auto margins = contentsMargins();
		hint.setHeight(QWidgetItem(page).minimumSize().height() + margins.top() + margins.bottom());
	}
	return hint;
}

void KsMainWindow::_focusChosenTraceDetailsPage(int index)
{
	const QPointer<QWidget> page(_traceDetailsPages.widget(index)), origin(focusWidget());
	if (!page)
		return;
	QTimer::singleShot(0, this, [this, page, origin] {
		const auto *focus = focusWidget();
		if (page && page == _traceDetailsPages.currentWidget() && page->isVisible() &&
		    !QApplication::activePopupWidget() &&
		    (focus == origin.data() || focus == &_traceDetailsTabs || focus == &_traceDetailsPicker))
			_focusTraceDetailsPage();
	});
}

void KsMainWindow::_focusTraceDetailsPage()
{
	auto *page = _traceDetailsPages.currentWidget();
	_focusTraceDetailsPage(page ? page->focusWidget() : nullptr);
}

void KsMainWindow::_focusTraceDetailsPage(QWidget *target)
{
	auto *page = _traceDetailsPages.currentWidget();
	const auto canFocus = [](const QWidget *widget) {
		return widget && widget->isVisible() && widget->isEnabled() && widget->focusPolicy() != Qt::NoFocus;
	};
	if (!canFocus(target) && page)
		target = page->focusProxy();
	if (!canFocus(target) && page == &_view)
		target = _view.eventTable();
	if (!canFocus(target) && page) {
		for (auto *candidate = page; ; candidate = candidate->nextInFocusChain()) {
			if ((candidate == page || page->isAncestorOf(candidate)) && canFocus(candidate) &&
			    (candidate->focusPolicy() & Qt::TabFocus)) {
				target = candidate;
				break;
			}
			if (candidate->nextInFocusChain() == page)
				break;
		}
	}
	if (!canFocus(target))
		target = _traceDetailsPicker.isVisible() ? static_cast<QWidget *>(&_traceDetailsPicker) : &_traceDetailsTabs;
	target->setFocus(Qt::OtherFocusReason);
}

void KsMainWindow::visitOriginalTraceRow(size_t row, QWidget *origin)
{
	visitOriginalTraceRow(row, origin, true);
}

void KsMainWindow::visitOriginalTraceRow(size_t row, QWidget *origin, bool moveViewport)
{
	_visitOriginalTraceRow(row, origin, moveViewport, false);
}

void KsMainWindow::visitAnalysisTraceRow(size_t row, QWidget *analysis)
{
	visitTraceRowPreservingEventOrigin(row, analysis);
}

void KsMainWindow::visitTraceRowPreservingEventOrigin(size_t row, QWidget *origin, QWidget *returnFocus)
{
	_visitOriginalTraceRow(row, origin, false, true, returnFocus);
}

void KsMainWindow::visitTraceSliceEvents(int64_t first, int64_t last)
{
	visitTraceSliceEvents(first, last, -1);
}

void KsMainWindow::visitTraceSliceEvents(int64_t first, int64_t last, int clockStream)
{
	_visitTraceSliceEvents(first, last, {}, clockStream);
}

void KsMainWindow::visitTraceRangeEvents(int64_t first, int64_t last, QWidget *origin)
{
	visitTraceRangeEvents(first, last, origin, -1);
}

void KsMainWindow::visitTraceRangeEvents(int64_t first, int64_t last, QWidget *origin, int clockStream)
{
	if (_data.size() <= 0 || first > last || _graph.isBusy())
		return;
	_view.filterToTimelineWindow(first, last, clockStream);
	if (!_view.isVisible()) {
		if (origin && origin->isVisible())
			showLinkedTraceDetailsTab(origin, &_view, QApplication::focusWidget());
		else
			showTraceDetailsFromTimeline(&_view);
	}
	_view.eventTable()->setFocus(Qt::OtherFocusReason);
}

void KsMainWindow::_focusEventsFromTimeline()
{
	if (!_view.isVisible())
		showTraceDetailsFromTimeline(&_view);
	_view.eventTable()->setFocus(Qt::OtherFocusReason);
}

void KsMainWindow::visitTraceTaskSliceEvents(int64_t first, int64_t last, int stream, int pid)
{
	if (stream >= 0 && pid > 0)
		_visitTraceSliceEvents(first, last, qMakePair(stream, pid));
}

void KsMainWindow::_visitTraceSliceEvents(int64_t first, int64_t last, std::optional<KsFilterProxyModel::TaskKey> task, int clockStream)
{
	if (_data.size() <= 0 || first > last || _graph.isBusy())
		return;
	auto *origin = _traceDetailsPages.currentWidget();
	if (_traceDetailsPages.isHidden())
		showTraceDetailsFromTimeline(&_view);
	else if (origin != &_view)
		showLinkedTraceDetailsTab(origin, &_view, QApplication::focusWidget());
	else
		showTraceDetailsTab(&_view);
	_view.filterToSlice(first, last, task, clockStream);
	_view.eventTable()->setFocus(Qt::OtherFocusReason);
}

void KsMainWindow::_visitOriginalTraceRow(size_t row, QWidget *origin, bool moveViewport, bool preserveEventOrigin,
					 QWidget *returnFocus)
{
	if (_data.size() <= 0 || row >= static_cast<size_t>(_data.size()))
		return;
	_showLinkedTraceDetailsTab(origin, &_view, returnFocus ? returnFocus : QApplication::focusWidget(), preserveEventOrigin);
	if (moveViewport)
		revealTraceRow(row);
	else
		selectTraceRow(row);
	_view.eventTable()->setFocus(Qt::OtherFocusReason);
}

void KsMainWindow::offerReturnToEvent(size_t row, QWidget *destination)
{
	if (destination && destination != &_view && destination == _traceDetailsPages.currentWidget() &&
	    _data.size() > 0 && row < static_cast<size_t>(_data.size()))
		_offerTraceDetailsReturn(&_view, destination, _view.eventTable(), row);
}

KsMainWindow::EventScroll KsMainWindow::eventScroll() const
{
	const auto position = _view.readingPosition();
	return {_data.rowOf(position.top), position.horizontal, position.clippedPixels, position.wideHorizontal};
}

void KsMainWindow::offerReturnToEvent(size_t row, QWidget *destination, EventScroll scroll)
{
	if (destination && destination != &_view && destination == _traceDetailsPages.currentWidget() &&
	    _data.size() > 0 && row < static_cast<size_t>(_data.size()))
		_offerTraceDetailsReturn(&_view, destination, _view.eventTable(), row, false, scroll);
}

void KsMainWindow::offerReturnToEventFields(size_t row, QWidget *destination, EventScroll scroll,
					   const KsTraceViewer::EventFieldsReading &fields)
{
	if (destination && destination != &_view && destination == _traceDetailsPages.currentWidget() &&
	    _data.size() > 0 && row < static_cast<size_t>(_data.size()))
		_offerTraceDetailsReturn(&_view, destination, _view.eventTable(), row, false, scroll, fields);
}

void KsMainWindow::offerReturnToTraceDetails(QWidget *origin, QWidget *destination, QWidget *focus, ssize_t row)
{
	if (!origin || !destination || origin == destination ||
	    destination != _traceDetailsPages.currentWidget() || _traceDetailsPages.indexOf(origin) < 0)
		return;

	_offerTraceDetailsReturn(origin, destination, focus, row);
}

void KsMainWindow::showLinkedTraceDetailsTab(QWidget *origin, QWidget *destination, QWidget *focus)
{
	showLinkedTraceDetailsTab(origin, destination, focus, -1);
}

void KsMainWindow::showLinkedTraceDetailsTab(QWidget *origin, QWidget *destination, QWidget *focus, ssize_t row)
{
	_showLinkedTraceDetailsTab(origin, destination, focus, false, row);
}

void KsMainWindow::_showLinkedTraceDetailsTab(QWidget *origin, QWidget *destination, QWidget *focus,
					      bool preserveEventOrigin, ssize_t row)
{
	if (_traceDetailsPages.indexOf(destination) < 0)
		return;
	if (origin && origin != destination && origin == _traceDetailsPages.currentWidget()) {
		if (origin == &_view && row < 0)
			_offerTraceDetailsReturn(origin, destination, focus, _view.originalSelectedRow(),
						 preserveEventOrigin, eventScroll());
		else
			_offerTraceDetailsReturn(origin, destination, focus, row, preserveEventOrigin);
	} else {
		clearTraceDetailsReturn();
	}
	showTraceDetailsTab(destination);
}

void KsMainWindow::_offerTraceDetailsReturn(QWidget *page, QWidget *destination, QWidget *focus, ssize_t row,
					   bool preserveEventOrigin, std::optional<EventScroll> scroll,
					   std::optional<KsTraceViewer::EventFieldsReading> fields)
{
	if (!focus || (focus != page && !page->isAncestorOf(focus)))
		focus = page->focusWidget();
	if (!_traceDetailsReturns.isEmpty() && _traceDetailsReturns.constLast().destination != page)
		_traceDetailsReturns.clear();
	const bool exactEventReturn = preserveEventOrigin && destination == &_view &&
		std::any_of(_traceDetailsReturns.cbegin(), _traceDetailsReturns.cend(), [this](const auto &link) {
			return link.page == &_view && (link.entry || link.scroll.has_value());
		});
	if (!exactEventReturn)
		_trimTraceDetailsReturns(destination);
	std::optional<EventReturnScroll> anchoredScroll;
	if (scroll)
		anchoredScroll = EventReturnScroll{_entryAtTraceRow(scroll->top), scroll->horizontal, scroll->clippedPixels, scroll->wideHorizontal};
	_traceDetailsReturns.append({page, destination, focus, _entryAtTraceRow(row), anchoredScroll, fields});
	_updateTraceDetailsReturn();
}

bool KsMainWindow::_trimTraceDetailsReturns(QWidget *page)
{
	for (int index = 0; index < _traceDetailsReturns.size(); ++index) {
		if (_traceDetailsReturns.at(index).page == page && !_traceDetailsReturns.at(index).timelineWasCollapsed) {
			_traceDetailsReturns.remove(0, index + 1);
			return true;
		}
	}
	return false;
}

void KsMainWindow::_updateTraceDetailsReturn()
{
	_updateTraceDetailsBackShortcut();
	const auto page = _traceDetailsReturns.isEmpty() ? QPointer<QWidget>() : _traceDetailsReturns.constLast().page;
	if (!page) {
		_traceDetailsReturn.hide();
		_adaptTraceDetailsHeader(width());
		return;
	}
	const auto &back = _traceDetailsReturns.constLast();
	const auto label = back.timelineWasCollapsed ? tr("Back to Timeline") : back.fields ? tr("Back to event fields") :
		tr("Back to %1").arg(_traceDetailsTabs.tabText(_traceDetailsPages.indexOf(page)));
	_traceDetailsReturn.setText(label);
	_traceDetailsReturn.setAccessibleName(label);
	_traceDetailsReturn.setToolTip(tr("%1 (%2)").arg(label, _traceDetailsBack.shortcut().toString(QKeySequence::NativeText)));
	_traceDetailsReturn.show();
	_adaptTraceDetailsHeader(width());
}

void KsMainWindow::_updateTraceDetailsBackShortcut()
{
	const auto action = _traceDetailsLocalBack.value(_traceDetailsPages.currentWidget());
	_traceDetailsBack.setEnabled((!_traceDetailsReturns.isEmpty() && _traceDetailsReturns.constLast().page) ||
				     (!_traceDetailsPages.isHidden() && action && action->isEnabled()));
}

void KsMainWindow::clearTraceDetailsReturn(QWidget *origin)
{
	if (origin) {
		if (!_trimTraceDetailsReturns(origin))
			return;
	} else {
		_traceDetailsReturns.clear();
	}
	_updateTraceDetailsReturn();
}

int KsMainWindow::_regularTraceDetailsHeight(int available) const
{
	const double timeline = _traceDetailsSplit[0], details = _traceDetailsSplit[1];
	return qRound(available * details / (timeline + details));
}

void KsMainWindow::_loadTraceDetailsPreferences(bool defaultRight)
{
	_workspacePreferences.sync();
	const auto bottom = _workspacePreferences.value(QStringLiteral("workspace/detailsBottomSplit")).toList();
	_traceDetailsSplit = defaultTraceDetailsSplit;
	if (bottom.size() == 2 && bottom[0].toInt() > 0 && bottom[1].toInt() > 0)
		_traceDetailsSplit = {bottom[0].toInt(), bottom[1].toInt()};
	_traceDetailsSidePercent = qBound(1.0, _workspacePreferences.value(QStringLiteral("workspace/detailsRightPercent"),
								  defaultTraceDetailsSidePercent).toDouble(), 99.0);
	_traceDetailsSideAction.setChecked(_workspacePreferences.value(QStringLiteral("workspace/detailsRight"), defaultRight).toBool());
}

void KsMainWindow::_saveTraceDetailsPreferences()
{
	_traceDetailsPreferenceWrite.stop();
	if (_traceDetailsSessionLayout)
		return;
	_workspacePreferences.setValue(QStringLiteral("workspace/detailsRight"), _traceDetailsSideAction.isChecked());
	_workspacePreferences.setValue(QStringLiteral("workspace/detailsRightPercent"), _traceDetailsSidePercent);
	_workspacePreferences.setValue(QStringLiteral("workspace/detailsBottomSplit"),
				       QVariantList{_traceDetailsSplit[0], _traceDetailsSplit[1]});
}

void KsMainWindow::_flushTraceDetailsPreferences()
{
	if (_traceDetailsPreferenceWrite.isActive())
		_saveTraceDetailsPreferences();
}

bool KsMainWindow::_fullTraceDetailsColumns(const QString &key) const
{
	const auto saved = _traceDetailsSessionColumns.value(key);
	return saved.isBool() ? saved.toBool() :
		_workspacePreferences.value(QStringLiteral("workspace/detailsFullColumns/") + key, false).toBool();
}

void KsMainWindow::_restoreTraceDetailsColumns(const QJsonObject &columns)
{
	_traceDetailsSessionColumns = columns;
	for (const auto &settings : std::as_const(_traceDetailsColumns))
		if (settings.action)
			settings.action->setChecked(_fullTraceDetailsColumns(settings.key));
}

void KsMainWindow::_restoreTraceDetailsPage(const QJsonObject &layout)
{
	const auto key = layout.value(QStringLiteral("activePage")).toString();
	int index = _traceDetailsPages.indexOf(&_view);
	if (!key.isEmpty()) {
		for (int page = 0; page < _traceDetailsPages.count(); ++page) {
			if (_traceDetailsPages.widget(page)->property(traceDetailsSessionKeyProperty).toString() == key) {
				index = page;
				break;
			}
		}
	}
	clearTraceDetailsReturn();
	const bool expanded = layout.value(QStringLiteral("expanded")).toBool(true);
	if (!expanded)
		_setTraceDetailsExpanded(false);
	const QSignalBlocker tabSignals(&_traceDetailsTabs);
	_traceDetailsTabs.setCurrentIndex(index);
	_traceDetailsPicker.setCurrentIndex(index);
	_traceDetailsPages.setCurrentIndex(index);
	_updateTraceDetailsBackShortcut();
	if (expanded && _traceDetailsPages.isHidden())
		_setTraceDetailsExpanded(true);
	else
		_applyTraceDetailsSplit();
}

bool KsMainWindow::_traceDetailsFillsSpace() const
{
	return _splitter.orientation() == Qt::Vertical && _traceDetailsFillLimit() > 0;
}

int KsMainWindow::_traceDetailsFillLimit() const
{
	const auto *page = _traceDetailsPages.currentWidget();
	return page && !_traceDetailsPages.isHidden() && _traceDetailsSplit == defaultTraceDetailsSplit ?
	       page->property(traceDetailsFillSpaceProperty).toInt() : 0;
}

int KsMainWindow::_preferredTraceDetailsHeight(int available) const
{
	const bool showingEvents = _traceDetailsPages.currentWidget() == &_view;
	const int header = _traceDetailsHeader->sizeHint().height();
	const int minimum = showingEvents ? header + _view.detailsMinimumHeight() : 0;
	const int regular = qMax(_regularTraceDetailsHeight(available), minimum);
	const int fullTimeline = _graph.fullTimelineHeight();
	const int limit = _traceDetailsFillLimit();
	if (limit <= 0)
		return regular;
	int preferred = regular;
	if (fullTimeline > 0)
		preferred = qMin(available - fullTimeline, available * limit / 100);
	else if (showingEvents && _graph.showsCollapsedCpuHint())
		preferred = _grownTraceDetailsExtent(available);
	if (preferred > regular && showingEvents) {
		preferred = qMin(preferred, header + _view.unfilteredTableHeight(preferred - header));
	}
	return qMax(regular, preferred);
}

void KsMainWindow::_scheduleTraceDetailsSplit()
{
	if (_traceDetailsFitPending)
		return;
	_traceDetailsFitPending = true;
	QTimer::singleShot(0, this, [this] {
		_traceDetailsFitPending = false;
		_applyTraceDetailsSplit();
	});
}

void KsMainWindow::_applyTraceDetailsSplit()
{
	if (!_traceDetailsInitialized || _workspace.currentWidget() != &_splitter)
		return;
	_updateTraceDetailsPlacement();
	_adaptTraceDetailsHeader(width());
	if (_traceDetailsPages.isHidden()) {
		_traceDetails.setMaximumHeight(_traceDetails.sizeHint().height());
		return;
	}

	const int available = _traceDetailsAvailable();
	const int preferred = _preferredTraceDetailsExtent(available);
	const int grown = _grownTraceDetailsExtent(available);
	const int extent = _traceDetailsGrown ? qMax(preferred, grown) : preferred;
	if (_traceDetailsExtent() != extent)
		_splitter.setSizes({available - extent, extent});
	_traceDetailsGrowAction.setEnabled(_traceDetailsGrown || _traceDetailsExtent() < grown);
}

void KsMainWindow::_updateTraceDetailsPlacement()
{
	const int graphMinimum = qMax(_graph.minimumWidth(), _graph.minimumSizeHint().width());
	const int detailsMinimum = qMax(_traceDetails.minimumWidth(), _traceDetails.minimumSizeHint().width());
	const bool shortWindow = height() <= qMax(580, fontMetrics().height() * 30);
	const int minimum = qMax(shortWindow ? 960 : 1200,
				 graphMinimum + detailsMinimum + _splitter.handleWidth() + 120);
	const bool canPlaceBeside = width() >= minimum;
	const bool expanded = !_traceDetailsPages.isHidden();
	const bool requested = _traceDetailsSideAction.isChecked();
	const bool side = requested && canPlaceBeside && expanded;
	const auto orientation = side ? Qt::Horizontal : Qt::Vertical;
	if (_splitter.orientation() != orientation) {
		_splitter.setOrientation(orientation);
		_updateTraceDetailsGrowControl(false);
	}
	const auto hint = side ? tr("Left/Right to resize · Shift for fine adjustment · Home to reset") :
		tr("Up/Down to resize · Shift for fine adjustment · Home to reset");
	auto *divider = _splitter.handle(1);
	if (divider->accessibleDescription() != hint) {
		divider->setAccessibleDescription(hint);
		divider->setToolTip(tr("Drag to resize · Double-click to reset\n%1").arg(hint));
	}
	_traceDetailsSideAction.setEnabled(canPlaceBeside || requested);
	_traceDetailsSideButton.setVisible(canPlaceBeside && expanded);
	const auto label = requested ? tr("Move details below the timeline") : tr("Move details to the right");
	if (_traceDetailsSideButton.accessibleName() != label) {
		_traceDetailsSideAction.setIcon(style()->standardIcon(requested ? QStyle::SP_ArrowDown : QStyle::SP_ArrowRight));
		_traceDetailsSideAction.setToolTip(label);
		_traceDetailsSideButton.setAccessibleName(label);
	}
}

int KsMainWindow::_traceDetailsExtent() const
{
	return _splitter.orientation() == Qt::Horizontal ? _traceDetails.width() : _traceDetails.height();
}

int KsMainWindow::_traceDetailsAvailable() const
{
	const int total = _splitter.orientation() == Qt::Horizontal ? _splitter.width() : _splitter.height();
	return qMax(0, total - _splitter.handleWidth());
}

int KsMainWindow::_preferredTraceDetailsExtent(int available) const
{
	return _splitter.orientation() == Qt::Horizontal ? qRound(available * (_traceDetailsSidePercent / 100.0)) :
		_preferredTraceDetailsHeight(available);
}

int KsMainWindow::_grownTraceDetailsExtent(int available) const
{
	const int regular = available * 3 / 5;
	if (_splitter.orientation() == Qt::Horizontal)
		return regular;

	const int fullTimeline = _graph.fullTimelineHeight();
	const int target = fullTimeline > 0 ? qMax(regular, available - fullTimeline) : regular;
	return qMin(target, qMax(0, available - _graph.minimumHeight()));
}

void KsMainWindow::_updateTraceDetailsGrowControl(bool grown)
{
	_traceDetailsGrown = grown;
	const auto text = grown ? (_splitter.orientation() == Qt::Horizontal ? tr("Restore details width") :
		tr("Restore details height")) : tr("Expand details");
	_traceDetailsGrowAction.setText(text);
	_traceDetailsGrowAction.setToolTip(tr("%1 (%2)").arg(text,
		_traceDetailsGrowAction.shortcut().toString(QKeySequence::NativeText)));
	_traceDetailsGrowAction.setIcon(style()->standardIcon(grown ? QStyle::SP_TitleBarNormalButton
								    : QStyle::SP_TitleBarMaxButton));
	_traceDetailsGrowButton.setAccessibleName(text);
}

void KsMainWindow::_setTraceDetailsGrown(bool grown)
{
	if (!_traceDetailsPages.isVisible() || grown == _traceDetailsGrown)
		return;

	const int available = _traceDetailsAvailable();
	const int previous = _traceDetailsExtent();
	const int preferred = _preferredTraceDetailsExtent(available);
	const int grownExtent = _grownTraceDetailsExtent(available);
	const int extent = grown ? qMax(preferred, grownExtent) : preferred;
	if (grown && previous >= extent)
		return;

	_splitter.setSizes({available - extent, extent});
	_updateTraceDetailsGrowControl(grown && _traceDetailsExtent() > previous);
	_traceDetailsGrowAction.setEnabled(_traceDetailsGrown || _traceDetailsExtent() < grownExtent);
}

void KsMainWindow::_resetTraceDetailsSplit()
{
	if (_splitter.orientation() == Qt::Horizontal)
		_traceDetailsSidePercent = defaultTraceDetailsSidePercent;
	else
		_traceDetailsSplit = defaultTraceDetailsSplit;
	_saveTraceDetailsPreferences();
	_updateTraceDetailsGrowControl(false);
	_applyTraceDetailsSplit();
}

void KsMainWindow::_setTraceDetailsExpanded(bool expanded)
{
	if (expanded == !_traceDetailsPages.isHidden())
		return;

	auto *divider = _splitter.handle(1);
	const bool returnFocus = !expanded && (_traceDetails.isAncestorOf(focusWidget()) || divider->hasFocus());
	divider->setFocusPolicy(expanded ? Qt::TabFocus : Qt::NoFocus);
	_traceDetailsPages.setVisible(expanded);
	_updateTraceDetailsBackShortcut();
	_traceDetailsGrowAction.setEnabled(expanded);
	_traceDetailsGrowButton.setVisible(expanded);
	_traceDetailsToggle.setText(expanded ? tr("Hide details") : tr("Show details"));
	if (expanded) {
		_traceDetails.setMaximumHeight(QWIDGETSIZE_MAX);
		_applyTraceDetailsSplit();
	} else {
		_updateTraceDetailsPlacement();
		_adaptTraceDetailsHeader(width());
		const int available = _traceDetailsAvailable();
		_updateTraceDetailsGrowControl(false);
		const int header = _traceDetails.sizeHint().height();
		_traceDetails.setMaximumHeight(header);
		_splitter.setSizes({available - header, header});
		if (returnFocus)
			_graph.glPtr()->setFocus(Qt::OtherFocusReason);
	}
}

void KsMainWindow::showEvent(QShowEvent *event)
{
	QMainWindow::showEvent(event);
	_initWorkspaceSplit();
}

void KsMainWindow::closeEvent(QCloseEvent *event)
{
	if (_loadingTrace)
		event->ignore();
	else
		QMainWindow::closeEvent(event);
}

void KsMainWindow::_initWorkspaceSplit()
{
	if (!_traceDetailsInitialized && isVisible() && _workspace.currentWidget() == &_splitter) {
		_traceDetailsInitialized = true;
		_applyTraceDetailsSplit();
	}
}

/** Destroy KernelShark Main window. */
KsMainWindow::~KsMainWindow()
{
	_flushTraceDetailsPreferences();
	kshark_context *kshark_ctx(nullptr);
	const auto file = _data.size() > 0 ? lastSessionFile() : QString();

	if (!file.isEmpty()) {
		QByteArray fileBA = file.toLocal8Bit();

		_updateSession();
		kshark_save_config_file(fileBA.data(),
					_session.getConfDocPtr());
	}
	emit traceWindowClosing();

	_settings.setValue("dataPath", _lastDataFilePath);
	_settings.setValue("confPath", _lastConfFilePath);
	_settings.setValue("pluginPath", _lastPluginFilePath);

	_data.clear();
	_plugins.deletePluginDialogs();

	/*
	 * Do not show error messages if the "capture" process is still
	 * running (Capture dialog is not closed).
	 */
	if (_capture.state() != QProcess::NotRunning) {
		disconnect(_captureErrorConnection);
		_capture.close();
		_capture.waitForFinished();
	}

	/**
	 * The list of shapes generated by the plugins may contain objects
	 * defined inside the plugins. Make sure to delete these objects now,
	 * because after closing the plugins, the destructors of the
	 * plugins-defined objects will no longer be available.
	 */
	_graph.glPtr()->freePluginShapes();

	if (kshark_instance(&kshark_ctx))
		kshark_free(kshark_ctx);
}

/** Set the list ot CPU cores to be plotted. */
void KsMainWindow::setCPUPlots(int sd, QVector<int> cpus)
{
	kshark_context *kshark_ctx(nullptr);
	kshark_data_stream *stream;

	if (!kshark_instance(&kshark_ctx))
		return;

	stream = kshark_get_data_stream(kshark_ctx, sd);
	if (!stream)
		return;

	int nCPUs = stream->n_cpus;
	auto lamCPUCheck = [=] (int cpu) {
		if (cpu >= nCPUs) {
			qWarning() << "Warning: No CPU" << cpu << "found in the data.";
			return true;
		}

		return false;
	};

	cpus.erase(std::remove_if(cpus.begin(), cpus.end(), lamCPUCheck),
		   cpus.end());

	_graph.cpuReDraw(sd, cpus);
}

/** Set the list ot tasks (pids) to be plotted. */
void KsMainWindow::setTaskPlots(int sd, QVector<int> pids)
{
	QVector<int> allPids = KsUtils::getPidList(sd);
	auto lamPidCheck = [=] (int pid) {
		int i = allPids.indexOf(pid);
		if (i < 0) {
			qWarning() << "Warning: No Pid" << pid << "found in the data.";
			return true;
		}

		return false;
	};

	pids.erase(std::remove_if(pids.begin(), pids.end(), lamPidCheck),
		   pids.end());

	_graph.taskReDraw(sd, pids);
}

/**
 * Reimplemented event handler used to update the geometry of the window on
 * resize events.
 */
void KsMainWindow::resizeEvent(QResizeEvent* event)
{
	QMainWindow::resizeEvent(event);
	_applyTraceDetailsSplit();

	if (_updateSessionSize)
		_session.saveMainWindowSize(*this);
}

void KsMainWindow::_adaptTraceDetailsHeader(int availableWidth)
{
	if (!_traceDetailsHeader)
		return;
	if (_splitter.orientation() == Qt::Horizontal)
		availableWidth = _traceDetails.width();
	const auto margins = _traceDetailsHeader->contentsMargins();
	int pageWidth = availableWidth - margins.left() - margins.right();
	const int spacing = _traceDetailsHeader->spacing();
	for (auto *button : {&_traceDetailsGrowButton, &_traceDetailsSideButton, &_traceDetailsToggle})
		if (!button->isHidden())
			pageWidth -= button->sizeHint().width() + spacing;
	const int tabsWidth = _traceDetailsTabs.sizeHint().width();
	if (!_traceDetailsReturn.isHidden()) {
		pageWidth -= spacing;
		if (_traceDetailsReturn.toolButtonStyle() == Qt::ToolButtonTextBesideIcon ||
		    tabsWidth + _traceDetailsReturn.sizeHint().width() <= pageWidth)
			_traceDetailsReturn.setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		if (tabsWidth + _traceDetailsReturn.sizeHint().width() > pageWidth)
			_traceDetailsReturn.setToolButtonStyle(Qt::ToolButtonIconOnly);
		pageWidth -= _traceDetailsReturn.sizeHint().width();
	}
	const bool compact = tabsWidth > pageWidth;
	if (compact == !_traceDetailsPicker.isHidden())
		return;
	auto *outgoing = compact ? static_cast<QWidget *>(&_traceDetailsTabs) : &_traceDetailsPicker;
	auto *incoming = compact ? static_cast<QWidget *>(&_traceDetailsPicker) : &_traceDetailsTabs;
	const bool moveFocus = outgoing->hasFocus();
	incoming->show();
	if (moveFocus)
		incoming->setFocus(Qt::OtherFocusReason);
	outgoing->hide();
	if (_traceDetailsPages.isHidden())
		_traceDetails.setMaximumHeight(_traceDetails.sizeHint().height());
}

void KsMainWindow::_createActions()
{
	/* File menu */
	_openAction.setIcon(QIcon::fromTheme("document-open"));
	_openAction.setShortcut(tr("Ctrl+O"));
	_openAction.setStatusTip("Open an existing data file");

	connect(&_openAction,	&QAction::triggered,
		this,		&KsMainWindow::_open);

	_appendAction.setIcon(QIcon::fromTheme("document-open"));
	_appendAction.setShortcut(tr("Ctrl+Shift+O"));
	_appendAction.setStatusTip("Append an existing data file");

	connect(&_appendAction,	&QAction::triggered,
		this,		&KsMainWindow::_append);

	_restoreSessionAction.setIcon(QIcon::fromTheme("document-open-recent"));
	connect(&_restoreSessionAction,	&QAction::triggered,
		this,			&KsMainWindow::restoreLastSession);

	_importSessionAction.setIcon(QIcon::fromTheme("document-send"));
	_importSessionAction.setStatusTip("Load a session");

	connect(&_importSessionAction,	&QAction::triggered,
		this,			&KsMainWindow::_importSession);

	_exportSessionAction.setIcon(QIcon::fromTheme("document-revert"));
	_exportSessionAction.setStatusTip("Export this session");

	connect(&_exportSessionAction,	&QAction::triggered,
		this,			&KsMainWindow::_exportSession);

	_quitAction.setIcon(QIcon::fromTheme("window-close"));
	_quitAction.setShortcut(tr("Ctrl+Q"));
	_quitAction.setStatusTip("Exit KernelShark");

	connect(&_quitAction,	&QAction::triggered,
		this,		&KsMainWindow::close);

	/* Filter menu */
	connect(&_showEventsAction,	&QAction::triggered,
		this,			&KsMainWindow::_showEvents);

	connect(&_showTasksAction,	&QAction::triggered,
		this,			&KsMainWindow::_showTasks);

	connect(&_showCPUsAction,	&QAction::triggered,
		this,			&KsMainWindow::_showCPUs);

	connect(&_advanceFilterAction,	&QAction::triggered,
		this,			&KsMainWindow::_advancedFiltering);

	connect(&_clearAllFilters,	&QAction::triggered,
		this,			&KsMainWindow::_clearFilters);

	/* Plot menu */
	connect(&_cpuSelectAction,	&QAction::triggered,
		this,			&KsMainWindow::_cpuSelect);

	connect(&_taskSelectAction,	&QAction::triggered,
		this,			&KsMainWindow::_taskSelect);

	/* Tools menu */
	_managePluginsAction.setShortcut(tr("Ctrl+P"));
	_managePluginsAction.setIcon(QIcon::fromTheme("preferences-system"));
	_managePluginsAction.setStatusTip("Manage plugins");

	connect(&_managePluginsAction,	&QAction::triggered,
		this,			&KsMainWindow::_pluginSelect);

	_addPluginsAction.setIcon(QIcon::fromTheme("applications-engineering"));
	_addPluginsAction.setStatusTip("Add plugins");

	connect(&_addPluginsAction,	&QAction::triggered,
		this,			&KsMainWindow::_pluginAdd);

	_captureAction.setIcon(QIcon::fromTheme("media-record"));
	_captureAction.setObjectName(QStringLiteral("trace-record-action"));
	_captureAction.setShortcut(tr("Ctrl+R"));
	_captureAction.setStatusTip("Capture trace data");

	connect(&_captureAction,	&QAction::triggered,
		this,			&KsMainWindow::_record);

	connect(&_addOffcetAction,	&QAction::triggered,
		this,			&KsMainWindow::_offset);

	_colorPhaseSlider.setMinimum(20);
	_colorPhaseSlider.setMaximum(180);
	_colorPhaseSlider.setValue(KsPlot::Color::rainbowFrequency() * 100);
	_colorPhaseSlider.setFixedWidth(FONT_WIDTH * 15);

	connect(&_colorPhaseSlider,	&QSlider::valueChanged,
		this,			&KsMainWindow::_setColorPhase);

	/*
	 * Updating the colors of the table can be slow. Do this only when
	 * the slider is released.
	 */
	connect(&_colorPhaseSlider,	&QSlider::sliderReleased,
		&_view,			&KsTraceViewer::loadColors);

	_colSlider.setLayout(new QHBoxLayout);
	_colSlider.layout()->addWidget(new QLabel("Color scheme", this));
	_colSlider.layout()->addWidget(&_colorPhaseSlider);
	_colorAction.setDefaultWidget(&_colSlider);

	_fullScreenModeAction.setIcon(QIcon::fromTheme("view-fullscreen"));
	_fullScreenModeAction.setShortcut(tr("Ctrl+Shift+F"));
	_fullScreenModeAction.setStatusTip("Full Screen Mode");

	connect(&_fullScreenModeAction,	&QAction::triggered,
		this,			&KsMainWindow::_changeScreenMode);

	/* Help menu */
	_aboutAction.setIcon(QIcon::fromTheme("help-about"));

	connect(&_aboutAction,		&QAction::triggered,
		this,			&KsMainWindow::_aboutInfo);

	_contentsAction.setIcon(QIcon::fromTheme("help-contents"));
	connect(&_contentsAction,	&QAction::triggered,
		this,			&KsMainWindow::_contents);

	connect(&_bugReportAction,	&QAction::triggered,
		this,			&KsMainWindow::_bugReport);
}

void KsMainWindow::_createMenus()
{
	QMenu *file, *sessions, *filter, *plots, *tools, *help;
	kshark_context *kshark_ctx(nullptr);

	if (!kshark_instance(&kshark_ctx))
		return;

	/* File menu */
	file = menuBar()->addMenu("File");
	file->addAction(&_openAction);
	_recentMenu = file->addMenu(tr("Open Recent"));
	_recentMenu->setObjectName(QStringLiteral("trace-open-recent"));
	_recentMenu->setToolTipsVisible(true);
	file->addAction(&_appendAction);
	auto *recordingPaths = file->addMenu(tr("Copy Recording Path"));
	recordingPaths->setObjectName(QStringLiteral("trace-recording-paths"));
	recordingPaths->setToolTipsVisible(true);
	recordingPaths->setEnabled(false);
	connect(this, &KsMainWindow::traceRowsLoaded, recordingPaths, [this, recordingPaths] {
		QStringList paths;
		QSet<QString> seen;
		QHash<QString, int> names;
		kshark_context *context = nullptr;
		if (_data.size() > 0 && kshark_instance(&context)) {
			for (const auto id : KsUtils::getStreamIdList(context)) {
				const auto *stream = kshark_get_data_stream(context, id);
				if (!stream || !stream->file || !*stream->file)
					continue;
				const QFileInfo info(QString::fromLocal8Bit(stream->file));
				const auto path = QDir::cleanPath(info.absoluteFilePath());
				if (seen.contains(path))
					continue;
				seen.insert(path);
				paths.append(path);
				++names[info.fileName()];
			}
		}

		recordingPaths->clear();
		recordingPaths->setEnabled(!paths.isEmpty());
		for (const auto &path : paths) {
			const QFileInfo info(path);
			const auto name = info.fileName();
			auto label = names.value(name) > 1 ? tr("%1 — %2").arg(name, info.absolutePath()) : name;
			label.replace(QLatin1Char('&'), QStringLiteral("&&"));
			auto *action = recordingPaths->addAction(label, this, [this, path] {
				QApplication::clipboard()->setText(path);
				statusBar()->showMessage(tr("Recording path copied"), 2500);
			});
			action->setToolTip(path);
		}
		setWindowFilePath(paths.value(0));
		auto title = QStringLiteral("FuncGraph");
		if (!paths.isEmpty()) {
			const auto name = QFileInfo(paths.first()).fileName();
			title = paths.size() == 1 ? tr("FuncGraph — %1").arg(name) :
				tr("FuncGraph — %1 (+%n more)", nullptr, paths.size() - 1).arg(name);
		}
		setWindowTitle(title);
	});

	sessions = file->addMenu("Sessions");
	sessions->setIcon(QIcon::fromTheme("document-properties"));
	sessions->addAction(&_restoreSessionAction);
	sessions->addAction(&_importSessionAction);
	sessions->addAction(&_exportSessionAction);
	file->addAction(&_quitAction);

	/*
	 * Enable the "Append Trace File" menu only in the case of multiple
	 * data streams.
	 */
	auto lamEnableAppendAction = [this] () {
		kshark_context *kshark_ctx(nullptr);

		if (!kshark_instance(&kshark_ctx))
			return;

		if (kshark_ctx->n_streams > 0)
			_appendAction.setEnabled(true);
		else
			_appendAction.setEnabled(false);
	};

	connect(file,	&QMenu::aboutToShow, lamEnableAppendAction);

	/* Filter menu */
	filter = menuBar()->addMenu("Filter");

	connect(filter, 		&QMenu::aboutToShow,
		this,			&KsMainWindow::_updateFilterMenu);

	/*
	 * Set the default filter mask. Filter will apply to both View and
	 * Graph.
	 */
	kshark_ctx->filter_mask =
		KS_TEXT_VIEW_FILTER_MASK | KS_GRAPH_VIEW_FILTER_MASK;

	kshark_ctx->filter_mask |= KS_EVENT_VIEW_FILTER_MASK;

	_graphFilterSyncCBox =
		KsUtils::addCheckBoxToMenu(filter, "Apply filters to Graph");
	_graphFilterSyncCBox->setChecked(true);

	connect(_graphFilterSyncCBox,	&QCheckBox::stateChanged,
		this,			&KsMainWindow::_graphFilterSync);

	_listFilterSyncCBox =
		KsUtils::addCheckBoxToMenu(filter, "Apply filters to List");
	_listFilterSyncCBox->setChecked(true);

	connect(_listFilterSyncCBox,	&QCheckBox::stateChanged,
		this,			&KsMainWindow::_listFilterSync);

	filter->addAction(&_showEventsAction);
	filter->addAction(&_showTasksAction);
	filter->addAction(&_showCPUsAction);
	filter->addAction(&_advanceFilterAction);
	filter->addAction(&_clearAllFilters);

	/*
	 * Enable the "TEP Advance Filtering" menu only in the case when TEP
	 * data is loaded.
	 */
	auto lamEnableAdvFilterAction = [this] () {
		kshark_context *kshark_ctx(nullptr);
		QVector<int> streamIds;

		if (!kshark_instance(&kshark_ctx))
			return;

		_advanceFilterAction.setEnabled(false);
		streamIds = KsUtils::getStreamIdList(kshark_ctx);
		for (auto const &sd: streamIds) {
			if (kshark_is_tep(kshark_ctx->stream[sd])) {
				_advanceFilterAction.setEnabled(true);
				break;
			}
		}
	};

	connect(filter,	&QMenu::aboutToShow, lamEnableAdvFilterAction);

	/* Plot menu */
	plots = menuBar()->addMenu("Plots");
	plots->addAction(_graph.findTrackAction());
	plots->addAction(_graph.cpuTracksAction());
	plots->addSeparator();
	plots->addAction(&_cpuSelectAction);
	plots->addAction(&_taskSelectAction);

	/* Tools menu */
	tools = menuBar()->addMenu("Tools");
	tools->setObjectName(QStringLiteral("trace-tools-menu"));
	auto *palette = tools->addAction(tr("Command Palette…"), this, &KsMainWindow::_showCommandPalette);
	palette->setObjectName(QStringLiteral("trace-command-palette-action"));
	palette->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
	palette->setAutoRepeat(false);
	tools->addAction(&_colorAction);
	tools->addAction(&_fullScreenModeAction);
	tools->addAction(&_traceWorkspaceFocus);
	tools->addAction(&_traceDetailsPreviousPage);
	tools->addAction(&_traceDetailsNextPage);
	tools->addAction(&_traceDetailsSideAction);
	auto *goToTime = tools->addAction(tr("Go to time…"), this, [this] {
		if (!_graph.isBusy())
			_graph.glPtr()->showGoToTime();
	});
	goToTime->setObjectName(QStringLiteral("trace-go-to-time-action"));
	connect(tools, &QMenu::aboutToShow, this, [this, tools, goToTime, current = QPointer<QAction>{}]() mutable {
		const auto columns = _traceDetailsPages.isVisible() && _data.size() > 0 ?
			_traceDetailsColumns.value(_traceDetailsPages.currentWidget()).action : QPointer<QAction>{};
		if (columns == current)
			return;
		if (current)
			tools->removeAction(current);
		current = columns;
		if (current)
			tools->insertAction(goToTime, current);
	});
	const auto updateGoToTime = [this, goToTime] {
		goToTime->setEnabled(_data.size() > 0 && !_graph.glPtr()->isEmpty());
	};
	connect(tools, &QMenu::aboutToShow, this, updateGoToTime);
	connect(this, &KsMainWindow::traceRowsLoaded, goToTime, updateGoToTime);
	updateGoToTime();
	tools->addSeparator();
	tools->addAction(&_captureAction);
	tools->addAction(&_managePluginsAction);
	tools->addAction(&_addPluginsAction);
	tools->addAction(&_addOffcetAction);

	/*
	 * Enable the "Add Time Offset" menu only in the case of multiple
	 * data streams.
	 */
	auto lamEnableOffcetAction = [this] () {
		kshark_context *kshark_ctx(nullptr);

		if (!kshark_instance(&kshark_ctx))
			return;

		if (kshark_ctx->n_streams > 1)
			_addOffcetAction.setEnabled(true);
		else
			_addOffcetAction.setEnabled(false);
	};

	connect(tools,	&QMenu::aboutToShow, lamEnableOffcetAction);

	/* Help menu */
	help = menuBar()->addMenu("Help");
	help->addAction(&_aboutAction);
	help->addAction(&_contentsAction);
	auto *shortcuts = help->addAction(tr("Timeline Shortcuts"), _graph.glPtr(), &KsGLWidget::showTimelineShortcuts);
	help->addAction(&_bugReportAction);
	registerPaletteCommand(&_openAction, tr("File"), QStringLiteral("load recording 打开 文件"), tr("Open trace file…"), false);
	registerPaletteCommand(_graph.findTrackAction(), tr("Timeline"), QStringLiteral("find cpu task pid track 轨道 任务"));
	registerPaletteCommand(goToTime, tr("Timeline"), QStringLiteral("timestamp jump range 时间 定位"));
	registerPaletteCommand(shortcuts, tr("Help"), QStringLiteral("keyboard help 快捷键 帮助"), {}, false);
	const auto command = [this](const QString &label, const QString &area, const QString &keys, auto run) {
		auto *action = new QAction(label, this);
		connect(action, &QAction::triggered, this, run);
		registerPaletteCommand(action, area, keys);
	};
	command(tr("Fit entire trace"), tr("Timeline"), QStringLiteral("reset zoom home 全图 缩放"),
		[this] { _graph.glPtr()->model()->quickZoomOut(); });
	command(tr("Find events…"), tr("Events"), QStringLiteral("search text table 查找 事件"), [this] {
		showTraceDetailsTab(&_view);
		_view.focusEventSearch();
	});
	command(tr("Filter events by type…"), tr("Events"), QStringLiteral("checkbox event types 筛选 类型 事件"), [this] {
		showTraceDetailsTab(&_view);
		_view.openEventTypeFilter();
	});
	command(tr("Filter events by CPU…"), tr("Events"), QStringLiteral("processor table 筛选 处理器 事件"), [this] {
		showTraceDetailsTab(&_view);
		_view.openEventCpuFilter();
	});
	command(tr("Follow visible time in Events"), tr("Events"), QStringLiteral("live scope viewport timeline 跟随 可见 时间 事件"), [this] {
		_view.followTimelineWindow();
		_focusEventsFromTimeline();
	});
	command(tr("Capture visible time for Events"), tr("Events"), QStringLiteral("fixed scope viewport timeline 固定 可见 时间 事件"), [this] {
		const auto *range = _graph.glPtr()->model()->histo();
		visitTraceRangeEvents(range->min, range->max);
	});
	command(tr("Show all time in Events"), tr("Events"), QStringLiteral("clear scope full range 全部 时间 事件"), [this] {
		_view.showAllEventTimes();
		_focusEventsFromTimeline();
	});
}

void KsMainWindow::registerPaletteCommand(QAction *action, const QString &area,
					  const QString &keywords, const QString &label,
					  bool needsTrace)
{
	_paletteCommands.erase(std::remove_if(_paletteCommands.begin(), _paletteCommands.end(),
		[action](const PaletteCommand &command) { return !command.action || command.action == action; }),
		_paletteCommands.end());
	if (action)
		_paletteCommands.append({action, area, keywords, label, needsTrace});
}

static int commandMatchRank(const QString &title, const QString &keywords, const QStringList &terms)
{
	int score = 0;
	for (const auto &term : terms) {
		const int offset = title.indexOf(term);
		if (offset >= 0) {
			score += offset == 0 || title[offset - 1].isSpace() ? 0 : 1;
		} else if (keywords.contains(term)) {
			score += 3;
		} else {
			if (term.size() < 3)
				return -1;
			int position = 0;
			for (const auto character : term) {
				position = title.indexOf(character, position);
				if (position < 0)
					return -1;
				++position;
			}
			score += 12;
		}
	}
	return score;
}

void KsMainWindow::_showCommandPalette()
{
	if (_loadingTrace || _graph.isBusy() || QApplication::activePopupWidget())
		return;
	const QPointer<QWidget> previousFocus = QApplication::focusWidget();
	const auto commands = _paletteCommands;
	const auto available = [this](const PaletteCommand &command) {
		return command.action && command.action->isEnabled() && command.action->isVisible() &&
		       !_loadingTrace && !_graph.isBusy() && (!command.needsTrace || _data.size() > 0);
	};
	const auto caption = [](const PaletteCommand &command) {
		if (!command.label.isEmpty())
			return command.label;
		auto text = command.action->text().section(QLatin1Char('\t'), 0, 0);
		return text.remove(QLatin1Char('&'));
	};

	QDialog dialog(this);
	dialog.setObjectName(QStringLiteral("trace-command-palette"));
	dialog.setWindowTitle(tr("Command Palette"));
	QVBoxLayout layout(&dialog);
	QLineEdit query(&dialog);
	query.setObjectName(QStringLiteral("trace-command-query"));
	query.setAccessibleName(tr("Search commands"));
	query.setPlaceholderText(tr("Search commands (e.g. time, CPU, analyze)…"));
	query.setClearButtonEnabled(true);
	layout.addWidget(&query);
	QTreeWidget results(&dialog);
	results.setObjectName(QStringLiteral("trace-command-results"));
	results.setAccessibleName(tr("Matching commands"));
	results.setHeaderLabels({tr("Command"), tr("Area"), tr("Shortcut")});
	results.setRootIsDecorated(false);
	results.setUniformRowHeights(true);
	results.setAllColumnsShowFocus(true);
	results.header()->setStretchLastSection(false);
	results.header()->setSectionResizeMode(0, QHeaderView::Stretch);
	results.header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
	results.header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
	layout.addWidget(&results, 1);
	QLabel hint(&dialog);
	hint.setObjectName(QStringLiteral("trace-command-hint"));
	hint.setWordWrap(true);
	layout.addWidget(&hint);
	dialog.resize(640, 360);

	const auto refresh = [&](bool preserve) {
		const int selected = preserve && results.currentItem() ?
			results.currentItem()->data(0, Qt::UserRole).toInt() : -1;
		results.clear();
		const auto terms = query.text().simplified().toCaseFolded().split(QLatin1Char(' '), KS_SPLIT_SkipEmptyParts);
		QVector<std::pair<int, int>> matches;
		for (int index = 0; index < commands.size(); ++index) {
			const auto &command = commands[index];
			if (!available(command))
				continue;
			const auto keys = (command.area + QLatin1Char(' ') + command.keywords).toCaseFolded();
			const int score = commandMatchRank(caption(command).toCaseFolded(), keys, terms);
			if (score >= 0)
				matches.append({score, index});
		}
		std::sort(matches.begin(), matches.end());
		for (const auto &match : matches) {
			const auto &command = commands[match.second];
			auto *item = new QTreeWidgetItem(&results,
				{caption(command), command.area, command.action->shortcut().toString(QKeySequence::NativeText)});
			item->setData(0, Qt::UserRole, match.second);
			if (match.second == selected || !results.currentItem())
				results.setCurrentItem(item);
		}
		hint.setText(matches.isEmpty() ? tr("No matching commands. Try another search.") :
			tr("↑ / ↓  Select     Enter  Run     Esc  Close"));
	};
	QTimer updateAvailability;
	updateAvailability.setSingleShot(true);
	connect(&updateAvailability, &QTimer::timeout, &dialog, [&] { refresh(true); });
	for (const auto &command : commands) {
		if (command.action) {
			connect(command.action, &QAction::changed, &dialog, [&] { updateAvailability.start(0); });
			connect(command.action, &QObject::destroyed, &dialog, [&] { updateAvailability.start(0); });
		}
	}
	connect(&query, &QLineEdit::textChanged, &dialog, [&] { refresh(false); });
	int chosen = -1;
	const auto run = [&](QTreeWidgetItem *item) {
		if (!item)
			return;
		const int index = item->data(0, Qt::UserRole).toInt();
		if (!available(commands[index]))
			return;
		chosen = index;
		dialog.accept();
	};
	connect(&results, &QTreeWidget::itemActivated, &dialog, run);
	connect(&query, &QLineEdit::returnPressed, &dialog, [&] { run(results.currentItem()); });
	for (const int step : {-1, 1}) {
		new QShortcut(QKeySequence(step < 0 ? Qt::Key_Up : Qt::Key_Down), &query, &dialog, [&, step] {
			if (results.topLevelItemCount()) {
				const int next = results.indexOfTopLevelItem(results.currentItem()) + step;
				results.setCurrentItem(results.topLevelItem(qBound(0, next, results.topLevelItemCount() - 1)));
				results.scrollToItem(results.currentItem());
			}
		}, Qt::WidgetShortcut);
	}
	refresh(false);
	query.setFocus(Qt::ShortcutFocusReason);
	dialog.exec();
	if (isVisible())
		activateWindow();
	if (previousFocus && previousFocus->isVisible() && previousFocus->isEnabled())
		previousFocus->setFocus(Qt::OtherFocusReason);
	if (chosen >= 0 && available(commands[chosen]))
		commands[chosen].action->trigger();
}

/**
 * @brief Add a plugin configuration/control menu.
 *
 * @param place: String describing the place to add the menu. For example
 *		 "Tools/Plot Latency".
 * @param func: Function that will launch of plugin control menus.
 */
void KsMainWindow::addPluginMenu(QString place, pluginActionFunc func)
{
	QStringList dialogPath = place.split("/");
	QAction *pluginAction;

	auto lamAddMenu = [this, func] () {
		func(this);
	};

	for (auto &m:  menuBar()->findChildren<QMenu*>()) {
		if(dialogPath[0] == m->menuAction()->text()) {
			pluginAction = new QAction(dialogPath[1], this);
			m->addAction(pluginAction);

			connect(pluginAction,	&QAction::triggered,
				lamAddMenu);
		}
	}
}

bool KsMainWindow::eventFilter(QObject *object, QEvent *event)
{
	if (object == &_traceDetailsTabs && event->type() == QEvent::MouseButtonRelease) {
		const auto *mouse = static_cast<QMouseEvent *>(event);
		if (mouse->button() == Qt::LeftButton)
			_focusChosenTraceDetailsPage(_traceDetailsTabs.tabAt(mouse->pos()));
	}
	if (object == &_traceDetailsTabs && event->type() == QEvent::KeyPress) {
		auto *key = static_cast<QKeyEvent *>(event);
		if (key->modifiers() == Qt::NoModifier && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
			_setTraceDetailsExpanded(true);
			_focusTraceDetailsPage();
			key->accept();
			return true;
		}
	}
	if (object == &_traceDetails && event->type() == QEvent::Resize &&
	    _splitter.orientation() == Qt::Horizontal)
		_adaptTraceDetailsHeader(width());
	if (object == _splitter.handle(1) && event->type() == QEvent::MouseButtonPress &&
	    static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
		constexpr int deferredResizeRows = 500000;
		auto *plot = _graph.glPtr();
		const bool viewportHeightSurface = plot->taskExtensionHeight() > 0 ||
			plot->height() > plot->QWidget::height();
		const bool deferred = plot->model()->histo()->tot_count >= deferredResizeRows &&
			(_splitter.orientation() == Qt::Horizontal || viewportHeightSurface);
		_splitter.setOpaqueResize(!deferred &&
			_splitter.style()->styleHint(QStyle::SH_Splitter_OpaqueResize, nullptr, &_splitter));
	}
	if (object == _splitter.handle(1) && event->type() == QEvent::MouseButtonDblClick &&
	    static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton && !_traceDetailsPages.isHidden()) {
		_resetTraceDetailsSplit();
		return true;
	}
	if (object == _splitter.handle(1) && event->type() == QEvent::KeyPress && !_traceDetailsPages.isHidden()) {
		auto *key = static_cast<QKeyEvent *>(event);
		const bool side = _splitter.orientation() == Qt::Horizontal;
		const bool fine = key->modifiers() == Qt::ShiftModifier;
		if (key->key() == Qt::Key_Home && key->modifiers() == Qt::NoModifier) {
			_resetTraceDetailsSplit();
			return true;
		}
		if (fine || key->modifiers() == Qt::NoModifier) {
			const int backward = side ? Qt::Key_Left : Qt::Key_Up;
			const int forward = side ? Qt::Key_Right : Qt::Key_Down;
			if (key->key() == backward || key->key() == forward) {
				_splitter.stepDivider((key->key() == backward ? -1 : 1) * (fine ? 4 : 24));
				return true;
			}
		}
	}
	if (object == _view.eventTable() && event->type() == QEvent::KeyPress &&
	    _graph.isVisible() && !_graph.isBusy()) {
		auto *key = static_cast<QKeyEvent *>(event);
		if (_graph.glPtr()->handleTimelineKey(key, KsGLWidget::KeyArea::Events)) {
			key->accept();
			return true;
		}
	}
	return QMainWindow::eventFilter(object, event);
}

/** Select the kshark_entry having given index with a given maker. */
void KsMainWindow::markEntry(ssize_t row, DualMarkerState st)
{
	if (row >= 0) {
		_mState.setState(st);
		_graph.markEntry(row);
		_view.showRow(row, true);
	}
}

void KsMainWindow::revealTraceRow(size_t row)
{
	if (_data.size() <= 0 || row >= static_cast<size_t>(_data.size()))
		return;

	const kshark_entry *entry = _data.rows()[row];
	auto *model = _graph.glPtr()->model();
	if (entry->ts < model->histo()->min || entry->ts > model->histo()->max) {
		model->jumpTo(entry->ts);
		_mState.updateMarkers(_data, _graph.glPtr());
	}
	selectTraceRow(row);
}

void KsMainWindow::selectTraceRow(size_t row)
{
	if (_data.size() <= 0 || row >= static_cast<size_t>(_data.size()))
		return;

	_view.revealRow(row);
	emit traceRowRevealed(row);
}

/** Select given kshark_entry with a given maker. */
void KsMainWindow::markEntry(const kshark_entry *entry, DualMarkerState st)
{
	if (!entry) {
		_mState.getMarker(st).reset();
		_mState.updateLabels(_data);
		return;
	}

	const auto row = _data.rowOf(entry);
	if (row < 0)
		return;

	markEntry(row, st);
}


void KsMainWindow::_open()
{
	if (_loadingTrace)
		return;

	QString fileName;

	fileName = KsUtils::getFile(this, "Open File",
				    tr("Trace files (*.dat *.data *.txt *.trace);;All files (*)"),
				    _lastDataFilePath);

	if (!fileName.isEmpty())
		loadDataFile(fileName);
}

void KsMainWindow::_append()
{
	if (_loadingTrace)
		return;

	QString fileName = KsUtils::getFile(this,
					    "Append File",
					    tr("Trace files (*.dat *.data *.txt *.trace);;All files (*)"),
					    _lastDataFilePath);

	if (!fileName.isEmpty())
		appendDataFile(fileName);
}

QString KsMainWindow::_getCacheDir(bool create)
{
	QString dir;

	auto lamMakePath = [&] (bool ask) {
		if (ask) {
			QMessageBox::StandardButton reply;
			QString err("KernelShark cache directory not found!\n");
			QString question =
				QString("Do you want to create %1").arg(dir);

			reply = QMessageBox::question(this, "KernelShark",
						      err + question,
						      QMessageBox::Yes |
						      QMessageBox::No);

			if (reply == QMessageBox::No) {
				dir.clear();
				return;
			}
		}

		QDir().mkpath(dir);
	};

	auto lamRootHome = [] () {
		struct passwd *pwd = getpwuid(0);

		return pwd ? QString(pwd->pw_dir) : QString("/root");
	};

	dir = getenv("KS_USER_CACHE_DIR");
	if (!dir.isEmpty()) {
		if (create && !QDir(dir).exists())
			lamMakePath(true);
	} else {
		auto appCachePath = QStandardPaths::GenericCacheLocation;
		dir = QStandardPaths::writableLocation(appCachePath);
		dir += "/kernelshark";

		if (geteuid() == 0)
			dir.replace(QDir::homePath(), lamRootHome());

		if (create && !QDir(dir).exists())
			lamMakePath(false);
	}

	return dir;
}

/** Get the description file of the last session. */
QString KsMainWindow::lastSessionFile()
{
	QString file;

	file = _getCacheDir();
	if (!file.isEmpty())
		file += "/lastsession.json";

	return file;
}

void KsMainWindow::restoreLastSession()
{
	const QFileInfo session(lastSessionFile());
	if (!session.isFile() || !session.isReadable()) {
		statusBar()->showMessage(tr("No saved session to restore. Open a trace to get started."), 10000);
		return;
	}

	loadSession(session.filePath());
}

void KsMainWindow::_importSession()
{
	QString fileName;

	fileName = KsUtils::getFile(this, tr("Open Saved Session"),
				    tr("KernelShark sessions (*.json)"),
				    _lastConfFilePath);

	if (fileName.isEmpty())
		return;

	loadSession(fileName);
}

void KsMainWindow::_updateSession()
{
	kshark_context *kshark_ctx(nullptr);

	if (!kshark_instance(&kshark_ctx))
		return;

	_session.saveVisModel(_graph.glPtr()->model()->histo());
	_session.saveDataStreams(kshark_ctx);
	_session.saveGraphs(kshark_ctx, _graph);
	_session.saveDualMarker(&_mState, &_data);
	_session.saveTable(_view);
	_session.saveSplitterSize(_traceDetailsSplit);
	_session.saveColorScheme();
	_session.saveUserPlugins(_plugins);
	QJsonObject extensions;
	emit traceSessionSaving(extensions);
	QJsonObject columns = _traceDetailsSessionColumns;
	for (const auto &settings : std::as_const(_traceDetailsColumns))
		if (settings.action)
			columns.insert(settings.key, settings.action->isChecked());
	QJsonObject layout{
		{QStringLiteral("right"), _traceDetailsSideAction.isChecked()},
		{QStringLiteral("rightPercent"), _traceDetailsSidePercent},
		{QStringLiteral("fullColumns"), columns},
		{QStringLiteral("expanded"), !_traceDetailsPages.isHidden()}};
	if (const auto *activePage = _traceDetailsPages.currentWidget()) {
		const auto key = activePage->property(traceDetailsSessionKeyProperty).toString();
		if (!key.isEmpty())
			layout.insert(QStringLiteral("activePage"), key);
	}
	extensions.insert(QStringLiteral("TraceDetailsLayout"), layout);
	_session.saveExtensions(extensions);
}

void KsMainWindow::_exportSession()
{
	QString fileName;

	fileName = KsUtils::getSaveFile(this, tr("Export Session"),
					tr("KernelShark sessions (*.json)"),
					".json",
					_lastConfFilePath);
	if (fileName.isEmpty())
		return;

	_updateSession();
	_session.exportToFile(fileName);
}

void KsMainWindow::_filterSyncCBoxUpdate(kshark_context *kshark_ctx)
{
	if (kshark_ctx->filter_mask & KS_TEXT_VIEW_FILTER_MASK)
		_listFilterSyncCBox->setChecked(true);
	else
		_listFilterSyncCBox->setChecked(false);

	if (kshark_ctx->filter_mask &
	    (KS_GRAPH_VIEW_FILTER_MASK | KS_EVENT_VIEW_FILTER_MASK))
		_graphFilterSyncCBox->setChecked(true);
	else
		_graphFilterSyncCBox->setChecked(false);
}

void KsMainWindow::_updateFilterMenu()
{
	kshark_context *kshark_ctx(nullptr);

	if (kshark_instance(&kshark_ctx))
		_filterSyncCBoxUpdate(kshark_ctx);
}

void KsMainWindow::_listFilterSync(int state)
{
	KsUtils::listFilterSync(state);
	_data.update();
}

void KsMainWindow::_graphFilterSync(int state)
{
	KsUtils::graphFilterSync(state);
	_data.update();
}

void KsMainWindow::_presetCBWidget(kshark_hash_id *showFilter,
				   kshark_hash_id *hideFilter,
				   KsCheckBoxWidget *cbw)
{
	if (!kshark_this_filter_is_set(showFilter) &&
	    !kshark_this_filter_is_set(hideFilter)) {
		/*
		 * No filter is set currently. All CheckBoxes of the Widget
		 * will be checked.
		 */
		cbw->setDefault(true);
	} else {
		QVector<int> ids = cbw->getIds();
		QVector<int>  status;
		int n = ids.count();
		bool show, hide;

		if (kshark_this_filter_is_set(showFilter)) {
			/*
			 * The "show only" filter is set. The default status
			 * of all CheckBoxes will be "unchecked".
			 */
			status = QVector<int>(n, false);
			for (int i = 0; i < n; ++i) {
				show = !!kshark_hash_id_find(showFilter,
							         ids[i]);

				hide = !!kshark_hash_id_find(hideFilter,
							         ids[i]);

				if (show && !hide) {
					/*
					 * Both "show" and "hide" define this
					 * Id as visible. Set the status of
					 * its CheckBoxes to "checked".
					 */
					status[i] = true;
				}
			}
		} else {
			/*
			 * Only the "do not show" filter is set. The default
			 * status of all CheckBoxes will be "checked".
			 */
			status = QVector<int>(n, true);
			for (int i = 0; i < n; ++i) {
				hide = !!kshark_hash_id_find(hideFilter,
							         ids[i]);

				if (hide)
					status[i] = false;
			}
		}

		cbw->set(status);
	}
}

void KsMainWindow::_applyFilter(int sd, QVector<int> all, QVector<int> show,
				std::function<void(int, QVector<int>)> posFilter,
				std::function<void(int, QVector<int>)> negFilter)
{
	if (show.count() != 0 && show.count() < all.count() / 2) {
		posFilter(sd, show);
	} else {
		/*
		 * It is more efficiant to apply negative (do not show) filter.
		 */
		QVector<int> diff;

		/*
		 * The Ids may not be sorted, because in the widgets the items
		 * are shown sorted by name. Get those Ids sorted first.
		 */
		std::sort(all.begin(), all.end());
		std::sort(show.begin(), show.end());

		/*
		 * The IDs of the "do not show" filter are given by the
		 * difference between "all" Ids and the Ids of the "show only"
		 * filter.
		 */
		std::set_difference(all.begin(), all.end(),
				    show.begin(), show.end(),
				    std::inserter(diff, diff.begin()));

		negFilter(sd, diff);
	}
}

/* Quiet warnings over documenting simple structures */
//! @cond Doxygen_Suppress

#define LAMBDA_FILTER(method) [=] (int sd, QVector<int> vec) {method(sd, vec);}

//! @endcond

void KsMainWindow::_showEvents()
{
	kshark_context *kshark_ctx(nullptr);
	QVector<KsCheckBoxWidget *> cbws;
	KsCheckBoxWidget *events_cbw;
	KsCheckBoxDialog *dialog;
	kshark_data_stream *stream;
	QVector<int> streamIds;

	if (!kshark_instance(&kshark_ctx))
		return;

	streamIds = KsUtils::getStreamIdList(kshark_ctx);
	for (auto const &sd: streamIds) {
		stream = kshark_ctx->stream[sd];
		events_cbw = new KsEventsCheckBoxWidget(stream, this);
		cbws.append(events_cbw);
		_presetCBWidget(stream->show_event_filter,
				stream->hide_event_filter,
				events_cbw);
	}

	dialog = new KsCheckBoxDialog(cbws, this);

	auto lamFilter = [=] (int sd, QVector<int> show) {
		QVector<int> all = KsUtils::getEventIdList(sd);
		_applyFilter(sd, all, show,
			     LAMBDA_FILTER(_data.applyPosEventFilter),
			     LAMBDA_FILTER(_data.applyNegEventFilter));
	};

	connect(dialog,		&KsCheckBoxDialog::apply, lamFilter);

	dialog->show();
}

void KsMainWindow::_showTasks()
{
	kshark_context *kshark_ctx(nullptr);
	QVector<KsCheckBoxWidget *> cbws;
	kshark_data_stream *stream;
	KsCheckBoxWidget *tasks_cbw;
	KsCheckBoxDialog *dialog;
	QVector<int> streamIds;

	if (!kshark_instance(&kshark_ctx))
		return;

	streamIds = KsUtils::getStreamIdList(kshark_ctx);
	for (auto const &sd: streamIds) {
		stream = kshark_ctx->stream[sd];
		tasks_cbw = new KsTasksCheckBoxWidget(stream, true, this);
		cbws.append(tasks_cbw);
		_presetCBWidget(stream->show_task_filter,
				stream->hide_task_filter,
				tasks_cbw);
	}

	dialog = new KsCheckBoxDialog(cbws, this);

	auto lamFilter = [=] (int sd, QVector<int> show) {
		QVector<int> all = KsUtils::getPidList(sd);
		_applyFilter(sd, all, show,
			     LAMBDA_FILTER(_data.applyPosTaskFilter),
			     LAMBDA_FILTER(_data.applyNegTaskFilter));
	};

	connect(dialog,		&KsCheckBoxDialog::apply, lamFilter);

	dialog->show();
}

void KsMainWindow::_showCPUs()
{
	kshark_context *kshark_ctx(nullptr);
	QVector<KsCheckBoxWidget *> cbws;
	kshark_data_stream *stream;
	KsCheckBoxWidget *cpus_cbw;
	KsCheckBoxDialog *dialog;
	QVector<int> streamIds;

	if (!kshark_instance(&kshark_ctx))
		return;

	streamIds = KsUtils::getStreamIdList(kshark_ctx);
	for (auto const &sd: streamIds) {
		stream = kshark_ctx->stream[sd];
		cpus_cbw = new KsCPUCheckBoxWidget(stream, this);
		cbws.append(cpus_cbw);
		_presetCBWidget(stream->show_task_filter,
				stream->hide_task_filter,
				cpus_cbw);
	}

	dialog = new KsCheckBoxDialog(cbws, this);

	auto lamFilter = [=] (int sd, QVector<int> show) {
		QVector<int> all = KsUtils::getCPUList(sd);
		_applyFilter(sd, all, show,
			     LAMBDA_FILTER(_data.applyPosCPUFilter),
			     LAMBDA_FILTER(_data.applyNegCPUFilter));
	};

	connect(dialog,		&KsCheckBoxDialog::apply, lamFilter);

	dialog->show();
}

void KsMainWindow::_advancedFiltering()
{
	KsAdvFilteringDialog *dialog;

	dialog = new KsAdvFilteringDialog(this);
	connect(dialog,		&KsAdvFilteringDialog::dataReload,
		&_data,		&KsDataStore::reload);

	dialog->show();
}

void KsMainWindow::_clearFilters()
{
	_data.clearAllFilters();
}

void KsMainWindow::_cpuSelect()
{
	kshark_context *kshark_ctx(nullptr);
	QVector<KsCheckBoxWidget *> cbws;
	kshark_data_stream *stream;
	KsCheckBoxWidget *cpus_cbd;
	KsCheckBoxDialog *dialog;
	QVector<int> streamIds;
	int nCPUs;

	if (!kshark_instance(&kshark_ctx))
		return;

	streamIds = KsUtils::getStreamIdList(kshark_ctx);
	for (auto const &sd: streamIds) {
		stream = kshark_ctx->stream[sd];
		cpus_cbd = new KsCPUCheckBoxWidget(stream, this);
		cbws.append(cpus_cbd);

		nCPUs = stream->n_cpus;
		if (nCPUs == _graph.glPtr()->cpuGraphCount(sd)) {
			cpus_cbd->setDefault(true);
		} else {
			QVector<int> v(nCPUs, false);
			for (auto const &cpu: _graph.glPtr()->_streamPlots[sd]._cpuList)
				v[cpu] = true;

			cpus_cbd->set(v);
		}
	}

	dialog = new KsCheckBoxDialog(cbws, this);

	connect(dialog,		&KsCheckBoxDialog::apply,
		&_graph,	&KsTraceGraph::cpuReDraw);

	dialog->show();
}

void KsMainWindow::_taskSelect()
{
	kshark_context *kshark_ctx(nullptr);
	QVector<KsCheckBoxWidget *> cbws;
	QVector<int> streamIds, pids;
	kshark_data_stream *stream;
	KsCheckBoxWidget *tasks_cbd;
	KsCheckBoxDialog *dialog;
	int nPids;

	if (!kshark_instance(&kshark_ctx))
		return;

	streamIds = KsUtils::getStreamIdList(kshark_ctx);
	for (auto const &sd: streamIds) {
		stream = kshark_ctx->stream[sd];
		tasks_cbd = new KsTasksCheckBoxWidget(stream, true, this);
		cbws.append(tasks_cbd);

		pids = KsUtils::getPidList(sd);
		nPids = pids.count();
		if (nPids == _graph.glPtr()->taskGraphCount(sd)) {
			tasks_cbd->setDefault(true);
		} else {
			QVector<int> v(nPids, false);
			for (int i = 0; i < nPids; ++i) {
				QVector<int> plots =
					_graph.glPtr()->_streamPlots[sd]._taskList;
				for (auto const &pid: plots) {
					if (pids[i] == pid) {
						v[i] = true;
						break;
					}
				}
			}

			tasks_cbd->set(v);
		}
	}

	dialog = new KsCheckBoxDialog(cbws, this);

	connect(dialog,		&KsCheckBoxDialog::apply,
		&_graph,	&KsTraceGraph::taskReDraw);

	dialog->show();
}

void KsMainWindow::_pluginSelect()
{
	QVector<int> streamIds, enabledPlugins, failedPlugins;
	kshark_context *kshark_ctx(nullptr);
	QVector<KsCheckBoxWidget *> cbws;
	KsPluginCheckBoxWidget *plugin_cbw;
	KsCheckBoxDialog *dialog;
	QStringList pluginList;

	if (!kshark_instance(&kshark_ctx))
		return;

	if (kshark_ctx->n_streams == 0) {
		QString err("Data has to be loaded first.");
		QMessageBox msgBox;
		msgBox.critical(nullptr, "Error", err);

		return;
	}

	streamIds = KsUtils::getStreamIdList(kshark_ctx);
	for (auto const &sd: streamIds) {
		pluginList = _plugins.getStreamPluginList(sd);
		enabledPlugins = _plugins.getActivePlugins(sd);
		failedPlugins =
			_plugins.getPluginsByStatus(sd, KSHARK_PLUGIN_FAILED);

		plugin_cbw = new KsPluginCheckBoxWidget(sd, pluginList, this);
		plugin_cbw->set(enabledPlugins);
		plugin_cbw->setActive(failedPlugins, false);

		cbws.append(plugin_cbw);
	}

	dialog = new KsPluginsCheckBoxDialog(cbws, &_data, this);
	dialog->applyStatus();

	connect(dialog,		&KsCheckBoxDialog::apply,
		&_plugins,	&KsPluginManager::updatePlugins);

	dialog->show();

	_graph.update(&_data);
}

void KsMainWindow::_pluginAdd()
{
	kshark_context *kshark_ctx(nullptr);
	QStringList fileNames;
	QVector<int> streams;

	if (!kshark_instance(&kshark_ctx))
		return;

	fileNames = KsUtils::getFiles(this,
				      "Add KernelShark plugins",
				      "KernelShark Plugins (*.so);;",
				      _lastPluginFilePath);

	if (!fileNames.isEmpty()) {
		if (kshark_ctx->n_streams > 1) {
			KsDStreamCheckBoxWidget *stream_cbw;
			QVector<KsCheckBoxWidget *> cbws;
			KsCheckBoxDialog *dialog;

			stream_cbw = new KsDStreamCheckBoxWidget();
			cbws.append(stream_cbw);
			dialog = new KsCheckBoxDialog(cbws, this);

			auto lamStreams = [&streams] (int, QVector<int> s) {
				streams = s;
			};

			connect(dialog, &KsCheckBoxDialog::apply, lamStreams);
			dialog->exec();
		}

		_graph.startOfWork(KsDataWork::UpdatePlugins);

		_plugins.addPlugins(fileNames, streams);
		if (_data.size())
			_data.reload();

		_graph.endOfWork(KsDataWork::UpdatePlugins);
	}
}

void KsMainWindow::_record()
{
	bool canDoAsRoot(false);

#ifdef DO_AS_ROOT
	canDoAsRoot = true;
#endif

	if (geteuid() && !canDoAsRoot) {
		QString message;

		message = "Record is currently not supported.";
		message += " Install \"pkexec\" and then do:<br>";
		message += " cd build <br> sudo ./cmake_uninstall.sh <br>";
		message += " ./cmake_clean.sh <br> cmake .. <br> make <br>";
		message += " sudo make install";

		_error(message, "recordCantStart", false);
		return;
	}

	_capture.start();
}

void KsMainWindow::_offset()
{
	KsTimeOffsetDialog *dialog = new KsTimeOffsetDialog(this);

	auto lamApplyOffset = [&] (int sd, double ms) {
		_data.setClockOffset(sd, ms * 1000);
	};

	connect(dialog, &KsTimeOffsetDialog::apply, lamApplyOffset);
}

void KsMainWindow::_setColorPhase(int f)
{
	KsPlot::Color::setRainbowFrequency(f / 100.);
	_graph.glPtr()->loadColors();
	_graph.glPtr()->model()->update();
}

void KsMainWindow::_changeScreenMode()
{
	if (isFullScreen()) {
		_fullScreenModeAction.setText("Full Screen Mode");
		_fullScreenModeAction.setIcon(QIcon::fromTheme("view-fullscreen"));
		showNormal();
	} else {
		_fullScreenModeAction.setText("Exit Full Screen Mode");
		_fullScreenModeAction.setIcon(QIcon::fromTheme("view-restore"));
		showFullScreen();
	}
}

void KsMainWindow::_aboutInfo()
{
	KsMessageDialog *message;
	QString text;

	text.append(" KernelShark\n\n version: ");
	text.append(KS_VERSION_STRING);
	text.append("\n");

	message = new KsMessageDialog(text);
	message->setWindowTitle("About");
	message->show();
}

void KsMainWindow::_contents()
{
	QDesktopServices::openUrl(QUrl("http://kernelshark.org/",
				  QUrl::TolerantMode));
}

void KsMainWindow::_bugReport()
{
	QUrl bugs("https://bugzilla.kernel.org/buglist.cgi?component=Trace-cmd%2FKernelshark&product=Tools&resolution=---",
		  QUrl::TolerantMode);

	QDesktopServices::openUrl(bugs);
}

const kshark_entry *KsMainWindow::_entryAtTraceRow(ssize_t row) const
{
	return row >= 0 && row < _data.size() ? _data.rows()[row] : nullptr;
}

KsMainWindow::RowAnchors KsMainWindow::_captureRowAnchors()
{
	return {_entryAtTraceRow(_mState.markerAPos()), _entryAtTraceRow(_mState.markerBPos()), _view.readingPosition()};
}

void KsMainWindow::_restoreRowAnchors(const RowAnchors &anchors)
{
	const auto relocate = [this](KsGraphMark &marker, const kshark_entry *entry) {
		const auto row = _data.rowOf(entry);
		if (row >= 0)
			marker._pos = row;
		else
			marker.reset();
	};
	relocate(_mState.markerA(), anchors.markerA);
	relocate(_mState.markerB(), anchors.markerB);
	_view.loadReorderedData(&_data, anchors.events);
}

bool KsMainWindow::_load(const QString& fileName, bool append)
{
	struct stat st;
	int ret;

	ret = stat(fileName.toStdString().c_str(), &st);
	if (ret != 0) {
		QString text("Unable to find file ");

		text.append(fileName);
		text.append(".");
		_error(text, "loadDataErr1", _data.size() <= 0);

		return false;
	}

	qInfo() << "Loading " << fileName;

	const auto anchors = append ? std::optional{_captureRowAnchors()} : std::nullopt;
	bool started = false;
	const auto begin = [&] {
		started = true;
		if (append)
			emit traceRowsAppending();
		else
			clearTraceDetailsReturn();
		emit traceRowsLoading();
		if (append) {
			_view.prepareRowReorder();
		} else {
			_view.reset();
			_mState.reset();
			_graph.reset();
		}
	};

	QVector<kshark_dpi *> plugins;
	if (!append) {
		for (auto const p: _plugins.getUserPlugins()) {
			if (p->process_interface)
				plugins.append(p->process_interface);
		}
	}

	const auto name = QFileInfo(fileName).fileName();
	int stream = -1;
	runTraceRead(this, append ? tr("Appending %1…").arg(name) : tr("Opening %1…").arg(name), [&] {
		const auto publish = [&] {
			QMetaObject::invokeMethod(this, begin, Qt::BlockingQueuedConnection);
		};
		stream = append ? _data.appendDataFile(fileName, 0, publish) : _data.loadDataFile(fileName, plugins, publish);
	});
	if (!started) {
		auto message = tr("Could not read events from %1.").arg(fileName);
		if (stream == -ENODATA)
			message += '\n' + tr("Open a trace-cmd recording or an ftrace text file with timestamps, CPU and task/PID columns.");
		if (_data.size() > 0)
			message += '\n' + tr("The current recording was kept.");
		_error(message, "loadDataErr2", _data.size() <= 0);
		return false;
	}

	const bool loaded = stream >= 0 && _data.size() > 0;
	if (loaded && !append) {
		_flushTraceDetailsPreferences();
		_traceDetailsSessionLayout = false;
		_loadTraceDetailsPreferences(true);
		_restoreTraceDetailsColumns();
	}
	_showTraceWorkspace(_data.size() > 0);
	if (loaded && !append)
		_applyTraceDetailsSplit();
	if (append && loaded) {
		kshark_context *context = nullptr;
		if (kshark_instance(&context))
			for (const int id : KsUtils::getStreamIdList(context))
				if (id >= stream)
					_graph.glPtr()->_streamPlots[id]._cpuList = KsUtils::getCPUList(id);
	}
	if (!append) {
		_graph.loadData(&_data, true);
		std::optional<KsTraceViewer::CapturedTime> time;
		if (loaded && _workspacePreferences.value(EventsStartVisibleKey, true).toBool()) {
			const auto *histogram = _graph.glPtr()->model()->histo();
			if (histogram->n_bins && histogram->data_size)
				time = KsTraceViewer::CapturedTime{KsTraceViewer::CapturedTime::Source::VisibleTimeline,
							   {histogram->min, histogram->max}};
		}
		_view.loadData(&_data, -1, {}, time);
	} else {
		if (loaded) {
			_restoreRowAnchors(*anchors);
		} else {
			clearTraceDetailsReturn();
			_view.loadData(&_data);
		}
		_graph.loadData(&_data, false);
		if (loaded)
			_graph.update(&_data);
	}

	emit traceRowsLoaded();
	if (!loaded)
		_error(tr("Could not read events from %1.").arg(fileName), "loadDataErr2", _data.size() <= 0);
	return loaded;
}

void KsMainWindow::dragEnterEvent(QDragEnterEvent *event)
{
	const auto path = droppedTracePath(*event);
	if (_loadingTrace || path.isEmpty() || !QFileInfo(path).isFile()) {
		event->ignore();
		return;
	}
	event->setDropAction(Qt::CopyAction);
	event->accept();
}

void KsMainWindow::dragMoveEvent(QDragMoveEvent *event)
{
	if (_loadingTrace || !event->possibleActions().testFlag(Qt::CopyAction)) {
		event->ignore();
		return;
	}
	event->setDropAction(Qt::CopyAction);
	event->accept();
}

void KsMainWindow::dropEvent(QDropEvent *event)
{
	const auto path = droppedTracePath(*event);
	if (_loadingTrace || path.isEmpty()) {
		event->ignore();
		return;
	}
	event->setDropAction(Qt::CopyAction);
	event->accept();
	QTimer::singleShot(0, this, [this, path] { loadDataFile(path); });
}

/** Load trace data for file. */
void KsMainWindow::loadDataFile(const QString& fileName)
{
	if (_loadingTrace)
		return;
	QScopedValueRollback<bool> loading(_loadingTrace, true);
	const auto path = QDir::cleanPath(QFileInfo(fileName).absoluteFilePath());
	if (_load(path, false)) {
		_rememberTrace(path);
		_graph.glPtr()->setFocus(Qt::OtherFocusReason);
	}
}

/** Append trace data for file. */
void KsMainWindow::appendDataFile(const QString& fileName)
{
	if (_loadingTrace)
		return;
	QScopedValueRollback<bool> loading(_loadingTrace, true);
	_load(fileName, true);
}

void KsMainWindow::_resizeEmpty()
{
	if (const auto *display = screen()) {
		const auto available = display->availableGeometry().size();
		resize(qMin(1440, available.width() * 9 / 10),
		       qMin(900, available.height() * 4 / 5));
	}
}

void KsMainWindow::_error(const QString &mesg,
			  const QString &errCode,
			  bool resize)
{
	QErrorMessage *em = new QErrorMessage(this);
	QString text = mesg;
	QString html = mesg;

	if (resize)
		_resizeEmpty();

	text.replace("<br>", "\n", Qt::CaseInsensitive);
	html.replace("\n", "<br>", Qt::CaseInsensitive);

	qCritical().noquote() << "ERROR:" << text;
	em->showMessage(html, errCode);
	em->exec();
}

/**
 * @brief Load user session.
 *
 * @param fileName: Json file containing the description of the session.
 */
void KsMainWindow::loadSession(const QString &fileName)
{
	if (_loadingTrace)
		return;
	QScopedValueRollback<bool> loading(_loadingTrace, true);
	kshark_context *kshark_ctx(nullptr);
	struct stat st;
	int ret;

	if (!kshark_instance(&kshark_ctx))
		return;

	ret = stat(fileName.toStdString().c_str(), &st);
	if (ret != 0) {
		QString text("Unable to find session file ");

		text.append(fileName);
		text.append("\n");
		_error(text, "loadSessErr0", _data.size() <= 0);

		return;
	}

	KsSession candidate;
	if (!candidate.importFromFile(fileName)) {
		QString text("Unable to open session description file ");

		text.append(fileName);
		text.append(".\n");
		_error(text, "loadSessErr1", _data.size() <= 0);

		return;
	}

	QString failure;
	bool restored = false;
	QVector<int> streamIds;
	runTraceRead(this, tr("Restoring session…"), [&] {
		std::unique_ptr<kshark_context, decltype(&kshark_free)> prepared(kshark_context_alloc(), kshark_free);
		if (!prepared) {
			failure = tr("Could not allocate a workspace for the recordings.");
			return;
		}
		prepared->filter_mask = kshark_ctx->filter_mask;
		failure = candidate.prepareDataStreams(prepared.get(), streamIds);
		if (!failure.isEmpty())
			return;

		QMetaObject::invokeMethod(this, [&] {
			_session.swap(candidate);
			_updateSessionSize = false;
			clearTraceDetailsReturn();
			emit traceRowsLoading();
			_view.reset();
			_mState.reset();
			_graph.reset();
			_data.clear();
			_session.loadUserPlugins(kshark_ctx, &_plugins);
			std::swap(kshark_ctx->stream, prepared->stream);
			std::swap(kshark_ctx->n_streams, prepared->n_streams);
			std::swap(kshark_ctx->stream_info, prepared->stream_info);
			kshark_ctx->filter_mask = prepared->filter_mask;
		}, Qt::BlockingQueuedConnection);
		restored = _session.loadDataStreams(kshark_ctx, &_data, streamIds);
	});
	if (!failure.isEmpty()) {
		auto message = tr("Could not restore session %1.").arg(fileName) + '\n' + failure;
		if (_data.size() > 0)
			message += '\n' + tr("The current recording was kept.");
		_error(message, "loadSessTraceErr", _data.size() <= 0);
		return;
	}

	_flushTraceDetailsPreferences();
	_traceDetailsSessionLayout = true;
	_loadTraceDetailsPreferences(false);
	const auto split = _session.loadSplitterSize();
	if (split.size() == 2 && split[0] > 0 && split[1] > 0)
		_traceDetailsSplit = split;
	const auto extensions = _session.loadExtensions();
	const auto layout = extensions.value(QStringLiteral("TraceDetailsLayout")).toObject();
	_restoreTraceDetailsColumns(layout.value(QStringLiteral("fullColumns")).toObject());
	_traceDetailsSideAction.setChecked(layout.value(QStringLiteral("right")).toBool(_traceDetailsSideAction.isChecked()));
	_traceDetailsSidePercent = qBound(1.0, layout.value(QStringLiteral("rightPercent")).toDouble(_traceDetailsSidePercent), 99.0);
	_session.loadMainWindowSize(this);
	_updateSessionSize = true;
	{
		const QSignalBlocker colorSignals(&_colorPhaseSlider);
		_colorPhaseSlider.setValue(_session.getColorScheme() * 100);
		KsPlot::Color::setRainbowFrequency(_colorPhaseSlider.value() / 100.);
	}
	_showTraceWorkspace(_data.size() > 0);
	_applyTraceDetailsSplit();
	const auto filters = _session.tableFilters(streamIds);
	_view.loadData(&_data, filters.cpu, filters.eventType, filters.time, filters.stream, filters.task);
	if (_data.size() > 0) {
		_session.prepareGraphs(kshark_ctx, _graph.glPtr(), streamIds);
		_session.loadVisModel(_graph.glPtr()->model());
	}
	_graph.loadData(&_data, false);
	_filterSyncCBoxUpdate(kshark_ctx);

	if (_data.size() > 0) {
		_session.loadDualMarker(&_mState, &_graph, _data);
		_mState.updateMarkers(_data, _graph.glPtr());
		_session.loadTable(&_view, _data);
		_restoreTraceDetailsPage(layout);
	}
	emit traceSessionRestored(extensions);
	emit traceRowsLoaded();
	if (!restored)
		_error(tr("Could not load the events for session %1.").arg(fileName), "loadSessDataErr", true);
}

void KsMainWindow::_initCapture()
{
	bool canDoAsRoot(false);

#ifdef DO_AS_ROOT
	canDoAsRoot = true;
#endif

	if (geteuid() && !canDoAsRoot)
		return;

	if (geteuid()) {
		_capture.setProgram("kshark-su-record");
	} else {
		QStringList argv;

		_capture.setProgram("kshark-record");
		argv << QString("-o") << QDir::homePath() + "/trace.dat";
		_capture.setArguments(argv);
	}

	connect(&_capture,	&QProcess::started,
		this,		&KsMainWindow::_captureStarted);

	/*
	 * Using the old Signal-Slot syntax because QProcess::finished has
	 * overloads.
	 */
	connect(&_capture,	SIGNAL(finished(int, QProcess::ExitStatus)),
		this,		SLOT(_captureFinished(int, QProcess::ExitStatus)));

	_captureErrorConnection =
		connect(&_capture,	&QProcess::errorOccurred,
			this,		&KsMainWindow::_captureError);

	connect(&_captureLocalServer,	&QLocalServer::newConnection,
		this,			&KsMainWindow::_readSocket);

}

void KsMainWindow::_captureStarted()
{
	_captureLocalServer.listen("KSCapture");
}

/**
 * If the authorization could not be obtained because the user dismissed
 * the authentication dialog (clicked Cancel), pkexec exits with a return
 * value of 126.
 */
#define PKEXEC_DISMISS_RET	126

void KsMainWindow::_captureFinished(int ret, QProcess::ExitStatus st)
{
	QProcess *capture = (QProcess *)sender();

	_captureLocalServer.close();

	if (ret == PKEXEC_DISMISS_RET) {
		/*
		 * Authorization could not be obtained because the user
		 * dismissed the authentication dialog.
		 */
		return;
	}

	if (ret != 0 && st == QProcess::NormalExit)
		_captureErrorMessage(capture);
}

void KsMainWindow::_captureError(QProcess::ProcessError error)
{
	QProcess *capture = (QProcess *)sender();
	_captureErrorMessage(capture);
}

void KsMainWindow::_captureErrorMessage(QProcess *capture)
{
	QString message = "Capture process failed: ";

	message += capture->errorString();
	message += "<br>Standard Error: ";
	message += capture->readAllStandardError();
	_error(message, "captureFinishedErr", false);
}

void KsMainWindow::_readSocket()
{
	QLocalSocket *socket;
	quint32 blockSize;
	QString fileName;

	auto lamSocketError = [&](QString message)
	{
		message = "ERROR from Local Server: " + message;
		_error(message, "readSocketErr", false);
	};

	socket = _captureLocalServer.nextPendingConnection();
	if (!socket) {
		lamSocketError("Pending connectio not found!");
		return;
	}

	QDataStream in(socket);
	socket->waitForReadyRead();
	if (socket->bytesAvailable() < (int)sizeof(quint32)) {
		lamSocketError("Message size is corrupted!");
		return;
	};

	in >> blockSize;
	if (socket->bytesAvailable() < blockSize || in.atEnd()) {
		lamSocketError("Message is corrupted!");
		return;
	}

	in >> fileName;
	loadDataFile(fileName);
}

void KsMainWindow::_splitterMoved(int pos, int index)
{
	if (_traceDetailsPages.isHidden())
		return;

	if (_traceDetailsGrown)
		_updateTraceDetailsGrowControl(false);
	const int available = _traceDetailsAvailable();
	if (_splitter.orientation() == Qt::Horizontal) {
		if (available)
			_traceDetailsSidePercent = qBound(1.0, 100.0 * _traceDetailsExtent() / available, 99.0);
	} else {
		_traceDetailsSplit = _splitter.sizes();
	}
	if (!_traceDetailsSessionLayout)
		_traceDetailsPreferenceWrite.start();
	_traceDetailsGrowAction.setEnabled(_traceDetailsExtent() < _grownTraceDetailsExtent(available));
}

void KsMainWindow::_deselectActive()
{
	_view.clearSelection();
	_mState.activeMarker().remove();
	_mState.updateLabels(_data);
	_graph.glPtr()->model()->update();
}

void KsMainWindow::_deselectA()
{
	if (_mState.getState() == DualMarkerState::A)
		_view.clearSelection();
	else
		_view.passiveMarkerSelectRow(KS_NO_ROW_SELECTED);

	_mState.markerA().remove();
	_mState.updateLabels(_data);
	_graph.glPtr()->model()->update();
}

void KsMainWindow::_deselectB()
{
	if (_mState.getState() == DualMarkerState::B)
		_view.clearSelection();
	else
		_view.passiveMarkerSelectRow(KS_NO_ROW_SELECTED);

	_mState.markerB().remove();
	_mState.updateLabels(_data);
	_graph.glPtr()->model()->update();
}

void KsMainWindow::_rootWarning()
{
	QString cbFlag("noRootWarn");

	if (_settings.value(cbFlag).toBool())
		return;

	QMessageBox warn;
	warn.setText("KernelShark is running with Root privileges.");
	warn.setInformativeText("Continue at your own risk.");
	warn.setIcon(QMessageBox::Warning);
	warn.setStandardButtons(QMessageBox::Close);

	QCheckBox cb("Don't show this message again.");

	auto lamCbChec = [&] (int state) {
		if (state)
			_settings.setValue(cbFlag, true);
	};

	connect(&cb, &QCheckBox::stateChanged, lamCbChec);
	warn.setCheckBox(&cb);
	warn.exec();
}
