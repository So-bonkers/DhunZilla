/*
 * NotesFromPitchTrack.cpp - the notes of a pitch track as a plain list of
 *                           notes in seconds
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

#include "NotesFromPitchTrack.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace lmms {

namespace {

// WP-1039's hop: entry m covers buffer frames m * 512 ... m * 512 + 2047 and
// reports the centre of that frame, so consecutive entries are 512 frames -
// 512 / sampleRate seconds - apart and every entry stands for a whole hop of
// audio around its own centre.
constexpr double hopFrames = 512.0;

// The cents and key relations, the latter the same one
// NotePlayHandle::updateFrequency() uses for an untransposed track.
constexpr double centsPerOctave = 1200.0;
constexpr double keysPerOctave = 12.0;
constexpr double a4Key = 69.0;
constexpr double a4Hz = 440.0;

// The MIDI key range addNoteTrack() accepts.
constexpr int lowestKey = 0;
constexpr int highestKey = 127;

//! Rule 11: a rule parameter that is not a finite number above 0 counts as 0.
auto usableRule(const double value) -> double
{
	return std::isfinite(value) && value > 0.0 ? value : 0.0;
}

//! Rule 3: an entry can be part of a note only if its time and its frequency
//! are both usable numbers.
auto isJudged(const PitchEntry& entry) -> bool
{
	if (!std::isfinite(entry.time) || !entry.frequency.has_value())
	{
		return false;
	}
	return std::isfinite(entry.frequency.value()) && entry.frequency.value() > 0.0;
}

//! The distance between two frequencies in cents, by size and not by sign.
auto centsBetween(const double one, const double other) -> double
{
	return std::fabs(centsPerOctave * std::log2(one / other));
}

//! The middle value of `values`: index (size - 1) / 2 of the values sorted
//! ascending, which is the lower of the two middle values of an even count.
auto medianOf(std::vector<double>& values) -> double
{
	std::sort(values.begin(), values.end());
	return values[(values.size() - 1) / 2];
}

//! Rule 7: the median hertz clamped to the MIDI range first and rounded to the
//! nearest whole key then, so the result is always inside 0..127.
auto keyForHz(const double hz) -> int
{
	const double key = a4Key + keysPerOctave * std::log2(hz / a4Hz);
	const double inRange = std::clamp(key, static_cast<double>(lowestKey),
		static_cast<double>(highestKey));
	return static_cast<int>(std::llround(inRange));
}

//! Rule 8: a confidence as a level addNoteTrack() takes.
auto usableConfidence(const double confidence) -> double
{
	if (!std::isfinite(confidence))
	{
		return 0.0;
	}
	return std::clamp(confidence, 0.0, 1.0);
}

} // namespace

auto notesFromPitchTrack(const PitchTrack& track, double centsJump,
	double maxGapSeconds, double minNoteSeconds) -> std::vector<MidiFileNote>
{
	// Rule 1: the only refusals. Rule 2: nothing is ever counted off
	// track.entries - the entries are the ones pitch holds.
	if (track.sampleRate <= 0 || track.pitch.empty())
	{
		return {};
	}

	const double spacing = hopFrames / static_cast<double>(track.sampleRate);
	const double jump = usableRule(centsJump);
	const double maxGap = usableRule(maxGapSeconds);
	const double minNote = usableRule(minNoteSeconds);

	auto notes = std::vector<MidiFileNote>();

	// The note being built: its judged entries' hertz and confidences and the
	// times of its first and last judged entry.
	auto hertz = std::vector<double>();
	auto confidences = std::vector<double>();
	double firstTime = 0.0;
	double lastTime = 0.0;
	// The pitch of the judged entry before this one, across any gap that was
	// bridged, and how many pitchless entries that note has run into so far.
	double previousHz = 0.0;
	std::size_t pitchlessEntries = 0;

	auto closeNote = [&]()
	{
		if (hertz.empty())
		{
			return;
		}
		// Rule 4: a whole hop around the centres of the run, half of it before
		// the first and half past the last.
		const double start = std::max(0.0, firstTime - spacing / 2.0);
		double length = (lastTime - firstTime) + spacing;
		if (!(length > 0.0))
		{
			// Only a track whose entry times go backwards can get here; rule 9
			// still promises a length above 0, so such a run keeps its one hop.
			length = spacing;
		}
		// Rule 6: compared against the length rule 4 produced, exact value kept.
		if (length >= minNote)
		{
			notes.push_back(MidiFileNote{start, length, keyForHz(medianOf(hertz)),
				medianOf(confidences), 0});
		}
		hertz.clear();
		confidences.clear();
	};

	for (const auto& entry : track.pitch)
	{
		if (!isJudged(entry))
		{
			// Rule 3: like an unvoiced frame. It ends nothing on its own - the
			// run of them is weighed against maxGap at the next judged entry.
			if (!hertz.empty())
			{
				++pitchlessEntries;
			}
			continue;
		}

		const double hz = entry.frequency.value();
		// Rule 5: the pitch was gone for too long, or moved too far in one step.
		// Both comparisons are strictly greater.
		const bool tooLongWithoutPitch = pitchlessEntries > 0
			&& static_cast<double>(pitchlessEntries) * spacing > maxGap;
		const bool movedTooFar = !hertz.empty() && centsBetween(hz, previousHz) > jump;
		if (tooLongWithoutPitch || movedTooFar)
		{
			closeNote();
		}

		if (hertz.empty())
		{
			firstTime = entry.time;
		}
		lastTime = entry.time;
		hertz.push_back(hz);
		confidences.push_back(usableConfidence(entry.confidence));
		previousHz = hz;
		pitchlessEntries = 0;
	}

	closeNote();
	return notes;
}

} // namespace lmms
