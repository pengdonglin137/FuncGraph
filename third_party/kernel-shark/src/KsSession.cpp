// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2017 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsSession.cpp
 *  @brief   KernelShark Session.
 */

#include <algorithm>
#include <array>
#include <limits>
#include <QJsonDocument>
#include <QJsonObject>
#include <sys/stat.h>
#include <unistd.h>

// KernelShark
#include "libkshark.h"
#include "libkshark-tepdata.h"
#include "KsSession.hpp"
#include "KsMainWindow.hpp"

namespace {
using EventAnchor = std::array<int64_t, 6>;

EventAnchor eventAnchor(const kshark_entry &entry)
{
	return {entry.ts, entry.offset, entry.stream_id, entry.event_id, entry.cpu, entry.pid};
}

json_object *saveAnchor(const kshark_entry *entry)
{
	if (!entry)
		return nullptr;
	auto *anchor = json_object_new_array();
	for (const auto value: eventAnchor(*entry))
		json_object_array_add(anchor, json_object_new_int64(value));
	return anchor;
}

json_object *sessionField(kshark_config_doc *session, const char *name)
{
	kshark_config_doc field = {};
	field.format = KS_CONFIG_JSON;
	return kshark_config_doc_get(session, name, &field) ? KS_JSON_CAST(field.conf_doc) : nullptr;
}

int restoredStreamId(json_object *savedStream, json_object *streams, const QVector<int> &loadedStreams)
{
	if (!json_object_is_type(savedStream, json_type_int) || !json_object_is_type(streams, json_type_array) ||
	    size_t(loadedStreams.size()) != json_object_array_length(streams))
		return -1;
	const auto wanted = json_object_get_int64(savedStream);
	if (wanted < 0)
		return -1;
	for (int index = 0; index < loadedStreams.size(); ++index) {
		auto *recording = json_object_array_get_idx(streams, index);
		auto *id = json_object_object_get(recording, "stream id");
		if (json_object_is_type(id, json_type_int) && json_object_get_int64(id) == wanted)
			return loadedStreams[index];
	}
	return -1;
}

int plotId(json_object *value)
{
	if (!json_object_is_type(value, json_type_int))
		return -1;
	const auto id = json_object_get_int64(value);
	return id >= 0 && id <= std::numeric_limits<int>::max() ? int(id) : -1;
}

QVector<int> loadPlots(json_object *stream, const char *key)
{
	QVector<int> plots;
	auto *saved = json_object_object_get(stream, key);
	if (json_object_is_type(saved, json_type_array))
		for (size_t index = 0; index < json_object_array_length(saved); ++index) {
			const int id = plotId(json_object_array_get_idx(saved, index));
			if (id >= 0)
				plots.append(id);
		}
	return plots;
}

json_object *savePlots(const QVector<int> &plots)
{
	auto *saved = json_object_new_array();
	for (const int id : plots)
		json_object_array_add(saved, json_object_new_int(id));
	return saved;
}

ssize_t findAnchor(json_object *anchor, const KsDataStore &data, int64_t rowHint = -1)
{
	EventAnchor values;
	if (data.size() <= 0 || !json_object_is_type(anchor, json_type_array) ||
	    json_object_array_length(anchor) != values.size())
		return -1;
	for (size_t index = 0; index < values.size(); ++index) {
		auto *value = json_object_array_get_idx(anchor, index);
		if (!json_object_is_type(value, json_type_int))
			return -1;
		values[index] = json_object_get_int64(value);
	}
	auto **rows = data.rows();
	if (rowHint >= 0 && rowHint < data.size() && eventAnchor(*rows[rowHint]) == values)
		return rowHint;
	const auto timestamp = values.front();
	auto **end = rows + data.size();
	auto **first = std::lower_bound(rows, end, timestamp, [](const kshark_entry *entry, int64_t ts) {
		return entry->ts < ts;
	});
	ssize_t found = -1;
	for (auto **row = first; row != end && (*row)->ts == timestamp; ++row) {
		if (eventAnchor(**row) != values)
			continue;
		if (found >= 0)
			return -1;
		found = row - rows;
	}
	return found;
}
}

/** Create a KsSession object. */
KsSession::KsSession()
{
	_config = kshark_session_config_new(KS_CONFIG_JSON);
}

void KsSession::saveExtensions(const QJsonObject &extensions)
{
	auto *document = KS_JSON_CAST(_config->conf_doc);
	if (extensions.isEmpty()) {
		json_object_object_del(document, "Extensions");
		return;
	}
	const auto serialized = QJsonDocument(extensions).toJson(QJsonDocument::Compact);
	if (auto *value = json_tokener_parse(serialized.constData()))
		json_object_object_add(document, "Extensions", value);
}

QJsonObject KsSession::loadExtensions() const
{
	auto *value = sessionField(_config, "Extensions");
	return json_object_is_type(value, json_type_object)
		? QJsonDocument::fromJson(json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN)).object()
		: QJsonObject();
}

/** Destroy a KsSession object. */
KsSession::~KsSession()
{
	kshark_free_config_doc(_config);
}

/** Import a user session from a Json file. */
bool KsSession::importFromFile(QString jfileName)
{
	kshark_config_doc *configTmp =
		kshark_open_config_file(jfileName.toStdString().c_str(),
					"kshark.config.session");

	if (configTmp) {
		kshark_free_config_doc(_config);
		_config = configTmp;
		return true;
	}

	return false;
}

void KsSession::swap(KsSession &other)
{
	std::swap(_config, other._config);
}

QString KsSession::prepareDataStreams(kshark_context *context, QVector<int> &streamIds) const
{
	auto *streams = sessionField(_config, KS_DSTREAMS_NAME);
	if (!json_object_is_type(streams, json_type_array) || json_object_array_length(streams) == 0)
		return QObject::tr("The session does not list any recordings.");

	kshark_config_doc userPlugins = {KS_CONFIG_JSON, nullptr};
	if (kshark_config_doc_get(_config, "User Plugins", &userPlugins) && !kshark_validate_plugin_files(&userPlugins))
		return QObject::tr("The session's user plugin list is invalid.");

	for (size_t index = 0; index < json_object_array_length(streams); ++index) {
		auto *stream = json_object_array_get_idx(streams, index);
		auto *recording = json_object_object_get(stream, "data");
		auto *path = json_object_object_get(recording, "file");
		auto *time = json_object_object_get(recording, "time");
		auto *buffer = json_object_object_get(recording, "name");
		if (!json_object_is_type(path, json_type_string) || !json_object_get_string_len(path) ||
		    !json_object_is_type(time, json_type_int) || !json_object_is_type(buffer, json_type_string))
			return QObject::tr("Recording reference %1 in the session is incomplete.").arg(index + 1);

		const char *filename = json_object_get_string(path);
		const auto displayPath = QString::fromUtf8(filename);
		struct stat info;
		if (stat(filename, &info) != 0) {
			if (errno == ENOENT || errno == ENOTDIR)
				return QObject::tr("Recording not found: %1").arg(displayPath);
			return QObject::tr("Cannot read recording: %1").arg(displayPath);
		}
		if (!S_ISREG(info.st_mode) || access(filename, R_OK) != 0)
			return QObject::tr("Cannot read recording: %1").arg(displayPath);
		if (info.st_mtime != json_object_get_int64(time))
			return QObject::tr("Recording changed since this session was saved: %1").arg(displayPath);

		kshark_config_doc config = {KS_CONFIG_JSON, stream};
		const int streamId = kshark_prepare_dstream(context, &config);
		if (streamId == -EINVAL)
			return QObject::tr("Invalid stream settings for recording: %1").arg(displayPath);
		if (streamId < 0) {
			const auto name = QString::fromUtf8(json_object_get_string(buffer));
			return name.isEmpty() ? QObject::tr("Cannot read recording: %1").arg(displayPath)
					      : QObject::tr("Cannot read buffer '%1' in recording: %2").arg(name, displayPath);
		}
		streamIds.append(streamId);
	}

	bool hasRecords = false;
	for (int stream = 0; stream <= context->stream_info.max_stream_id && !hasRecords; ++stream)
		if (auto *input = kshark_get_data_stream(context, stream))
			hasRecords = !kshark_is_tep(input) || kshark_tep_has_records(input);
	if (!hasRecords)
		return QObject::tr("The session's recordings contain no readable events.");

	return {};
}

/** Export the current user session from a Json file. */
void KsSession::exportToFile(QString jfileName)
{
	kshark_save_config_file(jfileName.toStdString().c_str(), _config);
}

/**
 * @brief Save the state of the visualization model.
 *
 * @param histo: Input location for the model descriptor.
 */
void KsSession::saveVisModel(kshark_trace_histo *histo)
{
	kshark_config_doc *model =
		kshark_export_model(histo, KS_CONFIG_JSON);

	kshark_config_doc_add(_config, "Model", model);
}

/**
 * @brief Load the state of the visualization model.
 *
 * @param model: Input location for the KsGraphModel object.
 */
void KsSession::loadVisModel(KsGraphModel *model)
{
	kshark_config_doc modelConf = {};
	modelConf.format = KS_CONFIG_JSON;

	if (!kshark_config_doc_get(_config, "Model", &modelConf))
		return;

	if (kshark_import_model(model->histo(), &modelConf) && model->histo()->data_size)
		model->update();
}

/** Save the trace data file. */
void KsSession::saveDataFile(QString fileName, QString dataSetName)
{
	kshark_config_doc *file =
		kshark_export_trace_file(fileName.toStdString().c_str(),
					 dataSetName.toStdString().c_str(),
					 KS_CONFIG_JSON);

	kshark_config_doc_add(_config, "Data", file);
}

/** Get the trace data file. */
QString KsSession::getDataFile(kshark_context *kshark_ctx)
{
	kshark_config_doc *file = kshark_config_alloc(KS_CONFIG_JSON);
	int sd;

	if (!kshark_config_doc_get(_config, "Data", file))
		return QString();

	sd = kshark_import_trace_file(kshark_ctx, file);
	if (sd)
		return QString(kshark_ctx->stream[sd]->file);

	return QString();
}

/**
 * @brief Save the configuration information for all load Data streams.
 *
 * @param kshark_ctx: Input location for context pointer.
 */
void KsSession::saveDataStreams(kshark_context *kshark_ctx)
{
	kshark_export_all_dstreams(kshark_ctx, &_config);
}

/**
 * @brief Activate saved processing plugins and read entries from prepared streams.
 *
 * @param context: Active context containing the prepared streams.
 * @param data:  Input location for KsDataStore object;
 * @param streamIds: Stream IDs in the order of the session document.
 */
bool KsSession::loadDataStreams(kshark_context *context, KsDataStore *data, const QVector<int> &streamIds)
{
	auto *streams = sessionField(_config, KS_DSTREAMS_NAME);
	for (int index = 0; index < streamIds.size(); ++index) {
		auto *entry = json_object_array_get_idx(streams, index);
		kshark_config_doc plugins = {KS_CONFIG_JSON, json_object_object_get(entry, "plugins")};
		kshark_import_stream_plugins(context, context->stream[streamIds[index]], &plugins);
	}
	const auto size = kshark_load_all_entries(context, data->rows_r());
	if (size <= 0) {
		data->clear();
		return false;
	}

	data->setSize(size);
	data->registerCPUCollections();
	return true;
}

/**
 * @brief Save the state of the table.
 *
 * @param view: Input location for the KsTraceViewer widget.
 */
void KsSession::saveTable(const KsTraceViewer &view) {
	kshark_config_doc *topRow = kshark_config_alloc(KS_CONFIG_JSON);
	int64_t r = view.getTopRow();

	topRow->conf_doc = json_object_new_int64(r);
	kshark_config_doc_add(_config, "ViewTop", topRow);

	const auto position = view.readingPosition();
	const auto filters = view.localFilters();
	auto *settings = kshark_config_alloc(KS_CONFIG_JSON);
	auto *events = json_object_new_object();
	settings->conf_doc = events;
	json_object_object_add(events, "top", saveAnchor(position.top));
	json_object_object_add(events, "selected", saveAnchor(position.selected));
	json_object_object_add(events, "horizontal", json_object_new_int(position.horizontal));
	if (position.clippedPixels > 0)
		json_object_object_add(events, "topClippedPixels", json_object_new_int(position.clippedPixels));
	if (position.wideHorizontal >= 0)
		json_object_object_add(events, "wideHorizontal", json_object_new_int(position.wideHorizontal));
	const auto options = view.browseOptions();
	json_object_object_add(events, "followTimeline", json_object_new_boolean(options.followTimeline));
	auto *find = json_object_new_object();
	json_object_object_add(find, "open", json_object_new_boolean(options.searchOpen));
	json_object_object_add(find, "column", json_object_new_string(options.searchColumn.toUtf8().constData()));
	json_object_object_add(find, "matchMode", json_object_new_int(options.matchMode));
	json_object_object_add(events, "find", find);
	json_object_object_add(events, "cpu", json_object_new_int(filters.first));
	if (view.streamFilter() >= 0)
		json_object_object_add(events, "stream", json_object_new_int(view.streamFilter()));
	const auto eventTypes = view.eventTypeFilters();
	if (eventTypes.size() <= 1)
		json_object_object_add(events, "type", json_object_new_string(filters.second.toUtf8().constData()));
	else {
		auto *types = json_object_new_array();
		for (const auto &name : eventTypes)
			json_object_array_add(types, json_object_new_string(name.toUtf8().constData()));
		json_object_object_add(events, "types", types);
	}
	if (const auto taskFilter = view.taskFilter()) {
		auto *task = json_object_new_object();
		json_object_object_add(task, "stream", json_object_new_int(taskFilter->first));
		json_object_object_add(task, "pid", json_object_new_int(taskFilter->second));
		json_object_object_add(events, "task", task);
	}
	if (const auto captured = view.capturedTimeFilter()) {
		auto *time = json_object_new_object();
		using Source = KsTraceViewer::CapturedTime::Source;
		const char *source = "timeline";
		switch (captured->source) {
		case Source::Timeline: break;
		case Source::VisibleTimeline: source = "visible-timeline"; break;
		case Source::Markers: source = "markers"; break;
		case Source::Slice: source = "slice"; break;
		case Source::Analysis: source = "analysis"; break;
		case Source::Custom: source = "custom"; break;
		case Source::TrackColumn: source = "track-column"; break;
		}
		json_object_object_add(time, "source", json_object_new_string(source));
		json_object_object_add(time, "first", json_object_new_int64(captured->range.first));
		json_object_object_add(time, "last", json_object_new_int64(captured->range.second));
		if (captured->clock) {
			auto *clock = json_object_new_object();
			json_object_object_add(clock, "stream", json_object_new_int(captured->clock->stream));
			json_object_object_add(clock, "offset", json_object_new_int64(captured->clock->offset));
			json_object_object_add(time, "clock", clock);
		}
		if (captured->task) {
			auto *task = json_object_new_object();
			json_object_object_add(task, "stream", json_object_new_int(captured->task->first));
			json_object_object_add(task, "pid", json_object_new_int(captured->task->second));
			json_object_object_add(time, "task", task);
		}
		json_object_object_add(events, "time", time);
	}
	kshark_config_doc_add(_config, "EventsView", settings);
}

KsSession::TableFilters KsSession::tableFilters(const QVector<int> &loadedStreams) const
{
	TableFilters filters;
	auto *events = sessionField(_config, "EventsView");
	if (!json_object_is_type(events, json_type_object))
		return filters;
	auto *cpu = json_object_object_get(events, "cpu");
	auto *type = json_object_object_get(events, "type");
	if (json_object_is_type(cpu, json_type_int))
		filters.cpu = json_object_get_int(cpu);
	if (json_object_is_type(type, json_type_string))
		filters.eventType = QString::fromUtf8(json_object_get_string(type));
	if (auto *types = json_object_object_get(events, "types"); json_object_is_type(types, json_type_array)) {
		QStringList names;
		const auto length = json_object_array_length(types);
		for (size_t index = 0; index < length; ++index) {
			auto *name = json_object_array_get_idx(types, index);
			if (json_object_is_type(name, json_type_string))
				names.append(QString::fromUtf8(json_object_get_string(name)));
		}
		filters.eventType = names.join(QLatin1Char('\n'));
	}
	auto *streams = sessionField(_config, KS_DSTREAMS_NAME);
	filters.stream = restoredStreamId(json_object_object_get(events, "stream"), streams, loadedStreams);
	if (auto *task = json_object_object_get(events, "task"); json_object_is_type(task, json_type_object)) {
		const int taskStream = restoredStreamId(json_object_object_get(task, "stream"), streams, loadedStreams);
		auto *savedPid = json_object_object_get(task, "pid");
		const auto pid = json_object_get_int64(savedPid);
		if (taskStream >= 0 && json_object_is_type(savedPid, json_type_int) && pid >= 0 && pid <= std::numeric_limits<int>::max())
			filters.task = qMakePair(taskStream, int(pid));
	}
	auto *time = json_object_object_get(events, "time");
	auto *source = json_object_object_get(time, "source");
	auto *first = json_object_object_get(time, "first");
	auto *last = json_object_object_get(time, "last");
	if (!json_object_is_type(source, json_type_string) ||
	    !json_object_is_type(first, json_type_int) || !json_object_is_type(last, json_type_int))
		return filters;
	const auto name = QByteArray::fromRawData(json_object_get_string(source), json_object_get_string_len(source));
	const auto start = json_object_get_int64(first), end = json_object_get_int64(last);
	using Source = KsTraceViewer::CapturedTime::Source;
	if (start <= end) {
		if (name == "timeline")
			filters.time = KsTraceViewer::CapturedTime{Source::Timeline, {start, end}};
		else if (name == "visible-timeline")
			filters.time = KsTraceViewer::CapturedTime{Source::VisibleTimeline, {start, end}};
		else if (name == "markers")
			filters.time = KsTraceViewer::CapturedTime{Source::Markers, {start, end}};
		else if (name == "slice" || name == "track-column") {
			const auto source = name == "slice" ? Source::Slice : Source::TrackColumn;
			filters.time = KsTraceViewer::CapturedTime{source, {start, end}};
			auto *task = json_object_object_get(time, "task");
			if (json_object_is_type(task, json_type_object)) {
				const int stream = restoredStreamId(json_object_object_get(task, "stream"), streams, loadedStreams);
				auto *savedPid = json_object_object_get(task, "pid");
				const auto pid = json_object_get_int64(savedPid);
				const auto minPid = source == Source::TrackColumn ? 0 : 1;
				if (stream >= 0 && json_object_is_type(savedPid, json_type_int) && pid >= minPid && pid <= std::numeric_limits<int>::max())
					filters.time->task = qMakePair(stream, int(pid));
			}
		} else if (name == "analysis")
			filters.time = KsTraceViewer::CapturedTime{Source::Analysis, {start, end}};
		else if (name == "custom")
			filters.time = KsTraceViewer::CapturedTime{Source::Custom, {start, end}};
	}
	if (filters.time && (filters.time->source == Source::Timeline || filters.time->source == Source::Slice ||
			     filters.time->source == Source::TrackColumn || filters.time->source == Source::Analysis)) {
		auto *clock = json_object_object_get(time, "clock");
		if (json_object_is_type(clock, json_type_object)) {
			const int stream = restoredStreamId(json_object_object_get(clock, "stream"), streams, loadedStreams);
			auto *offset = json_object_object_get(clock, "offset");
			if (stream >= 0 && json_object_is_type(offset, json_type_int))
				filters.time->clock = KsTraceViewer::CapturedTime::Clock{stream, json_object_get_int64(offset)};
		}
	}
	return filters;
}

/** Load the reading position after the table has applied its filters. */
void KsSession::loadTable(KsTraceViewer *view, const KsDataStore &data) {
	auto *events = sessionField(_config, "EventsView");
	KsTraceViewer::BrowseOptions options;
	if (json_object_is_type(events, json_type_object)) {
		auto *follow = json_object_object_get(events, "followTimeline");
		if (json_object_is_type(follow, json_type_boolean))
			options.followTimeline = json_object_get_boolean(follow);
		auto *find = json_object_object_get(events, "find");
		if (json_object_is_type(find, json_type_object)) {
			auto *open = json_object_object_get(find, "open");
			auto *column = json_object_object_get(find, "column");
			auto *matchMode = json_object_object_get(find, "matchMode");
			if (json_object_is_type(open, json_type_boolean))
				options.searchOpen = json_object_get_boolean(open);
			if (json_object_is_type(column, json_type_string))
				options.searchColumn = QString::fromUtf8(json_object_get_string(column), json_object_get_string_len(column));
			if (json_object_is_type(matchMode, json_type_int))
				options.matchMode = json_object_get_int(matchMode);
		}
	}
	view->restoreBrowseOptions(options);
	if (!json_object_is_type(events, json_type_object)) {
		auto *legacyTop = sessionField(_config, "ViewTop");
		if (json_object_is_type(legacyTop, json_type_int)) {
			const auto row = json_object_get_int64(legacyTop);
			if (row >= 0 && row < data.size())
				view->setTopRow(row);
		}
		return;
	}

	view->clearSelection();
	auto *clipped = json_object_object_get(events, "topClippedPixels");
	auto *wideHorizontal = json_object_object_get(events, "wideHorizontal");
	view->restoreReadingPosition(findAnchor(json_object_object_get(events, "selected"), data),
				    findAnchor(json_object_object_get(events, "top"), data),
				    json_object_get_int(json_object_object_get(events, "horizontal")),
				    json_object_is_type(clipped, json_type_int) ? json_object_get_int(clipped) : 0,
				    json_object_is_type(wideHorizontal, json_type_int) ? json_object_get_int(wideHorizontal) : -1);
}

/**
 * @brief Save the KernelShark Main window size.
 *
 * @param window: Input location for the KsMainWindow widget.
 */
void KsSession::saveMainWindowSize(const QMainWindow &window)
{
	kshark_config_doc *windowConf = kshark_config_alloc(KS_CONFIG_JSON);
	int width = window.width(), height = window.height();
	json_object *jwindow;

	if (window.isFullScreen()) {
		jwindow = json_object_new_string("FullScreen");
	} else {
		jwindow = json_object_new_array();
		json_object_array_put_idx(jwindow, 0, json_object_new_int(width));
		json_object_array_put_idx(jwindow, 1, json_object_new_int(height));
	}

	windowConf->conf_doc = jwindow;
	kshark_config_doc_add(_config, "MainWindow", windowConf);
}

/**
 * @brief Load the KernelShark Main window size.
 *
 * @param window: Input location for the KsMainWindow widget.
 */
void KsSession::loadMainWindowSize(KsMainWindow *window)
{
	kshark_config_doc *windowConf = kshark_config_alloc(KS_CONFIG_JSON);
	json_object *jwindow, *jwidth, *jheight;
	int width, height;

	if (!kshark_config_doc_get(_config, "MainWindow", windowConf))
		return;

	if (_config->format == KS_CONFIG_JSON) {
		jwindow = KS_JSON_CAST(windowConf->conf_doc);
		if (json_object_get_type(jwindow) == json_type_string &&
		    QString(json_object_get_string(jwindow)) == "FullScreen") {
			window->setFullScreenMode(true);
			return;
		}

		jwidth = json_object_array_get_idx(jwindow, 0);
		jheight = json_object_array_get_idx(jwindow, 1);

		width = json_object_get_int(jwidth);
		height = json_object_get_int(jheight);

		window->setFullScreenMode(false);
		window->resize(width, height);
	}
}

/**
 * @brief Save the preferred size ratio of the Main window splitter.
 *
 * @param sizes: Relative heights of the timeline and details.
 */
void KsSession::saveSplitterSize(const QList<int> &sizes)
{
	kshark_config_doc *spl = kshark_config_alloc(KS_CONFIG_JSON);
	json_object *jspl = json_object_new_array();

	json_object_array_put_idx(jspl, 0, json_object_new_int(sizes[0]));
	json_object_array_put_idx(jspl, 1, json_object_new_int(sizes[1]));

	spl->conf_doc = jspl;
	kshark_config_doc_add(_config, "Splitter", spl);
}

/**
 * @brief Load the preferred size ratio of the Main window splitter.
 *
 * @returns Relative heights, or an empty list if not set or invalid.
 */
QList<int> KsSession::loadSplitterSize() const
{
	auto *sizes = sessionField(_config, "Splitter");
	if (!json_object_is_type(sizes, json_type_array) || json_object_array_length(sizes) != 2)
		return {};

	auto *timeline = json_object_array_get_idx(sizes, 0);
	auto *details = json_object_array_get_idx(sizes, 1);
	if (!json_object_is_type(timeline, json_type_int) || !json_object_is_type(details, json_type_int))
		return {};
	const int timelineSize = json_object_get_int(timeline), detailsSize = json_object_get_int(details);
	if (timelineSize < 0 || detailsSize < 0 || (timelineSize == 0 && detailsSize == 0))
		return {};

	return {timelineSize, detailsSize};
}

/** @brief Save the Color scheme used. */
void KsSession::saveColorScheme() {
	kshark_config_doc *colSch = kshark_config_alloc(KS_CONFIG_JSON);
	double s = KsPlot::Color::rainbowFrequency();

	colSch->conf_doc = json_object_new_double(s);
	kshark_config_doc_add(_config, "ColorScheme", colSch);
}

/** @brief Get the Color scheme used. */
float KsSession::getColorScheme() {
	kshark_config_doc *colSch = kshark_config_alloc(KS_CONFIG_JSON);

	/* Default color scheme. */
	float s = 0.75;

	if (!kshark_config_doc_get(_config, "ColorScheme", colSch))
		return s;

	if (_config->format == KS_CONFIG_JSON)
		s = json_object_get_double(KS_JSON_CAST(colSch->conf_doc));

	return s;
}

/**
 * @brief Save the list of the graphs plotted.
 *
 * @param kshark_ctx: Input location for context pointer.
 * @param graphs: Input location for the KsTraceGraph widget..
 */
void KsSession::saveGraphs(kshark_context *kshark_ctx,
			   KsTraceGraph &graphs)
{
	auto *graph = graphs.glPtr();
	auto *streams = sessionField(_config, KS_DSTREAMS_NAME);
	auto *root = KS_JSON_CAST(_config->conf_doc);
	json_object_object_del(root, "PinnedTracks");
	const auto savePin = [](const KsGLWidget::PinnedTrack &pin) {
		auto *saved = json_object_new_object();
		const bool cpu = pin.track.cpu >= 0;
		json_object_object_add(saved, cpu ? "cpu" : "task", json_object_new_int(cpu ? pin.track.cpu : pin.track.pid));
		if (pin.temporary)
			json_object_object_add(saved, "temporary", json_object_new_boolean(true));
		return saved;
	};
	if (json_object_is_type(streams, json_type_array)) {
		for (size_t index = 0; index < json_object_array_length(streams); ++index) {
			auto *stream = json_object_array_get_idx(streams, index);
			const int streamId = plotId(json_object_object_get(stream, "stream id"));
			if (!kshark_get_data_stream(kshark_ctx, streamId))
				continue;
			const auto plots = graph->_streamPlots.value(streamId);
			json_object_object_add(stream, "CPUPlots", savePlots(plots._cpuList));
			json_object_object_add(stream, "TaskPlots", savePlots(plots._taskList));
			if (graph->pinnedTrackCount() == 1 && streamId == graph->_pins.first().track.stream)
				json_object_object_add(stream, "PinnedTrack", savePin(graph->_pins.first()));
			else
				json_object_object_del(stream, "PinnedTrack");
		}
		if (graph->pinnedTrackCount() > 1) {
			auto *pinned = json_object_new_array();
			for (const auto &pin : qAsConst(graph->_pins)) {
				auto *saved = savePin(pin);
				json_object_object_add(saved, "stream id", json_object_new_int(pin.track.stream));
				json_object_array_add(pinned, saved);
			}
			json_object_object_add(root, "PinnedTracks", pinned);
		}
	}

	_saveComboPlots(graph);
	json_object_object_add(root, "CpuTracksExpanded", json_object_new_boolean(graph->cpuTracksExpanded()));
}

/**
 * @brief Restore plot lists before binding the recording to the graph.
 *
 * @param kshark_ctx: Input location for context pointer.
 * @param graph: Input location for the reset KsGLWidget.
 * @param loadedStreams: New stream IDs in the order of the saved recordings.
 */
void KsSession::prepareGraphs(kshark_context *kshark_ctx, KsGLWidget *graph, const QVector<int> &loadedStreams)
{
	graph->clearPinnedTrack();
	auto *streams = sessionField(_config, KS_DSTREAMS_NAME);
	if (json_object_is_type(streams, json_type_array) && size_t(loadedStreams.size()) == json_object_array_length(streams)) {
		for (int index = 0; index < loadedStreams.size(); ++index) {
			const int streamId = loadedStreams[index];
			auto *saved = json_object_array_get_idx(streams, index);
			auto *stream = kshark_get_data_stream(kshark_ctx, streamId);
			if (!stream)
				continue;
			auto &plots = graph->_streamPlots[streamId];
			plots._cpuList = loadPlots(saved, "CPUPlots");
			plots._taskList = loadPlots(saved, "TaskPlots");
		}

		const auto restorePin = [&](int streamId, json_object *pin) {
			if (!json_object_is_type(pin, json_type_object) || streamId < 0)
				return false;
			auto *stream = kshark_get_data_stream(kshark_ctx, streamId);
			const auto plots = graph->_streamPlots.constFind(streamId);
			if (!stream || plots == graph->_streamPlots.cend())
				return false;
			auto *cpuField = json_object_object_get(pin, "cpu");
			auto *taskField = json_object_object_get(pin, "task");
			const int cpu = plotId(cpuField), pid = plotId(taskField);
			auto *temporaryField = json_object_object_get(pin, "temporary");
			const bool temporary = json_object_is_type(temporaryField, json_type_boolean) && json_object_get_boolean(temporaryField);
			const bool validCpu = !taskField && cpu >= 0 && cpu < stream->n_cpus && plots->_cpuList.contains(cpu);
			const bool validTask = !cpuField && pid >= 0 && stream->tasks && kshark_hash_id_find(stream->tasks, pid) &&
					       (plots->_taskList.contains(pid) || (pid > 0 && temporary));
			return (validCpu || validTask) && graph->_setPinnedTrack(streamId, cpu, pid, validTask && temporary);
		};
		auto *pinned = sessionField(_config, "PinnedTracks");
		if (json_object_is_type(pinned, json_type_array)) {
			for (size_t index = 0; index < json_object_array_length(pinned) && graph->pinnedTrackCount() < KsGLWidget::MaxPinnedTracks; ++index) {
				auto *pin = json_object_array_get_idx(pinned, index);
				const int streamId = restoredStreamId(json_object_object_get(pin, "stream id"), streams, loadedStreams);
				restorePin(streamId, pin);
			}
		} else if (!pinned) {
			for (int index = 0; index < loadedStreams.size(); ++index) {
				auto *saved = json_object_array_get_idx(streams, index);
				if (restorePin(loadedStreams[index], json_object_object_get(saved, "PinnedTrack")) && graph->pinnedTrackCount() > 1) {
					graph->clearPinnedTrack();
					break;
				}
			}
		}
	}
	graph->_comboPlots = _getComboPlots();
	auto *expanded = sessionField(_config, "CpuTracksExpanded");
	if (json_object_is_type(expanded, json_type_boolean))
		graph->setCpuTracksExpanded(json_object_get_boolean(expanded), 0);
}

void KsSession::_saveComboPlots(KsGLWidget *glw)
{
	kshark_config_doc *combos = kshark_config_alloc(KS_CONFIG_JSON);
	json_object *jcombos, *jplots, *jplt;
	int var;

	jcombos = json_object_new_array();
	for (auto const &c: glw->_comboPlots) {
		jplots = json_object_new_array();
		for (auto const &p: c) {
			jplt = json_object_new_array();
			var = p._streamId;
			json_object_array_put_idx(jplt, 0,
						  json_object_new_int(var));

			var = p._type;
			json_object_array_put_idx(jplt, 1,
						  json_object_new_int(var));

			var = p._id;
			json_object_array_put_idx(jplt, 2,
						  json_object_new_int(var));

			json_object_array_add(jplots, jplt);
		}

		json_object_array_add(jcombos, jplots);
	}

	combos->conf_doc = jcombos;
	kshark_config_doc_add(_config, "ComboPlots", combos);
}

QVector<KsComboPlot> KsSession::_getComboPlots() const
{
	auto *combos = sessionField(_config, "ComboPlots");
	if (!json_object_is_type(combos, json_type_array))
		return {};
	QVector<KsComboPlot> result;
	for (size_t index = 0; index < json_object_array_length(combos); ++index) {
		auto *plots = json_object_array_get_idx(combos, index);
		if (!json_object_is_type(plots, json_type_array))
			return {};
		KsComboPlot combo;
		for (size_t position = 0; position < json_object_array_length(plots); ++position) {
			auto *plot = json_object_array_get_idx(plots, position);
			if (!json_object_is_type(plot, json_type_array) || json_object_array_length(plot) != 3)
				return {};
			combo.append(KsPlotEntry{json_object_get_int(json_object_array_get_idx(plot, 0)),
						json_object_get_int(json_object_array_get_idx(plot, 1)),
						json_object_get_int(json_object_array_get_idx(plot, 2)), nullptr});
		}
		if (!combo.isEmpty())
			result.append(std::move(combo));
	}
	return result;
}

/**
 * @brief Save the state of the Dual marker.
 *
 * @param dm: Input location for the KsDualMarkerSM object.
 */
void KsSession::saveDualMarker(KsDualMarkerSM *dm, const KsDataStore *data)
{
	kshark_config_doc *markers =
		kshark_config_new("kshark.config.markers", KS_CONFIG_JSON);
	json_object *jd_mark = KS_JSON_CAST(markers->conf_doc);

	auto save_mark = [jd_mark, data] (const KsGraphMark *mark, const char *name)
	{
		json_object *jmark = json_object_new_object();

		if (mark->_isSet) {
			json_object_object_add(jmark, "isSet",
					       json_object_new_boolean(true));

			json_object_object_add(jmark, "row",
					       json_object_new_int64(mark->_pos));
			if (data && mark->_pos >= 0 && mark->_pos < data->size())
				json_object_object_add(jmark, "anchor", saveAnchor(data->rows()[mark->_pos]));
		} else {
			json_object_object_add(jmark, "isSet",
					       json_object_new_boolean(false));
		}

		json_object_object_add(jd_mark, name, jmark);
	};

	save_mark(&dm->markerA(), "markA");
	save_mark(&dm->markerB(), "markB");

	if (dm->getState() == DualMarkerState::A)
		json_object_object_add(jd_mark, "Active",
				       json_object_new_string("A"));
	else
		json_object_object_add(jd_mark, "Active",
				       json_object_new_string("B"));

	kshark_config_doc_add(_config, "Markers", markers);
}

/**
 * @brief Load the state of the Dual marker.
 *
 * @param dm: Input location for the KsDualMarkerSM object.
 * @param graphs: Input location for the KsTraceGraph widget.
 */
void KsSession::loadDualMarker(KsDualMarkerSM *dm, KsTraceGraph *graphs, const KsDataStore &data)
{
	dm->reset();
	kshark_config_doc markers = {};
	markers.format = KS_CONFIG_JSON;
	if (!kshark_config_doc_get(_config, "Markers", &markers) ||
	    !kshark_type_check(&markers, "kshark.config.markers"))
		return;
	auto *saved = KS_JSON_CAST(markers.conf_doc);
	auto *histo = graphs->glPtr()->model()->histo();
	const auto loadMark = [&](KsGraphMark &mark, const char *name) {
		auto *object = json_object_object_get(saved, name);
		if (!json_object_get_boolean(json_object_object_get(object, "isSet")))
			return;
		auto *row = json_object_object_get(object, "row");
		const auto hint = json_object_is_type(row, json_type_int) ? json_object_get_int64(row) : -1;
		json_object *anchor = nullptr;
		const auto pos = json_object_object_get_ex(object, "anchor", &anchor) ? findAnchor(anchor, data, hint) : hint;
		if (pos >= 0 && pos < data.size())
			mark.set(data, histo, pos, data.rows()[pos]->stream_id);
	};
	loadMark(dm->markerA(), "markA");
	loadMark(dm->markerB(), "markB");
	const auto state = json_object_get_string(json_object_object_get(saved, "Active"));
	dm->setState(state && strcmp(state, "B") == 0 ? DualMarkerState::B : DualMarkerState::A);
	if (dm->activeMarker()._isSet)
		emit graphs->glPtr()->updateView(dm->activeMarker()._pos, true);
}

/**
 * @brief Save the configuration of the plugins.
 *
 * @param pm: Input location for the KsPluginManager object.
 */
void KsSession::saveUserPlugins(const KsPluginManager &pm)
{
	kshark_config_doc *plugins =
		kshark_config_new("kshark.config.plugins", KS_CONFIG_JSON);
	json_object *jplugins = KS_JSON_CAST(plugins->conf_doc);
	json_object *jplg, *jlist = json_object_new_array();

	for (auto const p: pm.getUserPlugins()) {
		kshark_config_doc *lib =
			kshark_export_plugin_file(p, KS_CONFIG_JSON);
		jplg = KS_JSON_CAST(lib->conf_doc);
		json_object_array_add(jlist, jplg);
		free(lib);
	}

	json_object_object_add(jplugins, "obj. files", jlist);
	kshark_config_doc_add(_config, "User Plugins", plugins);
}

/**
 * @brief Load the configuration of the plugins.
 *
 * @param kshark_ctx: Input location for context pointer.
 * @param pm: Input location for the KsPluginManager object.
 */
void KsSession::loadUserPlugins(kshark_context *kshark_ctx, KsPluginManager *pm)
{
	kshark_config_doc plugins = {KS_CONFIG_JSON, nullptr};
	kshark_plugin_list *list, **last;

	if (!kshark_config_doc_get(_config, "User Plugins", &plugins))
		return;

	/* Get the list of already loaded plugins. */
	list = kshark_ctx->plugins;

	kshark_import_all_plugins(kshark_ctx, &plugins);

	/* Loop until the beginning of the old list. */
	for (last = &kshark_ctx->plugins; *last != list; last = &(*last)->next)
		pm->addUserPluginToList(*last);
}
