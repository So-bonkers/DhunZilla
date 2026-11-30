/*
 * StemSplitProgressWindow.cpp - implementation of the stem-split progress
 *                               window and of the sample clip's "Split stems"
 *                               context-menu item
 *
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "StemSplitProgressWindow.h"

#include <limits>

#include <QAction>
#include <QCloseEvent>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QVBoxLayout>

#include "PathUtil.h"
#include "SampleClip.h"
#include "StemSplitJob.h"

namespace lmms::gui
{


namespace
{

constexpr auto sidecarPortVariable = "LMMS_AI_SIDECAR_PORT";

//! Job timeout of a split started from a clip, in milliseconds - one hour.
//! Measured on 2026-11-30: Demucs on the CPU needs more than 466 s for a
//! 180 s song, already past the job's 300000 ms default. The sidecar gives
//! its own jobs 1800 s, so a job that is genuinely stuck ends first with the
//! sidecar's own message - this deadline only catches what the sidecar does
//! not.
constexpr int splitStemsJobTimeoutMs = 3600000;

//! The port of the sidecar to ask, looked up in the environment on every call
//! and never kept: a bare number in 1..65535, blanks around it ignored. False
//! means that there is no usable port at all - unset, empty, blanks, letters,
//! `0`, a negative number or one above 65535.
bool sidecarPortFromEnvironment(int* portOut)
{
	const QString value = qEnvironmentVariable(sidecarPortVariable).trimmed();
	if (value.isEmpty())
	{
		return false;
	}

	bool parsed = false;
	const int port = value.toInt(&parsed);
	if (!parsed || port < 1 || port > 65535)
	{
		return false;
	}

	*portOut = port;
	return true;
}

} // namespace


StemSplitProgressWindow::StemSplitProgressWindow(ai::StemSplitJob* job, QWidget* parent)
	: QWidget(parent),
	m_job(job)
{
	setWindowTitle(tr("Split stems"));
	// Its own window, kept next to its parent - and nothing modal: the user
	// goes on working while the sidecar runs.
	setWindowFlags(Qt::Window);

	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(8, 8, 8, 8);

	m_percentLabel = new QLabel(QStringLiteral("0%"), this);
	m_errorLabel = new QLabel(this);
	m_cancelButton = new QPushButton(tr("Cancel"), this);
	// Both lines are shown right away, the empty one too, so the layout does
	// not jump when something fails, and neither text is ever read as markup.
	m_percentLabel->setTextFormat(Qt::PlainText);
	m_errorLabel->setTextFormat(Qt::PlainText);

	layout->addWidget(m_percentLabel);
	layout->addWidget(m_errorLabel);
	layout->addWidget(m_cancelButton);

	connect(m_cancelButton, &QPushButton::clicked, this, &StemSplitProgressWindow::cancel);

	if (m_job)
	{
		// The window owns the job from here on.
		m_job->setParent(this);
		connect(m_job, &ai::StemSplitJob::progress, this, &StemSplitProgressWindow::updatePercent);
		connect(m_job, &ai::StemSplitJob::failed, this, &StemSplitProgressWindow::showFailure);
		connect(m_job, &ai::StemSplitJob::finished, this, &StemSplitProgressWindow::jobFinished);
	}
}


QString StemSplitProgressWindow::percentText() const
{
	return m_percentLabel->text();
}


QString StemSplitProgressWindow::errorText() const
{
	return m_errorLabel->text();
}


bool StemSplitProgressWindow::hasJob() const
{
	return m_job != nullptr;
}


bool StemSplitProgressWindow::canSplitStems(SampleClip* clip)
{
	// There has to be a file for the sidecar to read, and there has to be
	// audio in it: a clip with only sample data in memory has no file, and a
	// clip whose file holds nothing has nothing to split.
	return clip != nullptr
		&& !clip->sampleFile().isEmpty()
		&& clip->sampleLength() != 0;
}


void StemSplitProgressWindow::addSplitStemsAction(QMenu* menu, SampleClip* clip, QWidget* parent)
{
	if (!menu)
	{
		return;
	}

	// The item is there even when it cannot be used, so that the user sees it
	// exists, and until it is triggered nothing at all happens: no job, no
	// window, no request.
	QAction* action = menu->addAction(tr("Split stems"));
	action->setEnabled(canSplitStems(clip));
	QObject::connect(action, &QAction::triggered, menu,
		[clip, parent]() { startStemSplit(clip, parent); });
}


StemSplitProgressWindow* StemSplitProgressWindow::startStemSplit(SampleClip* clip,
	QWidget* parent)
{
	// The clip is asked before the port: a clip that cannot be split gets
	// neither a job nor a window, whatever the environment says.
	if (!canSplitStems(clip))
	{
		return nullptr;
	}

	// A clip stores its sample file shortened ("prefix:path"); the sidecar only
	// understands the file itself.
	const QString audioFile = PathUtil::toAbsolute(clip->sampleFile());

	int port = 0;
	ai::StemSplitJob* job = sidecarPortFromEnvironment(&port)
		? new ai::StemSplitJob(port, audioFile)
		: nullptr;

	auto window = new StemSplitProgressWindow(job, parent);
	// The one place this clip is remembered: the mute belongs to "the user
	// started this split for this clip", so nothing else ever sets it.
	window->m_splitClip = clip;
	if (!job)
	{
		window->showFailure(tr("no AI sidecar port set (LMMS_AI_SIDECAR_PORT)"));
	}

	// On screen before the job is started: the first request keeps processing
	// events, so the window has to be there while that happens.
	window->show();
	if (job)
	{
		// A normal song takes the sidecar far longer than the job's default
		// timeout, so the deadline has to be in place before start() - it is
		// counted from start() and checked before every status request. The
		// poll interval stays at the job's default.
		job->setJobTimeout(splitStemsJobTimeoutMs);
		job->start();
	}
	return window;
}


void StemSplitProgressWindow::updatePercent(int percent)
{
	// The one line is updated in place, so no old percent stays on screen, and
	// what is shown here is exactly what percentText() answers.
	m_percentLabel->setText(QStringLiteral("%1%").arg(percent));
}


void StemSplitProgressWindow::showFailure(const QString& error)
{
	// The job's own message, unchanged; the window stays open and visible so
	// that the user can read it.
	m_errorLabel->setText(error);
}


void StemSplitProgressWindow::jobFinished(int tracks)
{
	// The stems are in the song by now; this window is through with the job.
	letGoOfJob();
	hide();

	// Only a split that actually brought tracks mutes anything, and only the
	// clip this window was started for - a window built by hand knows no clip,
	// and a clip (or a whole track) the user deleted meanwhile is null here.
	// setMuted() is the clip's own model and journals the old value itself, so
	// one undo takes the mute back; a clip that was muted already stays as it
	// is and journals nothing.
	if (tracks >= 1 && m_splitClip != nullptr)
	{
		m_splitClip->setMuted(true);
	}
}


void StemSplitProgressWindow::cancel()
{
	letGoOfJob();
	hide();
}


void StemSplitProgressWindow::closeEvent(QCloseEvent* event)
{
	letGoOfJob();
	hide();
	event->accept();
}


void StemSplitProgressWindow::letGoOfJob()
{
	if (!m_job)
	{
		// No port, a job that is over, or a second call: nothing to let go of,
		// and this window must not touch a job it already gave up.
		return;
	}

	// Nothing the job reports later - however it arrives - can reach this
	// window any more...
	m_job->disconnect(this);
	// ...no further status request is armed...
	m_job->setPollInterval(std::numeric_limits<int>::max());
	// ...and the job goes away through the event loop only: a request may still
	// be out inside the sidecar client, which is also where a cancel lands.
	m_job->deleteLater();
	m_job = nullptr;
}


} // namespace lmms::gui
