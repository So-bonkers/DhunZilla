/*
 * QuantizeNotes.h - move the notes of a plain list toward a tick grid by a
 *                   strength percentage, without the engine, a clip or a GUI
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

#ifndef LMMS_QUANTIZE_NOTES_H
#define LMMS_QUANTIZE_NOTES_H

#include <optional>
#include <vector>

#include <QString>

#include "lmms_export.h"

namespace lmms {

struct NoteInTicks
{
	int position = 0;    // tick of the note's start, may be negative
	int length = 0;      // length in ticks
	int key = 0;         // key number
	int volume = 0;      // volume in percent

	bool operator==(const NoteInTicks& other) const = default;
};

/**
	\brief Moves every note part of the way onto a grid of `gridTicks` ticks.
	\param notes The notes to quantize; only read, never modified. The result has
		the same notes in the same order, with `position` (and `length` when
		`quantizeLength` is true) moved; `key` and `volume` are carried through.
	\param gridTicks Distance between two grid lines in ticks; must be at least 1.
	\param strength How far to move each note, in percent (0-100): 0 never moves a
		note, 100 puts it exactly on the nearest grid line.
	\param quantizeLength Quantize `length` on its own with the same rule instead
		of leaving it exactly as given.
	\param error If not null and the arguments are rejected, set to a human-readable
		description of the problem; left unchanged on success.
	\return The quantized notes, or std::nullopt if `gridTicks` or `strength` was
		rejected - in that case nothing was computed and `notes` is untouched.
*/
LMMS_EXPORT std::optional<std::vector<NoteInTicks>> quantizeNotes(
	const std::vector<NoteInTicks>& notes,
	int gridTicks,
	int strength,
	bool quantizeLength = false,
	QString* error = nullptr);

} // namespace lmms

#endif // LMMS_QUANTIZE_NOTES_H
