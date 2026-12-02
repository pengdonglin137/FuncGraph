// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2018 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsQuickContextMenu.cpp
 *  @brief   Quick Context Menus for KernelShark.
 */

#include <cstdlib>

#include "KsQuickContextMenu.hpp"
#include "KsTraceGraph.hpp"

/**
 * @brief Create KsQuickMarkerMenu.
 *
 * @param dm: The State machine of the Dual marker.
 * @param parent: The parent of this widget.
 */
KsQuickMarkerMenu::KsQuickMarkerMenu(KsDualMarkerSM *dm, QWidget *parent)
: QMenu("Context Menu", parent),
  _dm(dm),
  _deselectAction(this)
{
	if (dm->activeMarker()._isSet) {
		addSection("Marker menu");
		_deselectAction.setText("Deselect");
		_deselectAction.setShortcut(tr("Ctrl+D"));
		_deselectAction.setStatusTip(tr("Deselect marker"));

		connect(&_deselectAction,	&QAction::triggered,
			this,			&KsQuickMarkerMenu::deselect);

		addAction(&_deselectAction);
	}
}

/**
 * @brief Create KsQuickContextMenu.
 *
 * @param dm: The State machine of the Dual marker.
 * @param data: Input location for the KsDataStore object.
 * @param row: The index of the entry used to initialize the menu.
 * @param parent: The parent of this widget.
 */
KsQuickContextMenu::KsQuickContextMenu(KsDualMarkerSM *dm,
				       KsDataStore *data, size_t row,
				       QWidget *parent)
: KsQuickContextMenu(dm, data, row, Content::Full, parent)
{}

KsQuickContextMenu::KsQuickContextMenu(KsDualMarkerSM *dm, KsDataStore *data, size_t row,
				       Content content, QWidget *parent)
: KsQuickMarkerMenu(dm, parent),
  _data(data),
  _row(row),
  _rawTime(this),
  _rawEvent(this),
  _graphSyncCBox(nullptr),
  _listSyncCBox(nullptr),
  _hideTaskAction(this),
  _showTaskAction(this),
  _hideEventAction(this),
  _showEventAction(this),
  _hideCPUAction(this),
  _showCPUAction(this),
  _addCPUPlotAction(this),
  _addTaskPlotAction(this),
  _removeCPUPlotAction(this),
  _removeTaskPlotAction(this),
  _clearAllFilters(this)
{
	if (content == Content::Full) {
		_populate(content);
		return;
	}
	connect(this, &QMenu::aboutToShow, this, [this, content, populated = false]() mutable {
		if (!populated) {
			populated = true;
			_populate(content);
		}
	});
}

void KsQuickContextMenu::_populate(Content content)
{
	typedef void (KsQuickContextMenu::*mfp)();
	QString taskName, descr;
	kshark_context *kshark_ctx(nullptr);
	auto *parent = parentWidget();
	if (!parent || !_data || _row >= static_cast<size_t>(_data->size()))
		return;

	if (!kshark_instance(&kshark_ctx))
		return;

	const auto *entry = _data->rows()[_row];
	const int cpu = entry->cpu, sd = entry->stream_id;
	if (!kshark_get_data_stream(kshark_ctx, sd))
		return;

	const auto name = [](char *text) {
		const auto label = QString::fromLocal8Bit(text);
		std::free(text);
		return label;
	};
	taskName = name(kshark_get_task(entry));
	const int pid = kshark_get_pid(entry);
	const auto eventName = name(kshark_get_event_name(entry));
	const auto parentName = QLatin1String(parent->metaObject()->className());
	const bool tableTools = content == Content::EventTableTools;
	const bool tableActions = tableTools || parentName == QLatin1String("KsTraceViewer");

	if (!tableTools) {
		QString evtData("\t"), val;
		const auto eventFields = KsUtils::getEventFieldsList(sd, entry->event_id);
		for (const auto &field : eventFields) {
			int64_t fieldVal = 0;
			if (kshark_read_event_field_int(entry, field.toStdString().c_str(), &fieldVal) >= 0)
				evtData += field + ":  " + val.setNum(fieldVal) + "\n\t";
		}
		addSection("Raw event");
		_rawTime.setDefaultWidget(new QLabel(QString("\ttime:  %1 [ns]").arg(entry->ts)));
		addAction(&_rawTime);
		_rawEvent.setDefaultWidget(new QLabel(evtData));
		addAction(&_rawEvent);
	}

	auto lamAddAction = [this, &descr] (QAction *action, mfp mf) {
		action->setText(descr);

		connect(action,	&QAction::triggered,
			this,	mf);

		addAction(action);
	};

	addSection(tableTools ? tr("Native trace filters") : QStringLiteral("Pointer filter menu"));

	descr = "Show task [";
	descr += taskName;
	descr += "-";
	descr += QString("%1").arg(pid);
	descr += "] only";
	lamAddAction(&_showTaskAction, &KsQuickContextMenu::_showTask);

	descr = "Hide task [";
	descr += taskName;
	descr += "-";
	descr += QString("%1").arg(pid);
	descr += "]";
	lamAddAction(&_hideTaskAction, &KsQuickContextMenu::_hideTask);

	descr = "Show event [";
	descr += eventName;
	descr += "] only";
	lamAddAction(&_showEventAction, &KsQuickContextMenu::_showEvent);

	descr = "Hide event [";
	descr += eventName;
	descr += "]";
	lamAddAction(&_hideEventAction, &KsQuickContextMenu::_hideEvent);

	if (tableActions) {
		descr = QString("Show CPU [%1] only").arg(cpu);
		lamAddAction(&_showCPUAction, &KsQuickContextMenu::_showCPU);
	}

	descr = QString("Hide CPU [%1]").arg(entry->cpu);
	lamAddAction(&_hideCPUAction, &KsQuickContextMenu::_hideCPU);

	descr = tableTools ? tr("Clear native filters") : QStringLiteral("Clear all filters");
	lamAddAction(&_clearAllFilters, &KsQuickContextMenu::_clearFilters);

	addSection(tableTools ? tr("Plots") : QStringLiteral("Pointer plot menu"));

	if (tableActions) {
		descr = "Add [";
		descr += taskName;
		descr += "-";
		descr += QString("%1").arg(pid);
		descr += "] plot";
		lamAddAction(&_addTaskPlotAction,
			     &KsQuickContextMenu::_addTaskPlot);
	}

	if (auto *graphs = parentName == QLatin1String("KsTraceGraph") ? qobject_cast<KsTraceGraph *>(parent) : nullptr) {
		if (graphs->glPtr()->_streamPlots[sd]._taskList.contains(pid)) {
			descr = "Remove [";
			descr += taskName;
			descr += "-";
			descr += QString("%1").arg(pid);
			descr += "] plot";
			lamAddAction(&_removeTaskPlotAction,
				     &KsQuickContextMenu::_removeTaskPlot);
		} else {
			descr = "Add [";
			descr += taskName;
			descr += "-";
			descr += QString("%1").arg(pid);
			descr += "] plot";
			lamAddAction(&_addTaskPlotAction,
				     &KsQuickContextMenu::_addTaskPlot);
		}

		if (graphs->glPtr()->_streamPlots[sd]._cpuList.contains(cpu)) {
			descr = "Remove [CPU ";
			descr += QString("%1").arg(cpu);
			descr += "] plot";
			lamAddAction(&_removeCPUPlotAction,
				     &KsQuickContextMenu::_removeCPUPlot);
		} else {
			descr = "Add [CPU ";
			descr += QString("%1").arg(cpu);
			descr += "] plot";
			lamAddAction(&_addCPUPlotAction,
				     &KsQuickContextMenu::_addCPUPlot);
		}
	}
}

void KsQuickContextMenu::_hideTask()
{
	int pid = kshark_get_pid(_data->rows()[_row]);
	int sd = _data->rows()[_row]->stream_id;
	kshark_context *kshark_ctx(nullptr);
	kshark_data_stream *stream;
	QVector<int> vec;

	if (!kshark_instance(&kshark_ctx))
		return;

	stream = kshark_get_data_stream(kshark_ctx, sd);
	if (!stream)
		return;

	vec =_getFilterVector(stream->hide_task_filter, pid);
	_data->applyNegTaskFilter(sd, vec);
}

void KsQuickContextMenu::_showTask()
{
	int pid = kshark_get_pid(_data->rows()[_row]);
	int sd = _data->rows()[_row]->stream_id;
	_data->applyPosTaskFilter(sd, QVector<int>(1, pid));
}

void KsQuickContextMenu::_hideEvent()
{
	int eventId = kshark_get_event_id(_data->rows()[_row]);
	int sd = _data->rows()[_row]->stream_id;
	kshark_context *kshark_ctx(nullptr);
	kshark_data_stream *stream;
	QVector<int> vec;

	if (!kshark_instance(&kshark_ctx))
		return;

	stream = kshark_get_data_stream(kshark_ctx, sd);
	if (!stream)
		return;

	vec =_getFilterVector(stream->hide_event_filter, eventId);
	_data->applyNegEventFilter(sd, vec);
}

void KsQuickContextMenu::_showEvent()
{
	int eventId = kshark_get_event_id(_data->rows()[_row]);
	int sd = _data->rows()[_row]->stream_id;

	_data->applyPosEventFilter(sd, QVector<int>(1, eventId));
}

void KsQuickContextMenu::_showCPU()
{
	int cpu = _data->rows()[_row]->cpu;
	int sd = _data->rows()[_row]->stream_id;

	_data->applyPosCPUFilter(sd, QVector<int>(1, cpu));
}

void KsQuickContextMenu::_hideCPU()
{
	int sd = _data->rows()[_row]->stream_id;
	kshark_context *kshark_ctx(nullptr);
	kshark_data_stream *stream;
	QVector<int> vec;

	if (!kshark_instance(&kshark_ctx))
		return;

	stream = kshark_get_data_stream(kshark_ctx, sd);
	if (!stream)
		return;

	vec =_getFilterVector(stream->hide_cpu_filter,
			      _data->rows()[_row]->cpu);

	_data->applyNegCPUFilter(sd, vec);
}

QVector<int> KsQuickContextMenu::_getFilterVector(kshark_hash_id *filter, int newId)
{
	QVector<int> vec = KsUtils::getFilterIds(filter);
	if (!vec.contains(newId))
		vec.append(newId);

	return vec;
}

void KsQuickContextMenu::_addTaskPlot()
{
	int pid = kshark_get_pid(_data->rows()[_row]);
	int sd = _data->rows()[_row]->stream_id;

	emit addTaskPlot(sd, pid);
}

void KsQuickContextMenu::_addCPUPlot()
{
	emit addCPUPlot(_data->rows()[_row]->stream_id, _data->rows()[_row]->cpu);
}

void KsQuickContextMenu::_removeTaskPlot()
{
	int pid = kshark_get_pid(_data->rows()[_row]);
	int sd = _data->rows()[_row]->stream_id;

	emit removeTaskPlot(sd, pid);
}

void KsQuickContextMenu::_removeCPUPlot()
{
	emit removeCPUPlot(_data->rows()[_row]->stream_id, _data->rows()[_row]->cpu);
}

/**
 * @brief Create KsRmPlotContextMenu.
 *
 * @param dm: The State machine of the Dual marker.
 * @param sd: Data stream identifier.
 * @param parent: The parent of this widget.
 */
KsRmPlotContextMenu::KsRmPlotContextMenu(KsDualMarkerSM *dm, int sd,
					 QWidget *parent)
: KsQuickMarkerMenu(dm, parent),
  _removePlotAction(this),
  _sd(sd)
{
	addSection("Plots");

	connect(&_removePlotAction,	&QAction::triggered,
		this,			&KsRmPlotContextMenu::removePlot);

	addAction(&_removePlotAction);
}

/**
 * @brief Create KsRmCPUPlotMenu.
 *
 * @param dm: The State machine of the Dual marker.
 * @param sd: Data stream identifier.
 * @param cpu : CPU Id.
 * @param parent: The parent of this widget.
 */
KsRmCPUPlotMenu::KsRmCPUPlotMenu(KsDualMarkerSM *dm, int sd, int cpu,
				 QWidget *parent)
: KsRmPlotContextMenu(dm, sd, parent)
{
	_removePlotAction.setText(QString("Remove [CPU %1]").arg(cpu));
}

/**
 * @brief Create KsRmTaskPlotMenu.
 *
 * @param dm: The State machine of the Dual marker.
 * @param sd: Data stream identifier.
 * @param pid: Process Id.
 * @param parent: The parent of this widget.
 */
KsRmTaskPlotMenu::KsRmTaskPlotMenu(KsDualMarkerSM *dm, int sd, int pid,
				   QWidget *parent)
: KsRmPlotContextMenu(dm, sd, parent)
{
	QString descr;

	descr = "Remove [ ";
	descr += KsUtils::taskPlotName(sd, pid);
	descr += "] plot";
	_removePlotAction.setText(descr);
}
