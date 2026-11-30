/*
 * EstimateTempo.h - BPM and the first beat of an audio buffer from an
 *                   onset-strength envelope, without the engine, a clip or a GUI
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

#ifndef LMMS_ESTIMATE_TEMPO_H
#define LMMS_ESTIMATE_TEMPO_H

#include <optional>

#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms {

struct TempoEstimate
{
	double bpm = 0;                 // detected tempo; always 60 <= bpm <= 200
	double confidence = 0;          // 0 .. 1; 0 means "no periodicity found"
	f_cnt_t firstBeatFrame = 0;     // frame of the first beat inside the buffer
};

/**
	\brief Measures the tempo and the first beat of `frames` frames of `buffer`.

	The tempo is the period of the onset-strength envelope - the positive
	difference of the energy of successive analysis windows - that repeats best
	inside 60..200 BPM; the first beat is the phase of that period which carries
	the most energy. Nothing here knows about a clip, a song or a tempo: the
	result is a measurement over this buffer and nothing else.

	\param buffer The samples to measure; read only, never modified. May be null
		where the call cannot produce a result without reading it (`frames` 0).
	\param frames Number of frames in `buffer`. The buffer has to show the slowest
		tempo of the search range twice, which is 88320 frames at 44100 Hz and
		96000 frames at 48000 Hz.
	\param sampleRate Sample rate of `buffer`; must be positive.
	\return The estimate, or std::nullopt for `sampleRate` 0 or less, for a sample
		rate whose search range is empty, for a buffer shorter than the length
		above, and for a buffer whose onset envelope does not vary at all (silence
		and a constant signal). Everything else has a result, tempo and noise
		included - an input with no periodicity inside the range simply gets
		`confidence` 0. `bpm` is always inside 60..200, `confidence` inside [0, 1]
		and `firstBeatFrame` a frame index inside the buffer.
*/
LMMS_EXPORT std::optional<TempoEstimate> estimateTempo(const SampleFrame* buffer,
	f_cnt_t frames, int sampleRate);

} // namespace lmms

#endif // LMMS_ESTIMATE_TEMPO_H
