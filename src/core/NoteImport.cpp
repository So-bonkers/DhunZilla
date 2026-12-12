/*
 * NoteImport.cpp - implementation of addNoteTrack(): put a plain list of notes
 *                  in seconds into a song as one instrument track holding one
 *                  MIDI clip, on its own mixer channel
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

#include "NoteImport.h"

#include <cmath>
#include <vector>

#include <QString>

#include "AutomationClip.h"
#include "DetuningHelper.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "LmmsTypes.h"
#include "MidiClip.h"
#include "MidiFileReader.h"
#include "Mixer.h"
#include "Note.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"


namespace lmms
{


namespace
{


/* A note may end at most this far into the song. It stays far below tick_t's
	own maximum on purpose: the clip rounds its length up to whole bars and
	that must not overflow. */
constexpr long long maxNoteEndTick = 2000000000;


//! A note whose seconds have already become whole ticks.
struct PreparedNote
{
	tick_t position = 0;
	tick_t length = 0;
	int key = 0;
	volume_t volume = 0;
};


} // namespace


bool addNoteTrack(const std::vector<MidiFileNote>& notes, const QString& name,
	Song* song, QString* error, const std::vector<std::vector<PitchBendPoint>>& curves)
{
	auto fail = [error](const QString& message)
	{
		if( error )
		{
			*error = message;
		}
		return false;
	};

	if( name.isEmpty() )
	{
		return fail( QStringLiteral("track name must not be empty") );
	}
	if( notes.empty() )
	{
		return fail( QStringLiteral("no notes to add") );
	}
	if( !curves.empty() && curves.size() != notes.size() )
	{
		return fail( QStringLiteral("there must be one pitch bend curve per note") );
	}

	// The tempo the song has right now, and the same relation
	// Engine::framesPerTick() uses; the tempo itself is never changed.
	const double ticksPerSecond = double( DefaultTicksPerBar )
		* double( song->getTempo() ) / 240.0;

	// Every note is read and converted before anything is added, so a bad
	// note at the end of the list can never leave a half-built track behind.
	auto prepared = std::vector<PreparedNote>();
	prepared.reserve( notes.size() );

	for( std::size_t i = 0; i < notes.size(); ++i )
	{
		const auto& note = notes[i];
		const QString which = QString( "note %1" ).arg( int( i ) + 1 );

		if( !std::isfinite( note.start ) || note.start < 0.0 )
		{
			return fail( which + QStringLiteral(
				": start must be a finite number of seconds at least 0" ) );
		}
		if( !std::isfinite( note.length ) || note.length < 0.0 )
		{
			return fail( which + QStringLiteral(
				": length must be a finite number of seconds at least 0" ) );
		}
		if( note.key < 0 || note.key >= NumKeys )
		{
			return fail( which + QStringLiteral(
				": key must be between 0 and 127" ) );
		}
		if( !std::isfinite( note.velocity ) || note.velocity < 0.0
			|| note.velocity > 1.0 )
		{
			return fail( which + QStringLiteral(
				": velocity must be a finite number between 0 and 1" ) );
		}

		// Checked on the seconds, before they are converted: llround() of a
		// value out of the tick range is undefined, so a huge finite value
		// such as 1e300 has to be refused here. The margin only has to cover
		// the two roundings to whole ticks below, which is nowhere near the
		// rounding error of these products; the exact check is still the one
		// that decides.
		const double limit = double( maxNoteEndTick ) + 8.0;
		if( note.start * ticksPerSecond > limit
			|| note.length * ticksPerSecond > limit
			|| ( note.start + note.length ) * ticksPerSecond > limit )
		{
			return fail( which + QStringLiteral( " is too far into the song" ) );
		}

		// std::llround rounds an exact half away from zero, which is what the
		// seconds -> ticks conversion has to do.
		const long long position = std::llround( note.start * ticksPerSecond );
		long long length = std::llround( note.length * ticksPerSecond );
		if( length < 1 )
		{
			// A note shorter than one tick is still a note.
			length = 1;
		}
		// Added in 64 bits: position and length can each be in range while
		// their sum is far beyond tick_t.
		if( position + length > maxNoteEndTick )
		{
			return fail( which + QStringLiteral( " is too far into the song" ) );
		}

		if( !curves.empty() )
		{
			for( const auto& point : curves[i] )
			{
				if( !std::isfinite( point.time ) || point.time < 0.0
					|| point.time > note.length )
				{
					return fail( which + QStringLiteral(
						": pitch bend time must be inside the note" ) );
				}
				if( !std::isfinite( point.cents ) || std::abs( point.cents ) > 1200.0 )
				{
					return fail( which + QStringLiteral(
						": pitch bend must be between -1200 and 1200 cents" ) );
				}
			}
		}

		prepared.push_back( PreparedNote{
			tick_t( position ),
			tick_t( length ),
			note.key,
			volume_t( std::llround( note.velocity * 100.0 ) )
		} );
	}

	// Create the mixer channel before the track: the track's mixer-channel
	// model only gets its range 0..numChannels()-1 at construction and
	// nothing widens it outside the GUI, so a channel created later would be
	// out of range and setValue would clamp to 0 (master).
	const int channelIndex = Engine::mixer()->createChannel();
	Engine::mixer()->mixerChannel( channelIndex )->m_name = name;

	auto track = static_cast<InstrumentTrack*>(
		Track::create( Track::Type::Instrument, song ) );
	track->mixerChannelModel()->setValue( channelIndex );

	// loadInstrument() matches the plugin name case-sensitively, silently
	// falls back to a DummyInstrument for a name that is not there, and
	// renames the track to the plugin's display name - so the name comes
	// after it.
	track->loadInstrument( QStringLiteral( "tripleoscillator" ) );
	track->setName( name );

	auto clip = static_cast<MidiClip*>( track->createClip( TimePos( 0 ) ) );
	for( std::size_t i = 0; i < prepared.size(); ++i )
	{
		const auto& note = prepared[i];
		// Not quantized: that would dereference the GUI's piano roll, which
		// does not exist headless, and the positions are already the ticks.
		Note* added = clip->addNote( Note( TimePos( note.length ),
			TimePos( note.position ), note.key, note.volume ), false );

		if( curves.empty() || curves[i].empty() )
		{
			continue;
		}

		// The detuning is in semitones, ticks from the note's own start;
		// createDetuning() already put a tick-0 point there, dropped first.
		added->createDetuning();
		added->detuning()->automationClip()->clear();
		for( const auto& point : curves[i] )
		{
			added->detuning()->automationClip()->putValue(
				TimePos( tick_t( std::llround( point.time * ticksPerSecond ) ) ),
				float( point.cents / 100.0 ), false, true );
		}
	}

	return true;
}


} // namespace lmms
