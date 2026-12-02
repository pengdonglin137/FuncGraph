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
#include <memory>

// Qt
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QEventLoop>
#include <QMenu>
#include <QFileDialog>
#include <QKeyEvent>
#include <QMenuBar>
#include <QLabel>
#include <QListWidget>
#include <QLocalSocket>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QStyledItemDelegate>
#include <QThread>
#include <QTimer>

// KernelShark
#include "libkshark.h"
#include "libkshark-tepdata.h"
#include "KsCmakeDef.hpp"
#include "KsMainWindow.hpp"
#include "KsAdvFilteringDialog.hpp"

using namespace KsWidgetsLib;

static constexpr int RecentTraceLimit = 8;
static const auto RecentTraceKey = QStringLiteral("funcgraph/recentTraces");

namespace {
constexpr int RecentTraceDirectoryRole = Qt::UserRole + 1;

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

/** Create KernelShark Main window. */
KsMainWindow::KsMainWindow(QWidget *parent)
: QMainWindow(parent),
  _splitter(Qt::Vertical, this),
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
  _workInProgress(this),
  _updateSessionSize(true)
{
	setWindowTitle("Kernel Shark");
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
	connect(&_view, &KsTraceViewer::showInTimeline, this, &KsMainWindow::revealTraceRow);

	connect(&_view,		&KsTraceViewer::addTaskPlot,
		&_graph,	&KsTraceGraph::addTaskPlot);

	connect(_graph.glPtr(), &KsGLWidget::updateView,
		&_view,		&KsTraceViewer::showRow);

	connect(&_graph,	&KsTraceGraph::deselect,
		this,		&KsMainWindow::_deselectActive);

	connect(&_view,		&KsTraceViewer::deselect,
		this,		&KsMainWindow::_deselectActive);

	connect(&_data,		&KsDataStore::updateWidgets,
		&_view,		&KsTraceViewer::update);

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
	_traceDetailsToggle.setObjectName(QStringLiteral("trace-details-toggle"));
	_traceDetailsToggle.setText(tr("Hide details"));
	_traceDetailsGrowAction.setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
	_traceDetailsGrowAction.setShortcutContext(Qt::WindowShortcut);
	_traceDetailsGrowAction.setAutoRepeat(false);
	addAction(&_traceDetailsGrowAction);
	_updateTraceDetailsGrowControl(false);
	_traceDetailsGrowButton.setObjectName(QStringLiteral("trace-details-grow"));
	_traceDetailsGrowButton.setDefaultAction(&_traceDetailsGrowAction);
	_traceDetailsGrowButton.setToolButtonStyle(Qt::ToolButtonIconOnly);
	_traceDetailsGrowButton.setFocusPolicy(Qt::TabFocus);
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
	connect(&_traceDetailsBack, &QAction::triggered, &_traceDetailsReturn, &QToolButton::click);
	auto *header = new QHBoxLayout;
	header->setContentsMargins(0, 0, 4, 0);
	header->addWidget(&_traceDetailsTabs, 1, Qt::AlignBottom);
	header->addWidget(&_traceDetailsReturn);
	header->addWidget(&_traceDetailsGrowButton);
	header->addWidget(&_traceDetailsToggle);
	auto *layout = new QVBoxLayout(&_traceDetails);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	layout->addLayout(header);
	layout->addWidget(&_traceDetailsPages, 1);
	_traceDetails.setObjectName(QStringLiteral("trace-details"));
	addTraceDetailsTab(&_view, tr("Events"));
	connect(&_traceDetailsTabs, &QTabBar::currentChanged, this, [this](int index) {
		_traceDetailsPages.setCurrentIndex(index);
		if (_traceDetailsPages.currentWidget() != _traceReturnDestination)
			clearTraceDetailsReturn();
		_setTraceDetailsExpanded(true);
	});
	connect(&_traceDetailsReturn, &QToolButton::clicked, this, [this] {
		const auto page = _traceReturnPage, focus = _traceReturnFocus;
		const auto row = _traceReturnRow;
		clearTraceDetailsReturn();
		if (!page || _traceDetailsPages.indexOf(page) < 0)
			return;
		showTraceDetailsTab(page);
		if (row >= 0 && row < _data.size()) {
			const bool changed = _view.originalSelectedRow() != row;
			_view.revealRow(row);
			if (changed)
				emit traceRowRestored(row);
		}
		if (focus && focus->isVisible() && focus->isEnabled())
			focus->setFocus(Qt::OtherFocusReason);
		else
			_traceDetailsTabs.setFocus(Qt::OtherFocusReason);
	});
	connect(this, &KsMainWindow::traceRowsLoading, this, [this] {
		clearTraceDetailsReturn();
		_setTraceDetailsGrown(false);
	});
	connect(&_data, &KsDataStore::updateWidgets, this, [this](KsDataStore *, KsDataStore::UpdateKind kind) {
		if (kind == KsDataStore::UpdateKind::Rows)
			clearTraceDetailsReturn();
	});
	connect(&_traceDetailsTabs, &QTabBar::tabBarClicked, this, [this](int index) {
		if (index >= 0)
			_setTraceDetailsExpanded(true);
	});
	connect(&_traceDetailsToggle, &QToolButton::clicked, this, [this] {
		_setTraceDetailsExpanded(_traceDetailsPages.isHidden());
	});
	_splitter.addWidget(&_traceDetails);
	_splitter.setChildrenCollapsible(false);
	_splitter.setStretchFactor(0, 1);
	_splitter.setStretchFactor(1, 1);
}

void KsMainWindow::addTraceDetailsTab(QWidget *page, const QString &title)
{
	if (_traceDetailsPages.indexOf(page) < 0) {
		_traceDetailsPages.addWidget(page);
		_traceDetailsTabs.addTab(title);
	}
}

void KsMainWindow::showTraceDetailsTab(QWidget *page)
{
	const int index = _traceDetailsPages.indexOf(page);
	if (index < 0)
		return;
	_traceDetailsTabs.setCurrentIndex(index);
	_setTraceDetailsExpanded(true);
}

void KsMainWindow::visitOriginalTraceRow(size_t row, QWidget *origin)
{
	if (_data.size() <= 0 || row >= static_cast<size_t>(_data.size()))
		return;
	clearTraceDetailsReturn();
	const int index = _traceDetailsPages.indexOf(origin);
	if (index >= 0 && origin != &_view && origin == _traceDetailsPages.currentWidget()) {
		auto *focus = QApplication::focusWidget();
		if (focus && focus != origin && !origin->isAncestorOf(focus))
			focus = nullptr;
		_offerTraceDetailsReturn(origin, &_view, focus);
	}
	showTraceDetailsTab(&_view);
	revealTraceRow(row);
	_view.eventTable()->setFocus(Qt::OtherFocusReason);
}

void KsMainWindow::offerReturnToEvent(size_t row, QWidget *destination)
{
	if (destination && destination != &_view && destination == _traceDetailsPages.currentWidget() &&
	    _data.size() > 0 && row < static_cast<size_t>(_data.size()))
		_offerTraceDetailsReturn(&_view, destination, _view.eventTable(), row);
}

void KsMainWindow::offerReturnToTraceDetails(QWidget *origin, QWidget *destination, QWidget *focus, ssize_t row)
{
	if (!origin || !destination || origin == destination ||
	    destination != _traceDetailsPages.currentWidget() || _traceDetailsPages.indexOf(origin) < 0)
		return;

	if (focus && focus != origin && !origin->isAncestorOf(focus))
		focus = nullptr;
	_offerTraceDetailsReturn(origin, destination, focus, row);
}

void KsMainWindow::_offerTraceDetailsReturn(QWidget *page, QWidget *destination, QWidget *focus, ssize_t row)
{
	_traceReturnPage = page;
	_traceReturnDestination = destination;
	_traceReturnFocus = focus;
	_traceReturnRow = row;
	const auto label = tr("Back to %1").arg(_traceDetailsTabs.tabText(_traceDetailsPages.indexOf(page)));
	_traceDetailsReturn.setText(label);
	_traceDetailsReturn.setAccessibleName(label);
	_traceDetailsReturn.setToolTip(tr("%1 (%2)").arg(label, _traceDetailsBack.shortcut().toString(QKeySequence::NativeText)));
	_adaptTraceDetailsReturn(width());
	_traceDetailsReturn.show();
	_traceDetailsBack.setEnabled(true);
}

void KsMainWindow::clearTraceDetailsReturn(QWidget *origin)
{
	if (origin && origin != _traceReturnPage)
		return;
	_traceReturnPage.clear();
	_traceReturnDestination.clear();
	_traceReturnFocus.clear();
	_traceReturnRow = -1;
	_traceDetailsBack.setEnabled(false);
	_traceDetailsReturn.hide();
}

int KsMainWindow::_regularTraceDetailsHeight(int available) const
{
	return _traceDetailsAvailable > 0
		? qBound(0, qRound(double(_traceDetailsHeight) * available / _traceDetailsAvailable), available)
		: available / 3;
}

void KsMainWindow::_updateTraceDetailsGrowControl(bool grown)
{
	_traceDetailsGrown = grown;
	const auto text = grown ? tr("Restore details height") : tr("Expand details");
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

	const int available = qMax(0, _splitter.height() - _splitter.handleWidth());
	const int previous = _traceDetails.height();
	const int height = grown ? available * 3 / 5 : _regularTraceDetailsHeight(available);
	if (grown) {
		if (previous >= height)
			return;
		_traceDetailsHeight = previous;
		_traceDetailsAvailable = available;
		_session.saveSplitterSize(_splitter);
	}
	_splitter.setSizes({available - height, height});
	_updateTraceDetailsGrowControl(grown && _traceDetails.height() > previous);
}

void KsMainWindow::_setTraceDetailsExpanded(bool expanded)
{
	if (expanded == !_traceDetailsPages.isHidden())
		return;

	const int available = qMax(0, _splitter.height() - _splitter.handleWidth());
	if (!expanded && !_traceDetailsGrown) {
		_traceDetailsHeight = _traceDetails.height();
		_traceDetailsAvailable = available;
	}
	_traceDetailsPages.setVisible(expanded);
	_traceDetailsGrowAction.setEnabled(expanded);
	_traceDetailsGrowButton.setVisible(expanded);
	_traceDetailsToggle.setText(expanded ? tr("Hide details") : tr("Show details"));
	if (expanded) {
		_traceDetails.setMaximumHeight(QWIDGETSIZE_MAX);
		const int height = _regularTraceDetailsHeight(available);
		_splitter.setSizes({available - height, height});
	} else {
		_updateTraceDetailsGrowControl(false);
		const int header = _traceDetails.sizeHint().height();
		_traceDetails.setMaximumHeight(header);
		_splitter.setSizes({available - header, header});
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
		const int available = qMax(0, _splitter.height() - _splitter.handleWidth());
		const int detailsHeight = available / 3;
		_splitter.setSizes({available - detailsHeight, detailsHeight});
	}
}

/** Destroy KernelShark Main window. */
KsMainWindow::~KsMainWindow()
{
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
	_adaptTraceDetailsReturn(event->size().width());

	if (_updateSessionSize) {
		_session.saveMainWindowSize(*this);
		if (!_traceDetailsPages.isHidden() && !_traceDetailsGrown)
			_session.saveSplitterSize(_splitter);
	}
}

void KsMainWindow::_adaptTraceDetailsReturn(int availableWidth)
{
	const int em = fontMetrics().horizontalAdvance(QLatin1Char('M'));
	const auto style = availableWidth < qMax(600, em * 44) ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon;
	if (_traceDetailsReturn.toolButtonStyle() != style)
		_traceDetailsReturn.setToolButtonStyle(style);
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
	plots->addAction(_graph.cpuTracksAction());
	plots->addSeparator();
	plots->addAction(&_cpuSelectAction);
	plots->addAction(&_taskSelectAction);

	/* Tools menu */
	tools = menuBar()->addMenu("Tools");
	tools->addAction(&_colorAction);
	tools->addAction(&_fullScreenModeAction);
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
	help->addAction(tr("Timeline Shortcuts"), _graph.glPtr(), &KsGLWidget::showTimelineShortcuts);
	help->addAction(&_bugReportAction);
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
	if (object == _view.eventTable() && event->type() == QEvent::KeyPress &&
	    _graph.isVisible() && !_graph.isBusy()) {
		auto *key = static_cast<QKeyEvent *>(event);
		if (_graph.glPtr()->handleTimelineKey(key, true)) {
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
void KsMainWindow::markEntry(const kshark_entry *e, DualMarkerState st)
{
	ssize_t row;

	if (!e) {
		_mState.getMarker(st).reset();
		return;
	}

	row = kshark_find_entry_by_time(e->ts, _data.rows(),
					0, _data.size() - 1);

	markEntry(row, st);
}


void KsMainWindow::_open()
{
	if (_loadingTrace)
		return;

	QString fileName;

	fileName = KsUtils::getFile(this, "Open File",
				    "trace-cmd files (*.dat *.data);;All files (*)",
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
					    "trace-cmd files (*.dat *.data);;Text files (*.txt);;All files (*)",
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
	_session.saveColorScheme();
	_session.saveUserPlugins(_plugins);
	QJsonObject extensions;
	emit traceSessionSaving(extensions);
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

	auto markerEntry = [&](DualMarkerState state) -> const kshark_entry * {
		const auto &marker = _mState.getMarker(state);
		return append && marker._isSet ? _data.rows()[marker._pos] : nullptr;
	};
	const auto *markerA = markerEntry(DualMarkerState::A);
	const auto *markerB = markerEntry(DualMarkerState::B);
	const auto position = append ? _view.readingPosition() : KsTraceViewer::ReadingPosition{};
	bool started = false;
	const auto begin = [&] {
		started = true;
		if (append)
			emit traceRowsAppending();
		emit traceRowsLoading();
		if (append) {
			_view.resetRows();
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
		if (_data.size() > 0)
			message += '\n' + tr("The current recording was kept.");
		_error(message, "loadDataErr2", _data.size() <= 0);
		return false;
	}

	const bool loaded = stream >= 0 && _data.size() > 0;
	_showTraceWorkspace(_data.size() > 0);
	if (append && loaded) {
		const auto relocate = [&](DualMarkerState state, const kshark_entry *entry) {
			auto &marker = _mState.getMarker(state);
			const auto row = _data.rowOf(entry);
			if (row >= 0)
				marker._pos = row;
			else
				marker.reset();
		};
		relocate(DualMarkerState::A, markerA);
		relocate(DualMarkerState::B, markerB);
		kshark_context *context = nullptr;
		if (kshark_instance(&context))
			for (const int id : KsUtils::getStreamIdList(context))
				if (id >= stream)
					_graph.glPtr()->_streamPlots[id]._cpuList = KsUtils::getCPUList(id);
	}
	if (append && loaded) {
		_view.loadAppendedData(&_data, position);
		const auto &passive = _mState.getMarker(!_mState.getState());
		_view.passiveMarkerSelectRow(passive._isSet ? passive._pos : KS_NO_ROW_SELECTED);
	} else {
		_view.loadData(&_data);
	}
	_graph.loadData(&_data, !append);
	if (append && loaded)
		_graph.update(&_data);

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
		setWindowTitle("Kernel Shark (" + path + ")");
		_rememberTrace(path);
		_graph.glPtr()->setFocus(Qt::OtherFocusReason);
	} else if (_data.size() <= 0) {
		setWindowTitle("Kernel Shark");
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
	runTraceRead(this, tr("Restoring session…"), [&] {
		std::unique_ptr<kshark_context, decltype(&kshark_free)> prepared(kshark_context_alloc(), kshark_free);
		if (!prepared) {
			failure = tr("Could not allocate a workspace for the recordings.");
			return;
		}
		QVector<int> streamIds;
		prepared->filter_mask = kshark_ctx->filter_mask;
		failure = candidate.prepareDataStreams(prepared.get(), streamIds);
		if (!failure.isEmpty())
			return;

		QMetaObject::invokeMethod(this, [&] {
			_session.swap(candidate);
			_updateSessionSize = false;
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

	_showTraceWorkspace(_data.size() > 0);
	const auto filters = _session.tableFilters();
	_view.loadData(&_data, filters.first, filters.second);
	if (_data.size() > 0)
		_session.prepareGraphs(kshark_ctx, _graph.glPtr());
	_graph.loadData(&_data, false);
	_filterSyncCBoxUpdate(kshark_ctx);

	_session.loadSplitterSize(&_splitter);
	_session.loadMainWindowSize(this);
	_updateSessionSize = true;

	if (_data.size() <= 0)
		setWindowTitle("Kernel Shark");
	_colorPhaseSlider.setValue(_session.getColorScheme() * 100);
	_graph.updateGeom();
	if (_data.size() > 0) {
		_session.loadVisModel(_graph.glPtr()->model());
		_session.loadDualMarker(&_mState, &_graph, _data);
		_mState.updateMarkers(_data, _graph.glPtr());
		_session.loadTable(&_view, _data);
	}
	emit traceSessionRestored(_session.loadExtensions());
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
	if (_traceDetailsGrown)
		_updateTraceDetailsGrowControl(false);
	if (!_traceDetailsPages.isHidden())
		_session.saveSplitterSize(_splitter);
}

void KsMainWindow::_deselectActive()
{
	_view.clearSelection();
	_mState.activeMarker().remove();
	_mState.updateLabels();
	_graph.glPtr()->model()->update();
}

void KsMainWindow::_deselectA()
{
	if (_mState.getState() == DualMarkerState::A)
		_view.clearSelection();
	else
		_view.passiveMarkerSelectRow(KS_NO_ROW_SELECTED);

	_mState.markerA().remove();
	_mState.updateLabels();
	_graph.glPtr()->model()->update();
}

void KsMainWindow::_deselectB()
{
	if (_mState.getState() == DualMarkerState::B)
		_view.clearSelection();
	else
		_view.passiveMarkerSelectRow(KS_NO_ROW_SELECTED);

	_mState.markerB().remove();
	_mState.updateLabels();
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
