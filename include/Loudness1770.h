/*
 * Loudness1770.h - integrated loudness (LUFS) per ITU-R BS.1770-4 and sample
 *                  peak in dBFS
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

#ifndef LMMS_LOUDNESS1770_H
#define LMMS_LOUDNESS1770_H

#include <optional>

#include "LmmsTypes.h"
#include "lmms_export.h"

namespace lmms {

struct LoudnessLevels
{
	int sampleRate = 0;
	int channels = 0;
	f_cnt_t frames = 0;
	double duration = 0.0;        // frames / sampleRate, 0.0 if sampleRate <= 0

	std::optional<double> integratedLufs;   // empty when nothing passed both gates
	std::optional<double> samplePeakDbFs;   // empty when the loudest sample is exactly zero
};

/**
	\brief Measures the integrated loudness per ITU-R BS.1770-4 and the sample
	peak of `frames` frames of interleaved samples.
	K-weighting (high shelf then high-pass, per-channel state, all state zero at
	the start of every call), 400 ms gating blocks with 75 % overlap, the -70 LUFS
	absolute gate and the 10 LU relative gate chained onto it. `integratedLufs` is
	the loudness of the mean power of the blocks that passed both gates;
	`samplePeakDbFs` is 20 * log10 of the largest abs(sample) of the unfiltered
	input, empty exactly when that maximum is 0. A sample that is not finite
	counts as 0.0. Only `channels` 1 or 2 at 44100 or 48000 Hz are measured;
	`interleaved == nullptr` and `frames` 0 are refused as well - a refused
	request leaves both optionals empty but still echoes `sampleRate`, `channels`,
	`frames` and `duration`. `interleaved` holds channel-major frames
	(`frame * channels + channel`) and is only read. Values are returned, never
	printed.
	\param interleaved The samples to measure; read only. May be null, then the
		request is refused.
	\param frames Number of frames in `interleaved`; reported back as given.
	\param channels Number of channels per frame; 1 or 2 are measured.
	\param sampleRate Sample rate in Hz; 44100 or 48000 are measured.
	\return The measurement; both optionals empty for a refused request.
*/
LMMS_EXPORT auto measureLoudness(const sample_t* interleaved, f_cnt_t frames,
	int channels, int sampleRate) -> LoudnessLevels;

} // namespace lmms

#endif // LMMS_LOUDNESS1770_H
