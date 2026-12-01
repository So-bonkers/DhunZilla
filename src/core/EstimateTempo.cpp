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

	// The normalized autocorrelation of the envelope over the lag range, and one
	// hop below its fast end: the peak test below has to compare the fast range
	// end against the correlation beyond the range, because the correlation of a
	// real mix falls off from the first hop of the range - neighbouring envelope
	// windows look alike through the macro shape of the song, and that similarity
	// decays as the lag grows - and without a value to the left of `minLag` the
	// last point of that falling slope counts as a peak there. The clamp keeps the
	// loop from asking for lag 0; it is only reachable for a sample rate below
	// about 854 Hz, where `minLag` is 1 itself, and it changes no answer there.
	// Every lag is normalized by the energies of the two stretches that actually
	// overlap at it, which is what makes the values comparable across lags, and
	// clamping at 0 keeps an aperiodic buffer at 0 instead of a negative number.
	const auto correlationStart = std::max<std::size_t>(1, minLag - 1);
	std::vector<double> correlation(maxLag + 1, 0.0);
	for (std::size_t lag = correlationStart; lag <= maxLag; ++lag)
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

	// The octave band: a half- or double-tempo read of a beat has a clearly weaker
	// peak than the true period. It is taken over the searched range only - the
	// value computed one hop below `minLag` is there for the peak test at the fast
	// range end and never raises the band.
	double highest = 0.0;
	for (std::size_t lag = minLag; lag <= maxLag; ++lag)
	{
		highest = std::max(highest, correlation[lag]);
	}
	const double band = OCTAVE_BAND * highest;

	// Which competing lag is the beat. A lag competes when it reaches the band and
	// is a local maximum; at a range end the neighbour the test needs lies outside
	// the range, and the two ends are treated deliberately asymmetrically: the fast
	// end has to survive the correlation computed one hop below it, so being the
	// last point of a falling slope is not being a peak there, while nothing beyond
	// `maxLag` is ever required - a true period a little longer than `maxLag` has
	// to be reported as the slow end of the range, and the answer never leaves
	// 60..200 BPM. `lag > correlationStart` says exactly that: it is false only
	// where no lag below this one was computed at all, which is the clamped start
	// at a sample rate so low that `minLag` is 1.
	//
	// Among the competitors the beat period is the one the comb supports, not the
	// one that happens to stick out highest: a real beat period is high in the
	// correlation at the period *and* at its whole multiples, while a peak that
	// only comes from a pattern repeating every two or three beats has nothing to
	// its own name at those multiples. Reading one value per candidate therefore
	// gives up on a true period that is weak in height but strong in support - a
	// 125 BPM song read as 166.172, a 130 BPM song as 187.006. Summing the
	// correlation at the whole multiples inside the range separates them. The
	// octave preference survives, because a shorter lag always counts at least its
	// own term plus every term the longer related lag counts, so scanning from the
	// shortest lag and replacing only on a strictly higher score keeps the shorter
	// lag on a tie. With no competitor at all - a buffer with no periodicity in the
	// range, or one whose correlation only falls across it - `minLag` stays the
	// answer, as before.
	std::size_t peak = minLag;
	double bestLevelScore = -1.0;
	for (std::size_t lag = minLag; lag <= maxLag; ++lag)
	{
		if (correlation[lag] < band)
		{
			continue;
		}
		if (lag > correlationStart && correlation[lag] < correlation[lag - 1])
		{
			continue;
		}
		if (lag < maxLag && correlation[lag] < correlation[lag + 1])
		{
			continue;
		}
		double score = 0.0;
		for (std::size_t multiple = 1; multiple <= 4 && multiple * lag <= maxLag; ++multiple)
		{
			score += correlation[multiple * lag];
		}
		if (score > bestLevelScore)
		{
			bestLevelScore = score;
			peak = lag;
		}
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

	// A metrical level is a pattern that returns, and the second repetition inside
	// the searched window is the evidence that it returns. `lag` is the refined
	// period of the chosen peak in hops - the same value the tempo above is computed
	// from - so `2 * lag` is the hop the level comes back at. When that lies beyond
	// `maxLag` the range correlated this level at exactly one lag: its single height
	// can still be the best the range has, because every level below ~120 BPM looks
	// like that from both sides - a song's genuinely slow tempo and a half-speed
	// read of a fast one are indistinguishable here, and WP-1037 measured how high
	// one such unconfirmed observation can stand (0.53, then 0.47 for the same song
	// on another render) - but nothing in the window shows it repeating, so it is one
	// observation and carries half the weight, the same half the octave band already
	// uses for levels that have to compete from below. `confidence` is the "more
	// likely right than wrong" number, and a single observation may not claim it. The
	// floor is what puts a period sitting off the hop grid on the right side: at
	// 48000 Hz the 120 BPM period is 93.75 hops, its repetition at 187.5 lies between
	// the last two measured hops, and the correlation at hop 187 (0.765 on the clean
	// 120 BPM click track) is that second observation.
	if (std::floor(2.0 * lag) > static_cast<double>(maxLag))
	{
		estimate.confidence *= 0.5;
	}

	return estimate;
}

} // namespace lmms
