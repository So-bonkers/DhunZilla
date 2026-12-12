/*
 * ReduceNoise.h - take hiss, hum and room noise out of a stereo audio buffer
 *                 by spectral subtraction, the noise floor measured from the
 *                 buffer's own quietest windows, without the engine, a track
 *                 or a GUI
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

#ifndef LMMS_REDUCE_NOISE_H
#define LMMS_REDUCE_NOISE_H

#include <optional>
#include <vector>

#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms {

/**
	\brief Cleans a stereo audio buffer: a buffer in, a cleaner new buffer out.

	There is no noise profile to supply. The floor that counts as noise is
	measured from the buffer itself: per channel, the quietest tenth of its own
	2048-frame analysis windows is taken to be noise, per frequency bin, and
	everything that is not clearly above that floor is attenuated. Everything
	else - a steady tone, a swell of the music - is left alone. No sample is
	ever moved, clipped or normalised; a bin is only ever turned down, so the
	output never has more energy than the input.

	\param buffer The stereo buffer to clean. Its first `frames` frames are read
		and nothing beyond them; the buffer is never modified.
	\param frames Frames of `buffer` to clean; at least 2048, so that the floor
		has at least one complete window of quiet to measure against.
	\param sampleRate The buffer's sample rate in hertz. It is only validated,
		never used: the floor is built around bin numbers, so the same buffer
		cleaned at 44100, 48000 or 8000 comes back bit-identical.
	\param amountDb How far the noise is turned down, in decibels: 0 copies the
		input, 60 turns it down by 60 dB. Must be finite and inside 0-60.
	\return A new vector of exactly `frames` frames, or std::nullopt when the
		request is refused: no buffer, a rate of 0 or less, fewer than 2048
		frames, an `amountDb` outside 0-60 or not finite, or a sample that is
		NaN or infinite in either channel of the first `frames` frames. Which
		test fires first is not observable.
*/
LMMS_EXPORT auto reduceNoise(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate, double amountDb) -> std::optional<std::vector<SampleFrame>>;

} // namespace lmms

#endif // LMMS_REDUCE_NOISE_H
