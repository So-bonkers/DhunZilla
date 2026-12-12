/*
 * NoteVelocitiesFromLoudnessTest.cpp - unit tests for
 *                                      lmms::noteVelocitiesFromLoudness()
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

#include <QString>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <vector>

#include "MidiFileReader.h"
#include "NoteVelocitiesFromLoudness.h"
#include "SampleFrame.h"

namespace {

using lmms::f_cnt_t;
using lmms::MidiFileNote;
using lmms::noteVelocitiesFromLoudness;
using lmms::SampleFrame;
using lmms::sample_t;

// The velocity a note with nothing to measure answers, and the default floor.
constexpr double floorVelocity = 0.1;
constexpr double defaultFloor = -48.0;

// Comparisons of measured answers. `statedTolerance` is for the reference
// numbers of the work package, which are quoted to nine decimals.
constexpr double tolerance = 1e-9;
constexpr double statedTolerance = 1e-9;
constexpr double toneTolerance = 1e-6;

const double notANumber = std::numeric_limits<double>::quiet_NaN();
const double infinity = std::numeric_limits<double>::infinity();

auto constantBuffer(std::size_t frames, sample_t left, sample_t right) -> std::vector<SampleFrame>
{
	return std::vector<SampleFrame>(frames, SampleFrame(left, right));
}

// A sine of `hertz` over `frames` frames of a buffer at `sampleRate`, scaled to
// the requested rms level: with a whole number of cycles in the buffer, the
// buffer's own rms is that level.
auto sineBuffer(std::size_t frames, int sampleRate, double hertz, double rmsLevel) -> std::vector<SampleFrame>
{
	const auto amplitude = static_cast<sample_t>(rmsLevel * std::sqrt(2.0));
	auto buffer = std::vector<SampleFrame>();
	buffer.reserve(frames);

	for (std::size_t frame = 0; frame < frames; ++frame)
	{
		const auto phase = 2.0 * std::numbers::pi * hertz * static_cast<double>(frame)
			/ static_cast<double>(sampleRate);
		const auto value = static_cast<sample_t>(amplitude * std::sin(phase));
		buffer.push_back(SampleFrame(value, value));
	}

	return buffer;
}

// A buffer whose level steps every `step` frames between float-exact levels,
// differently in the two channels, so that a range of it can be recomputed by
// hand and neither channel looks like the other.
auto steppedBuffer(std::size_t frames, std::size_t step) -> std::vector<SampleFrame>
{
	static const sample_t levels[] = {0.0f, 0.5f, -0.25f, 0.03125f, 1.0f, 0.125f, -0.5f, 0.25f};
	const auto levelCount = static_cast<std::size_t>(sizeof(levels) / sizeof(levels[0]));

	auto buffer = std::vector<SampleFrame>();
	buffer.reserve(frames);

	for (std::size_t frame = 0; frame < frames; ++frame)
	{
		const auto index = (frame / step) % levelCount;
		buffer.push_back(SampleFrame(levels[index], levels[(index + 3) % levelCount]));
	}

	return buffer;
}

// A note that covers exactly the half-open frame range [firstFrame, endFrame)
// of a buffer at `sampleRate`, in seconds - rule 2 turns these back into the
// very same frames.
auto noteOver(std::int64_t firstFrame, std::int64_t endFrame, int sampleRate) -> MidiFileNote
{
	auto note = MidiFileNote();
	note.start = static_cast<double>(firstFrame) / static_cast<double>(sampleRate);
	note.length = static_cast<double>(endFrame - firstFrame) / static_cast<double>(sampleRate);
	note.key = 60;
	note.velocity = 0.5;
	note.channel = 2;
	return note;
}

// A note starting exactly at `firstFrame` and `lengthFrames` frames long, which
// may be a fraction of a frame or a whole number of them.
auto noteAt(std::int64_t firstFrame, double lengthFrames, int sampleRate) -> MidiFileNote
{
	const auto rate = static_cast<double>(sampleRate);

	auto note = MidiFileNote();
	note.start = static_cast<double>(firstFrame) / rate;
	note.length = lengthFrames / rate;
	note.key = 60;
	note.velocity = 0.5;
	note.channel = 2;
	return note;
}

// A note whose seconds are given as they are, absurd ones included.
auto noteWithSeconds(double start, double length) -> MidiFileNote
{
	auto note = MidiFileNote();
	note.start = start;
	note.length = length;
	note.key = 60;
	note.velocity = 0.5;
	note.channel = 2;
	return note;
}

auto notesCovering(const std::vector<std::pair<std::int64_t, std::int64_t>>& ranges, int sampleRate)
	-> std::vector<MidiFileNote>
{
	auto notes = std::vector<MidiFileNote>();
	for (const auto& range : ranges)
	{
		notes.push_back(noteOver(range.first, range.second, sampleRate));
	}
	return notes;
}

// An independent implementation of rules 2 to 4, written straight from the
// spec, used as the reference for the measured answers.
auto expectedOverFrames(const std::vector<SampleFrame>& buffer, std::int64_t firstFrame,
	std::int64_t endFrame, double floorDbfs) -> double
{
	if (endFrame <= firstFrame)
	{
		return floorVelocity;
	}

	auto squares = 0.0;
	auto count = std::int64_t{0};
	for (auto frame = firstFrame; frame < endFrame; ++frame)
	{
		const auto mono = (static_cast<double>(buffer[static_cast<std::size_t>(frame)].left())
			+ static_cast<double>(buffer[static_cast<std::size_t>(frame)].right())) / 2.0;
		squares += mono * mono;
		++count;
	}

	if (squares == 0.0)
	{
		return floorVelocity;
	}

	const auto rms = std::sqrt(squares / static_cast<double>(count));
	const auto velocity = floorVelocity + 0.9 * (20.0 * std::log10(rms) - floorDbfs) / (0.0 - floorDbfs);
	return std::min(1.0, std::max(floorVelocity, velocity));
}

auto expectedForNote(const std::vector<SampleFrame>& buffer, const MidiFileNote& note,
	int sampleRate, double floorDbfs) -> double
{
	if (!std::isfinite(note.start) || !std::isfinite(note.length))
	{
		return floorVelocity;
	}

	const auto last = static_cast<double>(buffer.size());
	const auto firstFrame = std::llround(std::clamp(note.start * static_cast<double>(sampleRate), 0.0, last));
	const auto endFrame = std::llround(
		std::clamp((note.start + note.length) * static_cast<double>(sampleRate), 0.0, last));

	return expectedOverFrames(buffer, firstFrame, endFrame, floorDbfs);
}

// What rule 3 gives for a buffer whose mono mix is `level` everywhere, which is
// how the stated reference numbers are reproduced.
auto expectedForLevel(sample_t level, double floorDbfs = defaultFloor) -> double
{
	if (level == 0.0f)
	{
		return floorVelocity;
	}
	const auto rms = static_cast<double>(level) < 0.0 ? -static_cast<double>(level) : static_cast<double>(level);
	const auto velocity = floorVelocity + 0.9 * (20.0 * std::log10(rms) - floorDbfs) / (0.0 - floorDbfs);
	return std::min(1.0, std::max(floorVelocity, velocity));
}

// A call that is refused here would be a bug, but a QtTest assertion cannot be
// made in a function that answers a value. A refused call therefore answers one
// impossible velocity, which every comparison below fails on instead of reading
// past an empty vector.
constexpr double refusedAnswer = -1.0;

auto answers(const std::vector<SampleFrame>& buffer, int sampleRate, const std::vector<MidiFileNote>& notes,
	double floorDbfs) -> std::vector<double>
{
	const auto result = noteVelocitiesFromLoudness(buffer.data(), static_cast<f_cnt_t>(buffer.size()),
		sampleRate, notes, floorDbfs);
	return result != std::nullopt ? *result : std::vector<double>{refusedAnswer};
}

auto answers(const std::vector<SampleFrame>& buffer, int sampleRate, const std::vector<MidiFileNote>& notes)
	-> std::vector<double>
{
	const auto result = noteVelocitiesFromLoudness(buffer.data(), static_cast<f_cnt_t>(buffer.size()),
		sampleRate, notes);
	return result != std::nullopt ? *result : std::vector<double>{refusedAnswer};
}

auto sameSamples(const std::vector<SampleFrame>& a, const std::vector<SampleFrame>& b) -> bool
{
	if (a.size() != b.size())
	{
		return false;
	}
	for (std::size_t frame = 0; frame < a.size(); ++frame)
	{
		if (!(a[frame].left() == b[frame].left()) || !(a[frame].right() == b[frame].right()))
		{
			return false;
		}
	}
	return true;
}

} // namespace

class NoteVelocitiesFromLoudnessTest : public QObject
{
	Q_OBJECT

private slots:
	// Rule 1: everything that cannot be measured is refused, and the calls that
	// can be - however odd - are not.
	void refusesWhatItCannotMeasure()
	{
		const auto rate = 44100;
		const auto clean = constantBuffer(1000, 0.5f, 0.5f);
		const auto oneNote = notesCovering({{0, 1000}}, rate);
		const auto noNote = std::vector<MidiFileNote>{};
		const auto farNote = notesCovering({{0, 50}}, rate);

		// No buffer, at any frames, with or without notes.
		QVERIFY(noteVelocitiesFromLoudness(nullptr, 0, rate, oneNote) == std::nullopt);
		QVERIFY(noteVelocitiesFromLoudness(nullptr, 1000, rate, oneNote) == std::nullopt);
		QVERIFY(noteVelocitiesFromLoudness(nullptr, 1000, rate, noNote) == std::nullopt);

		// A rate that cannot turn seconds into frames.
		for (const int badRate : {0, -1, -44100})
		{
			QVERIFY2(noteVelocitiesFromLoudness(clean.data(), 1000, badRate, oneNote) == std::nullopt,
				qPrintable(QString("sample rate %1 was accepted").arg(badRate)));
		}
		// The extremes of a usable rate are usable.
		for (const int goodRate : {1, 8000, 44100, 192000})
		{
			QVERIFY2(noteVelocitiesFromLoudness(clean.data(), 1000, goodRate, oneNote) != std::nullopt,
				qPrintable(QString("sample rate %1 was refused").arg(goodRate)));
		}

		// A floor that is 0 dBFS or louder, or not a number at all.
		const auto badFloors = std::vector<double>{0.0, 0.0001, 12.0, notANumber, infinity, -infinity};
		for (const double badFloor : badFloors)
		{
			QVERIFY2(noteVelocitiesFromLoudness(clean.data(), 1000, rate, oneNote, badFloor) == std::nullopt,
				qPrintable(QString("floor %1 was accepted").arg(badFloor)));
		}
		// A floor just under 0 dBFS and a very deep one are both fine.
		for (const double goodFloor : {-0.0001, -1e9})
		{
			QVERIFY2(noteVelocitiesFromLoudness(clean.data(), 1000, rate, oneNote, goodFloor) != std::nullopt,
				qPrintable(QString("floor %1 was refused").arg(goodFloor)));
		}

		// A sample that is not a number poisons the whole call, wherever it
		// sits, whatever the floor is, and even with no notes at all or notes
		// that never reach it.
		const auto badSamples = std::vector<sample_t>{
			std::numeric_limits<sample_t>::quiet_NaN(),
			std::numeric_limits<sample_t>::infinity(),
			-std::numeric_limits<sample_t>::infinity()};
		const auto positions = std::vector<std::size_t>{0, 199, 200, 500, 999};
		const auto poisonedNote = notesCovering({{100, 200}}, rate);

		for (const sample_t badSample : badSamples)
		{
			for (const std::size_t position : positions)
			{
				for (const int channel : {0, 1})
				{
					auto poisoned = clean;
					if (channel == 0)
					{
						poisoned[position].setLeft(badSample);
					}
					else
					{
						poisoned[position].setRight(badSample);
					}

					const auto where = QString("sample %1 of channel %2").arg(position).arg(channel);
					QVERIFY2(noteVelocitiesFromLoudness(poisoned.data(), 1000, rate, poisonedNote) == std::nullopt,
						qPrintable(where + " in a note range was accepted"));
					QVERIFY2(noteVelocitiesFromLoudness(poisoned.data(), 1000, rate, oneNote, -24.0) == std::nullopt,
						qPrintable(where + " with an explicit floor was accepted"));
					QVERIFY2(noteVelocitiesFromLoudness(poisoned.data(), 1000, rate, noNote) == std::nullopt,
						qPrintable(where + " with no notes was accepted"));
					QVERIFY2(noteVelocitiesFromLoudness(poisoned.data(), 1000, rate, farNote) == std::nullopt,
						qPrintable(where + " outside every note was accepted"));
				}
			}
		}

		// A bad sample at or past `frames` is not part of the buffer: it neither
		// refuses the call nor changes the answer for the frames inside it.
		auto beyond = clean;
		beyond[999].setLeft(badSamples[0]);
		beyond[999].setRight(infinity);
		const auto noteTo999 = notesCovering({{0, 999}}, rate);
		const auto insideClean = noteVelocitiesFromLoudness(clean.data(), 999, rate, noteTo999);
		const auto insidePoisoned = noteVelocitiesFromLoudness(beyond.data(), 999, rate, noteTo999);
		QVERIFY2(insidePoisoned != std::nullopt, "a sample at index >= frames refused the call");
		QVERIFY2(*insideClean == *insidePoisoned, "a sample at index >= frames changed the answer");

		// Empty notes and an empty buffer are answers, not refusals.
		const auto emptyNotes = noteVelocitiesFromLoudness(clean.data(), 1000, rate, noNote);
		QVERIFY(emptyNotes != std::nullopt);
		QVERIFY(emptyNotes->empty());

		// frames 0 of a real buffer is accepted: no sample is read, and every
		// note is left without a range of its own.
		const auto emptyBuffer = noteVelocitiesFromLoudness(clean.data(), 0, rate,
			notesCovering({{0, 10}, {5, 5}, {100, 200}}, rate));
		QVERIFY2(emptyBuffer != std::nullopt, "frames == 0 was refused");
		QCOMPARE(emptyBuffer->size(), std::size_t{3});
		for (const double velocity : *emptyBuffer)
		{
			QVERIFY2(velocity == floorVelocity, qPrintable(QString("frames == 0 answered %1").arg(velocity, 0, 'f', 12)));
		}
	}

	// The reference numbers of the work package, reproduced exactly.
	void theStatedTonesLandOnTheStatedVelocities()
	{
		const auto rate = 44100;
		// 0.1 s of a 440 Hz sine: 44 whole cycles, so its rms is exact. A 440 Hz
		// cycle is 100.227... frames long, and 22 whole cycles are exactly 2205
		// frames, so every note window below holds a whole number of cycles and
		// measures that same rms - a window of any other length would hold a
		// part-cycle and measure something else.
		const auto frames = std::size_t{4410};
		const auto notes = notesCovering({{0, 4410}, {0, 2205}, {2205, 4410}, {1000, 3205}, {441, 2646}}, rate);

		// -6 dBFS answers 0.8875 at the default floor.
		const auto quietTone = sineBuffer(frames, rate, 440.0, std::pow(10.0, -6.0 / 20.0));
		const auto quiet = answers(quietTone, rate, notes);
		QCOMPARE(quiet.size(), notes.size());
		for (const double velocity : quiet)
		{
			QVERIFY2(std::abs(velocity - 0.8875) < toneTolerance,
				qPrintable(QString("-6 dBFS answered %1").arg(velocity, 0, 'f', 9)));
		}

		// -24 dBFS answers 0.55.
		const auto softerTone = sineBuffer(frames, rate, 440.0, std::pow(10.0, -24.0 / 20.0));
		for (const double velocity : answers(softerTone, rate, notes))
		{
			QVERIFY2(std::abs(velocity - 0.55) < toneTolerance,
				qPrintable(QString("-24 dBFS answered %1").arg(velocity, 0, 'f', 9)));
		}

		// Constant levels, each one exact as a float: the stated numbers.
		struct Stated
		{
			sample_t level;
			double velocity;
		};
		const auto stated = std::vector<Stated>{
			{1.0f, 1.000000000},
			{0.5f, 0.887113752},
			{0.25f, 0.774227503},
			{0.0625f, 0.548455007},
			{2.0f, 1.000000000}, // +6.02 dBFS, above full scale, stays at 1.0
		};
		const auto wholeBuffer = notesCovering({{0, 1000}}, 44100);
		for (const auto& entry : stated)
		{
			const auto buffer = constantBuffer(1000, entry.level, entry.level);
			const auto measured = answers(buffer, 44100, wholeBuffer);
			QVERIFY2(measured.size() == std::size_t{1}, "one note did not answer one value");
			QVERIFY2(std::abs(measured[0] - entry.velocity) < statedTolerance,
				qPrintable(QString("level %1 answered %2 instead of %3")
					.arg(entry.level).arg(measured[0], 0, 'f', 9).arg(entry.velocity, 0, 'f', 9)));
			QVERIFY2(std::abs(measured[0] - expectedForLevel(entry.level)) < tolerance,
				qPrintable(QString("level %1 did not follow the stated rule").arg(entry.level)));
		}

		// The floor parameter moves the whole range.
		struct FloorCase
		{
			double floor;
			double velocity;
		};
		const auto floors = std::vector<FloorCase>{
			{-0.5, 0.1}, {-6.0, 0.1}, {-12.0, 0.55}, {-24.0, 0.775},
			{-96.0, 0.94375}, {-144.0, 0.9625}, {-1000.0, 0.9946},
		};
		for (const auto& entry : floors)
		{
			const auto measured = answers(quietTone, rate, notes, entry.floor);
			for (const double velocity : measured)
			{
				QVERIFY2(std::abs(velocity - entry.velocity) < toneTolerance,
					qPrintable(QString("floor %1 gave %2 instead of %3")
						.arg(entry.floor).arg(velocity, 0, 'f', 9).arg(entry.velocity, 0, 'f', 9)));
			}
		}

		// Exactly at the floor the answer is the floor velocity, allowing for
		// the last bits of the caller's own decibel arithmetic.
		const auto atFloor = answers(constantBuffer(1000, 0.0625f, 0.0625f), 44100, wholeBuffer,
			20.0 * std::log10(0.0625));
		QVERIFY2(atFloor[0] >= floorVelocity && std::abs(atFloor[0] - floorVelocity) < 1e-12,
			qPrintable(QString("exactly at the floor gave %1").arg(atFloor[0], 0, 'f', 17)));
		// A 6 dB step below the floor answers the floor velocity, a step above
		// is well clear of it: 0.325 for 0.125 with the floor at 0.0625's level.
		const auto belowFloor = answers(constantBuffer(1000, 0.03125f, 0.03125f), 44100, wholeBuffer,
			20.0 * std::log10(0.0625));
		QVERIFY2(belowFloor[0] == floorVelocity,
			qPrintable(QString("6 dB below the floor gave %1").arg(belowFloor[0], 0, 'f', 12)));
		const auto aboveFloor = answers(constantBuffer(1000, 0.125f, 0.125f), 44100, wholeBuffer,
			20.0 * std::log10(0.0625));
		QVERIFY2(std::abs(aboveFloor[0] - 0.325) < tolerance,
			qPrintable(QString("6 dB above the floor gave %1").arg(aboveFloor[0], 0, 'f', 12)));

		// The default floor is -48 dBFS: no argument answers bit-identically to
		// -48.0 and differently from anything else.
		const auto mixed = steppedBuffer(4410, 300);
		const auto implicitFloor = answers(mixed, rate, notes);
		const auto explicitFloor = answers(mixed, rate, notes, -48.0);
		QVERIFY2(implicitFloor == explicitFloor, "the default floor is not -48.0");
		for (const double otherFloor : {-47.9999, -24.0, -0.0001, -1e9})
		{
			const auto other = answers(mixed, rate, notes, otherFloor);
			QVERIFY2(implicitFloor != other,
				qPrintable(QString("floor %1 answered the same as -48").arg(otherFloor)));
		}
	}

	// Rule 5: a note with nothing to measure answers 0.1 and reads nothing.
	void silenceAndNotesWithoutFramesAnswerTheFloorVelocity()
	{
		const auto rate = 44100;
		const auto loud = constantBuffer(1000, 0.5f, 0.5f);
		const auto silent = constantBuffer(1000, 0.0f, 0.0f);

		// A range of digital silence.
		for (const double velocity : answers(silent, rate, notesCovering(
			{{0, 1000}, {500, 501}, {999, 1000}}, rate)))
		{
			QVERIFY2(velocity == floorVelocity, qPrintable(QString("silence answered %1").arg(velocity, 0, 'f', 12)));
		}
		// Anti-phase stereo mixes to silence, which is silence to measure.
		const auto antiPhase = constantBuffer(1000, 0.5f, -0.5f);
		for (const double velocity : answers(antiPhase, rate, notesCovering({{0, 1000}}, rate)))
		{
			QVERIFY(velocity == floorVelocity);
		}

		// Every note here has no frames of its own: a length of 0, a negative
		// length, a range shorter than half a frame, a note wholly outside the
		// buffer, or a `start` or `length` that is not a finite number. None of
		// them may crash, read outside the buffer or answer anything but the
		// floor velocity.
		auto notes = std::vector<MidiFileNote>{};
		notes.push_back(noteOver(400, 400, rate));       // length 0
		notes.push_back(noteOver(500, 400, rate));       // negative length
		notes.push_back(noteOver(1000, 1100, rate));     // wholly past the buffer
		notes.push_back(noteOver(2000, 3000, rate));     // far wholly past the buffer
		notes.push_back(noteOver(-500, -400, rate));     // wholly before the buffer
		notes.push_back(noteOver(-9000, -8000, rate));   // far wholly before it
		notes.push_back(noteAt(100, 0.4, rate));    // a fifth of a frame
		notes.push_back(noteAt(200, 0.49, rate));   // just under half a frame
		notes.push_back(noteAt(300, -0.4, rate));   // under half a frame backwards
		for (const double absurd : {notANumber, infinity, -infinity, 1e300, 1e308, -1e300, -1e308})
		{
			// A start that is not a number, or so far from the buffer that the
			// clamping of rule 2 leaves the note nothing to cover.
			notes.push_back(noteWithSeconds(absurd, 0.5));
			notes.push_back(noteWithSeconds(-absurd, 0.5));
			notes.push_back(noteWithSeconds(absurd, absurd));
			notes.push_back(noteWithSeconds(absurd, -absurd));   // seconds that cancel out
		}
		for (const double badLength : {notANumber, infinity, -infinity})
		{
			notes.push_back(noteWithSeconds(0.01, badLength));   // a length that is not a number
		}
		// A finite length that swamps the whole buffer backwards clamps the
		// note's end frame to before its start frame.
		notes.push_back(noteWithSeconds(0.01, -1e300));
		notes.push_back(noteWithSeconds(0.01, -1e308));

		const auto measured = answers(loud, rate, notes);
		QCOMPARE(measured.size(), notes.size());
		for (std::size_t index = 0; index < measured.size(); ++index)
		{
			QVERIFY2(measured[index] == floorVelocity,
				qPrintable(QString("note %1 of %2 answered %3")
					.arg(index).arg(notes.size()).arg(measured[index], 0, 'f', 12)));
			QVERIFY2(std::abs(measured[index] - expectedForNote(loud, notes[index], rate, defaultFloor))
				< tolerance, qPrintable(QString("note %1 disagrees with the rule").arg(index)));
		}

		// A length so large that it only runs off the end of the buffer is not
		// an empty note: the seconds are clamped first (rule 2), so the note is
		// measured over what is inside - here from frame 441 to the end.
		const auto huge = std::vector<MidiFileNote>{
			noteWithSeconds(0.01, 1e300), noteWithSeconds(0.01, 1e308), noteOver(441, 1000, rate)};
		const auto hugeAnswer = answers(loud, rate, huge);
		QVERIFY2(hugeAnswer[0] == hugeAnswer[1] && hugeAnswer[1] == hugeAnswer[2],
			qPrintable(QString("a huge length answered %1, %2, %3")
				.arg(hugeAnswer[0], 0, 'f', 12).arg(hugeAnswer[1], 0, 'f', 12).arg(hugeAnswer[2], 0, 'f', 12)));
		QVERIFY2(std::abs(hugeAnswer[0] - expectedForNote(loud, huge[0], rate, defaultFloor)) < tolerance,
			"a note clamped to the end of the buffer was not measured over the part inside");
	}

	// Rule 2: [firstFrame, endFrame), rounded to the nearest whole frame.
	void theFrameRangeIsEndExclusiveAndRoundsToWholeFrames()
	{
		const auto rate = 44100;

		// 0.0625 outside [22000, 44000), 0.5 inside it.
		auto buffer = constantBuffer(44100, 0.0625f, 0.0625f);
		for (std::size_t frame = 22000; frame < 44000; ++frame)
		{
			buffer[frame].setLeft(0.5f);
			buffer[frame].setRight(0.5f);
		}

		// A note that ends exactly at the step does not take the frame above
		// it: [22000, 44000) is all 0.5 and answers exactly what 0.5 answers.
		const auto exact = answers(buffer, rate, notesCovering({{22000, 44000}}, rate));
		QVERIFY2(std::abs(exact[0] - expectedForLevel(0.5f)) < tolerance,
			qPrintable(QString("[22000, 44000) answered %1").arg(exact[0], 0, 'f', 9)));

		// A quarter of a frame off either end rounds back to the same frames,
		// so the answer is bit-identical; three quarters off either end moves
		// both ends up by one frame, which a truncating conversion would miss.
		const auto offset = 0.25 / static_cast<double>(rate);
		const auto a = noteOver(22000, 44000, rate);
		auto quarter = noteOver(22000, 44000, rate);
		quarter.start += offset;            // start 22000.25, end 44000.25
		auto threeQuarters = noteOver(22000, 44000, rate);
		threeQuarters.start += 3.0 * offset; // start 22000.75, end 44000.75
		const auto shifted = answers(buffer, rate, {a, quarter, threeQuarters});
		QVERIFY2(std::abs(shifted[1] - expectedForLevel(0.5f)) < tolerance,
			qPrintable(QString("a quarter of a frame answered %1").arg(shifted[1], 0, 'f', 9)));
		QVERIFY2(std::abs(shifted[2] - expectedOverFrames(buffer, 22001, 44001, defaultFloor)) < tolerance,
			qPrintable(QString("three quarters of a frame answered %1").arg(shifted[2], 0, 'f', 9)));
		// Rounding to nearest really is observable here: the shifted range has
		// lost frame 22000 (still 0.5) and gained frame 44000 (0.0625), so it
		// is measurably quieter than the range that keeps them as they are.
		QVERIFY2(shifted[2] < shifted[0], "rounding to the nearest frame did not change the answer");

		// One frame of a difference at the very end: a note ending at that
		// frame does not take it, one starting there does not take the frame
		// before it.
		auto edged = constantBuffer(1000, 0.0625f, 0.0625f);
		edged[999].setLeft(0.5f);
		edged[999].setRight(0.5f);
		const auto edge = answers(edged, rate, notesCovering({{0, 999}, {0, 1000}, {999, 1000}}, rate));
		QVERIFY2(std::abs(edge[0] - expectedForLevel(0.0625f)) < tolerance,
			qPrintable(QString("[0, 999) took the last frame: %1").arg(edge[0], 0, 'f', 9)));
		QVERIFY2(edge[1] > edge[0], "[0, 1000) did not take the last frame");
		QVERIFY2(std::abs(edge[2] - expectedForLevel(0.5f)) < tolerance,
			qPrintable(QString("[999, 1000) took the frame before it: %1").arg(edge[2], 0, 'f', 9)));

		// A note that starts before the buffer is measured from frame 0:
		// [-30, 100) is measured over [0, 100).
		const auto straddling = answers(edged, rate,
			{noteOver(-30, 100, rate), noteOver(0, 100, rate), noteOver(-1000000, 100, rate)});
		QVERIFY2(straddling[0] == straddling[1], "[-30, 100) is not [0, 100)");
		QVERIFY2(straddling[2] == straddling[1], "a start far before the buffer is not frame 0");

		// A note partly outside is measured over the part inside: [900, 1100)
		// of a 1000-frame buffer is [900, 1000), loud last frame included.
		const auto part = answers(edged, rate,
			{noteOver(900, 1100, rate), noteOver(900, 1000, rate), noteOver(900, 999, rate)});
		QVERIFY2(part[0] == part[1], "[900, 1100) is not measured over [900, 1000)");
		QVERIFY2(std::abs(part[0] - expectedOverFrames(edged, 900, 1000, defaultFloor)) < tolerance,
			qPrintable(QString("[900, 1000) answered %1").arg(part[0], 0, 'f', 9)));
		QVERIFY2(part[2] < part[0], "the frame the two ranges disagree about was not measured");

		// Wholly past the end of a shorter buffer answers the floor velocity.
		const auto shortCall = noteVelocitiesFromLoudness(edged.data(), 100, rate,
			notesCovering({{500, 600}, {50, 200}}, rate));
		QVERIFY(shortCall != std::nullopt);
		QVERIFY2((*shortCall)[0] == floorVelocity, "a note wholly past a shorter buffer did not answer 0.1");
		QVERIFY2(std::abs((*shortCall)[1] - expectedOverFrames(edged, 50, 100, defaultFloor)) < tolerance,
			"a note partly past a shorter buffer was not measured over the part inside");
	}

	// Rule 3: the mono mix (left + right) / 2, nothing else.
	void theLoudnessIsTheMonoMixOfTheTwoChannels()
	{
		const auto rate = 44100;
		const auto whole = notesCovering({{0, 4096}}, rate);

		struct ChannelCase
		{
			sample_t left;
			sample_t right;
			double velocity;
		};
		// The stated numbers: one channel only is 6.02 dB down, anti-phase
		// mixes to silence, and 0.5/0.125 answers what a 0.3125 mix answers.
		const auto cases = std::vector<ChannelCase>{
			{0.5f, 0.5f, 0.887113752},
			{0.5f, 0.0f, 0.774227503},
			{0.0f, 0.5f, 0.774227503},
			{0.5f, -0.5f, 0.100000000},
			{0.5f, 0.125f, 0.810568758},
			{0.5f, -0.25f, 0.661341255},
		};

		for (const auto& entry : cases)
		{
			const auto buffer = constantBuffer(4096, entry.left, entry.right);
			const auto measured = answers(buffer, rate, whole);
			QVERIFY2(std::abs(measured[0] - entry.velocity) < statedTolerance,
				qPrintable(QString("%1/%2 answered %3 instead of %4")
					.arg(entry.left).arg(entry.right).arg(measured[0], 0, 'f', 9).arg(entry.velocity, 0, 'f', 9)));

			// The two channels swapped answer bit-identically.
			const auto swapped = answers(constantBuffer(4096, entry.right, entry.left), rate, whole);
			QVERIFY2(measured == swapped, qPrintable(
				QString("%1/%2 and %3/%4 answered differently")
					.arg(entry.left).arg(entry.right).arg(entry.right).arg(entry.left)));
		}

		// It is not the louder channel, not the mean of the two channels'
		// powers and not the mean of their magnitudes: over 0.5/0.125 the mix
		// gives 0.810568758, where a per-channel power average gives
		// 0.835683 and the louder channel alone 0.887114.
		const auto unequal = answers(constantBuffer(4096, 0.5f, 0.125f), rate, whole);
		const auto meanOfPowers = expectedForLevel(
			static_cast<sample_t>(std::sqrt((0.25 + 0.015625) / 2.0)));
		const auto louderChannel = expectedForLevel(0.5f);
		QVERIFY2(std::abs(unequal[0] - meanOfPowers) > 1e-4, "the loudness was the mean of the channel powers");
		QVERIFY2(std::abs(unequal[0] - louderChannel) > 1e-4, "the loudness was the louder channel");
		// 0.5/0.125 mixes to 0.3125, which is what the mean of the magnitudes
		// would also give here - so compare a case where they differ:
		// 0.5/-0.25 mixes to 0.125, while the magnitudes average to 0.375.
		const auto antiPhaseMix = answers(constantBuffer(4096, 0.5f, -0.25f), rate, whole);
		QVERIFY2(std::abs(antiPhaseMix[0] - expectedForLevel(0.125f)) < tolerance,
			qPrintable(QString("0.5/-0.25 did not answer what a 0.125 mix answers: %1").arg(antiPhaseMix[0], 0, 'f', 9)));
		QVERIFY2(std::abs(antiPhaseMix[0] - expectedForLevel(0.375f)) > 1e-4,
			"the loudness was the mean of the channel magnitudes");
	}

	// Rules 6 and 7: one value per note in note order, nothing else changed.
	void theAnswerFollowsNoteOrderAndNothingIsChanged()
	{
		const auto rate = 44100;
		const auto buffer = steppedBuffer(5000, 300);
		const auto originalBuffer = buffer;

		// Ten notes in mixed order - out of order, duplicated, overlapping,
		// partly outside and outside altogether - on the same buffer.
		const auto ranges = std::vector<std::pair<std::int64_t, std::int64_t>>{
			{3000, 3500}, {100, 200}, {0, 5000}, {4999, 5000}, {100, 200},
			{2600, 2700}, {2650, 2850}, {4000, 4100}, {5000, 5100}, {1200, 1200},
		};
		const auto notes = notesCovering(ranges, rate);
		const auto originalNotes = notes;

		const auto measured = answers(buffer, rate, notes);
		QCOMPARE(measured.size(), ranges.size());
		for (std::size_t index = 0; index < ranges.size(); ++index)
		{
			const auto expected = expectedOverFrames(buffer,
				std::min(ranges[index].first, static_cast<std::int64_t>(buffer.size())),
				std::min(ranges[index].second, static_cast<std::int64_t>(buffer.size())), defaultFloor);
			QVERIFY2(std::abs(measured[index] - expected) < tolerance,
				qPrintable(QString("note %1 over [%2, %3) answered %4, the rule gives %5")
					.arg(index).arg(ranges[index].first).arg(ranges[index].second)
					.arg(measured[index], 0, 'f', 9).arg(expected, 0, 'f', 9)));
			QVERIFY2(measured[index] >= 0.1 && measured[index] <= 1.0,
				qPrintable(QString("note %1 answered %2, outside the velocity scale")
					.arg(index).arg(measured[index])));
		}

		// Note order decides answer order: the first answer belongs to the
		// third range, not to the quietest or the loudest note.
		const auto sorted = answers(buffer, rate, notesCovering(
			{{0, 5000}, {100, 200}, {3000, 3500}}, rate));
		QVERIFY2(sorted[0] == measured[2], "a reordered list did not answer in note order");
		QVERIFY2(sorted[1] == measured[1], "a reordered list did not answer in note order");
		QVERIFY2(sorted[2] == measured[0], "a reordered list did not answer in note order");

		// Duplicates and overlaps are measured separately, never merged.
		QVERIFY2(measured[1] == measured[4], "duplicate notes answered differently");
		QVERIFY2(measured[5] != measured[6], "overlapping notes were merged");
		// The two overlapping notes are each their own range.
		QVERIFY2(std::abs(measured[5] - expectedOverFrames(buffer, 2600, 2700, defaultFloor)) < tolerance,
			"the first overlapping note was not its own range");
		QVERIFY2(std::abs(measured[6] - expectedOverFrames(buffer, 2650, 2850, defaultFloor)) < tolerance,
			"the second overlapping note was not its own range");

		// Nothing that came in was changed: neither the notes nor the buffer.
		QVERIFY2(notes == originalNotes, "the notes were changed");
		QVERIFY2(sameSamples(buffer, originalBuffer), "the buffer was written to");

		// Deterministic: the same arguments answer bit-identically, also across
		// a refused call in between.
		const auto again = answers(buffer, rate, notes);
		QVERIFY2(again == measured, "the same arguments answered differently");
		QVERIFY(noteVelocitiesFromLoudness(nullptr, 10, rate, notes) == std::nullopt);
		QVERIFY(noteVelocitiesFromLoudness(buffer.data(), 5000, 0, notes) == std::nullopt);
		const auto afterRefusal = answers(buffer, rate, notes);
		QVERIFY2(afterRefusal == measured, "a refused call in between changed the answer");

		// The returned vector belongs to the caller: writing over it leaves the
		// next call alone.
		auto owned = measured;
		for (auto& velocity : owned)
		{
			velocity = 0.5;
		}
		const auto afterWriting = answers(buffer, rate, notes);
		QVERIFY2(afterWriting == measured, "the returned vector was shared with the next call");
		QVERIFY2(owned != measured, "writing over the returned vector did not work");

		// sampleRate only turns seconds into frames: the same frame ranges at
		// 44100, 48000, 8000 and 88200 Hz answer bit-identically.
		for (const int otherRate : {48000, 8000, 88200})
		{
			const auto otherNotes = notesCovering(ranges, otherRate);
			const auto atOtherRate = answers(buffer, otherRate, otherNotes);
			QVERIFY2(atOtherRate == measured, qPrintable(
				QString("the answer depends on the sample rate (%1 Hz)").arg(otherRate)));
			for (std::size_t index = 0; index < ranges.size(); ++index)
			{
				QVERIFY2(std::abs(atOtherRate[index]
					- expectedForNote(buffer, otherNotes[index], otherRate, defaultFloor)) < tolerance,
					qPrintable(QString("rule 2 at %1 Hz disagrees with the rule").arg(otherRate)));
			}
		}
	}
};

QTEST_GUILESS_MAIN(NoteVelocitiesFromLoudnessTest)

#include "NoteVelocitiesFromLoudnessTest.moc"
