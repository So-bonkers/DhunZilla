/*
 * PitchBendCurves.h - how far each note bends away from its own MIDI key, as
 *                     one curve of points per note, without the engine, a clip
 *                     or a GUI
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

#ifndef LMMS_PITCH_BEND_CURVES_H
#define LMMS_PITCH_BEND_CURVES_H

#include <vector>

#include "EstimatePitchTrack.h"
#include "MidiFileReader.h"
#include "lmms_export.h"

namespace lmms {

struct PitchBendPoint
{
	double time = 0.0;   // seconds from the note's start, 0.0 at the note's start
	double cents = 0.0;  // cents from the note's own MIDI key, inside [-1200, 1200]

	bool operator==(const PitchBendPoint& other) const = default;
};

/**
	\brief Reads, for every note of a plain list of notes in seconds, how far the
	pitch of a pitch track moves away from that note's own MIDI key over the note.

	A MIDI key says which note was sung and throws away how it was sung - the
	vibrato, the glide into the note, the way a held note sags. One curve per note
	recovers exactly that, straight off the pitch track and as pure math: points
	of `(seconds from the note's start, cents off the note's own key)`. A later
	package can feed those points to a synth as pitch bends; nothing here touches
	the engine, a clip or a GUI.

	The rules, in order:

	1. Exactly one curve per note: the answer's size is `notes.size()` and answer
		`i` belongs to `notes[i]`. The notes keep their order and are never
		sorted, merged, deduplicated or dropped; two identical notes get two
		identical curves and an empty `notes` gives an empty answer.
	2. An entry of `track.pitch` counts for a note when it is usable and lies
		inside the note: `frequency` holds a finite number above 0, `time` is
		finite, `note.start` and `note.length` are both finite numbers, and
		`note.start <= time < note.start + note.length` - start inclusive, end
		exclusive. Nothing else is required: `confidence` is never read, so an
		entry with a confidence of 0 counts, and an entry inside two overlapping
		notes counts for both.
	3. The entries of one note are taken in the order `track.pitch` holds them,
		never sorted, and `track.entries` is never read - `pitch` is the data.
		The points of a curve come out in that same entry order.
	4. A point's `time` is `entry.time - note.start` seconds: 0.0 for an entry at
		the note's start, and always below `note.length`.
	5. A point's `cents` is `1200 * log2(frequency / (440 * 2^((key - 69) / 12)))`
		- that relation, so the note's own key sits at 0.0 cents. A key is never
		used as an index and never refused: a key outside 0..127 is used as given.
	6. That offset is clamped to [-1200, 1200]. A frequency of exactly twice the
		key's frequency is exactly 1200.0 and is not touched; anything further,
		including an offset that overflowed to infinity, becomes exactly 1200.0
		or -1200.0.
	7. The curve is simplified, in entry order: the note's first qualifying entry
		is always a point; a later qualifying entry is a point when its offset
		differs from the offset of the last point kept - not of the entry before
		it - by at least `minStepCents`, measured as `abs(diff) >= minStepCents`,
		so a difference of exactly `minStepCents` is kept; and the curve always
		ends on the note's last qualifying entry, which replaces the last point
		when it did not become one itself. A note with one qualifying entry
		therefore has one point at that entry, and a note whose pitch never moves
		by `minStepCents` has exactly one point - the note's last qualifying
		entry.
	8. A `minStepCents` that is not a finite number, or that is below 0.0, counts
		as 0.0, which makes every qualifying entry a point.
	9. Nothing is refused. An unusable track, entries that are unvoiced or carry
		a junk frequency or time, and a note of length 0 or less all give curves
		that are simply shorter, and empty when no entry qualified; a note whose
		`start` or `length` is not a finite number has no inside at all, so its
		curve is empty. There is no error return and no message.
	10. Deterministic and side-effect free: `track` and `notes` are only read, and
		the same arguments answer bit-identically twice.

	\param track The pitch track, only read and never modified.
	\param notes The notes to read a curve for, in whatever order they came; only
		read, never modified, never reordered.
	\param minStepCents The smallest move, in cents against the last point kept,
		that earns a point of its own.
	\return One curve per note, in the notes' own order; an empty curve for a note
		nothing qualified for.
*/
LMMS_EXPORT auto pitchBendCurves(const PitchTrack& track,
	const std::vector<MidiFileNote>& notes,
	double minStepCents = 10.0) -> std::vector<std::vector<PitchBendPoint>>;

} // namespace lmms

#endif // LMMS_PITCH_BEND_CURVES_H
