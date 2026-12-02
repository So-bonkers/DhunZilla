/*
 * EstimateTempo.cpp - BPM and the first beat of an audio buffer from an
 *                     onset-strength envelope, without the engine, a clip or a GUI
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

#include "EstimateTempo.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <optional>
#include <vector>

#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_constants.h"
#include "lmms_export.h"

namespace {

using lmms::f_cnt_t;
using lmms::sample_t;
using lmms::SampleFrame;

// The analysis window, in frames: one envelope sample per window.
constexpr int FRAME_SIZE = 512;
// How far the window advances between two envelope samples.
constexpr int HOP_SIZE = 256;
// The tempo range the search is restricted to.
constexpr double BPM_MIN = 60.0;
constexpr double BPM_MAX = 200.0;
// Width of the centred moving average of the onset envelope.
constexpr int SMOOTH_WIDTH = 3;
// A peak competes for the tempo at >= half the highest peak.
constexpr double OCTAVE_BAND = 0.5;
// Half-width, in frames, of the energy window a beat collects.
constexpr int BEAT_WINDOW = 256;

} // namespace

namespace lmms {

std::optional<TempoEstimate> estimateTempo(const SampleFrame* buffer,
	f_cnt_t frames, int sampleRate)
{
	// A sample rate of 0 or less says nothing about the buffer, and nothing of
	// `buffer` is read on the way out.
	if (sampleRate <= 0)
	{
		return std::nullopt;
	}

	const double rate = static_cast<double>(sampleRate);
	const double hop = static_cast<double>(HOP_SIZE);

	// The tempo range as a range of envelope lags, in hops. Rounding outwards -
	// up for the short lag, down for the long one - keeps every lag of the range
	// inside [BPM_MIN, BPM_MAX]: 52..172 at 44100 Hz, 57..187 at 48000 Hz.
	const auto minLag = static_cast<std::size_t>(
		std::ceil(60.0 * rate / (BPM_MAX * hop)));
	const auto maxLag = static_cast<std::size_t>(
		std::floor(60.0 * rate / (BPM_MIN * hop)));

	// A sample rate that low leaves nothing to search - 200 Hz gives 1..0.
	if (maxLag < minLag)
	{
		return std::nullopt;
	}

	// How many whole analysis windows fit in the buffer.
	const auto windowCount = static_cast<std::size_t>(
		frames >= static_cast<f_cnt_t>(FRAME_SIZE)
			? (frames - static_cast<f_cnt_t>(FRAME_SIZE)) / static_cast<f_cnt_t>(HOP_SIZE) + 1
			: 0);

	// The buffer has to show the slowest tempo of the range twice: 88320 frames
	// at 44100 Hz, 96000 at 48000 Hz. `windowCount` is at least 2 here, so the
	// autocorrelation of every lag of the range has a stretch of both sides.
	if (windowCount < 2 * maxLag)
	{
		return std::nullopt;
	}

	std::vector<double> envelope(windowCount, 0.0);

	// The energy of every window: both channels, every sample widened to double
	// before squaring and the sum kept in double - float loses the ordering of
	// the differences the next step takes over a long buffer.
	for (std::size_t window = 0; window < windowCount; ++window)
	{
		const auto first = window * static_cast<std::size_t>(HOP_SIZE);
		double energy = 0.0;
		for (std::size_t frame = first; frame < first + static_cast<std::size_t>(FRAME_SIZE); ++frame)
		{
			const double left = buffer[frame][0];
			const double right = buffer[frame][1];
			energy += left * left + right * right;
		}
		envelope[window] = energy;
	}

	// Onset strength, in place: the envelope only rises at an onset, and falling
	// energy counts as nothing. `previousEnergy` carries the energy of the window
	// before, which this step overwrites on the way.
	double previousEnergy = envelope[0];
	envelope[0] = 0.0;
	for (std::size_t window = 1; window < windowCount; ++window)
	{
		const double energy = envelope[window];
		envelope[window] = std::max(0.0, energy - previousEnergy);
		previousEnergy = energy;
	}

	// The centred moving average, over the steps that exist at both ends: an edge
	// step averages its two steps, never mirrors, skips or pads.
	std::vector<double> smoothed(windowCount, 0.0);
	const auto halfWidth = static_cast<std::size_t>(SMOOTH_WIDTH / 2);
	for (std::size_t window = 0; window < windowCount; ++window)
	{
		const auto low = window >= halfWidth ? window - halfWidth : std::size_t{0};
		const auto high = std::min(windowCount - 1, window + halfWidth);
		double sum = 0.0;
		for (std::size_t step = low; step <= high; ++step)
		{
			sum += envelope[step];
		}
		smoothed[window] = sum / static_cast<double>(high - low + 1);
	}
	envelope.swap(smoothed);

	// Mean removal, in place. Without a mean of 0 the autocorrelation of the next
	// step sits high for every lag. This is the silence case and the constant
	// signal case alike: a buffer of 0.5 everywhere has energy, but nothing that
	// varies, and then there is no tempo to find.
	const double mean = std::accumulate(envelope.begin(), envelope.end(), 0.0)
		/ static_cast<double>(windowCount);
	double variationEnergy = 0.0;
	for (double& value : envelope)
	{
		value -= mean;
		variationEnergy += value * value;
	}
	if (variationEnergy == 0.0)
	{
		return std::nullopt;
	}

	// The normalized autocorrelation of the envelope over the lag range. Every
	// lag is normalized by the energies of the two stretches that actually
	// overlap at it, which is what makes the values comparable across lags, and
	// clamping at 0 keeps an aperiodic buffer at 0 instead of a negative number.
	std::vector<double> correlation(maxLag + 1, 0.0);
	for (std::size_t lag = minLag; lag <= maxLag; ++lag)
	{
		double products = 0.0;
		double firstEnergy = 0.0;
		double secondEnergy = 0.0;
		for (std::size_t index = 0; index + lag < windowCount; ++index)
		{
			const double first = envelope[index];
			const double second = envelope[index + lag];
			products += first * second;
			firstEnergy += first * first;
			secondEnergy += second * second;
		}
		// One of the two stretches without energy leaves the value undefined;
		// after the mean removal above this hardly ever happens.
		correlation[lag] = (firstEnergy > 0.0 && secondEnergy > 0.0)
			? std::max(0.0, products / std::sqrt(firstEnergy * secondEnergy))
			: 0.0;
	}

	// The octave rule: a half- or double-tempo read of a beat has a clearly
	// weaker peak than the true period, and the true period is the shortest lag
	// among the peaks that compete. Reading the largest value instead takes
	// impulse clicks at 160 and 180 BPM as their half.
	double highest = 0.0;
	for (std::size_t lag = minLag; lag <= maxLag; ++lag)
	{
		highest = std::max(highest, correlation[lag]);
	}
	const double band = OCTAVE_BAND * highest;

	// Such a lag always exists: the lag of the largest value is a local maximum
	// and reaches the band, and with `highest` 0 the first lag of the range does.
	// Outside the range there is no neighbour to compare with at the two ends.
	std::size_t peak = minLag;
	for (std::size_t lag = minLag; lag <= maxLag; ++lag)
	{
		if (correlation[lag] < band)
		{
			continue;
		}
		if (lag > minLag && correlation[lag] < correlation[lag - 1])
		{
			continue;
		}
		if (lag < maxLag && correlation[lag] < correlation[lag + 1])
		{
			continue;
		}
		peak = lag;
		break;
	}

	// Parabolic peak refinement. At a range end one of the two neighbours the fit
	// needs is outside the search, so the integer lag stands there; inside the
	// range the fit moves the answer off the lag grid, up to 1.43 BPM on the
	// fixtures of the tests. For a local maximum |delta| <= 1 always holds, so no
	// clamping is needed and the refined tempo stays inside the range.
	double lag = static_cast<double>(peak);
	if (peak > minLag && peak < maxLag)
	{
		const double curvature = correlation[peak - 1] - 2.0 * correlation[peak]
			+ correlation[peak + 1];
		if (curvature != 0.0)
		{
			lag += 0.5 * (correlation[peak - 1] - correlation[peak + 1]) / curvature;
		}
	}

	TempoEstimate estimate;
	estimate.bpm = 60.0 * rate / (lag * hop);

	// The first beat: the phase of the refined period that carries the most
	// energy, with every beat collecting the frames around it. The prefix sums are
	// over the whole buffer - finer than the analysis windows, because the answer
	// is a frame index.
	const auto frameCount = static_cast<std::size_t>(frames);
	std::vector<double> frameEnergyPrefix(frameCount + 1, 0.0);
	for (std::size_t frame = 0; frame < frameCount; ++frame)
	{
		const double left = buffer[frame][0];
		const double right = buffer[frame][1];
		frameEnergyPrefix[frame + 1] = frameEnergyPrefix[frame] + left * left + right * right;
	}

	const auto period = static_cast<std::size_t>(
		std::max<std::int64_t>(1, std::llround(lag * hop)));
	const auto beatWindow = static_cast<std::size_t>(BEAT_WINDOW);

	// Every phase scores the energy of all of its beats together, so a phase that
	// misses one click cannot win over one that hits them all. A tie keeps the
	// earlier phase, which is why the comparison is strictly greater.
	double bestScore = -1.0;
	std::size_t firstBeatFrame = 0;
	for (std::size_t phase = 0; phase < period; ++phase)
	{
		double score = 0.0;
		for (std::size_t position = phase; position < frameCount; position += period)
		{
			const auto low = position >= beatWindow ? position - beatWindow : std::size_t{0};
			const auto high = std::min(frameCount, position + 1 + beatWindow);
			score += frameEnergyPrefix[high] - frameEnergyPrefix[low];
		}
		if (score > bestScore)
		{
			bestScore = score;
			firstBeatFrame = phase;
		}
	}
	estimate.firstBeatFrame = static_cast<f_cnt_t>(firstBeatFrame);

	// The height of the chosen peak: at most 1 by Cauchy-Schwarz, and the cap is
	// there because rounding can land a hair above it.
	estimate.confidence = std::min(1.0, correlation[peak]);

	return estimate;
}

} // namespace lmms
