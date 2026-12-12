/*
 * RemoveNoiseWindow.cpp - implementation of the noise removal window and of
 *                         the sample clip's "Remove noise" context-menu item
 *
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

#include "RemoveNoiseWindow.h"

#include <sndfile.h>

#include <vector>

#include <QAction>
#include <QCloseEvent>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>

#include "DetectTempoWindow.h"
#include "Engine.h"
#include "Mixer.h"
#include "PathUtil.h"
#include "ReduceNoise.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

namespace lmms::gui
{

namespace
{
constexpr int MaxAmountDb = 60;

//! Writes stereo 32-bit float WAV frames to a file that must not exist yet;
//! anything half-written is removed again.
bool writeCleanedFile(const QString& path, const std::vector<SampleFrame>& frames, int sampleRate)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
	{
		return false;
	}

	std::vector<float> interleaved;
	interleaved.reserve(frames.size() * 2);
	for (const SampleFrame& frame : frames)
	{
		interleaved.push_back(frame.left());
		interleaved.push_back(frame.right());
	}

	auto info = SF_INFO{};
	info.samplerate = sampleRate;
	info.channels = 2;
	info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
	info.sections = 1;
	info.seekable = 0;

	SNDFILE* sndFile = sf_open_fd(file.handle(), SFM_WRITE, &info, false);
	if (sndFile == nullptr || sf_error(sndFile) != 0)
	{
		if (sndFile != nullptr) { sf_close(sndFile); }
		file.close();
		file.remove();
		return false;
	}

	const sf_count_t written = sf_writef_float(sndFile, interleaved.data(),
		static_cast<sf_count_t>(frames.size()));
	const bool closed = sf_close(sndFile) == 0;
	file.close();

	if (written != static_cast<sf_count_t>(frames.size()) || !closed)
	{
		file.remove();
		return false;
	}
	return true;
}
} // namespace

RemoveNoiseWindow::RemoveNoiseWindow(SampleClip* clip, QWidget* parent)
	: QWidget(parent),
	m_clip(clip),
	m_applied(false)
{
	setWindowTitle(tr("Remove noise"));
	// Its own window next to its parent, and never modal.
	setWindowFlags(Qt::Window);

	auto layout = new QVBoxLayout(this);
	m_amountLabel = new QLabel(this);
	m_slider = new QSlider(Qt::Horizontal, this);
	m_slider->setRange(0, MaxAmountDb);
	m_slider->setSingleStep(1);
	m_slider->setValue(DefaultAmountDb);
	m_messageLabel = new QLabel(this);
	m_messageLabel->setTextFormat(Qt::PlainText);
	m_applyButton = new QPushButton(tr("Apply"), this);
	layout->addWidget(m_amountLabel);
	layout->addWidget(m_slider);
	layout->addWidget(m_messageLabel);
	layout->addWidget(m_applyButton);

	auto showAmount = [this](int db) { m_amountLabel->setText(tr("Amount: %1 dB").arg(db)); };
	connect(m_slider, &QSlider::valueChanged, this, showAmount);
	showAmount(m_slider->value());
	connect(m_applyButton, &QPushButton::clicked, this, &RemoveNoiseWindow::applyNoiseRemoval);
}

int RemoveNoiseWindow::amountDb() const { return m_slider->value(); }
void RemoveNoiseWindow::setAmountDb(int db) { m_slider->setValue(db); }
QString RemoveNoiseWindow::amountText() const { return m_amountLabel->text(); }
QString RemoveNoiseWindow::messageText() const { return m_messageLabel->text(); }
bool RemoveNoiseWindow::isApplied() const { return m_applied; }

void RemoveNoiseWindow::addRemoveNoiseAction(QMenu* menu, SampleClip* clip, QWidget* parent)
{
	if (!menu)
	{
		return;
	}

	// Always there, usable only for a clip with a sample; adding it opens
	// nothing and writes nothing.
	QAction* action = menu->addAction(tr("Remove noise"));
	action->setEnabled(DetectTempoWindow::canDetectTempo(clip));
	QObject::connect(action, &QAction::triggered, menu,
		[clip, parent]() { startRemoveNoise(clip, parent); });
}

RemoveNoiseWindow* RemoveNoiseWindow::startRemoveNoise(SampleClip* clip, QWidget* parent)
{
	if (!DetectTempoWindow::canDetectTempo(clip))
	{
		return nullptr;
	}

	auto window = new RemoveNoiseWindow(clip, parent);
	window->show();
	return window;
}

QString RemoveNoiseWindow::outputFileFor(const QString& sampleFile, const QString& projectFile)
{
	const QString base = QFileInfo(sampleFile).completeBaseName();
	const QString folder = projectFile.isEmpty()
		? QFileInfo(sampleFile).absolutePath()
		: QFileInfo(projectFile).absolutePath();

	QString path = folder + "/" + base + "-denoised.wav";
	for (int n = 2; QFileInfo::exists(path); ++n)
	{
		path = folder + "/" + base + "-denoised-" + QString::number(n) + ".wav";
	}
	return path;
}

void RemoveNoiseWindow::applyNoiseRemoval()
{
	if (m_applied)
	{
		return;
	}

	SampleClip* original = m_clip;
	if (!original || !DetectTempoWindow::canDetectTempo(original))
	{
		m_messageLabel->setText(tr("The clip has no sample any more."));
		return;
	}

	// On this thread: it blocks for a moment on a long file, which is fine for
	// a one-off action and keeps every FFTW plan on the GUI thread.
	const SampleBuffer& buffer = original->sample().buffer();
	const auto cleaned = reduceNoise(buffer.data(), buffer.size(), buffer.sampleRate(), amountDb());
	if (!cleaned)
	{
		m_messageLabel->setText(tr("No noise removed: the sample is too short or cannot be cleaned."));
		return;
	}

	const QString path = outputFileFor(PathUtil::toAbsolute(original->sampleFile()),
		Engine::getSong()->projectFileName());
	if (!writeCleanedFile(path, *cleaned, int(buffer.sampleRate())))
	{
		m_messageLabel->setText(tr("Could not write the cleaned file: %1").arg(path));
		return;
	}

	// A new track after all others, on the original's mixer channel, holding
	// one clip that sits and plays exactly like the original.
	auto originalTrack = static_cast<SampleTrack*>(original->getTrack());
	auto track = static_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	track->setName(QFileInfo(path).completeBaseName());
	track->mixerChannelModel()->setValue(originalTrack->mixerChannelModel()->value());
	auto clip = static_cast<SampleClip*>(track->createClip(original->startPosition()));
	clip->setSampleFile(path);
	clip->setAutoResize(original->getAutoResize());
	clip->changeLength(original->length());
	clip->setStartTimeOffset(original->startTimeOffset());

	// The clip's own model journals the old value, so one undo unmutes it.
	original->setMuted(true);

	m_messageLabel->clear();
	m_applied = true;
	hide();
}

void RemoveNoiseWindow::closeEvent(QCloseEvent* event)
{
	// Closing is hiding: the window stays alive and applies nothing.
	hide();
	event->accept();
}

} // namespace lmms::gui
