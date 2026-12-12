/*
 * NoteImport.h - add a plain list of notes in seconds (as read from a MIDI
 *                file or produced by a transcription) to a song as one
 *                instrument track holding one MIDI clip, on its own mixer
 *                channel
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

#ifndef LMMS_NOTE_IMPORT_H
#define LMMS_NOTE_IMPORT_H

#include <vector>

#include <QString>

#include "PitchBendCurves.h"
#include "lmms_export.h"

namespace lmms {

class Song;
struct MidiFileNote;

/**
	\brief Adds a list of notes in seconds to a song as one instrument track.
	Appends to `song` (after its existing tracks) a new mixer channel named
	`name` with the default routing `createChannel()` gives it (one send to
	master), a new instrument track named `name` playing TripleOscillator
	routed to that channel, and exactly one MIDI clip at position 0 holding
	all the notes. Every note keeps its own length, key and volume: seconds
	become the nearest whole tick at the tempo the song has when the
	function is called (a shorter note still gets one tick), the MIDI key
	number is used as the LMMS key unchanged - the track keeps the default
	base note - and the velocity becomes `llround(velocity * 100)` percent
	of the default note volume. The clip keeps auto-resize, so it is as long
	as whole bars covering the last note. Existing tracks, clips and channels
	are not changed and the tempo is never changed.
	Needs an initialized engine.
	`notes` is used as given: neither sorted, merged nor deduplicated, and
	its `channel` field is ignored - an LMMS note has no MIDI channel. The
	order of the notes inside the clip is LMMS's own.
	\param notes The notes to add, `start` and `length` in seconds, `key` a
		MIDI key number and `velocity` in [0, 1].
	\param name The name of the new track and of its new mixer channel; must
		not be empty.
	\param song The song to append the track to.
	\param curves Optional pitch bends, one curve per note (`curves[i]` belongs
		to `notes[i]`); empty, the default, writes none and changes nothing
		else. A point's `time` (seconds, 0 .. the note's length) and `cents`
		(-1200 .. 1200) become one point of that note's own detuning
		automation, at the nearest whole tick from the note's start and in
		semitones (`cents / 100`); of two points on one tick the later one
		stays, and a note with an empty curve gets no detuning at all. A
		non-empty list of another size than `notes`, or a point outside the
		ranges, refuses the whole list.
	\param error If not null and the list is refused, set to a human-readable
		description of the first problem found; left exactly as it was on
		success. May be null.
	\return True once the track was added, false if the list was refused - in
		that case nothing at all was added: no channel, no track, no clip.
*/
LMMS_EXPORT bool addNoteTrack(const std::vector<MidiFileNote>& notes,
	const QString& name, Song* song, QString* error = nullptr,
	const std::vector<std::vector<PitchBendPoint>>& curves = {});

} // namespace lmms

#endif // LMMS_NOTE_IMPORT_H
