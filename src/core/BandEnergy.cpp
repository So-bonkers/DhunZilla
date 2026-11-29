/*
 * BandEnergy.cpp - mean power per frequency band, in the mono mix and per
 *                  channel, over a stereo buffer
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

#include "BandEnergy.h"

#include <fftw3.h>

#include <cmath>
#include <numbers>
#include <vector>

namespace {

using lmms::f_cnt_t;
using lmms::sample_t;
using lmms::SampleFrame;

// Analysis window in frames, with a half-window hop (50 % overlap). Kept local
// on purpose: fft_helpers' FFT_BUFFER_SIZE is deprecated and its window is a
// symmetric Hann with an amplitude gain, while this measurement needs the
// periodic Hann and a window-power normalisation.
constexpr auto windowFrames = 2048;
constexpr auto hopFrames = windowFrames / 2;
// Bins of a real transform of windowFrames samples: DC through Nyquist.
constexpr auto binCount = windowFrames / 2 + 1;
// The Nyquist bin of that list.
constexpr auto nyquistBin = windowFrames / 2;

// The three measured signals, in the order they are transformed.
constexpr auto monoSignal = 0;
constexpr auto leftSignal = 1;
constexpr auto rightSignal = 2;
constexpr auto signalCount = 3;


// A sample that is not finite counts as 0.0.
sample_t finiteOrZero(sample_t value)
{
	return std::isfinite(value) ? value : 0.0f;
}


// The sample of `signal` of `frame`: that channel, or the mono mix, which is
// the average of the two channels of this one sample - so a tone that is
// anti-phase in the two channels averages away before the transform. The mix is
// averaged in double and checked again, so two channels near the top of the
// sample range cannot hand the transform a value it cannot chew on.
sample_t signalSample(const SampleFrame& frame, int signal)
{
	const auto left = finiteOrZero(frame.left());
	const auto right = finiteOrZero(frame.right());

	if (signal == leftSignal)
	{
		return left;
	}
	if (signal == rightSignal)
	{
		return right;
	}

	const auto mix = (static_cast<double>(left) + static_cast<double>(right)) * 0.5;
	return std::isfinite(mix) ? static_cast<sample_t>(mix) : 0.0f;
}


// The band holding bin `bin`, or -1 for a bin reported nowhere. Bin `bin`
// stands for `bin * sampleRate / windowFrames` Hz and belongs to the first band
// whose upper edge is strictly above that frequency, so a bin sitting on an
// interior edge goes up; the last band keeps a bin sitting exactly on its top
// edge as well. A bin below the first edge or above the last one is -1.
int bandForBin(const std::vector<double>& edgesHz, int bin, int sampleRate)
{
	const auto hz = static_cast<double>(bin) * static_cast<double>(sampleRate)
		/ static_cast<double>(windowFrames);

	if (hz < edgesHz.front())
	{
		return -1;
	}

	const auto bandCount = edgesHz.size() - 1;
	for (std::size_t band = 0; band < bandCount; ++band)
	{
		if (hz < edgesHz[band + 1])
		{
			return static_cast<int>(band);
		}
	}

	return hz == edgesHz.back() ? static_cast<int>(bandCount) - 1 : -1;
}

} // namespace


namespace lmms {

auto bandEnergies(const SampleFrame* buffer, f_cnt_t frames, int sampleRate,
	const std::vector<double>& edgesHz) -> std::optional<BandEnergies>
{
	// A refused request measures nothing and reports no band either. Which of
	// these tests fires first is not observable.
	if (buffer == nullptr
		|| sampleRate <= 0
		|| edgesHz.size() < 2
		|| !std::isfinite(edgesHz.front())
		|| edgesHz.front() < 0.0
		|| edgesHz.back() > static_cast<double>(sampleRate) / 2.0)
	{
		return std::nullopt;
	}

	for (std::size_t edge = 1; edge < edgesHz.size(); ++edge)
	{
		if (!std::isfinite(edgesHz[edge]) || edgesHz[edge] <= edgesHz[edge - 1])
		{
			return std::nullopt;
		}
	}

	auto energies = BandEnergies{};
	energies.sampleRate = sampleRate;
	energies.frames = frames;
	energies.bands.reserve(edgesHz.size() - 1);
	for (std::size_t edge = 0; edge + 1 < edgesHz.size(); ++edge)
	{
		auto& band = energies.bands.emplace_back();
		band.lowerHz = edgesHz[edge];
		band.upperHz = edgesHz[edge + 1];
	}

	// Only windows lying completely inside the buffer count. A buffer shorter
	// than one window is not an error: 0 windows were measured, so every band
	// stays at its 0.0 and nothing is transformed.
	energies.windows = frames >= static_cast<f_cnt_t>(windowFrames)
		? (frames - static_cast<f_cnt_t>(windowFrames)) / static_cast<f_cnt_t>(hopFrames) + 1
		: 0;
	if (energies.windows == 0)
	{
		return energies;
	}

	// Periodic Hann: w[n] = 0.5 - 0.5 * cos(2 * pi * n / 2048), and its power
	// W = sum of w[n]^2 (768 here), which is what the accumulated band power is
	// divided by to become mean power per frame.
	auto windowFunction = std::vector<float>(windowFrames);
	auto windowPower = 0.0;
	for (int n = 0; n < windowFrames; ++n)
	{
		const auto value = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi
			* static_cast<double>(n) / static_cast<double>(windowFrames));
		windowFunction[n] = static_cast<float>(value);
		windowPower += static_cast<double>(windowFunction[n]) * static_cast<double>(windowFunction[n]);
	}

	// Which band every bin of a window belongs to, decided once per call.
	auto bandOfBin = std::vector<int>(binCount, -1);
	for (int bin = 0; bin < binCount; ++bin)
	{
		bandOfBin[bin] = bandForBin(edgesHz, bin, sampleRate);
	}

	auto real = static_cast<float*>(fftwf_alloc_real(windowFrames));
	auto spectrum = static_cast<fftwf_complex*>(fftwf_alloc_complex(binCount));
	auto plan = (real != nullptr && spectrum != nullptr)
		? fftwf_plan_dft_r2c_1d(windowFrames, real, spectrum, FFTW_ESTIMATE)
		: nullptr;
	if (plan == nullptr)
	{
		fftwf_free(real);
		fftwf_free(spectrum);
		return std::nullopt;
	}

	const auto bandCount = energies.bands.size();
	// Accumulated bin power per band and signal, widened to double: the bins of
	// every window of the whole buffer add up here before anything is divided.
	auto accumulated = std::vector<double>(signalCount * bandCount, 0.0);

	for (f_cnt_t window = 0; window < energies.windows; ++window)
	{
		const auto start = window * static_cast<f_cnt_t>(hopFrames);

		for (int signal = 0; signal < signalCount; ++signal)
		{
			for (int n = 0; n < windowFrames; ++n)
			{
				real[n] = static_cast<float>(static_cast<double>(signalSample(buffer[start + n], signal))
					* static_cast<double>(windowFunction[n]));
			}

			fftwf_execute(plan);

			for (int bin = 0; bin < binCount; ++bin)
			{
				const int band = bandOfBin[bin];
				if (band < 0)
				{
					continue;
				}

				const auto re = static_cast<double>(spectrum[bin][0]);
				const auto im = static_cast<double>(spectrum[bin][1]);
				// Every bin but DC and Nyquist stands for a positive and a
				// negative frequency, so it counts twice.
				const auto doubled = (bin == 0 || bin == nyquistBin) ? 1.0 : 2.0;

				accumulated[signal * bandCount + band]
					+= doubled * (re * re + im * im) / static_cast<double>(windowFrames);
			}
		}
	}

	fftwf_destroy_plan(plan);
	fftwf_free(real);
	fftwf_free(spectrum);

	// Mean power per frame over the analysed part of the buffer.
	const auto scale = 1.0 / (static_cast<double>(energies.windows) * windowPower);
	for (std::size_t band = 0; band < bandCount; ++band)
	{
		energies.bands[band].monoMeanPower = accumulated[monoSignal * bandCount + band] * scale;
		energies.bands[band].leftMeanPower = accumulated[leftSignal * bandCount + band] * scale;
		energies.bands[band].rightMeanPower = accumulated[rightSignal * bandCount + band] * scale;
	}

	return energies;
}

} // namespace lmms
