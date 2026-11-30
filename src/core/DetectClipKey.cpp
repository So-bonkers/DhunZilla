/*
 * DetectClipKey.cpp - the musical key of a MIDI clip: its notes mapped onto
 *                     estimateKey(), and the answer named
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

#include "DetectClipKey.h"

#include <array>

#include "MidiClip.h"
#include "Note.h"

namespace lmms {

namespace {

constexpr int pitchClasses = 12;

// The twelve key names, indexed by pitch class. The black keys are always named
// by their sharp: this is the name of a key, not the spelling of a note inside a
// bar, so pitch class 1 is `C#` and never `Db`.
constexpr std::array<const char*, pitchClasses> tonicNames = {
	"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

// `tonic` modulo `pitchClasses` taken into 0..11: C++'s % keeps the sign of the
// left operand, so -1 % 12 would give -1 instead of 11.
int pitchClassOf(int tonic)
{
	const int pitchClass = tonic % pitchClasses;
	return pitchClass < 0 ? pitchClass + pitchClasses : pitchClass;
}

} // namespace


std::vector<KeyedNote> keyedNotesForClip(const MidiClip* clip)
{
	std::vector<KeyedNote> notes;
	if (clip == nullptr)
	{
		return notes;
	}

	for (const Note* note : clip->notes())
	{
		// The steps of a beat clip sit at the default key whatever drum they
		// stand for, so they say nothing about a key and are the only notes left
		// out here. Everything else - selected, silent, panned away, detuned,
		// of zero or negative length - is handed over as it is.
		if (note->type() == Note::Type::Step)
		{
			continue;
		}
		notes.push_back(KeyedNote{note->key(), int(note->length())});
	}
	return notes;
}


std::optional<KeyEstimate> detectClipKey(const MidiClip* clip)
{
	return estimateKey(keyedNotesForClip(clip));
}


QString keyDisplayName(const KeyEstimate& estimate)
{
	const QString tonicName = QString::fromLatin1(tonicNames[pitchClassOf(estimate.tonic)]);
	const QString modeName = estimate.mode == KeyMode::Major
		? QString::fromLatin1("major")
		: QString::fromLatin1("minor");
	return tonicName + " " + modeName;
}

} // namespace lmms
