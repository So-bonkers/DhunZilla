/*
 * NoteVelocitiesFromLoudness.h - give every note of a list the velocity of its
 *                                own loudness inside a stereo audio buffer,
 *                                without the engine, a clip or a GUI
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

#ifndef LMMS_NOTE_VELOCITIES_FROM_LOUDNESS_H
#define LMMS_NOTE_VELOCITIES_FROM_LOUDNESS_H

#include <optional>
#include <vector>

#include "LmmsTypes.h"
#include "MidiFileReader.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms {

/**
	\brief Measures how loud each note of a list actually was in a stereo
		buffer, and answers one velocity per note.

	A note arrives with `start` and `length` in seconds. Those seconds are
	turned into whole frames at the buffer's rate, and over exactly that range
	of frames the buffer's own level is measured: the unweighted root mean
	square of the mono mix, converted to dBFS and mapped linearly onto the
	velocity scale. `sampleRate` only does the seconds-to-frames conversion, so
	the very same frames measured at 44100 Hz and at 88200 Hz answer the same.

	The answer is a velocity on the same scale as `MidiFileNote::velocity`: a
	double from 0.1 to 1.0, where `floorDbfs` dBFS or quieter answers 0.1 and 0
	dBFS answers 1.0. Nothing here writes a MIDI byte, touches a sample or
	normalises anything: a louder note simply gets a bigger number.

	A note that cannot be measured - no frames of its own, a range shorter than
	half a frame, a `start` or `length` that is not a finite number, or a range
	of digital silence - answers 0.1 without reading the buffer there.

	\param buffer The stereo buffer to measure. Its first `frames` frames are
		read and nothing beyond them; the buffer is never modified. Every sample
		of those frames has to be a finite number.
	\param frames Frames of `buffer` to consider. Zero frames is accepted and
		leaves every note without anything to measure.
	\param sampleRate The buffer's sample rate in hertz, used only to turn the
		notes' seconds into frames. Must be 1 or more.
	\param notes The notes to measure, in seconds, exactly as `notesFromPitchTrack`
		or a MIDI file gives them. Never modified; measured one at a time in the
		order the list holds them, so duplicates and overlaps are measured
		separately.
	\param floorDbfs The level in dBFS that counts as "as quiet as it gets", a
		finite number below 0: -48 by default, -96 for a recording with a very
		low noise floor.
	\return One double per note, in note order, or std::nullopt when the
		request is refused: no buffer, a rate of 0 or less, a `floorDbfs` that is
		not finite or not below 0, or any sample of the first `frames` frames
		that is NaN or infinite in either channel - the whole buffer has to be
		sound before any note is measured. Which test fires first is not
		observable; a refused call changes nothing.
*/
LMMS_EXPORT auto noteVelocitiesFromLoudness(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate, const std::vector<MidiFileNote>& notes, double floorDbfs = -48.0)
	-> std::optional<std::vector<double>>;

} // namespace lmms

#endif // LMMS_NOTE_VELOCITIES_FROM_LOUDNESS_H
