/*
 * AudioAnalysis.cpp - peak, RMS, DC offset, clipping and silence statistics of
 *                     audio, per channel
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

#include "AudioAnalysis.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "SampleDecoder.h"
#include "SampleFrame.h"

namespace {

using lmms::sample_t;

// True if `sample` counts as silent at `silenceThreshold`. Compared in double:
// the threshold is never narrowed to float, so the sample 0.9f is silent at the
// threshold 0.9 - double(0.9f) is below it.
bool silent(sample_t sample, double silenceThreshold)
{
	return std::fabs(static_cast<double>(sample)) < silenceThreshold;
}

// True if `sample` counts as clipped: at least 1.0 in magnitude, so a sample of
// exactly 1.0 counts and 0.999999 does not.
bool clipped(sample_t sample)
{
	return std::fabs(static_cast<double>(sample)) >= 1.0;
}

} // namespace

namespace lmms {

AudioLevels analyzeSamples(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate, double silenceThreshold)
{
	auto levels = AudioLevels{};
	levels.sampleRate = sampleRate;
	levels.frames = frames;
	levels.duration = sampleRate > 0
		? static_cast<double>(frames) / static_cast<double>(sampleRate)
		: 0.0;

	// Zero frames is not an error: every field stays at its default of 0. The
	// caller may pass a null buffer here, so it must not be read.
	if (frames == 0)
	{
		return levels;
	}

	for (ch_cnt_t channel = 0; channel < DEFAULT_CHANNELS; ++channel)
	{
		auto& out = levels.channels[channel];

		// Every sample is widened to double before any arithmetic, including
		// the squaring: accumulating in float loses the exact answer over long
		// buffers, and squaring in float loses it even on a constant signal.
		double sum = 0.0;
		double sumOfSquares = 0.0;
		f_cnt_t run = 0;

		for (f_cnt_t frame = 0; frame < frames; ++frame)
		{
			const double sample = buffer[frame][channel];

			out.peak = std::max(out.peak, std::fabs(sample));
			sum += sample;
			sumOfSquares += sample * sample;

			if (clipped(buffer[frame][channel]))
			{
				++out.clippedSamples;
				++run;
				// The maximum is taken at every clipped sample, so a run that
				// ends at the last frame is counted and a shorter run coming
				// later cannot replace a longer one.
				out.longestClippedRun = std::max(out.longestClippedRun, run);
			}
			else
			{
				run = 0;
			}
		}

		const auto count = static_cast<double>(frames);
		out.rms = std::sqrt(sumOfSquares / count);
		out.dcOffset = sum / count;

		// Both ends count on their own, from their own end inwards, and stop at
		// the first sample that is not silent - so they can overlap and, for a
		// channel that is silent throughout, both reach `frames`.
		for (f_cnt_t frame = 0; frame < frames && silent(buffer[frame][channel], silenceThreshold); ++frame)
		{
			++out.leadingSilentFrames;
		}
		for (f_cnt_t frame = frames; frame > 0 && silent(buffer[frame - 1][channel], silenceThreshold); --frame)
		{
			++out.trailingSilentFrames;
		}
	}

	return levels;
}

std::optional<AudioLevels> analyzeSampleFile(const QString& filePath,
	double silenceThreshold)
{
	const auto decoded = SampleDecoder::decode(filePath);
	if (!decoded)
	{
		return std::nullopt;
	}

	// A successful decode with no frames analyzes as all zeros, like any other
	// zero-frame buffer.
	return analyzeSamples(decoded->data.data(), static_cast<f_cnt_t>(decoded->data.size()),
		decoded->sampleRate, silenceThreshold);
}

} // namespace lmms
