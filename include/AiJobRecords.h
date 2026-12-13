/*
 * AiJobRecords.h - typed AI job records stored as <job> children of the
 *                  project's <aidata> element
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

#ifndef LMMS_AI_JOB_RECORDS_H
#define LMMS_AI_JOB_RECORDS_H

#include <optional>
#include <vector>

#include <QMap>
#include <QString>
#include <QStringList>

#include "lmms_export.h"

namespace lmms {

class Song;

// One AI job: what ran, with which backend and model version, over which
// source file, producing which output files, and what it found out. `id`,
// `kind` and `created` describe the record, `backend`, `modelVersion` and
// `sourceFile` are optional (empty means "not recorded"), `outputFiles` may be
// empty, and `results` holds the job's named answers - a name to its value,
// sorted by name, with at most one value per name and no interpretation of
// either.
struct AiJobRecord
{
	QString id;
	QString kind;
	QString backend;
	QString modelVersion;
	QString created;
	QString sourceFile;
	QStringList outputFiles;
	QMap<QString, QString> results;
};

/**
	\brief The records stored in the project's <aidata> element.
	\return The direct <job> children of <aidata> in document order, skipping
	those without an id; empty if the song is null or has no <aidata>.
*/
LMMS_EXPORT std::vector<AiJobRecord> aiJobRecords(const Song* song);

/**
	\brief The first record whose id equals `id` exactly.
	\return The record, or std::nullopt if the song is null, `id` is empty or
	no stored record has that id.
*/
LMMS_EXPORT std::optional<AiJobRecord> findAiJobRecord(const Song* song, const QString& id);

/**
	\brief Validates `record` and stores it as a <job> child of <aidata>,
	creating <aidata> if the project has none. A record whose id is already
	stored replaces that element where it stands and removes every later
	record with the same id. Everything this package does not know about
	stays verbatim; the project's modified flag is untouched and no file is
	written.
	\param error If not null and the record is rejected, set to a human-readable
	description of the first problem found; left unchanged on success.
	\return False if the song is null or the record is rejected, changing
	nothing at all; true once the record is stored.
*/
LMMS_EXPORT bool addAiJobRecord(Song* song, const AiJobRecord& record, QString* error);

/**
	\brief Removes every record whose id equals `id` exactly.
	\return True if at least one record was removed, false if none matched -
	the song is null, `id` is empty or the project has no <aidata>. Nothing
	else changes and no file is written.
*/
LMMS_EXPORT bool removeAiJobRecord(Song* song, const QString& id);

} // namespace lmms

#endif // LMMS_AI_JOB_RECORDS_H
