/*
 * StemBundle.h - read and validate a stem bundle ("stems.json") written by the
 *                DhunZilla AI sidecar next to its stem WAV files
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

#ifndef LMMS_STEM_BUNDLE_H
#define LMMS_STEM_BUNDLE_H

#include <optional>
#include <vector>

#include <QString>

#include "lmms_export.h"

namespace lmms {

struct StemBundleEntry
{
	QString name;      // stem name, e.g. "drums"
	QString filePath;  // absolute path: the bundle file's directory + the stem's "file"
	qint64 frames = 0; // the stem's "frames"
};

struct StemBundle
{
	int sampleRate = 0;
	int channels = 0;
	qint64 frames = 0;
	std::vector<StemBundleEntry> stems; // sorted by name (ascending, QString operator<)
};

/**
	\brief Reads and validates a stem bundle file (`stems.json`, schema 1).
	\param path Path of the bundle file, as given by the caller.
	\param error If not null and the bundle is rejected, set to a human-readable
		description of the first problem found; left unchanged on success.
	\return The parsed bundle, or std::nullopt if the bundle was rejected.
*/
LMMS_EXPORT std::optional<StemBundle> loadStemBundle(const QString& path,
	QString* error = nullptr);

} // namespace lmms

#endif // LMMS_STEM_BUNDLE_H
