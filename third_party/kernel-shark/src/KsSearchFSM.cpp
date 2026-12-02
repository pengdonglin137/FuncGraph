// SPDX-License-Identifier: LGPL-2.1

/*
 * Copyright (C) 2018 VMware Inc, Yordan Karadzhov <ykaradzhov@vmware.com>
 */

/**
 *  @file    KsSearchFSM.cpp
 *  @brief   Finite-state machine for searching in trace data.
 */

// KernelShark
#include "KsSearchFSM.hpp"
#include "KsUtils.hpp"
#include "KsTraceViewer.hpp"
#include "KsWidgetsLib.hpp"

static bool notHaveCond(const QString &searchText, const QString &itemText)
{
	return !itemText.contains(searchText, Qt::CaseInsensitive);
}

static bool containsCond(const QString &searchText, const QString &itemText)
{
	return itemText.contains(searchText, Qt::CaseInsensitive);
}

static bool matchCond(const QString &searchText, const QString &itemText)
{
	return (itemText.compare(searchText, Qt::CaseInsensitive) == 0);
}

static bool noCond(const QString &searchText, const QString &itemText)
{
	return false;
}

/** Create a Finite-state machine for searching. */
KsSearchFSM::KsSearchFSM(QWidget *parent)
: _currentState(new NotDone),
  _searchProgBar(parent),
  _searchCountLabel("", parent),
  _columnComboBox(parent),
  _selectComboBox(parent),
  _searchLineEdit(parent),
  _prevButton("Prev", parent),
  _nextButton("Next", parent),
  _searchRestartButton(parent),
  _searchStopButton(parent),
  _cond(nullptr)
{
	int bWidth = FONT_WIDTH * 6;

	_nextButton.setFixedWidth(bWidth);
	_prevButton.setFixedWidth(bWidth);
	_nextButton.setObjectName(QStringLiteral("trace-event-search-next"));
	_prevButton.setObjectName(QStringLiteral("trace-event-search-previous"));

	_searchProgBar.setTextVisible(false);
	_searchProgBar.setFixedHeight(5);
	_searchProgBar.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	_searchProgBar.setRange(0, KS_PROGRESS_BAR_MAX);
	_searchCountLabel.setObjectName(QStringLiteral("trace-event-search-count"));
	_searchProgBar.setObjectName(QStringLiteral("trace-event-search-progress"));
	_searchStopButton.setObjectName(QStringLiteral("trace-event-search-pause"));
	_searchStopButton.setIcon(style()->standardIcon(QStyle::SP_MediaPause));
	_searchStopButton.setToolTip(tr("Pause event search"));
	_searchStopButton.setAccessibleName(_searchStopButton.toolTip());
	_searchRestartButton.setObjectName(QStringLiteral("trace-event-search-resume"));
	_searchRestartButton.setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
	_searchRestartButton.setToolTip(tr("Resume event search"));
	_searchRestartButton.setAccessibleName(_searchRestartButton.toolTip());
	_searchLineEdit.setObjectName(QStringLiteral("trace-event-search-query"));
	_searchLineEdit.setClearButtonEnabled(true);
	_searchLineEdit.setPlaceholderText(tr("Search visible events"));
	_searchLineEdit.setAccessibleName(tr("Search visible events"));
	_columnComboBox.setAccessibleName(tr("Event column"));
	_selectComboBox.setAccessibleName(tr("Match mode"));
	_searchProgBar.setAccessibleName(tr("Event search progress"));
	connect(&_searchProgBar, &QProgressBar::valueChanged, this, &KsSearchFSM::_updateProgressTooltip);

	_selectComboBox.addItem("contains");
	_selectComboBox.addItem("full match");
	_selectComboBox.addItem("does not have");
	updateCondition();
}

void KsSearchFSM::placeControls(QBoxLayout *query, QBoxLayout *actions)
{
	auto *fields = new QWidget;
	auto *fieldLayout = new QHBoxLayout(fields);
	fieldLayout->setContentsMargins(0, 0, 0, 0);
	fieldLayout->setSpacing(query->spacing());
	fieldLayout->addWidget(&_columnComboBox);
	fieldLayout->addWidget(&_selectComboBox);
	query->addWidget(fields, 0, Qt::AlignLeft);
	query->addWidget(&_searchLineEdit, 1);

	const auto actionGroup = [actions] {
		auto *group = new QWidget;
		auto *row = new QHBoxLayout(group);
		row->setContentsMargins(0, 0, 0, 0);
		row->setSpacing(actions->spacing());
		actions->addWidget(group, 0, Qt::AlignLeft);
		return row;
	};
	auto *navigation = actionGroup();
	navigation->addWidget(&_prevButton);
	navigation->addWidget(&_nextButton);
	auto *feedback = actionGroup();
	_feedbackGroup = feedback->parentWidget();
	_searchTransport = new QWidget;
	auto *buttons = new QHBoxLayout(_searchTransport);
	buttons->setContentsMargins(0, 0, 0, 0);
	buttons->setSpacing(0);
	_searchTransport->setFixedSize(_searchStopButton.sizeHint().expandedTo(_searchRestartButton.sizeHint()));
	buttons->addWidget(&_searchStopButton);
	buttons->addWidget(&_searchRestartButton);
	feedback->addWidget(_searchTransport);
	_searchStopButton.hide();
	_searchRestartButton.hide();

	auto progressPolicy = _searchProgBar.sizePolicy();
	progressPolicy.setRetainSizeWhenHidden(true);
	_searchProgBar.setSizePolicy(progressPolicy);
	auto *status = new QVBoxLayout;
	status->setSpacing(1);
	status->addWidget(&_searchCountLabel);
	status->addWidget(&_searchProgBar);
	feedback->addLayout(status);
	_searchProgBar.hide();
	_syncFeedbackVisibility();
}

void KsSearchFSM::setProgress(int value)
{
	if (value == _searchProgBar.value())
		return;
	const bool updatesEnabled = _searchProgBar.updatesEnabled();
	if (updatesEnabled)
		_searchProgBar.setUpdatesEnabled(false);
	_searchProgBar.setValue(value);
	if (updatesEnabled)
		_searchProgBar.setUpdatesEnabled(true);
}

void KsSearchFSM::progressBarVisible(bool visible)
{
	_searchProgBar.setVisible(visible);
	_updateProgressTooltip();
	_syncFeedbackVisibility();
}

void KsSearchFSM::setResultText(const QString &text)
{
	_searchCountLabel.setText(text);
	_syncFeedbackVisibility();
}

void KsSearchFSM::_syncFeedbackVisibility()
{
	if (!_feedbackGroup)
		return;
	const bool scanning = !_searchProgBar.isHidden();
	const bool hasFeedback = scanning || !_searchCountLabel.text().isEmpty();
	if (hasFeedback != _feedbackGroup->isHidden() && scanning != _searchTransport->isHidden())
		return;
	_searchTransport->setVisible(scanning);
	_feedbackGroup->setVisible(hasFeedback);
	emit feedbackVisibilityChanged();
}

void KsSearchFSM::_updateProgressTooltip()
{
	const auto tooltip = _searchProgBar.isHidden() ? QString() :
		tr("%1% of visible events scanned").arg(100 * _searchProgBar.value() / _searchProgBar.maximum());
	if (tooltip == _searchCountLabel.toolTip())
		return;
	_searchProgBar.setToolTip(tooltip);
	_searchCountLabel.setToolTip(tooltip);
}

/**
 * Update the Matching condition function of the search according to the user
 * input.
 */
void KsSearchFSM::updateCondition()
{
	int xSelect = _selectComboBox.currentIndex();

	switch (xSelect) {
	case Condition::Containes:
		_cond = containsCond;
		return;

	case Condition::Match:
		_cond = matchCond;
		return;

	case Condition::NotHave:
		_cond = notHaveCond;
		return;

	default:
		_cond = noCond;
		return;
	}
}

/** Act according to the provided input. */
void NotDone::handleInput(KsSearchFSM* sm, sm_input_t input)
{
	switch(input) {
	case sm_input_t::Start:
		sm->setProgress(0);
		sm->updateCondition();
		sm->progressBarVisible(true);
		sm->searchStopVisible(true);
		sm->changeState(std::shared_ptr<InProgress>(new InProgress));
		break;

	case sm_input_t::Finish:
		sm->changeState(std::shared_ptr<Done>(new Done));
		break;

	default:
		/* Ignore the input. */
		break;
	}
}

/** Act according to the provided input. */
void Paused::handleInput(KsSearchFSM* sm, sm_input_t input)
{
	switch(input) {
	case sm_input_t::Start:
		sm->searchStopVisible(true);
		sm->searchRestartVisible(false);

		sm->changeState(std::shared_ptr<InProgress>(new InProgress));
		break;

	case sm_input_t::Change:
		sm->_searchProgBar.setValue(0);
		sm->setResultText({});
		sm->progressBarVisible(false);
		sm->searchRestartVisible(false);
		sm->changeState(std::shared_ptr<NotDone>(new NotDone));
		break;

	default:
		/* Ignore the input. */
		break;
	}
}

/** Act according to the provided input. */
void InProgress::handleInput(KsSearchFSM* sm, sm_input_t input)
{
	switch(input) {
	case sm_input_t::Stop:
		sm->searchStopVisible(false);
		sm->searchRestartVisible(true);
		sm->changeState(std::shared_ptr<Paused>(new Paused));
		break;

	case sm_input_t::Finish:
		sm->searchStopVisible(false);
		sm->progressBarVisible(false);
		sm->changeState(std::shared_ptr<Done>(new Done));
		break;
	case sm_input_t::Change:
		sm->searchStopVisible(false);
		sm->setProgress(0);
		sm->setResultText({});
		sm->progressBarVisible(false);
		sm->changeState(std::shared_ptr<NotDone>(new NotDone));
		break;

	default:
		/* Ignore the input. */
		break;
	}
}

/** Act according to the provided input. */
void Done::handleInput(KsSearchFSM* sm, sm_input_t i)
{
	switch(i) {
	case sm_input_t::Change:
		sm->_searchProgBar.setValue(0);
		sm->progressBarVisible(false);
		sm->setResultText({});
		sm->searchStopVisible(false);
		sm->searchRestartVisible(false);
		sm->changeState(std::shared_ptr<NotDone>(new NotDone));
		break;

	default:
		/* Ignore the input. */
		break;
	}
}
