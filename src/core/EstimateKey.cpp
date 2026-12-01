/*
 * EstimateKey.cpp - the musical key of a plain list of notes by Krumhansl-
 *                   Kessler correlation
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

#include "EstimateKey.h"

#include <array>
#include <cmath>

namespace lmms {

namespace {

constexpr int pitchClasses = 12;
constexpr int candidates = 2 * pitchClasses;

// Two scores within this distance count as equal, so a tie is decided by the
// candidate order below and not by floating-point noise.
constexpr double scoreTolerance = 1e-9;

// The published Krumhansl-Kessler key profiles: Krumhansl & Kessler (1982), the
// major one as Table 4.1 of Krumhansl, "Cognitive Foundations of Musical Pitch"
// (1990). Index 0 is the tonic, index 1 the semitone above it, up to index 11.
constexpr std::array<double, pitchClasses> majorProfile = {
	6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88
};
constexpr std::array<double, pitchClasses> minorProfile = {
	6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17
};

// `key` modulo `pitchClasses` taken into 0..11: C++'s % keeps the sign of the left
// operand, so -1 % 12 would give -1 instead of 11.
int pitchClassOf(int key)
{
	const int pitchClass = key % pitchClasses;
	return pitchClass < 0 ? pitchClass + pitchClasses : pitchClass;
}

// True when every weight equals the first one, so the histogram is a constant
// series whose correlation with anything is undefined.
bool allEqual(const std::array<double, pitchClasses>& weights)
{
	for (const double weight : weights)
	{
		if (weight != weights[0])
		{
			return false;
		}
	}
	return true;
}

// Pearson r of the 12 weights against `profile` lined up under tonic `tonic`: the
// weight of pitch class `pc` is paired with `profile[(pc - tonic) % 12]`, so the
// tonic itself always gets the profile's first entry. The centred two-pass form is
// used because it loses no accuracy for the huge weights a long song's total note
// length reaches. Both variances are non-zero here: a profile is not constant, and
// a constant histogram never gets this far.
double correlation(const std::array<double, pitchClasses>& weights, int tonic,
	const std::array<double, pitchClasses>& profile)
{
	std::array<double, pitchClasses> aligned;
	double meanWeight = 0.0;
	double meanProfile = 0.0;
	for (int pc = 0; pc < pitchClasses; ++pc)
	{
		aligned[pc] = profile[(pc - tonic + pitchClasses) % pitchClasses];
		meanWeight += weights[pc];
		meanProfile += aligned[pc];
	}
	meanWeight /= pitchClasses;
	meanProfile /= pitchClasses;

	double weightVariance = 0.0;
	double profileVariance = 0.0;
	double covariance = 0.0;
	for (int pc = 0; pc < pitchClasses; ++pc)
	{
		const double weightDifference = weights[pc] - meanWeight;
		const double profileDifference = aligned[pc] - meanProfile;
		weightVariance += weightDifference * weightDifference;
		profileVariance += profileDifference * profileDifference;
		covariance += weightDifference * profileDifference;
	}
	return covariance / std::sqrt(weightVariance * profileVariance);
}

// The score of candidate `index` in the order of the spec: tonic `index / 2`, major
// for an even index.
double candidateScore(const std::array<double, pitchClasses>& weights, int index)
{
	const int tonic = index / 2;
	const bool major = index % 2 == 0;
	return correlation(weights, tonic, major ? majorProfile : minorProfile);
}

// The first candidate other than `winner` whose score is not more than
// `scoreTolerance` below the highest score of all the others; the earlier one wins
// a tie.
int runnerUpIndex(const std::array<double, candidates>& scores, int winner)
{
	double highest = 0.0;
	bool first = true;
	for (int index = 0; index < candidates; ++index)
	{
		if (index == winner)
		{
			continue;
		}
		if (first || scores[index] > highest)
		{
			highest = scores[index];
			first = false;
		}
	}
	for (int index = 0; index < candidates; ++index)
	{
		if (index != winner && scores[index] >= highest - scoreTolerance)
		{
			return index;
		}
	}
	return (winner + 1) % candidates; // unreachable: `winner` itself is excluded
}

} // namespace

std::optional<KeyEstimate> estimateKey(const std::vector<KeyedNote>& notes)
{
	// Step 1: one weight per pitch class, the sum of the lengths of the notes in it.
	// Summed as doubles, never as ints: a real song's total note length is far past
	// 2^31. Notes of length 0 or less are skipped, so they cannot bend the shape of
	// the histogram either way.
	std::array<double, pitchClasses> weights = {};
	for (const KeyedNote& note : notes)
	{
		if (note.length > 0)
		{
			weights[pitchClassOf(note.key)] += double(note.length);
		}
	}

	// Step 2: a histogram that treats all 12 pitch classes alike - which an empty
	// `notes` and notes that are all short enough to be skipped both give - carries
	// no pitch information to correlate.
	if (allEqual(weights))
	{
		return std::nullopt;
	}

	// A Pearson r does not depend on the scale of the histogram, so the weights are
	// reduced to proportions first: that keeps the arithmetic of a note length in
	// the tens of billions as accurate as that of a length of 8.
	const double total = weights[0] + weights[1] + weights[2] + weights[3]
		+ weights[4] + weights[5] + weights[6] + weights[7]
		+ weights[8] + weights[9] + weights[10] + weights[11];
	for (double& weight : weights)
	{
		weight /= total;
	}

	// Step 5: score all 24 candidates, then take the first one at the top and the
	// first one below it, ties decided by the candidate order.
	std::array<double, candidates> scores = {};
	double highest = 0.0;
	for (int index = 0; index < candidates; ++index)
	{
		scores[index] = candidateScore(weights, index);
		if (index == 0 || scores[index] > highest)
		{
			highest = scores[index];
		}
	}

	int winner = 0;
	for (int index = 0; index < candidates; ++index)
	{
		if (scores[index] >= highest - scoreTolerance)
		{
			winner = index;
			break;
		}
	}

	const int runner = runnerUpIndex(scores, winner);

	KeyEstimate estimate;
	estimate.tonic = winner / 2;
	estimate.mode = winner % 2 == 0 ? KeyMode::Major : KeyMode::Minor;
	estimate.score = scores[winner];
	estimate.runnerUpTonic = runner / 2;
	estimate.runnerUpMode = runner % 2 == 0 ? KeyMode::Major : KeyMode::Minor;
	estimate.runnerUpScore = scores[runner];
	return estimate;
}

} // namespace lmms
