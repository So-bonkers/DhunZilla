/*
 * NoteImportTest.cpp - unit tests for lmms::addNoteTrack()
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

#include <cmath>
#include <limits>
#include <tuple>
#include <vector>

#include <QCoreApplication>
#include <QString>
#include <QTemporaryDir>
#include <QtTest>

#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiFileReader.h"
#include "Mixer.h"
#include "Note.h"
#include "NoteImport.h"
#include "Song.h"
#include "Track.h"

namespace {

using namespace lmms;

//! The observable content of a note, as plain numbers.
struct NoteTicks
{
	int position;
	int length;
	int key;
	int volume;

	bool operator==(const NoteTicks& other) const = default;
	bool operator<(const NoteTicks& other) const
	{
		return std::tie(position, length, key, volume)
			< std::tie(other.position, other.length, other.key, other.volume);
	}
};

QString describe(const std::vector<NoteTicks>& notes)
{
	QString out;
	for (const auto& note : notes)
	{
		out += QString(" (%1,%2,%3,%4)").arg(note.position).arg(note.length)
			.arg(note.key).arg(note.volume);
	}
	return out;
}

//! The notes of the single clip of `track`, sorted - the order inside the clip
//! is LMMS's own, so a test compares the set, not the indices.
std::vector<NoteTicks> clipNotes(Track* track)
{
	Q_ASSERT(track != nullptr);
	Q_ASSERT(track->numOfClips() == 1);
	const auto& notes = static_cast<MidiClip*>(track->getClips().front())->notes();
	auto out = std::vector<NoteTicks>();
	for (const auto* note : notes)
	{
		out.push_back(NoteTicks{note->pos().getTicks(), note->length().getTicks(),
			note->key(), int(note->getVolume())});
	}
	std::sort(out.begin(), out.end());
	return out;
}

//! Empty when the single clip of `track` holds exactly `expected`, and a
//! description of the difference otherwise.
QByteArray noteMismatch(Track* track, const std::vector<NoteTicks>& expected)
{
	const auto got = clipNotes(track);
	if( got == expected )
	{
		return QByteArray();
	}
	return QStringLiteral( "expected%1, got%2" )
		.arg( describe( expected ), describe( got ) ).toUtf8();
}

MidiFileNote note(double start, double length, int key, double velocity,
	int channel = 0)
{
	return MidiFileNote{start, length, key, velocity, channel};
}

//! Everything the tests compare against before a call.
struct SongSnapshot
{
	std::vector<Track*> tracks;
	std::vector<int> clipsPerTrack;
	std::vector<QString> channelNames;
	int channelCount = 0;
	int tempo = 0;
};

SongSnapshot snapshot(Song* song)
{
	auto out = SongSnapshot();
	for (Track* track : song->tracks())
	{
		out.tracks.push_back(track);
		out.clipsPerTrack.push_back(track->numOfClips());
	}
	out.channelCount = Engine::mixer()->numChannels();
	for( int channel = 0; channel < out.channelCount; ++channel )
	{
		out.channelNames.push_back(Engine::mixer()->mixerChannel(channel)->m_name);
	}
	out.tempo = song->getTempo();
	return out;
}

} // namespace

class NoteImportTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		using namespace lmms;
		// A test binary sits in <build>/tests and the plugins are in
		// <build>/plugins; PluginFactory only looks next to the executable.
		qputenv("LMMS_PLUGIN_DIR",
			(QCoreApplication::applicationDirPath() + "/../plugins").toUtf8());
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	// One call adds exactly one instrument track named `name` after the
	// existing tracks, exactly one clip at position 0, and exactly one new
	// mixer channel named `name` with the default routing - one send to
	// master, amount 1.0, volume 1.0, unmuted - which the track is routed to.
	// The instrument is really TripleOscillator, not a DummyInstrument.
	void oneCallAddsOneTrackOneClipOneChannel()
	{
		Song* song = Engine::getSong();
		song->setTempo(120);
		const auto before = snapshot(song);

		QString error = QStringLiteral("untouched");
		QVERIFY(addNoteTrack({note(0.0, 0.5, 60, 1.0)}, "imported line", song, &error));
		// nothing is refused, so *error is not touched
		QCOMPARE(error, QStringLiteral("untouched"));

		const auto& tracks = song->tracks();
		QCOMPARE(int(tracks.size()), int(before.tracks.size()) + 1);
		// the new track comes after the existing ones, and they are the very
		// same objects still
		for (std::size_t i = 0; i < before.tracks.size(); ++i)
		{
			QCOMPARE(tracks[i], before.tracks[i]);
		}
		Track* track = tracks[before.tracks.size()];
		QCOMPARE(int(track->type()), int(Track::Type::Instrument));
		QCOMPARE(track->name(), QStringLiteral("imported line"));

		auto instrumentTrack = static_cast<InstrumentTrack*>(track);
		QCOMPARE(instrumentTrack->baseNote(), 69);
		// the plugin registered itself under exactly this name
		QCOMPARE(QString::fromUtf8(instrumentTrack->instrument()->descriptor()->name),
			QStringLiteral("tripleoscillator"));

		// exactly one new channel, at the end of the mixer channel list, named
		// after the track - and NOT channel 0 (master), which is what a channel
		// created after the track would have been clamped to
		const int newChannel = before.channelCount;
		QCOMPARE(int(Engine::mixer()->numChannels()), newChannel + 1);
		QCOMPARE(instrumentTrack->mixerChannelModel()->value(), newChannel);
		QVERIFY(instrumentTrack->mixerChannelModel()->value() != 0);
		MixerChannel* channel = Engine::mixer()->mixerChannel(newChannel);
		QCOMPARE(channel->m_name, QStringLiteral("imported line"));
		QCOMPARE(int(channel->m_sends.size()), 1);
		QCOMPARE(int(channel->m_sends.front()->receiverIndex()), 0);
		QCOMPARE(channel->m_sends.front()->amount()->value(), 1.0f);
		QCOMPARE(channel->m_volumeModel.value(), 1.0f);
		QCOMPARE(channel->m_muteModel.value(), false);

		// exactly one clip, at position 0
		QCOMPARE(track->numOfClips(), 1);
		auto clip = static_cast<MidiClip*>(track->getClips().front());
		QCOMPARE(clip->startPosition().getTicks(), 0);
		QCOMPARE(clip->length().getTicks(), 192);

		const auto expected = std::vector<NoteTicks>{{0, 48, 60, 100}};
		const auto mismatch = noteMismatch(track, expected);
		QVERIFY2(mismatch.isEmpty(), mismatch.constData());
	}

	// Seconds become the nearest whole tick at the tempo the song has when the
	// function is called, an exact half away from zero, with a minimum length
	// of one tick. The arithmetic is floating point (121 bpm), the time
	// signature plays no part (3/4), and the tempo is never changed.
	void secondsToTicks()
	{
		Song* song = Engine::getSong();

		struct Case
		{
			int tempo;
			MidiFileNote in;
			NoteTicks expected;
		};
		const auto cases = std::vector<Case>{
			// 120 bpm: 96 ticks/s
			{120, note(0.0, 0.5, 60, 1.0), {0, 48, 60, 100}},
			{120, note(0.5, 0.25, 60, 1.0), {48, 24, 60, 100}},
			// 100 bpm: 80 ticks/s
			{100, note(0.0, 0.5, 60, 1.0), {0, 40, 60, 100}},
			{100, note(0.5, 0.25, 60, 1.0), {40, 20, 60, 100}},
			// 200 bpm: 160 ticks/s, 0.015625 s is exactly 2.5 ticks and
			// becomes 3 - an exact half goes away from zero, not to even
			{200, note(0.0, 0.015625, 60, 1.0), {0, 3, 60, 100}},
			// a note shorter than one tick is still a note
			{120, note(0.0, 0.0, 60, 1.0), {0, 1, 60, 100}},
			{120, note(0.0, 0.001, 60, 1.0), {0, 1, 60, 100}},
			// 121 bpm: 96.8 ticks/s - integer arithmetic would give 960/480
			{121, note(0.0, 10.0, 60, 1.0), {0, 968, 60, 100}},
			{121, note(10.0, 5.0, 60, 1.0), {968, 484, 60, 100}},
		};

		for (const auto& testCase : cases)
		{
			song->setTempo(testCase.tempo);
			const int tempoBefore = song->getTempo();
			const auto before = static_cast<int>(song->tracks().size());

			QString error;
			QVERIFY2(addNoteTrack({testCase.in}, "ticks", song, &error),
				qPrintable(error));
			QCOMPARE(int(song->getTempo()), tempoBefore);

			const auto got = clipNotes(song->tracks()[before]);
			const auto expected = std::vector<NoteTicks>{testCase.expected};
			QVERIFY2(got == expected, qPrintable(
				QString("expected (%1), got").arg(describe(expected))
					+ describe(got)));
		}

		// the time signature plays no part: 0.5 s is 48 ticks at 120 bpm in
		// 3/4 as well (the clip length rule is LMMS's own and does use bars)
		song->setTempo(120);
		song->getTimeSigModel().setNumerator(3);
		song->getTimeSigModel().setDenominator(4);
		const int before = static_cast<int>(song->tracks().size());
		QVERIFY(addNoteTrack({note(0.0, 0.5, 60, 1.0)}, "three four", song));
		const auto inThreeFour = std::vector<NoteTicks>{{0, 48, 60, 100}};
		const auto threeFourMismatch = noteMismatch(song->tracks()[before], inThreeFour);
		QVERIFY2(threeFourMismatch.isEmpty(), threeFourMismatch.constData());
		song->getTimeSigModel().setNumerator(4);
		song->getTimeSigModel().setDenominator(4);

		// the clip keeps auto-resize: whole bars covering the last note end,
		// at least one bar (4/4: 192 ticks per bar)
		const int notesEndAt72 = static_cast<int>(song->tracks().size());
		QVERIFY(addNoteTrack({note(0.0, 0.375, 60, 1.0), note(0.25, 0.25, 64, 1.0)},
			"short clip", song));
		QCOMPARE(song->tracks()[notesEndAt72]->getClips().front()->length().getTicks(), 192);

		const int noteEndsAt240 = static_cast<int>(song->tracks().size());
		QVERIFY(addNoteTrack({note(0.0, 0.375, 60, 1.0), note(1.25, 1.25, 64, 1.0)},
			"longer clip", song));
		QCOMPARE(song->tracks()[noteEndsAt240]->getClips().front()->length().getTicks(), 384);
	}

	// The MIDI key number is the LMMS key number unchanged, and the velocity
	// becomes llround(velocity * 100) as the note's own volume.
	void keysAndVolumes()
	{
		Song* song = Engine::getSong();
		song->setTempo(120);
		const auto before = static_cast<int>(song->tracks().size());

		const auto notes = std::vector<MidiFileNote>{
			note(0.0, 0.5, 0, 1.0, 9),      // channel 9 is ignored
			note(0.5, 0.5, 69, 0.0, 3),
			note(1.0, 0.5, 127, 0.5),
			note(1.5, 0.5, 60, 1.0 / 127.0),
		};
		QVERIFY(addNoteTrack(notes, "keys", song));

		auto instrumentTrack = static_cast<InstrumentTrack*>(song->tracks()[before]);
		QCOMPARE(instrumentTrack->baseNote(), 69);
		const auto expected = std::vector<NoteTicks>{
			{0, 48, 0, 100},
			{48, 48, 69, 0},
			{96, 48, 127, 50},
			{144, 48, 60, 1},
		};
		const auto mismatch = noteMismatch(instrumentTrack, expected);
		QVERIFY2(mismatch.isEmpty(), mismatch.constData());
	}

	// Every rejection gives exactly the message in the spec: the first failing
	// row of the first bad note, notes walked in index order, 1-based index.
	void rejections()
	{
		Song* song = Engine::getSong();
		song->setTempo(120);

		const double nan = std::nan("");
		const double inf = std::numeric_limits<double>::infinity();

		struct Case
		{
			std::vector<MidiFileNote> notes;
			QString name;
			QString expected;
		};
		const auto cases = std::vector<Case>{
			{{}, QString(), QStringLiteral("track name must not be empty")},
			{{note(0.0, 0.5, 60, 1.0)}, QString(),
				QStringLiteral("track name must not be empty")},
			{{}, QStringLiteral("x"), QStringLiteral("no notes to add")},

			// row 3: a negative, a NaN and an +inf start
			{{note(-0.5, 0.5, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1: start must be a finite number of seconds at least 0")},
			{{note(nan, 0.5, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1: start must be a finite number of seconds at least 0")},
			{{note(inf, 0.5, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1: start must be a finite number of seconds at least 0")},

			// row 4
			{{note(0.0, -0.5, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1: length must be a finite number of seconds at least 0")},
			{{note(0.0, nan, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1: length must be a finite number of seconds at least 0")},
			{{note(0.0, inf, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1: length must be a finite number of seconds at least 0")},

			// row 5
			{{note(0.0, 0.5, -1, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1: key must be between 0 and 127")},
			{{note(0.0, 0.5, 128, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1: key must be between 0 and 127")},

			// row 6
			{{note(0.0, 0.5, 60, -0.1)}, QStringLiteral("x"),
				QStringLiteral("note 1: velocity must be a finite number between 0 and 1")},
			{{note(0.0, 0.5, 60, 1.1)}, QStringLiteral("x"),
				QStringLiteral("note 1: velocity must be a finite number between 0 and 1")},
			{{note(0.0, 0.5, 60, nan)}, QStringLiteral("x"),
				QStringLiteral("note 1: velocity must be a finite number between 0 and 1")},
			{{note(0.0, 0.5, 60, inf)}, QStringLiteral("x"),
				QStringLiteral("note 1: velocity must be a finite number between 0 and 1")},

			// row 7, at 120 bpm: an end past tick 2000000000
			{{note(20833334.0, 0.5, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1 is too far into the song")},
			// each in range, the sum is not: 1500000000 + 1500000000 ticks
			{{note(15625000.0, 15625000.0, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1 is too far into the song")},
			// a huge finite value is refused too - it must never reach llround
			{{note(1e300, 0.25, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1 is too far into the song")},
			{{note(0.0, 1e300, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1 is too far into the song")},

			// the walk is per note: rows 3 to 6 of a note come before its row
			// 7, an earlier note's row 7 beats a later note's row 3, and note
			// 1's row 5 beats note 2's row 3
			{{note(1e8, 0.25, 60, 1.5)}, QStringLiteral("x"),
				QStringLiteral("note 1: velocity must be a finite number between 0 and 1")},
			{{note(1e8, 0.25, 60, 1.0), note(-1.0, 0.25, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1 is too far into the song")},
			{{note(0.0, 0.5, 200, 1.0), note(-1.0, 0.5, 60, 1.0)}, QStringLiteral("x"),
				QStringLiteral("note 1: key must be between 0 and 127")},
			// only the LAST note is bad, and it is named
			{{note(0.0, 0.5, 60, 1.0), note(0.5, 0.5, 61, 1.0),
				note(1.0, 0.5, 62, -1.0)}, QStringLiteral("x"),
				QStringLiteral("note 3: velocity must be a finite number between 0 and 1")},
		};

		for (const auto& testCase : cases)
		{
			const auto before = snapshot(song);

			QString error = QStringLiteral("untouched");
			QVERIFY2(!addNoteTrack(testCase.notes, testCase.name, song, &error),
				qPrintable(error));
			QCOMPARE(error, testCase.expected);

			// a refusal adds nothing at all
			QCOMPARE(int(song->tracks().size()), int(before.tracks.size()));
			QCOMPARE(int(Engine::mixer()->numChannels()), before.channelCount);
			QCOMPARE(int(song->getTempo()), before.tempo);
		}

		// error == nullptr is legal and must not crash
		const auto before = snapshot(song);
		QVERIFY(!addNoteTrack({note(-1.0, 0.5, 60, 1.0)}, "x", song, nullptr));
		QVERIFY(!addNoteTrack({}, "x", song, nullptr));
		QVERIFY(!addNoteTrack({note(0.0, 0.5, 60, 1.0)}, QString(), song, nullptr));
		QCOMPARE(int(song->tracks().size()), int(before.tracks.size()));
		QCOMPARE(int(Engine::mixer()->numChannels()), before.channelCount);
	}

	// The tick limit itself: an end of exactly 2000000000 ticks is accepted,
	// one tick further is refused - at 125 bpm, i.e. exactly 100 ticks/s.
	void noteEndLimit()
	{
		Song* song = Engine::getSong();
		song->setTempo(125);

		// 19999999.99 s is 1999999999 ticks, 0.01 s is 1 tick: the end is
		// exactly 2000000000, so this is still accepted.
		const auto before = static_cast<int>(song->tracks().size());
		QString error = QStringLiteral("untouched");
		QVERIFY2(addNoteTrack({note(19999999.99, 0.01, 60, 1.0)}, "far", song, &error),
			qPrintable(error));
		const auto expected = std::vector<NoteTicks>{{1999999999, 1, 60, 100}};
		const auto mismatch = noteMismatch(song->tracks()[before], expected);
		QVERIFY2(mismatch.isEmpty(), mismatch.constData());

		// one tick further is refused; position 2000000000 with length 0.0
		// becomes a 1-tick note and ends at 2000000001
		const auto snap = snapshot(song);
		QVERIFY(!addNoteTrack({note(20000000.0, 0.0, 60, 1.0)}, "too far", song, &error));
		QCOMPARE(error, QStringLiteral("note 1 is too far into the song"));
		QCOMPARE(int(song->tracks().size()), int(snap.tracks.size()));
		QCOMPARE(int(Engine::mixer()->numChannels()), snap.channelCount);

		song->setTempo(120);
	}

	// A refusal changes nothing at all - not an existing track, clip or
	// channel, not the tempo - even when only the LAST note of the list is bad.
	void refusalChangesNothing()
	{
		Song* song = Engine::getSong();
		song->setTempo(120);
		const auto before = snapshot(song);

		QString error;
		QVERIFY(!addNoteTrack({note(0.0, 0.5, 60, 1.0), note(0.5, 0.5, 61, 1.0),
			note(1.0, -0.5, 62, 1.0)}, "nothing", song, &error));
		QCOMPARE(error, QStringLiteral("note 3: length must be a finite number of seconds at least 0"));

		QCOMPARE(int(song->tracks().size()), int(before.tracks.size()));
		for (std::size_t i = 0; i < before.tracks.size(); ++i)
		{
			QCOMPARE(song->tracks()[i], before.tracks[i]);
			QCOMPARE(song->tracks()[i]->numOfClips(), before.clipsPerTrack[i]);
		}
		QCOMPARE(int(Engine::mixer()->numChannels()), before.channelCount);
		for (int channel = 0; channel < before.channelCount; ++channel)
		{
			QCOMPARE(Engine::mixer()->mixerChannel(channel)->m_name,
				before.channelNames[channel]);
		}
		QCOMPARE(int(song->getTempo()), before.tempo);
	}

	// Two calls add two full sets, each with its own new channel, even with
	// the same name; existing tracks, clips and channels keep their identity.
	void twoCallsAddTwoSets()
	{
		Song* song = Engine::getSong();
		song->setTempo(120);
		const auto before = snapshot(song);

		const auto notes = std::vector<MidiFileNote>{note(0.0, 0.5, 60, 1.0)};
		QVERIFY(addNoteTrack(notes, "twice", song));
		QVERIFY(addNoteTrack(notes, "twice", song));

		const auto& tracks = song->tracks();
		QCOMPARE(int(tracks.size()), int(before.tracks.size()) + 2);
		for (std::size_t i = 0; i < before.tracks.size(); ++i)
		{
			QCOMPARE(tracks[i], before.tracks[i]);
			QCOMPARE(tracks[i]->numOfClips(), before.clipsPerTrack[i]);
		}

		for (int i = 0; i < 2; ++i)
		{
			auto second = static_cast<InstrumentTrack*>(
				tracks[before.tracks.size() + std::size_t(i)]);
			QCOMPARE(second->name(), QStringLiteral("twice"));
			QCOMPARE(second->numOfClips(), 1);
			const auto expected = std::vector<NoteTicks>{{0, 48, 60, 100}};
			const auto mismatch = noteMismatch(second, expected);
			QVERIFY2(mismatch.isEmpty(), mismatch.constData());

			// each call got its own new channel
			const int newChannel = before.channelCount + i;
			QCOMPARE(second->mixerChannelModel()->value(), newChannel);
			QCOMPARE(Engine::mixer()->mixerChannel(newChannel)->m_name,
				QStringLiteral("twice"));
		}
		QCOMPARE(int(Engine::mixer()->numChannels()), before.channelCount + 2);
	}

	// After saveProjectFile() and loadProject() the track is still named the
	// same, still plays TripleOscillator, and its clip still holds the same
	// notes with the same position, length, key and volume.
	void survivesResave()
	{
		Song* song = Engine::getSong();
		song->setTempo(120);

		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		const auto notes = std::vector<MidiFileNote>{
			note(0.0, 0.5, 60, 1.0),
			note(0.25, 0.25, 72, 0.5),
			note(1.0, 0.0, 127, 0.0),
		};
		const auto before = static_cast<int>(song->tracks().size());
		QVERIFY(addNoteTrack(notes, "resaved", song));
		const auto written = clipNotes(song->tracks()[before]);
		QCOMPARE(int(written.size()), 3);

		const QString project = dir.filePath("resaved.mmp");
		QVERIFY(song->saveProjectFile(project));
		song->loadProject(project);

		auto reloaded = std::vector<Track*>();
		for (Track* track : Engine::getSong()->tracks())
		{
			if (track->name() == QStringLiteral("resaved")
				&& track->type() == Track::Type::Instrument)
			{
				reloaded.push_back(track);
			}
		}
		QCOMPARE(int(reloaded.size()), 1);
		auto track = static_cast<InstrumentTrack*>(reloaded.front());
		QCOMPARE(QString::fromUtf8(track->instrument()->descriptor()->name),
			QStringLiteral("tripleoscillator"));
		QCOMPARE(track->baseNote(), 69);
		QCOMPARE(track->numOfClips(), 1);
		QCOMPARE(track->getClips().front()->startPosition().getTicks(), 0);
		const auto mismatch = noteMismatch(track, written);
		QVERIFY2(mismatch.isEmpty(), mismatch.constData());
	}
};

QTEST_GUILESS_MAIN(NoteImportTest)

#include "NoteImportTest.moc"
