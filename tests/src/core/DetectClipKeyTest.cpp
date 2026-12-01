/*
 * DetectClipKeyTest.cpp - unit tests for lmms::keyedNotesForClip(),
 *                        lmms::detectClipKey() and lmms::keyDisplayName()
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

#include <QtTest>

#include <iterator>
#include <optional>
#include <vector>

#include "AutomationClip.h"
#include "DetectClipKey.h"
#include "DetuningHelper.h"
#include "EstimateKey.h"
#include "MidiClip.h"
#include "Note.h"
#include "TimePos.h"

#include "Engine.h"
#include "InstrumentTrack.h"
#include "Song.h"

using namespace lmms;

namespace {

// A clip on a track of its own: a Clip registers itself with its track, so track
// and clip live and die inside the test that uses them.
struct ClipFixture
{
	explicit ClipFixture(Song* song) :
		track(song),
		clip(&track)
	{
	}

	InstrumentTrack track;
	MidiClip clip;
};

// Adds a regular note to `clip`. The second argument of MidiClip::addNote() has to
// be false: its default of true dereferences gui::getGUI()->pianoRoll(), which is
// null in a GUIless test.
Note* addNote(MidiClip* clip, int key, int length, int pos)
{
	return clip->addNote(Note(TimePos(length), TimePos(pos), key), false);
}

// Adds an A-C-E triad of `length` ticks at positions 0, 192 and 384.
void addTriad(MidiClip* clip, int length)
{
	addNote(clip, 69, length, 0);
	addNote(clip, 72, length, 192);
	addNote(clip, 76, length, 384);
}

// The counted notes of a clip as "key,length" pairs joined by a '|', so that one
// QCOMPARE covers the whole mapping - its contents and its order.
QString describe(const std::vector<KeyedNote>& notes)
{
	QStringList out;
	for (const KeyedNote& note : notes)
	{
		out << QStringLiteral("%1,%2").arg(note.key).arg(note.length);
	}
	return out.join('|');
}

QString describeClip(const MidiClip* clip)
{
	return describe(keyedNotesForClip(clip));
}

QString modeToString(KeyMode mode)
{
	return mode == KeyMode::Major ? QStringLiteral("major") : QStringLiteral("minor");
}

// An answer as one string, "<tonic> <mode> <score>, runner-up <tonic> <mode>
// <score>", with the scores at the 9 decimals they are quoted at in the task
// file; "<no key>" for no answer at all.
QString describe(const std::optional<KeyEstimate>& estimate)
{
	if (!estimate.has_value())
	{
		return QStringLiteral("<no key>");
	}
	return QStringLiteral("%1 %2 %3, runner-up %4 %5 %6")
		.arg(estimate->tonic)
		.arg(modeToString(estimate->mode))
		.arg(estimate->score, 0, 'f', 9)
		.arg(estimate->runnerUpTonic)
		.arg(modeToString(estimate->runnerUpMode))
		.arg(estimate->runnerUpScore, 0, 'f', 9);
}

// Everything a clip and its notes carry, as strings: one QCOMPARE of the snapshot
// before and after the calls shows any change the functions made.
QStringList snapshot(const MidiClip& clip)
{
	QStringList out;
	out << QStringLiteral("clip name=%1 length=%2 type=%3 muted=%4 solo=%5")
		.arg(clip.name())
		.arg(int(clip.length()))
		.arg(int(clip.type()))
		.arg(int(clip.isMuted()))
		.arg(int(clip.isSolo()));
	for (const Note* note : clip.notes())
	{
		out << QStringLiteral("note pos=%1 length=%2 key=%3 type=%4 volume=%5 panning=%6 "
			"selected=%7 detuning=%8")
			.arg(int(note->pos()))
			.arg(int(note->length()))
			.arg(note->key())
			.arg(int(note->type()))
			.arg(int(note->getVolume()))
			.arg(int(note->getPanning()))
			.arg(int(note->selected()))
			.arg(int(note->hasDetuningInfo()));
	}
	return out;
}

} // namespace


class DetectClipKeyTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// A MidiClip needs the engine and a track of a song.
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void null_and_empty_clips_give_nothing()
	{
		// A null clip is never dereferenced.
		QCOMPARE(describe(keyedNotesForClip(nullptr)), QString());
		QCOMPARE(describe(detectClipKey(nullptr)), QStringLiteral("<no key>"));

		ClipFixture fixture(Engine::getSong());
		QCOMPARE(int(fixture.clip.notes().size()), 0);
		QCOMPARE(describeClip(&fixture.clip), QString());
		QCOMPARE(describe(detectClipKey(&fixture.clip)), QStringLiteral("<no key>"));
	}

	void notes_map_in_the_order_of_the_clip()
	{
		ClipFixture fixture(Engine::getSong());
		addNote(&fixture.clip, 60, 96, 384);
		addNote(&fixture.clip, 64, 8, 0);
		addNote(&fixture.clip, 67, 192, 192);

		// addNote() keeps notes() sorted by Note::lessThan - position ascending,
		// then key descending - so this is not the order the notes were added in.
		QCOMPARE(describeClip(&fixture.clip), QStringLiteral("64,8|67,192|60,96"));

		// Every length stays attached to its own key. With the published major
		// profile the answer here is an exact tie - 96 ticks of C, 8 of E and 192 of
		// G score the C major and the G major candidate identically - and the earlier
		// candidate of the two is the one reported.
		QCOMPARE(describe(detectClipKey(&fixture.clip)),
			QStringLiteral("0 major 0.707696865, runner-up 7 major 0.707696865"));
	}

	void step_notes_never_count()
	{
		// A beat clip: 8 steps, each at the default key 69 and 12 ticks long.
		ClipFixture beat(Engine::getSong());
		for (int step = 0; step < 8; ++step)
		{
			beat.clip.addStepNote(step * 2);
		}
		QCOMPARE(int(beat.clip.type()), int(MidiClip::Type::BeatClip));
		QCOMPARE(int(beat.clip.notes().size()), 8);
		QCOMPARE(describeClip(&beat.clip), QString());
		QCOMPARE(describe(detectClipKey(&beat.clip)), QStringLiteral("<no key>"));

		// The same steps added to a melody clip do not change its answer: 20 steps
		// at key 69 would carry 240 ticks of weight onto pitch class 9 and move this
		// score down to 0.835609580 if they counted.
		ClipFixture melody(Engine::getSong());
		addNote(&melody.clip, 60, 192, 0);
		addNote(&melody.clip, 64, 192, 192);
		addNote(&melody.clip, 67, 192, 384);
		addNote(&melody.clip, 60, 96, 768);
		addNote(&melody.clip, 67, 96, 960);
		const QString before = describe(detectClipKey(&melody.clip));
		QCOMPARE(before,
			QStringLiteral("0 major 0.868811904, runner-up 4 minor 0.677542026"));

		for (int step = 0; step < 20; ++step)
		{
			melody.clip.addStepNote(step);
		}
		QCOMPARE(int(melody.clip.type()), int(MidiClip::Type::MelodyClip));
		QCOMPARE(int(melody.clip.notes().size()), 25);
		QCOMPARE(describeClip(&melody.clip), QStringLiteral("60,192|64,192|67,192|60,96|67,96"));
		QCOMPARE(describe(detectClipKey(&melody.clip)), before);
	}

	void the_weight_is_the_length_in_ticks()
	{
		// Five notes of key 71 at 48 ticks outweigh an A-C-E triad at 12 ticks:
		// the pitch class of B carries 240 ticks, the ones of A, C and E 12 each.
		ClipFixture shortTriad(Engine::getSong());
		for (int i = 0; i < 5; ++i)
		{
			addNote(&shortTriad.clip, 71, 48, i * 48);
		}
		addTriad(&shortTriad.clip, 12);
		QCOMPARE(describe(detectClipKey(&shortTriad.clip)),
			QStringLiteral("11 minor 0.670726390, runner-up 11 major 0.669656971"));

		// The same clip with the triad at 240 ticks instead answers A minor.
		ClipFixture longTriad(Engine::getSong());
		for (int i = 0; i < 5; ++i)
		{
			addNote(&longTriad.clip, 71, 48, i * 48);
		}
		addTriad(&longTriad.clip, 240);
		QCOMPARE(describe(detectClipKey(&longTriad.clip)),
			QStringLiteral("9 minor 0.787234447, runner-up 4 minor 0.574482169"));
		// Counting the notes instead of weighing their lengths would answer B minor
		// for this clip - five notes of 48 ticks are 5 of 48, not 240 ticks.
		QVERIFY(!describe(detectClipKey(&longTriad.clip)).startsWith(QStringLiteral("11 minor")));

		// Multiplying every length by the same factor changes nothing.
		ClipFixture doubled(Engine::getSong());
		addTriad(&doubled.clip, 384);
		QCOMPARE(describe(detectClipKey(&doubled.clip)),
			QStringLiteral("9 minor 0.888553105, runner-up 0 major 0.600674041"));

		// One 192-tick A weighs exactly what 16 notes of 12 ticks in the same pitch
		// class weigh.
		ClipFixture singleA(Engine::getSong());
		addTriad(&singleA.clip, 192);
		QCOMPARE(describe(detectClipKey(&singleA.clip)),
			QStringLiteral("9 minor 0.888553105, runner-up 0 major 0.600674041"));

		ClipFixture splitA(Engine::getSong());
		for (int i = 0; i < 16; ++i)
		{
			addNote(&splitA.clip, 69, 12, i * 12);
		}
		addNote(&splitA.clip, 72, 192, 192);
		addNote(&splitA.clip, 76, 192, 384);
		QCOMPARE(int(splitA.clip.notes().size()), 18);
		QCOMPARE(describeClip(&splitA.clip),
			QStringLiteral("69,12|69,12|69,12|69,12|69,12|69,12|69,12|69,12|69,12|69,12"
				"|69,12|69,12|69,12|69,12|69,12|69,12|72,192|76,192"));
		QCOMPARE(describe(detectClipKey(&splitA.clip)),
			describe(detectClipKey(&singleA.clip)));
	}

	void keys_over_the_midi_range_are_not_clamped()
	{
		ClipFixture unclamped(Engine::getSong());
		addTriad(&unclamped.clip, 192);
		// LMMS's own Note constructor clamps to 0..NumKeys, so a note built as key
		// 130 is stored as 128 - still a pitch class of its own (128 % 12 = 8).
		Note* high = unclamped.clip.addNote(Note(TimePos(400), TimePos(576), 130), false);
		QCOMPARE(high->key(), 128);
		QCOMPARE(describeClip(&unclamped.clip),
			QStringLiteral("69,192|72,192|76,192|128,400"));
		QCOMPARE(describe(detectClipKey(&unclamped.clip)),
			QStringLiteral("9 minor 0.461947097, runner-up 8 major 0.454215676"));

		// The same clip with that key clamped into 0..NumKeys - 1 moves 400 ticks of
		// weight from pitch class 8 to pitch class 7 and answers something else
		// entirely, which is why the adapter must not clamp.
		ClipFixture clamped(Engine::getSong());
		addTriad(&clamped.clip, 192);
		addNote(&clamped.clip, 127, 400, 576);
		QCOMPARE(describeClip(&clamped.clip),
			QStringLiteral("69,192|72,192|76,192|127,400"));
		QCOMPARE(describe(detectClipKey(&clamped.clip)),
			QStringLiteral("0 major 0.752580205, runner-up 4 minor 0.679701580"));
	}

	void zero_and_negative_lengths_are_handed_over()
	{
		ClipFixture fixture(Engine::getSong());
		addTriad(&fixture.clip, 192);
		addNote(&fixture.clip, 76, -800, 576);
		addNote(&fixture.clip, 61, 0, 768);
		QCOMPARE(describeClip(&fixture.clip),
			QStringLiteral("69,192|72,192|76,192|76,-800|61,0"));
		// estimateKey() skips those two while accumulating, so the answer stands.
		QCOMPARE(describe(detectClipKey(&fixture.clip)),
			QStringLiteral("9 minor 0.888553105, runner-up 0 major 0.600674041"));

		// A clip of nothing but notes without a length gives no key at all.
		ClipFixture empty(Engine::getSong());
		addNote(&empty.clip, 76, -800, 0);
		addNote(&empty.clip, 61, 0, 192);
		addNote(&empty.clip, 64, -1, 384);
		QCOMPARE(describeClip(&empty.clip), QStringLiteral("76,-800|61,0|64,-1"));
		QCOMPARE(describe(detectClipKey(&empty.clip)), QStringLiteral("<no key>"));
	}

	void nothing_else_is_filtered()
	{
		ClipFixture fixture(Engine::getSong());
		Note* a = addNote(&fixture.clip, 69, 192, 0);
		Note* c = addNote(&fixture.clip, 72, 192, 192);
		Note* e = addNote(&fixture.clip, 76, 192, 384);
		c->setVolume(0);
		a->setSelected(true);
		e->setPanning(PanningRight);
		e->createDetuning();
		e->detuning()->automationClip()->putValue(TimePos(0), 0.0f);
		e->detuning()->automationClip()->putValue(TimePos(192), 20.0f);
		QVERIFY(e->hasDetuningInfo());
		QVERIFY(a->selected());
		QCOMPARE(int(c->getVolume()), int(MinVolume));
		QCOMPARE(int(e->getPanning()), int(PanningRight));

		// A silent, a selected, a panned-away and a detuned note all count, and the
		// silent one carries weight: leaving it out would still answer A minor, but at
		// 0.830893559 instead of 0.888553105.
		const QStringList before = snapshot(fixture.clip);
		QCOMPARE(describeClip(&fixture.clip), QStringLiteral("69,192|72,192|76,192"));
		QCOMPARE(describe(detectClipKey(&fixture.clip)),
			QStringLiteral("9 minor 0.888553105, runner-up 0 major 0.600674041"));
		QCOMPARE(keyDisplayName(*detectClipKey(&fixture.clip)), QStringLiteral("A minor"));

		// The state of the notes - the selection in particular - is left as it was.
		QCOMPARE(snapshot(fixture.clip), before);
		QVERIFY(a->selected());
		QVERIFY(!c->selected());
		QVERIFY(!e->selected());
		QCOMPARE(int(a->getVolume()), int(DefaultVolume));
		QCOMPARE(int(c->getVolume()), int(MinVolume));
		QCOMPARE(int(c->getPanning()), int(PanningCenter));
		QCOMPARE(int(e->getPanning()), int(PanningRight));
		QVERIFY(e->hasDetuningInfo());
	}

	void no_answer_when_there_is_nothing_to_correlate()
	{
		// One note per key number 60..71 at the same length: all 12 pitch classes
		// alike, so there is nothing to correlate.
		ClipFixture chromatic(Engine::getSong());
		for (int key = 60; key <= 71; ++key)
		{
			addNote(&chromatic.clip, key, 192, key * 192);
		}
		QCOMPARE(int(chromatic.clip.notes().size()), 12);
		QCOMPARE(describe(detectClipKey(&chromatic.clip)), QStringLiteral("<no key>"));

		// The rule is exactly equality: one more C, so pitch class 0 carries twice
		// the weight of the others, does have an answer.
		addNote(&chromatic.clip, 72, 192, 72 * 192);
		QCOMPARE(describe(detectClipKey(&chromatic.clip)),
			QStringLiteral("0 major 0.684472695, runner-up 0 minor 0.684191175"));
	}

	void detect_clip_key_is_the_estimator_on_the_mapping()
	{
		const auto song = Engine::getSong();

		ClipFixture triad(song);
		addTriad(&triad.clip, 192);

		ClipFixture melody(song);
		addNote(&melody.clip, 60, 192, 0);
		addNote(&melody.clip, 64, 192, 192);
		addNote(&melody.clip, 67, 192, 384);
		addNote(&melody.clip, 60, 96, 768);
		addNote(&melody.clip, 67, 96, 960);

		ClipFixture beat(song);
		for (int step = 0; step < 8; ++step)
		{
			beat.clip.addStepNote(step);
		}

		ClipFixture mixed(song);
		addNote(&mixed.clip, 71, -8, 0);
		addNote(&mixed.clip, 65, 96, 192);
		addNote(&mixed.clip, 86, 240, 384);
		mixed.clip.addStepNote(3);

		for (const MidiClip* clip : {&triad.clip, &melody.clip, &beat.clip, &mixed.clip})
		{
			QCOMPARE(describe(detectClipKey(clip)), describe(estimateKey(keyedNotesForClip(clip))));
		}
	}

	void mute_solo_and_tempo_do_not_change_the_answer()
	{
		ClipFixture fixture(Engine::getSong());
		addTriad(&fixture.clip, 192);
		const QString answer = describe(detectClipKey(&fixture.clip));
		QCOMPARE(answer, QStringLiteral("9 minor 0.888553105, runner-up 0 major 0.600674041"));

		fixture.clip.setMuted(true);
		fixture.clip.setSolo(true);
		fixture.track.setMuted(true);
		fixture.track.setSolo(true);
		QVERIFY(fixture.clip.isMuted());
		QVERIFY(fixture.track.isMuted());
		QCOMPARE(describe(detectClipKey(&fixture.clip)), answer);
		fixture.clip.setMuted(false);
		fixture.clip.setSolo(false);
		fixture.track.setMuted(false);
		fixture.track.setSolo(false);

		// The song tempo is not consulted: the weights are tick counts.
		const auto song = Engine::getSong();
		const bpm_t oldTempo = song->getTempo();
		song->setTempo(80);
		QCOMPARE(describe(detectClipKey(&fixture.clip)), answer);
		song->setTempo(oldTempo);
		QCOMPARE(describe(detectClipKey(&fixture.clip)), answer);

		// Nor is the ticks-per-bar of the project, whatever it is set to.
		const tick_t oldTicksPerBar = TimePos::ticksPerBar();
		TimePos::setTicksPerBar(96);
		QCOMPARE(describe(detectClipKey(&fixture.clip)), answer);
		TimePos::setTicksPerBar(oldTicksPerBar);
		QCOMPARE(describe(detectClipKey(&fixture.clip)), answer);
	}

	void every_tonic_and_both_modes_have_a_name()
	{
		const struct
		{
			int tonic;
			const char* name;
		} names[] = {
			{0, "C"}, {1, "C#"}, {2, "D"}, {3, "D#"}, {4, "E"}, {5, "F"},
			{6, "F#"}, {7, "G"}, {8, "G#"}, {9, "A"}, {10, "A#"}, {11, "B"}
		};
		QCOMPARE(int(std::size(names)), 12);

		for (const auto& entry : names)
		{
			KeyEstimate major;
			major.tonic = entry.tonic;
			major.mode = KeyMode::Major;
			KeyEstimate minor;
			minor.tonic = entry.tonic;
			minor.mode = KeyMode::Minor;

			QCOMPARE(keyDisplayName(major),
				QStringLiteral("%1 major").arg(QString::fromLatin1(entry.name)));
			QCOMPARE(keyDisplayName(minor),
				QStringLiteral("%1 minor").arg(QString::fromLatin1(entry.name)));
		}

		// The tonic is wrapped by a real modulo 12 into 0..11, however far out it is.
		const struct
		{
			int tonic;
			KeyMode mode;
			const char* name;
		} wrapped[] = {
			{12, KeyMode::Major, "C major"},
			{-1, KeyMode::Minor, "B minor"},
			{25, KeyMode::Major, "C# major"},
			{-13, KeyMode::Minor, "B minor"}
		};
		for (const auto& entry : wrapped)
		{
			KeyEstimate estimate;
			estimate.tonic = entry.tonic;
			estimate.mode = entry.mode;
			QCOMPARE(keyDisplayName(estimate), QString::fromLatin1(entry.name));
		}

		// The names of two real clips.
		ClipFixture aMinor(Engine::getSong());
		addTriad(&aMinor.clip, 192);
		QCOMPARE(keyDisplayName(*detectClipKey(&aMinor.clip)), QStringLiteral("A minor"));

		ClipFixture cMajor(Engine::getSong());
		addNote(&cMajor.clip, 60, 192, 0);
		addNote(&cMajor.clip, 64, 192, 192);
		addNote(&cMajor.clip, 67, 192, 384);
		addNote(&cMajor.clip, 60, 96, 768);
		addNote(&cMajor.clip, 67, 96, 960);
		QCOMPARE(keyDisplayName(*detectClipKey(&cMajor.clip)), QStringLiteral("C major"));
	}

	void the_clip_is_untouched()
	{
		ClipFixture fixture(Engine::getSong());
		Note* a = addNote(&fixture.clip, 69, 192, 0);
		addNote(&fixture.clip, 72, 192, 192);
		Note* e = addNote(&fixture.clip, 76, -800, 384);
		fixture.clip.addStepNote(4);
		a->setSelected(true);
		e->setPanning(PanningLeft);
		e->setVolume(20);
		e->createDetuning();
		e->detuning()->automationClip()->putValue(TimePos(0), 10.0f);
		e->detuning()->automationClip()->putValue(TimePos(192), -10.0f);
		fixture.clip.setName(QStringLiteral("my clip"));
		fixture.clip.setMuted(true);

		Song* song = Engine::getSong();
		const QStringList clipBefore = snapshot(fixture.clip);
		const QString notesBefore = describeClip(&fixture.clip);
		const bpm_t tempoBefore = song->getTempo();
		const QString answer = describe(detectClipKey(&fixture.clip));

		// The three calls, one of them twice, on a clip that stays exactly as it is.
		const auto estimate = detectClipKey(&fixture.clip);
		QVERIFY(estimate.has_value());
		QCOMPARE(describe(estimate), answer);
		QCOMPARE(describe(keyedNotesForClip(&fixture.clip)), notesBefore);
		QVERIFY(!keyDisplayName(*estimate).isEmpty());
		QCOMPARE(describe(detectClipKey(&fixture.clip)), answer);

		QCOMPARE(snapshot(fixture.clip), clipBefore);
		QCOMPARE(describeClip(&fixture.clip), notesBefore);
		QCOMPARE(song->getTempo(), tempoBefore);
		QVERIFY(a->selected());
		QCOMPARE(int(fixture.clip.type()), int(MidiClip::Type::MelodyClip));
	}
};

QTEST_GUILESS_MAIN(DetectClipKeyTest)

#include "DetectClipKeyTest.moc"
