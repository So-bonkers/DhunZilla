/*
 * SampleIndex.cpp - building, caching and querying the sample index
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

#include "SampleIndex.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSaveFile>

#include <algorithm>
#include <exception>
#include <map>

namespace lmms {

namespace {

// The cached entries of `cacheFile`; none for anything unusable.
std::map<QString, SampleIndex::Entry> readCache(const QString& cacheFile)
{
	auto cached = std::map<QString, SampleIndex::Entry>{};

	auto file = QFile{cacheFile};
	if (!file.open(QIODevice::ReadOnly)) { return cached; }
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject()) { return cached; }
	const auto root = doc.object();
	const auto version = root.value("version");
	if (!version.isDouble() || version.toDouble() != SampleIndex::CacheVersion) { return cached; }

	const auto list = root.value("entries").toArray();
	for (const auto& value : list)
	{
		if (!value.isObject()) { continue; }
		const auto object = value.toObject();
		const auto path = object.value("path");
		const auto size = object.value("size");
		const auto mtime = object.value("mtime");
		const auto descriptor = object.value("descriptor").toArray();
		if (!path.isString() || !size.isDouble() || !mtime.isDouble()
			|| descriptor.size() != static_cast<int>(SampleDescriptorSize))
		{
			continue;
		}

		auto entry = SampleIndex::Entry{};
		entry.path = path.toString();
		entry.size = static_cast<qint64>(size.toDouble());
		entry.mtime = static_cast<qint64>(mtime.toDouble());
		auto valid = true;
		for (std::size_t i = 0; i < SampleDescriptorSize; ++i)
		{
			const auto v = descriptor.at(static_cast<int>(i));
			if (!v.isDouble()) { valid = false; break; }
			entry.descriptor[i] = v.toDouble();
		}
		if (valid) { cached[entry.path] = entry; }
	}
	return cached;
}

void writeCache(const QString& cacheFile, const std::vector<SampleIndex::Entry>& entries)
{
	auto list = QJsonArray{};
	for (const auto& entry : entries)
	{
		auto descriptor = QJsonArray{};
		for (const auto v : entry.descriptor) { descriptor.append(v); }
		auto object = QJsonObject{};
		object["path"] = entry.path;
		object["size"] = static_cast<double>(entry.size);
		object["mtime"] = static_cast<double>(entry.mtime);
		object["descriptor"] = descriptor;
		list.append(object);
	}
	auto root = QJsonObject{};
	root["version"] = SampleIndex::CacheVersion;
	root["entries"] = list;

	QDir{}.mkpath(QFileInfo{cacheFile}.absolutePath());
	auto file = QSaveFile{cacheFile};
	if (!file.open(QIODevice::WriteOnly)) { return; }
	file.write(QJsonDocument{root}.toJson());
	file.commit();
}

// Every entry but `self` by distance to `descriptor`, then path, cut to `k`.
std::vector<SampleIndex::Match> rank(const std::vector<SampleIndex::Entry>& entries,
	const SampleDescriptor& descriptor, int k, const SampleIndex::Entry* self)
{
	auto matches = std::vector<SampleIndex::Match>{};
	if (k <= 0) { return matches; }
	for (const auto& entry : entries)
	{
		if (&entry == self) { continue; }
		matches.push_back({entry.path, descriptorDistance(descriptor, entry.descriptor)});
	}
	std::sort(matches.begin(), matches.end(), [](const SampleIndex::Match& a, const SampleIndex::Match& b) {
		return a.distance != b.distance ? a.distance < b.distance : a.path < b.path;
	});
	if (matches.size() > static_cast<std::size_t>(k)) { matches.resize(static_cast<std::size_t>(k)); }
	return matches;
}

} // namespace

bool SampleIndex::build(const QString& rootFolder, const QString& cacheFile, const Progress& progress,
	const Describe& describe)
{
	m_entries.clear();
	m_skipped.clear();

	if (!QFileInfo{rootFolder}.isDir()) { return false; }

	const auto root = QDir::cleanPath(QFileInfo{rootFolder}.absoluteFilePath());
	const auto rootDir = QDir{root};

	auto paths = std::vector<QString>{};
	auto it = QDirIterator{root, {"*.wav", "*.ogg", "*.flac"}, QDir::Files, QDirIterator::Subdirectories};
	while (it.hasNext()) { paths.push_back(rootDir.relativeFilePath(it.next())); }
	std::sort(paths.begin(), paths.end());

	const auto cached = readCache(cacheFile);
	const auto total = static_cast<int>(paths.size());

	auto cancelled = [&](int done) { return progress && !progress(done, total); };
	auto fail = [&] {
		m_entries.clear();
		m_skipped.clear();
		return false;
	};

	if (cancelled(0)) { return fail(); }

	auto done = 0;
	for (const auto& path : paths)
	{
		const auto info = QFileInfo{rootDir.filePath(path)};
		const auto size = static_cast<qint64>(info.size());
		const auto mtime = info.lastModified().toMSecsSinceEpoch();

		const auto hit = cached.find(path);
		if (hit != cached.end() && hit->second.size == size && hit->second.mtime == mtime)
		{
			m_entries.push_back(hit->second);
		}
		else
		{
			auto decoded = std::optional<SampleDecoder::Result>{};
			try
			{
				decoded = SampleDecoder::decode(info.absoluteFilePath());
			}
			catch (...)
			{
				decoded.reset();
			}

			if (!decoded)
			{
				m_skipped.push_back({path, "cannot decode"});
			}
			else
			{
				auto descriptor = std::optional<SampleDescriptor>{};
				try
				{
					descriptor = describe ? describe(*decoded)
						: sampleDescriptor(decoded->data.data(), decoded->data.size(), decoded->sampleRate);
				}
				catch (...)
				{
					descriptor.reset();
				}
				if (descriptor) { m_entries.push_back({path, size, mtime, *descriptor}); }
				else { m_skipped.push_back({path, "no fingerprint"}); }
			}
		}

		++done;
		if (cancelled(done)) { return fail(); }
	}

	writeCache(cacheFile, m_entries);
	return true;
}

std::vector<SampleIndex::Match> SampleIndex::nearest(const SampleDescriptor& descriptor, int k) const
{
	return rank(m_entries, descriptor, k, nullptr);
}

std::vector<SampleIndex::Match> SampleIndex::nearest(const QString& path, int k) const
{
	const auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& e) { return e.path == path; });
	if (it == m_entries.end()) { return {}; }
	return rank(m_entries, it->descriptor, k, &*it);
}

} // namespace lmms
