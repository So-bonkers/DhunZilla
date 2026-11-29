/*
 * BandEnergy.h - mean power per frequency band, in the mono mix and per
 *                channel, over a stereo buffer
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

#ifndef LMMS_BAND_ENERGY_H
#define LMMS_BAND_ENERGY_H

#include <optional>
#include <vector>

#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms {

struct BandEnergy
{
	double lowerHz = 0.0;           // this band's lower edge, echoed back as given
	double upperHz = 0.0;           // this band's upper edge, echoed back as given
	double monoMeanPower = 0.0;     // mean power of (left + right) / 2 in this band
	double leftMeanPower = 0.0;
	double rightMeanPower = 0.0;
};

struct BandEnergies
{
	int sampleRate = 0;             // echoed back as given
	f_cnt_t frames = 0;             // echoed back as given
	f_cnt_t windows = 0;            // analysis windows that fitted into the buffer
	std::vector<BandEnergy> bands;  // one entry per band, in the caller's edge order
};

/**
	\brief Measures the mean power of every band of an edge list over `frames`
	frames of a stereo buffer, for the mono mix `((left + right) / 2)` and for
	each channel separately.
	The buffer is cut into 2048 frame windows with a 1024 frame hop (50 %
	overlap) under a periodic Hann window; `windows` reports how many of those
	fitted completely inside the buffer, and a buffer shorter than one window is
	not an error - it measures 0 windows and every band 0.0. Each of the three
	signals is windowed and transformed on its own, so `monoMeanPower` is the
	power of the averaged samples and never the average of the two channels'
	powers: a tone anti-phase in the two channels has no mono power at all. Bin
	`k` of the 1025 bins of a window stands for `k * sampleRate / 2048` Hz and
	belongs to the first band whose upper edge is strictly above it; the last
	band additionally keeps a bin sitting exactly on its top edge, and a bin
	below the first edge or above the last one is reported nowhere. A band
	holding no bin at all measures 0.0. The result is mean power per frame (mean
	of `x^2`), not dB and not amplitude: with edges from 0 to Nyquist the bands
	add up to the mean power of the analysed part of the signal. A sample that
	is not finite counts as 0.0. `buffer` is only read and no state survives a
	call. Refused outright, returning an empty optional, are a null `buffer`,
	`sampleRate` at or below 0, fewer than 2 edges, a non-finite edge, edges
	that are not strictly increasing, a first edge below 0.0 and a last edge
	above `sampleRate / 2` - exactly Nyquist is allowed. Values are returned,
	never printed.
	\param buffer The samples to measure, `frames` stereo frames; read only. May
		be null, then the request is refused.
	\param frames Number of frames in `buffer`; reported back as given.
	\param sampleRate Sample rate in Hz; must be above 0.
	\param edgesHz Ascending band edges in Hz, at least 2 of them, none negative
		and the last one at or below Nyquist. `edgesHz.size() - 1` bands.
	\return The measurement, or nothing for a refused request.
*/
LMMS_EXPORT auto bandEnergies(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate, const std::vector<double>& edgesHz) -> std::optional<BandEnergies>;

} // namespace lmms

#endif // LMMS_BAND_ENERGY_H
