/*
 * ProjectSummary.cpp - read the session (tempo, tracks with clips, mixer) of
 *                      a song as one JSON object
 *
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General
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

#include "ProjectSummary.h"

#include <algorithm>
#include <vector>

#include <QJsonArray>
#include <QtGlobal>

#include "Clip.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"


namespace lmms
{


namespace
{

//! The track type as the stable word a summary uses for it.
QString trackTypeWord(Track::Type type)
{
	switch( type )
	{
	case Track::Type::Instrument: return "instrument";
	case Track::Type::Pattern: return "pattern";
	case Track::Type::Sample: return "sample";
	case Track::Type::Automation: return "automation";
	// Event and Video can never be created and a song's hidden automation
	// track is not in its track list, so nothing but "unknown" here.
	default: return "unknown";
	}
}


//! The mixer channel a track plays through, or -1 when its track type has no
//! mixer-channel model. Only sample tracks and instrument tracks own one: a
//! pattern track plays instruments but derives from Track, not from
//! InstrumentTrack, so it has to be asked as a SampleTrack/InstrumentTrack
//! and never simply cast.
int trackMixerChannel(Track* track)
{
	if( auto* sampleTrack = dynamic_cast<SampleTrack*>( track ) )
	{
		return sampleTrack->mixerChannelModel()->value();
	}
	if( auto* instrumentTrack = dynamic_cast<InstrumentTrack*>( track ) )
	{
		return instrumentTrack->mixerChannelModel()->value();
	}
	return -1;
}


//! A model value rounded to 2 decimals, so that one song always summarizes to
//! identical JSON.
double roundedValue(float value)
{
	return qRound( value * 100.0 ) / 100.0;
}


QJsonObject clipSummary(Clip* clip)
{
	QJsonObject clipObject;
	clipObject["position"] = clip->startPosition().getTicks();
	clipObject["length"] = clip->length().getTicks();
	// The sample file exactly as the song stores it - never resolved, so the
	// summary can not contain an absolute path the project does not have.
	if( auto* sampleClip = dynamic_cast<SampleClip*>( clip ) )
	{
		clipObject["sampleFile"] = sampleClip->sampleFile();
	}
	return clipObject;
}


QJsonObject trackSummary(Track* track)
{
	QJsonObject trackObject;
	trackObject["name"] = track->name();
	trackObject["type"] = trackTypeWord( track->type() );
	trackObject["muted"] = track->isMuted();
	trackObject["solo"] = track->isSolo();
	trackObject["mixerChannel"] = trackMixerChannel( track );
	trackObject["clipCount"] = static_cast<int>( track->getClips().size() );

	// A copy, because the summary lists clips by position while the track
	// keeps them in the order they were added - and a stable sort so that
	// clips at the same position keep that order.
	auto clips = track->getClips();
	std::stable_sort( clips.begin(), clips.end(),
		[]( const Clip* a, const Clip* b )
		{
			return a->startPosition().getTicks() < b->startPosition().getTicks();
		} );

	QJsonArray clipArray;
	for( auto* clip : clips )
	{
		clipArray.append( clipSummary( clip ) );
	}
	trackObject["clips"] = clipArray;

	return trackObject;
}


QJsonObject mixerChannelSummary(MixerChannel* channel)
{
	QJsonObject channelObject;
	channelObject["index"] = channel->index();
	channelObject["name"] = channel->m_name;
	channelObject["volume"] = roundedValue( channel->m_volumeModel.value() );
	channelObject["muted"] = channel->m_muteModel.value();
	channelObject["solo"] = channel->m_soloModel.value();

	// A copy, for the same reason as the clips of a track: sends by target,
	// stable so that anything the sort does not order stays as it is.
	MixerRouteVector sends = channel->m_sends;
	std::stable_sort( sends.begin(), sends.end(),
		[]( const MixerRoute* a, const MixerRoute* b )
		{
			return a->receiverIndex() < b->receiverIndex();
		} );

	QJsonArray sendArray;
	for( auto* route : sends )
	{
		QJsonObject sendObject;
		sendObject["to"] = static_cast<int>( route->receiverIndex() );
		sendObject["amount"] = roundedValue( route->amount()->value() );
		sendArray.append( sendObject );
	}
	channelObject["sends"] = sendArray;

	return channelObject;
}

} // namespace


QJsonObject projectSummary(Song* song)
{
	if( song == nullptr )
	{
		return {};
	}

	QJsonObject summary;
	summary["tempo"] = song->getTempo();

	QJsonObject timeSignature;
	timeSignature["numerator"] = song->getTimeSigModel().numeratorModel().value();
	timeSignature["denominator"] = song->getTimeSigModel().denominatorModel().value();
	summary["timeSignature"] = timeSignature;

	// The song's own cached length in whole bars - never recomputed here.
	summary["length"] = song->length();

	QJsonArray trackArray;
	for( auto* track : song->tracks() )
	{
		trackArray.append( trackSummary( track ) );
	}
	summary["tracks"] = trackArray;

	Mixer* mixer = Engine::mixer();
	const int numChannels = static_cast<int>( mixer->numChannels() );
	QJsonArray channelArray;
	for( int i = 0; i < numChannels; ++i )
	{
		channelArray.append( mixerChannelSummary( mixer->mixerChannel( i ) ) );
	}
	summary["mixerChannels"] = channelArray;

	return summary;
}


} // namespace lmms
