/*
 * RemoveNoiseWindowTest.cpp - tests of the "Remove noise" window and of the
 *                             context-menu item that opens it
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

#include <QtTest>

#include <cmath>
#include <vector>

#include <sndfile.h>

#include <QAction>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>

#include "RemoveNoiseWindow.h"

#include "Engine.h"
#include "PathUtil.h"
#include "ProjectJournal.h"
#include "ReduceNoise.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace {

constexpr int rate = 44100;

//! Writes a 16-bit stereo WAV of a quiet noise with a tone in its second half.
bool writeWav(const QString& path, int frames, int sampleRate = rate)
{
	auto info = SF_INFO{};
	info.samplerate = sampleRate;
	info.channels = 2;
	info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
	SNDFILE* f = sf_open(path.toLocal8Bit().constData(), SFM_WRITE, &info);
	if (!f) { return false; }
	std::vector<short> data(std::size_t(frames) * 2);
	unsigned seed = 12345;
	for (int i = 0; i < frames; ++i)
	{
		seed = seed * 1664525u + 1013904223u;
		const double noise = (double((seed >> 8) & 0xffff) / 65535.0 - 0.5) * 0.02;
		const double tone = i > frames / 2 ? 0.5 * std::sin(2.0 * M_PI * 440.0 * i / sampleRate) : 0.0;
		data[std::size_t(i) * 2] = short((noise + tone) * 32767.0);
		data[std::size_t(i) * 2 + 1] = short((noise - tone) * 32767.0);
	}
	const bool ok = sf_writef_short(f, data.data(), frames) == frames;
	sf_close(f);
	return ok;
}

SampleClip* newClip(const QString& file)
{
	auto track = static_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	auto clip = static_cast<SampleClip*>(track->createClip(TimePos(96)));
	if (!file.isEmpty()) { clip->setSampleFile(file); }
	return clip;
}

QPushButton* applyButton(RemoveNoiseWindow* w) { return w->findChildren<QPushButton*>().value(0); }

} // namespace

class RemoveNoiseWindowTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void the_item_is_disabled_for_a_clip_without_a_sample()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString wav = dir.path() + "/a.wav";
		QVERIFY(writeWav(wav, 8192));

		QMenu menu;
		RemoveNoiseWindow::addRemoveNoiseAction(&menu, newClip(QString()), nullptr);
		RemoveNoiseWindow::addRemoveNoiseAction(&menu, nullptr, nullptr);
		RemoveNoiseWindow::addRemoveNoiseAction(&menu, newClip(wav), nullptr);
		RemoveNoiseWindow::addRemoveNoiseAction(nullptr, nullptr, nullptr);
		QCOMPARE(menu.actions().count(), 3);
		QCOMPARE(menu.actions()[0]->text(), QString("Remove noise"));
		QVERIFY(!menu.actions()[0]->isEnabled());
		QVERIFY(!menu.actions()[1]->isEnabled());
		QVERIFY(menu.actions()[2]->isEnabled());

		QVERIFY(RemoveNoiseWindow::startRemoveNoise(nullptr, nullptr) == nullptr);
		QWidget parent;
		auto w = RemoveNoiseWindow::startRemoveNoise(newClip(wav), &parent);
		QVERIFY(w != nullptr);
		QVERIFY(w->isVisible());
		QCOMPARE(w->parentWidget(), &parent);
		QCOMPARE(w->windowTitle(), QString("Remove noise"));
		QCOMPARE(w->amountDb(), 20);
		QCOMPARE(w->amountText(), QString("Amount: 20 dB"));
		QVERIFY(w->messageText().isEmpty());
		QCOMPARE(w->layout()->count(), 4);
		auto slider = w->findChild<QSlider*>();
		QCOMPARE(slider->minimum(), 0);
		QCOMPARE(slider->maximum(), 60);
		w->setAmountDb(99);
		QCOMPARE(w->amountDb(), 60);
		QCOMPARE(w->amountText(), QString("Amount: 60 dB"));
		w->setAmountDb(-5);
		QCOMPARE(w->amountDb(), 0);
		w->close();
		QVERIFY(!w->isVisible());
		w->show();
		QVERIFY(w->isVisible());
	}

	void the_file_name_is_numbered_and_never_overwrites()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QTemporaryDir proj;
		QVERIFY(proj.isValid());
		const QString d = dir.path();

		// unsaved project: next to the sample, last dot only
		QCOMPARE(RemoveNoiseWindow::outputFileFor(d + "/take.01.wav", QString()), d + "/take.01-denoised.wav");
		QCOMPARE(RemoveNoiseWindow::outputFileFor(d + "/Voice.FLAC", QString()), d + "/Voice-denoised.wav");
		// saved project: next to the project
		QCOMPARE(RemoveNoiseWindow::outputFileFor(d + "/a.wav", proj.path() + "/song.mmp"), proj.path() + "/a-denoised.wav");

		QVERIFY(QFile(d + "/a-denoised.wav").open(QIODevice::WriteOnly));
		QCOMPARE(RemoveNoiseWindow::outputFileFor(d + "/a.wav", QString()), d + "/a-denoised-2.wav");
		QVERIFY(QDir(d).mkdir("a-denoised-2.wav")); // a directory counts as well
		QVERIFY(QFile(d + "/a-denoised-3.wav").open(QIODevice::WriteOnly));
		QCOMPARE(RemoveNoiseWindow::outputFileFor(d + "/a.wav", QString()), d + "/a-denoised-4.wav");
	}

	void apply_adds_a_new_track_and_mutes_the_original()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString wav = dir.path() + "/take.wav";
		QVERIFY(writeWav(wav, 4 * rate, 48000));

		SampleClip* original = newClip(wav);
		original->changeLength(TimePos(192));
		original->setStartTimeOffset(TimePos(7));
		original->setAutoResize(false);
		const auto length = original->length();
		const int tracks = int(Engine::getSong()->tracks().size());

		RemoveNoiseWindow w(original);
		w.show();
		w.setAmountDb(30);
		const auto& buffer = original->sample().buffer();
		const auto expected = reduceNoise(buffer.data(), buffer.size(), buffer.sampleRate(), 30);
		QVERIFY(expected.has_value());

		applyButton(&w)->click();
		QVERIFY(w.isApplied());
		QVERIFY(!w.isVisible());
		QVERIFY(w.messageText().isEmpty());
		QCOMPARE(int(Engine::getSong()->tracks().size()), tracks + 1);

		const QString out = dir.path() + "/take-denoised.wav";
		QVERIFY(QFile::exists(out));
		auto info = SF_INFO{};
		SNDFILE* f = sf_open(out.toLocal8Bit().constData(), SFM_READ, &info);
		QVERIFY(f);
		QCOMPARE(info.channels, 2);
		QCOMPARE(info.samplerate, 48000);
		QCOMPARE(int(info.format & SF_FORMAT_SUBMASK), int(SF_FORMAT_FLOAT));
		QCOMPARE(sf_count_t(info.frames), sf_count_t(expected->size()));
		std::vector<float> back(std::size_t(info.frames) * 2);
		sf_readf_float(f, back.data(), info.frames);
		sf_close(f);
		for (std::size_t i = 0; i < expected->size(); ++i)
		{
			QVERIFY((*expected)[i].left() == back[i * 2] && (*expected)[i].right() == back[i * 2 + 1]);
		}

		auto track = static_cast<SampleTrack*>(Engine::getSong()->tracks().back());
		QCOMPARE(track->name(), QString("take-denoised"));
		QVERIFY(track != original->getTrack());
		QCOMPARE(track->mixerChannelModel()->value(),
			static_cast<SampleTrack*>(original->getTrack())->mixerChannelModel()->value());
		QCOMPARE(int(track->getClips().size()), 1);
		auto clip = static_cast<SampleClip*>(track->getClips().front());
		QCOMPARE(int(clip->startPosition()), 96);
		QCOMPARE(int(clip->length()), int(length));
		QCOMPARE(int(clip->startTimeOffset()), 7);
		QCOMPARE(clip->getAutoResize(), false);
		QVERIFY(!clip->isMuted());
		QVERIFY(!track->isMuted());

		QVERIFY(original->isMuted());
		QCOMPARE(original->sampleFile(), PathUtil::toShortestRelative(wav));
		QCOMPARE(int(original->length()), int(length));

		// Apply works once per window
		applyButton(&w)->click();
		QCOMPARE(int(Engine::getSong()->tracks().size()), tracks + 1);

		// one undo unmutes the original and leaves the new track
		Engine::projectJournal()->undo();
		QVERIFY(!original->isMuted());
		QCOMPARE(int(Engine::getSong()->tracks().size()), tracks + 1);

		// a second window is a second Apply
		RemoveNoiseWindow second(original);
		applyButton(&second)->click();
		QVERIFY(second.isApplied());
		QVERIFY(QFile::exists(dir.path() + "/take-denoised-2.wav"));
		QCOMPARE(int(Engine::getSong()->tracks().size()), tracks + 2);
	}

	void errors_show_one_message_and_change_nothing()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString tooShort = dir.path() + "/short.wav";
		QVERIFY(writeWav(tooShort, 1000));
		const QString good = dir.path() + "/good.wav";
		QVERIFY(writeWav(good, 8192));

		const int tracks = int(Engine::getSong()->tracks().size());

		// too short
		SampleClip* shortClip = newClip(tooShort);
		const int tracksWithClip = int(Engine::getSong()->tracks().size());
		RemoveNoiseWindow w(shortClip);
		w.show();
		applyButton(&w)->click();
		const QString tooShortMsg = "No noise removed: the sample is too short or cannot be cleaned.";
		QCOMPARE(w.messageText(), tooShortMsg);
		QVERIFY(!w.isApplied());
		QVERIFY(w.isVisible());
		QVERIFY(!shortClip->isMuted());
		QCOMPARE(int(Engine::getSong()->tracks().size()), tracksWithClip);
		QVERIFY(!QFile::exists(dir.path() + "/short-denoised.wav"));
		applyButton(&w)->click();
		QCOMPARE(w.messageText(), tooShortMsg);

		// write failure: the sample's folder is read-only
		QTemporaryDir ro;
		QVERIFY(ro.isValid());
		const QString roWav = ro.path() + "/good.wav";
		QVERIFY(writeWav(roWav, 8192));
		SampleClip* goodClip = newClip(roWav);
		const int tracksNow = int(Engine::getSong()->tracks().size());
		RemoveNoiseWindow w2(goodClip);
		w2.show();
		QVERIFY(QFile::setPermissions(ro.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
		const QString failMsg = "Could not write the cleaned file: " + ro.path() + "/good-denoised.wav";
		applyButton(&w2)->click();
		if (QFile::exists(ro.path() + "/good-denoised.wav"))
		{
			QFile::setPermissions(ro.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
			QSKIP("the folder is writable despite its permissions (running as root?)");
		}
		QCOMPARE(w2.messageText(), failMsg);
		QVERIFY(!w2.isApplied());
		QVERIFY(w2.isVisible());
		QVERIFY(!goodClip->isMuted());
		QCOMPARE(int(Engine::getSong()->tracks().size()), tracksNow);
		// the folder becomes writable: the same window tries again
		QVERIFY(QFile::setPermissions(ro.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
		applyButton(&w2)->click();
		QVERIFY(w2.isApplied());
		QVERIFY(w2.messageText().isEmpty());
		QCOMPARE(int(Engine::getSong()->tracks().size()), tracksNow + 1);
		Q_UNUSED(tracks);
	}

	void a_deleted_clip_gives_a_message()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString wav = dir.path() + "/a.wav";
		QVERIFY(writeWav(wav, 8192));
		SampleClip* clip = newClip(wav);
		RemoveNoiseWindow w(clip);
		w.show();
		delete clip;
		applyButton(&w)->click();
		QCOMPARE(w.messageText(), QString("The clip has no sample any more."));
		QVERIFY(!w.isApplied());
		QVERIFY(w.isVisible());
	}
};

QTEST_MAIN(RemoveNoiseWindowTest)
#include "RemoveNoiseWindowTest.moc"
