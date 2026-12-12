/*
 * PitchBendCurvesTest.cpp - unit tests for lmms::pitchBendCurves()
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
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

#include "EstimatePitchTrack.h"
#include "MidiFileReader.h"
#include "NotesFromPitchTrack.h"
#include "PitchBendCurves.h"
#include "SampleFrame.h"

namespace {

using lmms::estimatePitchTrack;
using lmms::f_cnt_t;
using lmms::MidiFileNote;
using lmms::notesFromPitchTrack;
using lmms::PitchBendPoint;
using lmms::PitchEntry;
using lmms::PitchTrack;
using lmms::pitchBendCurves;
using lmms::sample_t;
using lmms::SampleFrame;

constexpr int rate44100 = 44100;

// WP-1039's geometry: a 512-frame hop, the entry time the centre of the
// 2048-frame frame that starts there.
constexpr double hopFrames = 512.0;
constexpr double frameFrames = 2048.0;

// The cents and key relations of rule 5.
constexpr double centsPerOctave = 1200.0;
constexpr double keysPerOctave = 12.0;
constexpr double a4Key = 69.0;
constexpr double a4Hz = 440.0;

constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

// A hand-built track is exact to the last bit; the numbers the task file
// measured off the real estimator carry the digits it stated them with.
constexpr double exactSeconds = 1e-12;
constexpr double exactCents = 1e-12;
constexpr double measuredCents = 1e-4;
constexpr double measuredSeconds = 1e-9;

// The frequency of `key`, rule 5's reference.
auto keyHz(const int key) -> double
{
	return a4Hz * std::pow(2.0, (static_cast<double>(key) - a4Key) / keysPerOctave);
}

// Rule 5's offset of `hz` from `key` in cents, before rule 6 clamps it.
auto rawCents(const double hz, const int key) -> double
{
	return centsPerOctave * std::log2(hz / keyHz(key));
}

// Rules 5 and 6 as the task file states them: that offset, clamped into
// [-1200, 1200].
auto referenceCents(const double hz, const int key) -> double
{
	const double raw = rawCents(hz, key);
	if (raw > centsPerOctave)
	{
		return centsPerOctave;
	}
	return raw < -centsPerOctave ? -centsPerOctave : raw;
}

// The hertz `cents` cents above `referenceHz`.
auto hzAtCents(const double referenceHz, const double cents) -> double
{
	return referenceHz * std::pow(2.0, cents / centsPerOctave);
}

// The time of entry m of a track at `sampleRate`.
auto centreTime(const int m, const int sampleRate) -> double
{
	return (static_cast<double>(m) * hopFrames + 1024.0)
		/ static_cast<double>(sampleRate);
}

// The entry count WP-1039 answers for `frames` frames - pure geometry.
auto entriesFor(const f_cnt_t frames) -> f_cnt_t
{
	return (frames - static_cast<f_cnt_t>(frameFrames))
		/ static_cast<f_cnt_t>(hopFrames) + 1;
}

/**
	\brief Builds a pitch track entry by entry, in WP-1039's geometry.

	`run()` is a voiced run, `rest()` unvoiced entries and `entry()`/`entryAt()`
	one entry with a stated - possibly unusable - hertz and time. Entry m sits at
	centreTime(m, sampleRate) unless `entryAt` says otherwise.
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

	auto entry(const std::optional<double> hz, const double confidence = 1.0)
		-> TrackBuilder&
	{
		return entryAt(centreTime(m_next, m_sampleRate), hz, confidence);
	}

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

auto describeCurve(const std::vector<PitchBendPoint>& curve) -> QString
{
	auto out = QString();
	for (const auto& point : curve)
	{
		out += QString(" (t %1 c %2)").arg(QString::number(point.time, 'g', 17))
			.arg(QString::number(point.cents, 'g', 17));
	}
	return out.isEmpty() ? QStringLiteral(" (empty)") : out;
}

auto describeCurves(const std::vector<std::vector<PitchBendPoint>>& curves)
	-> QString
{
	auto out = QString();
	for (std::size_t i = 0; i < curves.size(); ++i)
	{
		out += QString(" curve %1:%2").arg(i).arg(describeCurve(curves[i]));
	}
	return out;
}

// A curve out of range reads as an empty one, so a wrong count fails its content
// checks too instead of crashing the test binary.
auto curveAt(const std::vector<std::vector<PitchBendPoint>>& curves,
	const std::size_t i) -> std::vector<PitchBendPoint>
{
	if (i >= curves.size())
	{
		return std::vector<PitchBendPoint>{};
	}
	return curves[i];
}

auto pointAt(const std::vector<PitchBendPoint>& curve, const std::size_t i)
	-> PitchBendPoint
{
	if (i >= curve.size())
	{
		return PitchBendPoint{notANumber, notANumber};
	}
	return curve[i];
}

auto nearMessage(const QString& what, const double got, const double expected)
	-> QByteArray
{
	return (what + ": got " + QString::number(got, 'g', 17) + ", expected "
		+ QString::number(expected, 'g', 17)).toUtf8();
}

void checkNear(const QString& what, const double got, const double expected,
	const double tolerance)
{
	QVERIFY2(std::fabs(got - expected) <= tolerance,
		nearMessage(what, got, expected).constData());
}

void checkExact(const QString& what, const double got, const double expected)
{
	QVERIFY2(std::memcmp(&got, &expected, sizeof(double)) == 0,
		nearMessage(what, got, expected).constData());
}

// The exact number of curves, or all of them in the failure message.
void checkCurveCount(const QString& what,
	const std::vector<std::vector<PitchBendPoint>>& curves, const std::size_t expected)
{
	QVERIFY2(curves.size() == expected,
		(what + ": got " + QString::number(curves.size()) + " curves"
			+ describeCurves(curves) + ", expected " + QString::number(expected))
		.toUtf8().constData());
}

// The exact number of points of one curve, that curve in the failure message.
void checkPointCount(const QString& what,
	const std::vector<PitchBendPoint>& curve, const std::size_t expected)
{
	QVERIFY2(curve.size() == expected,
		(what + ": got " + QString::number(curve.size()) + " points"
			+ describeCurve(curve) + ", expected " + QString::number(expected))
		.toUtf8().constData());
}

// One point's time and cents.
void checkPoint(const QString& what, const std::vector<PitchBendPoint>& curve,
	const std::size_t i, const double time, const double cents,
	const double tolerance)
{
	checkNear(what + " point " + QString::number(i) + " time",
		pointAt(curve, i).time, time, tolerance);
	checkNear(what + " point " + QString::number(i) + " cents",
		pointAt(curve, i).cents, cents, tolerance);
}

void checkTrue(const QString& what, const bool condition)
{
	QVERIFY2(condition, what.toUtf8().constData());
}

// Rule 4 and rule 6 over a whole curve: every time inside [0, note.length) and
// every cents inside [-1200, 1200].
void checkInsideTheNoteAndTheRange(const QString& what,
	const std::vector<PitchBendPoint>& curve, const MidiFileNote& note)
{
	auto failures = QString();
	for (std::size_t i = 0; i < curve.size(); ++i)
	{
		const auto& point = curve[i];
		if (!std::isfinite(point.time) || point.time < 0.0
			|| point.time >= note.length)
		{
			failures += QString(" point %1 time %2 is outside [0, %3);")
				.arg(i).arg(point.time).arg(note.length);
		}
		if (!std::isfinite(point.cents) || point.cents < -centsPerOctave
			|| point.cents > centsPerOctave)
		{
			failures += QString(" point %1 cents %2 is outside [-1200, 1200];")
				.arg(i).arg(point.cents);
		}
	}
	QVERIFY2(failures.isEmpty(), (what + failures).toUtf8().constData());
}

// Rule 2: does this entry count for this note? Confidence is never asked.
auto qualifies(const PitchEntry& entry, const MidiFileNote& note) -> bool
{
	return entry.frequency.has_value() && std::isfinite(entry.frequency.value())
		&& entry.frequency.value() > 0.0 && std::isfinite(entry.time)
		&& std::isfinite(note.start) && std::isfinite(note.length)
		&& entry.time >= note.start && entry.time < note.start + note.length;
}

// How many entries count for `note`, which is the point count of its curve at
// `minStepCents` = 0.0.
auto qualifyingEntries(const PitchTrack& track, const MidiFileNote& note) -> int
{
	auto count = 0;
	for (const auto& entry : track.pitch)
	{
		if (qualifies(entry, note))
		{
			++count;
		}
	}
	return count;
}

// The entries that count for `note`, in the order `pitch` holds them: rule 7 a's
// first and rule 7 c's last.
auto firstQualifying(const PitchTrack& track, const MidiFileNote& note)
	-> std::optional<PitchEntry>
{
	for (const auto& entry : track.pitch)
	{
		if (qualifies(entry, note))
		{
			return entry;
		}
	}
	return std::nullopt;
}

auto lastQualifying(const PitchTrack& track, const MidiFileNote& note)
	-> std::optional<PitchEntry>
{
	auto last = std::optional<PitchEntry>{};
	for (const auto& entry : track.pitch)
	{
		if (qualifies(entry, note))
		{
			last = entry;
		}
	}
	return last;
}

// Rule 8: what a `minStepCents` of that shape is worth.
auto usableStep(const double minStepCents) -> double
{
	return std::isfinite(minStepCents) && minStepCents >= 0.0 ? minStepCents : 0.0;
}

/**
	rief Rule 7 over one curve, whatever its threshold is.

	The curve ends on the note's last qualifying entry (c) at every threshold. With
	two points or more, rule 7 a's point is still at the front and each point but the
	last one stands a threshold away from the point kept before it (b). A single point
	is rule 7 c's replacement instead, possible only because no qualifying entry moved
	a threshold away from rule 7 a's point.
*/
void checkSimplification(const QString& what, const PitchTrack& track,
	const MidiFileNote& note, const std::vector<PitchBendPoint>& curve,
	const double minStepCents)
{
	const auto step = usableStep(minStepCents);
	const auto first = firstQualifying(track, note);
	const auto last = lastQualifying(track, note);
	if (!first.has_value() || !last.has_value())
	{
		checkPointCount(what + " has no qualifying entry and no point", curve, 0);
		return;
	}
	checkTrue(what + " has a point for its qualifying entries", !curve.empty());
	if (curve.empty())
	{
		return;
	}

	// Rule 7 c: the last point is the note's last qualifying entry, its time and its
	// offset, even where that entry did not become a point under a or b.
	const auto back = curve.size() - 1;
	checkNear(what + " ends on its last qualifying entry",
		pointAt(curve, back).time, last->time - note.start, exactSeconds);
	checkNear(what + " ends at its last qualifying entry's offset",
		pointAt(curve, back).cents, referenceCents(last->frequency.value(), note.key),
		exactCents);

	if (curve.size() >= 2)
	{
		// Rule 7 a, untouched: with more than one point only the last one can have
		// been replaced.
		checkNear(what + " starts on its first qualifying entry",
			pointAt(curve, 0).time, first->time - note.start, exactSeconds);
		checkNear(what + " starts at its first qualifying entry's offset",
			pointAt(curve, 0).cents,
			referenceCents(first->frequency.value(), note.key), exactCents);

		// Every pair but the last one is rule 7 b's own work: a point kept during
		// the walk is a threshold's worth away from the point kept before it.
		for (std::size_t i = 1; i + 1 < curve.size(); ++i)
		{
			checkTrue(what + " point " + QString::number(i) + " is a threshold away "
				"from the point kept before it (" + QString::number(std::fabs(
					curve[i].cents - curve[i - 1].cents), 'f', 6) + " < "
				+ QString::number(step, 'f', 6) + ")",
				std::fabs(curve[i].cents - curve[i - 1].cents) >= step);
		}
	}
	else if (step > 0.0)
	{
		// One point left: rule 7 a's point was replaced, which only happens when no
		// entry moved the threshold away from it.
		const auto kept = referenceCents(first->frequency.value(), note.key);
		auto movedTooFar = QString();
		for (const auto& entry : track.pitch)
		{
			if (!qualifies(entry, note))
			{
				continue;
			}
			const auto cents = referenceCents(entry.frequency.value(), note.key);
			if (std::fabs(cents - kept) >= step)
			{
				movedTooFar += QString(" entry at %1 is %2 cents off;")
					.arg(entry.time).arg(cents);
			}
		}
		checkTrue(what + " is a single point although " + movedTooFar,
			movedTooFar.isEmpty());
	}
}

// Two numbers compared to themselves, NaN counting as equal to NaN.
auto sameNumber(const double one, const double other) -> bool
{
	if (std::isnan(one) && std::isnan(other))
	{
		return true;
	}
	return one == other;
}

// Two points bit for bit, which is what "bit-identically" means here.
auto samePointBits(const PitchBendPoint& one, const PitchBendPoint& other) -> bool
{
	return std::memcmp(&one.time, &other.time, sizeof(double)) == 0
		&& std::memcmp(&one.cents, &other.cents, sizeof(double)) == 0;
}

auto sameCurveBits(const std::vector<PitchBendPoint>& one,
	const std::vector<PitchBendPoint>& other) -> bool
{
	if (one.size() != other.size())
	{
		return false;
	}
	for (std::size_t i = 0; i < one.size(); ++i)
	{
		if (!samePointBits(one[i], other[i]))
		{
			return false;
		}
	}
	return true;
}

auto sameCurvesBits(const std::vector<std::vector<PitchBendPoint>>& one,
	const std::vector<std::vector<PitchBendPoint>>& other) -> bool
{
	if (one.size() != other.size())
	{
		return false;
	}
	for (std::size_t i = 0; i < one.size(); ++i)
	{
		if (!sameCurveBits(one[i], other[i]))
		{
			return false;
		}
	}
	return true;
}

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

auto sameNote(const MidiFileNote& one, const MidiFileNote& other) -> bool
{
	return sameNumber(one.start, other.start) && sameNumber(one.length, other.length)
		&& one.key == other.key && sameNumber(one.velocity, other.velocity)
		&& one.channel == other.channel;
}

auto sameNotes(const std::vector<MidiFileNote>& one,
	const std::vector<MidiFileNote>& other) -> bool
{
	if (one.size() != other.size())
	{
		return false;
	}
	for (std::size_t i = 0; i < one.size(); ++i)
	{
		if (!sameNote(one[i], other[i]))
		{
			return false;
		}
	}
	return true;
}

// The task file's three generated tones, all at 44100 Hz, amplitude 0.5 in both
// channels, built the way WP-1039's own fixtures are built.
auto sineTone(const f_cnt_t frames, const int sampleRate, const double hz,
	const f_cnt_t startFrame = 0) -> std::vector<SampleFrame>
{
	auto buffer = std::vector<SampleFrame>(frames);
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		if (n < startFrame)
		{
			continue;
		}
		const auto t = static_cast<double>(n) / static_cast<double>(sampleRate);
		const auto value = static_cast<sample_t>(0.5
			* std::sin(2.0 * std::numbers::pi * hz * t));
		buffer[n] = SampleFrame(value, value);
	}
	return buffer;
}

/**
	\brief A note at `centreHz` swung by exactly +- `swingCents` at `rateHz`.

	The swing is in cents, so the frequency at t is `centreHz` times
	2^(swingCents * sin(2 * pi * rateHz * t) / 1200) - a `swingCents` swing reads as
	`swingCents` in the pitch track, up and down alike. The phase is integrated
	sample by sample from that frequency, so the sample-to-sample rate really is it.
*/
auto vibratoTone(const f_cnt_t frames, const int sampleRate, const double centreHz,
	const double swingCents, const double rateHz) -> std::vector<SampleFrame>
{
	auto buffer = std::vector<SampleFrame>(frames);
	auto phase = 0.0;
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		const auto value = static_cast<sample_t>(0.5 * std::sin(phase));
		buffer[n] = SampleFrame(value, value);
		const auto t = static_cast<double>(n) / static_cast<double>(sampleRate);
		const auto hz = centreHz * std::pow(2.0, swingCents
			* std::sin(2.0 * std::numbers::pi * rateHz * t) / centsPerOctave);
		phase += 2.0 * std::numbers::pi * hz / static_cast<double>(sampleRate);
	}
	return buffer;
}

/**
	\brief A note rising exponentially from `firstHz` to `secondHz` over
	`durationSeconds`.

	The frequency at t is `firstHz` times exp(k * t) with k = ln(secondHz / firstHz)
	/ `durationSeconds`, and the phase is integrated sample by sample from that
	frequency, so the sample-to-sample rate really is it.
*/
auto glideTone(const f_cnt_t frames, const int sampleRate, const double firstHz,
	const double secondHz, const double durationSeconds) -> std::vector<SampleFrame>
{
	const auto k = std::log(secondHz / firstHz) / durationSeconds;
	auto buffer = std::vector<SampleFrame>(frames);
	auto phase = 0.0;
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		const auto value = static_cast<sample_t>(0.5 * std::sin(phase));
		buffer[n] = SampleFrame(value, value);
		const auto t = static_cast<double>(n) / static_cast<double>(sampleRate);
		phase += 2.0 * std::numbers::pi * firstHz * std::exp(k * t)
			/ static_cast<double>(sampleRate);
	}
	return buffer;
}

// A note wide enough to cover a whole hand-built track, keyed on `key`.
auto coveringNote(const int key) -> MidiFileNote
{
	return MidiFileNote{0.0, 10.0, key, 1.0, 0};
}

auto analyse(const std::vector<SampleFrame>& buffer, const int sampleRate)
	-> PitchTrack
{
	// estimatePitchTrack() refuses a buffer it cannot analyse; a refused track comes
	// back with a sample rate of 0, which every slot that uses it checks.
	const auto track = estimatePitchTrack(buffer.data(),
		static_cast<f_cnt_t>(buffer.size()), sampleRate);
	if (track == std::nullopt)
	{
		return PitchTrack{};
	}
	return *track;
}

} // namespace


class PitchBendCurvesTest : public QObject
{
	Q_OBJECT

private slots:

	// Rule 1: exactly one curve per note, in the notes' own order - notes never
	// sorted, merged, deduplicated or dropped, duplicates kept twice - and an
	// empty note list answering nothing.
	void one_curve_per_note_in_note_order()
	{
		const auto track = TrackBuilder(rate44100).run(8, 220.0).track();

		// Deliberately out of order, overlapping and duplicated.
		const auto notes = std::vector<MidiFileNote>{
			MidiFileNote{centreTime(4, rate44100), 0.1, 69, 1.0, 0},
			MidiFileNote{0.0, 1.0, 57, 1.0, 0},
			MidiFileNote{centreTime(1, rate44100), 0.2, 57, 0.5, 3},
			MidiFileNote{0.0, 1.0, 57, 1.0, 0},
			MidiFileNote{centreTime(6, rate44100), 0.05, 48, 1.0, 15},
		};
		const auto curves = pitchBendCurves(track, notes, 0.0);
		checkCurveCount("five notes, five curves", curves, notes.size());

		// Curve i belongs to notes[i]: it holds exactly the entries rule 2 says
		// count for that note, and every point lies inside that note.
		for (std::size_t i = 0; i < notes.size(); ++i)
		{
			const auto what = QString("curve %1 of note start %2 length %3 key %4")
				.arg(i).arg(notes[i].start).arg(notes[i].length).arg(notes[i].key);
			checkInsideTheNoteAndTheRange(what, curveAt(curves, i), notes[i]);
			const auto inside = qualifyingEntries(track, notes[i]);
			checkTrue(what + " has entries to hold", inside > 0);
			checkPointCount(what, curveAt(curves, i),
				static_cast<std::size_t>(inside));
		}

		// The notes kept their order, and each curve is read against its own
		// note's key: note 0 is keyed 69 and note 4 is keyed 48.
		checkPointCount("the wide note at index 1", curveAt(curves, 1), 8);
		checkPoint("note 1 read against key 57", curveAt(curves, 1), 0,
			centreTime(0, rate44100), 0.0, exactCents);
		checkPoint("note 0 read against key 69", curveAt(curves, 0), 0,
			0.0, -1200.0, exactCents);
		checkPoint("note 4 read against key 48", curveAt(curves, 4), 0,
			0.0, referenceCents(220.0, 48), exactCents);
		checkNear("key 48 is nine semitones under 220 Hz",
			pointAt(curveAt(curves, 4), 0).cents, 900.0, 1e-9);

		// Two identical notes get two identical curves.
		QVERIFY2(sameCurveBits(curveAt(curves, 1), curveAt(curves, 3)),
			("identical notes gave different curves:" + describeCurve(curves[1])
				+ " and" + describeCurve(curves[3])).toUtf8().constData());

		// Overlapping notes share an entry: entry 5 lies inside both note 1 and
		// note 2 and counts for both.
		checkPointCount("the shorter overlapping note holds entries 1 to 7",
			curveAt(curves, 2), 7);

		// An empty note list gives an empty answer; notes nothing can reach still
		// get their slot, empty.
		checkCurveCount("no notes",
			pitchBendCurves(track, std::vector<MidiFileNote>{}, 0.0), 0);
		checkCurveCount("no notes on an empty track",
			pitchBendCurves(PitchTrack{}, std::vector<MidiFileNote>{}, 0.0), 0);
		const auto farAway = std::vector<MidiFileNote>{
			MidiFileNote{500.0, 1.0, 60, 1.0, 0},
			MidiFileNote{-500.0, 1.0, 60, 1.0, 0},
		};
		const auto emptyOnes = pitchBendCurves(track, farAway, 0.0);
		checkCurveCount("two notes nothing can reach", emptyOnes, 2);
		checkPointCount("the first is empty", curveAt(emptyOnes, 0), 0);
		checkPointCount("the second is empty", curveAt(emptyOnes, 1), 0);
	}

	// Rule 2: an entry counts when note.start <= time < note.start + note.length
	// - start inclusive, end exclusive, at both ends and down to the ulp - and
	// confidence is never read.
	void start_inclusive_end_exclusive()
	{
		// Ten entries at 220 Hz, every confidence 0.0: rule 2 never asks for it,
		// so all ten count.
		auto build = TrackBuilder(rate44100);
		for (int i = 0; i < 10; ++i)
		{
			build.entry(220.0, 0.0);
		}
		const auto track = build.track();
		const auto first = centreTime(3, rate44100);

		// The entry exactly at note.start is in, the entry exactly at
		// note.start + note.length is out.
		const auto note = MidiFileNote{first,
			centreTime(7, rate44100) - first, 57, 1.0, 0};
		const auto inside = pitchBendCurves(track, {note}, 0.0);
		checkCurveCount("one note", inside, 1);
		checkPointCount("entries 3, 4, 5 and 6 are inside", curveAt(inside, 0), 4);
		checkPoint("the entry exactly at the start is the first point, at 0.0 s",
			curveAt(inside, 0), 0, 0.0, 0.0, exactCents);
		checkPoint("the entry exactly at the end is not a point",
			curveAt(inside, 0), 3, centreTime(6, rate44100) - first, 0.0,
			exactSeconds);
		checkInsideTheNoteAndTheRange("the half-open note", curveAt(inside, 0), note);

		// A hair more length - 1e-12 of it, which is thousands of ulps at this
		// size - takes entry 7 in, and one ulp less still keeps it out: the end is
		// exactly note.start + note.length, not a rounding's worth more.
		const auto oneMore = MidiFileNote{first,
			note.length * (1.0 + 1e-12), 57, 1.0, 0};
		checkPointCount("a hair more length takes in entry 7",
			curveAt(pitchBendCurves(track, {oneMore}, 0.0), 0), 5);
		const auto oneLess = MidiFileNote{first,
			std::nextafter(centreTime(7, rate44100) - first, 0.0), 57, 1.0, 0};
		checkPointCount("one ulp less length still leaves entry 7 out",
			curveAt(pitchBendCurves(track, {oneLess}, 0.0), 0), 4);

		// The same at the start: a note starting one ulp past an entry leaves that
		// entry out, one ulp earlier takes it in.
		// Both of these hold every entry from entry 4 to entry 9 - 1.0 s is far
		// longer than the track - so the only difference between them is entry 3.
		const auto lateStart = MidiFileNote{std::nextafter(first, infinity), 1.0, 57,
			1.0, 0};
		checkPointCount("a start one ulp past entry 3 drops it",
			curveAt(pitchBendCurves(track, {lateStart}, 0.0), 0), 6);
		const auto earlyStart = MidiFileNote{std::nextafter(first, 0.0), 1.0, 57,
			1.0, 0};
		checkPointCount("a start one ulp before entry 3 keeps it",
			curveAt(pitchBendCurves(track, {earlyStart}, 0.0), 0), 7);
		checkNear("and its first point is entry 3 a ulp before the note starts",
			pointAt(curveAt(pitchBendCurves(track, {earlyStart}, 0.0), 0), 0).time,
			first - earlyStart.start, exactSeconds);

		// A length of exactly 0 has an empty inside, and so does a negative one.
		checkPointCount("a note of length 0",
			curveAt(pitchBendCurves(track, {MidiFileNote{first, 0.0, 57, 1.0, 0}},
				0.0), 0), 0);
		checkPointCount("a note of negative length",
			curveAt(pitchBendCurves(track, {MidiFileNote{first, -1.0, 57, 1.0, 0}},
				0.0), 0), 0);
	}

	// Rule 5: the cents come from the note's own key, 440 * 2^((key - 69) / 12),
	// so that key sits at 0.0 cents, and a key outside 0..127 is used as given and
	// never used as an index.
	void cents_come_from_the_note_key()
	{
		const auto track = TrackBuilder(rate44100).run(5, 220.0).track();

		// Key 57 is exactly 220 Hz, so every point is exactly 0.0 cents.
		const auto ownKey = curveAt(pitchBendCurves(track, {coveringNote(57)}, 0.0), 0);
		checkPointCount("key 57 against 220 Hz", ownKey, 5);
		for (std::size_t i = 0; i < ownKey.size(); ++i)
		{
			checkExact("key 57 sits at 0.0 cents", pointAt(ownKey, i).cents, 0.0);
		}

		// The neighbouring keys sit a semitone apart, and the same entries read
		// against a different key give different cents.
		const auto upOne = curveAt(pitchBendCurves(track, {coveringNote(58)}, 0.0), 0);
		const auto downOne = curveAt(pitchBendCurves(track, {coveringNote(56)}, 0.0), 0);
		checkPoint("key 58 is a semitone above 220 Hz", upOne, 0,
			centreTime(0, rate44100), -100.0, 1e-9);
		checkPoint("key 56 is a semitone below 220 Hz", downOne, 0,
			centreTime(0, rate44100), 100.0, 1e-9);
		checkNear("the two are 200 cents apart",
			pointAt(downOne, 0).cents - pointAt(upOne, 0).cents, 200.0, 1e-9);

		// Every key against its own reference, the task file's formula recomputed
		// here - keys outside 0..127 included, used as numbers and not refused.
		for (const int key : {0, 9, 45, 57, 58, 60, 69, 72, 100, 127, 128, 200, -5,
				-127})
		{
			const auto curve = curveAt(pitchBendCurves(track, {coveringNote(key)}, 0.0),
				0);
			checkPointCount("all five entries count for every key", curve, 5);
			const auto expected = referenceCents(220.0, key);
			for (std::size_t i = 0; i < curve.size(); ++i)
			{
				checkNear(QString("key %1 point %2 cents").arg(key).arg(i),
					pointAt(curve, i).cents, expected, exactCents);
			}
			checkInsideTheNoteAndTheRange(QString("key %1").arg(key), curve,
				coveringNote(key));
		}

		// A key far outside the MIDI range is arithmetic, never a lookup: a key of
		// a million has a frequency of infinity, so the offset overflows to
		// negative infinity and lands on exactly -1200.
		const auto huge = curveAt(pitchBendCurves(track, {coveringNote(1000000)}, 0.0), 0);
		checkPointCount("a key of a million still answers", huge, 5);
		checkExact("and lands on the clamp", pointAt(huge, 0).cents, -1200.0);
	}

	// Rule 6: the offset is clamped into [-1200, 1200] - exactly +-1200 untouched,
	// anything past it, an overflow included, on exactly the bound.
	void offsets_are_clamped_to_1200_cents()
	{
		const int key = 60;
		const auto reference = keyHz(key);
		const auto justPast = 1.0 + 1e-6;

		auto build = TrackBuilder(rate44100);
		// Exactly an octave up and down, just past both, far past both, and two
		// extreme but finite ratios.
		build.entry(reference * 2.0).entry(reference * 2.0 * justPast)
			.entry(reference * 2.0 * 1e6).entry(reference * 2.0 * 1e300)
			.entry(reference / 2.0).entry(reference / 2.0 / justPast)
			.entry(reference / 2.0 / 1e6).entry(1e-300).entry(1e308);
		const auto track = build.track();
		const auto note = MidiFileNote{0.0, 10.0, key, 1.0, 0};
		const auto curve = curveAt(pitchBendCurves(track, {note}, 0.0), 0);
		checkPointCount("every entry of the octave track", curve, 9);

		// Exactly twice the key's frequency is exactly 1200.0 and is not touched.
		checkExact("exactly +1200", pointAt(curve, 0).cents, 1200.0);
		// Just past it becomes exactly 1200.0 too, and so does far past it.
		checkExact("just past +1200 clamps to exactly 1200", pointAt(curve, 1).cents,
			1200.0);
		checkExact("far past +1200", pointAt(curve, 2).cents, 1200.0);
		checkExact("a ratio of 1e300", pointAt(curve, 3).cents, 1200.0);
		checkExact("1e308 Hz", pointAt(curve, 8).cents, 1200.0);
		// The same at the bottom.
		checkExact("exactly -1200", pointAt(curve, 4).cents, -1200.0);
		checkExact("just past -1200 clamps to exactly -1200", pointAt(curve, 5).cents,
			-1200.0);
		checkExact("far past -1200", pointAt(curve, 6).cents, -1200.0);
		checkExact("1e-300 Hz", pointAt(curve, 7).cents, -1200.0);
		checkInsideTheNoteAndTheRange("the octave track", curve, note);

		// Just inside the bound is not clamped: the value keeps its own amount.
		const auto hair = referenceCents(reference * 2.0 / justPast, key);
		checkTrue("a hair inside +1200 really is inside",
			hair < 1200.0 && hair > 1199.0);
		const auto kept = curveAt(pitchBendCurves(
			TrackBuilder(rate44100).run(1, reference * 2.0 / justPast).track(),
			{note}, 0.0), 0);
		checkPoint("a hair inside +1200 keeps its own amount", kept, 0,
			centreTime(0, rate44100), hair, exactCents);
		const auto hairDown = referenceCents(reference / 2.0 * justPast, key);
		const auto keptDown = curveAt(pitchBendCurves(
			TrackBuilder(rate44100).run(1, reference / 2.0 * justPast).track(),
			{note}, 0.0), 0);
		checkPoint("a hair inside -1200 keeps its own amount", keptDown, 0,
			centreTime(0, rate44100), hairDown, exactCents);

		// An offset that overflowed to infinity: the note's own key is so high
		// that its frequency is infinity, so the ratio is 0 and the offset is
		// -infinity - exactly -1200, and no NaN anywhere.
		const auto overflowUp = curveAt(pitchBendCurves(track,
			{MidiFileNote{0.0, 10.0, -1000000, 1.0, 0}}, 0.0), 0);
		checkPointCount("a key whose frequency is 0 still answers", overflowUp, 9);
		for (std::size_t i = 0; i < overflowUp.size(); ++i)
		{
			checkExact("an overflowing offset becomes exactly +1200",
				pointAt(overflowUp, i).cents, 1200.0);
		}
		for (std::size_t i = 0; i < curve.size(); ++i)
		{
			checkTrue("point " + QString::number(i) + " is a finite number",
				std::isfinite(pointAt(curve, i).cents));
			checkTrue("point " + QString::number(i) + " is inside [-1200, 1200]",
				pointAt(curve, i).cents >= -1200.0
					&& pointAt(curve, i).cents <= 1200.0);
		}
	}

	// Rule 7 a and b: the first qualifying entry is always a point, and a later
	// entry is one only when it moved by minStepCents against the last point kept
	// - not against the entry before - with a difference of exactly minStepCents
	// kept.
	void the_threshold_keeps_only_moves_of_at_least_10_cents()
	{
		// A rise of 0, 4, 9.5, 14 and 25 cents against key 57, which is 220 Hz.
		auto build = TrackBuilder(rate44100);
		for (const double cents : {0.0, 4.0, 9.5, 14.0, 25.0})
		{
			build.entry(hzAtCents(220.0, cents));
		}
		const auto track = build.track();
		const auto note = MidiFileNote{0.0, 10.0, 57, 1.0, 0};

		// Rule 7 a: the first entry is always a point. Rule 7 b: entries 1 and 2
		// moved less than 10 against that point, entry 3 moved 14 against it - not
		// the 4.5 against entry 2 - and entry 4 moved 11 against entry 3.
		const auto curve = curveAt(pitchBendCurves(track, {note}), 0);
		checkPointCount("the default threshold keeps 3 of 5", curve, 3);
		checkPoint("the first qualifying entry is a point", curve, 0,
			centreTime(0, rate44100), 0.0, 1e-9);
		checkPoint("the entry 14 cents past the last point is a point", curve, 1,
			centreTime(3, rate44100), 14.0, 1e-9);
		checkPoint("the entry 11 cents past that one is a point", curve, 2,
			centreTime(4, rate44100), 25.0, 1e-9);
		checkTrue("the 9.5-cent entry earned nothing of its own", curve.size() == 3);

		// Calling without the parameter is exactly passing 10.0.
		const auto written = curveAt(pitchBendCurves(track, {note}, 10.0), 0);
		QVERIFY2(sameCurveBits(curve, written),
			("the default threshold gave" + describeCurve(curve) + ", 10.0 gave"
				+ describeCurve(written)).toUtf8().constData());

		// A threshold below every move keeps everything, one above every move
		// leaves a single point.
		checkPointCount("a threshold of 0 keeps all five",
			curveAt(pitchBendCurves(track, {note}, 0.0), 0), 5);
		checkPointCount("a threshold of 26 keeps one",
			curveAt(pitchBendCurves(track, {note}, 26.0), 0), 1);

		// The exact boundary, taken from the entries themselves: a move of exactly
		// minStepCents is kept, one ulp past it is not.
		const auto two = TrackBuilder(rate44100).entry(220.0).entry(250.0).track();
		const auto move = std::fabs(referenceCents(250.0, 57)
			- referenceCents(220.0, 57));
		const auto kept = curveAt(pitchBendCurves(two, {note}, move), 0);
		checkPointCount("exactly minStepCents is kept", kept, 2);
		checkPoint("and is a point of its own", kept, 1, centreTime(1, rate44100),
			referenceCents(250.0, 57), exactCents);
		const auto dropped = curveAt(pitchBendCurves(two, {note},
			std::nextafter(move, infinity)), 0);
		checkPointCount("one ulp past minStepCents is not", dropped, 1);
		checkPoint("so rule 7 c put the last entry in its place", dropped, 0,
			centreTime(1, rate44100), referenceCents(250.0, 57), exactCents);

		// The move is measured by size, so a fall counts exactly like a rise.
		const auto down = TrackBuilder(rate44100).entry(250.0).entry(220.0).track();
		const auto fell = curveAt(pitchBendCurves(down, {note}, move), 0);
		checkPointCount("a fall of exactly minStepCents is kept", fell, 2);
		checkPoint("at the second entry", fell, 1, centreTime(1, rate44100),
			referenceCents(220.0, 57), exactCents);
	}

	// Rule 7 c: the curve always ends on the note's last qualifying entry, which
	// replaces the last point when it did not earn one of its own; a note with one
	// qualifying entry has exactly that one point.
	void the_last_voiced_entry_always_ends_the_curve()
	{
		const auto note = MidiFileNote{0.0, 10.0, 57, 1.0, 0};

		// A pitch that never moves by the threshold: exactly one point, and it is
		// the last qualifying entry - not the first.
		auto steady = TrackBuilder(rate44100);
		for (const double cents : {0.0, 1.0, 2.0, 3.0})
		{
			steady.entry(hzAtCents(220.0, cents));
		}
		const auto one = curveAt(pitchBendCurves(steady.track(), {note}), 0);
		checkPointCount("a note that never moves by 10 cents has one point", one, 1);
		checkPoint("that point is the last entry, its time and its cents", one, 0,
			centreTime(3, rate44100), 3.0, 1e-9);

		// A note of a single qualifying entry: one point at that entry.
		const auto single = curveAt(pitchBendCurves(
			TrackBuilder(rate44100).run(1, 220.0).track(), {note}), 0);
		checkPointCount("one qualifying entry", single, 1);
		checkPoint("at that entry", single, 0, centreTime(0, rate44100), 0.0,
			exactCents);

		// When the last entry already earned a point, rule 7 c adds nothing.
		const auto rising = curveAt(pitchBendCurves(TrackBuilder(rate44100)
			.entry(hzAtCents(220.0, 0.0)).entry(hzAtCents(220.0, 50.0))
			.entry(hzAtCents(220.0, 100.0)).track(), {note}), 0);
		checkPointCount("three points of a rising line", rising, 3);
		checkPoint("the last of them is the last entry", rising, 2,
			centreTime(2, rate44100), 100.0, 1e-9);

		// The last qualifying entry, not the last entry inside the note: unvoiced
		// and junk entries at the end move nothing.
		auto trailing = TrackBuilder(rate44100);
		trailing.run(3, hzAtCents(220.0, 40.0)).entry(std::nullopt).entry(0.0)
			.entryAt(centreTime(5, rate44100), -440.0);
		const auto ended = curveAt(pitchBendCurves(trailing.track(), {note}), 0);
		checkPointCount("the pitchless tail is not a point", ended, 1);
		checkPoint("the curve ends on entry 2", ended, 0, centreTime(2, rate44100),
			40.0, 1e-9);

		// And it holds of every non-empty curve, at every threshold: the last point
		// is that note's last qualifying entry.
		auto mixed = TrackBuilder(rate44100);
		mixed.run(2, 220.0).entry(hzAtCents(220.0, 60.0)).rest(1)
			.entry(hzAtCents(220.0, 61.0)).entry(notANumber)
			.entry(hzAtCents(220.0, 200.0)).rest(2);
		const auto mixedTrack = mixed.track();
		for (const double step : {0.0, 10.0, 30.0, 1e300})
		{
			const auto curve = curveAt(pitchBendCurves(mixedTrack, {note}, step), 0);
			checkTrue("a curve exists at threshold " + QString::number(step),
				!curve.empty());
			if (curve.empty())
			{
				continue;
			}
			auto last = PitchBendPoint{notANumber, notANumber};
			for (const auto& entry : mixedTrack.pitch)
			{
				if (entry.frequency.has_value()
					&& std::isfinite(entry.frequency.value())
					&& entry.frequency.value() > 0.0 && std::isfinite(entry.time)
					&& entry.time >= note.start
					&& entry.time < note.start + note.length)
				{
					last = PitchBendPoint{entry.time - note.start,
						referenceCents(entry.frequency.value(), note.key)};
				}
			}
			checkNear("the last point at threshold " + QString::number(step)
				+ " is the last qualifying entry's time",
				pointAt(curve, curve.size() - 1).time, last.time, exactSeconds);
			checkNear("with its cents", pointAt(curve, curve.size() - 1).cents,
				last.cents, exactCents);
		}
	}

	// Rule 9: nothing is refused. An unusable track, junk entries and notes with
	// nothing usable inside them answer empty curves - still one slot per note.
	void notes_without_voiced_entries_give_empty_curves()
	{
		const auto covering = std::vector<MidiFileNote>{
			MidiFileNote{0.0, 10.0, 57, 1.0, 0},
			MidiFileNote{0.0, 1e9, 57, 1.0, 0},
		};

		// A track with no entries at all.
		const auto emptyCurves = pitchBendCurves(PitchTrack{}, covering, 0.0);
		checkCurveCount("an empty track still answers one curve per note",
			emptyCurves, covering.size());
		checkPointCount("empty curve 0", curveAt(emptyCurves, 0), 0);
		checkPointCount("empty curve 1", curveAt(emptyCurves, 1), 0);

		// Entries that are unvoiced or carry a junk frequency or time: nothing
		// qualifies, so nothing is a point - and nothing is refused either.
		auto junky = TrackBuilder(rate44100);
		junky.entry(std::nullopt).entry(0.0).entry(-440.0).entry(notANumber)
			.entry(infinity).entry(-infinity).entryAt(notANumber, 220.0)
			.entryAt(infinity, 220.0).entryAt(-infinity, 220.0);
		const auto junkTrack = junky.track();
		const auto junkCurves = pitchBendCurves(junkTrack, covering, 0.0);
		checkPointCount("a track of nothing but unvoiced and junk entries",
			curveAt(junkCurves, 0), 0);
		checkPointCount("over both notes", curveAt(junkCurves, 1), 0);

		// A note whose start or length is not a finite number has no inside at all.
		const auto usable = TrackBuilder(rate44100).run(6, 220.0).track();
		const auto badNotes = std::vector<MidiFileNote>{
			MidiFileNote{notANumber, 1.0, 57, 1.0, 0},
			MidiFileNote{0.0, notANumber, 57, 1.0, 0},
			MidiFileNote{infinity, 1.0, 57, 1.0, 0},
			MidiFileNote{-infinity, 1.0, 57, 1.0, 0},
			MidiFileNote{0.0, infinity, 57, 1.0, 0},
			MidiFileNote{0.0, -infinity, 57, 1.0, 0},
		};
		for (const auto& badNote : badNotes)
		{
			const auto curves = pitchBendCurves(usable, {badNote}, 0.0);
			checkCurveCount("a note with a junk number still gets its slot",
				curves, 1);
			checkPointCount(QString("start %1 length %2 gives no inside at all")
				.arg(badNote.start).arg(badNote.length), curveAt(curves, 0), 0);
		}

		// A note over a run of rests, and a note that starts after the track ends.
		const auto overRests = TrackBuilder(rate44100).run(3, 220.0).rest(6)
			.run(3, 220.0).track();
		const auto inRest = MidiFileNote{centreTime(3, rate44100),
			centreTime(8, rate44100) - centreTime(3, rate44100), 57, 1.0, 0};
		checkPointCount("a note sitting in the rests",
			curveAt(pitchBendCurves(overRests, {inRest}, 0.0), 0), 0);
		const auto afterTheEnd = MidiFileNote{centreTime(12, rate44100), 5.0, 57,
			1.0, 0};
		checkPointCount("a note after the last entry",
			curveAt(pitchBendCurves(overRests, {afterTheEnd}, 0.0), 0), 0);

		// A partly usable note is only shorter, never empty: the rests in the
		// middle are stepped over and both voiced runs count.
		const auto straddling = MidiFileNote{0.0, centreTime(12, rate44100), 57,
			1.0, 0};
		checkPointCount("a note over both runs keeps all six points",
			curveAt(pitchBendCurves(overRests, {straddling}, 0.0), 0), 6);
	}

	// Rule 3 and acceptance criterion 5: `pitch` is walked in the order it holds
	// and a track whose entries, frames or sampleRate disagree with it answers the
	// same as one that agrees.
	void pitch_is_walked_in_the_order_it_holds()
	{
		const auto note = MidiFileNote{0.0, 10.0, 57, 1.0, 0};
		const auto base = TrackBuilder(rate44100).run(4, 220.0).track();
		const auto expected = pitchBendCurves(base, {note}, 0.0);
		checkPointCount("four entries at threshold 0", curveAt(expected, 0), 4);

		for (const lmms::f_cnt_t claim : {lmms::f_cnt_t(0), lmms::f_cnt_t(40),
				lmms::f_cnt_t(-5), lmms::f_cnt_t(2)})
		{
			auto track = base;
			track.entries = claim;
			track.frames = -1;
			track.sampleRate = 0;
			const auto curves = pitchBendCurves(track, {note}, 0.0);
			checkCurveCount("the fields say otherwise", curves, 1);
			QVERIFY2(sameCurvesBits(expected, curves),
				("a track whose entries says " + QString::number(claim) + ", frames "
					+ QString::number(track.frames) + " and sampleRate 0 gave"
					+ describeCurves(curves) + ", the agreeing track gave"
					+ describeCurves(expected)).toUtf8().constData());

			track.sampleRate = -44100;
			QVERIFY2(sameCurvesBits(expected, pitchBendCurves(track, {note}, 0.0)),
				"a different sample rate changed the answer");
		}

		// Entry order, not time order: a pitch whose times wander backwards keeps
		// that order in the curve.
		auto backwards = TrackBuilder(rate44100);
		backwards.entryAt(centreTime(6, rate44100), 220.0)
			.entryAt(centreTime(2, rate44100), hzAtCents(220.0, 60.0))
			.entryAt(centreTime(5, rate44100), hzAtCents(220.0, 120.0))
			.entryAt(centreTime(0, rate44100), hzAtCents(220.0, 30.0));
		const auto ordered = curveAt(pitchBendCurves(backwards.track(), {note}, 0.0),
			0);
		checkPointCount("all four entries in the order pitch holds them", ordered, 4);
		checkPoint("first comes the entry at 6 hops", ordered, 0,
			centreTime(6, rate44100), 0.0, 1e-9);
		checkPoint("then the one at 2 hops", ordered, 1, centreTime(2, rate44100),
			60.0, 1e-9);
		checkPoint("then the one at 5 hops", ordered, 2, centreTime(5, rate44100),
			120.0, 1e-9);
		checkPoint("then the one at 0 hops", ordered, 3, centreTime(0, rate44100),
			30.0, 1e-9);
		checkInsideTheNoteAndTheRange("the backwards track", ordered, note);

		// The threshold is applied in that same order. Offsets 0, 4, 8 and 12 in
		// entry order, at time ranks 0, 2, 3 and 1: nothing is kept between the
		// first entry and the 12-cent one, which comes second by time - so an
		// implementation that sorted by time first would end its curve on the
		// 8-cent entry instead.
		auto unsorted = TrackBuilder(rate44100);
		unsorted.entryAt(centreTime(0, rate44100), hzAtCents(220.0, 0.0))
			.entryAt(centreTime(2, rate44100), hzAtCents(220.0, 4.0))
			.entryAt(centreTime(3, rate44100), hzAtCents(220.0, 8.0))
			.entryAt(centreTime(1, rate44100), hzAtCents(220.0, 12.0));
		const auto thinned = curveAt(pitchBendCurves(unsorted.track(), {note}), 0);
		checkPointCount("no sorting happens before the threshold", thinned, 2);
		checkPoint("the curve is the first entry and then the 12-cent one", thinned,
			1, centreTime(1, rate44100), 12.0, 1e-9);
	}

	// Rule 8: a minStepCents that is not a finite number, or is below 0.0, counts
	// as 0.0, which makes every qualifying entry a point.
	void a_junk_minStepCents_counts_as_zero()
	{
		auto build = TrackBuilder(rate44100);
		for (const double cents : {0.0, 0.001, 0.002, 0.003, 0.004})
		{
			build.entry(hzAtCents(220.0, cents));
		}
		const auto track = build.track();
		const auto note = MidiFileNote{0.0, 10.0, 57, 1.0, 0};

		const auto asZero = curveAt(pitchBendCurves(track, {note}, 0.0), 0);
		checkPointCount("threshold 0 keeps every entry", asZero, 5);
		for (const double junk : {notANumber, -0.001, -1.0, -infinity, -1e300,
				infinity})
		{
			const auto curve = curveAt(pitchBendCurves(track, {note}, junk), 0);
			QVERIFY2(sameCurveBits(asZero, curve),
				(QString("threshold %1 gave").arg(junk) + describeCurve(curve)
					+ ", threshold 0 gave" + describeCurve(asZero))
				.toUtf8().constData());
		}

		// A finite threshold far above any move leaves exactly one point, which
		// rule 7 c put on the last qualifying entry.
		const auto huge = curveAt(pitchBendCurves(track, {note}, 1e300), 0);
		checkPointCount("a threshold of 1e300", huge, 1);
		checkPoint("is the last qualifying entry", huge, 0,
			centreTime(4, rate44100), 0.004, 1e-9);
	}

	// Rule 10 and acceptance criterion 6: two calls answer bit-identically and
	// only read their arguments.
	void the_call_repeats_itself_and_only_reads_its_arguments()
	{
		auto build = TrackBuilder(rate44100);
		build.run(2, 220.0).entry(std::nullopt)
			.entry(hzAtCents(220.0, 101.0), notANumber).rest(2)
			.entry(hzAtCents(220.0, 400.0), 1.5).entry(0.0)
			.entry(hzAtCents(220.0, -50.0), -2.0).entryAt(notANumber, 330.0)
			.run(3, 330.0, 0.4);
		const auto track = build.track();
		const auto notes = std::vector<MidiFileNote>{
			MidiFileNote{0.0, 1.0, 57, 1.0, 0},
			MidiFileNote{centreTime(3, rate44100), 0.3, 69, 0.7, 4},
			MidiFileNote{notANumber, 1.0, 60, 1.0, 0},
			MidiFileNote{0.0, 1.0, 57, 1.0, 0},
			MidiFileNote{0.5, 0.25, 5, 1.0, 0},
		};
		const auto untouchedTrack = track;
		const auto untouchedNotes = notes;

		for (const double step : {0.0, 10.0, 37.5, 1e300, notANumber})
		{
			const auto first = pitchBendCurves(track, notes, step);
			const auto second = pitchBendCurves(track, notes, step);
			checkCurveCount("the first call", first, notes.size());
			QVERIFY2(sameCurvesBits(first, second),
				("two calls at threshold " + QString::number(step)
					+ " did not answer bit-identically:" + describeCurves(first)
					+ " and" + describeCurves(second)).toUtf8().constData());

			// Nothing leaked between the calls: the default threshold again gives
			// the same answer as 10.0 does.
			const auto defaultAgain = pitchBendCurves(track, notes);
			const auto atTen = pitchBendCurves(track, notes, 10.0);
			QVERIFY2(sameCurvesBits(defaultAgain, atTen),
				("the default threshold gave" + describeCurves(defaultAgain)
					+ ", 10.0 gave" + describeCurves(atTen))
				.toUtf8().constData());
		}

		// The arguments the caller handed over are untouched, NaN and all.
		QVERIFY2(sameTrack(track, untouchedTrack),
			"the call modified the pitch track it was given");
		QVERIFY2(sameNotes(notes, untouchedNotes),
			"the call modified the note list it was given");
		QCOMPARE(static_cast<int>(track.pitch.size()),
			static_cast<int>(untouchedTrack.pitch.size()));
	}

	// The task file's first measurement: a 1.2 s 440 Hz tone at 44100 Hz gives 100
	// entries, never moves 10 cents, and so exactly one point for a note
	// 0.0 .. 1.2 keyed 69.
	void a_steady_tone_gives_one_point()
	{
		const auto frames = static_cast<f_cnt_t>(rate44100) * 12 / 10;
		QCOMPARE(entriesFor(frames), static_cast<lmms::f_cnt_t>(100));
		const auto track = analyse(sineTone(frames, rate44100, a4Hz), rate44100);
		QCOMPARE(track.sampleRate, rate44100);
		QCOMPARE(track.entries, entriesFor(frames));
		QCOMPARE(static_cast<int>(track.pitch.size()), 100);

		auto lowest = 1e300;
		auto highest = -1e300;
		for (const auto& entry : track.pitch)
		{
			if (!entry.frequency.has_value())
			{
				QFAIL("an entry of the steady tone is unvoiced");
				continue;
			}
			const auto cents = referenceCents(entry.frequency.value(), 69);
			lowest = std::min(lowest, cents);
			highest = std::max(highest, cents);
		}
		// The measured spread: 0.0679505 .. 0.0820235 cents off key 69.
		checkNear("the tone's lowest offset", lowest, 0.0679505, measuredCents);
		checkNear("the tone's highest offset", highest, 0.0820235, measuredCents);
		checkTrue("nothing of it moves 10 cents", highest - lowest < 10.0);

		const auto note = MidiFileNote{0.0, 1.2, 69, 1.0, 0};
		const auto curve = curveAt(pitchBendCurves(track, {note}), 0);
		checkPointCount("a steady note is exactly one point", curve, 1);
		checkPoint("at the last entry's time and cents", curve, 0,
			51712.0 / 44100.0, 0.0811129, measuredCents);
		checkNear("which is 1.17261 s into the note", curve[0].time, 1.17261, 1e-5);
		checkInsideTheNoteAndTheRange("the steady note", curve, note);

		// minStepCents 0.0 keeps every entry, 1e300 keeps one.
		const auto every = curveAt(pitchBendCurves(track, {note}, 0.0), 0);
		checkPointCount("at threshold 0.0 every entry is a point", every, 100);
		checkPointCount("at 1e300 only the last entry is",
			curveAt(pitchBendCurves(track, {note}, 1e300), 0), 1);

		// The same tone against a note an octave lower is an octave lower - and
		// since the tone sits a hair above 440 Hz, its offset from key 57 is a hair
		// past +1200 cents, so rule 6 pins every point at exactly the bound.
		const auto lower = curveAt(pitchBendCurves(track,
			{MidiFileNote{0.0, 1.2, 57, 1.0, 0}}, 0.0), 0);
		checkPointCount("the same tone against key 57", lower, 100);
		auto everyEntryPastTheBound = true;
		for (std::size_t i = 0; i < lower.size(); ++i)
		{
			const auto hz = track.pitch[i].frequency.value();
			checkNear(QString("point %1 an octave lower").arg(i),
				pointAt(lower, i).cents, referenceCents(hz, 57), exactCents);
			if (rawCents(hz, 57) <= centsPerOctave)
			{
				everyEntryPastTheBound = false;
			}
		}
		checkTrue("every raw offset from key 57 lies past +1200 cents",
			everyEntryPastTheBound);
		for (std::size_t i = 0; i < lower.size(); ++i)
		{
			checkExact(QString("point %1 is clamped to exactly +1200").arg(i),
				pointAt(lower, i).cents, centsPerOctave);
		}
	}

	// The task file's second measurement: a +-50 cent vibrato at 5 Hz over 1.2 s
	// gives 67 points at the default threshold and 23 at 30.0, and the curve
	// follows the swing.
	void a_vibrato_curve_follows_the_vibrato()
	{
		const auto frames = static_cast<f_cnt_t>(rate44100) * 12 / 10;
		const auto track = analyse(vibratoTone(frames, rate44100, a4Hz, 50.0, 5.0),
			rate44100);
		QCOMPARE(track.sampleRate, rate44100);
		QCOMPARE(static_cast<int>(track.pitch.size()), 100);

		// The raw offsets the task file measured: -48.7885 .. +48.9004 cents.
		auto lowest = 1e300;
		auto highest = -1e300;
		for (const auto& entry : track.pitch)
		{
			if (!entry.frequency.has_value())
			{
				QFAIL("an entry of the vibrato is unvoiced");
				continue;
			}
			const auto cents = referenceCents(entry.frequency.value(), 69);
			lowest = std::min(lowest, cents);
			highest = std::max(highest, cents);
		}
		checkNear("the raw bottom of the swing", lowest, -48.7885, measuredCents);
		checkNear("the raw top of the swing", highest, 48.9004, measuredCents);

		const auto note = MidiFileNote{0.0, 1.2, 69, 1.0, 0};
		const auto curve = curveAt(pitchBendCurves(track, {note}), 0);
		checkPointCount("the vibrato curve at the default threshold", curve, 67);
		checkPointCount("at 30.0 it is thinner",
			curveAt(pitchBendCurves(track, {note}, 30.0), 0), 23);
		checkPointCount("at 0.0 every entry is a point",
			curveAt(pitchBendCurves(track, {note}, 0.0), 0), 100);
		checkInsideTheNoteAndTheRange("the vibrato curve", curve, note);

		// The measured first and last points.
		checkPoint("the first point is the first entry", curve, 0,
			1024.0 / 44100.0, 19.0739, measuredCents);
		checkNear("at 0.02322 s", pointAt(curve, 0).time, 0.02322, 1e-5);
		checkPoint("the last is the last entry", curve, curve.size() - 1,
			51712.0 / 44100.0, -45.23, measuredCents);
		checkSimplification("the vibrato curve at the default threshold", track, note,
			curve, 10.0);
		checkSimplification("the vibrato curve at 30 cents", track, note,
			curveAt(pitchBendCurves(track, {note}, 30.0), 0), 30.0);

		// It follows the vibrato: it covers most of the swing, it turns over again
		// and again as the 5 Hz swing does, and every point is a value the raw
		// track really held.
		auto curveLowest = 1e300;
		auto curveHighest = -1e300;
		auto turns = 0;
		for (std::size_t i = 0; i < curve.size(); ++i)
		{
			const auto cents = pointAt(curve, i).cents;
			curveLowest = std::min(curveLowest, cents);
			curveHighest = std::max(curveHighest, cents);
			if (i >= 2)
			{
				const auto before = pointAt(curve, i - 1).cents
					- pointAt(curve, i - 2).cents;
				const auto now = cents - pointAt(curve, i - 1).cents;
				if (before * now < 0.0)
				{
					++turns;
				}
			}
			checkTrue("point " + QString::number(i) + " lies inside the raw range",
				cents >= lowest - 1e-9 && cents <= highest + 1e-9);
		}
		checkTrue("the curve covers the swing (top " + QString::number(curveHighest,
			'f', 2) + ", bottom " + QString::number(curveLowest, 'f', 2) + ")",
			curveHighest > 40.0 && curveLowest < -40.0);
		// 5 Hz over 1.2 s is six swings, so the curve turns around many times.
		checkTrue("the curve turns over with the swing (" + QString::number(turns)
			+ " times)", turns >= 6);
	}

	// The task file's third measurement: a glide of one semitone over 1.0 s from
	// 220 Hz gives 83 entries, 10 points at the default threshold, 83 at 0.0 and
	// 4 at 30.0, and it climbs its whole semitone.
	void a_glide_curve_covers_its_semitone()
	{
		const auto frames = static_cast<f_cnt_t>(rate44100);
		const auto track = analyse(glideTone(frames, rate44100, 220.0, keyHz(58),
			1.0), rate44100);
		QCOMPARE(track.sampleRate, rate44100);
		QCOMPARE(static_cast<int>(track.pitch.size()), 83);

		auto lowest = 1e300;
		auto highest = -1e300;
		for (const auto& entry : track.pitch)
		{
			if (!entry.frequency.has_value())
			{
				QFAIL("an entry of the glide is unvoiced");
				continue;
			}
			const auto cents = referenceCents(entry.frequency.value(), 57);
			lowest = std::min(lowest, cents);
			highest = std::max(highest, cents);
		}
		checkNear("the raw start of the glide", lowest, 1.41779, measuredCents);
		checkNear("the raw end of the glide", highest, 96.5844, measuredCents);

		const auto note = MidiFileNote{0.0, 1.0, 57, 1.0, 0};
		const auto curve = curveAt(pitchBendCurves(track, {note}), 0);
		checkPointCount("the glide at the default threshold", curve, 10);
		checkPointCount("at 0.0 every entry is a point",
			curveAt(pitchBendCurves(track, {note}, 0.0), 0), 83);
		checkPointCount("at 30.0 there are four",
			curveAt(pitchBendCurves(track, {note}, 30.0), 0), 4);
		checkInsideTheNoteAndTheRange("the glide curve", curve, note);

		// A glide climbs steadily: it starts at the first entry, ends at the last
		// and covers its semitone.
		checkPoint("the first point is the first entry", curve, 0,
			1024.0 / 44100.0, 1.41779, measuredCents);
		checkPoint("the last is the last entry", curve, curve.size() - 1,
			43008.0 / 44100.0, 96.5844, measuredCents);
		for (std::size_t i = 1; i < curve.size(); ++i)
		{
			checkTrue("the glide only ever rises at point " + QString::number(i),
				pointAt(curve, i).cents > pointAt(curve, i - 1).cents);
		}
		checkTrue("the curve covers its semitone",
			curve.back().cents - curve.front().cents > 90.0);

		// The same note keyed 69 sits an octave lower, at the same times.
		const auto upper = curveAt(pitchBendCurves(track,
			{MidiFileNote{0.0, 1.0, 69, 1.0, 0}}), 0);
		checkPointCount("the glide against key 69", upper, 10);
		for (std::size_t i = 0; i < upper.size(); ++i)
		{
			checkNear("point " + QString::number(i) + " an octave lower",
				pointAt(upper, i).cents, pointAt(curve, i).cents - 1200.0, 1e-6);
			checkNear("at the same time", pointAt(upper, i).time,
				pointAt(curve, i).time, exactSeconds);
		}
	}

	// Acceptance criterion 7: every note of a notesFromPitchTrack() result gets
	// its own curve, and the task file's pipeline measurements hold.
	void notesFromPitchTrack_notes_each_get_their_own_curve()
	{
		const auto frames12 = static_cast<f_cnt_t>(rate44100) * 12 / 10;
		const auto tone = analyse(sineTone(frames12, rate44100, a4Hz), rate44100);
		const auto vibrato = analyse(vibratoTone(frames12, rate44100, a4Hz, 50.0,
			5.0), rate44100);
		const auto glide = analyse(glideTone(static_cast<f_cnt_t>(rate44100),
			rate44100, 220.0, keyHz(58), 1.0), rate44100);

		for (const auto& track : {tone, vibrato, glide})
		{
			const auto notes = notesFromPitchTrack(track, 200.0, 0.2, 0.1);
			checkTrue("that pipeline gives exactly one note", notes.size() == 1);
			const auto curves = pitchBendCurves(track, notes, 10.0);
			checkCurveCount("one note in, one curve out", curves, notes.size());
			if (notes.empty() || curves.empty())
			{
				continue;
			}
			checkTrue("and it is not empty", !curveAt(curves, 0).empty());
			checkInsideTheNoteAndTheRange("the pipeline curve", curveAt(curves, 0),
				notes[0]);
		}

		// The task file's own note for the 440 Hz tone: 0.017415 s, 1.161 s long,
		// keyed 69.
		const auto toneNotes = notesFromPitchTrack(tone, 200.0, 0.2, 0.1);
		checkCurveCount("the tone's one note", pitchBendCurves(tone, toneNotes), 1);
		checkNear("its start", toneNotes[0].start, 768.0 / 44100.0, measuredSeconds);
		checkNear("its length", toneNotes[0].length, 51200.0 / 44100.0,
			measuredSeconds);
		QCOMPARE(toneNotes[0].key, 69);
		const auto toneCurve = curveAt(pitchBendCurves(tone, toneNotes), 0);
		checkPointCount("read against its own key it never moves, so one point",
			toneCurve, 1);
		checkNear("at 0.0811129 cents", toneCurve[0].cents, 0.0811129, measuredCents);
		checkNear("at the last entry inside the note", toneCurve[0].time,
			51712.0 / 44100.0 - toneNotes[0].start, measuredSeconds);

		// 0.1 s of silence then 1.2 s of 330 Hz: 108 entries, 100 of them voiced,
		// one note at 0.110295 s keyed 64 and its curve one point at 1.98276 cents.
		const auto silentFrames = static_cast<f_cnt_t>(rate44100) / 10;
		const auto delayed = analyse(sineTone(silentFrames + frames12, rate44100,
			330.0, silentFrames), rate44100);
		QCOMPARE(delayed.sampleRate, rate44100);
		QCOMPARE(static_cast<int>(delayed.pitch.size()), 108);
		auto voiced = 0;
		for (const auto& entry : delayed.pitch)
		{
			if (entry.frequency.has_value())
			{
				++voiced;
			}
		}
		QCOMPARE(voiced, 100);

		const auto delayedNotes = notesFromPitchTrack(delayed, 200.0, 0.2, 0.1);
		checkCurveCount("the delayed tone's one note",
			pitchBendCurves(delayed, delayedNotes), 1);
		checkNear("starts at 0.110295 s", delayedNotes[0].start, 0.110295, 1e-6);
		QCOMPARE(delayedNotes[0].key, 64);
		const auto delayedCurve = curveAt(pitchBendCurves(delayed, delayedNotes), 0);
		checkPointCount("one point", delayedCurve, 1);
		checkNear("at 1.98276 cents", delayedCurve[0].cents, 1.98276, measuredCents);
		checkInsideTheNoteAndTheRange("the delayed tone's curve", delayedCurve,
			delayedNotes[0]);
		// The rests before the tone belong to no note, and the point is that note's
		// last voiced entry.
		checkNear("which is that note's last entry", delayedCurve[0].time,
			centreTime(107, rate44100) - delayedNotes[0].start, measuredSeconds);
	}

	// Rules 1, 4 and 6 over many notes at once: every curve stays inside its own
	// note, and no note changes another note's curve.
	void every_curve_stays_inside_its_own_note()
	{
		auto build = TrackBuilder(rate44100);
		build.run(3, 220.0).entry(hzAtCents(220.0, 80.0)).rest(2)
			.run(4, 330.0).entry(hzAtCents(330.0, -150.0)).run(2, 440.0);
		const auto track = build.track();

		auto notes = std::vector<MidiFileNote>{};
		for (int i = 0; i < 12; ++i)
		{
			notes.push_back(MidiFileNote{static_cast<double>(i) * 0.02,
				0.05 + 0.03 * (i % 4), 55 + i, 1.0, i % 16});
		}
		notes.push_back(MidiFileNote{0.0, 1.0, 69, 1.0, 0});

		for (const double step : {0.0, 5.0, 10.0, 500.0})
		{
			const auto curves = pitchBendCurves(track, notes, step);
			checkCurveCount("a curve for every note at threshold "
				+ QString::number(step), curves, notes.size());
			for (std::size_t i = 0; i < notes.size(); ++i)
			{
				const auto what = QString("note %1 at threshold %2").arg(i).arg(step);
				const auto& curve = curveAt(curves, i);
				checkInsideTheNoteAndTheRange(what, curve, notes[i]);
				checkSimplification(what, track, notes[i], curve, step);
				const auto inside = qualifyingEntries(track, notes[i]);
				if (step == 0.0)
				{
					// Nothing is simplified away: exactly the entries rule 2 says
					// count for that note, and no more.
					checkPointCount(what + " holds exactly its own entries", curve,
						static_cast<std::size_t>(inside));
				}
				else
				{
					checkTrue(what + " is no longer than its entries and, if it has "
						"any, no shorter than one point",
						curve.size() <= static_cast<std::size_t>(inside)
						&& (inside == 0 ? curve.empty() : curve.size() >= 1));
				}
			}
			if (step == 10.0)
			{
				// The last curve - the note that covers everything - is the same
				// as it is on its own, so no other note can disturb it.
				const auto alone = curveAt(pitchBendCurves(track, {notes.back()},
					10.0), 0);
				QVERIFY2(sameCurveBits(alone, curveAt(curves, notes.size() - 1)),
					("a note on its own gave" + describeCurve(alone)
						+ ", the same note among others gave"
						+ describeCurve(curves[notes.size() - 1]))
					.toUtf8().constData());
			}
		}
	}
};

QTEST_GUILESS_MAIN(PitchBendCurvesTest)

#include "PitchBendCurvesTest.moc"
