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

} // namespace lmms

#endif // LMMS_STEM_IMPORT_H
