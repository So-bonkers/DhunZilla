/*
 * EstimatePitchTrack.cpp - one pitch entry per hop of a stereo audio buffer,
 *                          from the cumulative mean normalized difference
 *                          function of its mono mix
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

#include "EstimatePitchTrack.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

using lmms::f_cnt_t;
using lmms::sample_t;
using lmms::SampleFrame;

// Analysis frame in frames, with a quarter-frame hop (4x overlap). 2048 and not
// EstimateKeyFromAudio's 8192 on purpose: a pitch track has to follow a note
// change, and at 44100 Hz 2048 frames are 46.5 ms while 8192 are 186 ms - three
// to four notes of a lead line. A period measurement does not need the
// frequency resolution that separating 110 Hz from 116.5 Hz in a spectrum does.
constexpr auto frameFrames = 2048;
constexpr auto hopFrames = 512;

// The longest lag the difference function is computed for: half a frame, so
// that every lag is summed over the same number of terms.
constexpr auto longestLag = frameFrames / 2;
constexpr auto differenceTerms = frameFrames / 2;

// A lag counts as a period only below this relative difference.
constexpr auto threshold = 0.15;

// The judged range in hertz, both edges included. Everything outside it is
// refused, never reported at the edge and never folded back into the range.
constexpr auto lowestJudgedHz = 50.0;
constexpr auto highestJudgedHz = 1000.0;


// A sample that is not finite counts as 0.0.
sample_t finiteOrZero(sample_t value)
{
	return std::isfinite(value) ? value : 0.0f;
}


// The shortest and the longest lag a period may be found at, in frames: 1000 Hz
// is the shortest period and 50 Hz the longest, so the shortest judged lag is
// ceil(sampleRate / 1000.0) and the longest min(longestLag,
// floor(sampleRate / 50.0)) - 45 through 882 at 44100 Hz, 48 through 960 at
// 48000 Hz. Capping at longestLag is what keeps the range inside the frame the
// difference function was computed over.
int shortestJudgedLag(int sampleRate)
{
	return static_cast<int>(std::ceil(static_cast<double>(sampleRate)
		/ highestJudgedHz));
}


int longestJudgedLag(int sampleRate)
{
	return static_cast<int>(std::min(static_cast<double>(longestLag),
		std::floor(static_cast<double>(sampleRate) / lowestJudgedHz)));
}

} // namespace


namespace lmms {

auto estimatePitchTrack(const SampleFrame* buffer, f_cnt_t frames, int sampleRate)
	-> std::optional<PitchTrack>
{
	// A refused request measures nothing and reports no entries at all, not a
	// track of unvoiced ones. Which of these tests fires first is not
	// observable.
	if (buffer == nullptr
		|| sampleRate <= 0
		|| frames < static_cast<f_cnt_t>(frameFrames))
	{
		return std::nullopt;
	}

	auto track = PitchTrack{};
	track.sampleRate = sampleRate;
	track.frames = frames;

	// Only frames lying completely inside the buffer count: entry m covers
	// exactly the frames m * hopFrames ... m * hopFrames + frameFrames - 1.
	// Nothing is ever zero-padded, clipped at the end of the buffer or slid
	// back so that it ends at the last sample, so the entry count is pure
	// geometry and an unvoiced frame still takes an entry.
	track.entries = (frames - static_cast<f_cnt_t>(frameFrames))
		/ static_cast<f_cnt_t>(hopFrames) + 1;

	const auto shortestLag = shortestJudgedLag(sampleRate);
	const auto longestLagInRange = longestJudgedLag(sampleRate);

	// The 2048 mono samples of the frame under analysis, and the cumulative
	// mean normalized difference function of the frame under analysis, both
	// reused from entry to entry: nothing here carries over from one frame to
	// the next, and every element is written before it is read.
	auto x = std::vector<double>(frameFrames);
	auto c = std::vector<double>(longestLag + 1);

	for (f_cnt_t entry = 0; entry < track.entries; ++entry)
	{
		auto& result = track.pitch.emplace_back();
		const auto start = entry * static_cast<f_cnt_t>(hopFrames);

		// The centre of the frame, not its first sample: the difference
		// function looks at the frame around here.
		result.time = static_cast<double>(start + frameFrames / 2)
			/ static_cast<double>(sampleRate);

		// The mono mix, averaged per channel sample in double before the
		// measurement - never the answer of each channel on its own. A
		// non-finite sample counts as 0.0 per channel, before that average.
		for (int n = 0; n < frameFrames; ++n)
		{
			const auto& frame = buffer[start + n];
			const auto left = finiteOrZero(frame.left());
			const auto right = finiteOrZero(frame.right());
			x[n] = (static_cast<double>(left) + static_cast<double>(right)) * 0.5;
		}

		// The difference function of the frame, normalised by the cumulative
		// mean of the differences of the shorter lags. Every lag is summed
		// over exactly differenceTerms terms: summing a long lag over the
		// shrinking rest of the frame would make a long period look more
		// alike for that alone.
		c[1] = 1.0;
		auto differenceSum = 0.0;
		for (int tau = 1; tau <= longestLag; ++tau)
		{
			auto difference = 0.0;
			for (int j = 0; j < differenceTerms; ++j)
			{
				const auto delta = x[j] - x[j + tau];
				difference += delta * delta;
			}

			// The mean of the differences of the lags before this one, which
			// is empty for tau 1. Where that mean is exactly 0 - digital
			// silence, a constant current - the frame repeats nothing, so it
			// reads as 1 rather than as a division by 0.
			if (tau > 1)
			{
				const auto mean = differenceSum / static_cast<double>(tau - 1);
				c[tau] = (mean == 0.0) ? 1.0 : difference / mean;
			}

			differenceSum += difference;
		}

		// Where the period is looked for: from lag 1 up, the first lag whose
		// relative difference falls below the threshold, then the dip it sits
		// in. Starting at lag 1 rather than at the judged range is what lets a
		// period outside the range be found and then refused.
		int lag = 1;
		while (lag <= longestLag && c[lag] >= threshold)
		{
			++lag;
		}
		if (lag > longestLag)
		{
			continue;
		}

		while (lag < longestLag && c[lag + 1] < c[lag])
		{
			++lag;
		}
		if (lag == longestLag)
		{
			// Still falling at the last lag the difference function reaches:
			// the minimum lies beyond the frame, so the period is not in it.
			continue;
		}

		// A period outside the judged range is refused as it is - not reported
		// as the nearest edge of the range, not wrapped or folded into it.
		if (lag < shortestLag || lag > longestLagInRange)
		{
			continue;
		}

		// Parabolic interpolation, and only strictly inside the judged range:
		// at an edge of the range there is no dip to refine, so 50 Hz and
		// 1000 Hz answer exactly at the edge lag.
		auto period = static_cast<double>(lag);
		if (lag > shortestLag && lag < longestLagInRange)
		{
			const auto before = c[lag - 1];
			const auto at = c[lag];
			const auto after = c[lag + 1];
			const auto curvature = 2.0 * (before - 2.0 * at + after);
			if (curvature != 0.0)
			{
				const auto shift = (before - after) / curvature;
				if (std::isfinite(shift) && std::abs(shift) <= 1.0)
				{
					period = static_cast<double>(lag) + shift;
				}
			}
		}
		period = std::clamp(period, static_cast<double>(shortestLag),
			static_cast<double>(longestLagInRange));

		// The confidence is of the located dip, not of the interpolated period.
		result.frequency = static_cast<double>(sampleRate) / period;
		result.confidence = std::clamp(1.0 - c[lag], 0.0, 1.0);
	}

	return track;
}

} // namespace lmms
