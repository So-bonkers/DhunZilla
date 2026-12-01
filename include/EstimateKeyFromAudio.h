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
	f_cnt_t windows = 0;                            // analysis windows that fitted into the buffer
	std::array<double, 12> pitchClassWeight = {};   // the chromagram: pitch class 0..11 -> weight
	std::vector<KeyedNote> notes;                   // the notes handed to estimateKey, key 0..11
	KeyEstimate key;                                // what estimateKey made of them
};

/**
	\brief Estimates the musical key of an in-memory stereo audio buffer by
	turning it into a chromagram and handing that to estimateKey.

	The buffer is analysed as a sequence of 8192-frame windows of the mono mix
	((left + right) / 2, averaged per channel sample in double before the
	transform, a sample that is not finite counting as 0.0 per channel), with a
	4096-frame hop; only windows lying completely inside the buffer count, so
	their number is (frames - 8192) / 4096 + 1. Each window is multiplied by a
	periodic Hann window and transformed with an FFTW single-precision real
	transform. Every bin k with 55.0 <= k * sampleRate / 8192 <= 1046.5 Hz
	belongs to the pitch class of its nearest equal-tempered semitone,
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
	\param frames Number of frames in `buffer`; fewer than one analysis window
		is refused.
	\param sampleRate Sample rate of the buffer in Hz; anything <= 0 is refused.
	\return The chromagram, the notes and the key, or std::nullopt for a
		refused request (a null `buffer`, a sample rate <= 0 or fewer than 8192
		frames) and for a buffer whose analysed windows are silence.
*/
LMMS_EXPORT auto estimateKeyFromAudio(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate) -> std::optional<ChromaAnalysis>;

} // namespace lmms

#endif // LMMS_ESTIMATE_KEY_FROM_AUDIO_H
