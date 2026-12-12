/*
 * ReduceNoise.cpp - take hiss, hum and room noise out of a stereo audio
 *                   buffer by spectral subtraction, the noise floor measured
 *                   from the buffer's own quietest windows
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

#include "ReduceNoise.h"

#include <fftw3.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace {

using lmms::f_cnt_t;
using lmms::SampleFrame;

// Analysis and synthesis geometry: a window of 2048 frames, the next window 512
// frames later, so every frame of the buffer lies under exactly four windows.
// One bin is `sampleRate / 2048` Hz wide at whatever rate the caller's buffer
// has - 5.38 Hz at 44100 Hz, 5.66 Hz at 48000 Hz - and nothing below is
// measured in hertz, so the result never depends on the caller's rate.
constexpr auto windowFrames = 2048;
constexpr auto hopFrames = 512;
// Bins of a real transform of windowFrames samples: DC through Nyquist.
constexpr auto binCount = windowFrames / 2 + 1;

// The buffer is treated as if windowFrames - hopFrames zero frames came before
// it and as many zeros as needed after it: window m covers the buffer frames
// `m * hopFrames - leadFrames` through `m * hopFrames - leadFrames +
// windowFrames - 1`, frames outside the buffer counting as 0.0. That is the
// geometry in which every buffer frame is covered by exactly windowsPerFrame
// windows, the first window of the buffer starting leadFrames before its first
// frame instead of clipping the leading windows short.
constexpr auto leadFrames = windowFrames - hopFrames;
constexpr auto windowsPerFrame = windowFrames / hopFrames;
// The first window that lies completely inside the buffer: its start, buffer
// frame 0, is `m * hopFrames - leadFrames`, so m is leadFrames / hopFrames.
constexpr auto firstFullWindow = leadFrames / hopFrames;

// The floor of the bins below this one is the quietest windows' own power in
// that bin, with no median around it: room, street-traffic and engine noise
// puts most of its energy in the lowest bins, where a median over the
// surrounding bins takes nearly all of its values from the much quieter bins
// above and so measures the floor far too low - a loud low bin then reads as
// "8 times above the floor" and passes untouched. From this bin up the median
// is what keeps a steady tone from counting as noise. Only the centre bin
// decides which of the two rules applies, so the window of the first medianed
// bin still reaches down into the un-medianed ones.
constexpr auto medianFromBin = 16;
constexpr auto medianHalfWidth = 8;
// The over-subtraction factor: the floor stands for the louder moments of a
// swelling noise (traffic, a cafe) rather than for its quietest tenth.
constexpr auto floorFactor = 6.0;

// The gain curve: a bin at most this many times (3 dB) above the floor is
// attenuated by the whole amountDb, a bin at least twice that again (9 dB)
// above it passes with gain 1, in between the attenuation shrinks linearly with
// log2 of the ratio.
constexpr auto fullAttenuationRatio = 2.0;
constexpr auto log2Span = 2.0;
// The frequency smoothing of rule 8: a bin is lifted to the mean of itself and
// its two neighbours, never lowered below its own raw gain.
constexpr auto neighbourWeight = 0.25;
constexpr auto ownWeight = 0.5;
// The time smoothing: the gain may fall to this much of the previous window's,
// per hop, and never faster - a release, so the floor cannot chatter.
constexpr auto releasePerHop = 0.5;


// w[n] = sqrt(0.5 - 0.5 * cos(2 * pi * n / windowFrames)): the square root of
// the periodic Hann window, used for analysis and for synthesis alike. Squared
// back into the plain periodic Hann, the four overlapping windows of one frame
// add up to exactly 2.0, which is where the synthesis' 0.5 comes from.
auto windowFunction() -> std::vector<double>
{
	auto w = std::vector<double>(static_cast<size_t>(windowFrames));
	for (int n = 0; n < windowFrames; ++n)
	{
		w[static_cast<size_t>(n)] = std::sqrt(0.5 - 0.5 * std::cos(
			2.0 * std::numbers::pi * static_cast<double>(n)
			/ static_cast<double>(windowFrames)));
	}
	return w;
}


// The power of one bin of a window's spectrum, in double from the float bins.
auto binPower(const fftwf_complex& bin) -> double
{
	const auto re = static_cast<double>(bin[0]);
	const auto im = static_cast<double>(bin[1]);
	return re * re + im * im;
}


// The noise floor power of every bin of one channel from `quietMean`, the mean
// power of that bin over the channel's quietest full windows: the mean itself
// for the lowest bins, the median over the surrounding bins from
// `medianFromBin` up, and every one of them times the over-subtraction factor.
// A floor of 0 - digital silence - stays 0.
auto noiseFloor(const std::vector<double>& quietMean) -> std::vector<double>
{
	auto floor = std::vector<double>(quietMean.size());

	for (size_t k = 0; k < quietMean.size(); ++k)
	{
		auto power = quietMean[k];

		if (k >= static_cast<size_t>(medianFromBin))
		{
			const auto low = k - std::min(k, static_cast<size_t>(medianHalfWidth));
			const auto high = std::min(quietMean.size() - 1,
				k + static_cast<size_t>(medianHalfWidth));

			auto around = std::vector<double>();
			around.reserve(high - low + 1);
			for (size_t j = low; j <= high; ++j)
			{
				around.push_back(quietMean[j]);
			}
			std::sort(around.begin(), around.end());
			power = around[around.size() / 2];
		}

		floor[k] = power * floorFactor;
	}

	return floor;
}

} // namespace


namespace lmms {

auto reduceNoise(const SampleFrame* buffer, f_cnt_t frames, int sampleRate, double amountDb)
	-> std::optional<std::vector<SampleFrame>>
{
	// A request that cannot be judged measures nothing and says nothing: no
	// buffer, no usable rate, too little audio to hold one full window and one
	// window of quiet to measure against, or an amount that is not a decibel
	// amount. Which of these tests fires first is not observable. The sample
	// rate is only checked here and never used again.
	if (buffer == nullptr
		|| sampleRate <= 0
		|| frames < static_cast<f_cnt_t>(windowFrames)
		|| !std::isfinite(amountDb)
		|| amountDb < 0.0
		|| amountDb > 60.0)
	{
		return std::nullopt;
	}

	// A NaN or an infinite sample cannot be cleaned, it can only be spread over
	// the whole buffer by the transform, so the whole request is refused - at
	// every amountDb, also at 0, where nothing is transformed anyway. Only the
	// `frames` frames that were asked for are looked at; whatever sits beyond
	// them is somebody else's business.
	for (f_cnt_t i = 0; i < frames; ++i)
	{
		if (!std::isfinite(buffer[static_cast<size_t>(i)].left())
			|| !std::isfinite(buffer[static_cast<size_t>(i)].right()))
		{
			return std::nullopt;
		}
	}

	// Nothing to turn down: the answer is the input, bit for bit, as a new
	// buffer of exactly the same length. The input is never written to.
	auto result = std::vector<SampleFrame>(
		buffer, buffer + static_cast<size_t>(frames));
	if (amountDb == 0.0)
	{
		return result;
	}

	const auto w = windowFunction();

	// Window m of the buffer, m = 0 .. windowCount - 1. The count is the index
	// of the first window that reaches the buffer's last frame, plus one, so
	// every buffer frame is covered and no window covers only zeros.
	const auto frameCount = static_cast<std::int64_t>(frames);
	const auto windowCount
		= (frameCount + static_cast<std::int64_t>(leadFrames) - 1)
			/ static_cast<std::int64_t>(hopFrames) + 1;
	// The windows lying completely inside the buffer, i.e. starting at buffer
	// frame f * hopFrames for f = 0 .. fullWindowCount - 1, are the only ones
	// that can say something about the noise floor: a window clipped at the
	// edge is quieter purely because part of it is padding.
	const auto fullWindowCount
		= (frameCount - static_cast<std::int64_t>(windowFrames))
			/ static_cast<std::int64_t>(hopFrames) + 1;

	auto real = static_cast<float*>(fftwf_alloc_real(windowFrames));
	auto spectrum = static_cast<fftwf_complex*>(fftwf_alloc_complex(binCount));
	auto forward = (real != nullptr && spectrum != nullptr)
		? fftwf_plan_dft_r2c_1d(windowFrames, real, spectrum, FFTW_ESTIMATE)
		: nullptr;
	auto backward = (real != nullptr && spectrum != nullptr)
		? fftwf_plan_dft_c2r_1d(windowFrames, spectrum, real, FFTW_ESTIMATE)
		: nullptr;
	if (forward == nullptr || backward == nullptr)
	{
		if (forward != nullptr)
		{
			fftwf_destroy_plan(forward);
		}
		if (backward != nullptr)
		{
			fftwf_destroy_plan(backward);
		}
		fftwf_free(real);
		fftwf_free(spectrum);
		return std::nullopt;
	}

	// The two channels are cleaned one after the other and completely
	// independently: each has its own floor, measured from its own quietest
	// windows, and channel c's output depends on channel c's input only. There
	// is no mono mix anywhere in here.
	for (int channel = 0; channel < 2; ++channel)
	{
		// Loads window m of this channel into the transform's input: the buffer
		// frames it covers times the window function, frames outside the buffer
		// counting as 0.0.
		auto loadWindow = [&](std::int64_t m)
		{
			const auto start = m * static_cast<std::int64_t>(hopFrames)
				- static_cast<std::int64_t>(leadFrames);
			for (int n = 0; n < windowFrames; ++n)
			{
				const auto t = start + static_cast<std::int64_t>(n);
				const auto sample = (t >= 0 && t < frameCount)
					? static_cast<double>(
						buffer[static_cast<size_t>(t)][static_cast<size_t>(channel)])
					: 0.0;
				real[n] = static_cast<float>(sample * w[static_cast<size_t>(n)]);
			}
		};

		// The energy of every full window, then the quietest tenth of them: a
		// tenth of the buffer, at least one window. Those are the windows that
		// heard nothing but the noise the recording carries, and their mean per
		// bin is what everything else is compared against.
		struct WindowEnergy
		{
			std::int64_t order;
			double energy;
		};

		auto energies = std::vector<WindowEnergy>();
		energies.reserve(static_cast<size_t>(fullWindowCount));
		for (std::int64_t f = 0; f < fullWindowCount; ++f)
		{
			loadWindow(f + static_cast<std::int64_t>(firstFullWindow));
			fftwf_execute(forward);

			auto energy = 0.0;
			for (int k = 0; k < binCount; ++k)
			{
				energy += binPower(spectrum[static_cast<size_t>(k)]);
			}
			energies.push_back({f, energy});
		}

		// Ascending by energy, ties keeping the earlier window - the sort is
		// stable, so equal energies stay in order of the window's position.
		std::stable_sort(energies.begin(), energies.end(),
			[](const WindowEnergy& a, const WindowEnergy& b)
			{
				return a.energy < b.energy;
			});

		const auto quietest = std::max<std::int64_t>(1, fullWindowCount / 10);
		auto quietMean = std::vector<double>(static_cast<size_t>(binCount), 0.0);
		for (std::int64_t i = 0; i < quietest; ++i)
		{
			loadWindow(energies[static_cast<size_t>(i)].order
				+ static_cast<std::int64_t>(firstFullWindow));
			fftwf_execute(forward);
			for (int k = 0; k < binCount; ++k)
			{
				quietMean[static_cast<size_t>(k)]
					+= binPower(spectrum[static_cast<size_t>(k)]);
			}
		}
		for (auto& power : quietMean)
		{
			power /= static_cast<double>(quietest);
		}

		const auto floor = noiseFloor(quietMean);

		// One pass over all the windows: gain the bin, transform back, and add
		// this window's contribution to the frames it covers. The output frames
		// are accumulated in double and written as float once at the end.
		auto accumulated = std::vector<double>(static_cast<size_t>(frames), 0.0);
		auto rawGain = std::vector<double>(static_cast<size_t>(binCount), 0.0);
		auto gain = std::vector<double>(static_cast<size_t>(binCount), 0.0);
		// The already smoothed gain of the window before this one; there is no
		// window before the first one, so nothing is carried into it.
		auto previousGain = std::vector<double>(static_cast<size_t>(binCount), 0.0);

		for (std::int64_t m = 0; m < windowCount; ++m)
		{
			loadWindow(m);
			fftwf_execute(forward);

			// The raw gain of every bin of this window: 1.0 wherever the floor
			// is 0 - a floor of 0 only says that this buffer's quietest tenth is
			// digital silence, which is no reason at all to turn anything down -
			// and otherwise the amount, turned down by the full amountDb at or
			// below 3 dB above the floor and by nothing at or above 9 dB.
			for (int k = 0; k < binCount; ++k)
			{
				const auto index = static_cast<size_t>(k);
				if (floor[index] <= 0.0)
				{
					rawGain[index] = 1.0;
					continue;
				}

				const auto ratio = binPower(spectrum[index]) / floor[index];
				const auto amount = ratio <= fullAttenuationRatio
					? 0.0
					: std::min(1.0, (std::log2(ratio) - 1.0) / log2Span);
				rawGain[index] = std::pow(
					10.0, -amountDb * (1.0 - amount) / 20.0);
			}

			// First across frequency, from the raw gains of this window: a bin
			// next to a passing bin is lifted to the mean of itself and its two
			// neighbours, which never pulls a passing bin down below its own
			// gain. A neighbour outside the spectrum stands for the bin itself.
			for (int k = 0; k < binCount; ++k)
			{
				const auto index = static_cast<size_t>(k);
				const auto previous
					= (index > 0) ? rawGain[index - 1] : rawGain[index];
				const auto next
					= (index + 1 < rawGain.size()) ? rawGain[index + 1] : rawGain[index];
				gain[index] = std::max(rawGain[index],
					neighbourWeight * previous + ownWeight * rawGain[index]
						+ neighbourWeight * next);
			}

			// Then across time, in the order the windows lie in the buffer: the
			// gain of a bin may fall to half of the previous window's smoothed
			// gain per hop and no faster, so a bin that opens up keeps the
			// noise down while it closes again instead of breathing.
			if (m > 0)
			{
				for (size_t k = 0; k < gain.size(); ++k)
				{
					gain[k] = std::max(gain[k], releasePerHop * previousGain[k]);
				}
			}
			previousGain = gain;

			// Synthesis: the same gain on the real and the imaginary part of the
			// bin, back through the transform, and this window's share into the
			// frames it covers. The 0.5 is the window's own doing - four
			// overlapping windows of one frame add up to w^2 = 2.0 - and with a
			// gain of 1 everywhere the buffer therefore comes back as it was.
			for (int k = 0; k < binCount; ++k)
			{
				const auto index = static_cast<size_t>(k);
				spectrum[index][0] = static_cast<float>(
					static_cast<double>(spectrum[index][0]) * gain[index]);
				spectrum[index][1] = static_cast<float>(
					static_cast<double>(spectrum[index][1]) * gain[index]);
			}
			fftwf_execute(backward);

			const auto start = m * static_cast<std::int64_t>(hopFrames)
				- static_cast<std::int64_t>(leadFrames);
			for (int n = 0; n < windowFrames; ++n)
			{
				const auto t = start + static_cast<std::int64_t>(n);
				if (t < 0 || t >= frameCount)
				{
					continue;
				}
				accumulated[static_cast<size_t>(t)] += 0.5
					* w[static_cast<size_t>(n)]
					* static_cast<double>(real[static_cast<size_t>(n)])
					/ static_cast<double>(windowFrames);
			}
		}

		for (f_cnt_t t = 0; t < frames; ++t)
		{
			result[static_cast<size_t>(t)][static_cast<size_t>(channel)]
				= static_cast<float>(accumulated[static_cast<size_t>(t)]);
		}
	}

	fftwf_destroy_plan(forward);
	fftwf_destroy_plan(backward);
	fftwf_free(real);
	fftwf_free(spectrum);

	return result;
}

} // namespace lmms
