/*
 * MidiFileReaderTest.cpp - unit tests for lmms::readMidiNotes()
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

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vector>

#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>

#include "MidiFileReader.h"

namespace {

//! Bytes from a hex string; the spaces between the bytes are read as nothing.
QByteArray hex(const char* text)
{
	QByteArray digits;
	for (const char c : QByteArray(text))
	{
		if (c != ' ')
		{
			digits.append(c);
		}
	}
	return QByteArray::fromHex(digits);
}


QByteArray bigEndian32(quint32 value)
{
	QByteArray out;
	out.append(static_cast<char>((value >> 24) & 0xFF));
	out.append(static_cast<char>((value >> 16) & 0xFF));
	out.append(static_cast<char>((value >> 8) & 0xFF));
	out.append(static_cast<char>(value & 0xFF));
	return out;
}


QByteArray bigEndian16(quint16 value)
{
	QByteArray out;
	out.append(static_cast<char>((value >> 8) & 0xFF));
	out.append(static_cast<char>(value & 0xFF));
	return out;
}


//! A header with its own length field, for the files that get refused.
QByteArray headerOf(quint32 headerLength, quint16 format, quint16 trackChunks, quint16 division)
{
	QByteArray out = hex("4d546864");
	out += bigEndian32(headerLength);
	out += bigEndian16(format);
	out += bigEndian16(trackChunks);
	out += bigEndian16(division);
	return out;
}


QByteArray headerOf(quint16 format, quint16 trackChunks, quint16 division)
{
	return headerOf(6, format, trackChunks, division);
}


//! A track chunk whose own length field says `declaredLength`, whatever the events hold.
QByteArray chunkDeclared(quint32 declaredLength, const QByteArray& events)
{
	QByteArray out = hex("4d54726b");
	out += bigEndian32(declaredLength);
	out += events;
	return out;
}


QByteArray chunkOf(const QByteArray& events)
{
	return chunkDeclared(static_cast<quint32>(events.size()), events);
}


//! A whole file: a header naming these chunks, then the chunks back to back.
QByteArray fileOf(const QList<QByteArray>& trackChunks, quint16 division = 480, quint16 format = 1)
{
	QByteArray out = headerOf(format, static_cast<quint16>(trackChunks.size()), division);
	for (const QByteArray& one : trackChunks)
	{
		out += one;
	}
	return out;
}


//! A file of a single track with these events.
QByteArray oneTrack(const QByteArray& events, quint16 division = 480)
{
	return fileOf({chunkOf(events)}, division);
}


//! One SMF variable-length number.
QByteArray varLength(quint32 value)
{
	QByteArray out;
	out.append(static_cast<char>(value & 0x7F));
	value >>= 7;
	while (value > 0)
	{
		out.append(static_cast<char>((value & 0x7F) | 0x80));
		value >>= 7;
	}
	std::reverse(out.begin(), out.end());
	return out;
}


//! `number` note-on and note-off pairs of key 60, 96 ticks apart.
QByteArray notePairs(int number)
{
	QByteArray out;
	for (int i = 0; i < number; ++i)
	{
		out += hex("00903C5A 60803C40");
	}
	return out;
}


//! A note at tick 0 of its own track, turned off 32 ticks later.
QByteArray oneNoteOfAnotherTrack()
{
	return chunkOf(hex("0090475A 20804740 00FF2F00"));
}


QStringList strings(std::initializer_list<QString> items)
{
	QStringList out;
	for (const QString& item : items)
	{
		out << item;
	}
	return out;
}


const QString& untouched()
{
	static const QString value = QStringLiteral("untouched");
	return value;
}


//! One expected note as one string: start, length, key, velocity, channel.
QString noteString(double start, double length, int key, int velocityByte, int channel)
{
	return QStringLiteral("%1,%2,%3,%4,%5").arg(start, 0, 'f', 12).arg(length, 0, 'f', 12).arg(key)
		.arg(static_cast<double>(velocityByte) / 127.0, 0, 'f', 12).arg(channel);
}


//! The same shape for the notes actually read, so a whole result is one QCOMPARE.
QStringList describe(const std::vector<lmms::MidiFileNote>& notes)
{
	QStringList out;
	for (const lmms::MidiFileNote& note : notes)
	{
		out << QStringLiteral("%1,%2,%3,%4,%5")
				   .arg(note.start, 0, 'f', 12)
				   .arg(note.length, 0, 'f', 12)
				   .arg(note.key)
				   .arg(note.velocity, 0, 'f', 12)
				   .arg(note.channel);
	}
	return out;
}


//! The messages of the error table, as prefixes of what a refused file answers.
QStringList knownMessages()
{
	return strings({"cannot read ", "file too large", "not a SMF file", "bad SMF header length ",
		"unsupported format ", "no tracks", "too many tracks", "SMPTE division not supported", "invalid division",
		"truncated track chunk in track ", "missing MTrk chunk in track ", "truncated event in track ",
		"invalid var length in track ", "no running status in track ", "invalid data byte in track ",
		"bad set tempo length in track ", "invalid tempo in track ", "sysex not terminated in track ",
		"tick position too large in track ", "too many notes in track "});
}

} // namespace


class MidiFileReaderTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
	}

	//! The transcriber's real 51-byte file, note for note.
	void transcriberFile()
	{
		const QByteArray transcriber = hex("4d546864 00000006 0000 0001 01e0"
				"4d54726b 0000001d"
				"00ff510307a120 00903c5a 8360803c40 0090405a 8360804040 00ff2f00");
		QCOMPARE(transcriber.size(), 51);

		const QStringList expected
			= strings({noteString(0.0, 0.5, 60, 90, 0), noteString(0.5, 0.5, 64, 90, 0)});
		QCOMPARE(outcome(transcriber), expected);

		// The same file read twice gives exactly the same list, and a null `error` is
		// as allowed as a pointer to one.
		const QString path = writeFixture(transcriber);
		const std::optional<std::vector<lmms::MidiFileNote>> first = lmms::readMidiNotes(path);
		const std::optional<std::vector<lmms::MidiFileNote>> second = lmms::readMidiNotes(path);
		QVERIFY(first.has_value());
		QVERIFY(second.has_value());
		QCOMPARE(*first, *second);
		QCOMPARE(describe(*first), expected);
	}

	//! No set tempo event at all: 500000 microseconds per quarter note, 120 BPM.
	void defaultTempoIs120Bpm()
	{
		const QByteArray events = hex("00903C7F 60803C40 00904001 60FF2F00");
		// 480 ticks to the quarter note: 96 ticks are 0.1 s.
		QCOMPARE(outcome(oneTrack(events, 480)),
			strings({noteString(0.0, 0.1, 60, 127, 0), noteString(0.1, 0.1, 64, 1, 0)}));
		// 96 ticks to the quarter note: 96 ticks are 0.5 s.
		QCOMPARE(outcome(oneTrack(events, 96)),
			strings({noteString(0.0, 0.5, 60, 127, 0), noteString(0.5, 0.5, 64, 1, 0)}));
		// 192 ticks to the quarter note, and a division of 1 tick.
		QCOMPARE(outcome(oneTrack(events, 192)),
			strings({noteString(0.0, 0.25, 60, 127, 0), noteString(0.25, 0.25, 64, 1, 0)}));
		QCOMPARE(outcome(oneTrack(hex("00903C7F 01803C40 00FF2F00"), 1)),
			strings({noteString(0.0, 0.5, 60, 127, 0)}));
	}

	//! A tempo change inside a note measures each half at the tempo in force there.
	void tempoChangeInsideNote()
	{
		const QByteArray events = hex("00903C5A") + varLength(96) + hex("FF510303D090 60803C40 00FF2F00");
		// 0-96 at 500000 (0.1 s) plus 96-192 at 250000 (0.05 s).
		QCOMPARE(outcome(oneTrack(events)), strings({noteString(0.0, 0.15, 60, 90, 0)}));

		// A change on the very tick the note ends does not touch it.
		const QByteArray atTheEnd
			= hex("00903C5A") + varLength(96) + hex("803C40 FF510303D090 00FF2F00");
		QCOMPARE(outcome(oneTrack(atTheEnd)), strings({noteString(0.0, 0.1, 60, 90, 0)}));

		// Three tempo changes across one note, each half measured where it lies.
		const QByteArray three = hex("00903C5A") + varLength(32) + hex("FF51030186A0")
			+ varLength(32) + hex("FF510307A120") + varLength(32) + hex("FF510303D090")
			+ varLength(32) + hex("803C40 00FF2F00");
		// 32 ticks at 500000, 32 at 100000, 32 at 500000, 32 at 250000: 0.09 s in all.
		QCOMPARE(outcome(oneTrack(three)), strings({noteString(0.0, 0.09, 60, 90, 0)}));
	}

	//! The tempo events of every track join one map, notes there or not.
	void tempoChangeFromAnotherTrack()
	{
		// The other track's tempo is in force over the whole note.
		QCOMPARE(outcome(fileOf({chunkOf(hex("00903C5A 60803C40 00FF2F00")),
						chunkOf(hex("00FF510303D090 00FF2F00"))})),
			strings({noteString(0.0, 0.05, 60, 90, 0)}));

		// The other track's change lands inside the note.
		QCOMPARE(outcome(fileOf({chunkOf(hex("00903C5A") + varLength(192) + hex("803C40 00FF2F00")),
						chunkOf(hex("60FF510303D090 00FF2F00"))})),
			strings({noteString(0.0, 0.15, 60, 90, 0)}));
	}

	//! Several changes at one tick: the last one in file order wins.
	void lastTempoAtOneTickWins()
	{
		const QByteArray noteEvents = hex("00903C5A 60803C40 00FF2F00");
		const QByteArray slow = hex("FF510303D090");
		const QByteArray fast = hex("FF51030F4240");

		QCOMPARE(outcome(oneTrack(hex("00") + slow + hex("00") + fast + noteEvents)),
			strings({noteString(0.0, 0.2, 60, 90, 0)}));
		QCOMPARE(outcome(oneTrack(hex("00") + fast + hex("00") + slow + noteEvents)),
			strings({noteString(0.0, 0.05, 60, 90, 0)}));
		// The later track wins over the earlier one at the same tick.
		QCOMPARE(outcome(fileOf({chunkOf(hex("00") + slow + noteEvents),
						chunkOf(hex("00") + fast + hex("00FF2F00"))})),
			strings({noteString(0.0, 0.2, 60, 90, 0)}));
		QCOMPARE(outcome(fileOf({chunkOf(hex("00") + fast + noteEvents),
						chunkOf(hex("00") + slow + hex("00FF2F00"))})),
			strings({noteString(0.0, 0.05, 60, 90, 0)}));
	}

	//! Meta events, exclusions, escapes and skipped statuses keep the running status.
	void runningStatusAfterSysex()
	{
		const QByteArray events = hex("00903C5A"         // note-on: running status 0x90
				"00F002 7EF7"                    // system exclusion
				"00F70111"                       // escape
				"00FF0604 74657874"              // text meta event
				"00F8"                            // a status that is skipped
				"603C00"                         // a data byte: 0x90 again, velocity 0
				"00FF2F00");
		QCOMPARE(outcome(oneTrack(events)), strings({noteString(0.0, 0.1, 60, 90, 0)}));

		// The same with a set tempo event, an unknown meta event and 0xF1 between them.
		const QByteArray other = hex("00903C5A 00FF510307A120 00FF7F0111 00F70111 00F1 303C00 00FF2F00");
		QCOMPARE(outcome(oneTrack(other)), strings({noteString(0.0, 0.05, 60, 90, 0)}));
	}

	//! A note-on whose velocity byte is 0 ends a note and starts nothing.
	void noteOnWithVelocityZeroIsNoteOff()
	{
		QCOMPARE(outcome(oneTrack(hex("00903C5A 60903C00 00FF2F00"))),
			strings({noteString(0.0, 0.1, 60, 90, 0)}));
		// Nothing sounding: nothing happens, and no note is started.
		QCOMPARE(outcome(oneTrack(hex("00903C00 00FF2F00"))), QStringList());
		// A velocity-0 note-on on another key leaves the sounding note to its own end.
		QCOMPARE(outcome(oneTrack(hex("00903C5A 60904000 30FF2F00"))),
			strings({noteString(0.0, 0.15, 60, 90, 0)}));
		// Other channels keep their own sounding note.
		QCOMPARE(outcome(oneTrack(hex("00903C5A 60913C00 00803C40 00FF2F00"))),
			strings({noteString(0.0, 0.1, 60, 90, 0)}));
	}

	//! A second note-on ends the first at that very tick.
	void secondNoteOnEndsTheFirst()
	{
		QCOMPARE(outcome(oneTrack(hex("00903C5A 60903C7F 60803C40 00FF2F00"))),
			strings({noteString(0.0, 0.1, 60, 90, 0), noteString(0.1, 0.1, 60, 127, 0)}));
		// Re-struck at its own tick: a length of 0.0 s.
		QCOMPARE(outcome(oneTrack(hex("00903C5A 00903C7F 60803C40 00FF2F00"))),
			strings({noteString(0.0, 0.0, 60, 90, 0), noteString(0.0, 0.1, 60, 127, 0)}));
	}

	//! A note that is never turned off ends where its own track stopped reading.
	void unterminatedNoteEndsAtTrackEnd()
	{
		// The delta of the end-of-track event counts.
		QCOMPARE(outcome(oneTrack(hex("00903C5A 60FF2F00"))), strings({noteString(0.0, 0.1, 60, 90, 0)}));
		// No end-of-track at all: the chunk's own bytes decide.
		QCOMPARE(outcome(oneTrack(hex("00903C5A 3090405A 30FF2F00"))),
			strings({noteString(0.0, 0.1, 60, 90, 0), noteString(0.05, 0.05, 64, 90, 0)}));
		// The track stopped on the tick the note started: 0.0 s.
		QCOMPARE(outcome(fileOf({chunkDeclared(4, hex("00903C5A"))})), strings({noteString(0.0, 0.0, 60, 90, 0)}));
		// Bytes of the chunk the events did not use are not events.
		QCOMPARE(outcome(oneTrack(hex("00903C5A 30FF2F00") + hex("FFFFFFFFFFFFFFFF"))),
			strings({noteString(0.0, 0.05, 60, 90, 0)}));
	}

	//! The result is sorted by start, key, channel, and ties keep the note-on order.
	void sortedByStartKeyChannel()
	{
		const QByteArray firstTrack
			= hex("00903C5A 0090405A 08913C5A 08903D5A 10803C40 00813C40 00804040 00803D40 00FF2F00");
		const QByteArray secondTrack = hex("00903C64 20803C40 00FF2F00");
		// The earlier track comes first among notes equal in start, key and channel.
		QCOMPARE(outcome(fileOf({chunkOf(firstTrack), chunkOf(secondTrack)}, 128)),
			strings({noteString(0.0, 0.125, 60, 90, 0), noteString(0.0, 0.125, 60, 100, 0),
				noteString(0.0, 0.125, 64, 90, 0), noteString(0.03125, 0.09375, 60, 90, 1),
				noteString(0.0625, 0.0625, 61, 90, 0)}));
		// ... and the order follows the file, not the other way round.
		QCOMPARE(outcome(fileOf({chunkOf(secondTrack), chunkOf(firstTrack)}, 128)),
			strings({noteString(0.0, 0.125, 60, 100, 0), noteString(0.0, 0.125, 60, 90, 0),
				noteString(0.0, 0.125, 64, 90, 0), noteString(0.03125, 0.09375, 60, 90, 1),
				noteString(0.0625, 0.0625, 61, 90, 0)}));
		// Lengths and velocities do not move a note: only start, key and channel do.
		QCOMPARE(outcome(oneTrack(hex("00903C01 00904002 00903D03 00913C04 10903C05 00914006 00FF2F00"), 128)),
			strings({noteString(0.0, 0.0625, 60, 1, 0), noteString(0.0, 0.0625, 60, 4, 1),
				noteString(0.0, 0.0625, 61, 3, 0), noteString(0.0, 0.0625, 64, 2, 0),
				noteString(0.0625, 0.0, 60, 5, 0), noteString(0.0625, 0.0, 64, 6, 1)}));
	}

	//! A note-off in one track never ends a note of another track.
	void notesAreMatchedWithinOneTrackOnly()
	{
		// Track 1 turns the same key off at its own tick 0: track 0 is untouched.
		QCOMPARE(outcome(fileOf({chunkOf(hex("00903C5A 30FF2F00")), chunkOf(hex("00803C40 00FF2F00"))})),
			strings({noteString(0.0, 0.05, 60, 90, 0)}));
		// The other way round: a note-off with nothing sounding does nothing, and the
		// note of the next track ends at the tick of its own last event.
		QCOMPARE(outcome(fileOf({chunkOf(hex("00803C40 00FF2F00")), chunkOf(hex("00903C5A 20FF2F00"))}, 256)),
			strings({noteString(0.0, 0.0625, 60, 90, 0)}));
		// A note of one track is not overwritten by a note of another at the same tick.
		QCOMPARE(outcome(fileOf({chunkOf(hex("00903C5A 00FF2F00")), chunkOf(hex("00903C64 00FF2F00"))})),
			strings({noteString(0.0, 0.0, 60, 90, 0), noteString(0.0, 0.0, 60, 100, 0)}));
	}

	//! Every other event type is skipped, and only note events carry a note.
	void metaSysexAndOtherEventsIgnored()
	{
		const QByteArray events = hex("00FF0104 74657374"     // text
				"00FF0203 616263"                     // copyright
				"00FF0302 7859"                       // track name
				"00FF0600"                            // marker
				"00FF0804 04020020"                   // time signature
				"00FF5902 0000"                       // key signature
				"00FF7F05 0102030405"                 // a meta event of no known type
				"00F003 7E01F7"                       // system exclusion
				"00F702 0102"                         // escape
				"00903C5A"                            // the only note
				"00B0075A"                            // control change
				"00C005"                              // program change, one data byte
				"00D040"                              // channel pressure, one data byte
				"00E00040"                            // pitch bend
				"00A03C40"                            // after-touch
				"20803C40"                            // note-off
				"00FF2F00");
		QCOMPARE(outcome(oneTrack(events, 128)), strings({noteString(0.0, 0.125, 60, 90, 0)}));
		// A key-off that follows a program change keeps its own bytes.
		QCOMPARE(outcome(oneTrack(hex("00903C5A 00C005 20803C40 00FF2F00"), 128)),
			strings({noteString(0.0, 0.125, 60, 90, 0)}));
	}

	//! Files that hold no note at all are read, not refused.
	void filesWithoutNotesParse()
	{
		QCOMPARE(outcome(fileOf({chunkOf(hex("00FF2F00"))}, 480, 0)), QStringList());
		QCOMPARE(outcome(fileOf({chunkOf(QByteArray()),
						chunkOf(hex("00FF510307A120 00FF7F00 00FF2F00"))})),
			QStringList());
		// A format-0 file that carries three chunks is read as three chunks.
		QCOMPARE(outcome(fileOf({chunkOf(hex("00FF510307A120 00FF2F00")), chunkOf(QByteArray()),
						chunkOf(hex("00903C00 00FF2F00"))},
						480, 0)),
			QStringList());
		// Bytes after the last chunk named by the header are not read as a chunk.
		QCOMPARE(outcome(fileOf({chunkOf(hex("00903C5A 20803C40 00FF2F00"))}, 256)
				+ chunkOf(hex("FFFFFFFF"))
				+ hex("4d54726b00000001 7F")),
			strings({noteString(0.0, 0.0625, 60, 90, 0)}));
	}

	//! A track reads the bytes its own chunk header declared and nothing else.
	void aTrackReadsOnlyItsDeclaredBytes()
	{
		// Track 0 holds four event bytes and declares exactly those four: the note-off
		// of its note is not there, so the note ends at the tick the track stopped at,
		// and track 1 begins right behind those four bytes.
		QCOMPARE(outcome(fileOf({chunkDeclared(4, hex("00903C5A")), oneNoteOfAnotherTrack()}, 256)),
			strings({noteString(0.0, 0.0, 60, 90, 0), noteString(0.0, 0.0625, 71, 90, 0)}));
		// Bytes that look like one more event of the first track are not events of it:
		// that is where the next chunk starts, and those bytes are no chunk.
		QCOMPARE(outcome(headerOf(6, 1, 2, 256) + chunkDeclared(4, hex("00903C5A")) + hex("0090405A 00FF2F00")),
			strings({"! missing MTrk chunk in track 1"}));
		// Four bytes declared out of eight present: the note-on of key 64 behind them
		// is not read, and the bytes behind the last chunk are skipped.
		QCOMPARE(outcome(fileOf({chunkDeclared(4, hex("00903C5A 0090405A"))}, 256)),
			strings({noteString(0.0, 0.0, 60, 90, 0)}));
		// The declared bytes cut an event in half.
		QCOMPARE(outcome(fileOf({chunkDeclared(3, hex("00903C5A 00FF2F00"))})),
			strings({"! truncated event in track 0"}));
		// A declared length that runs past the end of the file is caught here, before
		// a single event of that chunk is read.
		QCOMPARE(outcome(fileOf({chunkDeclared(9, hex("00903C5A"))})),
			strings({"! truncated track chunk in track 0"}));
		QCOMPARE(outcome(fileOf({oneNoteOfAnotherTrack(), chunkDeclared(9, hex("00903C5A"))})),
			strings({"! truncated track chunk in track 1"}));
		// Bytes of the chunk that the events did not use are skipped: the exclusion
		// length behind the end of track is never read, and it would be refused.
		QCOMPARE(outcome(fileOf({chunkDeclared(20,
						hex("00FF2F00") + hex("00F0FF00000000000000000000000000"))})),
			QStringList());
		// Only the chunks the header names are read: this one names a single chunk.
		QCOMPARE(outcome(headerOf(0, 1, 256) + oneNoteOfAnotherTrack()),
			strings({noteString(0.0, 0.0625, 71, 90, 0)}));
		// The ticks of one track do not carry over into the next.
		QCOMPARE(outcome(fileOf({chunkOf(hex("8140 903C5A 00FF2F00")), chunkOf(hex("0090405A 00FF2F00"))}, 256)),
			strings({noteString(0.0, 0.0, 64, 90, 0), noteString(0.375, 0.0, 60, 90, 0)}));
	}

	//! Each key on each channel keeps its own note.
	void keyAndChannelPairsAreIndependent()
	{
		const QByteArray events = hex("009F7F5A 00903C5A 00913C5A 108F7F40 00813C40 00FF2F00");
		QCOMPARE(outcome(oneTrack(events, 128)),
			strings({noteString(0.0, 0.0625, 60, 90, 0), noteString(0.0, 0.0625, 60, 90, 1),
				noteString(0.0, 0.0625, 127, 90, 15)}));
		// Key 127 on channel 15 is an ordinary pair.
		QCOMPARE(outcome(oneTrack(hex("009F7F5A 108F7F40 00FF2F00"), 128)),
			strings({noteString(0.0, 0.0625, 127, 90, 15)}));
	}

	//! Every message of the table, exactly.
	void errorStrings()
	{
		const QString missing = m_dir.path() + QStringLiteral("/nothing-here.mid");
		QCOMPARE(outcomeOfPath(missing), strings({QStringLiteral("! cannot read ") + missing}));
		// `file too large` is shown in bounds() and errorOrderIsPinned(), where its
		// both sides are checked together.

		QCOMPARE(outcome(hex("4d5468")), strings({"! not a SMF file"}));
		QCOMPARE(outcome(hex("52494646 00000000 0001 0001 01e0 4d54726b")), strings({"! not a SMF file"}));
		// MThd is there, but the header is shorter than 14 bytes.
		QCOMPARE(outcome(hex("4d546864 000000 00 0001")), strings({"! not a SMF file"}));

		QCOMPARE(outcome(headerOf(5, 0, 1, 480) + oneNoteOfAnotherTrack()),
			strings({"! bad SMF header length 5"}));
		QCOMPARE(outcome(headerOf(7, 0, 1, 480) + oneNoteOfAnotherTrack()),
			strings({"! bad SMF header length 7"}));
		QCOMPARE(outcome(headerOf(0xFFFFFFFF, 0, 1, 480) + oneNoteOfAnotherTrack()),
			strings({"! bad SMF header length 4294967295"}));

		QCOMPARE(outcome(headerOf(6, 2, 1, 480) + oneNoteOfAnotherTrack()), strings({"! unsupported format 2"}));
		QCOMPARE(outcome(headerOf(6, 65535, 1, 480) + oneNoteOfAnotherTrack()),
			strings({"! unsupported format 65535"}));

		QCOMPARE(outcome(headerOf(6, 1, 0, 480) + oneNoteOfAnotherTrack()), strings({"! no tracks"}));
		QCOMPARE(outcome(headerOf(6, 1, 0, 480) + hex("4d54726b00000004 00FF2F00")), strings({"! no tracks"}));

		QCOMPARE(outcome(headerOf(6, 1, 513, 480)), strings({"! too many tracks"}));

		// Bit 15 set: the SMPTE form, refused and never interpreted.
		QCOMPARE(outcome(headerOf(6, 1, 1, 0xB91E) + oneNoteOfAnotherTrack()),
			strings({"! SMPTE division not supported"}));
		QCOMPARE(outcome(headerOf(6, 1, 1, 0) + oneNoteOfAnotherTrack()), strings({"! invalid division"}));

		QCOMPARE(outcome(headerOf(6, 1, 1, 480)), strings({"! truncated track chunk in track 0"}));
		QCOMPARE(outcome(headerOf(6, 1, 2, 480) + chunkOf(hex("00FF2F00")) + hex("4d54")),
			strings({"! truncated track chunk in track 1"}));
		QCOMPARE(outcome(fileOf({chunkOf(hex("00FF2F00")), chunkDeclared(0xFFFFFF, hex("00903C5A"))})),
			strings({"! truncated track chunk in track 1"}));

		QCOMPARE(outcome(headerOf(6, 1, 1, 480) + hex("4d54686b 00000004 00FF2F00")),
			strings({"! missing MTrk chunk in track 0"}));
		QCOMPARE(outcome(headerOf(6, 1, 2, 480) + chunkOf(hex("00FF2F00")) + hex("4d547258 00000004 00FF2F00")),
			strings({"! missing MTrk chunk in track 1"}));

		QCOMPARE(outcome(fileOf({chunkDeclared(2, hex("7FFF"))})), strings({"! truncated event in track 0"}));
		QCOMPARE(outcome(fileOf({chunkDeclared(1, hex("FF"))})), strings({"! truncated event in track 0"}));
		QCOMPARE(outcome(fileOf({chunkDeclared(5, hex("00FF510307"))})),
			strings({"! truncated event in track 0"}));
		QCOMPARE(outcome(fileOf({chunkDeclared(4, hex("00F0037E"))})), strings({"! truncated event in track 0"}));
		QCOMPARE(outcome(fileOf({chunkDeclared(4, hex("00F7037E"))})), strings({"! truncated event in track 0"}));
		QCOMPARE(outcome(fileOf({chunkDeclared(2, hex("0090"))})), strings({"! truncated event in track 0"}));
		// Nothing behind the end of a chunk is read, even when another chunk follows.
		QCOMPARE(outcome(fileOf({chunkDeclared(1, hex("7F")), oneNoteOfAnotherTrack()})),
			strings({"! truncated event in track 0"}));

		QCOMPARE(outcome(fileOf({chunkOf(hex("FFFFFFFF"))})), strings({"! invalid var length in track 0"}));
		QCOMPARE(outcome(fileOf({chunkOf(hex("00FF51 FFFFFFFF"))})),
			strings({"! invalid var length in track 0"}));
		QCOMPARE(outcome(fileOf({chunkOf(hex("00F0 FFFFFFFF 00"))})),
			strings({"! invalid var length in track 0"}));
		QCOMPARE(outcome(fileOf({chunkOf(hex("00F7 FFFFFFFF 00"))})),
			strings({"! invalid var length in track 0"}));

		QCOMPARE(outcome(fileOf({chunkOf(hex("003C5A 00FF2F00"))})),
			strings({"! no running status in track 0"}));
		// Bytes behind the end of track are not events, running status or not.
		QCOMPARE(outcome(fileOf({chunkOf(hex("00903C5A 60FF2F00 3C5A"))})),
			strings({noteString(0.0, 0.1, 60, 90, 0)}));

		QCOMPARE(outcome(fileOf({chunkOf(hex("00B080"))})), strings({"! invalid data byte in track 0"}));
		QCOMPARE(outcome(fileOf({chunkOf(hex("00E04080"))})), strings({"! invalid data byte in track 0"}));

		QCOMPARE(outcome(fileOf({chunkOf(hex("00FF5102 07A1 00FF2F00"))})),
			strings({"! bad set tempo length in track 0"}));
		QCOMPARE(outcome(fileOf({chunkOf(hex("00FF5104 07A12000 00FF2F00"))})),
			strings({"! bad set tempo length in track 0"}));
		QCOMPARE(outcome(fileOf({chunkOf(hex("00FF5103 000000"))})), strings({"! invalid tempo in track 0"}));

		QCOMPARE(outcome(fileOf({chunkOf(hex("00F000"))})), strings({"! sysex not terminated in track 0"}));
		QCOMPARE(outcome(fileOf({chunkOf(hex("00F002 7E7F"))})), strings({"! sysex not terminated in track 0"}));

		QCOMPARE(outcome(fileOf({chunkOf(varLength(100000001) + hex("FF2F00"))})),
			strings({"! tick position too large in track 0"}));
		QCOMPARE(outcome(oneTrack(notePairs(20001))), strings({"! too many notes in track 0"}));
	}

	//! Where two rules could apply, the one checked first decides.
	void errorOrderIsPinned()
	{
		// The header first, in the table's own order.
		QCOMPARE(outcome(headerOf(9, 2, 0, 0xB91E) + oneNoteOfAnotherTrack()),
			strings({"! bad SMF header length 9"}));
		QCOMPARE(outcome(headerOf(6, 2, 1, 0xB91E) + oneNoteOfAnotherTrack()), strings({"! unsupported format 2"}));
		QCOMPARE(outcome(headerOf(6, 0, 0, 0) + oneNoteOfAnotherTrack()), strings({"! no tracks"}));
		QCOMPARE(outcome(headerOf(6, 1, 513, 0) + oneNoteOfAnotherTrack()), strings({"! too many tracks"}));
		// A chunk's size before its magic: three bytes left, and a lying byte field.
		QCOMPARE(outcome(headerOf(6, 1, 1, 480) + hex("4d5472")),
			strings({"! truncated track chunk in track 0"}));
		QCOMPARE(outcome(headerOf(6, 1, 1, 480) + hex("4d546b 00000900")),
			strings({"! truncated track chunk in track 0"}));
		// A valid header with no chunk after it is a chunk problem, not a magic one.
		QCOMPARE(outcome(headerOf(6, 1, 1, 480)), strings({"! truncated track chunk in track 0"}));
		// The file-level bounds come before any chunk is read at all.
		QCOMPARE(outcome(headerOf(6, 1, 513, 480) + hex("4d546b")), strings({"! too many tracks"}));
		QCOMPARE(outcome(headerOf(6, 1, 1, 480) + chunkOf(hex("00FF2F00")) + QByteArray(33554432, 'x')),
			strings({"! file too large"}));
		// The tick limit comes before the event's own bytes are looked at.
		QCOMPARE(outcome(fileOf({chunkDeclared(4, varLength(100000001))})),
			strings({"! tick position too large in track 0"}));
		QCOMPARE(outcome(fileOf({chunkOf(varLength(100000001) + hex("B080"))})),
			strings({"! tick position too large in track 0"}));
		// A meta or exclusion length that does not fit the chunk is cut short first,
		// whatever its own rules would have said.
		QCOMPARE(outcome(fileOf({chunkDeclared(4, hex("00FF5104"))})), strings({"! truncated event in track 0"}));
		QCOMPARE(outcome(fileOf({chunkDeclared(4, hex("00F004 7E"))})), strings({"! truncated event in track 0"}));
		QCOMPARE(outcome(fileOf({chunkDeclared(4, hex("00F704 7E"))})), strings({"! truncated event in track 0"}));
		// A first data byte is refused even when the second one is missing; a good
		// first byte with a missing second one is the truncated case.
		QCOMPARE(outcome(fileOf({chunkDeclared(3, hex("00B080"))})), strings({"! invalid data byte in track 0"}));
		QCOMPARE(outcome(fileOf({chunkDeclared(3, hex("00903C"))})), strings({"! truncated event in track 0"}));
		// Four continuation bytes at the very end of a chunk still ask for a fifth.
		QCOMPARE(outcome(fileOf({chunkDeclared(7, hex("00FF7F FFFFFFFF"))})),
			strings({"! invalid var length in track 0"}));
		QCOMPARE(outcome(fileOf({chunkDeclared(3, hex("80FF7F"))})), strings({"! truncated event in track 0"}));
		// A chunk that lies about the file is a chunk problem, never an event one.
		QCOMPARE(outcome(fileOf({chunkDeclared(6, hex("00903C"))})),
			strings({"! truncated track chunk in track 0"}));
	}

	//! The bounds of rule 14, on both sides of each.
	void bounds()
	{
		// A file of exactly 33554432 bytes is read; one byte more is refused.
		const QByteArray bigEvents = hex("00FF06") + varLength(33554399) + QByteArray(33554399, 'x')
			+ hex("00FF2F00");
		const QByteArray big = fileOf({chunkOf(bigEvents)});
		QCOMPARE(big.size(), 33554432);
		QCOMPARE(outcome(big), QStringList());
		QCOMPARE(outcome(big + QByteArray(1, 'y')), strings({"! file too large"}));

		// 512 chunks are read, 513 are refused before a chunk is looked at.
		QList<QByteArray> manyTracks;
		for (int i = 0; i < 512; ++i)
		{
			manyTracks << chunkOf(hex("00FF2F00"));
		}
		QCOMPARE(outcome(fileOf(manyTracks)), QStringList());
		QCOMPARE(outcome(headerOf(6, 1, 512, 480) + chunkOf(hex("00FF2F00"))),
			strings({"! truncated track chunk in track 1"}));
		QCOMPARE(outcome(headerOf(6, 1, 513, 480) + oneNoteOfAnotherTrack()), strings({"! too many tracks"}));

		// 20000 notes are read, 20001 are refused, and the message names the track
		// where the limit was crossed.
		{
			QString error = untouched();
			const auto notes = lmms::readMidiNotes(writeFixture(oneTrack(notePairs(20000))), &error);
			QVERIFY(notes.has_value());
			QCOMPARE(static_cast<int>(notes->size()), 20000);
			QCOMPARE(describe(*notes).first(), noteString(0.0, 0.1, 60, 90, 0));
			QCOMPARE(error, untouched());
		}
		QCOMPARE(outcome(fileOf({chunkOf(notePairs(15000)), chunkOf(notePairs(6000))})),
			strings({"! too many notes in track 1"}));
		// A note-on that re-strikes a sounding note starts a note, and counts.
		QByteArray reStruck;
		for (int i = 0; i < 20001; ++i)
		{
			reStruck += hex("00903C5A");
		}
		QCOMPARE(outcome(oneTrack(reStruck)), strings({"! too many notes in track 0"}));

		// A tick position of 100000000 is fine in every track on its own; more is not.
		const QByteArray atTheLimit = varLength(100000000) + hex("903C5A 00803C40 00FF2F00");
		QCOMPARE(outcome(fileOf({chunkOf(atTheLimit), chunkOf(atTheLimit)}, 128)),
			strings({noteString(390625.0, 0.0, 60, 90, 0), noteString(390625.0, 0.0, 60, 90, 0)}));
		QCOMPARE(outcome(fileOf({chunkOf(atTheLimit),
						chunkOf(varLength(60000000) + hex("903C5A") + varLength(50000000) + hex("803C40"))},
						128)),
			strings({"! tick position too large in track 1"}));

		// An unreadable file cannot be read.
		const QString sub = m_dir.path() + QStringLiteral("/a-directory");
		QDir().mkdir(sub);
		QCOMPARE(outcomeOfPath(sub), strings({QStringLiteral("! cannot read ") + sub}));
	}

	//! Whatever bytes the file holds, the call answers and never hangs or crashes.
	void hostileFilesAreRefused()
	{
		QElapsedTimer clock;
		clock.start();

		const QByteArray transcriber = hex("4d546864 00000006 0000 0001 01e0"
				"4d54726b 0000001d"
				"00ff510307a120 00903c5a 8360803c40 0090405a 8360804040 00ff2f00");
		for (int length = 0; length < transcriber.size(); ++length)
		{
			const QByteArray cut = transcriber.left(length);
			const QStringList result = outcome(cut);
			QVERIFY2(!result.isEmpty(), qPrintable(QStringLiteral("a cut to %1 bytes was accepted").arg(length)));
			QVERIFY2(refusalIsKnown(cut),
				qPrintable(QStringLiteral("a cut to %1 bytes: %2").arg(length).arg(result.join("; "))));
		}

		// Every byte where an event could start, with and without a running status.
		for (int value = 0; value < 256; ++value)
		{
			const QByteArray one(1, static_cast<char>(value));
			QVERIFY(refusalIsKnown(fileOf({chunkOf(QByteArray(1, '\0') + one)})));
			QVERIFY(refusalIsKnown(fileOf({chunkOf(hex("00903C5A") + one + hex("00FF2F00"))})));
			for (int second = 0; second < 256; second += 32)
			{
				QVERIFY(refusalIsKnown(fileOf(
					{chunkOf(QByteArray(1, '\0') + one + QByteArray(1, static_cast<char>(second)))})));
			}
		}

		// Deterministic pseudo-random files, with and without a valid header.
		quint32 state = 12345;
		for (int round = 0; round < 300; ++round)
		{
			QByteArray data;
			const int length = static_cast<int>(state % 260);
			for (int i = 0; i < length; ++i)
			{
				state = state * 1103515245u + 12345u;
				data.append(static_cast<char>((state >> 16) & 0xFF));
			}
			QVERIFY(refusalIsKnown(data));
			QVERIFY(refusalIsKnown(headerOf(6, 1, 1 + (round % 3), 480) + data));
			QVERIFY(refusalIsKnown(headerOf(6, 1, 1, 480) + chunkDeclared(static_cast<quint32>(length), data)));
			QVERIFY(refusalIsKnown(
				headerOf(6, 1, 1, 480) + chunkDeclared(static_cast<quint32>(length) + 1 + (round % 5), data)));
		}

		// A chunk length at the top of the range must not make the reader wait.
		QVERIFY(refusalIsKnown(headerOf(6, 1, 1, 480) + hex("4d54726b FFFFFFFF 00")));
		QVERIFY(refusalIsKnown(
			headerOf(6, 1, 2, 480) + chunkOf(hex("00FF2F00")) + hex("4d54726b FFFFFFFF 00")));
		QVERIFY2(clock.elapsed() < 60000,
			qPrintable(QStringLiteral("the hostile files took %1 ms").arg(clock.elapsed())));
	}

	//! 20000 notes over 1.5 million set tempo events, well inside 10 s.
	void manyTempoChangesStayFast()
	{
		QByteArray tempoEvents;
		for (int i = 0; i < 1500000; ++i)
		{
			const quint32 tempo = 250000 + static_cast<quint32>(i % 100);
			tempoEvents += hex("10FF5103");
			tempoEvents.append(static_cast<char>((tempo >> 16) & 0xFF));
			tempoEvents.append(static_cast<char>((tempo >> 8) & 0xFF));
			tempoEvents.append(static_cast<char>(tempo & 0xFF));
		}
		QCOMPARE(tempoEvents.size(), 7 * 1500000);

		// The notes lie far inside the tempo map, so their times can only be found by
		// searching the merged segment times, never by walking the map per note.
		QByteArray noteEvents = varLength(23000000);
		for (int i = 0; i < 20000; ++i)
		{
			const char key = static_cast<char>(60 + (i % 12));
			noteEvents.append('\x90').append(key).append('\x5A');
			noteEvents.append('\x04').append('\x80').append(key).append('\x40');
			noteEvents.append('\x10');
		}
		noteEvents += hex("FF2F00");

		const QByteArray data = fileOf({chunkOf(tempoEvents), chunkOf(noteEvents)});
		QVERIFY(data.size() < 33554432);

		QElapsedTimer clock;
		clock.start();
		QString error = untouched();
		const auto notes = lmms::readMidiNotes(writeFixture(data), &error);
		const qint64 elapsed = clock.elapsed();
		QVERIFY(notes.has_value());
		QCOMPARE(static_cast<int>(notes->size()), 20000);
		QCOMPARE(error, untouched());
		// Every note is 4 ticks long at the tempo in force where it lies: 0.00416..s
		// under the default tempo before the first change, 0.00208..s under the changes.
		for (const lmms::MidiFileNote& note : *notes)
		{
			QVERIFY2(note.length > 0.002 && note.length < 0.0042, qPrintable(QStringLiteral("%1").arg(note.length)));
			QVERIFY2(note.start >= 0.0 && note.velocity > 0.0, qPrintable(QStringLiteral("%1").arg(note.start)));
		}
		QVERIFY2(elapsed < 10000, qPrintable(QStringLiteral("reading took %1 ms").arg(elapsed)));
	}

private:
	QString writeFixture(const QByteArray& data)
	{
		++m_fixtureNumber;
		const QString path = m_dir.path() + QStringLiteral("/fixture%1.mid").arg(m_fixtureNumber);
		QFile file(path);
		if (file.open(QIODevice::WriteOnly))
		{
			file.write(data);
		}
		return path;
	}

	QStringList outcomeOfPath(const QString& path)
	{
		QString error = untouched();
		const std::optional<std::vector<lmms::MidiFileNote>> notes = lmms::readMidiNotes(path, &error);
		if (!notes.has_value())
		{
			return strings({QStringLiteral("! ") + error});
		}
		QStringList result = describe(*notes);
		if (error != untouched())
		{
			result << QStringLiteral("error changed to ") + error;
		}
		return result;
	}

	//! The outcome of a file written into this test's own temporary directory.
	QStringList outcome(const QByteArray& data)
	{
		return outcomeOfPath(writeFixture(data));
	}

	//! True when the file is read, or refused with a message of the table.
	bool refusalIsKnown(const QByteArray& data)
	{
		QString error = untouched();
		const std::optional<std::vector<lmms::MidiFileNote>> notes = lmms::readMidiNotes(writeFixture(data), &error);
		if (!notes.has_value())
		{
			for (const QString& message : knownMessages())
			{
				if (error.startsWith(message))
				{
					return true;
				}
			}
			return false;
		}
		return error == untouched();
	}

	QTemporaryDir m_dir;
	int m_fixtureNumber = 0;
};

QTEST_GUILESS_MAIN(MidiFileReaderTest)

#include "MidiFileReaderTest.moc"
