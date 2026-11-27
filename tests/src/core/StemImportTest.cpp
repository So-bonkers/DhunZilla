/*
 * StemImportTest.cpp - unit tests for lmms::addStemTracks()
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

#include <vector>

#include "Engine.h"
#include "Mixer.h"
#include "PathUtil.h"
#include "SampleClip.h"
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

struct StemSpec
{
	QString name;
	int frames;
};

//! Builds a bundle with one stem per spec; the WAVs must already exist in `dir`.
lmms::StemBundle makeBundle(const QString& dir, const std::vector<StemSpec>& specs)
{
	lmms::StemBundle bundle;
	bundle.sampleRate = 44100;
	bundle.channels = 1;
	for (const auto& spec : specs)
	{
		lmms::StemBundleEntry entry;
		entry.name = spec.name;
		entry.filePath = dir + "/" + spec.name + ".wav";
		entry.frames = spec.frames;
		bundle.stems.push_back(entry);
	}
	return bundle;
}

} // namespace

class StemImportTest : public QObject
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

	// A 2-stem bundle adds 2 sample tracks named after the stems, in bundle
	// order, on new mixer channels named after the stems with one send to
	// master, each with one clip at position 0 holding the stem's WAV.
	void twoStems()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeWav(dir.path() + "/drums.wav", 44100));
		QVERIFY(writeWav(dir.path() + "/bass.wav", 22050));
		const auto bundle = makeBundle(dir.path(), {{"drums", 44100}, {"bass", 22050}});

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = Engine::mixer()->numChannels();

		QCOMPARE(addStemTracks(bundle, song), 2);

		const auto& tracks = song->tracks();
		QCOMPARE(static_cast<int>(tracks.size()), tracksBefore + 2);
		for (std::size_t i = 0; i < bundle.stems.size(); ++i)
		{
			Track* track = tracks[tracksBefore + int(i)];
			QCOMPARE(static_cast<int>(track->type()),
				static_cast<int>(Track::Type::Sample));
			QCOMPARE(track->name(), bundle.stems[i].name);

			// Routed to a NEW mixer channel named after the stem...
			// createChannel() returns the index the channel has before it is
			// appended, so the i-th new channel sits at channelsBefore + i.
			auto sampleTrack = static_cast<SampleTrack*>(track);
			const int channelIndex = channelsBefore + int(i);
			QCOMPARE(sampleTrack->mixerChannelModel()->value(), channelIndex);
			MixerChannel* channel = Engine::mixer()->mixerChannel(channelIndex);
			QCOMPARE(channel->m_name, bundle.stems[i].name);

			// ... with exactly one send, to master, amount 1.0.
			QCOMPARE(static_cast<int>(channel->m_sends.size()), 1);
			MixerRoute* send = channel->m_sends.front();
			QCOMPARE(int(send->receiverIndex()), 0);
			QCOMPARE(send->amount()->value(), 1.0f);

			// One clip at position 0, holding the stem's file, auto-resized
			// to the sample's length. LMMS may shorten the stored path to a
			// "prefix:" form, so compare the absolute forms.
			QCOMPARE(track->numOfClips(), 1);
			auto clip = static_cast<SampleClip*>(track->getClips().front());
			QCOMPARE(clip->startPosition().getTicks(), 0);
			QCOMPARE(PathUtil::toAbsolute(clip->sampleFile()),
				PathUtil::toAbsolute(bundle.stems[i].filePath));
			QCOMPARE(clip->length().getTicks(), clip->sampleLength().getTicks());
			QVERIFY(clip->length().getTicks() > 0);
		}
	}

	// An empty bundle returns 0 and adds no track and no channel.
	void emptyBundle()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = Engine::mixer()->numChannels();

		const StemBundle bundle;
		QCOMPARE(addStemTracks(bundle, song), 0);

		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(int(Engine::mixer()->numChannels()), channelsBefore);
	}
};

QTEST_GUILESS_MAIN(StemImportTest)

#include "StemImportTest.moc"
