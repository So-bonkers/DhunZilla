/*
 * DetectSampleKeyWindow.cpp - implementation of the sample clip's key answer
 *                             window and of its "Detect key" context-menu item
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
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "DetectSampleKeyWindow.h"

#include <optional>

#include <QAction>
#include <QCloseEvent>
#include <QLabel>
#include <QMenu>
#include <QVBoxLayout>

#include "DetectClipKey.h"
#include "EstimateKeyFromAudio.h"
#include "PathUtil.h"
#include "SampleClip.h"
#include "SampleDecoder.h"

namespace lmms::gui
{

DetectSampleKeyWindow::DetectSampleKeyWindow(QWidget* parent)
	: QWidget(parent),
	m_estimate()
{
	setWindowTitle(tr("Detect key"));
	// Its own window next to its parent, and never modal.
	setWindowFlags(Qt::Window);

	auto layout = new QVBoxLayout(this);
	m_keyLabel = new QLabel(this);
	m_scoreLabel = new QLabel(this);
	m_runnerUpLabel = new QLabel(this);
	m_messageLabel = new QLabel(this);
	layout->addWidget(m_keyLabel);
	layout->addWidget(m_scoreLabel);
	layout->addWidget(m_runnerUpLabel);
	layout->addWidget(m_messageLabel);

	// Without an answer the message line is all there is to say; every label
	// stays visible, an empty one as well, so the window never changes shape.
	m_messageLabel->setText(tr("No key found."));
}

DetectSampleKeyWindow::DetectSampleKeyWindow(const KeyEstimate& estimate,
	QWidget* parent)
	: DetectSampleKeyWindow(parent)
{
	// Kept exactly as analysed; only the two scores in these labels are rounded.
	m_estimate = estimate;
	m_messageLabel->setText(QString());
	m_keyLabel->setText(tr("Key: %1").arg(keyDisplayName(estimate)));
	m_scoreLabel->setText(tr("Score: %1").arg(estimate.score, 0, 'f', 3));

	// The runner-up is named the same way as the answer itself: an estimate
	// with the runner-up in the place of the winner.
	KeyEstimate runnerUp = estimate;
	runnerUp.tonic = estimate.runnerUpTonic;
	runnerUp.mode = estimate.runnerUpMode;
	m_runnerUpLabel->setText(tr("Runner-up: %1 (%2)")
		.arg(keyDisplayName(runnerUp))
		.arg(estimate.runnerUpScore, 0, 'f', 3));
}

QString DetectSampleKeyWindow::keyText() const { return m_keyLabel->text(); }
QString DetectSampleKeyWindow::scoreText() const { return m_scoreLabel->text(); }
QString DetectSampleKeyWindow::runnerUpText() const { return m_runnerUpLabel->text(); }
QString DetectSampleKeyWindow::messageText() const { return m_messageLabel->text(); }
bool DetectSampleKeyWindow::hasKey() const { return m_estimate.has_value(); }

bool DetectSampleKeyWindow::canDetectKey(SampleClip* clip)
{
	// The three gates of "Detect tempo" and of the stem split. Whether the audio
	// yields an answer at all is the analyser's business, never a reason to
	// disable the item.
	return clip != nullptr
		&& !clip->sampleFile().isEmpty()
		&& clip->sampleLength() != 0;
}

void DetectSampleKeyWindow::addDetectKeyAction(QMenu* menu, SampleClip* clip,
	QWidget* parent)
{
	if (!menu)
	{
		return;
	}

	// The item is there even when it cannot be used; only triggering it does
	// anything - adding it decodes nothing, analyses nothing and opens nothing.
	QAction* action = menu->addAction(tr("Detect key"));
	action->setEnabled(canDetectKey(clip));
	QObject::connect(action, &QAction::triggered, menu,
		[clip, parent]() { startDetectKey(clip, parent); });
}

DetectSampleKeyWindow* DetectSampleKeyWindow::startDetectKey(SampleClip* clip,
	QWidget* parent)
{
	if (!canDetectKey(clip))
	{
		return nullptr;
	}

	// A clip stores its file shortened ("prefix:path"); the decoder only knows
	// the file itself, and it reads it whole and synchronously.
	const auto decoded = SampleDecoder::decode(
		PathUtil::toAbsolute(clip->sampleFile()));

	std::optional<ChromaAnalysis> analysis;
	if (decoded)
	{
		// The whole decoded file at the rate the decoder reported for those
		// frames - the clip's trimmed range and any rate of our own play no
		// part, and a wrong rate here shifts the whole chromagram.
		analysis = estimateKeyFromAudio(decoded->data.data(),
			f_cnt_t(decoded->data.size()), decoded->sampleRate);
	}

	// A file that cannot be decoded and one that yields nothing are the same
	// case: a window that says so. Nothing here is written into the song.
	DetectSampleKeyWindow* window = analysis
		? new DetectSampleKeyWindow(analysis->key, parent)
		: new DetectSampleKeyWindow(parent);
	window->show();
	return window;
}

void DetectSampleKeyWindow::closeEvent(QCloseEvent* event)
{
	// Closing is hiding: the window stays alive and keeps its answer.
	hide();
	event->accept();
}

} // namespace lmms::gui
