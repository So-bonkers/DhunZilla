/*
 * StemImport.cpp - implementation of addStemTracks(), writeStemResidual() and
 *                  addResidualAndOriginalTracks(): put the stems of a stem
 *                  bundle into a song, one sample track per stem, each on its
 *                  own mixer channel, and - for a source mix - the residual
 *                  and the source itself as two further tracks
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

#include <sndfile.h>

#include <QFileInfo>
#include <QString>
#include <QFile>

#include <vector>

#include "Engine.h"
#include "Mixer.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StemBundle.h"
#include "TimePos.h"
#include "Track.h"


namespace lmms
{


namespace
{

// SampleBuffer is always stereo (the sample loader upmixes mono), so the
// residual is stereo too.
constexpr int residualChannels = 2;


/*! Appends a sample track named `name` holding a single clip at position 0
	loaded from `sampleFile` to `song`, on a new mixer channel named `name`,
	and returns that track. */
Track* addSampleTrackWithOwnChannel(const QString& name, const QString& sampleFile,
	Song* song)
{
	// Create the mixer channel before the track: SampleTrack's mixer-
	// channel model only gets its range 0..numChannels()-1 at
	// construction and nothing widens it outside the GUI, so a channel
	// created later would be out of range and setValue would clamp to 0.
	const int channelIndex = Engine::mixer()->createChannel();
	Engine::mixer()->mixerChannel( channelIndex )->m_name = name;

	auto track = static_cast<SampleTrack*>(
		Track::create( Track::Type::Sample, song ) );
	track->setName( name );
	track->mixerChannelModel()->setValue( channelIndex );

	// The clip keeps auto-resize, so its length is the sample's length.
	auto clip = static_cast<SampleClip*>( track->createClip( TimePos( 0 ) ) );
	clip->setSampleFile( sampleFile );

	return track;
}

} // namespace


int addStemTracks(const StemBundle& bundle, Song* song)
{
	for( const auto& stem : bundle.stems )
	{
		addSampleTrackWithOwnChannel( stem.name, stem.filePath, song );
	}

	return static_cast<int>( bundle.stems.size() );
}


bool writeStemResidual(const StemBundle& bundle,
	const QString& sourceFilePath, const QString& residualFilePath,
	QString* error)
{
	auto fail = [error](const QString& message)
	{
		if( error )
		{
			*error = message;
		}
		return false;
	};

	// An existing file is never overwritten, and nothing is read for that.
	// exists() is true for a directory at that path as well.
	if( QFileInfo::exists( residualFilePath ) )
	{
		return fail( QString("residual file %1 already exists").arg( residualFilePath ) );
	}

	// The source first: a source problem wins over any stem problem.
	const auto source = SampleBuffer::fromFile( sourceFilePath );
	if( !source || source->empty() )
	{
		return fail( QString("cannot read source file %1").arg( sourceFilePath ) );
	}

	const auto sourceFrames = static_cast<qsizetype>( source->size() );
	const auto sourceRate = static_cast<int>( source->sampleRate() );

	// The residual starts out as the source and every stem is subtracted
	// from it. Nothing is clamped: the residual closes the gap between the
	// source and the sum of the stems, even outside [-1, 1].
	auto residual = std::vector<sample_t>();
	residual.reserve( static_cast<std::size_t>( sourceFrames ) * residualChannels );
	for( const auto& frame : *source )
	{
		residual.push_back( frame.left() );
		residual.push_back( frame.right() );
	}

	for( const auto& stem : bundle.stems )
	{
		const auto samples = SampleBuffer::fromFile( stem.filePath );
		if( !samples || samples->empty() )
		{
			return fail( QString("cannot read stem file %1").arg( stem.filePath ) );
		}
		// Rates come from the files - a stem is compared against the source,
		// never against the engine's output rate.
		if( static_cast<int>( samples->sampleRate() ) != sourceRate )
		{
			return fail( QString("stem %1 has sample rate %2 Hz, the source has %3 Hz")
				.arg( stem.name )
				.arg( static_cast<int>( samples->sampleRate() ) )
				.arg( sourceRate ) );
		}
		const auto stemFrames = static_cast<qsizetype>( samples->size() );
		if( stemFrames != sourceFrames )
		{
			return fail( QString("stem %1 has %2 frames, the source has %3 frames")
				.arg( stem.name )
				.arg( stemFrames )
				.arg( sourceFrames ) );
		}

		for( qsizetype frame = 0; frame < sourceFrames; ++frame )
		{
			residual[frame * residualChannels] -= samples->data()[frame].left();
			residual[frame * residualChannels + 1] -= samples->data()[frame].right();
		}
	}

	// Every check is done, so this is the only failure left: the file itself.
	auto file = QFile( residualFilePath );
	if( !file.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
	{
		return fail( QString("cannot write residual file %1").arg( residualFilePath ) );
	}

	auto sfInfo = SF_INFO{};
	sfInfo.samplerate = sourceRate;
	sfInfo.channels = residualChannels;
	sfInfo.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
	sfInfo.sections = 1;
	sfInfo.seekable = 0;

	SNDFILE* sndFile = sf_open_fd( file.handle(), SFM_WRITE, &sfInfo, false );
	if( sndFile == nullptr || sf_error( sndFile ) != 0 )
	{
		if( sndFile != nullptr )
		{
			sf_close( sndFile );
		}
		file.close();
		file.remove();
		return fail( QString("cannot write residual file %1").arg( residualFilePath ) );
	}

	// sf_writef_float counts frames (channels interleaved floats each), as in
	// AudioFileWave's export.
	const sf_count_t written = sf_writef_float( sndFile, residual.data(),
		static_cast<sf_count_t>( sourceFrames ) );

	sf_close( sndFile );
	file.close();

	if( written != static_cast<sf_count_t>( sourceFrames ) )
	{
		file.remove(); // a half-written residual is no use to anybody
		return fail( QString("cannot write residual file %1").arg( residualFilePath ) );
	}

	return true;
}


int addResidualAndOriginalTracks(const QString& residualFilePath,
	const QString& originalMixFilePath, Song* song)
{
	addSampleTrackWithOwnChannel( "residual", residualFilePath, song );

	// The source is only a reference to A/B the stems against, so it stays
	// out of the way of the playback the residual makes complete.
	addSampleTrackWithOwnChannel( "original mix", originalMixFilePath, song )->setMuted( true );

	return 2;
}


} // namespace lmms
