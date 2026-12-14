/*
 * GenerateMusicWindow.cpp - the "Generate music..." window: describe music,
 *                           get one ACE Music song as a new sample track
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

#include "GenerateMusicWindow.h"

#include <climits>

#include <QAction>
#include <QCheckBox>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "Engine.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

namespace lmms::gui
{

namespace
{

constexpr int MinBpm = 30;
constexpr int MaxBpm = 300;
constexpr double DecodingFraction = 0.99;
constexpr int TrackNameLength = 40;

} // namespace


GenerateMusicWindow::GenerateMusicWindow(const AceMusicSettings& settings, QWidget* parent) :
	QWidget(parent),
	m_settings(settings),
	m_watcherProgram(QCoreApplication::applicationFilePath()),
	m_client(new AceMusicClient(this))
{
	setWindowFlags(Qt::Window);
	setWindowTitle(tr("Generate music"));

	auto form = new QFormLayout;

	m_description = new QPlainTextEdit;
	m_description->setObjectName("description");
	m_description->setPlaceholderText(tr("What the music should be like (required)"));
	form->addRow(tr("Description"), m_description);

	m_lyrics = new QPlainTextEdit;
	m_lyrics->setObjectName("lyrics");
	m_lyrics->setPlaceholderText(tr("Empty: instrumental, no vocals"));
	form->addRow(tr("Lyrics"), m_lyrics);

	m_length = new QSpinBox;
	m_length->setObjectName("length");
	m_length->setRange(10, 600);
	m_length->setValue(60);
	m_length->setSuffix(QStringLiteral(" s"));
	form->addRow(tr("Length"), m_length);

	auto tempoRow = new QHBoxLayout;
	m_tempo = new QSpinBox;
	m_tempo->setObjectName("tempo");
	m_tempo->setRange(10, 999);
	m_tempo->setValue(Engine::getSong()->getTempo());
	m_tempo->setEnabled(false);
	m_useProjectTempo = new QCheckBox(tr("Use project tempo"));
	m_useProjectTempo->setObjectName("useProjectTempo");
	m_useProjectTempo->setChecked(true);
	tempoRow->addWidget(m_tempo);
	tempoRow->addWidget(m_useProjectTempo);
	form->addRow(tr("Tempo"), tempoRow);

	m_beatsPerBar = new QSpinBox;
	m_beatsPerBar->setObjectName("beatsPerBar");
	m_beatsPerBar->setRange(1, 32);
	m_beatsPerBar->setValue(Engine::getSong()->getTimeSigModel().getNumerator());
	form->addRow(tr("Beats per bar"), m_beatsPerBar);

	m_key = new QLineEdit;
	m_key->setObjectName("key");
	m_key->setPlaceholderText(tr("Empty: the model decides"));
	form->addRow(tr("Key"), m_key);

	m_seed = new QSpinBox;
	m_seed->setObjectName("seed");
	m_seed->setRange(-1, INT_MAX);
	m_seed->setValue(-1);
	m_seed->setSpecialValueText(tr("Random"));
	form->addRow(tr("Seed"), m_seed);

	m_progress = new QProgressBar;
	m_progress->setObjectName("progress");
	m_progress->setRange(0, 100);
	m_progress->setValue(0);

	m_stage = new QLabel;
	m_stage->setObjectName("stage");
	m_stage->setTextFormat(Qt::PlainText);

	m_error = new QLabel;
	m_error->setObjectName("error");
	m_error->setTextFormat(Qt::PlainText);
	m_error->setWordWrap(true);

	m_generate = new QPushButton(tr("Generate"));
	m_generate->setObjectName("generate");
	m_cancel = new QPushButton(tr("Cancel"));
	m_cancel->setObjectName("cancel");
	auto buttons = new QHBoxLayout;
	buttons->addStretch();
	buttons->addWidget(m_generate);
	buttons->addWidget(m_cancel);

	m_credit = new QLabel(QStringLiteral(
		"Music generation by <a href=\"https://acemusic.ai\">ACE Music</a>"));
	m_credit->setObjectName("credit");
	m_credit->setTextFormat(Qt::RichText);
	m_credit->setOpenExternalLinks(true);

	auto layout = new QVBoxLayout(this);
	layout->addLayout(form);
	layout->addWidget(m_progress);
	layout->addWidget(m_stage);
	layout->addWidget(m_error);
	layout->addLayout(buttons);
	layout->addWidget(m_credit);

	connect(m_description, &QPlainTextEdit::textChanged, this, [this]() { updateButtons(); });
	connect(m_useProjectTempo, &QCheckBox::toggled, this,
		[this](bool checked) { useProjectTempoChanged(checked); });
	connect(m_generate, &QPushButton::clicked, this, [this]() { generate(); });
	connect(m_cancel, &QPushButton::clicked, this, [this]() { cancel(); });

	connect(m_client, &AceMusicClient::progress, this,
		[this](const QString& stage, double fraction) { onProgress(stage, fraction); });
	connect(m_client, &AceMusicClient::finished, this,
		[this](const QString& path) { onFinished(path); });
	connect(m_client, &AceMusicClient::failed, this,
		[this](const QString& message) { onFailed(message); });

	updateButtons();
}


void GenerateMusicWindow::setWatcherProgram(const QString& program)
{
	m_watcherProgram = program;
}


bool GenerateMusicWindow::isRunning() const
{
	return m_running;
}


AceMusicRequest GenerateMusicWindow::request() const
{
	AceMusicRequest result;
	result.caption = m_description->toPlainText().trimmed();
	result.lyrics = m_lyrics->toPlainText();
	result.duration = m_length->value();
	result.seed = m_seed->value();

	const int bpm = m_useProjectTempo->isChecked()
		? static_cast<int>(Engine::getSong()->getTempo())
		: m_tempo->value();
	result.bpm = (bpm >= MinBpm && bpm <= MaxBpm) ? bpm : 0;

	result.timesignature = m_beatsPerBar->value();
	result.keyscale = m_key->text().trimmed();
	return result;
}


QString GenerateMusicWindow::outputFolder(const QString& projectFile, const AceMusicSettings& settings)
{
	return projectFile.isEmpty() ? settings.out : QFileInfo(projectFile).absolutePath();
}


QString GenerateMusicWindow::outputFileFor(const QString& folder, const QDateTime& time)
{
	const QString stamp = time.toString(QStringLiteral("yyyyMMdd-HHmmss"));
	const auto taken = [](const QString& path)
	{
		const QFileInfo info(path);
		return info.exists() || info.isSymLink();
	};

	QString path = QStringLiteral("%1/ace-%2.wav").arg(folder, stamp);
	for (int n = 2; taken(path); ++n)
	{
		path = QStringLiteral("%1/ace-%2-%3.wav").arg(folder, stamp).arg(n);
	}
	return path;
}


QString GenerateMusicWindow::trackNameFor(const QString& description)
{
	return description.simplified().left(TrackNameLength).trimmed();
}


QAction* GenerateMusicWindow::addGenerateMusicAction(QMenu* menu, QWidget* parent)
{
	if (menu == nullptr)
	{
		return nullptr;
	}
	QAction* action = menu->addAction(tr("Generate music..."));
	QPointer<QWidget> owner(parent);
	connect(action, &QAction::triggered, menu, [owner]() { openGenerateMusic(owner); });
	return action;
}


GenerateMusicWindow* GenerateMusicWindow::openGenerateMusic(QWidget* parent)
{
	GenerateMusicWindow* window = nullptr;
	if (parent != nullptr)
	{
		const auto children = parent->findChildren<GenerateMusicWindow*>(
			QString(), Qt::FindDirectChildrenOnly);
		if (!children.isEmpty())
		{
			window = children.first();
		}
	}
	if (window == nullptr)
	{
		window = new GenerateMusicWindow(AceMusicSettings::fromEnvironment(), parent);
	}
	window->show();
	window->raise();
	return window;
}


void GenerateMusicWindow::generate()
{
	if (m_running || m_description->toPlainText().trimmed().isEmpty())
	{
		return;
	}

	if (m_useProjectTempo->isChecked())
	{
		m_tempo->setValue(Engine::getSong()->getTempo());
	}
	const AceMusicRequest song = request();
	m_trackName = trackNameFor(m_description->toPlainText());
	const QString folder = outputFolder(Engine::getSong()->projectFileName(), m_settings);
	const QString file = outputFileFor(folder, QDateTime::currentDateTime());
	QDir().mkpath(folder);

	m_running = true;
	const int take = ++m_take;
	m_error->clear();
	m_stage->setText(tr("Starting ACE Music..."));
	m_progress->setValue(0);
	updateButtons();

	auto service = new AceMusicService(m_settings, this);
	connect(service, &AceMusicService::ready, this, [this, service, song, file, take]()
	{
		// a service this window started is always watched, even when its
		// take was cancelled meanwhile
		service->startWatcher(m_watcherProgram);
		service->deleteLater();
		if (take == m_take && m_running)
		{
			startClient(song, file);
		}
	});
	connect(service, &AceMusicService::failed, this, [this, service, take](const QString& message)
	{
		QString text = message;
		if (message.startsWith(QStringLiteral("ACE Music did not start: ")))
		{
			for (const QString& line : service->lastOutput())
			{
				text += QStringLiteral("\n  ") + line;
			}
		}
		service->deleteLater();
		if (take == m_take && m_running)
		{
			failTake(text);
		}
	});
	service->ensureRunning();
}


void GenerateMusicWindow::startClient(const AceMusicRequest& song, const QString& file)
{
	m_stage->setText(tr("Planning"));
	m_client->setBaseUrl(m_settings.baseUrl());
	m_client->generate(song, file);
}


void GenerateMusicWindow::cancel()
{
	if (!m_running)
	{
		return;
	}
	m_running = false;
	++m_take;
	if (m_client->isBusy())
	{
		++m_staleEndings;
		m_client->cancel();
	}
	m_error->setText(tr("Cancelled"));
	m_stage->clear();
	m_progress->setValue(0);
	updateButtons();
}


void GenerateMusicWindow::closeEvent(QCloseEvent* event)
{
	cancel();
	hide();
	event->accept();
}


void GenerateMusicWindow::updateButtons()
{
	m_generate->setEnabled(!m_running && !m_description->toPlainText().trimmed().isEmpty());
	m_cancel->setEnabled(m_running);
}


void GenerateMusicWindow::useProjectTempoChanged(bool checked)
{
	m_tempo->setEnabled(!checked);
	if (checked)
	{
		m_tempo->setValue(Engine::getSong()->getTempo());
	}
}


void GenerateMusicWindow::onProgress(const QString& stage, double fraction)
{
	if (!m_running)
	{
		return;
	}
	m_progress->setValue(qRound(fraction * 100));
	if (stage != QLatin1String("music"))
	{
		m_stage->setText(tr("Planning"));
	}
	else
	{
		m_stage->setText(fraction >= DecodingFraction ? tr("Decoding") : tr("Writing music"));
	}
}


void GenerateMusicWindow::onFinished(const QString& path)
{
	if (!m_running)
	{
		return;
	}

	Song* song = Engine::getSong();
	song->addJournalCheckPoint();
	auto track = static_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
	track->setName(m_trackName);
	auto clip = static_cast<SampleClip*>(track->createClip(TimePos(0)));
	clip->setSampleFile(path);

	m_running = false;
	m_stage->setText(tr("Done"));
	m_progress->setValue(100);
	updateButtons();
}


void GenerateMusicWindow::onFailed(const QString& message)
{
	if (m_staleEndings > 0 && message == QLatin1String("Cancelled"))
	{
		// the ending of a song that was cancelled earlier
		--m_staleEndings;
		return;
	}
	if (!m_running)
	{
		return;
	}
	failTake(message);
}


void GenerateMusicWindow::failTake(const QString& message)
{
	m_running = false;
	m_error->setText(message);
	m_stage->clear();
	m_progress->setValue(0);
	updateButtons();
}

} // namespace lmms::gui
