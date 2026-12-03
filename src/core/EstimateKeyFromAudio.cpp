/*
 * EstimateKeyFromAudio.cpp - chromagram of a stereo audio buffer by FFT,
 *                            handed to estimateKey as a note list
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

#include "EstimateKeyFromAudio.h"

#include <fftw3.h>
#include <samplerate.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

using lmms::f_cnt_t;
using lmms::sample_t;
using lmms::SampleFrame;

// The one and only sample rate anything below is measured at. Whatever rate the
// caller's buffer has, the mono mix is resampled to this rate first, so every
// frame count here is a count of analysed frames and every hertz below means
// the same thing at every input rate: one bin is
// analysisSampleRate / windowFrames = 5.38330078125 Hz wide, one window is
// 8192 analysed frames (185.8 ms) and one hop 4096 of them (92.9 ms).
constexpr auto analysisSampleRate = 44100;

// Analysis window in analysed frames, with a half-window hop (50 % overlap).
// 8192 and not BandEnergy's 2048 on purpose: a 2048-frame window at this rate
// has 21.5 Hz bins, which cannot tell 110 Hz from 116.5 Hz apart, while 8192
// analysed frames give 5.38 Hz bins, which can. Kept local like BandEnergy's:
// fft_helpers' window is a symmetric Hann with an amplitude gain, while this
// measurement needs the periodic Hann and no gain.
constexpr auto windowFrames = 8192;
constexpr auto hopFrames = 4096;
// Bins of a real transform of windowFrames samples: DC through Nyquist.
constexpr auto binCount = windowFrames / 2 + 1;

// The analysed range in hertz, both edges included: A1 through C6.
constexpr auto lowestAnalysedHz = 55.0;
constexpr auto highestAnalysedHz = 1046.5;

// The equal-tempered reference note and its frequency.
constexpr auto a4Semitone = 69.0;
constexpr auto a4Hz = 440.0;


// A sample that is not finite counts as 0.0.
sample_t finiteOrZero(sample_t value)
{
	return std::isfinite(value) ? value : 0.0f;
}


// The pitch class bin `bin` of an analysis window counts for, or -1 when it is
// counted nowhere. Bin `bin` stands for
// `bin * analysisSampleRate / windowFrames` Hz - a hertz value that never
// depends on the caller's rate, which is the whole point of analysing at one
// fixed rate - and is used when it lies inside the analysed range; it counts
// for its nearest equal-tempered semitone under A4 = 440 tuning. Every bin in
// the range has a positive semitone number, so the remainder needs no sign fix.
int pitchClassOfBin(int bin)
{
	const auto hz = static_cast<double>(bin) * static_cast<double>(analysisSampleRate)
		/ static_cast<double>(windowFrames);

	if (hz < lowestAnalysedHz || hz > highestAnalysedHz)
	{
		return -1;
	}

	const auto semitone = std::llround(a4Semitone
		+ 12.0 * std::log2(hz / a4Hz));
	return static_cast<int>(semitone % 12);
}

} // namespace


namespace lmms {

auto estimateKeyFromAudio(const SampleFrame* buffer, f_cnt_t frames, int sampleRate)
	-> std::optional<ChromaAnalysis>
{
	// A refused request measures nothing and reports no chromagram, no notes
	// and no key either. Which of these tests fires first is not observable.
	// A sample rate below twice the top of the analysed range cannot carry that
	// range at all, and this is decided here, before any work, so a refused
	// request never touches the resampler.
	if (buffer == nullptr
		|| sampleRate <= 0
		|| static_cast<double>(sampleRate) < 2.0 * highestAnalysedHz)
	{
		return std::nullopt;
	}

	auto analysis = ChromaAnalysis{};
	analysis.sampleRate = sampleRate;
	analysis.frames = frames;

	// The mono mix of the caller's buffer: both channels, a sample that is not
	// finite counting as 0.0 per channel, averaged per channel sample in double
	// before anything else happens to it.
	auto mixed = std::vector<float>(static_cast<size_t>(frames));
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		const auto& frame = buffer[n];
		const auto left = finiteOrZero(frame.left());
		const auto right = finiteOrZero(frame.right());
		const auto mix = (static_cast<double>(left) + static_cast<double>(right)) * 0.5;
		mixed[n] = static_cast<float>(mix);
	}

	// The one fixed analysis rate: the mono mix is resampled to it with
	// libsamplerate's best-quality sinc converter, in one call and mono (the
	// mix is mono already), with end_of_input set so that the sinc filter
	// flushes the samples it holds back - without that the last frames of the
	// buffer simply never reach the transform, and the analysed frame count
	// would come out short by the filter's own delay. That makes the whole
	// buffer pass through the filter once per call, which is the price of
	// flushing it; nothing here is micro-optimised.
	auto analysed = std::vector<float>(static_cast<size_t>(std::ceil(
		static_cast<double>(frames) * static_cast<double>(analysisSampleRate)
		/ static_cast<double>(sampleRate))));

	auto resampling = SRC_DATA{};
	resampling.data_in = mixed.data();
	resampling.input_frames = static_cast<long>(frames);
	resampling.data_out = analysed.data();
	resampling.output_frames = static_cast<long>(analysed.size());
	resampling.src_ratio = static_cast<double>(analysisSampleRate)
		/ static_cast<double>(sampleRate);
	resampling.end_of_input = 1;

	if (src_simple(&resampling, SRC_SINC_BEST_QUALITY, 1) != 0)
	{
		return std::nullopt;
	}

	// What the analysis sees, and the only frame count the window geometry
	// below is measured in. A buffer that does not fill one analysis window at
	// the analysis rate is refused - whatever rate it came in at.
	const auto analysedFrames = static_cast<f_cnt_t>(resampling.output_frames_gen);
	if (analysedFrames < static_cast<f_cnt_t>(windowFrames))
	{
		return std::nullopt;
	}

	// Only windows lying completely inside the analysed frames count: window m
	// covers exactly the analysed frames m * hopFrames ... m * hopFrames +
	// windowFrames - 1. Nothing is ever zero-padded, clipped at the end of the
	// buffer or slid back so that it ends at the last sample.
	analysis.windows = (analysedFrames - static_cast<f_cnt_t>(windowFrames))
		/ static_cast<f_cnt_t>(hopFrames) + 1;

	// Periodic Hann: w[n] = 0.5 - 0.5 * cos(2 * pi * n / 8192), no gain.
	auto windowFunction = std::vector<float>(windowFrames);
	for (int n = 0; n < windowFrames; ++n)
	{
		windowFunction[n] = static_cast<float>(0.5 - 0.5 * std::cos(
			2.0 * std::numbers::pi * static_cast<double>(n)
			/ static_cast<double>(windowFrames)));
	}

	// Which pitch class every bin of a window counts for, decided once per
	// call: the range and the semitone rounding are per bin number, and at one
	// fixed analysis rate a bin number is a fixed hertz value, so this map is
	// the same for every caller - bins 11 through 194 inclusive are used.
	auto classOfBin = std::vector<int>(binCount, -1);
	for (int bin = 0; bin < binCount; ++bin)
	{
		classOfBin[bin] = pitchClassOfBin(bin);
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

	for (f_cnt_t window = 0; window < analysis.windows; ++window)
	{
		const auto start = window * static_cast<f_cnt_t>(hopFrames);

		// The analysed frames of this window, already the mono mix and already
		// at the analysis rate, times the periodic Hann - never the average of
		// two separately-transformed channels' powers.
		for (int n = 0; n < windowFrames; ++n)
		{
			const auto mix = static_cast<double>(analysed[start + n]);
			real[n] = static_cast<float>(mix * static_cast<double>(windowFunction[n]));
		}

		fftwf_execute(plan);

		// The magnitude of every used bin of this one window, in double,
		// summed per pitch class and, separately, over all used bins of the
		// window: that second sum is the window's own total. Bins outside the
		// analysed range count towards neither, so a strong rumble below 55 Hz
		// cannot dilute the shares.
		auto windowWeight = std::array<double, 12>{};
		auto windowTotal = 0.0;
		for (int bin = 0; bin < binCount; ++bin)
		{
			const int pitchClass = classOfBin[bin];
			if (pitchClass < 0)
			{
				continue;
			}

			const auto re = static_cast<double>(spectrum[bin][0]);
			const auto im = static_cast<double>(spectrum[bin][1]);
			const auto magnitude = std::sqrt(re * re + im * im);
			windowWeight[pitchClass] += magnitude;
			windowTotal += magnitude;
		}

		// The normalisation is per window: a window that heard something adds
		// twelve shares adding up to 1.0, so every such window counts exactly
		// once and the unit of pitchClassWeight is windows. Scaling the buffer
		// scales the magnitudes and the total of every window alike, and the
		// factor cancels. Only a window whose total is exactly 0 heard nothing
		// and adds nothing; there is no threshold and no epsilon, so a window
		// of a 2^-60 tone is a whole window like a window of a 0.5 tone.
		if (windowTotal <= 0.0)
		{
			continue;
		}

		for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
		{
			analysis.pitchClassWeight[pitchClass]
				+= windowWeight[pitchClass] / windowTotal;
		}
	}

	fftwf_destroy_plan(plan);
	fftwf_free(real);
	fftwf_free(spectrum);

	// The twelve notes handed on: pitch classes 0..11 in order, each length
	// the weight scaled to a million of the heaviest one. A heaviest weight
	// of 0 gives twelve lengths of 0, which is what makes digital silence
	// refuse below instead of dividing by 0.
	auto heaviestWeight = 0.0;
	for (const auto weight : analysis.pitchClassWeight)
	{
		heaviestWeight = std::max(heaviestWeight, weight);
	}

	for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
	{
		auto& note = analysis.notes.emplace_back();
		note.key = pitchClass;
		note.length = heaviestWeight > 0.0
			? static_cast<int>(std::llround(
				analysis.pitchClassWeight[pitchClass] * 1000000.0 / heaviestWeight))
			: 0;
	}

	// The key is exactly estimateKey's answer on those twelve notes and no
	// others - no score threshold, no confidence rule, no gap rule and no
	// second pass of this package's own. estimateKey's own refusals are the
	// only way this returns no answer here.
	const auto key = estimateKey(analysis.notes);
	if (key == std::nullopt)
	{
		return std::nullopt;
	}
	analysis.key = *key;

	return analysis;
}

} // namespace lmms
