/*
 * PitchBendCurves.cpp - how far each note bends away from its own MIDI key, as
 *                       one curve of points per note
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

#include "PitchBendCurves.h"

#include <cmath>
#include <cstddef>
#include <vector>

namespace lmms {

namespace {

// The cents and key relations, the latter the same one
// NotePlayHandle::updateFrequency() uses for an untransposed track.
constexpr double centsPerOctave = 1200.0;
constexpr double keysPerOctave = 12.0;
constexpr double a4Key = 69.0;
constexpr double a4Hz = 440.0;

//! Rule 8: a threshold that is not a finite number, or is below 0.0, counts as 0.
auto usableStep(const double minStepCents) -> double
{
	return std::isfinite(minStepCents) && minStepCents >= 0.0 ? minStepCents : 0.0;
}

//! Rule 2: an entry can be a point only if its time and its frequency are both
//! usable numbers. Its confidence is never read.
auto isUsable(const PitchEntry& entry) -> bool
{
	if (!std::isfinite(entry.time) || !entry.frequency.has_value())
	{
		return false;
	}
	return std::isfinite(entry.frequency.value()) && entry.frequency.value() > 0.0;
}

//! The frequency of `key`, rule 5's reference for that note.
auto hzOfKey(const int key) -> double
{
	return a4Hz * std::pow(2.0, (static_cast<double>(key) - a4Key) / keysPerOctave);
}

//! Rules 5 and 6: the offset of `hz` from `key` in cents, clamped so that the
//! result is a finite number inside [-1200, 1200] - an offset that overflowed
//! to infinity lands on exactly the bound.
auto centsOffKey(const double hz, const int key) -> double
{
	const double raw = centsPerOctave * std::log2(hz / hzOfKey(key));
	if (raw >= centsPerOctave)
	{
		return centsPerOctave;
	}
	if (raw <= -centsPerOctave)
	{
		return -centsPerOctave;
	}
	return raw;
}

} // namespace

auto pitchBendCurves(const PitchTrack& track, const std::vector<MidiFileNote>& notes,
	double minStepCents) -> std::vector<std::vector<PitchBendPoint>>
{
	// Rule 1: one curve per note, in the notes' own order, whatever they hold.
	auto curves = std::vector<std::vector<PitchBendPoint>>(notes.size());
	const double step = usableStep(minStepCents);

	for (std::size_t i = 0; i < notes.size(); ++i)
	{
		const auto& note = notes[i];
		auto& curve = curves[i];

		// Rule 2: a note whose start or length is not a finite number has no
		// inside at all, and rule 9 gives it an empty curve - as does a length of
		// 0 or less, whose inside is empty anyway.
		if (!std::isfinite(note.start) || !std::isfinite(note.length))
		{
			continue;
		}
		const double end = note.start + note.length;

		// Rules 2, 3 and 7: `pitch` walked in the order it holds - never a number
		// read off track.entries - keeping a point whenever the pitch moved by the
		// threshold against the last point kept.
		auto lastPointCents = 0.0;
		auto lastTime = 0.0;
		auto lastCents = 0.0;
		auto lastEntryIsPoint = false;

		for (const auto& entry : track.pitch)
		{
			if (!isUsable(entry))
			{
				continue;
			}
			const double time = entry.time;
			if (time < note.start || time >= end)
			{
				continue;
			}

			// Rule 6, then rules 7 a and b.
			const double cents = centsOffKey(entry.frequency.value(), note.key);
			lastTime = time - note.start;
			lastCents = cents;

			if (curve.empty() || std::fabs(cents - lastPointCents) >= step)
			{
				curve.push_back(PitchBendPoint{lastTime, cents});
				lastPointCents = cents;
				lastEntryIsPoint = true;
			}
			else
			{
				lastEntryIsPoint = false;
			}
		}

		// Rule 7 c: the curve ends on the note's last qualifying entry, which
		// takes the last point's place when it did not earn a point of its own.
		if (!curve.empty() && !lastEntryIsPoint)
		{
			curve.back() = PitchBendPoint{lastTime, lastCents};
		}
	}

	return curves;
}

} // namespace lmms
