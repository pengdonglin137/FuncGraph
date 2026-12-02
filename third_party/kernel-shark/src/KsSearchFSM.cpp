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

	_searchProgBar.setFixedWidth(_searchProgBar.fontMetrics().horizontalAdvance(QStringLiteral("100%")) + 24);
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
	_searchLineEdit.setClearButtonEnabled(true);
	_searchLineEdit.setPlaceholderText(tr("Search visible events"));
	_searchLineEdit.setAccessibleName(tr("Search visible events"));
	_columnComboBox.setAccessibleName(tr("Event column"));
	_selectComboBox.setAccessibleName(tr("Match mode"));
	_searchProgBar.setAccessibleName(tr("Event search progress"));

	_selectComboBox.addItem("contains");
	_selectComboBox.addItem("full match");
	_selectComboBox.addItem("does not have");
	updateCondition();
}

void KsSearchFSM::placeControls(QBoxLayout *query, QBoxLayout *actions)
{
	query->addWidget(&_columnComboBox);
	query->addWidget(&_selectComboBox);
	query->addWidget(&_searchLineEdit, 1);

	actions->addWidget(&_prevButton);
	actions->addWidget(&_nextButton);
	auto *transport = new QWidget;
	auto *buttons = new QHBoxLayout(transport);
	buttons->setContentsMargins(0, 0, 0, 0);
	buttons->setSpacing(0);
	transport->setFixedSize(_searchStopButton.sizeHint().expandedTo(_searchRestartButton.sizeHint()));
	buttons->addWidget(&_searchStopButton);
	buttons->addWidget(&_searchRestartButton);
	actions->addWidget(transport);
	_searchStopButton.hide();
	_searchRestartButton.hide();

	auto progressPolicy = _searchProgBar.sizePolicy();
	progressPolicy.setRetainSizeWhenHidden(true);
	_searchProgBar.setSizePolicy(progressPolicy);
	actions->addWidget(&_searchProgBar);
	_searchProgBar.hide();

	const auto countMetrics = _searchCountLabel.fontMetrics();
	const int rankWidth = countMetrics.horizontalAdvance(QStringLiteral("0000000000 / 0000000000"));
	const int statusWidth = countMetrics.horizontalAdvance(tr("0000000000 found"));
	_searchCountLabel.setFixedWidth(std::max(rankWidth, statusWidth) + 6);
	actions->addWidget(&_searchCountLabel);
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

void KsSearchFSM ::_lockSearchPanel(bool lock)
{
	_prevButton.setEnabled(!lock);
	_nextButton.setEnabled(!lock);
}

/** Act according to the provided input. */
void NotDone::handleInput(KsSearchFSM* sm, sm_input_t input)
{
	switch(input) {
	case sm_input_t::Start:
		sm->setProgress(0);
		sm->lockSearchPanel();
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
		sm->lockSearchPanel();
		sm->searchStopVisible(true);
		sm->searchRestartVisible(false);

		sm->changeState(std::shared_ptr<InProgress>(new InProgress));
		break;

	case sm_input_t::Change:
		sm->_searchProgBar.setValue(0);
		sm->_searchCountLabel.setText("");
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
	auto lamUnlock = [&sm] () {
		sm->searchStopVisible(false);
		sm->unlockSearchPanel();
	};

	switch(input) {
	case sm_input_t::Stop:
		lamUnlock();
		sm->searchRestartVisible(true);
		sm->changeState(std::shared_ptr<Paused>(new Paused));
		break;

	case sm_input_t::Finish:
		lamUnlock();
		sm->progressBarVisible(false);
		sm->changeState(std::shared_ptr<Done>(new Done));
		break;
	case sm_input_t::Change:
		lamUnlock();
		sm->setProgress(0);
		sm->_searchCountLabel.clear();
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
		sm->_searchCountLabel.setText("");
		sm->searchStopVisible(false);
		sm->searchRestartVisible(false);
		sm->changeState(std::shared_ptr<NotDone>(new NotDone));
		break;

	default:
		/* Ignore the input. */
		break;
	}
}
