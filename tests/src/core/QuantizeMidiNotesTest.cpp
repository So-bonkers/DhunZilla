/*
 * QuantizeMidiNotesTest.cpp - unit tests for lmms::quantizeNotes() on a
 *                             MidiFileNote list (seconds, strength as a fraction)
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

#include <cmath>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <vector>

#include "QuantizeMidiNotes.h"

namespace {

double nanValue()
{
	return std::numeric_limits<double>::quiet_NaN();
}

double infValue()
{
	return std::numeric_limits<double>::infinity();
}

double negInfValue()
{
	return -std::numeric_limits<double>::infinity();
}

lmms::MidiFileNote note(double start, double length, int key = 60, double velocity = 0.5, int channel = 0)
{
	return lmms::MidiFileNote{start, length, key, velocity, channel};
}

// Copies of `note` with exactly one field set to a non-finite value.
lmms::MidiFileNote badStart(lmms::MidiFileNote note, double value)
{
	note.start = value;
	return note;
}

lmms::MidiFileNote badLength(lmms::MidiFileNote note, double value)
{
	note.length = value;
	return note;
}

lmms::MidiFileNote badVelocity(lmms::MidiFileNote note, double value)
{
	note.velocity = value;
	return note;
}

// A double as the shortest decimal string that reads back as exactly that double,
// so comparing two of these compares the doubles exactly - a difference in the
// last bit shows up - and a failure message still reads well.
QString exact(double value)
{
	return QString::number(value, 'g', 17);
}

QStringList startsOf(const std::vector<lmms::MidiFileNote>& notes)
{
	QStringList out;
	for (const lmms::MidiFileNote& n : notes)
	{
		out << exact(n.start);
	}
	return out;
}

// The same for the expected starts, written as doubles: both sides of the
// comparison are then formatted the same way, so nothing depends on how many
// digits a literal happens to print as.
QStringList starts(std::initializer_list<double> values)
{
	QStringList out;
	for (const double value : values)
	{
		out << exact(value);
	}
	return out;
}

// The bits of a double as 16 hex digits.
QString bitsOf(double value)
{
	quint64 bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	return QString::number(bits, 16).rightJustified(16, QLatin1Char('0'));
}

// A note as "start-bits,length-bits,key,velocity-bits,channel": a bit-for-bit view
// of one note, so "unchanged" cannot hide a difference in the last bit.
QString bitPattern(const lmms::MidiFileNote& n)
{
	return QStringLiteral("%1,%2,%3,%4,%5")
		.arg(bitsOf(n.start), bitsOf(n.length))
		.arg(n.key)
		.arg(bitsOf(n.velocity))
		.arg(n.channel);
}

QStringList bitPatterns(const std::vector<lmms::MidiFileNote>& notes)
{
	QStringList out;
	for (const lmms::MidiFileNote& n : notes)
	{
		out << bitPattern(n);
	}
	return out;
}

// length, key, velocity and channel of every note - everything but start.
QStringList untouchedFields(const std::vector<lmms::MidiFileNote>& notes)
{
	QStringList out;
	for (const lmms::MidiFileNote& n : notes)
	{
		out << QStringLiteral("%1,%2,%3,%4")
			.arg(bitsOf(n.length))
			.arg(n.key)
			.arg(bitsOf(n.velocity))
			.arg(n.channel);
	}
	return out;
}

// The message a refused call sets, or "accepted" if it returns a list.
QString refusal(const std::vector<lmms::MidiFileNote>& notes, double bpm, double gridBeats, double strength)
{
	QString error = QStringLiteral("accepted");
	const auto result = lmms::quantizeNotes(notes, bpm, gridBeats, strength, &error);
	if (result.has_value())
	{
		return QStringLiteral("accepted");
	}
	return error;
}

QString noteMessage(int index)
{
	return QStringLiteral("note %1: start, length and velocity must be finite numbers").arg(index);
}

// Rule 1 spelled out here on its own, so the sweeps below have a line to compare
// against: `low` is the multiple of `step` at or below `start` (division rounding
// toward negative infinity), and a start exactly halfway takes the later line.
double lineOf(double start, double step)
{
	const double low = std::floor(start / step) * step;
	const double offset = start - low;
	return 2.0 * offset < step ? low : low + step;
}

// `count` ulps of slack below/above `value`, for the interval checks: rule 2's
// expression can round one bit outside the closed interval it lives in.
double ulpsBeyond(double value, double direction, int count)
{
	for (int i = 0; i < count; ++i)
	{
		value = std::nextafter(value, direction);
	}
	return value;
}

} // namespace

class QuantizeMidiNotesTest : public QObject
{
	Q_OBJECT

private slots:
	void strength_zero_changes_nothing_bit_for_bit()
	{
		// A list with the values the other fields are allowed to have here: 0.0 lengths,
		// a negative length, keys 0 and 127, velocities 0.0 and 1.0, channels 0 and 15,
		// and starts on a grid line, between two lines and exactly halfway. (Its starts
		// are all >= 0: rule 3 still clamps at strength 0, which the last check below is
		// about.)
		const std::vector<lmms::MidiFileNote> notes = {
			note(0.0, 0.0, 0, 0.0, 0),
			note(0.4, 1.5, 127, 1.0, 15),
			note(1.0, 0.0, 60, 0.5, 9),
			note(0.7, -2.5, 1, 1.0 / 127.0, 1),
			note(2.0, 0.75, 61, 1.0, 0),
			note(1.8, -0.0001, 126, 0.0, 15),
		};
		// 120 bpm, gridBeats 1: a step of 0.5 s, so most of these starts are off the
		// grid and would move at any strength above 0.
		const auto result = lmms::quantizeNotes(notes, 120.0, 1.0, 0.0);
		QVERIFY(result.has_value());
		QCOMPARE(static_cast<int>(result->size()), static_cast<int>(notes.size()));
		QCOMPARE(bitPatterns(*result), bitPatterns(notes));

		// Strength 0 is exact even for a start that is not exact in binary.
		const std::vector<lmms::MidiFileNote> inexact = {
			note(0.1, 1.0), note(1.0 / 3.0, 1.0), note(1e-300, 1.0), note(1e300, 1.0), note(0.3, 1.0),
		};
		const auto unchanged = lmms::quantizeNotes(inexact, 120.0, 0.5, 0.0);
		QVERIFY(unchanged.has_value());
		QCOMPARE(bitPatterns(*unchanged), bitPatterns(inexact));

		// The clamp of rule 3 is the only thing strength 0 still does: a negative start
		// lands on 0 although nothing else moves.
		const auto clamped = lmms::quantizeNotes(
			{note(-0.4, 1.0), note(-1000.0, 1.0), note(0.4, 1.0), note(-1e-300, 1.0)}, 120.0, 1.0, 0.0);
		QVERIFY(clamped.has_value());
		QCOMPARE(startsOf(*clamped), starts({0.0, 0.0, 0.4, 0.0}));
	}

	void strength_one_puts_every_start_on_a_grid_line()
	{
		// 96 bpm, gridBeats 0.5: a step of 0.5 * 60.0 / 96.0 = 0.3125 s.
		const auto eighth = lmms::quantizeNotes(
			{note(0.2, 1.0), note(0.35, 1.0), note(0.5, 1.0), note(1.0, 1.0), note(2.0, 1.0)},
			96.0, 0.5, 1.0);
		QVERIFY(eighth.has_value());
		QCOMPARE(startsOf(*eighth), starts({0.3125, 0.3125, 0.625, 0.9375, 1.875}));
		// The same step: 0.9 belongs to 0.9375, and 0.2 again to 0.3125.
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.9, 1.0)}, 96.0, 0.5, 1.0).value()), starts({0.9375}));

		// 240 bpm, gridBeats 3: a step of 3 * 60.0 / 240.0 = 0.75 s.
		const auto three = lmms::quantizeNotes(
			{note(0.25, 1.0), note(0.5, 1.0), note(1.0, 1.0), note(1.25, 1.0)}, 240.0, 3.0, 1.0);
		QVERIFY(three.has_value());
		QCOMPARE(startsOf(*three), starts({0.0, 0.75, 0.75, 1.5}));

		// 120 bpm, gridBeats 1: a step of 0.5 s.
		const auto beat = lmms::quantizeNotes(
			{note(0.1, 1.0), note(0.4, 1.0), note(1.3, 1.0), note(0.0, 1.0)}, 120.0, 1.0, 1.0);
		QVERIFY(beat.has_value());
		QCOMPARE(startsOf(*beat), starts({0.0, 0.5, 1.5, 0.0}));

		// A start already on a grid line stays exactly where it is (a step of 0.25 s).
		const auto onLine = lmms::quantizeNotes(
			{note(0.25, 1.0), note(0.5, 1.0), note(1.0, 1.0)}, 120.0, 0.5, 1.0);
		QVERIFY(onLine.has_value());
		QCOMPARE(startsOf(*onLine), starts({0.25, 0.5, 1.0}));
		// The start 0.125 in the middle of that grid is not on a line: it is exactly
		// halfway, so it goes up to 0.25.
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.125, 1.0)}, 120.0, 0.5, 1.0).value()), starts({0.25}));

		// gridBeats counts beats, not seconds: at 120 bpm gridBeats 2 is a step of 1 s,
		// so 0.75 goes to 1.0 - a step taken as 2 s would give 0.0 instead.
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.75, 1.0)}, 120.0, 2.0, 1.0).value()), starts({1.0}));
		// And the step does follow the tempo: with gridBeats 1, 0.4 goes to 0.0 at 60 bpm
		// (a step of 1 s) but to 0.5 at 120 bpm (a step of 0.5 s).
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.4, 1.0)}, 60.0, 1.0, 1.0).value()), starts({0.0}));
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.4, 1.0)}, 120.0, 1.0, 1.0).value()), starts({0.5}));

		// Quantizing an already quantized list changes nothing, bit for bit ...
		const auto again = lmms::quantizeNotes(*three, 240.0, 3.0, 1.0);
		QVERIFY(again.has_value());
		QCOMPARE(bitPatterns(*again), bitPatterns(*three));
		// ... and the same call twice gives the same bits.
		QCOMPARE(bitPatterns(lmms::quantizeNotes({note(0.25, 1.0), note(0.5, 1.0)}, 240.0, 3.0, 1.0).value()),
			bitPatterns({note(0.0, 1.0), note(0.75, 1.0)}));
	}

	void a_halfway_start_moves_to_the_later_line()
	{
		// 120 bpm, gridBeats 2: a step of 1 s. A start exactly halfway between two lines
		// goes to the larger one; below 0 that means -0.5 goes to 0.0, never to -1.0.
		const auto halfway = lmms::quantizeNotes(
			{note(0.5, 1.0), note(1.5, 1.0), note(2.5, 1.0), note(-0.5, 1.0)}, 120.0, 2.0, 1.0);
		QVERIFY(halfway.has_value());
		QCOMPARE(startsOf(*halfway), starts({1.0, 2.0, 3.0, 0.0}));

		// 240 bpm, gridBeats 1: a step of 0.25 s, and 0.375 is exactly halfway between
		// 0.25 and 0.5, so it goes to 0.5.
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.375, 1.0)}, 240.0, 1.0, 1.0).value()), starts({0.5}));
		// Halfway below 0: -1.5 with a 1 s step lies exactly between -2 and -1, its line
		// is -1.0, and rule 3 clamps that to 0.0 - never the -2.0 of the other line.
		QCOMPARE(startsOf(lmms::quantizeNotes({note(-1.5, 1.0)}, 120.0, 2.0, 1.0).value()), starts({0.0}));
		// Halfway at a quarter strength moves toward that later line: 0.5 with a 1 s step
		// at strength 0.25 is a quarter of the way from 0.5 to 1.0, i.e. 0.625.
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.5, 1.0)}, 120.0, 2.0, 0.25).value()), starts({0.625}));

		// Just off halfway decides the other way: 0.49 takes 0.0, 0.51 takes 1.0, and
		// below 0 -0.49 takes 0.0 while -0.51 takes -1.0, clamped to 0.0.
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.49, 1.0), note(0.51, 1.0)}, 120.0, 2.0, 1.0).value()),
			starts({0.0, 1.0}));
		const auto nearZero = lmms::quantizeNotes({note(-0.49, 1.0), note(-0.51, 1.0)}, 120.0, 2.0, 1.0);
		QVERIFY(nearZero.has_value());
		QCOMPARE(startsOf(*nearZero), starts({0.0, 0.0}));
		// -0.51 has its line at -1.0, so it moves away from 0 and rule 3 clamps it back:
		// 0.0 at every strength, never a start between 0.0 and -1.0.
		for (const double strength : {0.0, 0.25, 0.5, 1.0})
		{
			QCOMPARE(startsOf(lmms::quantizeNotes({note(-0.51, 1.0)}, 120.0, 2.0, strength).value()),
				starts({0.0}));
		}
	}

	void a_start_never_becomes_negative()
	{
		// 120 bpm, gridBeats 1: a step of 0.5 s, so the lines of these starts are -1.0,
		// -0.5, -0.5, 0.0 and 0.5 - the first four clamp to 0 whatever the strength.
		const std::vector<lmms::MidiFileNote> notes = {
			note(-1.0, 1.0), note(-0.4, 1.0), note(-0.6, 1.0), note(-0.1, 1.0), note(0.4, 1.0),
		};
		const auto full = lmms::quantizeNotes(notes, 120.0, 1.0, 1.0);
		QVERIFY(full.has_value());
		QCOMPARE(startsOf(*full), starts({0.0, 0.0, 0.0, 0.0, 0.5}));
		const auto half = lmms::quantizeNotes(notes, 120.0, 1.0, 0.5);
		QVERIFY(half.has_value());
		QCOMPARE(startsOf(*half), starts({0.0, 0.0, 0.0, 0.0, 0.45}));
		const auto none = lmms::quantizeNotes(notes, 120.0, 1.0, 0.0);
		QVERIFY(none.has_value());
		QCOMPARE(startsOf(*none), starts({0.0, 0.0, 0.0, 0.0, 0.4}));

		// A negative start is never an error, and no strength, tempo or grid puts one
		// onto a negative start: it lands on 0.
		for (const double strength : {0.0, 0.05, 0.25, 0.5, 0.7, 0.75, 1.0})
		{
			for (const double gridBeats : {0.25, 0.5, 1.0, 2.0, 3.0})
			{
				for (const double bpm : {60.0, 96.0, 120.0, 240.0})
				{
					const auto result = lmms::quantizeNotes({note(-0.4, 1.0), note(-1.0, 1.0),
						note(-0.6, 1.0), note(-1e-300, 1.0), note(-1e300, 1.0), note(-12345.6789, 1.0),
						note(-0.5, 1.0), note(-2.0, 1.0)}, bpm, gridBeats, strength);
					QVERIFY2(result.has_value(), "a negative start is not an error");
					for (const lmms::MidiFileNote& n : *result)
					{
						QVERIFY2(n.start >= 0.0, qPrintable(QStringLiteral("%1 with bpm %2, gridBeats "
							"%3 at strength %4 ended below 0").arg(exact(n.start)).arg(exact(bpm))
							.arg(exact(gridBeats)).arg(exact(strength))));
					}
				}
			}
		}
	}

	void intermediate_strengths_move_the_exact_fraction()
	{
		// The table of rule 2 on a 0.75 s step (240 bpm, gridBeats 3) - every value in
		// it exact in binary - checked against hand-computed expected starts.
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.25, 1.0), note(0.5, 1.0), note(1.0, 1.0),
			note(1.25, 1.0)}, 240.0, 3.0, 0.25).value()),
			starts({0.1875, 0.5625, 0.9375, 1.3125}));
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.25, 1.0), note(0.5, 1.0), note(1.0, 1.0),
			note(1.25, 1.0)}, 240.0, 3.0, 0.5).value()),
			starts({0.125, 0.625, 0.875, 1.375}));
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.25, 1.0), note(0.5, 1.0), note(1.0, 1.0),
			note(1.25, 1.0)}, 240.0, 3.0, 0.75).value()),
			starts({0.0625, 0.6875, 0.8125, 1.4375}));
		// The two ends of the range are exact too.
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.25, 1.0), note(0.5, 1.0), note(1.0, 1.0),
			note(1.25, 1.0)}, 240.0, 3.0, 0.0).value()),
			starts({0.25, 0.5, 1.0, 1.25}));
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.25, 1.0), note(0.5, 1.0), note(1.0, 1.0),
			note(1.25, 1.0)}, 240.0, 3.0, 1.0).value()),
			starts({0.0, 0.75, 0.75, 1.5}));

		// The move is that fraction of the distance in whichever direction the line
		// lies: with a 0.5 s step (120 bpm, gridBeats 1), 0.625 has its line at 0.5 and
		// comes down to 0.59375 at strength 0.25, while 0.375 has its line at 0.5 and
		// goes up to 0.40625. Both are exact.
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.625, 1.0)}, 120.0, 1.0, 0.25).value()), starts({0.59375}));
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.375, 1.0)}, 120.0, 1.0, 0.25).value()), starts({0.40625}));
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.625, 1.0)}, 120.0, 1.0, 0.75).value()), starts({0.53125}));
		QCOMPARE(startsOf(lmms::quantizeNotes({note(0.375, 1.0)}, 120.0, 1.0, 0.75).value()), starts({0.46875}));

		// A strength that is not exact in binary needs a tolerance: 0.4 with a 0.5 s step
		// (its line is 0.5, so the move is 0.1) at strength 0.3 is 0.42999999999999994,
		// which is 0.43 within 1e-12.
		const double at03 = lmms::quantizeNotes({note(0.4, 1.0)}, 120.0, 1.0, 0.3).value()[0].start;
		QVERIFY2(qAbs(at03 - 0.43) <= 1e-12, qPrintable(QStringLiteral("0.4 at strength 0.3 became %1")
			.arg(exact(at03))));
		// Half of the distance, on a start whose line is a whole step away: 1.3 with a
		// 0.5 s step (line 1.5) at strength 0.5 is 1.4 within a tolerance.
		const double atHalf = lmms::quantizeNotes({note(1.3, 1.0)}, 120.0, 1.0, 0.5).value()[0].start;
		QVERIFY2(qAbs(atHalf - 1.4) <= 1e-12, qPrintable(QStringLiteral("1.3 at strength 0.5 became %1")
			.arg(exact(atHalf))));
	}

	void no_start_moves_past_its_line()
	{
		// Dyadic grids, starts and strengths (every step a whole number times a power of
		// two, so rule 2's expression is exact): the closed interval between a start and
		// its line holds with no tolerance at all.
		const double dyadicBpm[] = {60.0, 96.0, 120.0, 240.0};
		const double dyadicGridBeats[] = {0.5, 1.0, 2.0, 3.0, 4.0};
		const double dyadicStarts[] = {0.25, 0.375, 0.5, 0.625, 0.75, 1.5, 2.25, 3.5, 7.0};
		const double dyadicStrengths[] = {0.0, 0.0625, 0.125, 0.25, 0.5, 0.75, 0.9375, 1.0};
		for (const double bpm : dyadicBpm)
		{
			for (const double gridBeats : dyadicGridBeats)
			{
				const double step = gridBeats * 60.0 / bpm;
				for (const double start : dyadicStarts)
				{
					const double line = lineOf(start, step);
					for (const double strength : dyadicStrengths)
					{
						const auto result = lmms::quantizeNotes({note(start, 1.0)}, bpm, gridBeats, strength);
						QVERIFY2(result.has_value(), "every argument here is valid");
						const double moved = (*result)[0].start;
						QVERIFY2(moved >= qMin(start, line) && moved <= qMax(start, line),
							qPrintable(QStringLiteral("%1 at bpm %2, gridBeats %3 (step %4, line %5) and "
								"strength %6 became %7, outside [%8, %9]")
								.arg(exact(start), exact(bpm), exact(gridBeats), exact(step), exact(line))
								.arg(exact(strength)).arg(exact(moved)).arg(exact(qMin(start, line)))
								.arg(exact(qMax(start, line)))));
					}
				}
			}
		}

		// Steps that are not exact in binary, where that expression can round one bit
		// outside the interval: the interval widened by two ulps still holds, which is
		// far inside any real overshoot.
		const double otherBpm[] = {100.0, 110.0, 125.0, 127.0, 99.0, 1e6};
		const double otherGridBeats[] = {0.3, 0.5, 1.0, 1.1, 7.0};
		const double otherStarts[] = {0.05, 0.1, 0.2, 0.3, 0.4, 0.7, 0.9, 1.1, 1.3, 1.8, 2.3, 3.7, 10.0};
		const double otherStrengths[] = {0.0, 0.1, 0.3, 0.5, 0.7, 0.9, 1.0};
		for (const double bpm : otherBpm)
		{
			for (const double gridBeats : otherGridBeats)
			{
				for (const double start : otherStarts)
				{
					const double step = gridBeats * 60.0 / bpm;
					const double line = lineOf(start, step);
					const double low = ulpsBeyond(qMin(start, line), negInfValue(), 2);
					const double high = ulpsBeyond(qMax(start, line), infValue(), 2);
					for (const double strength : otherStrengths)
					{
						const auto result = lmms::quantizeNotes({note(start, 1.0)}, bpm, gridBeats, strength);
						QVERIFY2(result.has_value(), "every argument here is valid");
						const double moved = (*result)[0].start;
						QVERIFY2(moved >= low && moved <= high,
							qPrintable(QStringLiteral("%1 at bpm %2, gridBeats %3 (step %4, line %5) and "
								"strength %6 became %7, outside [%8, %9]")
								.arg(exact(start), exact(bpm), exact(gridBeats), exact(step), exact(line))
								.arg(exact(strength)).arg(exact(moved)).arg(exact(low)).arg(exact(high))));
					}
				}
			}
		}
	}

	void a_step_that_is_not_exact_in_binary_is_not_exact()
	{
		// 100 bpm, gridBeats 1: the step is 0.6 s, and 3 * 0.6 is 1.7999999999999998, so
		// a start of 1.8 quantizes to that - not to 1.8, and not to the next line 2.4.
		const auto result = lmms::quantizeNotes({note(1.8, 1.0)}, 100.0, 1.0, 1.0);
		QVERIFY(result.has_value());
		QVERIFY2((*result)[0].start != 1.8, "a 0.6 s step is not exact in binary");
		QCOMPARE(exact((*result)[0].start), exact(1.7999999999999998));
		// The same start at strength 0.5 stops half of the way there.
		const double half = lmms::quantizeNotes({note(1.8, 1.0)}, 100.0, 1.0, 0.5).value()[0].start;
		QVERIFY2(qAbs(half - 1.8) <= 1e-12, qPrintable(QStringLiteral("1.8 at strength 0.5 became %1")
			.arg(exact(half))));
	}

	void other_fields_order_and_count_survive()
	{
		// Unsorted, with duplicates, keys 0 and 127, channels 0 to 15, a 0.0 length, a
		// negative length and a fractional velocity: nothing is sorted, merged, dropped,
		// duplicated or interpreted.
		const std::vector<lmms::MidiFileNote> notes = {
			note(0.9, 0.1, 61, 0.75, 3),
			note(0.1, 0.0, 0, 0.0, 0),
			note(0.9, -2.5, 127, 1.0, 15),
			note(0.9, 0.1, 61, 0.75, 3),
			note(2.0, 0.25, 60, 1.0, 9),
			note(-0.7, 1.0, 1, 1.0 / 127.0, 1),
			note(0.0, 0.0, 0, 0.0, 0),
		};
		// 120 bpm, gridBeats 1 (a 0.5 s step) at strength 0.5: each start moves half of
		// the way to its own line, in the input order.
		const auto result = lmms::quantizeNotes(notes, 120.0, 1.0, 0.5);
		QVERIFY(result.has_value());
		QCOMPARE(static_cast<int>(result->size()), static_cast<int>(notes.size()));
		QCOMPARE(startsOf(*result), starts({0.95, 0.05, 0.95, 0.95, 2.0, 0.0, 0.0}));
		// length, key, velocity and channel are bit-for-bit the given ones, in order.
		QCOMPARE(untouchedFields(*result), untouchedFields(notes));

		// The two identical input notes are still two notes, and still identical, and
		// the unsorted input stays unsorted.
		QCOMPARE(bitPattern((*result)[0]), bitPattern((*result)[3]));
		QVERIFY2((*result)[0].start > (*result)[1].start, "the notes kept the order they were given in");
		QVERIFY2((*result)[4].start > (*result)[5].start, "the notes kept the order they were given in");
		// The note with the -2.5 length keeps that length, and the note with the negative
		// start lands on 0 with its 1/127 velocity intact.
		QCOMPARE(bitPattern((*result)[2]), bitPattern(note(0.95, -2.5, 127, 1.0, 15)));
		QCOMPARE(bitPattern((*result)[5]), bitPattern(note(0.0, 1.0, 1, 1.0 / 127.0, 1)));

		// Two calls with the same arguments give the same bits.
		QCOMPARE(bitPatterns(lmms::quantizeNotes(notes, 120.0, 1.0, 0.5).value()), bitPatterns(*result));
		QCOMPARE(bitPatterns(lmms::quantizeNotes(notes, 120.0, 1.0, 0.5).value()), bitPatterns(*result));
	}

	void the_callers_list_is_only_read()
	{
		const std::vector<lmms::MidiFileNote> notes = {
			note(0.4, 1.0, 60, 0.5, 0), note(-0.9, 0.0, 61, 1.0, 1), note(1.1, -1.0, 62, 0.0, 2),
		};
		const QStringList before = bitPatterns(notes);

		const auto valid = lmms::quantizeNotes(notes, 120.0, 1.0, 0.5);
		QVERIFY(valid.has_value());
		QCOMPARE(bitPatterns(notes), before);

		// Also after a refused call, for every reason a call can be refused.
		QString error;
		QVERIFY(!lmms::quantizeNotes(notes, 0.0, 1.0, 0.5, &error).has_value());
		QCOMPARE(bitPatterns(notes), before);
		QVERIFY(!lmms::quantizeNotes(notes, 120.0, 0.0, 0.5, &error).has_value());
		QCOMPARE(bitPatterns(notes), before);
		QVERIFY(!lmms::quantizeNotes(notes, 120.0, 1.0, 1.5, &error).has_value());
		QCOMPARE(bitPatterns(notes), before);
		QVERIFY(!lmms::quantizeNotes(notes, 1e-3, 1e306, 0.5, &error).has_value());
		QCOMPARE(bitPatterns(notes), before);
		const std::vector<lmms::MidiFileNote> withBadNote = {note(0.4, 1.0), badLength(note(1.1, 2.0), nanValue())};
		const QStringList beforeBad = bitPatterns(withBadNote);
		QVERIFY(!lmms::quantizeNotes(withBadNote, 120.0, 1.0, 0.5, &error).has_value());
		QCOMPARE(bitPatterns(withBadNote), beforeBad);
	}

	void invalid_arguments_are_refused()
	{
		const std::vector<lmms::MidiFileNote> good = {note(0.4, 1.0), note(1.1, 2.0), note(2.0, 0.5)};

		// Checks 1 to 4 and their messages, one bad argument at a time with the others
		// sane; a refused call returns nothing at all.
		struct Refusal
		{
			double bpm;
			double gridBeats;
			double strength;
			QString message;
		};
		const Refusal refusals[] = {
			// Check 1: bpm.
			{0.0, 1.0, 0.5, QStringLiteral("bpm must be a finite number greater than 0")},
			{-0.0001, 1.0, 0.5, QStringLiteral("bpm must be a finite number greater than 0")},
			{-120.0, 1.0, 0.5, QStringLiteral("bpm must be a finite number greater than 0")},
			{nanValue(), 1.0, 0.5, QStringLiteral("bpm must be a finite number greater than 0")},
			{infValue(), 1.0, 0.5, QStringLiteral("bpm must be a finite number greater than 0")},
			{negInfValue(), 1.0, 0.5, QStringLiteral("bpm must be a finite number greater than 0")},
			// Check 2: gridBeats.
			{120.0, 0.0, 0.5, QStringLiteral("gridBeats must be a finite number greater than 0")},
			{120.0, -0.5, 0.5, QStringLiteral("gridBeats must be a finite number greater than 0")},
			{120.0, nanValue(), 0.5, QStringLiteral("gridBeats must be a finite number greater than 0")},
			{120.0, infValue(), 0.5, QStringLiteral("gridBeats must be a finite number greater than 0")},
			{120.0, negInfValue(), 0.5, QStringLiteral("gridBeats must be a finite number greater than 0")},
			// Check 3: strength.
			{120.0, 1.0, -0.0001, QStringLiteral("strength must be a finite number between 0 and 1")},
			{120.0, 1.0, 1.0001, QStringLiteral("strength must be a finite number between 0 and 1")},
			{120.0, 1.0, -1.0, QStringLiteral("strength must be a finite number between 0 and 1")},
			{120.0, 1.0, 50.0, QStringLiteral("strength must be a finite number between 0 and 1")},
			{120.0, 1.0, nanValue(), QStringLiteral("strength must be a finite number between 0 and 1")},
			{120.0, 1.0, infValue(), QStringLiteral("strength must be a finite number between 0 and 1")},
			{120.0, 1.0, negInfValue(), QStringLiteral("strength must be a finite number between 0 and 1")},
			// Check 4: a grid step that overflows to infinity.
			{1e-3, 1e306, 0.5, QStringLiteral("grid step must be a finite number of seconds")},
			{1e10, 1e307, 0.5, QStringLiteral("grid step must be a finite number of seconds")},
			{1e-300, 1e306, 0.5, QStringLiteral("grid step must be a finite number of seconds")},
		};
		for (const Refusal& r : refusals)
		{
			const QString message = refusal(good, r.bpm, r.gridBeats, r.strength);
			QVERIFY2(message != QStringLiteral("accepted"),
				qPrintable(QStringLiteral("bpm %1, gridBeats %2, strength %3 was accepted")
					.arg(exact(r.bpm), exact(r.gridBeats)).arg(exact(r.strength))));
			QCOMPARE(message, r.message);
		}

		// The precedence: the earliest check names itself, whatever else is wrong.
		QCOMPARE(refusal({badStart(note(0.4, 1.0), nanValue())}, 0.0, 0.0, 5.0),
			QStringLiteral("bpm must be a finite number greater than 0"));
		QCOMPARE(refusal({badStart(note(0.4, 1.0), nanValue())}, 120.0, -1.0, 5.0),
			QStringLiteral("gridBeats must be a finite number greater than 0"));
		// Check 3 comes before check 4: a bad strength with an overflowing step reports
		// the strength, not the step.
		QCOMPARE(refusal(good, 1e-3, 1e306, 1.5),
			QStringLiteral("strength must be a finite number between 0 and 1"));
		// An infinite gridBeats is refused by check 2, not by check 4 - which would see
		// an infinite step too.
		QCOMPARE(refusal(good, 120.0, infValue(), 0.5),
			QStringLiteral("gridBeats must be a finite number greater than 0"));

		// Check 5: start, length and velocity, each as NaN, +inf and -inf, named by the
		// note's 1-based index - counting notes from 1 like addNoteTrack() does.
		const double badValues[] = {nanValue(), infValue(), negInfValue()};
		for (const double bad : badValues)
		{
			QCOMPARE(refusal({note(0.4, 1.0), note(1.1, 2.0), badStart(note(2.0, 0.5), bad)},
				120.0, 1.0, 0.5), noteMessage(3));
			QCOMPARE(refusal({note(0.4, 1.0), note(1.1, 2.0), badLength(note(2.0, 0.5), bad)},
				120.0, 1.0, 0.5), noteMessage(3));
			QCOMPARE(refusal({note(0.4, 1.0), note(1.1, 2.0), badVelocity(note(2.0, 0.5), bad)},
				120.0, 1.0, 0.5), noteMessage(3));
			// The first note of a list, and a bad note in the middle of good ones.
			QCOMPARE(refusal({badVelocity(note(0.4, 1.0), bad), note(1.1, 2.0)}, 120.0, 1.0, 0.5),
				noteMessage(1));
			QCOMPARE(refusal({note(0.4, 1.0), badStart(note(1.1, 2.0), bad), note(2.0, 0.5),
				note(3.0, 0.5)}, 120.0, 1.0, 0.5), noteMessage(2));
		}
		// With two bad notes it is the earliest in list order that names itself: notes 2
		// and 4 are bad, and the message names 2 ...
		QCOMPARE(refusal({note(0.4, 1.0), badStart(note(1.1, 2.0), infValue()), note(2.0, 0.5),
			badVelocity(note(3.0, 0.5), nanValue()), note(4.0, 0.5)}, 120.0, 1.0, 0.5), noteMessage(2));
		// ... and so it does with the two fields swapped.
		QCOMPARE(refusal({note(0.4, 1.0), badVelocity(note(1.1, 2.0), nanValue()), note(2.0, 0.5),
			badStart(note(3.0, 0.5), infValue()), note(4.0, 0.5)}, 120.0, 1.0, 0.5), noteMessage(2));
		// Only those three fields are checked: a negative start, a negative length, an
		// out-of-range key or channel, and a velocity of 7.5 are not errors here.
		QCOMPARE(refusal({note(-5.0, -1.0, 0, 0.0, 15), note(0.5, 0.0, 999, 7.5, -1)}, 120.0, 1.0, 0.5),
			QStringLiteral("accepted"));
		// One bad note refuses the whole list: no partial list comes back.
		const auto partial = lmms::quantizeNotes({note(0.4, 1.0), badLength(note(1.1, 2.0), infValue()),
			note(2.0, 0.5)}, 120.0, 1.0, 0.5);
		QVERIFY2(!partial.has_value(), "a bad note in the middle of a good list refuses the whole list");
	}

	void extreme_arguments_at_both_ends_of_every_range()
	{
		const std::vector<lmms::MidiFileNote> good = {note(0.4, 1.0), note(1.1, 2.0)};
		const QString ok = QStringLiteral("accepted");

		// bpm: 0.0 refused, and every positive finite value accepted.
		QCOMPARE(refusal(good, 0.0, 1.0, 0.5), QStringLiteral("bpm must be a finite number greater than 0"));
		QCOMPARE(refusal(good, 1e-300, 1.0, 0.5), ok);
		QCOMPARE(refusal(good, 1e300, 1.0, 0.5), ok);
		QCOMPARE(refusal(good, std::numeric_limits<double>::min(), 1e-300, 0.5), ok);
		QCOMPARE(refusal(good, std::nextafter(0.0, 1.0), 1e-300, 0.5), ok); // the smallest denormal

		// gridBeats: 0.0 refused; tiny and huge accepted.
		QCOMPARE(refusal(good, 120.0, 0.0, 0.5),
			QStringLiteral("gridBeats must be a finite number greater than 0"));
		QCOMPARE(refusal(good, 1.0, 1e-300, 0.5), ok);
		QCOMPARE(refusal(good, 1.0, 1e306, 0.5), ok); // a step of 6e307 s: still finite
		// ... unless the step overflows, which is check 4.
		QCOMPARE(refusal(good, 1e-3, 1e306, 0.5),
			QStringLiteral("grid step must be a finite number of seconds"));
		// check 4's order of operations, pinned one decade apart: 1e307 * 60.0 is 6e308,
		// past the largest double, so this is refused, while 1e306 * 60.0 is a finite
		// 6e297 s and accepted. Re-associated as gridBeats * (60.0 / bpm), the refused
		// pair would give a finite 6e298 s and return a list.
		QCOMPARE(refusal(good, 1e10, 1e307, 0.5),
			QStringLiteral("grid step must be a finite number of seconds"));
		QCOMPARE(refusal(good, 1e10, 1e306, 0.5), ok);
		// A step that underflows to 0 is not refused (out of scope, so no message):
		// 1e-300 * 60.0 / max = 0.
		QCOMPARE(refusal(good, std::numeric_limits<double>::max(), 1e-300, 0.5), ok);

		// strength: both ends of [0, 1] accepted, one ulp outside refused.
		QCOMPARE(refusal(good, 120.0, 1.0, 0.0), ok);
		QCOMPARE(refusal(good, 120.0, 1.0, 1.0), ok);
		QCOMPARE(refusal(good, 120.0, 1.0, -0.0001),
			QStringLiteral("strength must be a finite number between 0 and 1"));
		QCOMPARE(refusal(good, 120.0, 1.0, 1.0001),
			QStringLiteral("strength must be a finite number between 0 and 1"));
		QCOMPARE(refusal(good, 120.0, 1.0, std::nextafter(0.0, -1.0)),
			QStringLiteral("strength must be a finite number between 0 and 1"));
		QCOMPARE(refusal(good, 120.0, 1.0, std::nextafter(1.0, 2.0)),
			QStringLiteral("strength must be a finite number between 0 and 1"));

		// Every accepted pair above still gives a list of the right size, with finite
		// non-negative starts and the other fields untouched. Only one extreme is
		// combined with a sane partner - pairing two extremes is out of scope.
		const double pairs[][2] = {
			{1e-300, 0.5}, {1e300, 0.5}, {1e10, 0.5}, {1e-3, 0.5}, {1e-300, 1.0}, {1e300, 1.0},
			{120.0, 1e-300}, {1.0, 1e306}, {1e10, 1e306}, {1e10, 1.0}, {120.0, 1.0},
		};
		for (const auto& pair : pairs)
		{
			const double bpm = pair[0];
			const double gridBeats = pair[1];
			const auto result = lmms::quantizeNotes(good, bpm, gridBeats, 0.5);
			QVERIFY2(result.has_value(), qPrintable(QStringLiteral("bpm %1 with gridBeats %2 was refused")
				.arg(exact(bpm), exact(gridBeats))));
			QCOMPARE(static_cast<int>(result->size()), static_cast<int>(good.size()));
			QCOMPARE(untouchedFields(*result), untouchedFields(good));
			for (const lmms::MidiFileNote& n : *result)
			{
				QVERIFY2(std::isfinite(n.start) && n.start >= 0.0,
					qPrintable(QStringLiteral("a start of %1 at bpm %2 and gridBeats %3 became %4")
						.arg(exact(good[0].start), exact(bpm), exact(gridBeats), exact(n.start))));
			}
		}
	}

	void an_empty_list_gives_an_empty_result()
	{
		const std::vector<lmms::MidiFileNote> none;
		const auto result = lmms::quantizeNotes(none, 120.0, 0.5, 0.5);
		QVERIFY(result.has_value());
		QCOMPARE(static_cast<int>(result->size()), 0);

		// Checks 1 to 4 still apply to an empty list.
		QCOMPARE(refusal(none, 0.0, 0.5, 0.5), QStringLiteral("bpm must be a finite number greater than 0"));
		QCOMPARE(refusal(none, 120.0, 0.0, 0.5), QStringLiteral("gridBeats must be a finite number greater than 0"));
		QCOMPARE(refusal(none, 120.0, 0.5, -0.5), QStringLiteral("strength must be a finite number between 0 and 1"));
		QCOMPARE(refusal(none, 1e-3, 1e306, 0.5), QStringLiteral("grid step must be a finite number of seconds"));

		// *error is left exactly as it was on success - an empty list included.
		QString error = QStringLiteral("unchanged");
		QVERIFY(lmms::quantizeNotes(none, 120.0, 0.5, 0.5, &error).has_value());
		QCOMPARE(error, QStringLiteral("unchanged"));
		QVERIFY(lmms::quantizeNotes({note(0.4, 1.0)}, 120.0, 0.5, 0.5, &error).has_value());
		QCOMPARE(error, QStringLiteral("unchanged"));
	}

	void a_null_error_pointer_is_accepted()
	{
		const std::vector<lmms::MidiFileNote> good = {note(0.4, 1.0)};

		// The default argument: a call without the last one at all. 120 bpm with
		// gridBeats 0.5 is a step of 0.25 s, so 0.4 moves half of the way to its line
		// 0.5 and becomes 0.45.
		const auto defaulted = lmms::quantizeNotes(good, 120.0, 0.5, 0.5);
		QVERIFY(defaulted.has_value());
		QCOMPARE(startsOf(*defaulted), starts({0.45}));

		// A null error pointer for a valid call and for every reason a call is refused.
		QVERIFY(lmms::quantizeNotes(good, 120.0, 0.5, 0.5, nullptr).has_value());
		QVERIFY(!lmms::quantizeNotes(good, 0.0, 0.5, 0.5, nullptr).has_value());
		QVERIFY(!lmms::quantizeNotes(good, 120.0, 0.0, 0.5, nullptr).has_value());
		QVERIFY(!lmms::quantizeNotes(good, 120.0, 0.5, 2.0, nullptr).has_value());
		QVERIFY(!lmms::quantizeNotes(good, 1e-3, 1e306, 0.5, nullptr).has_value());
		QVERIFY(!lmms::quantizeNotes({badStart(note(0.4, 1.0), nanValue())}, 120.0, 0.5, 0.5, nullptr).has_value());
		// Also with the last argument left out entirely.
		QVERIFY(!lmms::quantizeNotes(good, 0.0, 0.5, 0.5).has_value());
		QVERIFY(!lmms::quantizeNotes({badVelocity(note(0.4, 1.0), infValue())}, 120.0, 0.5, 0.5).has_value());
	}
};

QTEST_GUILESS_MAIN(QuantizeMidiNotesTest)
#include "QuantizeMidiNotesTest.moc"
