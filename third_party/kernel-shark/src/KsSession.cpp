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
	kshark_config_doc *modelConf = kshark_config_alloc(KS_CONFIG_JSON);

	if (!kshark_config_doc_get(_config, "Model", modelConf))
		return;

	kshark_import_model(model->histo(), modelConf);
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
	json_object_object_add(events, "cpu", json_object_new_int(filters.first));
	json_object_object_add(events, "type", json_object_new_string(filters.second.toUtf8().constData()));
	kshark_config_doc_add(_config, "EventsView", settings);
}

QPair<int, QString> KsSession::tableFilters() const
{
	auto *events = sessionField(_config, "EventsView");
	if (!json_object_is_type(events, json_type_object))
		return {-1, {}};
	auto *cpu = json_object_object_get(events, "cpu");
	auto *type = json_object_object_get(events, "type");
	return {json_object_is_type(cpu, json_type_int) ? json_object_get_int(cpu) : -1,
		json_object_is_type(type, json_type_string) ? QString::fromUtf8(json_object_get_string(type)) : QString()};
}

/** Load the reading position after the table has applied its filters. */
void KsSession::loadTable(KsTraceViewer *view, const KsDataStore &data) {
	auto *events = sessionField(_config, "EventsView");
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
	view->restoreReadingPosition(findAnchor(json_object_object_get(events, "selected"), data),
				    findAnchor(json_object_object_get(events, "top"), data),
				    json_object_get_int(json_object_object_get(events, "horizontal")));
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
 * @brief Save the state of the Main window spliter.
 *
 * @param splitter: Input location for the splitter widget.
 */
void KsSession::saveSplitterSize(const QSplitter &splitter)
{
	kshark_config_doc *spl = kshark_config_alloc(KS_CONFIG_JSON);
	json_object *jspl = json_object_new_array();
	QList<int> sizes = splitter.sizes();

	json_object_array_put_idx(jspl, 0, json_object_new_int(sizes[0]));
	json_object_array_put_idx(jspl, 1, json_object_new_int(sizes[1]));

	spl->conf_doc = jspl;
	kshark_config_doc_add(_config, "Splitter", spl);
}

/**
 * @brief Load the state of the Main window spliter.
 *
 * @param splitter: Input location for the splitter widget.
 */
void KsSession::loadSplitterSize(QSplitter *splitter)
{
	kshark_config_doc *spl = kshark_config_alloc(KS_CONFIG_JSON);
	json_object *jspl, *jgraphsize, *jviewsize;
	int graphSize(1), viewSize(1);
	QList<int> sizes;

	if (!kshark_config_doc_get(_config, "Splitter", spl))
		return;

	if (_config->format == KS_CONFIG_JSON) {
		jspl = KS_JSON_CAST(spl->conf_doc);
		jgraphsize = json_object_array_get_idx(jspl, 0);
		jviewsize = json_object_array_get_idx(jspl, 1);

		graphSize = json_object_get_int(jgraphsize);
		viewSize = json_object_get_int(jviewsize);

		if (graphSize == 0 && viewSize == 0) {
			/* 0/0 spliter ratio is undefined. Make it 1/1. */
			viewSize = graphSize = 1;
		}
	}

	sizes << graphSize << viewSize;
	splitter->setSizes(sizes);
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
	QVector<int> streamIds = KsUtils::getStreamIdList(kshark_ctx);
	for (auto const &sd: streamIds) {
		_saveCPUPlots(sd, graphs.glPtr());
		_saveTaskPlots(sd, graphs.glPtr());
	}

	_saveComboPlots(graphs.glPtr());
	json_object_object_add(KS_JSON_CAST(_config->conf_doc), "CpuTracksExpanded",
			       json_object_new_boolean(graphs.glPtr()->cpuTracksExpanded()));
}

/**
 * @brief Restore plot lists before binding the recording to the graph.
 *
 * @param kshark_ctx: Input location for context pointer.
 * @param graph: Input location for the reset KsGLWidget.
 */
void KsSession::prepareGraphs(kshark_context *kshark_ctx, KsGLWidget *graph)
{
	const auto streamIds = KsUtils::getStreamIdList(kshark_ctx);
	for (auto const &sd: streamIds) {
		auto &plots = graph->_streamPlots[sd];
		plots._cpuList = _getCPUPlots(sd);
		plots._taskList = _getTaskPlots(sd);
	}
	graph->_comboPlots = _getComboPlots();
	auto *expanded = sessionField(_config, "CpuTracksExpanded");
	if (json_object_is_type(expanded, json_type_boolean))
		graph->setCpuTracksExpanded(json_object_get_boolean(expanded), 0);
}

void KsSession::_savePlots(int sd, KsGLWidget *glw, bool cpu)
{
	kshark_config_doc *streamsConf = kshark_config_alloc(KS_CONFIG_JSON);
	json_object *jallStreams, *jstream, *jstreamId, *jplots;
	QVector<int> plotIds;
	int nStreams;

	if (cpu) {
		plotIds = glw->_streamPlots[sd]._cpuList;
	} else {
		plotIds = glw->_streamPlots[sd]._taskList;
	}

	if (!kshark_config_doc_get(_config, "data streams", streamsConf) ||
	    streamsConf->format != KS_CONFIG_JSON)
		return;

	jallStreams = KS_JSON_CAST(streamsConf->conf_doc);
	if (json_object_get_type(jallStreams) != json_type_array)
		return;

	nStreams = json_object_array_length(jallStreams);
	for (int i = 0; i < nStreams; ++i) {
		jstream = json_object_array_get_idx(jallStreams, i);
		if (json_object_object_get_ex(jstream, "stream id", &jstreamId) &&
		    json_object_get_int(jstreamId) == sd)
			break;

		jstream = nullptr;
	}

	free(streamsConf);
	if (!jstream)
		return;

	jplots = json_object_new_array();
	for (int i = 0; i < plotIds.count(); ++i) {
		json_object *jcpu = json_object_new_int(plotIds[i]);
		json_object_array_put_idx(jplots, i, jcpu);
	}

	if (cpu)
		json_object_object_add(jstream, "CPUPlots", jplots);
	else
		json_object_object_add(jstream, "TaskPlots", jplots);
}

void KsSession::_saveCPUPlots(int sd, KsGLWidget *glw)
{
	_savePlots(sd, glw, true);
}

void KsSession::_saveTaskPlots(int sd, KsGLWidget *glw)
{
	_savePlots(sd, glw, false);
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

QVector<int> KsSession::_getPlots(int sd, bool cpu)
{
	kshark_config_doc *streamsConf = kshark_config_alloc(KS_CONFIG_JSON);
	json_object *jallStreams, *jstream, *jstreamId, *jplots;
	int nStreams, nPlots, id;
	const char *plotKey;
	QVector<int> plots;

	if (!kshark_config_doc_get(_config, "data streams", streamsConf) ||
	    streamsConf->format != KS_CONFIG_JSON)
		return plots;

	jallStreams = KS_JSON_CAST(streamsConf->conf_doc);
	if (json_object_get_type(jallStreams) != json_type_array)
		return plots;

	nStreams = json_object_array_length(jallStreams);
	for (int i = 0; i < nStreams; ++i) {
		jstream = json_object_array_get_idx(jallStreams, i);
		if (json_object_object_get_ex(jstream, "stream id", &jstreamId) &&
		    json_object_get_int(jstreamId) == sd)
			break;

		jstream = nullptr;
	}

	if (!jstream)
		return plots;

	if (cpu)
		plotKey = "CPUPlots";
	else
		plotKey = "TaskPlots";

	if (!json_object_object_get_ex(jstream, plotKey, &jplots) ||
	    json_object_get_type(jplots) != json_type_array)
		return plots;

	nPlots = json_object_array_length(jplots);
	for (int i = 0; i < nPlots; ++i) {
		id = json_object_get_int(json_object_array_get_idx(jplots, i));
		plots.append(id);
	}

	return plots;
}

QVector<int> KsSession::_getCPUPlots(int sd)
{
	return _getPlots(sd, true);
}

QVector<int> KsSession::_getTaskPlots(int sd)
{
	return _getPlots(sd, false);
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
