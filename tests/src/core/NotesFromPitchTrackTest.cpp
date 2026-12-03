/*
 * NotesFromPitchTrackTest.cpp - unit tests for lmms::notesFromPitchTrack()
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

#include "EstimatePitchTrack.h"
#include "NotesFromPitchTrack.h"
#include "SampleFrame.h"

// Only theNotesAreAcceptedByAddNoteTrack needs the engine: it is the one slot
// that hands the produced list to addNoteTrack() to show the list is accepted.
#include "Engine.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteImport.h"
#include "Song.h"
#include "Track.h"

namespace {

using lmms::estimatePitchTrack;
using lmms::f_cnt_t;
using lmms::MidiFileNote;
using lmms::notesFromPitchTrack;
using lmms::PitchEntry;
using lmms::PitchTrack;
using lmms::sample_t;
using lmms::SampleFrame;

// The two rates the task file pins the seconds down at.
constexpr int rate44100 = 44100;
constexpr int rate48000 = 48000;

// WP-1039's geometry: a 512-frame hop, the entry time the centre of the
// 2048-frame frame that starts there.
constexpr double hopFrames = 512.0;
constexpr double frameFrames = 2048.0;

constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

// The rules the real recordings are measured at; every other rule a test uses
// is named at the call.
constexpr double jumpCents = 100.0;
constexpr double gapSeconds = 0.05;
constexpr double minSeconds = 0.05;

// The expected seconds below are exact rational numbers, so the only slack is
// the reference's own arithmetic.
constexpr double exactSeconds = 1e-12;
constexpr double exactLevel = 1e-12;
// Rule 9's "without overlapping" is checked with a nanosecond of slack: two
// notes that touch exactly are placed by two different double expressions
// (centre + spacing / 2 and centre - spacing / 2), which can differ by an ulp.
constexpr double overlapSlack = 1e-9;

auto spacingOf(const int sampleRate) -> double
{
	return hopFrames / static_cast<double>(sampleRate);
}

// The time of entry m of a track at `sampleRate`: the centre of the frame that
// starts at buffer frame m * 512.
auto centreTime(const int m, const int sampleRate) -> double
{
	return (static_cast<double>(m) * hopFrames + 1024.0)
		/ static_cast<double>(sampleRate);
}

// The `start` rule 4 gives a run that begins at entry m.
auto expectedStart(const int m, const int sampleRate) -> double
{
	return std::max(0.0, centreTime(m, sampleRate) - spacingOf(sampleRate) / 2.0);
}

// The `length` rule 4 gives a run from entry mFirst to entry mLast.
auto expectedLength(const int mFirst, const int mLast, const int sampleRate)
	-> double
{
	return centreTime(mLast, sampleRate) - centreTime(mFirst, sampleRate)
		+ spacingOf(sampleRate);
}

// The entry count WP-1039 answers for `frames` frames - pure geometry.
auto entriesFor(const f_cnt_t frames, const int sampleRate) -> f_cnt_t
{
	return (frames - static_cast<f_cnt_t>(frameFrames))
		/ static_cast<f_cnt_t>(hopFrames) + 1;
}

// The hertz `cents` cents above `referenceHz`.
auto hzAtCents(const double referenceHz, const double cents) -> double
{
	return referenceHz * std::pow(2.0, cents / 1200.0);
}

// The distance in cents between two neighbouring entries' hertz.
auto centsStep(const PitchEntry& before, const PitchEntry& after) -> double
{
	return std::fabs(1200.0 * std::log2(after.frequency.value()
		/ before.frequency.value()));
}

/**
	\brief Builds a pitch track entry by entry, in WP-1039's geometry.

	`run()` is a voiced run, `rest()` unvoiced entries and `entry()` one entry
	with a stated - possibly unusable - hertz. Entry m sits at
	centreTime(m, sampleRate) whatever was appended before.
*/
class TrackBuilder
{
public:
	explicit TrackBuilder(const int sampleRate) : m_sampleRate(sampleRate) {}

	auto run(const int count, const double hz, const double confidence = 1.0)
		-> TrackBuilder&
	{
		for (int i = 0; i < count; ++i)
		{
			entryAt(centreTime(m_next, m_sampleRate), hz, confidence);
		}
		return *this;
	}

	//! `count` unvoiced entries: no frequency at all, confidence 0.0.
	auto rest(const int count) -> TrackBuilder&
	{
		for (int i = 0; i < count; ++i)
		{
			entryAt(centreTime(m_next, m_sampleRate), std::nullopt, 0.0);
		}
		return *this;
	}

	//! One entry in the next slot at the stated hertz and confidence.
	auto entry(const std::optional<double> hz, const double confidence = 1.0)
		-> TrackBuilder&
	{
		return entryAt(centreTime(m_next, m_sampleRate), hz, confidence);
	}

	//! One entry in the next slot at an explicit time: a NaN time, or a gap in
	//! the times.
	auto entryAt(const double time, const std::optional<double> hz,
		const double confidence = 1.0) -> TrackBuilder&
	{
		m_track.pitch.push_back(PitchEntry{time, hz, confidence});
		++m_next;
		return *this;
	}

	auto track() -> PitchTrack
	{
		m_track.sampleRate = m_sampleRate;
		m_track.frames = static_cast<f_cnt_t>(static_cast<double>(m_next)
			* hopFrames + frameFrames - hopFrames);
		m_track.entries = static_cast<f_cnt_t>(m_track.pitch.size());
		return m_track;
	}

private:
	int m_sampleRate;
	int m_next = 0;
	PitchTrack m_track;
};

auto describe(const std::vector<MidiFileNote>& notes) -> QString
{
	auto out = QString();
	for (const auto& note : notes)
	{
		out += QString(" [start %1 length %2 key %3 velocity %4 channel %5]")
			.arg(QString::number(note.start, 'g', 17))
			.arg(QString::number(note.length, 'g', 17))
			.arg(note.key)
			.arg(QString::number(note.velocity, 'g', 17))
			.arg(note.channel);
	}
	return out.isEmpty() ? QStringLiteral(" (no notes)") : out;
}

// A note out of range reads as a note nothing can match, so a wrong count
// fails its content checks too instead of crashing the test binary.
auto noteAt(const std::vector<MidiFileNote>& notes, const std::size_t i)
	-> MidiFileNote
{
	if (i >= notes.size())
	{
		return MidiFileNote{notANumber, notANumber, -1, notANumber, -1};
	}
	return notes[i];
}

auto nearMessage(const QString& what, const double got, const double expected)
	-> QByteArray
{
	return (what + ": got " + QString::number(got, 'g', 17) + ", expected "
		+ QString::number(expected, 'g', 17)).toUtf8();
}

void checkNear(const QString& what, const double got, const double expected,
	const double tolerance = exactSeconds)
{
	QVERIFY2(std::fabs(got - expected) <= tolerance,
		nearMessage(what, got, expected).constData());
}

// One note's whole content: rule 4's seconds and channel, rule 7's key and
// rule 8's velocity.
void checkNote(const QString& what, const MidiFileNote& note,
	const double start, const double length, const int key,
	const double velocity)
{
	checkNear(what + " start", note.start, start);
	checkNear(what + " length", note.length, length);
	QVERIFY2(note.key == key, nearMessage(what + " key", note.key, key)
		.constData());
	checkNear(what + " velocity", note.velocity, velocity, exactLevel);
	QVERIFY2(note.channel == 0, nearMessage(what + " channel", note.channel, 0)
		.constData());
}

// The exact number of notes, or the whole list in the failure message.
void checkCount(const QString& what, const std::vector<MidiFileNote>& notes,
	const std::size_t expected)
{
	QVERIFY2(notes.size() == expected,
		(what + ": got " + QString::number(notes.size()) + " notes"
			+ describe(notes) + ", expected " + QString::number(expected))
		.toUtf8().constData());
}

void checkTrue(const QString& what, const bool condition)
{
	QVERIFY2(condition, what.toUtf8().constData());
}

// Rule 9 plus everything addNoteTrack() refuses: finite numbers, start at or
// above 0, length above 0, a key inside 0..NumKeys-1, a velocity inside
// [0, 1], increasing starts and no note starting inside the one before it.
auto invariantMismatch(const std::vector<MidiFileNote>& notes) -> QString
{
	auto failures = QString();
	const auto fail = [&failures](const QString& what)
	{
		failures += " " + what + ";";
	};
	for (std::size_t i = 0; i < notes.size(); ++i)
	{
		const auto& note = notes[i];
		if (!std::isfinite(note.start) || note.start < 0.0)
		{
			fail(QString("note %1 start %2 is not a finite number at or above 0")
				.arg(i).arg(note.start));
		}
		if (!std::isfinite(note.length) || note.length <= 0.0)
		{
			fail(QString("note %1 length %2 is not a finite number above 0")
				.arg(i).arg(note.length));
		}
		if (note.key < 0 || note.key >= lmms::NumKeys)
		{
			fail(QString("note %1 key %2 is outside 0..%3")
				.arg(i).arg(note.key).arg(lmms::NumKeys - 1));
		}
		if (!std::isfinite(note.velocity) || note.velocity < 0.0
			|| note.velocity > 1.0)
		{
			fail(QString("note %1 velocity %2 is outside [0, 1]")
				.arg(i).arg(note.velocity));
		}
		if (i > 0)
		{
			const auto& before = notes[i - 1];
			if (note.start < before.start)
			{
				fail(QString("note %1 start %2 goes backwards from %3")
					.arg(i).arg(note.start).arg(before.start));
			}
			if (note.start + overlapSlack < before.start + before.length)
			{
				fail(QString("note %1 start %2 overlaps the note before it, "
					"which ends at %3").arg(i).arg(note.start)
					.arg(before.start + before.length));
			}
		}
	}
	return failures;
}

void checkInvariants(const QString& what, const std::vector<MidiFileNote>& notes)
{
	QVERIFY2(invariantMismatch(notes).isEmpty(),
		(what + ":" + invariantMismatch(notes)).toUtf8().constData());
}

// Every number of every note is a finite number - rule 3 promises no returned
// number is ever NaN, whatever the track held.
void checkNoNaN(const QString& what, const std::vector<MidiFileNote>& notes)
{
	auto failures = QString();
	for (std::size_t i = 0; i < notes.size(); ++i)
	{
		const auto& note = notes[i];
		if (!std::isfinite(note.start) || !std::isfinite(note.length)
			|| !std::isfinite(note.velocity))
		{
			failures += QString(" note %1 holds %2/%3/%4;").arg(i)
				.arg(note.start).arg(note.length).arg(note.velocity);
		}
	}
	QVERIFY2(failures.isEmpty(), (what + failures).toUtf8().constData());
}

// Two note lists with the same content, note by note through
// MidiFileNote::operator==.
auto sameNotes(const std::vector<MidiFileNote>& one,
	const std::vector<MidiFileNote>& other) -> bool
{
	if (one.size() != other.size())
	{
		return false;
	}
	for (std::size_t i = 0; i < one.size(); ++i)
	{
		if (!(one[i] == other[i]))
		{
			return false;
		}
	}
	return true;
}

// A number that may be NaN compared to itself.
auto sameNumber(const double one, const double other) -> bool
{
	if (std::isnan(one) && std::isnan(other))
	{
		return true;
	}
	return one == other;
}

// A pitch track compared entry by entry, for the "only read" half of rule 12.
auto sameTrack(const PitchTrack& one, const PitchTrack& other) -> bool
{
	if (one.sampleRate != other.sampleRate || one.frames != other.frames
		|| one.entries != other.entries
		|| one.pitch.size() != other.pitch.size())
	{
		return false;
	}
	for (std::size_t i = 0; i < one.pitch.size(); ++i)
	{
		const auto& a = one.pitch[i];
		const auto& b = other.pitch[i];
		if (!sameNumber(a.time, b.time)
			|| !sameNumber(a.confidence, b.confidence)
			|| a.frequency.has_value() != b.frequency.has_value())
		{
			return false;
		}
		if (a.frequency.has_value()
			&& !sameNumber(a.frequency.value(), b.frequency.value()))
		{
			return false;
		}
	}
	return true;
}

// The vibrato depth in hertz of WP-1039's own fixture: a swing of
// `swingCents` around `centreHz`.
auto vibratoDepthHz(const double centreHz, const double swingCents) -> double
{
	return centreHz * (std::pow(2.0, swingCents / 1200.0) - 1.0);
}

// The synthetic entries of that same swing, one per hop.
auto syntheticVibrato(const int sampleRate, const int entryCount,
	const double centreHz, const double swingCents, const double vibratoRateHz,
	const double confidence = 0.99) -> PitchTrack
{
	const auto depthHz = vibratoDepthHz(centreHz, swingCents);
	TrackBuilder builder(sampleRate);
	for (int m = 0; m < entryCount; ++m)
	{
		const auto hz = centreHz + depthHz
			* std::sin(2.0 * std::numbers::pi * vibratoRateHz
				* centreTime(m, sampleRate));
		builder.entry(hz, confidence);
	}
	return builder.track();
}

/**
	\brief `frames` frames of a hummed note: `harmonics` partials of
	`centreHz`, partial k at `amplitude` / k, the whole voice swung by a
	`swingCents` vibrato at `vibratoRateHz`.

	The phase of partial k is the integral of k * (centreHz + depth * sin(2 *
	pi * rate * t)), so every partial sits where the swung fundamental sits -
	a bright voice whose period is still the fundamental's.
*/
auto hummedTone(const f_cnt_t frames, const int sampleRate,
	const double centreHz, const double swingCents, const double vibratoRateHz,
	const int harmonics = 4, const double amplitude = 0.3)
	-> std::vector<SampleFrame>
{
	const auto depthHz = vibratoDepthHz(centreHz, swingCents);
	auto buffer = std::vector<SampleFrame>(frames);
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		const auto t = static_cast<double>(n) / static_cast<double>(sampleRate);
		auto sum = 0.0;
		for (int k = 1; k <= harmonics; ++k)
		{
			const auto phase = 2.0 * std::numbers::pi * static_cast<double>(k)
				* (centreHz * t
					- depthHz / (2.0 * std::numbers::pi * vibratoRateHz)
						* std::cos(2.0 * std::numbers::pi * vibratoRateHz * t));
			sum += std::sin(phase) / static_cast<double>(k);
		}
		const auto value = static_cast<sample_t>(amplitude * sum);
		buffer[n] = SampleFrame(value, value);
	}
	return buffer;
}

} // namespace


class NotesFromPitchTrackTest : public QObject
{
	Q_OBJECT

private slots:

	void initTestCase()
	{
		// A test binary sits in <build>/tests and the plugins are in
		// <build>/plugins; PluginFactory only looks next to the executable.
		qputenv("LMMS_PLUGIN_DIR",
			(QCoreApplication::applicationDirPath() + "/../plugins").toUtf8());
		lmms::Engine::init(true);
	}

	void cleanupTestCase()
	{
		lmms::Engine::destroy();
	}

	// Rule 1: sampleRate <= 0 and an empty pitch answer nothing, and nothing
	// else is refused - a track of nothing but unvoiced or junk entries answers
	// nothing because no note was ever built, a partly usable track is split
	// like any other, and no track is too short.
	void emptyAndUnusableTracksGiveNoNotes()
	{
		const auto usableRun = TrackBuilder(rate44100).run(4, 220.0).track();

		for (const int badRate : {0, -44100, -1})
		{
			auto track = usableRun;
			track.sampleRate = badRate;
			checkCount("sampleRate <= 0", notesFromPitchTrack(track, jumpCents,
				gapSeconds, minSeconds), 0);
		}

		auto emptyPitch = PitchTrack();
		emptyPitch.sampleRate = rate44100;
		checkCount("an empty pitch",
			notesFromPitchTrack(emptyPitch, 0.0, 0.0, 0.0), 0);
		emptyPitch.sampleRate = 0;
		checkCount("an empty pitch at rate 0",
			notesFromPitchTrack(emptyPitch, jumpCents, gapSeconds, minSeconds),
			0);

		// Nothing but unvoiced entries, and nothing but junk: both answer
		// nothing, without the request being refused in any other way.
		checkCount("a track of only unvoiced entries", notesFromPitchTrack(
			TrackBuilder(rate44100).rest(9).track(), 0.0, 0.0, 0.0), 0);
		auto junkOnly = TrackBuilder(rate44100);
		junkOnly.entry(std::nullopt).entry(0.0).entry(-440.0).entry(notANumber)
			.entry(infinity).entry(-infinity)
			.entryAt(notANumber, 220.0).entryAt(infinity, -1.0);
		checkCount("a track of only junk entries",
			notesFromPitchTrack(junkOnly.track(), 0.0, 0.0, 0.0), 0);

		// Partly usable: the junk neither refuses the call nor stops the one
		// note the usable entries make, before it, after it and between.
		auto partlyUsable = TrackBuilder(rate44100);
		partlyUsable.entry(std::nullopt).entry(0.0).entry(-440.0)
			.run(5, 220.0)
			.entry(notANumber).entry(infinity);
		const auto partly = notesFromPitchTrack(partlyUsable.track(), jumpCents,
			gapSeconds, minSeconds);
		checkCount("a partly usable track", partly, 1);
		checkNote("the usable run", noteAt(partly, 0),
			expectedStart(3, rate44100), expectedLength(3, 7, rate44100), 57,
			1.0);

		// No minimum length of track: one single entry is one note at rule 0.
		const auto oneEntry = notesFromPitchTrack(
			TrackBuilder(rate44100).run(1, 220.0).track(), 0.0, 0.0, 0.0);
		checkCount("a track of one entry", oneEntry, 1);
		checkNote("that one entry", noteAt(oneEntry, 0),
			expectedStart(0, rate44100), expectedLength(0, 0, rate44100), 57,
			1.0);

		// Rule 2: a track whose times have a gap in them is still placed by
		// those times.
		auto gappy = TrackBuilder(rate44100);
		gappy.entryAt(centreTime(0, rate44100), 220.0)
			.entryAt(centreTime(50, rate44100), 220.0);
		const auto gappyNotes = notesFromPitchTrack(gappy.track(), 0.0, 0.0,
			0.0);
		checkCount("a track with a gap in its times", gappyNotes, 1);
		checkNote("the gappy note", noteAt(gappyNotes, 0),
			expectedStart(0, rate44100), expectedLength(0, 50, rate44100), 57,
			1.0);
	}

	// Rule 4: a run of judged entries is one note whose seconds come from the
	// hop, asserted at both 44100 Hz and 48000 Hz.
	void aVoicedRunIsOneNoteWithExactSeconds()
	{
		const auto track44100 = TrackBuilder(rate44100).run(7, 220.0, 0.8).track();
		const auto track48000 = TrackBuilder(rate48000).run(7, 220.0, 0.8).track();

		const auto at44100 = notesFromPitchTrack(track44100, jumpCents,
			gapSeconds, minSeconds);
		checkCount("7 entries of 220 Hz at 44100 Hz", at44100, 1);
		checkNote("the run at 44100 Hz", noteAt(at44100, 0), 0.017414965986394557,
			0.08126984126984127, 57, 0.8);

		const auto at48000 = notesFromPitchTrack(track48000, jumpCents,
			gapSeconds, minSeconds);
		checkCount("7 entries of 220 Hz at 48000 Hz", at48000, 1);
		checkNote("the run at 48000 Hz", noteAt(at48000, 0), 0.016,
			0.07466666666666667, 57, 0.8);

		// start is entry 0's centre minus half a hop and the length is seven
		// whole hops at both rates, so the note ends half a hop after the last
		// centre.
		for (const int sampleRate : {rate44100, rate48000})
		{
			checkNear("the spacing of a 512-frame hop", spacingOf(sampleRate),
				512.0 / static_cast<double>(sampleRate));
			checkNear("start of entry 0", expectedStart(0, sampleRate),
				centreTime(0, sampleRate) - spacingOf(sampleRate) / 2.0);
			checkNear("seven whole hops", expectedLength(0, 6, sampleRate),
				7.0 * spacingOf(sampleRate));
			const auto notes = notesFromPitchTrack(
				TrackBuilder(sampleRate).run(7, 220.0, 0.8).track(), jumpCents,
				gapSeconds, minSeconds);
			checkCount("a 7-entry run", notes, 1);
			checkNear("half a hop past the last centre",
				noteAt(notes, 0).start + noteAt(notes, 0).length,
				centreTime(6, sampleRate) + spacingOf(sampleRate) / 2.0);
		}
	}

	// Rule 5: a new note starts when the hertz moved by more than centsJump in
	// one step - strictly more, against the entry before, by size and not sign.
	void aJumpBiggerThanTheRuleStartsANote()
	{
		// 99 against a rule of 100 continues; 101 splits.
		const auto up99 = TrackBuilder(rate44100).run(4, 220.0)
			.run(4, hzAtCents(220.0, 99.0)).track();
		checkCount("99 cents against a rule of 100",
			notesFromPitchTrack(up99, 100.0, gapSeconds, minSeconds), 1);

		const auto up101 = TrackBuilder(rate44100).run(6, 220.0)
			.run(6, hzAtCents(220.0, 101.0)).track();
		const auto split101 = notesFromPitchTrack(up101, 100.0, gapSeconds,
			minSeconds);
		checkCount("101 cents against a rule of 100", split101, 2);
		checkNote("the note before the 101-cent step", noteAt(split101, 0),
			expectedStart(0, rate44100), expectedLength(0, 5, rate44100), 57,
			1.0);
		checkNote("the note after it", noteAt(split101, 1),
			expectedStart(6, rate44100), expectedLength(6, 11, rate44100), 58,
			1.0);
		checkInvariants("a split over a 101-cent step", split101);

		// An octave is kept by a rule of exactly 1200 and split by 1199.
		const auto octave = TrackBuilder(rate44100).run(5, 220.0).run(5, 440.0)
			.track();
		checkCount("1200 cents against a rule of 1200",
			notesFromPitchTrack(octave, 1200.0, gapSeconds, minSeconds), 1);
		const auto octaveSplit = notesFromPitchTrack(octave, 1199.0, gapSeconds,
			minSeconds);
		checkCount("1200 cents against a rule of 1199", octaveSplit, 2);
		checkNote("the note under a rule of 1199", noteAt(octaveSplit, 0),
			expectedStart(0, rate44100), expectedLength(0, 4, rate44100), 57,
			1.0);
		checkNote("and the one after it", noteAt(octaveSplit, 1),
			expectedStart(5, rate44100), expectedLength(5, 9, rate44100), 69,
			1.0);
		checkInvariants("a split over an octave", octaveSplit);

		// Rule 0: the same hertz never moves, and 1 cent is already a move.
		const auto sameHertz = TrackBuilder(rate44100).run(8, 220.0).track();
		checkCount("the same hertz at rule 0",
			notesFromPitchTrack(sameHertz, 0.0, gapSeconds, minSeconds), 1);
		const auto oneCent = TrackBuilder(rate44100).run(5, 220.0)
			.run(5, hzAtCents(220.0, 1.0)).track();
		checkCount("1 cent at rule 0",
			notesFromPitchTrack(oneCent, 0.0, gapSeconds, minSeconds), 2);

		// The step is against the entry before, not against the note's first
		// entry: eight steps of 60 cents climb an octave and stay one note,
		// keyed on the median entry, 240 cents above the first.
		auto creeping = TrackBuilder(rate44100);
		for (int step = 0; step <= 8; ++step)
		{
			creeping.entry(hzAtCents(220.0, 60.0 * step));
		}
		const auto creep = notesFromPitchTrack(creeping.track(), 100.0,
			gapSeconds, minSeconds);
		checkCount("eight steps of 60 cents", creep, 1);
		checkNote("the creeping octave", noteAt(creep, 0),
			expectedStart(0, rate44100), expectedLength(0, 8, rate44100), 59,
			1.0);

		// A fall counts by its size.
		const auto down101 = TrackBuilder(rate44100).run(5, 440.0)
			.run(5, hzAtCents(220.0, 101.0)).track();
		const auto fell = notesFromPitchTrack(down101, 100.0, gapSeconds,
			minSeconds);
		checkCount("a fall of over 100 cents", fell, 2);
		checkNote("the note before the fall", noteAt(fell, 0),
			expectedStart(0, rate44100), expectedLength(0, 4, rate44100), 69,
			1.0);
		checkNote("the note after it", noteAt(fell, 1), expectedStart(5, rate44100),
			expectedLength(5, 9, rate44100), 58, 1.0);

		// Rule 11: a parameter that is not a finite number above 0 counts as 0,
		// so NaN, -1 and both infinities answer exactly as 0 does - on a track
		// where all three rules bite.
		auto allThree = TrackBuilder(rate44100);
		allThree.run(2, 220.0).rest(1).run(1, 440.0);
		const auto asZero = notesFromPitchTrack(allThree.track(), 0.0, 0.0, 0.0);
		checkCount("rules 0, 0, 0 on that track", asZero, 2);
		for (const double junkRule : {notANumber, -1.0, infinity, -infinity})
		{
			const auto same = notesFromPitchTrack(allThree.track(), junkRule,
				junkRule, junkRule);
			QVERIFY2(sameNotes(asZero, same),
				("rule " + QString::number(junkRule) + " gave" + describe(same)
					+ ", rules 0, 0, 0 gave" + describe(asZero))
				.toUtf8().constData());
		}
		// One parameter at a time, the others still the stated rules.
		checkCount("a NaN centsJump is 0",
			notesFromPitchTrack(up101, notANumber, gapSeconds, minSeconds), 2);
		checkCount("a NaN maxGapSeconds is 0", notesFromPitchTrack(
			TrackBuilder(rate44100).run(5, 220.0).rest(1).run(5, 220.0).track(),
			jumpCents, notANumber, minSeconds), 2);
		checkCount("an infinite minNoteSeconds is 0", notesFromPitchTrack(
			TrackBuilder(rate44100).run(2, 220.0).track(), jumpCents, gapSeconds,
			infinity), 1);
	}

	// Rule 5: a pitchless run of at most maxGapSeconds lies inside the note and
	// a longer one leaves it outside both - measured in whole hops, and strictly
	// greater.
	void unvoicedRunsBridgeOrSplit()
	{
		for (const int sampleRate : {rate44100, rate48000})
		{
			// 4 pitchless entries: 46.4 ms at 44100 Hz, 42.7 ms at 48000 Hz -
			// inside a rule of 0.05 s, so one note over all 14 entries.
			const auto bridged = notesFromPitchTrack(TrackBuilder(sampleRate)
				.run(5, 220.0).rest(4).run(5, 220.0).track(), jumpCents,
				gapSeconds, minSeconds);
			checkCount("4 pitchless entries bridge", bridged, 1);
			checkNote("a bridged note keeps its own start and does not stretch",
				noteAt(bridged, 0), expectedStart(0, sampleRate),
				expectedLength(0, 13, sampleRate), 57, 1.0);
			checkNear("the bridged note is 14 whole hops long",
				noteAt(bridged, 0).length, 14.0 * spacingOf(sampleRate));

			// 5 pitchless entries: 58.0 ms and 53.3 ms, past the rule, so two
			// notes with the pitchless time belonging to neither.
			const auto split = notesFromPitchTrack(TrackBuilder(sampleRate)
				.run(5, 220.0).rest(5).run(5, 220.0).track(), jumpCents,
				gapSeconds, minSeconds);
			checkCount("5 pitchless entries split", split, 2);
			checkNote("the note before the gap", noteAt(split, 0),
				expectedStart(0, sampleRate), expectedLength(0, 4, sampleRate),
				57, 1.0);
			checkNote("the note after the gap", noteAt(split, 1),
				expectedStart(10, sampleRate), expectedLength(10, 14, sampleRate),
				57, 1.0);
			checkNear("the gap lies outside both notes",
				noteAt(split, 1).start
					- (noteAt(split, 0).start + noteAt(split, 0).length),
				5.0 * spacingOf(sampleRate));
			checkInvariants("a split note list", split);

			// The comparison is exactly greater: a run of the rule's own length
			// continues the note, and a rule one ulp shorter - a run one ulp
			// longer than the rule - splits.
			const auto exactlyTheRule = 5.0 * spacingOf(sampleRate);
			checkCount("a run of exactly maxGapSeconds continues",
				notesFromPitchTrack(TrackBuilder(sampleRate).run(5, 220.0)
					.rest(5).run(5, 220.0).track(), jumpCents, exactlyTheRule,
					minSeconds), 1);
			checkCount("one ulp past the rule splits",
				notesFromPitchTrack(TrackBuilder(sampleRate).run(5, 220.0)
					.rest(5).run(5, 220.0).track(), jumpCents,
					std::nextafter(exactlyTheRule, 0.0), minSeconds), 2);

			// Rule 0: one pitchless entry splits, and none does not.
			const auto oneRest = notesFromPitchTrack(TrackBuilder(sampleRate)
				.run(5, 220.0).rest(1).run(5, 220.0).track(), jumpCents, 0.0,
				minSeconds);
			checkCount("one pitchless entry at rule 0", oneRest, 2);
			checkNote("the note before the single rest", noteAt(oneRest, 0),
				expectedStart(0, sampleRate), expectedLength(0, 4, sampleRate),
				57, 1.0);
			checkNote("the note after it", noteAt(oneRest, 1),
				expectedStart(6, sampleRate), expectedLength(6, 10, sampleRate),
				57, 1.0);
			checkCount("no pitchless entry at rule 0", notesFromPitchTrack(
				TrackBuilder(sampleRate).run(5, 220.0).run(5, 220.0).track(),
				jumpCents, 0.0, minSeconds), 1);
		}

		// A bridged gap does not stretch a note: 2 pitchless entries between
		// two different pitches keep the first note 5 hops long and leave the
		// pitchless time between the two notes, so they never overlap.
		const auto bridgedJump = notesFromPitchTrack(TrackBuilder(rate44100)
			.run(5, 220.0).rest(2).run(5, 440.0).track(), jumpCents, gapSeconds,
			minSeconds);
		checkCount("a bridged gap between two pitches", bridgedJump, 2);
		checkNote("the first note keeps its own length", noteAt(bridgedJump, 0),
			expectedStart(0, rate44100), expectedLength(0, 4, rate44100), 57,
			1.0);
		checkNote("the second starts at the first judged entry after the gap",
			noteAt(bridgedJump, 1), expectedStart(7, rate44100),
			expectedLength(7, 11, rate44100), 69, 1.0);
		checkInvariants("a bridged gap and a jump", bridgedJump);

		// The jump is measured against the judged entry before, across a gap
		// that was bridged: the same hertz on both sides keeps one note.
		checkCount("a bridged gap under the same hertz", notesFromPitchTrack(
			TrackBuilder(rate44100).run(5, 220.0).rest(2).run(5, 220.0).track(),
			jumpCents, gapSeconds, minSeconds), 1);
	}

	// Rule 4 and rule 5: pitchless entries at either end belong to no note.
	void leadingAndTrailingPitchlessEntriesAreNotNotes()
	{
		for (const int sampleRate : {rate44100, rate48000})
		{
			const auto notes = notesFromPitchTrack(TrackBuilder(sampleRate)
				.rest(3).run(5, 220.0).rest(4).track(), jumpCents, gapSeconds,
				minSeconds);
			checkCount("rests at both ends", notes, 1);
			checkNote("the note is entries 3-7 only", noteAt(notes, 0),
				expectedStart(3, sampleRate), expectedLength(3, 7, sampleRate),
				57, 1.0);

			checkCount("a leading rest only", notesFromPitchTrack(
				TrackBuilder(sampleRate).rest(3).run(5, 220.0).track(),
				jumpCents, gapSeconds, minSeconds), 1);
			const auto trailing = notesFromPitchTrack(TrackBuilder(sampleRate)
				.run(5, 220.0).rest(4).track(), jumpCents, gapSeconds,
				minSeconds);
			checkCount("a trailing rest only", trailing, 1);
			checkNote("a trailing rest does not stretch the note",
				noteAt(trailing, 0), expectedStart(0, sampleRate),
				expectedLength(0, 4, sampleRate), 57, 1.0);
		}

		// A long run of pitchless entries on its own is no note at all.
		checkCount("nothing but rests", notesFromPitchTrack(
			TrackBuilder(rate44100).rest(30).track(), jumpCents, gapSeconds,
			minSeconds), 0);
	}

	// Rule 6: a note shorter than minNoteSeconds is dropped, compared against
	// the length rule 4 gave it, and dropping one never merges or moves its
	// neighbours.
	void shortNotesAreDroppedAtTheStatedLength()
	{
		const auto twoEntries = TrackBuilder(rate44100).run(2, 220.0).track();
		// Its length is 0.023219954648526074 s at 44100 Hz - 2 * 512 / 44100.
		checkCount("a 2-entry note against 0.024",
			notesFromPitchTrack(twoEntries, jumpCents, gapSeconds, 0.024), 0);
		const auto kept = notesFromPitchTrack(twoEntries, jumpCents, gapSeconds,
			0.023);
		checkCount("a 2-entry note against 0.023", kept, 1);
		checkNote("the exact length is kept", noteAt(kept, 0),
			expectedStart(0, rate44100), 0.023219954648526074, 57, 1.0);
		// The comparison keeps the exact value: a rule of the length itself
		// keeps the note, one ulp past it drops it.
		checkCount("a rule of the length itself keeps it", notesFromPitchTrack(
			twoEntries, jumpCents, gapSeconds,
			expectedLength(0, 1, rate44100)), 1);
		checkCount("one ulp past its length drops it", notesFromPitchTrack(
			twoEntries, jumpCents, gapSeconds,
			std::nextafter(expectedLength(0, 1, rate44100), infinity)), 0);

		const auto threeEntries = TrackBuilder(rate44100).run(3, 220.0).track();
		checkCount("a 3-entry note against 0.035",
			notesFromPitchTrack(threeEntries, jumpCents, gapSeconds, 0.035), 0);
		const auto threeKept = notesFromPitchTrack(threeEntries, jumpCents,
			gapSeconds, 0.034);
		checkCount("a 3-entry note against 0.034", threeKept, 1);
		checkNote("that 3-entry note", noteAt(threeKept, 0),
			expectedStart(0, rate44100), 0.034829931972789115, 57, 1.0);

		// One hop of pitch is a note at rule 0 and is dropped by any rule above
		// its length.
		const auto oneEntry = TrackBuilder(rate44100).run(1, 220.0).track();
		checkCount("a one-entry note at rule 0",
			notesFromPitchTrack(oneEntry, 0.0, 0.0, 0.0), 1);
		checkCount("a one-entry note against 0.012",
			notesFromPitchTrack(oneEntry, 0.0, 0.0, 0.012), 0);

		// Dropping the short note never merges or moves the survivor: it keeps
		// its own start at entry 7 and its own length.
		const auto survivor = notesFromPitchTrack(TrackBuilder(rate44100)
			.run(2, 220.0).rest(5).run(6, 330.0).track(), jumpCents, gapSeconds,
			0.04);
		checkCount("the short note dropped, the long one kept", survivor, 1);
		checkNote("the survivor is untouched", noteAt(survivor, 0),
			expectedStart(7, rate44100), expectedLength(7, 12, rate44100), 64,
			1.0);
		checkInvariants("after a drop", survivor);

		// Both rates: the same rules over the shorter hop at 48000 Hz.
		checkCount("a 2-entry note at 48000 Hz against 0.022",
			notesFromPitchTrack(TrackBuilder(rate48000).run(2, 220.0).track(),
				jumpCents, gapSeconds, 0.022), 0);
		const auto at48000 = notesFromPitchTrack(
			TrackBuilder(rate48000).run(2, 220.0).track(), jumpCents, gapSeconds,
			0.021);
		checkCount("a 2-entry note at 48000 Hz against 0.021", at48000, 1);
		checkNote("its length is 2 hops at 48000 Hz", noteAt(at48000, 0),
			expectedStart(0, rate48000), expectedLength(0, 1, rate48000), 57,
			1.0);
	}

	// Rule 7: the key is the median hertz of the note's judged entries - the
	// value at index (n - 1) / 2 of the values sorted ascending, the lower
	// middle of an even count - and not the mean.
	void theMedianFrequencyBecomesTheKey()
	{
		// Five entries from 440 down to 196 in the worst order: the 3rd of the
		// five sorted values, 261.63 Hz, gives the key 60.
		auto five = TrackBuilder(rate44100);
		for (const double hz : {440.0, 220.0, 330.0, 261.63, 196.0})
		{
			five.entry(hz);
		}
		const auto fiveNotes = notesFromPitchTrack(five.track(), 5000.0,
			gapSeconds, 0.0);
		checkCount("five entries, one note", fiveNotes, 1);
		checkNote("the median of five is the 3rd sorted value",
			noteAt(fiveNotes, 0), expectedStart(0, rate44100),
			expectedLength(0, 4, rate44100), 60, 1.0);

		// Four entries: the lower of the two middle values, so 220 Hz and key
		// 57 where the mean of the four would give 58.
		auto four = TrackBuilder(rate44100);
		for (const double hz : {220.0, 233.08, 220.0, 233.08})
		{
			four.entry(hz);
		}
		const auto fourNotes = notesFromPitchTrack(four.track(), 5000.0,
			gapSeconds, 0.0);
		checkCount("four entries, one note", fourNotes, 1);
		checkNote("the lower middle of four", noteAt(fourNotes, 0),
			expectedStart(0, rate44100), expectedLength(0, 3, rate44100), 57,
			1.0);

		// Half the run one pitch and half another, alternating: the lower
		// middle of [220, 220, 440, 440] is 220 Hz, where the mean would give
		// 330 Hz and key 64.
		auto halves = TrackBuilder(rate44100);
		for (const double hz : {440.0, 220.0, 440.0, 220.0})
		{
			halves.entry(hz);
		}
		const auto halvesNotes = notesFromPitchTrack(halves.track(), 5000.0,
			gapSeconds, 0.0);
		checkCount("alternating halves", halvesNotes, 1);
		QVERIFY2(noteAt(halvesNotes, 0).key == 57,
			("the lower middle of [220, 220, 440, 440] is 220 Hz, got key "
				+ QString::number(noteAt(halvesNotes, 0).key))
			.toUtf8().constData());

		// One entry an octave off inside five does not move the median.
		auto slipped = TrackBuilder(rate44100);
		slipped.run(2, 220.0).entry(110.0).run(2, 220.0);
		const auto slippedNotes = notesFromPitchTrack(slipped.track(), 5000.0,
			gapSeconds, 0.0);
		checkCount("an octave slip inside five", slippedNotes, 1);
		checkNote("the slip does not move the median", noteAt(slippedNotes, 0),
			expectedStart(0, rate44100), expectedLength(0, 4, rate44100), 57,
			1.0);

		// The median is taken over the judged entries of this note only: an
		// unvoiced entry and a 0 Hz entry between two notes contribute nothing,
		// and neither does an entry whose confidence is junk.
		auto twoNotes = TrackBuilder(rate44100);
		twoNotes.run(3, 220.0).entry(std::nullopt).entry(0.0).run(3, 440.0);
		const auto apart = notesFromPitchTrack(twoNotes.track(), jumpCents, 0.0,
			0.0);
		checkCount("two notes over two junk entries", apart, 2);
		QVERIFY2(noteAt(apart, 0).key == 57 && noteAt(apart, 1).key == 69,
			("each note is keyed on its own entries, got "
				+ QString::number(noteAt(apart, 0).key) + " and "
				+ QString::number(noteAt(apart, 1).key))
			.toUtf8().constData());
	}

	// Rule 7: the median hertz is clamped into the MIDI range first and rounded
	// to the nearest whole key then, with A4 = 440 Hz at key 69.
	void theKeyIsTheNearestWholeKeyAndStaysInTheMidiRange()
	{
		// 440 Hz is key 69, and +-40 / +-60 cents around it land on the nearest
		// key: 69, 69, 70, 69, 68.
		struct KeyCase
		{
			double cents;
			int key;
		};
		for (const KeyCase testCase : {KeyCase{0.0, 69}, KeyCase{40.0, 69},
				KeyCase{60.0, 70}, KeyCase{-40.0, 69}, KeyCase{-60.0, 68}})
		{
			const auto notes = notesFromPitchTrack(TrackBuilder(rate44100)
				.run(7, hzAtCents(440.0, testCase.cents)).track(), jumpCents,
				gapSeconds, minSeconds);
			checkCount("a run at a stated cents offset", notes, 1);
			QVERIFY2(noteAt(notes, 0).key == testCase.key,
				(QString("%1 cents around 440 Hz gave key %2, expected %3")
					.arg(testCase.cents).arg(noteAt(notes, 0).key)
					.arg(testCase.key)).toUtf8().constData());
		}

		// Clamped at both ends of the MIDI range, and 20 Hz is inside it and so
		// is rounded (15.49 -> 15) rather than clamped.
		struct HzCase
		{
			double hz;
			int key;
		};
		for (const HzCase testCase : {HzCase{440.0, 69}, HzCase{220.0, 57},
				HzCase{20.0, 15}, HzCase{1e9, 127}, HzCase{1e-9, 0},
				HzCase{1e-300, 0}, HzCase{1e300, 127}})
		{
			const auto notes = notesFromPitchTrack(TrackBuilder(rate44100)
				.run(7, testCase.hz).track(), jumpCents, gapSeconds, minSeconds);
			checkCount("a run at a stated hertz", notes, 1);
			QVERIFY2(noteAt(notes, 0).key == testCase.key,
				(QString("%1 Hz gave key %2, expected %3").arg(testCase.hz)
					.arg(noteAt(notes, 0).key).arg(testCase.key))
				.toUtf8().constData());
		}

		// No frequency, however absurd, puts a key outside what addNoteTrack()
		// takes.
		auto extremes = TrackBuilder(rate44100);
		for (const double hz : {5.0, 20.0, 50.0, 440.0, 1000.0, 20000.0, 1e-7,
				1e12, 1e308})
		{
			extremes.entry(hz, 1.0).rest(1);
		}
		const auto wide = notesFromPitchTrack(extremes.track(), 0.0, 0.0, 0.0);
		checkCount("one note per extreme frequency", wide, 9);
		checkInvariants("the extreme keys", wide);
	}

	// Rule 8: the velocity is the median of the note's judged entries'
	// confidences, each clamped into [0, 1] and taken as 0 when it is not a
	// finite number; rule 4 fixes the channel at 0.
	void theVelocityIsTheMedianConfidence()
	{
		auto confidences = TrackBuilder(rate44100);
		for (const double confidence : {0.9, 0.4, 0.7, 0.2, 0.6})
		{
			confidences.entry(220.0, confidence);
		}
		const auto median = notesFromPitchTrack(confidences.track(), 0.0,
			gapSeconds, 0.0);
		checkCount("five confidences, one note", median, 1);
		checkNote("the median confidence", noteAt(median, 0),
			expectedStart(0, rate44100), expectedLength(0, 4, rate44100), 57,
			0.6);

		// Above 1 counts as 1, below 0 as 0, NaN and infinity as 0: the median
		// of [1, 0, 0, 0, 1] is 0.0.
		auto junk = TrackBuilder(rate44100);
		for (const double confidence : {5.0, -3.0, notANumber, infinity, 1.0})
		{
			junk.entry(220.0, confidence);
		}
		const auto clamped = notesFromPitchTrack(junk.track(), 0.0, gapSeconds,
			0.0);
		checkCount("the junk confidences", clamped, 1);
		checkNear("the clamped median confidence", noteAt(clamped, 0).velocity,
			0.0, exactLevel);
		QCOMPARE(noteAt(clamped, 0).channel, 0);

		// The lower middle of an even count, and an unvoiced entry's confidence
		// of 0.0 never joins a note.
		auto even = TrackBuilder(rate44100);
		even.entry(220.0, 0.2).entry(220.0, 0.8);
		const auto evenNotes = notesFromPitchTrack(even.track(), 0.0, gapSeconds,
			0.0);
		checkCount("two confidences", evenNotes, 1);
		checkNear("the lower middle of two", noteAt(evenNotes, 0).velocity, 0.2,
			exactLevel);

		auto overARest = TrackBuilder(rate44100);
		overARest.run(3, 220.0, 0.4).rest(1).run(3, 220.0, 0.9);
		const auto bridgedLevels = notesFromPitchTrack(overARest.track(),
			jumpCents, gapSeconds, 0.0);
		checkCount("two runs over a rest, bridged", bridgedLevels, 1);
		checkNear("the rest's 0.0 confidence is not in the median",
			noteAt(bridgedLevels, 0).velocity, 0.4, exactLevel);
		const auto splitLevels = notesFromPitchTrack(overARest.track(), jumpCents,
			0.0, 0.0);
		checkCount("the same track split at gap 0", splitLevels, 2);
		checkNear("the first note's own median", noteAt(splitLevels, 0).velocity,
			0.4, exactLevel);
		checkNear("the second note's own median", noteAt(splitLevels, 1).velocity,
			0.9, exactLevel);

		// Always inside [0, 1], whatever the track said.
		checkInvariants("the clamped velocities", clamped);
		checkInvariants("the median velocities", median);
	}

	// Rule 3: no frequency, a non-finite frequency, a frequency at or below 0
	// and a non-finite time all count exactly like an unvoiced frame - they
	// split one at gap 0 and are bridged over at gap 0.05 - and no returned
	// number is ever NaN.
	void entriesWithoutAPitchAreJudgedLikeUnvoicedOnes()
	{
		struct JunkCase
		{
			std::optional<double> hz;
			double time;
		};
		const auto cases = std::vector<JunkCase>{
			{std::nullopt, centreTime(3, rate44100)},
			{0.0, centreTime(3, rate44100)},
			{-440.0, centreTime(3, rate44100)},
			{notANumber, centreTime(3, rate44100)},
			{infinity, centreTime(3, rate44100)},
			{-infinity, centreTime(3, rate44100)},
			{220.0, notANumber},   // a usable hertz at a NaN time
			{220.0, infinity},    // a usable hertz at an infinite time
		};

		for (const JunkCase& testCase : cases)
		{
			auto junky = TrackBuilder(rate44100);
			junky.run(3, 220.0).entryAt(testCase.time, testCase.hz, 0.5)
				.run(3, 220.0);

			// At gap 0 that single entry splits, exactly like one rest.
			const auto split = notesFromPitchTrack(junky.track(), jumpCents,
				0.0, 0.0);
			checkCount("a junk entry at gap 0 splits", split, 2);
			checkNote("the note before the junk entry", noteAt(split, 0),
				expectedStart(0, rate44100), expectedLength(0, 2, rate44100), 57,
				1.0);
			checkNote("the note after it", noteAt(split, 1),
				expectedStart(4, rate44100), expectedLength(4, 6, rate44100), 57,
				1.0);
			checkInvariants("a split over a junk entry", split);

			// At gap 0.05 it is bridged over into one note over entries 0-6,
			// and it contributes nothing to the key or the level.
			const auto bridged = notesFromPitchTrack(junky.track(), jumpCents,
				gapSeconds, minSeconds);
			checkCount("a junk entry at gap 0.05 is bridged", bridged, 1);
			checkNote("one note spanning entries 0-6", noteAt(bridged, 0),
				expectedStart(0, rate44100), expectedLength(0, 6, rate44100), 57,
				1.0);
			checkInvariants("a bridge over a junk entry", bridged);

			// It can end a note and never start one: the note begins at the
			// first usable entry after it.
			auto leading = TrackBuilder(rate44100);
			leading.entryAt(testCase.time, testCase.hz, 0.5).run(5, 220.0);
			const auto startsAfter = notesFromPitchTrack(leading.track(),
				jumpCents, gapSeconds, minSeconds);
			checkCount("a leading junk entry belongs to no note", startsAfter, 1);
			checkNote("the note starts at entry 1", noteAt(startsAfter, 0),
				expectedStart(1, rate44100), expectedLength(1, 5, rate44100), 57,
				1.0);
		}

		// Nothing in a returned note is NaN, not even for a track that is
		// mostly NaN.
		auto nasty = TrackBuilder(rate44100);
		nasty.entry(0.0).entry(std::nullopt).entry(1e9).entry(notANumber)
			.entry(1e-12).entry(-440.0).entry(infinity).run(2, 20.0);
		const auto nastyNotes = notesFromPitchTrack(nasty.track(), 0.0, 0.0, 0.0);
		checkCount("the mostly-NaN track still answers", nastyNotes, 3);
		checkNoNaN("the mostly-NaN track", nastyNotes);
		QVERIFY2(noteAt(nastyNotes, 2).key == 15,
			("the 20 Hz pair gave key "
				+ QString::number(noteAt(nastyNotes, 2).key) + ", expected 15")
			.toUtf8().constData());
	}

	// Rule 2: the entries are the ones `pitch` holds and `entries` is never
	// read; the hop comes from `sampleRate`, not from the entry times' index.
	void entriesAndPitchSizeMayDisagree()
	{
		const auto base = TrackBuilder(rate44100).run(6, 220.0).track();
		for (const lmms::f_cnt_t claim : {lmms::f_cnt_t(0), lmms::f_cnt_t(40),
				lmms::f_cnt_t(-5), lmms::f_cnt_t(4)})
		{
			auto track = base;
			track.entries = claim;
			const auto notes = notesFromPitchTrack(track, jumpCents, gapSeconds,
				minSeconds);
			checkCount("six held entries while entries says otherwise", notes,
				1);
			checkNote("the same note every time", noteAt(notes, 0),
				expectedStart(0, rate44100), expectedLength(0, 5, rate44100), 57,
				1.0);
		}

		// A claim below the held count does not truncate the split either: the
		// 7 held entries are split on all 7 of them.
		const auto splitTrack = TrackBuilder(rate44100).run(3, 220.0).rest(1)
			.run(3, 220.0).track();
		for (const lmms::f_cnt_t claim : {lmms::f_cnt_t(0), lmms::f_cnt_t(2),
				lmms::f_cnt_t(-100)})
		{
			auto track = splitTrack;
			track.entries = claim;
			const auto notes = notesFromPitchTrack(track, jumpCents, 0.0, 0.0);
			checkCount("the split ignores the entry count", notes, 2);
			checkNote("the first of the two", noteAt(notes, 0),
				expectedStart(0, rate44100), expectedLength(0, 2, rate44100), 57,
				1.0);
			checkNote("the second of the two", noteAt(notes, 1),
				expectedStart(4, rate44100), expectedLength(4, 6, rate44100), 57,
				1.0);
		}

		// `frames` is not read either.
		auto ignored = TrackBuilder(rate44100).run(6, 220.0).track();
		ignored.frames = -1;
		const auto ignoredNotes = notesFromPitchTrack(ignored, jumpCents,
			gapSeconds, minSeconds);
		checkCount("a nonsense frames field", ignoredNotes, 1);
		checkNote("still the same note", noteAt(ignoredNotes, 0),
			expectedStart(0, rate44100), expectedLength(0, 5, rate44100), 57,
			1.0);
	}

	// Rule 10: a pitch that wobbles within centsJump per hop, or that climbs
	// steadily by less than centsJump per hop, is one note keyed on the median
	// of the run - not one note per hop and not one per inflection.
	void vibratoAndASlowGlideStayOneNote()
	{
		// 220 Hz swinging +-25 cents at 5 Hz for about 2 s: 169 entries at
		// 44100 Hz and 184 at 48000 Hz, at most 9.2 cents between neighbours.
		struct VibratoCase
		{
			int sampleRate;
			int entries;
		};
		for (const VibratoCase testCase : {VibratoCase{rate44100, 169},
				VibratoCase{rate48000, 184}})
		{
			const auto track = syntheticVibrato(testCase.sampleRate,
				testCase.entries, 220.0, 25.0, 5.0);
			QCOMPARE(static_cast<int>(track.pitch.size()), testCase.entries);

			// The fixture really does stay inside the rule per hop.
			auto worstStep = 0.0;
			for (std::size_t i = 1; i < track.pitch.size(); ++i)
			{
				worstStep = std::max(worstStep,
					centsStep(track.pitch[i - 1], track.pitch[i]));
			}
			checkTrue("the vibrato fixture stays inside one jump of "
				+ QString::number(jumpCents) + " cents (worst hop "
				+ QString::number(worstStep, 'f', 2) + ")",
				worstStep < jumpCents);

			const auto notes = notesFromPitchTrack(track, jumpCents, gapSeconds,
				minSeconds);
			checkCount("a vibrato is one note", notes, 1);
			checkNote("the vibrato's note", noteAt(notes, 0),
				expectedStart(0, testCase.sampleRate),
				expectedLength(0, testCase.entries - 1, testCase.sampleRate), 57,
				0.99);
		}

		// A slow glide 200 -> 600 Hz over about 2 s: 1902 cents in 172 steps is
		// 11 cents per hop, so one note keyed on its median, the geometric
		// middle of 346.4 Hz, key 65.
		const int glideEntries = 173;
		auto glide = TrackBuilder(rate44100);
		for (int m = 0; m < glideEntries; ++m)
		{
			glide.entry(200.0 * std::pow(3.0, static_cast<double>(m)
				/ static_cast<double>(glideEntries - 1)), 0.98);
		}
		const auto glideTrack = glide.track();
		auto worstGlideStep = 0.0;
		for (std::size_t i = 1; i < glideTrack.pitch.size(); ++i)
		{
			worstGlideStep = std::max(worstGlideStep,
				centsStep(glideTrack.pitch[i - 1], glideTrack.pitch[i]));
		}
		checkTrue("the glide fixture stays inside one jump of "
			+ QString::number(jumpCents) + " cents (worst hop "
			+ QString::number(worstGlideStep, 'f', 2) + ")",
			worstGlideStep < jumpCents);

		const auto glideNotes = notesFromPitchTrack(glideTrack, jumpCents,
			gapSeconds, minSeconds);
		checkCount("a 2 s glide is one note", glideNotes, 1);
		checkNear("the glide's start", noteAt(glideNotes, 0).start,
			expectedStart(0, rate44100));
		checkNear("the glide's length", noteAt(glideNotes, 0).length,
			expectedLength(0, glideEntries - 1, rate44100));
		checkNear("the glide's velocity", noteAt(glideNotes, 0).velocity, 0.98,
			exactLevel);
		QVERIFY2(noteAt(glideNotes, 0).key == 65,
			("the glide's median gave key "
				+ QString::number(noteAt(glideNotes, 0).key) + ", expected 65")
			.toUtf8().constData());

		// Across an octave in a single hop it is a different matter: that is the
		// stated parameter's choice, and one hop of 1902 cents splits.
		auto bigHop = TrackBuilder(rate44100);
		for (const double hz : {200.0, 600.0})
		{
			bigHop.entry(hz);
		}
		checkCount("one hop across an octave", notesFromPitchTrack(
			bigHop.track(), jumpCents, gapSeconds, 0.0), 2);
	}

	// Rule 9: the notes come back in increasing start order, each starting at
	// or after the end of the one before, every length above 0.
	void notesNeitherOverlapNorGoBackwards()
	{
		// Three notes, split by single junk entries at gap 0.
		auto three = TrackBuilder(rate44100);
		three.run(3, 220.0).entry(std::nullopt).run(3, 330.0).entry(0.0)
			.run(3, 440.0);
		const auto notes = notesFromPitchTrack(three.track(), jumpCents, 0.0,
			0.0);
		checkCount("three notes", notes, 3);
		checkNote("the first", noteAt(notes, 0), expectedStart(0, rate44100),
			expectedLength(0, 2, rate44100), 57, 1.0);
		checkNote("the second", noteAt(notes, 1), expectedStart(4, rate44100),
			expectedLength(4, 6, rate44100), 64, 1.0);
		checkNote("the third", noteAt(notes, 2), expectedStart(8, rate44100),
			expectedLength(8, 10, rate44100), 69, 1.0);
		checkInvariants("three notes", notes);

		// Every kind of boundary at once: rests at both ends, bridged gaps,
		// splits, jumps in both directions, junk of every form, short notes
		// dropped, at both rates and under three sets of rules.
		for (const int sampleRate : {rate44100, rate48000})
		{
			auto mixed = TrackBuilder(sampleRate);
			mixed.rest(2).run(4, 220.0, 0.9).entry(std::nullopt)
				.run(1, hzAtCents(220.0, 101.0), notANumber).rest(6)
				.run(2, 110.0).run(2, hzAtCents(110.0, -101.0))
				.entry(notANumber).entry(220.0, notANumber)
				.run(3, 880.0, 0.25).entry(-1.0).rest(1).run(1, 440.0)
				.rest(1);
			const auto track = mixed.track();
			const auto lists = std::vector<std::vector<MidiFileNote>>{
				notesFromPitchTrack(track, jumpCents, gapSeconds, minSeconds),
				notesFromPitchTrack(track, 0.0, 0.0, 0.0),
				notesFromPitchTrack(track, 1200.0, 1.0, 0.0),
			};
			for (const auto& list : lists)
			{
				checkInvariants("a mixed track", list);
				checkNoNaN("a mixed track", list);
			}
			// The order is the order of the judged entries, so the starts here
			// really increase rather than merely not decrease.
			for (std::size_t i = 1; i < lists[1].size(); ++i)
			{
				QVERIFY2(lists[1][i].start > lists[1][i - 1].start,
					("note " + QString::number(i) + " does not start after note "
						+ QString::number(i - 1) + describe(lists[1]))
					.toUtf8().constData());
			}
		}
	}

	// The list is what addNoteTrack() takes: everything it refuses is impossible
	// here, and the engine really accepts the notes of a deliberately junky
	// track in one clip.
	void theNotesAreAcceptedByAddNoteTrack()
	{
		auto* song = lmms::Engine::getSong();
		song->setTempo(120);

		// The task file's junk track: 0.0, nullopt, 1e9, NaN, 1e-12, -440, Inf
		// and then two entries at 20 Hz, one of them with a NaN confidence.
		auto junky = TrackBuilder(rate44100);
		junky.entry(0.0).entry(std::nullopt).entry(1e9, 1.0).entry(notANumber)
			.entry(1e-12, 0.5).entry(-440.0).entry(infinity)
			.run(2, 20.0, notANumber);
		const auto notes = notesFromPitchTrack(junky.track(), 0.0, 0.0, 0.0);
		checkCount("the junky track answers", notes, 3);
		checkInvariants("the junky track", notes);
		checkNoNaN("the junky track", notes);
		checkNote("1e9 Hz clamps to the top key", noteAt(notes, 0),
			expectedStart(2, rate44100), expectedLength(2, 2, rate44100), 127,
			1.0);
		checkNote("1e-12 Hz clamps to the bottom key", noteAt(notes, 1),
			expectedStart(4, rate44100), expectedLength(4, 4, rate44100), 0, 0.5);
		checkNote("the 20 Hz pair is key 15 with a NaN confidence",
			noteAt(notes, 2), expectedStart(7, rate44100),
			expectedLength(7, 8, rate44100), 15, 0.0);

		const auto tracksBefore = static_cast<int>(song->tracks().size());
		QString error = QStringLiteral("untouched");
		QVERIFY2(lmms::addNoteTrack(notes, "hummed junk", song, &error),
			("addNoteTrack refused: " + error).toUtf8().constData());
		QCOMPARE(error, QStringLiteral("untouched"));
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore + 1);

		// Exactly one clip on the new track, holding exactly the notes that
		// were produced.
		auto* added = song->tracks().back();
		QCOMPARE(static_cast<int>(added->numOfClips()), 1);
		auto* clip = static_cast<lmms::MidiClip*>(added->getClips().front());
		QCOMPARE(static_cast<int>(clip->notes().size()),
			static_cast<int>(notes.size()));

		// The same kind of junk at the rules the real recordings are measured
		// at: the one-hop note falls out under rule 6 and what is left is still
		// accepted.
		auto mixed = TrackBuilder(rate44100);
		mixed.entry(std::nullopt).run(9, 329.63).entry(0.0).run(1, 587.33)
			.rest(7).run(6, 440.0, 0.3).entry(notANumber);
		const auto atRules = notesFromPitchTrack(mixed.track(), jumpCents,
			gapSeconds, minSeconds);
		checkCount("a junky track at the stated rules", atRules, 2);
		checkNote("the 329.63 Hz run", noteAt(atRules, 0),
			expectedStart(1, rate44100), expectedLength(1, 9, rate44100), 64,
			1.0);
		checkNote("the 440 Hz run", noteAt(atRules, 1),
			expectedStart(19, rate44100), expectedLength(19, 24, rate44100), 69,
			0.3);
		checkInvariants("the stated-rules track", atRules);
		QVERIFY2(lmms::addNoteTrack(atRules, "hummed line", song, &error),
			("addNoteTrack refused the stated-rules notes: " + error)
			.toUtf8().constData());
		auto* secondAdded = song->tracks().back();
		QCOMPARE(static_cast<int>(secondAdded->numOfClips()), 1);
		auto* secondClip = static_cast<lmms::MidiClip*>(
			secondAdded->getClips().front());
		QCOMPARE(static_cast<int>(secondClip->notes().size()),
			static_cast<int>(atRules.size()));
	}

	// Rule 12: the track is only read and the same track answers bit-identically
	// twice, with nothing leaking between calls.
	void theTrackIsOnlyReadAndACallRepeatsItself()
	{
		auto mixed = TrackBuilder(rate44100);
		mixed.rest(2).run(4, 220.0, 0.9).entry(std::nullopt)
			.run(1, hzAtCents(220.0, 101.0), notANumber).rest(6)
			.run(3, 440.0, 1.5).entry(-440.0).run(2, 196.0, -2.0).rest(3);
		const auto track = mixed.track();
		const auto untouched = track;

		const auto ruleSets = std::vector<std::array<double, 3>>{
			{jumpCents, gapSeconds, minSeconds},
			{0.0, 0.0, 0.0},
			{1200.0, 0.5, 0.0},
		};
		for (const auto& rules : ruleSets)
		{
			const auto first = notesFromPitchTrack(track, rules[0], rules[1],
				rules[2]);
			const auto second = notesFromPitchTrack(track, rules[0], rules[1],
				rules[2]);
			QVERIFY2(first.size() == second.size(),
				("the two calls gave " + QString::number(first.size())
					+ " and " + QString::number(second.size())
					+ " notes").toUtf8().constData());
			for (std::size_t i = 0; i < first.size(); ++i)
			{
				const auto pair = std::vector<MidiFileNote>{first[i], second[i]};
				QVERIFY2(first[i] == second[i],
					("note " + QString::number(i)
						+ " differs between two calls:" + describe(pair))
					.toUtf8().constData());
			}
			checkTrue("two calls at the same rules gave the same "
				+ QString::number(first.size()) + " notes bit for bit",
				sameNotes(first, second));

			// Nothing leaked between the calls: the first rule set again gives
			// the first answer.
			const auto again = notesFromPitchTrack(track, ruleSets[0][0],
				ruleSets[0][1], ruleSets[0][2]);
			const auto expected = notesFromPitchTrack(track, ruleSets[0][0],
				ruleSets[0][1], ruleSets[0][2]);
			QVERIFY2(sameNotes(again, expected),
				("a later call at the first rules gave" + describe(again)
					+ ", the first call gave" + describe(expected))
				.toUtf8().constData());

			// The track the caller handed over is untouched, NaN and all.
			QCOMPARE(static_cast<int>(track.pitch.size()),
				static_cast<int>(untouched.pitch.size()));
			QVERIFY2(sameTrack(track, untouched),
				"the call modified the pitch track it was given");
			QCOMPARE(track.entries, untouched.entries);
			QCOMPARE(track.frames, untouched.frames);
			QCOMPARE(track.sampleRate, untouched.sampleRate);
		}
	}

	// Real audio through the pair: a hummed, vibrato-swung 220 Hz note put
	// through estimatePitchTrack() becomes one note at key 57 with the seconds
	// rule 4 says, and the same line an octave up in its second half becomes two
	// notes on the exact keys.
	void aRenderedHummingLineBecomesItsNotes()
	{
		struct RenderedCase
		{
			int sampleRate;
			int seconds;
		};
		for (const RenderedCase testCase : {RenderedCase{rate44100, 2},
				RenderedCase{rate48000, 2}})
		{
			const auto frames = static_cast<f_cnt_t>(testCase.sampleRate)
				* testCase.seconds;
			const auto buffer = hummedTone(frames, testCase.sampleRate, 220.0,
				25.0, 5.0);
			const auto track = estimatePitchTrack(buffer.data(), buffer.size(),
				testCase.sampleRate);
			QVERIFY2(track != std::nullopt, "the hummed tone was not analysed");
			QCOMPARE(track->entries, entriesFor(frames, testCase.sampleRate));

			auto unvoiced = 0;
			for (const auto& entry : track->pitch)
			{
				if (!entry.frequency)
				{
					++unvoiced;
				}
			}
			checkTrue("the hummed vibrato leaves no unvoiced entry at "
				+ QString::number(testCase.sampleRate) + " Hz ("
				+ QString::number(unvoiced) + " of "
				+ QString::number(track->pitch.size()) + ")", unvoiced == 0);

			const auto notes = notesFromPitchTrack(*track, jumpCents,
				gapSeconds, minSeconds);
			checkCount("a hummed vibrato note is one note", notes, 1);
			checkNear("its start", noteAt(notes, 0).start,
				expectedStart(0, testCase.sampleRate));
			checkNear("its length is one hop per entry", noteAt(notes, 0).length,
				expectedLength(0, static_cast<int>(track->pitch.size()) - 1,
					testCase.sampleRate));
			QVERIFY2(noteAt(notes, 0).key == 57,
				("the hummed 220 Hz vibrato note came back at key "
					+ QString::number(noteAt(notes, 0).key) + ", expected 57")
				.toUtf8().constData());
			QVERIFY2(noteAt(notes, 0).velocity > 0.9,
				("a clean hummed tone came back with velocity "
					+ QString::number(noteAt(notes, 0).velocity))
				.toUtf8().constData());
			QCOMPARE(noteAt(notes, 0).channel, 0);
			checkInvariants("the hummed tone", notes);

			// The same line an octave up after half a second: two notes, the
			// exact keys, no overlap.
			const auto half = frames / 2;
			const auto upper = hummedTone(half, testCase.sampleRate, 440.0,
				25.0, 5.0);
			auto line = buffer;
			for (f_cnt_t n = 0; n < half; ++n)
			{
				line[half + n] = upper[n];
			}
			const auto analysed = estimatePitchTrack(line.data(), line.size(),
				testCase.sampleRate);
			QVERIFY2(analysed != std::nullopt,
				"the two-pitch line was not analysed");
			const auto lineNotes = notesFromPitchTrack(*analysed, jumpCents,
				gapSeconds, minSeconds);
			checkCount("a line of two hummed pitches", lineNotes, 2);
			QVERIFY2(noteAt(lineNotes, 0).key == 57
				&& noteAt(lineNotes, 1).key == 69,
				("the two-pitch line gave keys "
					+ QString::number(noteAt(lineNotes, 0).key) + " and "
					+ QString::number(noteAt(lineNotes, 1).key)
					+ ", expected 57 and 69").toUtf8().constData());
			checkInvariants("the two-pitch line", lineNotes);
		}
	}
};

QTEST_GUILESS_MAIN(NotesFromPitchTrackTest)

#include "NotesFromPitchTrackTest.moc"
