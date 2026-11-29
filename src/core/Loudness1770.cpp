/*
 * Loudness1770.cpp - integrated loudness (LUFS) per ITU-R BS.1770-4 and sample
 *                    peak in dBFS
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

#include "Loudness1770.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

namespace {

using lmms::f_cnt_t;
using lmms::sample_t;

// One biquad as y[n] = b0*x[n] + b1*x[n-1] + b2*x[n-2] - a1*y[n-1] - a2*y[n-2]
// (Direct Form I; a1 and a2 are the denominator coefficients with their signs
// as in this equation).
struct Biquad
{
	double b0;
	double b1;
	double b2;
	double a1;
	double a2;
};

// The K-weighting curve of one supported rate: the +4 dB high shelf at
// ~1682 Hz followed by the ~38 Hz high-pass, in that order, as two biquads.
// These coefficients are the house definition - both rates come from the same
// analogue design, re-warped per rate by the bilinear transform - and are what
// the reference values were produced with. Third-party tables differ by up to
// 0.4 LU at 44.1 kHz, so these exact numbers are used and no others.
struct KWeighting
{
	Biquad shelf;
	Biquad highPass;
};

KWeighting kWeightingFor(int sampleRate)
{
	if (sampleRate == 48000)
	{
		return KWeighting{
			{1.53459724974977, -2.69280222383724, 1.19968539563715,
				-1.69180829701742, 0.733288718567105},
			{1.0, -2.0, 1.0, -1.990047456620287, 0.990072250366686}};
	}
	// 44100 - the only other supported rate.
	return KWeighting{
		{1.53034265175618, -2.65260806740672, 1.17074236865423,
			-1.66515082358286, 0.713627776586552},
		{1.0, -2.0, 1.0, -1.9891696798867, 0.989199039906759}};
}

// The recent samples and results of one biquad; zero at the start of every call.
struct BiquadState
{
	double x1 = 0.0;
	double x2 = 0.0;
	double y1 = 0.0;
	double y2 = 0.0;
};

double runBiquad(const Biquad& biquad, BiquadState& state, double x)
{
	const double y = biquad.b0 * x + biquad.b1 * state.x1 + biquad.b2 * state.x2
		- biquad.a1 * state.y1 - biquad.a2 * state.y2;
	state.x2 = state.x1;
	state.x1 = x;
	state.y2 = state.y1;
	state.y1 = y;
	return y;
}

// Loudness of a mean K-weighted power z: the BS.1770-4 block loudness.
// z <= 0 is silence: negative infinity, so it fails every gate.
double loudnessOf(double z)
{
	return z > 0.0 ? -0.691 + 10.0 * std::log10(z) : -std::numeric_limits<double>::infinity();
}

} // namespace

namespace lmms {

auto measureLoudness(const sample_t* interleaved, f_cnt_t frames,
	int channels, int sampleRate) -> LoudnessLevels
{
	auto levels = LoudnessLevels{};
	levels.sampleRate = sampleRate;
	levels.channels = channels;
	levels.frames = frames;
	levels.duration = sampleRate > 0
		? static_cast<double>(frames) / static_cast<double>(sampleRate)
		: 0.0;

	// Anything but 1 or 2 channels at 44100 or 48000 Hz, a null buffer and zero
	// frames are refused without measuring at all - both optionals stay empty;
	// the four plain fields above echo the request anyway.
	if (interleaved == nullptr || frames == 0 || channels < 1 || channels > 2
		|| (sampleRate != 44100 && sampleRate != 48000))
	{
		return levels;
	}

	const KWeighting weighting = kWeightingFor(sampleRate);
	// Every channel gets its own filter state; nothing survives the call.
	std::vector<BiquadState> shelfState(channels);
	std::vector<BiquadState> highPassState(channels);

	// Gating blocks: 400 ms long, advancing every 100 ms (75 % overlap).
	const auto length = static_cast<f_cnt_t>(4 * sampleRate + 5) / 10;
	const auto step = static_cast<f_cnt_t>(sampleRate + 5) / 10;

	// One pass over the buffer: K-weight every channel and collect the per-frame
	// power and the peak of the unfiltered input.
	std::vector<double> powerPerFrame(frames);
	double peak = 0.0;
	for (f_cnt_t frame = 0; frame < frames; ++frame)
	{
		double power = 0.0;
		for (int channel = 0; channel < channels; ++channel)
		{
			auto sample = static_cast<double>(interleaved[frame * channels + channel]);
			if (!std::isfinite(sample))
			{
				// A NaN or Inf sample counts as 0.0, for the filters and for
				// the peak alike.
				sample = 0.0;
			}
			peak = std::max(peak, std::fabs(sample));
			const double weighted = runBiquad(weighting.highPass, highPassState[channel],
				runBiquad(weighting.shelf, shelfState[channel], sample));
			// Every channel counts with weight 1.0: stereo sums power, it is
			// not averaged.
			power += weighted * weighted;
		}
		powerPerFrame[frame] = power;
	}

	// Mean K-weighted power of every block lying completely inside the buffer.
	const f_cnt_t blockCount = frames >= length ? (frames - length) / step + 1 : 0;
	std::vector<double> blockPowers;
	blockPowers.reserve(blockCount);
	for (f_cnt_t block = 0; block < blockCount; ++block)
	{
		const f_cnt_t start = block * step;
		double sum = 0.0;
		for (f_cnt_t frame = start; frame < start + length; ++frame)
		{
			sum += powerPerFrame[frame];
		}
		blockPowers.push_back(sum / static_cast<double>(length));
	}

	// Absolute gate: keep the blocks strictly above -70 LUFS.
	std::vector<double> gated;
	gated.reserve(blockPowers.size());
	for (double z : blockPowers)
	{
		if (loudnessOf(z) > -70.0)
		{
			gated.push_back(z);
		}
	}

	// Relative gate: G is 10 LU below the loudness of the mean of the
	// absolute-gated blocks only, and it selects from that same set - a block
	// the absolute gate rejected can never come back.
	if (!gated.empty())
	{
		const double ungatedMean = std::accumulate(gated.begin(), gated.end(), 0.0)
			/ static_cast<double>(gated.size());
		const double threshold = loudnessOf(ungatedMean) - 10.0;
		double sum = 0.0;
		f_cnt_t kept = 0;
		for (double z : gated)
		{
			if (loudnessOf(z) > threshold)
			{
				sum += z;
				++kept;
			}
		}
		if (kept > 0)
		{
			levels.integratedLufs = loudnessOf(sum / static_cast<double>(kept));
		}
	}

	// Sample peak of the input before K-weighting, over all channels; empty
	// exactly when the loudest sample is 0. Reported even without a loudness.
	if (peak > 0.0)
	{
		levels.samplePeakDbFs = 20.0 * std::log10(peak);
	}

	return levels;
}

} // namespace lmms
