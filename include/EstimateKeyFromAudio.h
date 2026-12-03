/*
 * EstimateKeyFromAudio.h - the musical key of an imported audio buffer, found
 *                          by turning the buffer into a chromagram and handing
 *                          that to estimateKey, without the engine or a GUI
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

#ifndef LMMS_ESTIMATE_KEY_FROM_AUDIO_H
#define LMMS_ESTIMATE_KEY_FROM_AUDIO_H

#include <array>
#include <optional>
#include <vector>

#include "EstimateKey.h"
#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms {

struct ChromaAnalysis
{
	int sampleRate = 0;                             // echoed back as given
	f_cnt_t frames = 0;                             // echoed back as given
	f_cnt_t windows = 0;                            // analysis windows that fitted into the analysed frames
	std::array<double, 12> pitchClassWeight = {};   // the chromagram: pitch class 0..11 -> weight
	std::vector<KeyedNote> notes;                   // the notes handed to estimateKey, key 0..11
	KeyEstimate key;                                // what estimateKey made of them
};

/**
	\brief Estimates the musical key of an in-memory stereo audio buffer by
	turning it into a chromagram and handing that to estimateKey.

	The mono mix of the buffer ((left + right) / 2, averaged per channel sample
	in double, a sample that is not finite counting as 0.0 per channel) is first
	resampled to one fixed analysis rate of 44100 Hz, with libsamplerate at its
	best-quality sinc mode (SRC_SINC_BEST_QUALITY) and with the input flushed
	(end_of_input), so that the analysis sees the whole buffer and not the part
	of it the sinc filter holds back in its internal delay. That fixed rate is
	what makes the answer independent of the caller's rate: bin k then always
	stands for k * 44100 / 8192 Hz, the analysed band is always the same 184
	bins, and one window is always 8192 analysed frames - 17833 frames of a 96
	kHz buffer, 4096 of a 22.05 kHz one. A sample rate below 2093 Hz is refused
	before any work, because it cannot carry the analysed band at all. The price
	of flushing the filter this way is that src_simple copies the whole buffer
	once per call; nothing here is micro-optimised.

	The analysed frames are analysed as a sequence of 8192-frame windows with a
	4096-frame hop; only windows lying completely inside the analysed frames
	count, so their number is (analysedFrames - 8192) / 4096 + 1, where
	analysedFrames is what the resampler generated. Each window is multiplied by
	a periodic Hann window and transformed with an FFTW single-precision real
	transform. Every bin k with 55.0 <= k * 44100 / 8192 <= 1046.5 Hz
	(bins 11 through 194) belongs to the pitch class of its nearest
	equal-tempered semitone,
	note = round(69 + 12 * log2(f_k / 440.0)) with A4 = 440 Hz. Within one
	window, the magnitude |X[k]| of its bins of a pitch class are added up, and
	the twelve such sums are added up into that window's own total - over its
	used bins and nothing else. A window whose total is above 0 - the only
	other windows that are skipped are the ones that heard nothing at all,
	whose total is exactly 0 - contributes its twelve sums divided by that
	total, twelve shares adding up to 1.0, to `pitchClassWeight`; the
	normalisation is per window, never over the whole buffer and never at the
	end, so loudness never decides the answer: every window that heard
	something counts exactly once, whatever its amplitude, and the unit of
	`pitchClassWeight` is windows, not power. The twelve `notes` carry key 0..11
	in order with length = round(pitchClassWeight[pc] * 1000000 /
	heaviestWeight), and the key is exactly estimateKey(notes) - winner,
	runner-up and all - with nothing added on top.

	\param buffer Holds `frames` stereo frames and is only read, never modified.
	\param frames Number of frames in `buffer`; once resampled to the analysis
		rate, fewer frames than one analysis window of 8192 analysed frames is
		refused.
	\param sampleRate Sample rate of the buffer in Hz; anything <= 0 is refused,
		and so is anything below 2093 Hz, which cannot carry the analysed band.
		`sampleRate` and `frames` are echoed back as given; only `windows` is
		counted in analysed frames.
	\return The chromagram, the notes and the key, or std::nullopt for a
		refused request (a null `buffer`, a sample rate below 2093 Hz, or fewer
		than 8192 analysed frames) and for a buffer whose analysed windows are
		silence.
*/
LMMS_EXPORT auto estimateKeyFromAudio(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate) -> std::optional<ChromaAnalysis>;

} // namespace lmms

#endif // LMMS_ESTIMATE_KEY_FROM_AUDIO_H
