/*
 * EstimateKey.h - the musical key of a plain list of notes by Krumhansl-
 *                 Kessler correlation, without the engine, a clip or a GUI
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

#ifndef LMMS_ESTIMATE_KEY_H
#define LMMS_ESTIMATE_KEY_H

#include <optional>
#include <vector>

#include "lmms_export.h"

namespace lmms {

struct KeyedNote
{
	int key = 0;      // key number, as in Note::key(); may be negative
	int length = 0;   // length in ticks (or any other consistent unit)

	bool operator==(const KeyedNote& other) const = default;
};

enum class KeyMode
{
	Major,
	Minor
};

struct KeyEstimate
{
	int tonic = 0;                        // pitch class of the tonic, 0..11
	KeyMode mode = KeyMode::Major;
	double score = 0.0;                   // Pearson r of the histogram against the profile

	int runnerUpTonic = 0;                // pitch class 0..11 of the second-best candidate
	KeyMode runnerUpMode = KeyMode::Major;
	double runnerUpScore = 0.0;           // its Pearson r
};

/**
	\brief Estimates the musical key of a plain list of notes by matching a
	duration-weighted pitch-class histogram against the two Krumhansl-Kessler key
	profiles.
	The 12 pitch classes of `notes` are collected into a histogram whose weight per
	pitch class is the sum of the lengths of the notes in it; a note of length 32
	therefore weighs as four notes of length 8 in the same class, and a note of
	length 0 or less is skipped entirely. A key number is taken into its pitch class
	modulo 12, so keys -12, 0, 12 and 24 are the same pitch class and a negative key
	number wraps like a positive one. That histogram is scored against all 24
	candidates - tonic 0..11 in both modes - by Pearson correlation, and the best
	candidate is returned with the second-best one. Candidates whose scores differ
	by at most 1e-9 count as equal, and the earlier of those in the order tonic 0
	major, tonic 0 minor, tonic 1 major, ... is reported, which keeps a tied answer
	deterministic. The scale of the lengths does not matter as long as it is the same
	for every note, and the order of the notes does not matter either.
	\param notes The notes to analyse; only read, never modified. No argument is
		invalid: notes that carry no pitch information simply give no answer.
	\return The winner and the runner-up, or std::nullopt when the notes carry
		nothing to correlate - an empty `notes`, notes whose lengths are all 0 or
		less, or a histogram that treats all 12 pitch classes alike.
*/
LMMS_EXPORT std::optional<KeyEstimate> estimateKey(const std::vector<KeyedNote>& notes);

} // namespace lmms

#endif // LMMS_ESTIMATE_KEY_H
