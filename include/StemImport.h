/*
 * StemImport.h - add a stem bundle ("stems.json", see StemBundle.h) to a song
 *                as named sample tracks, each on its own mixer channel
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

#ifndef LMMS_STEM_IMPORT_H
#define LMMS_STEM_IMPORT_H

#include <QString>

#include "lmms_export.h"

namespace lmms {

class Song;
struct StemBundle;

/**
	\brief Adds the stems of a bundle to a song as sample tracks.
	For each stem, in bundle order, appends to `song` (after its existing
	tracks) a new mixer channel named after the stem, with the default
	routing `createChannel()` gives it (one send to master), a new sample
	track named after the stem routed to that channel, and one sample clip
	at position 0 loaded with the stem's file. Existing tracks and channels
	are not changed. Needs an initialized engine; the bundle is used as
	given, it is NOT re-validated or re-sorted.
	\param bundle A stem bundle, e.g. as read by loadStemBundle().
	\param song The song to append the tracks to.
	\return The number of tracks added (bundle.stems.size()).
*/
LMMS_EXPORT int addStemTracks(const StemBundle& bundle, Song* song);

/**
	\brief Writes `source - sum(stems)` of a stem bundle to a WAV file.
	Every file is read with LMMS's own sample loader (SampleBuffer::fromFile),
	so what is subtracted is what the sample clips later play back. The
	result is written as a stereo, 32-bit float WAV with the sample rate and
	the frame count read from the decoded source file. Residual samples are
	NOT clamped, an empty bundle writes a copy of the source. Needs an
	initialized engine - the sample loader needs the audio engine.
	\param bundle The stem bundle whose stems are subtracted, used as given.
	\param sourceFilePath The source mix, as given by the caller.
	\param residualFilePath The file to write; never overwritten, so an
		existing file (or directory) is an error.
	\param error If not null and the residual was not written, set to a
		human-readable description of the first problem found; left
		unchanged on success. May be null.
	\return True once the file was written, false if nothing was written.
*/
LMMS_EXPORT bool writeStemResidual(const StemBundle& bundle,
	const QString& sourceFilePath, const QString& residualFilePath,
	QString* error = nullptr);

/**
	\brief Adds the residual and the original mix of a source to a song.
	Appends to `song` (after its existing tracks) a sample track named
	"residual" that plays back, then a muted sample track named
	"original mix" as an A/B reference. As in addStemTracks(), each one gets
	a new mixer channel named after the track with the default routing
	`createChannel()` gives it and exactly one sample clip at position 0
	loaded with the given file, keeping auto-resize. Existing tracks and
	channels are not changed. Needs an initialized engine.
	\param residualFilePath The residual WAV to load into "residual".
	\param originalMixFilePath The source mix to load into "original mix".
	\param song The song to append the tracks to.
	\return The number of tracks added (2).
*/
LMMS_EXPORT int addResidualAndOriginalTracks(const QString& residualFilePath,
	const QString& originalMixFilePath, Song* song);

} // namespace lmms

#endif // LMMS_STEM_IMPORT_H
