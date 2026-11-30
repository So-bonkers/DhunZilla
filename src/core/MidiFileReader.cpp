/*
 * MidiFileReader.cpp - read the notes of a standard MIDI file as a plain list of
 *                      notes in seconds, without the engine, a clip or a GUI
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

#include "MidiFileReader.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <QFile>

namespace lmms {
namespace {

//! Largest file accepted, in bytes.
constexpr qint64 maxFileBytes = 33554432;
//! Largest number of track chunks a header may ask for.
constexpr int maxTrackChunks = 512;
//! Largest number of notes started in one file.
constexpr int maxStartedNotes = 20000;
//! Largest tick position reached inside one track.
constexpr qint64 maxTickPosition = 100000000;
//! Microseconds per quarter note before the first set tempo event (120 BPM).
constexpr quint32 defaultTempo = 500000;

//! One note of a track, still in ticks, before the tempo map turns it into seconds.
struct NoteInFile
{
	qint64 startTick = 0;
	qint64 endTick = 0;
	int key = 0;
	int velocityByte = 0;
	int channel = 0;
};

//! One set tempo meta event, kept in file order until the tempo map merges them.
struct TempoChange
{
	qint64 tick = 0;
	quint32 tempo = 0;
};

/**
	The tempo map of a whole file. Every boundary holds the tick where a stretch of
	ticks begins, the seconds reached at that tick and the microseconds per quarter
	note in force from there on, so a tick's time is one binary search plus one
	segment: never a walk over the whole map.
*/
class TempoMap
{
public:
	TempoMap(qint64 ticksPerQuarter, std::vector<TempoChange>& changes) :
		m_ticksPerQuarter(ticksPerQuarter)
	{
		// Several changes at one tick: the last one in file order wins, so the
		// sort keeps the file order of events sharing a tick.
		std::stable_sort(changes.begin(), changes.end(),
			[](const TempoChange& a, const TempoChange& b) {
				return a.tick < b.tick;
			});

		addBoundary(0, defaultTempo);
		for (std::size_t i = 0; i < changes.size();)
		{
			const qint64 tick = changes[i].tick;
			quint32 tempo = changes[i].tempo;
			std::size_t last = i;
			while (last + 1 < changes.size() && changes[last + 1].tick == tick)
			{
				++last;
				tempo = changes[last].tempo;
			}
			i = last + 1;
			addBoundary(tick, tempo);
		}
	}

	double secondsAt(qint64 tick) const
	{
		const auto later = std::upper_bound(m_boundaryTicks.begin(), m_boundaryTicks.end(), tick);
		const std::size_t segment = static_cast<std::size_t>(later - m_boundaryTicks.begin()) - 1;
		return m_secondsAtBoundary[segment]
			+ ((static_cast<double>(tick - m_boundaryTicks[segment]) / static_cast<double>(m_ticksPerQuarter)
					* static_cast<double>(m_tempoOfSegment[segment]))
				/ 1e6);
	}

private:
	void addBoundary(qint64 tick, quint32 tempo)
	{
		if (!m_boundaryTicks.empty() && m_boundaryTicks.back() == tick)
		{
			m_tempoOfSegment.back() = tempo;
			return;
		}
		if (m_boundaryTicks.empty())
		{
			m_secondsAtBoundary.push_back(0.0);
		}
		else
		{
			const double seconds = static_cast<double>(tick - m_boundaryTicks.back())
				/ static_cast<double>(m_ticksPerQuarter) * static_cast<double>(m_tempoOfSegment.back());
			m_secondsAtBoundary.push_back(m_secondsAtBoundary.back() + seconds / 1e6);
		}
		m_boundaryTicks.push_back(tick);
		m_tempoOfSegment.push_back(tempo);
	}

	qint64 m_ticksPerQuarter = 1;
	std::vector<qint64> m_boundaryTicks;
	std::vector<double> m_secondsAtBoundary;
	std::vector<quint32> m_tempoOfSegment;
};


QString trackMessage(const char* message, int trackNumber)
{
	return QString::fromLatin1(message) + QString::number(trackNumber);
}


quint8 byteAt(const QByteArray& file, qsizetype position)
{
	return static_cast<quint8>(file.at(static_cast<int>(position)));
}


quint32 bigEndian32(const QByteArray& file, qsizetype position)
{
	return (static_cast<quint32>(byteAt(file, position)) << 24)
		| (static_cast<quint32>(byteAt(file, position + 1)) << 16)
		| (static_cast<quint32>(byteAt(file, position + 2)) << 8) | static_cast<quint32>(byteAt(file, position + 3));
}


quint16 bigEndian16(const QByteArray& file, qsizetype position)
{
	return (static_cast<quint16>(byteAt(file, position)) << 8) | static_cast<quint16>(byteAt(file, position + 1));
}


/**
	Reads one SMF variable-length number at `position`, moving it past the bytes
	used. The number has to end inside `eventEnd`; four bytes that still ask for a
	fifth are refused.
*/
bool readVariableLength(
	const QByteArray& file,
	qsizetype& position,
	qsizetype eventEnd,
	quint32& value,
	int trackNumber,
	QString& error)
{
	value = 0;
	for (int byteNumber = 0; byteNumber < 4; ++byteNumber)
	{
		if (position >= eventEnd)
		{
			error = trackMessage("truncated event in track ", trackNumber);
			return false;
		}
		const quint8 current = byteAt(file, position++);
		value = (value << 7) | (current & 0x7F);
		if ((current & 0x80) == 0)
		{
			return true;
		}
	}
	error = trackMessage("invalid var length in track ", trackNumber);
	return false;
}


/**
	Reads one track's events, inside the bytes its own chunk header declared. The
	notes and the set tempo events found here are appended to `notes` and
	`changes`; nothing of one track reaches into another.
*/
bool readTrack(const QByteArray& file, qsizetype eventStart, qsizetype eventEnd, int trackNumber,
	std::vector<NoteInFile>& notes, std::vector<TempoChange>& changes, int& notesStarted, QString& error)
{
	// Which note, index into `notes`, is sounding on every key of every channel.
	std::vector<int> sounding(16 * 128, -1);
	qsizetype position = eventStart;
	qint64 tick = 0;
	int runningStatus = -1;

	while (position < eventEnd)
	{
		quint32 delta = 0;
		if (!readVariableLength(file, position, eventEnd, delta, trackNumber, error))
		{
			return false;
		}
		tick += static_cast<qint64>(delta);
		if (tick > maxTickPosition)
		{
			error = trackMessage("tick position too large in track ", trackNumber);
			return false;
		}
		if (position >= eventEnd)
		{
			error = trackMessage("truncated event in track ", trackNumber);
			return false;
		}

		const quint8 first = byteAt(file, position);
		int status = first;
		if (first < 0x80)
		{
			if (runningStatus < 0)
			{
				error = trackMessage("no running status in track ", trackNumber);
				return false;
			}
			status = runningStatus;
		}
		else
		{
			++position;
			if (status >= 0x80 && status <= 0xEF)
			{
				runningStatus = status;
			}
		}

		const int kind = status & 0xF0;
		if (status >= 0x80 && status <= 0xEF)
		{
			// Program change and channel pressure carry one data byte, the rest
			// of the channel messages carry two.
			const int dataBytes = (kind == 0xC0 || kind == 0xD0) ? 1 : 2;
			int firstData = -1;
			int secondData = -1;
			for (int i = 0; i < dataBytes; ++i)
			{
				if (position >= eventEnd)
				{
					error = trackMessage("truncated event in track ", trackNumber);
					return false;
				}
				const quint8 current = byteAt(file, position++);
				if ((current & 0x80) != 0)
				{
					error = trackMessage("invalid data byte in track ", trackNumber);
					return false;
				}
				if (i == 0)
				{
					firstData = current;
				}
				else
				{
					secondData = current;
				}
			}

			const int channel = status & 0x0F;
			if (kind == 0x80 || kind == 0x90)
			{
				int& slot = sounding[channel * 128 + firstData];
				if (kind == 0x90 && secondData > 0)
				{
					// A note-on on a key that is already sounding ends the note
					// before it at this very tick and starts a new one with its own
					// velocity.
					if (slot >= 0)
					{
						notes[slot].endTick = tick;
					}
					if (notesStarted >= maxStartedNotes)
					{
						error = trackMessage("too many notes in track ", trackNumber);
						return false;
					}
					++notesStarted;
					notes.push_back(NoteInFile{tick, tick, firstData, secondData, channel});
					slot = static_cast<int>(notes.size()) - 1;
				}
				else if (slot >= 0)
				{
					// Note-off, and a note-on whose velocity is 0, end the note
					// sounding on this key and channel; nothing happens if none is.
					notes[slot].endTick = tick;
					slot = -1;
				}
			}
		}
		else if (status == 0xFF)
		{
			if (position >= eventEnd)
			{
				error = trackMessage("truncated event in track ", trackNumber);
				return false;
			}
			const quint8 metaType = byteAt(file, position++);
			quint32 length = 0;
			if (!readVariableLength(file, position, eventEnd, length, trackNumber, error))
			{
				return false;
			}
			if (length > static_cast<quint32>(eventEnd - position))
			{
				error = trackMessage("truncated event in track ", trackNumber);
				return false;
			}
			if (metaType == 0x51)
			{
				if (length != 3)
				{
					error = trackMessage("bad set tempo length in track ", trackNumber);
					return false;
				}
				const quint32 tempo
					= (static_cast<quint32>(byteAt(file, position)) << 16)
						| (static_cast<quint32>(byteAt(file, position + 1)) << 8) | byteAt(file, position + 2);
				if (tempo == 0)
				{
					error = trackMessage("invalid tempo in track ", trackNumber);
					return false;
				}
				changes.push_back(TempoChange{tick, tempo});
			}
			position += static_cast<qsizetype>(length);
			if (metaType == 0x2F)
			{
				// End of track: the bytes this chunk still holds are not events,
				// and the next chunk is read normally.
				break;
			}
		}
		else if (status == 0xF0 || status == 0xF7)
		{
			quint32 length = 0;
			if (!readVariableLength(file, position, eventEnd, length, trackNumber, error))
			{
				return false;
			}
			if (length > static_cast<quint32>(eventEnd - position))
			{
				error = trackMessage("truncated event in track ", trackNumber);
				return false;
			}
			if (status == 0xF0 && (length == 0 || byteAt(file, position + static_cast<qsizetype>(length) - 1) != 0xF7))
			{
				error = trackMessage("sysex not terminated in track ", trackNumber);
				return false;
			}
			position += static_cast<qsizetype>(length);
		}
		// 0xF1-0xF6 and 0xF8-0xFE are skipped: no data bytes of their own, and the
		// running status of the track stays exactly as it was.
	}

	// A note that is never turned off ends at the tick this track stopped at.
	for (int index : sounding)
	{
		if (index >= 0)
		{
			notes[index].endTick = tick;
		}
	}
	return true;
}


std::vector<MidiFileNote> toSeconds(qint64 ticksPerQuarter, std::vector<TempoChange>& changes,
	std::vector<NoteInFile>& notes)
{
	const TempoMap tempoMap(ticksPerQuarter, changes);
	std::vector<MidiFileNote> result;
	result.reserve(notes.size());
	for (const NoteInFile& note : notes)
	{
		const double start = tempoMap.secondsAt(note.startTick);
		const double end = tempoMap.secondsAt(note.endTick);
		result.push_back(
			MidiFileNote{start, end - start, note.key, static_cast<double>(note.velocityByte) / 127.0, note.channel});
	}

	// Notes equal in start, key and channel keep the order of their note-on
	// events, so the order a file fully determines.
	std::stable_sort(result.begin(), result.end(),
		[](const MidiFileNote& a, const MidiFileNote& b) {
			if (a.start != b.start)
			{
				return a.start < b.start;
			}
			if (a.key != b.key)
			{
				return a.key < b.key;
			}
			return a.channel < b.channel;
		});
	return result;
}

} // namespace


std::optional<std::vector<MidiFileNote>> readMidiNotes(const QString& path, QString* error)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("cannot read ") + path;
		}
		return std::nullopt;
	}
	if (file.size() > maxFileBytes)
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("file too large");
		}
		return std::nullopt;
	}
	const QByteArray data = file.readAll();
	if (data.isEmpty() && file.error() != QFileDevice::NoError)
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("cannot read ") + path;
		}
		return std::nullopt;
	}

	auto refused = [&](const QString& message) {
		if (error != nullptr)
		{
			*error = message;
		}
		return std::nullopt;
	};

	if (data.size() < 14 || data.at(0) != 'M' || data.at(1) != 'T' || data.at(2) != 'h' || data.at(3) != 'd')
	{
		return refused(QStringLiteral("not a SMF file"));
	}
	const quint32 headerLength = bigEndian32(data, 4);
	if (headerLength != 6)
	{
		return refused(QString::fromLatin1("bad SMF header length ") + QString::number(headerLength));
	}
	const quint16 format = bigEndian16(data, 8);
	if (format != 0 && format != 1)
	{
		return refused(QString::fromLatin1("unsupported format ") + QString::number(format));
	}
	const quint16 trackChunks = bigEndian16(data, 10);
	if (trackChunks == 0)
	{
		return refused(QStringLiteral("no tracks"));
	}
	if (trackChunks > maxTrackChunks)
	{
		return refused(QStringLiteral("too many tracks"));
	}
	const quint16 division = bigEndian16(data, 12);
	if ((division & 0x8000) != 0)
	{
		return refused(QStringLiteral("SMPTE division not supported"));
	}
	if (division == 0)
	{
		return refused(QStringLiteral("invalid division"));
	}

	std::vector<NoteInFile> notes;
	std::vector<TempoChange> changes;
	int notesStarted = 0;

	qsizetype position = 14;
	for (int trackNumber = 0; trackNumber < static_cast<int>(trackChunks); ++trackNumber)
	{
		if (data.size() - position < 8)
		{
			return refused(trackMessage("truncated track chunk in track ", trackNumber));
		}
		if (data.at(static_cast<int>(position)) != 'M' || data.at(static_cast<int>(position) + 1) != 'T'
			|| data.at(static_cast<int>(position) + 2) != 'r' || data.at(static_cast<int>(position) + 3) != 'k')
		{
			return refused(trackMessage("missing MTrk chunk in track ", trackNumber));
		}
		const quint32 chunkLength = bigEndian32(data, position + 4);
		if (chunkLength > static_cast<quint32>(data.size() - position - 8))
		{
			return refused(trackMessage("truncated track chunk in track ", trackNumber));
		}
		const qsizetype eventEnd = position + 8 + static_cast<qsizetype>(chunkLength);
		QString trackProblem;
		if (!readTrack(data, position + 8, eventEnd, trackNumber, notes, changes, notesStarted, trackProblem))
		{
			return refused(trackProblem);
		}
		position = eventEnd;
	}

	return toSeconds(static_cast<qint64>(division), changes, notes);
}

} // namespace lmms
