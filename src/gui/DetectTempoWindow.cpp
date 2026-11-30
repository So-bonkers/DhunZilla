/*
 * DetectTempoWindow.cpp - implementation of the tempo answer window and of the
 *                         sample clip's "Detect tempo" context-menu item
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

#include "DetectTempoWindow.h"

#include <algorithm>
#include <optional>

#include <QAction>
#include <QCloseEvent>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QVBoxLayout>

#include "Engine.h"
#include "EstimateTempo.h"
#include "PathUtil.h"
#include "SampleClip.h"
#include "SampleDecoder.h"
#include "Song.h"

namespace lmms::gui
{

namespace
{
//! How much of the file is measured, in seconds at its own sample rate; the
//! file itself is always decoded whole.
constexpr int MaxAnalyseSeconds = 30;
} // namespace

DetectTempoWindow::DetectTempoWindow(QWidget* parent)
	: QWidget(parent),
	m_estimate(),
	m_applied(false)
{
	setWindowTitle(tr("Detect tempo"));
	// Its own window next to its parent, and never modal.
	setWindowFlags(Qt::Window);

	auto layout = new QVBoxLayout(this);
	m_tempoLabel = new QLabel(this);
	m_confidenceLabel = new QLabel(this);
	m_messageLabel = new QLabel(this);
	m_applyButton = new QPushButton(tr("Set project tempo"), this);
	layout->addWidget(m_tempoLabel);
	layout->addWidget(m_confidenceLabel);
	layout->addWidget(m_messageLabel);
	layout->addWidget(m_applyButton);

	connect(m_applyButton, &QPushButton::clicked, this, &DetectTempoWindow::applyTempo);

	// Without an answer the message line is all there is to say; every label
	// stays visible, an empty one as well.
	m_messageLabel->setText(tr("No tempo found."));
	m_applyButton->setEnabled(false);
}

DetectTempoWindow::DetectTempoWindow(double bpm, double confidence, QWidget* parent)
	: DetectTempoWindow(parent)
{
	// Kept exactly as measured; only the labels round and clamp.
	m_estimate = TempoEstimate{bpm, confidence, 0};
	m_messageLabel->setText(confidence < 0.5
		? tr("Not sure: this tempo may be wrong.") : QString());
	m_tempoLabel->setText(tr("Tempo: %1 BPM").arg(int(projectTempoFor(bpm))));
	m_confidenceLabel->setText(tr("Confidence: %1%").arg(qRound(confidence * 100)));
	m_applyButton->setEnabled(true);
}

QString DetectTempoWindow::tempoText() const { return m_tempoLabel->text(); }
QString DetectTempoWindow::confidenceText() const { return m_confidenceLabel->text(); }
QString DetectTempoWindow::messageText() const { return m_messageLabel->text(); }
bool DetectTempoWindow::hasResult() const { return m_estimate.has_value(); }

bool DetectTempoWindow::canDetectTempo(SampleClip* clip)
{
	// The three gates of the stem split. Whether the audio yields an estimate is
	// estimateTempo()'s business, not a reason to disable the item.
	return clip != nullptr
		&& !clip->sampleFile().isEmpty()
		&& clip->sampleLength() != 0;
}

void DetectTempoWindow::addDetectTempoAction(QMenu* menu, SampleClip* clip,
	QWidget* parent)
{
	if (!menu)
	{
		return;
	}

	// The item is there even when it cannot be used; only triggering it does
	// anything - adding it decodes nothing and opens no window.
	QAction* action = menu->addAction(tr("Detect tempo"));
	action->setEnabled(canDetectTempo(clip));
	QObject::connect(action, &QAction::triggered, menu,
		[clip, parent]() { startDetectTempo(clip, parent); });
}

DetectTempoWindow* DetectTempoWindow::startDetectTempo(SampleClip* clip,
	QWidget* parent)
{
	if (!canDetectTempo(clip))
	{
		return nullptr;
	}

	// A clip stores its file shortened ("prefix:path"); the decoder only knows
	// the file itself, and it reads it whole and synchronously.
	const auto decoded = SampleDecoder::decode(
		PathUtil::toAbsolute(clip->sampleFile()));

	std::optional<TempoEstimate> estimate;
	if (decoded)
	{
		// The first MaxAnalyseSeconds at the rate the decoder reported - the
		// same rate the estimator is given. The clip's trimmed range plays no
		// part here.
		const f_cnt_t cap = f_cnt_t(MaxAnalyseSeconds) * f_cnt_t(decoded->sampleRate);
		const f_cnt_t frames = std::min(f_cnt_t(decoded->data.size()), cap);
		estimate = estimateTempo(decoded->data.data(), frames, decoded->sampleRate);
	}

	DetectTempoWindow* window = estimate
		? new DetectTempoWindow(estimate->bpm, estimate->confidence, parent)
		: new DetectTempoWindow(parent);
	window->show();
	return window;
}

bpm_t DetectTempoWindow::projectTempoFor(double bpm)
{
	// Rounded first - qRound, so a half goes away from zero - and the song's own
	// bounds applied before the value becomes a bpm_t: converting a negative
	// measurement first would turn it into a huge number clamping to MaxTempo.
	return bpm_t(std::clamp(qRound(bpm), int(MinTempo), int(MaxTempo)));
}

void DetectTempoWindow::applyTempo()
{
	if (!m_estimate || m_applied)
	{
		return;
	}

	// The tempo model journals this one change itself, so a single undo takes
	// the old tempo back - no checkpoint of our own anywhere.
	Engine::getSong()->tempoModel().setValue(projectTempoFor(m_estimate->bpm));
	m_applied = true;
	hide();
}

void DetectTempoWindow::closeEvent(QCloseEvent* event)
{
	// Closing is hiding: the window stays alive and keeps its answer.
	hide();
	event->accept();
}

} // namespace lmms::gui
