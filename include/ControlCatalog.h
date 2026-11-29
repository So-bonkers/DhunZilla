/*
 * ControlCatalog.h - read every automatable control of a song (its own
 *                    models, its tracks' models and the mixer channels'
 *                    models) as one JSON list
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

#ifndef LMMS_CONTROL_CATALOG_H
#define LMMS_CONTROL_CATALOG_H

#include <QString>

#include "lmms_export.h"

namespace lmms {

class Song;

/**
	\brief Reads every automatable control of a song as one JSON array.
	The array holds, in this order: the automatable direct children of the
	song object itself (construction order), then the automatable direct
	children of every track of `song->tracks()` in that order, then - per
	mixer channel of `Engine::mixer()`, index order - its volume, mute and
	solo model. The walk never recurses, so models of clips, instruments,
	plugins and effects stay out. Every entry is an object with exactly
	`default`, `kind`, `max`, `min`, `name`, `owner`, `scope`, `step` and
	`value` - plus `options` for a `combo` - naming the model (`name` is its
	`displayName()` verbatim), its owner ("song", the track's name, the
	channel's name), its scope ("song", "track" or "mixer"), its kind
	("float", "int", "bool" or "combo") and its own numbers: a bool reports
	all five numbers as JSON booleans, an int and a combo as JSON integers
	and a float rounded to 6 decimals; `default` is the model's initial
	value. The text is returned as one line of compact JSON, never printed.
	Read-only: nothing is created, changed or deleted, and two calls on an
	unchanged song give byte-identical text. Needs an initialized engine
	(`Engine::init(true)`), since the mixer is reached through
	`Engine::mixer()`. \param song The song to read, or nullptr for `[]`.
*/
LMMS_EXPORT QString controlCatalogJson( Song* song );

} // namespace lmms

#endif // LMMS_CONTROL_CATALOG_H
