/*
 * EstimateKeyTest.cpp - unit tests for lmms::estimateKey()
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

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

#include "EstimateKey.h"

namespace {

using lmms::KeyedNote;
using lmms::KeyEstimate;
using lmms::KeyMode;

// The acceptance criteria state their scores to 6 decimals and allow 1e-6.
constexpr double scoreTolerance = 1e-6;

// Transposition is checked exactly: the winner and the runner-up of a shifted
// note list have to agree with the unshifted ones to within 1e-9, the tie
// tolerance of the spec.
constexpr double shiftTolerance = 1e-9;

const char* const pitchClassName[12] = {"C", "C#", "D", "D#", "E", "F",
	"F#", "G", "G#", "A", "A#", "B"};

QString keyName(int tonic, KeyMode mode)
{
	return QString(pitchClassName[tonic]) + (mode == KeyMode::Major ? " major" : " minor");
}

QString number(double value)
{
	return QString::number(value, 'f', 6);
}

bool near(double actual, double expected, double tolerance)
{
	return std::fabs(actual - expected) <= tolerance;
}

KeyedNote note(int key, int length = 8)
{
	return KeyedNote{key, length};
}

// A chord as the caller would hand it over: root, third and fifth, every note of
// `length` ticks. The progressions named in the spec are named by their roots;
// the notes that go into the histogram are the triads on those roots.
std::vector<KeyedNote> triad(int root, KeyMode mode, int length = 8)
{
	const int third = mode == KeyMode::Major ? 4 : 3;
	return {note(root, length), note(root + third, length), note(root + 7, length)};
}

std::vector<KeyedNote> progression(const std::vector<std::pair<int, KeyMode>>& chords)
{
	std::vector<KeyedNote> notes;
	for (const auto& chord : chords)
	{
		const std::vector<KeyedNote> part = triad(chord.first, chord.second);
		notes.insert(notes.end(), part.begin(), part.end());
	}
	return notes;
}

// Every key number from 60 to 71, one note each of `length`.
std::vector<KeyedNote> chromatic(int length = 8)
{
	std::vector<KeyedNote> notes;
	for (int key = 60; key <= 71; ++key)
	{
		notes.push_back(note(key, length));
	}
	return notes;
}

std::vector<KeyedNote> shifted(const std::vector<KeyedNote>& notes, int by)
{
	std::vector<KeyedNote> result = notes;
	for (KeyedNote& n : result)
	{
		n.key += by;
	}
	return result;
}

std::vector<KeyedNote> scaled(const std::vector<KeyedNote>& notes, int by)
{
	std::vector<KeyedNote> result = notes;
	for (KeyedNote& n : result)
	{
		n.length *= by;
	}
	return result;
}

//! Fails naming `what`, the actual and the wanted key and both scores, so a
//! failing run says which of the two candidates went wrong.
void checkKey(const std::optional<KeyEstimate>& estimate, int tonic, KeyMode mode, double score,
	const QString& what)
{
	QVERIFY2(estimate.has_value(), qPrintable(what + ": no key, want " + keyName(tonic, mode)));
	QVERIFY2(estimate->tonic == tonic && estimate->mode == mode,
		qPrintable(what + ": key " + keyName(estimate->tonic, estimate->mode) + " "
			+ number(estimate->score) + ", want " + keyName(tonic, mode) + " " + number(score)));
	QVERIFY2(near(estimate->score, score, scoreTolerance),
		qPrintable(what + ": score " + number(estimate->score) + ", want " + number(score)));
}

void checkRunnerUp(const std::optional<KeyEstimate>& estimate, int tonic, KeyMode mode,
	double score, const QString& what)
{
	QVERIFY2(estimate.has_value(), qPrintable(what + ": no key at all, want runner-up "
		+ keyName(tonic, mode)));
	QVERIFY2(estimate->runnerUpTonic == tonic && estimate->runnerUpMode == mode,
		qPrintable(what + ": runner-up " + keyName(estimate->runnerUpTonic, estimate->runnerUpMode)
			+ " " + number(estimate->runnerUpScore) + ", want " + keyName(tonic, mode)
			+ " " + number(score)));
	QVERIFY2(near(estimate->runnerUpScore, score, scoreTolerance),
		qPrintable(what + ": runner-up score " + number(estimate->runnerUpScore) + ", want "
			+ number(score)));
}

void checkNoKey(const std::optional<KeyEstimate>& estimate, const QString& what)
{
	QVERIFY2(!estimate.has_value(), qPrintable(what + ": got "
		+ (estimate.has_value()
			? keyName(estimate->tonic, estimate->mode) + " " + number(estimate->score)
			: QString()) + ", want no key"));
}

QString estimateText(const std::optional<KeyEstimate>& estimate)
{
	if (!estimate.has_value())
	{
		return QString("no key");
	}
	return keyName(estimate->tonic, estimate->mode) + " " + number(estimate->score)
		+ ", runner-up " + keyName(estimate->runnerUpTonic, estimate->runnerUpMode) + " "
		+ number(estimate->runnerUpScore);
}

//! The two answers have to agree on both candidates and, within `tolerance`, on both
//! scores; `what` names the property that makes them comparable. The tests of the unit
//! of the lengths and of the order of the notes pass 0.0: there the very same
//! arithmetic runs over the very same numbers, so the result may not move by one bit.
void checkSame(const std::optional<KeyEstimate>& actual, const std::optional<KeyEstimate>& want,
	double tolerance, const QString& what)
{
	if (!want.has_value() || !actual.has_value())
	{
		QVERIFY2(actual.has_value() == want.has_value(),
			qPrintable(what + ": " + estimateText(actual) + ", want " + estimateText(want)));
		return;
	}
	QVERIFY2(actual->tonic == want->tonic && actual->mode == want->mode
			&& near(actual->score, want->score, tolerance)
			&& actual->runnerUpTonic == want->runnerUpTonic
			&& actual->runnerUpMode == want->runnerUpMode
			&& near(actual->runnerUpScore, want->runnerUpScore, tolerance),
		qPrintable(what + ": " + estimateText(actual) + ", want " + estimateText(want)));
}

void checkSameExactly(const std::optional<KeyEstimate>& actual,
	const std::optional<KeyEstimate>& want, const QString& what)
{
	checkSame(actual, want, 0.0, what);
}

} // namespace

class EstimateKeyTest : public QObject
{
	Q_OBJECT

private slots:
	void major_and_minor_progressions_get_their_key();
	void scales_and_melodies_get_their_key();
	void transposing_the_notes_rotates_the_answer();
	void the_length_of_a_note_weights_its_pitch_class();
	void pitch_classes_wrap_over_octaves_and_negative_keys();
	void empty_input_and_an_all_equal_histogram_give_no_result();
	void ties_resolve_by_the_candidate_order();
	void a_transposed_tie_may_keep_the_reported_tonic();
	void huge_lengths_and_note_order_change_nothing();
	void adding_a_chromatic_set_changes_nothing();
	void the_result_is_a_possible_one_and_deterministic();
};

void EstimateKeyTest::major_and_minor_progressions_get_their_key()
{
	// C major - F major - G major - C major, every note of every triad 8 ticks.
	const std::vector<KeyedNote> CFGC = progression({{60, KeyMode::Major}, {65, KeyMode::Major},
		{67, KeyMode::Major}, {72, KeyMode::Major}});
	checkKey(lmms::estimateKey(CFGC), 0, KeyMode::Major, 0.958946, "C-F-G-C");
	checkRunnerUp(lmms::estimateKey(CFGC), 7, KeyMode::Major, 0.744557, "C-F-G-C");

	// A minor - D minor - E minor - A minor.
	const std::vector<KeyedNote> minorRun = progression({{69, KeyMode::Minor}, {62, KeyMode::Minor},
		{64, KeyMode::Minor}, {57, KeyMode::Minor}});
	checkKey(lmms::estimateKey(minorRun), 9, KeyMode::Minor, 0.925855, "A-D-E-A minor");
	checkRunnerUp(lmms::estimateKey(minorRun), 0, KeyMode::Major, 0.651717, "A-D-E-A minor");

	// ii-V-i in C: D minor, G major, C major.
	const std::vector<KeyedNote> iiViI = progression({{62, KeyMode::Minor}, {67, KeyMode::Major},
		{60, KeyMode::Major}});
	checkKey(lmms::estimateKey(iiViI), 7, KeyMode::Major, 0.881014, "ii-V-i in C");
	checkRunnerUp(lmms::estimateKey(iiViI), 0, KeyMode::Major, 0.672587, "ii-V-i in C");

	// The same four chords with the C major triad twice.
	const std::vector<KeyedNote> iiViIiTwice = progression({{62, KeyMode::Minor},
		{67, KeyMode::Major}, {60, KeyMode::Major}, {60, KeyMode::Major}});
	checkKey(lmms::estimateKey(iiViIiTwice), 7, KeyMode::Major, 0.876784, "ii-V-i with C twice");
	checkRunnerUp(lmms::estimateKey(iiViIiTwice), 0, KeyMode::Major, 0.846437,
		"ii-V-i with C twice");

	// G major - C major - D major - G major: the same notes as C-F-G-C, transposed,
	// so the same two scores, rotated.
	const std::vector<KeyedNote> GCDC = progression({{55, KeyMode::Major}, {60, KeyMode::Major},
		{62, KeyMode::Major}, {55, KeyMode::Major}});
	checkKey(lmms::estimateKey(GCDC), 7, KeyMode::Major, 0.958946, "G-C-D-G");
	checkRunnerUp(lmms::estimateKey(GCDC), 2, KeyMode::Major, 0.744557, "G-C-D-G");
	const std::optional<KeyEstimate> cfgc = lmms::estimateKey(CFGC);
	const std::optional<KeyEstimate> gcdc = lmms::estimateKey(GCDC);
	QVERIFY2(near(gcdc->score - cfgc->score, 0.0, shiftTolerance), "G-C-D-G does not score like C-F-G-C");

	// D minor - G minor - B flat major - F major.
	const std::vector<KeyedNote> minorTurn = progression({{62, KeyMode::Minor}, {55, KeyMode::Minor},
		{58, KeyMode::Major}, {53, KeyMode::Major}});
	checkKey(lmms::estimateKey(minorTurn), 2, KeyMode::Minor, 0.934168, "D-G-Bb-F");
	checkRunnerUp(lmms::estimateKey(minorTurn), 5, KeyMode::Major, 0.791313, "D-G-Bb-F");
}

void EstimateKeyTest::scales_and_melodies_get_their_key()
{
	const std::vector<KeyedNote> cMajorScale = {note(60), note(62), note(64), note(65), note(67),
		note(69), note(71), note(72)};
	checkKey(lmms::estimateKey(cMajorScale), 0, KeyMode::Major, 0.901352, "C major scale");
	checkRunnerUp(lmms::estimateKey(cMajorScale), 9, KeyMode::Minor, 0.756305, "C major scale");

	// One C of 32 ticks on top of the scale: with the published profile the bare
	// scale is already C major, so the extra C of 32 changes the score - 0.834086
	// against the scale's own 0.901352 - and leaves the runner-up as the A minor the
	// old profile used to answer the scale with.
	std::vector<KeyedNote> weightedScale = cMajorScale;
	weightedScale.push_back(note(60, 32));
	checkKey(lmms::estimateKey(weightedScale), 0, KeyMode::Major, 0.834086, "C major scale + C of 32");
	checkRunnerUp(lmms::estimateKey(weightedScale), 0, KeyMode::Minor, 0.626547,
		"C major scale + C of 32");

	// The same melody with the first note held 4 times as long, and with all notes
	// equally long: the same key, a different score, because the length weighs the
	// pitch class and the note count does not.
	const std::vector<KeyedNote> longMelody = {note(60, 32), note(64), note(67), note(65), note(62),
		note(60)};
	const std::vector<KeyedNote> evenMelody = {note(60), note(64), note(67), note(65), note(62),
		note(60)};
	checkKey(lmms::estimateKey(longMelody), 0, KeyMode::Major, 0.850176, "melody, first note 32");
	checkKey(lmms::estimateKey(evenMelody), 0, KeyMode::Major, 0.914226, "melody, equal lengths");
	QVERIFY2(lmms::estimateKey(longMelody)->score != lmms::estimateKey(evenMelody)->score,
		"the lengths did not change the score");
}

void EstimateKeyTest::transposing_the_notes_rotates_the_answer()
{
	const std::vector<std::vector<KeyedNote>> fixtures = {
		progression({{60, KeyMode::Major}, {65, KeyMode::Major}, {67, KeyMode::Major},
			{72, KeyMode::Major}}),
		progression({{69, KeyMode::Minor}, {62, KeyMode::Minor}, {64, KeyMode::Minor},
			{57, KeyMode::Minor}}),
		{note(60), note(62), note(64), note(65), note(67), note(69), note(71), note(72)},
		progression({{62, KeyMode::Minor}, {55, KeyMode::Minor}, {58, KeyMode::Major},
			{53, KeyMode::Major}}),
	};

	for (const std::vector<KeyedNote>& fixture : fixtures)
	{
		const std::optional<KeyEstimate> original = lmms::estimateKey(fixture);
		QVERIFY2(original.has_value(), "fixture without a key");

		for (int by = 1; by <= 11; ++by)
		{
			const std::optional<KeyEstimate> moved = lmms::estimateKey(shifted(fixture, by));
			QVERIFY2(moved.has_value(), "transposed fixture without a key");
			const QString what = "transposed by " + QString::number(by);

			// The winner and the runner-up move a full `by` pitch classes and keep
			// their mode: none of these four fixtures has a tied winner, so the
			// shift is exact.
			QVERIFY2(moved->tonic == (original->tonic + by) % 12 && moved->mode == original->mode,
				qPrintable(what + ": key " + keyName(moved->tonic, moved->mode) + ", want "
					+ keyName((original->tonic + by) % 12, original->mode)));
			QVERIFY2(moved->runnerUpTonic == (original->runnerUpTonic + by) % 12
					&& moved->runnerUpMode == original->runnerUpMode,
				qPrintable(what + ": runner-up " + keyName(moved->runnerUpTonic, moved->runnerUpMode)
					+ ", want " + keyName((original->runnerUpTonic + by) % 12,
						original->runnerUpMode)));

			// Transposing only rotates the table of 24 scores: both scores stay.
			QVERIFY2(near(moved->score, original->score, shiftTolerance),
				qPrintable(what + ": score " + number(moved->score) + ", want "
					+ number(original->score)));
			QVERIFY2(near(moved->runnerUpScore, original->runnerUpScore, shiftTolerance),
				qPrintable(what + ": runner-up score " + number(moved->runnerUpScore)
					+ ", want " + number(original->runnerUpScore)));
		}
	}
}

void EstimateKeyTest::the_length_of_a_note_weights_its_pitch_class()
{
	// One note of 32 ticks in a pitch class weighs exactly as four notes of 8 ticks
	// there, so the two note lists give the same answer down to the last bit.
	const std::vector<KeyedNote> fourShort = {note(60), note(60), note(60), note(60), note(65),
		note(67)};
	const std::vector<KeyedNote> oneLong = {note(60, 32), note(65), note(67)};
	const std::optional<KeyEstimate> shortWay = lmms::estimateKey(fourShort);
	const std::optional<KeyEstimate> longWay = lmms::estimateKey(oneLong);
	QVERIFY(shortWay.has_value());
	QVERIFY(longWay.has_value());
	checkSameExactly(longWay, shortWay, "one note of 32 vs four of 8");

	// A note of length 0 or less is skipped outright: it changes nothing, not even
	// when its pitch class is otherwise unused (63, 70 and 79 are not in C-F-G-C).
	const std::vector<KeyedNote> C_F_G_C = progression({{60, KeyMode::Major}, {65, KeyMode::Major},
		{67, KeyMode::Major}, {72, KeyMode::Major}});
	const std::vector<KeyedNote> withDeadNotes = [&C_F_G_C]() {
		std::vector<KeyedNote> notes = C_F_G_C;
		notes.push_back(note(63, 0));
		notes.push_back(note(70, -8));
		notes.push_back(note(79, -1));
		return notes;
	}();
	checkSameExactly(lmms::estimateKey(withDeadNotes), lmms::estimateKey(C_F_G_C),		"notes of length 0 or less");

	// And a note list whose lengths are all 0 or less carries nothing at all.
	checkNoKey(lmms::estimateKey({note(60, 0), note(64, -8), note(67, -1)}), "only dead lengths");
}

void EstimateKeyTest::pitch_classes_wrap_over_octaves_and_negative_keys()
{
	// Keys 12 apart are the same pitch class, whatever the octave.
	const std::optional<KeyEstimate> spread = lmms::estimateKey({note(-12), note(0), note(12),
		note(24)});
	const std::optional<KeyEstimate> single = lmms::estimateKey({note(0)});
	checkSameExactly(spread, single, "keys 12 apart are one pitch class");
	checkKey(spread, 0, KeyMode::Major, 0.684473, "keys -12, 0, 12, 24");
	checkRunnerUp(spread, 0, KeyMode::Minor, 0.684191, "keys -12, 0, 12, 24");

	// A negative key number wraps the same way a positive one does: -1 is B, like
	// 71, and not pitch class -1.
	checkSameExactly(lmms::estimateKey({note(-1)}), lmms::estimateKey({note(71)}), "key -1 vs key 71");
	checkSameExactly(lmms::estimateKey({note(-13)}), lmms::estimateKey({note(71)}), "key -13 vs key 71");
	const std::optional<KeyEstimate> b = lmms::estimateKey({note(-1)});
	checkKey(b, 11, KeyMode::Major, 0.684473, "key -1");
	checkRunnerUp(b, 11, KeyMode::Minor, 0.684191, "key -1");
}

void EstimateKeyTest::empty_input_and_an_all_equal_histogram_give_no_result()
{
	checkNoKey(lmms::estimateKey({}), "empty note list");
	checkNoKey(lmms::estimateKey({note(60, 0), note(62, 0)}), "all lengths 0");
	checkNoKey(lmms::estimateKey({note(60, -8), note(62, -8), note(64, -8)}), "all lengths negative");

	// One note of every key number 60 to 71 at equal lengths weighs all 12 pitch
	// classes alike: there is nothing to correlate against a profile.
	checkNoKey(lmms::estimateKey(chromatic()), "chromatic scale, equal lengths");
	// The same holds when the equal weights come out of different lengths, as long
	// as they end up equal.
	// Equal weights can come out of any split over octaves and note lengths: here
	// every pitch class gets 16 ticks from one octave and 8 from the next.
	std::vector<KeyedNote> uneven;
	for (int key = 60; key <= 71; ++key)
	{
		uneven.push_back(note(key, key % 2 == 0 ? 16 : 8));
		uneven.push_back(note(key + 12, key % 2 == 0 ? 8 : 16));
	}
	checkNoKey(lmms::estimateKey(uneven), "equal weights from uneven note lengths");

	// One extra note in a single pitch class breaks the tie and gives an answer.
	std::vector<KeyedNote> oneExtra = chromatic();
	oneExtra.push_back(note(60));
	checkKey(lmms::estimateKey(oneExtra), 0, KeyMode::Major, 0.684473, "chromatic + one C");
	checkRunnerUp(lmms::estimateKey(oneExtra), 0, KeyMode::Minor, 0.684191, "chromatic + one C");
}

void EstimateKeyTest::ties_resolve_by_the_candidate_order()
{
	// A single pitch class: the published major profile has its 6.35 at the tonic and
	// nowhere else, so the major of the note's own tonic is the answer a lone note
	// gets and its minor the runner-up - 2.81e-04 below, far outside scoreTolerance,
	// so this pair is not a tie and the candidate order has nothing to decide.
	const std::optional<KeyEstimate> c = lmms::estimateKey({note(60)});
	checkKey(c, 0, KeyMode::Major, 0.684473, "one note C");
	checkRunnerUp(c, 0, KeyMode::Minor, 0.684191, "one note C");
	QVERIFY2(std::fabs(c->score - c->runnerUpScore) > 1e-9, "one note C reported as a tie");

	// Pitch class 11: the same shape one note up, tonic 11 this time.
	const std::optional<KeyEstimate> b = lmms::estimateKey({note(71)});
	checkKey(b, 11, KeyMode::Major, 0.684473, "one note B");
	checkRunnerUp(b, 11, KeyMode::Minor, 0.684191, "one note B");
	QVERIFY2(std::fabs(b->score - b->runnerUpScore) > 1e-9, "one note B reported as a tie");

	// C and F# at equal lengths: the majors of the two tonics line the very same two
	// entries of the profile - profile[0] and profile[6], the same sum either way -
	// up against the very same two equal weights, so they tie at the top and the
	// earlier candidate wins. The two minors tie among themselves, lower down.
	const std::optional<KeyEstimate> tritone = lmms::estimateKey({note(60), note(66)});
	checkKey(tritone, 0, KeyMode::Major, 0.337232, "C + F#");
	checkRunnerUp(tritone, 6, KeyMode::Major, 0.337232, "C + F#");
	QVERIFY2(std::fabs(tritone->score - tritone->runnerUpScore) <= 1e-9,
		"C + F# is not reported as a tie");

	// The whole-tone scale: the six majors of the even tonics tie at the top, and
	// candidate order picks C.
	const std::optional<KeyEstimate> wholeTone = lmms::estimateKey({note(60), note(62), note(64),
		note(66), note(68), note(70)});
	checkKey(wholeTone, 0, KeyMode::Major, 0.067952, "whole-tone scale");
	checkRunnerUp(wholeTone, 2, KeyMode::Major, 0.067952, "whole-tone scale");
	QVERIFY2(std::fabs(wholeTone->score - wholeTone->runnerUpScore) <= 1e-9,
		"the whole-tone scale is not reported as a tie");
}

void EstimateKeyTest::a_transposed_tie_may_keep_the_reported_tonic()
{
	// A single note transposed by 7: neither the winner nor the runner-up is tied
	// here, so both move with the notes - 7 major over 7 minor, exactly as 0 major
	// stands over 0 minor for the note itself.
	const std::optional<KeyEstimate> seventh = lmms::estimateKey({note(60 + 7)});
	checkKey(seventh, 7, KeyMode::Major, 0.684473, "single note transposed by 7");
	checkRunnerUp(seventh, 7, KeyMode::Minor, 0.684191, "single note transposed by 7");

	// C + F# transposed by 6 is the same pair of pitch classes again, so the answer
	// is the one it already was.
	const std::optional<KeyEstimate> original = lmms::estimateKey({note(60), note(66)});
	const std::optional<KeyEstimate> bySix = lmms::estimateKey(shifted({note(60), note(66)}, 6));
	checkSameExactly(bySix, original, "C + F# transposed by 6");
	checkKey(bySix, 0, KeyMode::Major, 0.337232, "C + F# transposed by 6");
}

void EstimateKeyTest::huge_lengths_and_note_order_change_nothing()
{
	const std::vector<KeyedNote> C_F_G_C = progression({{60, KeyMode::Major}, {65, KeyMode::Major},
		{67, KeyMode::Major}, {72, KeyMode::Major}});

	// Every length times 100000000: a pitch class then weighs 1.6e9, far past 2^31,
	// and the answer may not move by one bit - the weights are only ever a ratio.
	const std::vector<KeyedNote> huge = scaled(C_F_G_C, 100000000);
	checkSameExactly(lmms::estimateKey(huge), lmms::estimateKey(C_F_G_C), "every length * 100000000");
	const std::optional<KeyEstimate> hugeEstimate = lmms::estimateKey(huge);
	checkKey(hugeEstimate, 0, KeyMode::Major, 0.958946, "C-F-G-C with lengths * 1e8");
	checkRunnerUp(hugeEstimate, 7, KeyMode::Major, 0.744557, "C-F-G-C with lengths * 1e8");

	// The histogram is a sum, so the order of the notes is irrelevant.
	std::vector<KeyedNote> shuffled = C_F_G_C;
	std::reverse(shuffled.begin(), shuffled.end());
	std::rotate(shuffled.begin(), shuffled.begin() + 7, shuffled.end());
	checkSameExactly(lmms::estimateKey(shuffled), lmms::estimateKey(C_F_G_C), "notes in another order");

	// A length that is only huge for one pitch class does not swamp the rest either.
	std::vector<KeyedNote> oneHuge = C_F_G_C;
	oneHuge[0].length = 2000000000;
	QVERIFY(lmms::estimateKey(oneHuge).has_value());
}

void EstimateKeyTest::adding_a_chromatic_set_changes_nothing()
{
	// A Pearson r does not care about the same weight added to every pitch class, so
	// C-F-G-C with one note of every key number 60 to 71 on top gives the same key and
	// the same two scores as C-F-G-C on its own.
	const std::vector<KeyedNote> C_F_G_C = progression({{60, KeyMode::Major}, {65, KeyMode::Major},
		{67, KeyMode::Major}, {72, KeyMode::Major}});
	const std::vector<KeyedNote> withChromatic = [&C_F_G_C]() {
		std::vector<KeyedNote> notes = C_F_G_C;
		const std::vector<KeyedNote> all = chromatic();
		notes.insert(notes.end(), all.begin(), all.end());
		return notes;
	}();
	// Adding a constant to every pitch class leaves a Pearson r the same number
	// mathematically but changes the intermediate sums the correlation runs over, so
	// here the scores agree to far better than 1e-9 rather than to the last bit.
	checkSame(lmms::estimateKey(withChromatic), lmms::estimateKey(C_F_G_C), shiftTolerance,
		"C-F-G-C with a chromatic set on top");

	// Same for a chromatic set at another length, which is the same constant per
	// pitch class scaled.
	std::vector<KeyedNote> withChromatic16 = C_F_G_C;
	const std::vector<KeyedNote> all16 = chromatic(16);
	withChromatic16.insert(withChromatic16.end(), all16.begin(), all16.end());
	checkSame(lmms::estimateKey(withChromatic16), lmms::estimateKey(C_F_G_C), shiftTolerance,
		"C-F-G-C with a chromatic set of 16s on top");
}

void EstimateKeyTest::the_result_is_a_possible_one_and_deterministic()
{
	const std::vector<std::vector<KeyedNote>> fixtures = {
		{note(60)},
		progression({{60, KeyMode::Major}, {65, KeyMode::Major}, {67, KeyMode::Major},
			{72, KeyMode::Major}}),
		{note(60), note(62), note(64), note(65), note(67), note(69), note(71), note(72)},
		{note(60), note(66)},
		{note(-1), note(60, 32), note(64, 4)},
	};

	for (const std::vector<KeyedNote>& fixture : fixtures)
	{
		const std::optional<KeyEstimate> first = lmms::estimateKey(fixture);
		QVERIFY2(first.has_value(), "fixture without a key");

		// Both scores are Pearson correlations.
		QVERIFY2(first->score >= -1.0 - 1e-12 && first->score <= 1.0 + 1e-12,
			qPrintable("score out of [-1, 1]: " + number(first->score)));
		QVERIFY2(first->runnerUpScore >= -1.0 - 1e-12 && first->runnerUpScore <= 1.0 + 1e-12,
			qPrintable("runner-up score out of [-1, 1]: " + number(first->runnerUpScore)));

		// The runner-up never beats the winner and is always a different candidate.
		QVERIFY2(first->runnerUpScore <= first->score + 1e-9,
			qPrintable("runner-up " + number(first->runnerUpScore) + " above winner "
				+ number(first->score)));
		QVERIFY2(first->tonic != first->runnerUpTonic || first->mode != first->runnerUpMode,
			"the runner-up is the winner again");

		// Both tonics are pitch classes.
		QVERIFY2(first->tonic >= 0 && first->tonic < 12, "tonic outside 0..11");
		QVERIFY2(first->runnerUpTonic >= 0 && first->runnerUpTonic < 12,
			"runner-up tonic outside 0..11");

		// The function is a function of its argument.
		checkSameExactly(lmms::estimateKey(fixture), first, "the same notes twice");
	}
}

QTEST_GUILESS_MAIN(EstimateKeyTest)

#include "EstimateKeyTest.moc"
