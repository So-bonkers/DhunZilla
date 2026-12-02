/*
 * EstimatePitchTrack.h - the pitch of a mono mix of a stereo audio buffer, one
 *                        entry per hop, from a YIN-style difference function,
 *                        without the engine or a GUI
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

#ifndef LMMS_ESTIMATE_PITCH_TRACK_H
#define LMMS_ESTIMATE_PITCH_TRACK_H

#include <optional>
#include <vector>

#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms {

struct PitchEntry
{
	double time = 0.0;                       // seconds, the centre of the frame
	std::optional<double> frequency = {};    // the f0 in Hz, empty for an unvoiced frame
	double confidence = 0.0;                 // 0..1, 0 for an unvoiced frame
};

struct PitchTrack
{
	int sampleRate = 0;                      // echoed back as given
	f_cnt_t frames = 0;                      // echoed back as given
	f_cnt_t entries = 0;                     // one per hop that fitted into the buffer
	std::vector<PitchEntry> pitch;           // `entries` entries, in time order
};

/**
	\brief Estimates one pitch entry per hop of an in-memory stereo audio
	buffer from a YIN-style difference function of its mono mix.

	The buffer is analysed as a sequence of 2048-frame frames of the mono mix
	((left + right) * 0.5, averaged per channel sample in double before the
	measurement, a sample that is not finite counting as 0.0 per channel) with
	a 512-frame hop; only frames lying completely inside the buffer count, so
	their number - the entry count, which is pure geometry - is
	(frames - 2048) / 512 + 1. Entry m covers exactly the buffer frames
	m * 512 ... m * 512 + 2047 and reports `time` (m * 512 + 1024) / sampleRate
	seconds, the centre of the frame; nothing is zero-padded, clipped at the end
	of the buffer or slid back. Nothing is windowed, filtered or gated: the
	measurement is a ratio, so a tone at amplitude 0.002 is judged like one at
	0.5.

	For every lag 1 ... 1024 of the frame the difference function
	d(tau) = sum over j = 0 ... 1023 of (x[j] - x[j + tau])^2 is summed over
	exactly 1024 terms in double - over the same number of terms at every lag,
	so a long period is not favoured for being measured over fewer samples -
	and normalised by the cumulative mean of the differences of the shorter
	lags, c(tau) = d(tau) / mean(d(1) ... d(tau - 1)) with c(1) = 1 and c(tau)
	= 1 wherever that mean is exactly 0. Starting at lag 1, the first lag below
	the threshold 0.15 is taken and walked up while c keeps falling; a frame
	whose difference function falls nowhere, or is still falling at lag 1024, is
	unvoiced. The period must then lie inside the judged range - lags
	ceil(sampleRate / 1000.0) through min(1024, floor(sampleRate / 50.0)), i.e.
	50 Hz through 1000 Hz, 45 through 882 at 44100 Hz and 48 through 960 at
	48000 Hz - or the frame is unvoiced too: never the edge value, never a
	wrapped or folded frequency, so every reported frequency lies within
	50.0-1000.0 Hz. Strictly inside the range the period is refined by parabolic
	interpolation of c; at an edge it stays the whole number of frames. A voiced
	entry answers sampleRate / period Hz with confidence
	clamp(1 - c(lag), 0.0, 1.0).

	An unvoiced frame has no frequency at all and a confidence of exactly 0.0:
	digital silence, a constant current, noise and everything the two refusals
	above refuse. The entry still exists, because the entry count is geometry.

	\param buffer Holds `frames` stereo frames and is only read, never modified.
	\param frames Number of frames in `buffer`; fewer than one analysis frame is
		refused.
	\param sampleRate Sample rate of the buffer in Hz; anything <= 0 is refused.
	\return The track of entries, or std::nullopt for a refused request (a null
		`buffer`, a sample rate <= 0 or fewer than 2048 frames).
*/
LMMS_EXPORT auto estimatePitchTrack(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate) -> std::optional<PitchTrack>;

} // namespace lmms

#endif // LMMS_ESTIMATE_PITCH_TRACK_H
