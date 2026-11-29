/*
 * QuantizeNotesTest.cpp - unit tests for lmms::quantizeNotes()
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

#include <QString>
#include <QStringList>
#include <QtTest>

#include <initializer_list>
#include <vector>

#include "QuantizeNotes.h"

namespace {

lmms::NoteInTicks note(int position, int length, int key = 60, int volume = 100)
{
	return lmms::NoteInTicks{position, length, key, volume};
}

// A QStringList written as a call, so its commas cannot be read as QCOMPARE's.
QStringList strings(std::initializer_list<const char*> items)
{
	QStringList out;
	for (const char* item : items)
	{
		out << QString::fromLatin1(item);
	}
	return out;
}

// The same for QStrings.
QStringList qs(std::initializer_list<QString> items)
{
	return QStringList(items);
}

// Notes as a list of "position,length,key,volume" strings, so a whole result and
// the order of the notes can be compared in one QCOMPARE.
QStringList describe(const std::vector<lmms::NoteInTicks>& notes)
{
	QStringList out;
	for (const lmms::NoteInTicks& n : notes)
	{
		out << QStringLiteral("%1,%2,%3,%4").arg(n.position).arg(n.length).arg(n.key).arg(n.volume);
	}
	return out;
}

// The positions of `notes` as strings, for checks that only care about the starts.
QStringList startsOf(const std::vector<lmms::NoteInTicks>& notes)
{
	QStringList out;
	for (const lmms::NoteInTicks& n : notes)
	{
		out << QString::number(n.position);
	}
	return out;
}

} // namespace

class QuantizeNotesTest : public QObject
{
	Q_OBJECT

private slots:
	void strength_zero_changes_nothing()
	{
		const std::vector<lmms::NoteInTicks> notes = {
			note(1, 30), note(11, 30), note(12, 30), note(13, 30), note(25, 0), note(1000, 7),
		};
		// Strength 0: not a single note moves, and the lengths are left as given.
		const auto result = lmms::quantizeNotes(notes, 24, 0);
		QVERIFY(result.has_value());
		QCOMPARE(describe(*result), describe(notes));

		// The only thing strength 0 still does is the clamps of rules 3 and 4.
		const auto clamped = lmms::quantizeNotes({note(-50, 40), note(0, 40)}, 48, 0);
		QVERIFY(clamped.has_value());
		QCOMPARE(describe(*clamped), strings({"0,40,60,100", "0,40,60,100"}));

		// A length of 0 stays exactly 0 when quantizeLength is false, whatever the
		// strength; its start moves as usual (50 with a grid of 48: line 48).
		QCOMPARE(describe(lmms::quantizeNotes({note(50, 0)}, 48, 0).value()),
			strings({"50,0,60,100"}));
		QCOMPARE(describe(lmms::quantizeNotes({note(50, 0)}, 48, 33).value()),
			strings({"49,0,60,100"}));
		QCOMPARE(describe(lmms::quantizeNotes({note(50, 0)}, 48, 100).value()),
			strings({"48,0,60,100"}));
	}

	void halfway_ticks_move_to_the_larger_line()
	{
		// A tick exactly halfway between two lines goes to the larger line, also for
		// a negative position (-24 with a grid of 48 goes to 0, never to -48).
		const auto up = lmms::quantizeNotes(
			{note(24, 10), note(72, 10), note(-24, 10), note(48, 10), note(0, 10)}, 48, 100);
		QVERIFY(up.has_value());
		QCOMPARE(describe(*up), strings({
			"48,10,60,100", "96,10,60,100", "0,10,60,100", "48,10,60,100", "0,10,60,100"}));

		const auto other = lmms::quantizeNotes({note(12, 10), note(36, 10), note(8, 10)}, 24, 100);
		QVERIFY(other.has_value());
		QCOMPARE(startsOf(*other), strings({"24", "48", "0"})); // 12 and 36 move up, 8 is nearer 0
		QCOMPARE(describe(lmms::quantizeNotes({note(8, 10)}, 16, 100).value()),
			strings({"16,10,60,100"}));

		// Halfway at an intermediate strength: toward the larger line, and no further.
		const auto half = lmms::quantizeNotes({note(24, 10)}, 48, 50);
		QVERIFY(half.has_value());
		QCOMPARE(describe(*half), strings({"36,10,60,100"}));
	}

	void strength_100_puts_every_start_exactly_on_the_grid()
	{
		const std::vector<lmms::NoteInTicks> notes = {
			note(1, 5), note(11, 5), note(12, 5), note(13, 5), note(25, 5), note(1000, 5),
		};
		const auto result = lmms::quantizeNotes(notes, 24, 100);
		QVERIFY(result.has_value());
		QCOMPARE(startsOf(*result), strings({"0", "0", "24", "24", "24", "1008"}));
		// The lengths are the given ones: quantizeLength defaults to false.
		QCOMPARE(describe(*result), strings({
			"0,5,60,100", "0,5,60,100", "24,5,60,100", "24,5,60,100", "24,5,60,100", "1008,5,60,100"}));

		// At strength 100, quantizing the result again changes nothing ...
		const auto again = lmms::quantizeNotes(*result, 24, 100);
		QVERIFY(again.has_value());
		QCOMPARE(describe(*again), describe(*result));
		// ... and the same call gives the same answer.
		QCOMPARE(describe(lmms::quantizeNotes(notes, 24, 100).value()), describe(*result));
	}

	void intermediate_strengths_round_the_scaled_move_half_up()
	{
		struct Case
		{
			int position;
			int grid;
			int strength;
			int expected;
			int line; // the nearest grid line, i.e. what strength 100 gives
		};
		const Case cases[] = {
			{50, 48, 50, 49, 48},   // move -2, half of it -1
			{50, 48, 33, 49, 48},   // -0.66 rounds to -1
			{51, 48, 25, 50, 48},   // move -3, -0.75 rounds to -1
			{47, 48, 50, 48, 48},   // move +1, half a tick rounds up to +1
			{100, 48, 99, 96, 96},  // -3.96 lands on the line
			{100, 48, 1, 100, 96},  // -0.04: nothing moves
			{37, 16, 50, 35, 32},   // move -5, -2.5 rounds up to -2, not to -3
			{23, 48, 50, 12, 0},    // move -23, -11.5 rounds up to -11
			{0, 48, 50, 0, 0},
		};
		for (const Case& c : cases)
		{
			const auto result = lmms::quantizeNotes({note(c.position, 10)}, c.grid, c.strength);
			QVERIFY2(result.has_value(), qPrintable(QStringLiteral("no result for %1/%2/%3")
				.arg(c.position).arg(c.grid).arg(c.strength)));
			QCOMPARE(describe(*result), qs({QStringLiteral("%1,10,60,100").arg(c.expected)}));
			QCOMPARE(startsOf(lmms::quantizeNotes({note(c.position, 10)}, c.grid, 100).value()),
				qs({QString::number(c.line)}));

			// Toward the line (or not at all) and never past it.
			const qint64 distance = qint64(c.line) - c.position;
			const qint64 moved = qint64(c.expected) - c.position;
			QVERIFY2(qAbs(moved) <= qAbs(distance)
					&& (moved == 0 || (moved > 0) == (distance > 0)),
				qPrintable(QStringLiteral("%1 with grid %2 at strength %3 moved past its line %4")
					.arg(c.position).arg(c.grid).arg(c.strength).arg(c.line)));
		}
	}

	void negative_positions_never_land_below_zero()
	{
		// -50 with a grid of 48: the nearest line is -48, and rule 3 clamps that to 0.
		for (const int strength : {0, 1, 50, 100})
		{
			const auto result = lmms::quantizeNotes({note(-50, 40)}, 48, strength);
			QVERIFY2(result.has_value(), "a negative position is not an error");
			QCOMPARE(describe(*result), strings({"0,40,60,100"}));
		}
		// Nothing ever ends below 0, whatever the position, grid or strength.
		const std::vector<lmms::NoteInTicks> notes = {
			note(-1, 1), note(-47, 1), note(-48, 1), note(-49, 1), note(-1000, 1),
		};
		for (const int strength : {0, 7, 25, 50, 75, 99, 100})
		{
			for (const int grid : {1, 3, 8, 48, 192, 384})
			{
				const auto result = lmms::quantizeNotes(notes, grid, strength);
				QVERIFY(result.has_value());
				for (const lmms::NoteInTicks& n : *result)
				{
					QVERIFY2(n.position >= 0, qPrintable(QStringLiteral("position %1 with grid %2 "
						"at strength %3 is below 0").arg(n.position).arg(grid).arg(strength)));
				}
			}
		}
	}

	void order_count_key_and_volume_are_kept()
	{
		// Unsorted input, with repeated positions, lengths and keys.
		const std::vector<lmms::NoteInTicks> notes = {
			note(100, 10, 5, 50), note(7, 3, 60, 100), note(7, 3, 60, 100),
			note(7, 3, 61, 1), note(13, 9, 62, 0), note(0, 0, 0, 0),
		};
		const QStringList input = describe(notes);
		const auto result = lmms::quantizeNotes(notes, 24, 100);
		QVERIFY(result.has_value());
		QCOMPARE(static_cast<int>(result->size()), 6);
		QCOMPARE(describe(*result), strings({
			"96,10,5,50", "0,3,60,100", "0,3,60,100", "0,3,61,1", "24,9,62,0", "0,0,0,0"}));
		// The input vector is only read ...
		QCOMPARE(describe(notes), input);

		// ... also after a rejected call.
		QString error;
		QVERIFY(!lmms::quantizeNotes(notes, 0, 100, true, &error).has_value());
		QCOMPARE(describe(notes), input);
	}

	void length_is_never_quantized_to_zero()
	{
		// A length that would land on the line 0 becomes 1, at every strength.
		for (const int strength : {0, 50, 100})
		{
			const auto small = lmms::quantizeNotes(
				{note(100, 3), note(100, 0), note(100, 1), note(100, 20)}, 48, strength, true);
			QVERIFY(small.has_value());
			for (const lmms::NoteInTicks& n : *small)
			{
				QVERIFY2(n.length >= 1, qPrintable(QStringLiteral("length %1 with a grid of 48 at "
					"strength %2 is below 1").arg(n.length).arg(strength)));
			}
		}
		// A length of 3 with a grid of 48 becomes 1 at strength 100, and a length of 0
		// becomes 1 even at strength 0, where nothing else moves.
		QCOMPARE(describe(lmms::quantizeNotes({note(0, 3)}, 48, 100, true).value()),
			strings({"0,1,60,100"}));
		QCOMPARE(describe(lmms::quantizeNotes({note(0, 0)}, 48, 0, true).value()),
			strings({"0,1,60,100"}));
		// A length of 1 with a grid of 48 lands on the line 0 at strength 100, so it
		// becomes 1; a length of 20 at strength 50 keeps half of it (a move of -20 is
		// -10), and only reaches 1 when it actually gets to 0.
		QCOMPARE(describe(lmms::quantizeNotes({note(0, 1)}, 48, 100, true).value()),
			strings({"0,1,60,100"}));
		QCOMPARE(describe(lmms::quantizeNotes({note(0, 20)}, 48, 50, true).value()),
			strings({"0,10,60,100"}));
		QCOMPARE(describe(lmms::quantizeNotes({note(0, 20)}, 48, 100, true).value()),
			strings({"0,1,60,100"}));
		// A length already on a grid line stays there.
		QCOMPARE(describe(lmms::quantizeNotes({note(0, 24)}, 24, 100, true).value()),
			strings({"0,24,60,100"}));
	}

	void the_length_is_quantized_on_its_own()
	{
		// Never derived from the note's end tick: (23, 50) with a grid of 48 gives
		// (0, 48) at strength 100 and (12, 49) at strength 50.
		QCOMPARE(describe(lmms::quantizeNotes({note(23, 50)}, 48, 100, true).value()),
			strings({"0,48,60,100"}));
		QCOMPARE(describe(lmms::quantizeNotes({note(23, 50)}, 48, 50, true).value()),
			strings({"12,49,60,100"}));
		// Rule 2's rounding and its 64-bit product hold for the length too.
		QCOMPARE(describe(lmms::quantizeNotes({note(0, 37)}, 16, 50, true).value()),
			strings({"0,35,60,100"}));
		QCOMPARE(describe(lmms::quantizeNotes({note(0, 150000000)}, 100000000, 50, true).value()),
			strings({"0,175000000,60,100"}));
		// quantizeLength defaults to false: the lengths are exactly the given ones.
		QCOMPARE(describe(lmms::quantizeNotes({note(23, 50)}, 48, 100).value()),
			strings({"0,50,60,100"}));
		QCOMPARE(describe(lmms::quantizeNotes({note(23, 50)}, 48, 50).value()),
			strings({"12,50,60,100"}));
	}

	void grid_of_1_and_grids_larger_than_a_bar_are_accepted()
	{
		// With a grid of 1 every tick is on the grid; a negative position is still
		// clamped to 0.
		const auto every = lmms::quantizeNotes(
			{note(0, 1), note(1, 1), note(5, 1), note(-3, 1)}, 1, 100);
		QVERIFY(every.has_value());
		QCOMPARE(startsOf(*every), strings({"0", "1", "5", "0"}));
		// A grid of 384 is a legal two-bar grid (TimePos::ticksPerBar() is 192).
		const auto wide = lmms::quantizeNotes({note(100, 10), note(200, 10)}, 384, 100);
		QVERIFY(wide.has_value());
		QCOMPARE(startsOf(*wide), strings({"0", "384"}));
	}

	void invalid_grid_and_strength_are_rejected()
	{
		const std::vector<lmms::NoteInTicks> notes = {note(50, 20)};

		for (const int grid : {0, -1, -192})
		{
			QString error = QStringLiteral("unchanged");
			QVERIFY2(!lmms::quantizeNotes(notes, grid, 50, false, &error).has_value(),
				qPrintable(QStringLiteral("grid %1 was accepted").arg(grid)));
			QCOMPARE(error, QStringLiteral("grid must be at least 1 tick"));
		}
		for (const int strength : {-1, 101, -1000})
		{
			QString error = QStringLiteral("unchanged");
			QVERIFY2(!lmms::quantizeNotes(notes, 48, strength, false, &error).has_value(),
				qPrintable(QStringLiteral("strength %1 was accepted").arg(strength)));
			QCOMPARE(error, QStringLiteral("strength must be between 0 and 100"));
		}
		// When both are invalid, the grid message is the one reported.
		QString both;
		QVERIFY(!lmms::quantizeNotes(notes, 0, 200, false, &both).has_value());
		QCOMPARE(both, QStringLiteral("grid must be at least 1 tick"));
		QString bothNegative;
		QVERIFY(!lmms::quantizeNotes(notes, -48, -1, false, &bothNegative).has_value());
		QCOMPARE(bothNegative, QStringLiteral("grid must be at least 1 tick"));

		// A null error pointer is allowed and must not crash.
		QVERIFY(!lmms::quantizeNotes(notes, 0, 50).has_value());
		QVERIFY(!lmms::quantizeNotes(notes, 48, 101, true, nullptr).has_value());

		// Grid 1 and strengths 0 and 100 are accepted, and *error is left unchanged
		// on success.
		for (const int strength : {0, 100})
		{
			QString error = QStringLiteral("unchanged");
			const auto ok = lmms::quantizeNotes(notes, 1, strength, true, &error);
			QVERIFY2(ok.has_value(), qPrintable(QStringLiteral("strength %1 was rejected").arg(strength)));
			QCOMPARE(error, QStringLiteral("unchanged"));
		}
		QString successful = QStringLiteral("unchanged");
		QVERIFY(lmms::quantizeNotes(notes, 48, 50, true, &successful).has_value());
		QCOMPARE(successful, QStringLiteral("unchanged"));
	}

	void empty_input_gives_an_empty_result()
	{
		const std::vector<lmms::NoteInTicks> none;
		const auto result = lmms::quantizeNotes(none, 48, 50);
		QVERIFY(result.has_value());
		QCOMPARE(static_cast<int>(result->size()), 0);
		// The argument checks still apply to an empty list.
		QString error;
		QVERIFY(!lmms::quantizeNotes(none, 0, 50, false, &error).has_value());
		QCOMPARE(error, QStringLiteral("grid must be at least 1 tick"));
		QVERIFY(!lmms::quantizeNotes(none, 48, 101, false, &error).has_value());
		QCOMPARE(error, QStringLiteral("strength must be between 0 and 100"));
	}

	void no_note_ever_overshoots_its_grid_line()
	{
		// Over a wide sweep: positions stay >= 0, lengths stay >= 1, and the move is
		// always part of the way to the nearest line, never past it.
		for (const int grid : {1, 3, 8, 24, 48, 192, 384})
		{
			for (int position = -300; position <= 600; ++position)
			{
				// Rule 1 spelled out here on its own: the nearest line (division that
				// rounds toward -infinity), floored to 0 by rule 3.
				const int low = (position >= 0 ? position / grid : (position - grid + 1) / grid) * grid;
				const int nearest = 2 * (position - low) < grid ? low : low + grid;
				const auto onTheLine = lmms::quantizeNotes({note(position, 2)}, grid, 100);
				QVERIFY(onTheLine.has_value());
				const int line = (*onTheLine)[0].position;
				QCOMPARE(line, nearest < 0 ? 0 : nearest);

				for (const int strength : {0, 1, 25, 33, 50, 66, 99, 100})
				{
					const auto result = lmms::quantizeNotes({note(position, 2)}, grid, strength, true);
					QVERIFY(result.has_value());
					const int movedPosition = (*result)[0].position;
					QVERIFY2(movedPosition >= 0, qPrintable(QStringLiteral("%1 with grid %2 at "
						"strength %3 ended below 0").arg(position).arg(grid).arg(strength)));
					QVERIFY2((*result)[0].length >= 1, qPrintable(QStringLiteral("a length ended "
						"below 1 with grid %1 at strength %2").arg(grid).arg(strength)));
					const qint64 distance = qint64(line) - position;
					const qint64 movedDistance = qint64(movedPosition) - position;
					QVERIFY2(qAbs(movedDistance) <= qAbs(distance)
							&& (movedDistance == 0 || (movedDistance > 0) == (distance > 0)),
						qPrintable(QStringLiteral("%1 with grid %2 at strength %3 moved to %4, past "
							"its line %5").arg(position).arg(grid).arg(strength).arg(movedPosition)
							.arg(line)));
				}
			}
		}
	}
};

QTEST_GUILESS_MAIN(QuantizeNotesTest)
#include "QuantizeNotesTest.moc"
