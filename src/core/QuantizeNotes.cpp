/*
 * QuantizeNotes.cpp - move the notes of a plain list toward a tick grid by a
 *                     strength percentage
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

#include "QuantizeNotes.h"

namespace lmms {

namespace {

// `a / b` rounded toward negative infinity (`b` is always positive here): C++'s
// `/` rounds toward zero, so -25 / 100 would give 0 instead of -1.
qint64 floorDiv(qint64 a, qint64 b)
{
	qint64 quotient = a / b;
	if (a % b != 0 && a < 0)
	{
		--quotient;
	}
	return quotient;
}

// The multiple of `gridTicks` at or below `value`, whatever the sign of `value`.
int floorToGrid(int value, int gridTicks)
{
	return int(floorDiv(value, gridTicks) * gridTicks);
}

// The grid line nearest `value`; a tick exactly halfway between two lines moves
// to the larger one (toward positive infinity).
int nearestGridLine(int value, int gridTicks)
{
	const int low = floorToGrid(value, gridTicks);
	const int offset = value - low; // 0 <= offset < gridTicks, whatever the sign of `value`
	if (qint64(2) * offset < gridTicks)
	{
		return low;
	}
	return low + gridTicks;
}

// A move of `move` ticks at `strength` percent, rounded half up (toward positive
// infinity, also for a negative move). The product is 64 bit: it does not fit in
// an int for the tick counts a length can reach.
int scaledMove(int move, int strength)
{
	return int(floorDiv(qint64(move) * strength + 50, 100));
}

// Rules 1 and 2 for a single tick value, then clamped to `minValue`.
int quantizeTick(int value, int gridTicks, int strength, int minValue)
{
	const int line = nearestGridLine(value, gridTicks);
	const int moved = value + scaledMove(line - value, strength); // never past `line`
	return moved < minValue ? minValue : moved;
}

} // namespace

std::optional<std::vector<NoteInTicks>> quantizeNotes(
	const std::vector<NoteInTicks>& notes,
	int gridTicks,
	int strength,
	bool quantizeLength,
	QString* error)
{
	// Checked in this order, before a single note is looked at.
	if (gridTicks < 1)
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("grid must be at least 1 tick");
		}
		return std::nullopt;
	}
	if (strength < 0 || strength > 100)
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("strength must be between 0 and 100");
		}
		return std::nullopt;
	}

	std::vector<NoteInTicks> result;
	result.reserve(notes.size());
	for (const NoteInTicks& note : notes)
	{
		NoteInTicks quantized = note; // key and volume are never interpreted
		quantized.position = quantizeTick(note.position, gridTicks, strength, 0);
		if (quantizeLength)
		{
			quantized.length = quantizeTick(note.length, gridTicks, strength, 1);
		}
		result.push_back(quantized);
	}
	return result;
}

} // namespace lmms
