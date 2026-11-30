/*
 * MidiFileReader.h - read the notes of a standard MIDI file as a plain list of
 *                    notes in seconds, without the engine, a clip or a GUI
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

#ifndef LMMS_MIDI_FILE_READER_H
#define LMMS_MIDI_FILE_READER_H

#include <optional>
#include <vector>

#include <QString>

#include "lmms_export.h"

namespace lmms {

struct MidiFileNote
{
	double start = 0.0;    // seconds from the start of the file
	double length = 0.0;   // seconds; 0.0 happens for a note re-struck at its own tick
	int key = 0;           // MIDI key number, 0..127
	double velocity = 0.0; // the MIDI velocity byte / 127, so 1/127 .. 1
	int channel = 0;       // MIDI channel, 0..15

	bool operator==(const MidiFileNote& other) const = default;
};

/**
	\brief Reads the notes of a standard MIDI file as a plain list in seconds.
	\param path The path of the `.mid` file to read; only read, never modified.
	\param error If not null and the file is refused, set to a human-readable
		description of the problem; left exactly as it was on success.
	\return The notes sorted by `start`, then `key`, then `channel`, or std::nullopt
		if the file is refused - in that case no partial list is returned.
*/
LMMS_EXPORT std::optional<std::vector<MidiFileNote>> readMidiNotes(const QString& path, QString* error = nullptr);

} // namespace lmms

#endif // LMMS_MIDI_FILE_READER_H
