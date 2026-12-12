/*
 * SampleIndex.h - the fingerprints of every sample under a folder, cached
 *                in a JSON file, with a nearest-match query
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

#ifndef LMMS_SAMPLE_INDEX_H
#define LMMS_SAMPLE_INDEX_H

#include <QString>
#include <QtGlobal>

#include <functional>
#include <optional>
#include <vector>

#include "SampleDecoder.h"
#include "SampleDescriptor.h"
#include "lmms_export.h"

namespace lmms {

//! The descriptors of every wav, ogg and flac file under a folder, kept in a JSON cache file so that a
//! second build only decodes the files that changed. No threads or event loop in here.
class LMMS_EXPORT SampleIndex
{
public:
	struct Entry
	{
		QString path;        // relative to the root, '/'-separated
		qint64 size = 0;     // bytes
		qint64 mtime = 0;    // last modification, milliseconds since the epoch
		SampleDescriptor descriptor{};
	};
	struct Skipped
	{
		QString path;
		QString reason;
	};
	struct Match
	{
		QString path;
		double distance = 0.0;
	};

	static constexpr int CacheVersion = 1;
	using Progress = std::function<bool(int done, int total)>;
	using Describe = std::function<std::optional<SampleDescriptor>(const SampleDecoder::Result& decoded)>;

	//! Indexes `rootFolder`, reusing and then rewriting `cacheFile`. Returns
	//! false for a missing root and when `progress` answered false.
	bool build(const QString& rootFolder, const QString& cacheFile, const Progress& progress = {},
		const Describe& describe = {});

	const std::vector<Entry>& entries() const { return m_entries; }
	const std::vector<Skipped>& skipped() const { return m_skipped; }

	//! The `k` entries closest to `descriptor`, by distance then path.
	std::vector<Match> nearest(const SampleDescriptor& descriptor, int k) const;
	//! The same for the entry at relative `path`, which itself is left out.
	std::vector<Match> nearest(const QString& path, int k) const;

private:
	std::vector<Entry> m_entries;
	std::vector<Skipped> m_skipped;
};

} // namespace lmms

#endif // LMMS_SAMPLE_INDEX_H
