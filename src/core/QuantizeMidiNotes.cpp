/*
 * QuantizeMidiNotes.cpp - move the starts of a plain list of MIDI file notes
 *                         toward a beat grid by a strength fraction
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

#include "QuantizeMidiNotes.h"

#include <cmath>
#include <cstddef>

namespace lmms {

namespace {

// The grid line nearest `start`: `std::floor` is the division that rounds toward
// negative infinity (C++'s `/` rounds toward zero, so -0.4 / 0.5 would give 0
// instead of -1), which makes `offset` land in [0, gridStep) whatever the sign of
// `start`. A start exactly halfway between two lines moves to the larger line
// (toward positive infinity).
double nearestGridLine(double start, double gridStep)
{
	const double low = std::floor(start / gridStep) * gridStep; // multiple of gridStep at or below start
	const double offset = start - low; // 0 <= offset < gridStep, whatever the sign of start
	if (2.0 * offset < gridStep)
	{
		return low;
	}
	return low + gridStep;
}

} // namespace

std::optional<std::vector<MidiFileNote>> quantizeNotes(
	const std::vector<MidiFileNote>& notes,
	double bpm,
	double gridBeats,
	double strength,
	QString* error)
{
	// Checked in this exact order, before a single note is looked at.
	if (!std::isfinite(bpm) || bpm <= 0.0)
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("bpm must be a finite number greater than 0");
		}
		return std::nullopt;
	}
	if (!std::isfinite(gridBeats) || gridBeats <= 0.0)
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("gridBeats must be a finite number greater than 0");
		}
		return std::nullopt;
	}
	if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0)
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("strength must be a finite number between 0 and 1");
		}
		return std::nullopt;
	}

	// This order of operations - the multiplication before the division - is part
	// of the contract: it is what makes bpm 1e10 with gridBeats 1e307 overflow
	// here instead of quietly giving a huge but finite step.
	const double gridStep = gridBeats * 60.0 / bpm;
	if (!std::isfinite(gridStep))
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("grid step must be a finite number of seconds");
		}
		return std::nullopt;
	}

	// The earliest offending note in list order names itself, counting from 1 like
	// addNoteTrack() counts its notes.
	for (std::size_t i = 0; i < notes.size(); ++i)
	{
		const MidiFileNote& note = notes[i];
		if (!std::isfinite(note.start) || !std::isfinite(note.length) || !std::isfinite(note.velocity))
		{
			if (error != nullptr)
			{
				*error = QStringLiteral("note %1: start, length and velocity must be finite numbers")
					.arg(static_cast<qlonglong>(i + 1));
			}
			return std::nullopt;
		}
	}

	std::vector<MidiFileNote> result;
	result.reserve(notes.size());
	for (const MidiFileNote& note : notes)
	{
		MidiFileNote quantized = note; // length, key, velocity and channel are never interpreted
		const double line = nearestGridLine(note.start, gridStep);
		// strength as a fraction of the distance, in exactly this form: at strength
		// 0.0 it gives back `start` bit for bit and at strength 1.0 exactly `line`,
		// and it never moves a start past `line` beyond the last-bit rounding.
		const double moved = (1.0 - strength) * note.start + strength * line;
		quantized.start = moved < 0.0 ? 0.0 : moved; // addNoteTrack() refuses a start below 0
		result.push_back(quantized);
	}
	return result;
}

} // namespace lmms
