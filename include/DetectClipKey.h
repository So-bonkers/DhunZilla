/*
 * DetectClipKey.h - the musical key of a MIDI clip: its notes mapped onto
 *                   estimateKey(), and the answer named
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

#ifndef LMMS_DETECT_CLIP_KEY_H
#define LMMS_DETECT_CLIP_KEY_H

#include <optional>
#include <vector>

#include <QString>

#include "EstimateKey.h"
#include "lmms_export.h"

namespace lmms {

class MidiClip;

/**
	\brief Turns the notes of `clip` into the note list estimateKey() takes.
	One KeyedNote per note of `clip->notes()`, in the order of that vector, with
	`key = note->key()` and `length = int(note->length())`. The only notes left
	out are the steps of a beat clip (`Note::Type::Step`), which sit at the
	default key and carry no pitch information. Nothing else is filtered: mute and
	solo of the clip and of its track, selection, volume, panning, detuning,
	position and notes of length 0 or less all count like any other note, and a
	key number is passed through as it is - it is never clamped, scaled or
	transposed, because a key number above the range LMMS can sound still has the
	same pitch class. The clip is only read; nothing about it, its notes or the
	song changes.
	\param clip The clip to read; may be null.
	\return The counted notes, empty for a null clip, a clip without notes and a
		clip whose notes are all step notes.
*/
LMMS_EXPORT std::vector<KeyedNote> keyedNotesForClip(const MidiClip* clip);

/**
	\brief Estimates the musical key of `clip` by handing its notes to estimateKey().
	This is exactly `estimateKey(keyedNotesForClip(clip))`: the notes are not
	re-ordered, re-weighted or second-guessed here, so the answer - including the
	score and the runner-up - is WP-1020's. Neither the tempo nor the length unit
	matters, because the weights are tick counts.
	\param clip The clip to analyse; may be null, and is only read.
	\return The estimate, or std::nullopt when there is no key to answer: a null
		clip, a clip without notes, a beat clip, notes that all have length 0 or
		less, and a histogram that treats all 12 pitch classes alike.
	Usage: `detectClipKey(someMidiClip)` answers tonic 9, `KeyMode::Minor` for a
		clip holding an A-C-E triad.
*/
LMMS_EXPORT std::optional<KeyEstimate> detectClipKey(const MidiClip* clip);

/**
	\brief Names a key estimate for a user, as `<tonic name> <mode name>`.
	The tonic taken modulo 12 into 0..11 and named with sharps for the black keys
	(C, C#, D, D#, E, F, F#, G, G#, A, A#, B), then exactly one space, then
	`major` or `minor`. Nothing else - no octave number, no translation, no
	punctuation, and the mode word is not capitalised.
	\param estimate The estimate to name; its tonic may be any int and is wrapped.
	\return The name, e.g. `A minor` or `C# major`.
	Usage: `keyDisplayName(*detectClipKey(someMidiClip))` gives `A minor` for a
		clip holding an A-C-E triad.
*/
LMMS_EXPORT QString keyDisplayName(const KeyEstimate& estimate);

} // namespace lmms

#endif // LMMS_DETECT_CLIP_KEY_H
