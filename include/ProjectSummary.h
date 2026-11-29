/*
 * ProjectSummary.h - read the session (tempo, tracks with clips, mixer) of a
 *                    song as one JSON object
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

#ifndef LMMS_PROJECT_SUMMARY_H
#define LMMS_PROJECT_SUMMARY_H

#include <QJsonObject>

#include "lmms_export.h"

namespace lmms {

class Song;

/**
	\brief Reads the current state of a song as one JSON object.
	Returns the song's `tempo`, its `timeSignature` (`numerator` and
	`denominator`), its `length` in whole bars, one entry per track of
	`song->tracks()` under `tracks` - name, type word, mute/solo, the mixer
	channel it plays through (-1 when the track type has none), and its
	clips sorted by position, sample clips carrying their `sampleFile`
	exactly as the project stores it - and one entry per mixer channel under
	`mixerChannels` (index 0 is master), each with name, volume, mute/solo
	and its sends sorted by target channel. Read-only: nothing in the song,
	its tracks, clips or the mixer is changed, and calling it twice on an
	unchanged song gives identical JSON. Needs an initialized engine, since
	the mixer part reads `Engine::mixer()`.
	\param song The song to read, or nullptr for an empty object.
*/
LMMS_EXPORT QJsonObject projectSummary(Song* song);

} // namespace lmms

#endif // LMMS_PROJECT_SUMMARY_H
