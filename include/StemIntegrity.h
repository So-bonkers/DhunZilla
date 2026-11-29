/*
 * StemIntegrity.h - verify the stem files of a stem bundle ("stems.json")
 *                   against the sample rate, channel count, frame count and
 *                   sha256 the bundle claims for them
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

#ifndef LMMS_STEM_INTEGRITY_H
#define LMMS_STEM_INTEGRITY_H

#include <vector>

#include <QString>

#include "lmms_export.h"

namespace lmms {

struct StemIntegrityProblem
{
	int stemIndex = -1; // index in the bundle's "stems" array, -1 for a bundle problem
	QString stemName;   // the stem's "name" as written in the bundle, empty for a bundle problem
	QString message;    // human-readable description of the problem
};

/**
	\brief Checks every stem file of a stem bundle against what the bundle claims.
	\param path Path of the bundle file (`stems.json`), as given by the caller.
	\return One entry per problem found, in the order of the bundle's "stems"
		array; empty if the bundle and all its stem files agree. Nothing is
		printed or logged - the caller reports the list.
*/
LMMS_EXPORT std::vector<StemIntegrityProblem> verifyStemBundle(const QString& path);

} // namespace lmms

#endif // LMMS_STEM_INTEGRITY_H
