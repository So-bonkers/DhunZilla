/*
 * StemImport.cpp - implementation of addStemTracks(): put the stems of a
 *                  stem bundle into a song, one sample track per stem,
 *                  each on its own mixer channel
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

#include "StemImport.h"

#include "Engine.h"
#include "Mixer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StemBundle.h"
#include "TimePos.h"
#include "Track.h"


namespace lmms
{


int addStemTracks(const StemBundle& bundle, Song* song)
{
	for( const auto& stem : bundle.stems )
	{
		// Create the mixer channel before the track: SampleTrack's mixer-
		// channel model only gets its range 0..numChannels()-1 at
		// construction and nothing widens it outside the GUI, so a channel
		// created later would be out of range and setValue would clamp to 0.
		const int channelIndex = Engine::mixer()->createChannel();
		Engine::mixer()->mixerChannel( channelIndex )->m_name = stem.name;

		auto track = static_cast<SampleTrack*>(
			Track::create( Track::Type::Sample, song ) );
		track->setName( stem.name );
		track->mixerChannelModel()->setValue( channelIndex );

		// The clip keeps auto-resize, so its length is the sample's length.
		auto clip = static_cast<SampleClip*>( track->createClip( TimePos( 0 ) ) );
		clip->setSampleFile( stem.filePath );
	}

	return static_cast<int>( bundle.stems.size() );
}


} // namespace lmms
