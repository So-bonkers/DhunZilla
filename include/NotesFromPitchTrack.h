/*
 * NotesFromPitchTrack.h - the notes of a pitch track as a plain list of notes
 *                         in seconds, without the engine, a clip or a GUI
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

#ifndef LMMS_NOTES_FROM_PITCH_TRACK_H
#define LMMS_NOTES_FROM_PITCH_TRACK_H

#include <vector>

#include "EstimatePitchTrack.h"
#include "MidiFileReader.h"
#include "lmms_export.h"

namespace lmms {

/**
	\brief Splits a pitch track into notes in seconds.

	The rules, in order:

	1. Only an unusable track answers nothing: a sample rate <= 0 or an empty
		`pitch` gives an empty list. Nothing else is refused - a track of
		nothing but unvoiced or junk entries gives an empty list because no
		note was ever built, and a partly usable track is split like any other.
	2. The entries are the ones `pitch` holds, never a number read off
		`entries`, and their times are taken as they are. The hop is
		`512 / sampleRate` seconds (WP-1039's hop), which is what a run of
		entries is measured in.
	3. An entry with no usable pitch - no frequency, a non-finite frequency, a
		frequency <= 0, or a non-finite `time` - counts exactly like an
		unvoiced frame: it can end a note, never start or join one, and never
		contributes to a median.
	4. A run of judged entries is one note whose `start` is
		`max(0.0, tFirst - spacing / 2)` and whose `length` is
		`(tLast - tFirst) + spacing` - a whole hop around the centres, half of
		it at each end. `channel` is always 0.
	5. A new note starts when the hertz moved by more than `centsJump` in one
		step - measured against the entry before, by size, strictly greater -
		or when the pitch was gone for more than `maxGapSeconds`, measured as
		`pitchlessEntries * spacing`. A bridged gap lies inside the note and
		does not stretch it; a split leaves the pitchless time outside both.
	6. A note whose `length` is below `minNoteSeconds` is dropped; dropping
		one never merges or moves its neighbours.
	7. The `key` is the median hertz of the note's judged entries - the value
		at index `(n - 1) / 2` of the values sorted ascending, so the lower
		middle of an even count - rounded to the nearest whole key with
		`llround(clamp(69 + 12 * log2(medianHz / 440.0), 0.0, 127.0))`.
	8. The `velocity` is the median of those entries' confidences, each taken
		as `clamp(confidence, 0.0, 1.0)` and 0.0 when it is not finite, so it
		stays inside [0, 1].
	9. The notes come back in increasing `start` order without overlapping:
		`notes[i].start >= notes[i-1].start + notes[i-1].length` and every
		`length` is above 0.
	10. Vibrato and a slow glide stay one note: a pitch that wobbles or climbs
		by less than `centsJump` per hop is a single note keyed on the median
		of the run, not one note per hop or per inflection.
	11. A rule parameter that is not a finite number above 0 counts as 0, so
		`centsJump` 0 splits on any change of hertz, `maxGapSeconds` 0 splits
		on a single pitchless entry and `minNoteSeconds` 0 drops nothing.
	12. Deterministic and side-effect free: `track` is only read, and the same
		track answers bit-identically twice.

	The result is what `addNoteTrack()` takes: every `start` and `length` is
	finite and at or above 0, every `key` is inside 0..127 and every `velocity`
	inside [0, 1], whatever the pitch track holds.

	\param track The pitch track, only read and never modified.
	\param centsJump The largest change of hertz, in cents between one entry
		and the entry before it, that still continues a note.
	\param maxGapSeconds How long a run of unvoiced or unusable entries may be
		and still lie inside one note.
	\param minNoteSeconds The shortest note rule 4 produces that is kept.
	\return The notes, in increasing `start` order, never overlapping; empty
		for a track nothing can be built from.
*/
LMMS_EXPORT auto notesFromPitchTrack(const PitchTrack& track, double centsJump,
	double maxGapSeconds, double minNoteSeconds) -> std::vector<MidiFileNote>;

} // namespace lmms

#endif // LMMS_NOTES_FROM_PITCH_TRACK_H
