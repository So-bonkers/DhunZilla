/*
 * SampleTrackExportTest.cpp - unit tests for sample tracks while a song is being
 *                             exported/rendered
 *
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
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

#include <QByteArray>
#include <QFile>
#include <QString>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <vector>

#include "AudioEngine.h"
#include "Engine.h"
#include "LmmsTypes.h"
#include "Sample.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StemBundle.h"
#include "StemImport.h"
#include "Track.h"

namespace {

//! Writes a tiny 16-bit PCM mono WAV (44100 Hz, `frames` frames) - decodable
//! by LMMS's sample loader, content does not matter.
bool writeWav(const QString& path, int frames)
{
	QByteArray out;
	auto append16 = [&out](quint16 v) {
		out.append(char(v & 0xff));
		out.append(char((v >> 8) & 0xff));
	};
	auto append32 = [&out](quint32 v) {
		out.append(char(v & 0xff));
		out.append(char((v >> 8) & 0xff));
		out.append(char((v >> 16) & 0xff));
		out.append(char((v >> 24) & 0xff));
	};

	const quint32 sampleRate = 44100;
	const quint32 dataSize = quint32(frames) * 2;

	out.append("RIFF", 4);
	append32(36 + dataSize);
	out.append("WAVE", 4);
	out.append("fmt ", 4);
	append32(16); // fmt chunk size
	append16(1); // PCM
	append16(1); // mono
	append32(sampleRate);
	append32(sampleRate * 2); // byte rate
	append16(2); // block align
	append16(16); // bits per sample
	out.append("data", 4);
	append32(dataSize);
	for (int i = 0; i < frames; ++i)
	{
		append16(quint16(1000 + (i * 7) % 1500));
	}

	QFile file(path);
	if (!file.open(QIODevice::WriteOnly))
	{
		return false;
	}
	file.write(out);
	return true;
}

//! A bundle with a single stem whose WAV must already exist in `dir`.
lmms::StemBundle makeBundle(const QString& dir, const QString& name)
{
	lmms::StemBundle bundle;
	bundle.sampleRate = 44100;
	bundle.channels = 1;
	lmms::StemBundleEntry entry;
	entry.name = name;
	entry.filePath = dir + "/" + name + ".wav";
	entry.frames = 44100;
	bundle.stems.push_back(entry);
	return bundle;
}

} // namespace

class SampleTrackExportTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		using namespace lmms;
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	// While an export is running, the notifications that belong to interactive
	// playback must not drop the clip's playing state: that is what makes a
	// render of a sample track non-repeatable (a hole of silence of at least one
	// period, plus a re-trigger from a rounded frame position). Outside an
	// export, both still clear it.
	void exportIgnoresPlaybackNotifications()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeWav(dir.path() + "/stem.wav", 44100));

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		QCOMPARE(addStemTracks(makeBundle(dir.path(), "stem"), song), 1);
		auto track = static_cast<SampleTrack*>(song->tracks()[tracksBefore]);
		QCOMPARE(static_cast<int>(track->type()), static_cast<int>(Track::Type::Sample));
		QCOMPARE(track->numOfClips(), 1);
		auto clip = static_cast<SampleClip*>(track->getClips().front());

		// the slot a playback notification lands in (it is connected to the
		// song's playbackStateChanged() and playbackPositionJumped() signals, to
		// the clip's dataChanged() and to the track's muted model)
		const auto notifyClip = [clip] {
			QVERIFY(QMetaObject::invokeMethod(clip, "playbackPositionChanged"));
		};
		// ... and the real signal path into that slot
		const auto notifySong = [song] {
			QVERIFY(QMetaObject::invokeMethod(song, "playbackStateChanged"));
		};

		// No export running: all three clear the flag, as always.
		clip->setIsPlaying(true);
		QVERIFY(clip->isPlaying());
		notifyClip();
		QVERIFY2(!clip->isPlaying(), "playbackPositionChanged() did not clear the clip");
		clip->setIsPlaying(true);
		track->updateClips();
		QVERIFY2(!clip->isPlaying(), "updateClips() did not clear the clip");
		clip->setIsPlaying(true);
		notifySong();
		QVERIFY2(!clip->isPlaying(), "playbackStateChanged() did not reach the clip's slot");

		// Export running: neither may touch it.
		song->startExport();
		QVERIFY(song->isExporting());
		clip->setIsPlaying(true);
		QVERIFY(clip->isPlaying());
		notifyClip();
		QVERIFY2(clip->isPlaying(), "playbackPositionChanged() cleared the clip during an export");
		track->updateClips();
		QVERIFY2(clip->isPlaying(), "updateClips() cleared the clip during an export");

		// The same through the real signal path - that is how the notification
		// reaches the clip mid-render in the first place.
		clip->setIsPlaying(true);
		notifySong();
		QVERIFY2(clip->isPlaying(), "playbackStateChanged() cleared the clip during an export");

		song->stopExport();
		QVERIFY(!song->isExporting());

		// Export over: both clear the flag again.
		clip->setIsPlaying(true);
		notifyClip();
		QVERIFY2(!clip->isPlaying(), "playbackPositionChanged() did not clear the clip after the export");
		clip->setIsPlaying(true);
		track->updateClips();
		QVERIFY2(!clip->isPlaying(), "updateClips() did not clear the clip after the export");

		// Leave the song as we found it for the next test function.
		Engine::audioEngine()->removePlayHandlesOfTypes(track, PlayHandle::Type::SamplePlayHandle);
	}

	// A SamplePlayHandle plays the sample window it was constructed with. Moving
	// the sample's start- and end-frame afterwards - which SampleTrack::play()
	// does when it re-triggers a clip - must not change the length of a playback
	// that has already started.
	void sampleWindowFixedAtConstruction()
	{
		using namespace lmms;

		const f_cnt_t window = 4410;
		std::vector<SampleFrame> data(window + 1000);
		for (std::size_t i = 0; i < data.size(); ++i)
		{
			const auto v = sample_t(std::sin(double(i) / 8.0));
			data[i].setLeft(v);
			data[i].setRight(v);
		}

		Sample sample(data.data(), data.size(), 44100);
		sample.setStartFrame(0);
		sample.setEndFrame(window);

		SamplePlayHandle handle(&sample, false);
		QCOMPARE(handle.totalFrames(), window);

		// A re-trigger moves the window: 918 = 2 ticks at 120 bpm and 44.1 kHz.
		sample.setStartFrame(918);
		QCOMPARE(sample.startFrame(), 918);
		QCOMPARE(sample.endFrame(), int(window));
		QCOMPARE(handle.totalFrames(), window);

		// ... and the handle still plays its whole window, one period at a time.
		const f_cnt_t framesPerPeriod = Engine::audioEngine()->framesPerPeriod();
		const f_cnt_t periods = (window + framesPerPeriod - 1) / framesPerPeriod;
		QVERIFY(periods > 1);

		std::vector<SampleFrame> buffer(framesPerPeriod);
		for (f_cnt_t period = 0; period + 1 < periods; ++period)
		{
			handle.play(buffer.data());
			QCOMPARE(handle.framesDone(), (period + 1) * framesPerPeriod);
			QVERIFY2(!handle.isFinished(), "handle finished before playing its window");
		}
		handle.play(buffer.data());
		QVERIFY2(handle.isFinished(), "handle not finished after playing its window");
		QVERIFY(handle.framesDone() >= window);
	}
};

QTEST_GUILESS_MAIN(SampleTrackExportTest)

#include "SampleTrackExportTest.moc"
