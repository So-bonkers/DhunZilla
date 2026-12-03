/*
 * QuantizeMidiNotes.h - move the starts of a plain list of MIDI file notes
 *                       toward a beat grid by a strength fraction, without the
 *                       engine, a clip or a GUI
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

#ifndef LMMS_QUANTIZE_MIDI_NOTES_H
#define LMMS_QUANTIZE_MIDI_NOTES_H

#include <optional>
#include <vector>

#include <QString>

#include "MidiFileReader.h"
#include "lmms_export.h"

namespace lmms {

/**
	\brief Moves every note start part of the way onto a grid of `gridBeats` beats.
	\param notes The notes to quantize; only read, never modified. The result has
		the same notes in the same order, with only `start` moved; `length`, `key`,
		`velocity` and `channel` are carried through unchanged and are never
		interpreted. The list is never sorted, merged, dropped or reordered.
	\param bpm The tempo the seconds of `notes` are beats of; must be greater than 0.
	\param gridBeats Distance between two grid lines in beats: 1 for whole beats,
		0.5 for eighth notes; must be greater than 0.
	\param strength How far to move each start, as a fraction in [0, 1] - not a
		percent: 0 never moves a note, 1 puts it exactly on the nearest grid line.
	\param error If not null and the arguments are refused, set to a human-readable
		description of the problem; left exactly as it was on success.
	\return The quantized notes, or std::nullopt if the arguments were refused - in
		that case nothing was computed and `notes` is untouched. A start never ends
		below 0; a negative start is not an error, it just lands on 0.
*/
LMMS_EXPORT std::optional<std::vector<MidiFileNote>> quantizeNotes(
	const std::vector<MidiFileNote>& notes,
	double bpm,
	double gridBeats,
	double strength,
	QString* error = nullptr);

} // namespace lmms

#endif // LMMS_QUANTIZE_MIDI_NOTES_H
