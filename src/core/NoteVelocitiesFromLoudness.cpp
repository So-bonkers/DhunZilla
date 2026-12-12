/*
 * NoteVelocitiesFromLoudness.cpp - give every note of a list the velocity of
 *                                  its own loudness inside a stereo audio
 *                                  buffer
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

#include "NoteVelocitiesFromLoudness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {

using lmms::f_cnt_t;
using lmms::MidiFileNote;
using lmms::SampleFrame;

// The velocity scale, the same one MidiFileNote::velocity uses: 0.1 is the
// quietest a note can ever answer, 1.0 the loudest. Nothing here is quantised
// to a MIDI byte - these are plain doubles.
constexpr double quietestVelocity = 0.1;
constexpr double loudestVelocity = 1.0;
// 0 dBFS: the level of a full-scale sample, and the top of the dBFS range the
// measurement is mapped from. A range louder than that still answers the
// loudest velocity - nothing here normalises or turns anything down.
constexpr double fullScaleDbfs = 0.0;

// Rule 2: the frame a note's second lands on. The product is taken in double,
// clamped into the buffer first and only then rounded to the nearest whole
// frame (halves away from zero), which is what keeps a note that starts before
// the buffer, ends past it or whose product overflowed to infinity away from
// undefined behaviour. The result is a signed count: a note's end frame is
// compared with its start frame, and both may sit anywhere in a very long
// buffer.
auto frameAt(double seconds, int sampleRate, f_cnt_t frames) -> std::int64_t
{
	const auto product = seconds * static_cast<double>(sampleRate);
	const auto inside = std::clamp(product, 0.0, static_cast<double>(frames));
	return std::llround(inside);
}

// Rule 3: the loudness of [firstFrame, endFrame) as the unweighted root mean
// square of the mono mix. Every frame contributes (left + right) / 2 - the
// plain mix a listener hears, so two channels of opposite phase mix to silence
// - and the squares are summed in double. The caller has already established
// that the range is not empty.
auto monoMixRms(const SampleFrame* buffer, std::int64_t firstFrame, std::int64_t endFrame) -> double
{
	auto sumOfSquares = 0.0;

	for (auto frame = firstFrame; frame < endFrame; ++frame)
	{
		const auto& sample = buffer[static_cast<std::size_t>(frame)];
		const auto mono = (static_cast<double>(sample.left()) + static_cast<double>(sample.right())) / 2.0;
		sumOfSquares += mono * mono;
	}

	return std::sqrt(sumOfSquares / static_cast<double>(endFrame - firstFrame));
}

// Rule 4: dBFS to velocity, a straight line from the floor to full scale, kept
// inside the velocity scale at both ends.
auto velocityFor(double rms, double floorDbfs) -> double
{
	// Rule 5: digital silence has no level to report, and log10(0) is -Inf.
	if (rms <= 0.0)
	{
		return quietestVelocity;
	}

	const auto dbfs = 20.0 * std::log10(rms);
	// The floor is finite and below 0 by the time the call gets here, so the
	// divisor is a positive finite number.
	const auto velocity = quietestVelocity
		+ (loudestVelocity - quietestVelocity) * (dbfs - floorDbfs) / (fullScaleDbfs - floorDbfs);

	return std::clamp(velocity, quietestVelocity, loudestVelocity);
}

} // namespace

namespace lmms {

auto noteVelocitiesFromLoudness(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate, const std::vector<MidiFileNote>& notes, double floorDbfs)
	-> std::optional<std::vector<double>>
{
	// Rule 1: a call that cannot be answered at all is refused, and a refused
	// call changes nothing.
	if (buffer == nullptr || sampleRate <= 0 || !std::isfinite(floorDbfs) || floorDbfs >= fullScaleDbfs)
	{
		return std::nullopt;
	}

	// The whole buffer has to be sound before any note is measured: a NaN or an
	// infinite sample outside every note's range still refuses the call.
	for (f_cnt_t frame = 0; frame < frames; ++frame)
	{
		const auto& sample = buffer[frame];
		if (!std::isfinite(sample.left()) || !std::isfinite(sample.right()))
		{
			return std::nullopt;
		}
	}

	auto velocities = std::vector<double>();
	velocities.reserve(notes.size());

	for (const auto& note : notes)
	{
		// Rule 5: a note whose own seconds are not numbers has nothing to
		// measure, and answering does not read the buffer.
		if (!std::isfinite(note.start) || !std::isfinite(note.length))
		{
			velocities.push_back(quietestVelocity);
			continue;
		}

		const auto firstFrame = frameAt(note.start, sampleRate, frames);
		const auto endFrame = frameAt(note.start + note.length, sampleRate, frames);

		// Rule 5 again: an empty range - a length of 0 or less, a note wholly
		// outside the buffer, or a range shorter than half a frame.
		if (endFrame <= firstFrame)
		{
			velocities.push_back(quietestVelocity);
			continue;
		}

		// Rule 6: one value per note, in the order the list holds them, whether
		// or not the same frames were already measured for another note.
		velocities.push_back(velocityFor(monoMixRms(buffer, firstFrame, endFrame), floorDbfs));
	}

	return velocities;
}

} // namespace lmms
