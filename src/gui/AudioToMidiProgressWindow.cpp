/*
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU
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
 */

#include "AudioToMidiProgressWindow.h"

#include <limits>
#include <QAction>
#include <QCloseEvent>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QVBoxLayout>
#include "PathUtil.h"
#include "SampleClip.h"
#include "StemSplitProgressWindow.h"
#include "TranscribeJob.h"

namespace lmms::gui
{

AudioToMidiProgressWindow::AudioToMidiProgressWindow(ai::TranscribeJob* job,
	QWidget* parent)
	: QWidget(parent),
	m_job(job)
{
	setWindowTitle(tr("Audio to MIDI"));
	// Its own window, kept next to its parent - and nothing modal.
	setWindowFlags(Qt::Window);

	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(8, 8, 8, 8);
	m_percentLabel = new QLabel(QStringLiteral("0%"), this);
	m_errorLabel = new QLabel(this);
	m_cancelButton = new QPushButton(tr("Cancel"), this);
	// Both lines are shown right away, the empty one too, so the layout does not
	// jump when something fails, and neither text is ever read as markup.
	m_percentLabel->setTextFormat(Qt::PlainText);
	m_errorLabel->setTextFormat(Qt::PlainText);
	layout->addWidget(m_percentLabel);
	layout->addWidget(m_errorLabel);
	layout->addWidget(m_cancelButton);
	connect(m_cancelButton, &QPushButton::clicked, this, &AudioToMidiProgressWindow::cancel);
	if (m_job)
	{
		m_job->setParent(this);
		connect(m_job, &ai::TranscribeJob::progress, this, &AudioToMidiProgressWindow::updatePercent);
		connect(m_job, &ai::TranscribeJob::failed, this, &AudioToMidiProgressWindow::showFailure);
		connect(m_job, &ai::TranscribeJob::finished, this, &AudioToMidiProgressWindow::jobFinished);
	}
}

QString AudioToMidiProgressWindow::percentText() const
{
	return m_percentLabel->text();
}

QString AudioToMidiProgressWindow::errorText() const
{
	return m_errorLabel->text();
}

bool AudioToMidiProgressWindow::hasJob() const
{
	return m_job != nullptr;
}

void AudioToMidiProgressWindow::addAudioToMidiAction(QMenu* menu, SampleClip* clip,
	QWidget* parent)
{
	if (!menu)
	{
		return;
	}
	// The item is there even when it cannot be used, so that the user sees it
	// exists, and until it is triggered nothing happens. Which clip can be
	// transcribed is the very question the "Split stems" item asks.
	QAction* action = menu->addAction(tr("Audio to MIDI"));
	action->setEnabled(StemSplitProgressWindow::canSplitStems(clip));
	QObject::connect(action, &QAction::triggered, menu,
		[clip, parent]() { startAudioToMidi(clip, parent); });
}

AudioToMidiProgressWindow* AudioToMidiProgressWindow::startAudioToMidi(
	SampleClip* clip, QWidget* parent)
{
	// The clip is asked before the port: a clip that cannot be transcribed gets
	// neither a job nor a window, whatever the environment says. A clip stores its
	// sample file shortened ("prefix:path"); the sidecar wants the file itself.
	if (!StemSplitProgressWindow::canSplitStems(clip))
	{
		return nullptr;
	}
	const QString audioFile = PathUtil::toAbsolute(clip->sampleFile());

	// Read again on every call and never kept: a bare number in 1..65535, blanks
	// around it ignored, anything else no port - the rule of the "Split stems"
	// item, so that the two sidecar items of one clip want the same sidecar.
	bool parsed = false;
	const int port = qEnvironmentVariable("LMMS_AI_SIDECAR_PORT").trimmed().toInt(&parsed);
	ai::TranscribeJob* job = parsed && port >= 1 && port <= 65535
		? new ai::TranscribeJob(port, audioFile)
		: nullptr;

	auto window = new AudioToMidiProgressWindow(job, parent);
	if (!job)
	{
		window->showFailure(tr("no AI sidecar port set (LMMS_AI_SIDECAR_PORT)"));
	}
	// On screen before the job is started: the first request keeps processing
	// events. The job keeps its own poll interval and its own deadline.
	window->show();
	if (job)
	{
		job->start();
	}
	return window;
}

void AudioToMidiProgressWindow::updatePercent(int percent)
{
	// The one line is updated in place, so no old percent stays on screen.
	m_percentLabel->setText(QStringLiteral("%1%").arg(percent));
}

void AudioToMidiProgressWindow::showFailure(const QString& error)
{
	// The job's own message, unchanged; the window stays open for the user.
	m_errorLabel->setText(error);
}

void AudioToMidiProgressWindow::jobFinished(int tracks)
{
	// The job put its notes in the song already; 1 track or 0 changes nothing
	// here, and the clip stays as it was: let go of the job, hide, nothing else.
	Q_UNUSED(tracks)
	letGoOfJob();
	hide();
}

void AudioToMidiProgressWindow::cancel()
{
	letGoOfJob();
	hide();
}

void AudioToMidiProgressWindow::closeEvent(QCloseEvent* event)
{
	letGoOfJob();
	hide();
	event->accept();
}

void AudioToMidiProgressWindow::letGoOfJob()
{
	// No port, a job that is over, or a second call: nothing to let go of.
	if (!m_job)
	{
		return;
	}
	// Nothing the job reports later reaches this window, no further status
	// request is armed, and the job goes only through the event loop - a request
	// may still be out inside the sidecar client.
	m_job->disconnect(this);
	m_job->setPollInterval(std::numeric_limits<int>::max());
	m_job->deleteLater();
	m_job = nullptr;
}

} // namespace lmms::gui
