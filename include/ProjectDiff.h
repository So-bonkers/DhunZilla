/*
 * ProjectDiff.h - compare two session summaries and list exactly what changed
 *                 between them, as one deterministic list, without the engine,
 *                 a track, a clip or a GUI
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

#ifndef LMMS_PROJECT_DIFF_H
#define LMMS_PROJECT_DIFF_H

#include <vector>

#include <QJsonObject>
#include <QJsonValue>

#include "lmms_export.h"

namespace lmms {

/**
	\brief One difference between two session summaries.
	`path` says where the difference is: a top-level key is just its name
		(`tempo`), a key inside an object continues with `/` and the key
		(`timeSignature/numerator`), and an entry of an array at path P is
		`P[index]` (`tracks[2]/clips[0]/position`). Which array an index is
		taken from is part of the comparison, see diffProjectSummaries().
	`kind` is exactly one of `added`, `removed` or `changed`.
	`oldValue` and `newValue` carry the values involved: both for a `changed`
		entry, the one side that has a value for an `added` or `removed` entry,
		and an undefined QJsonValue (QJsonValue::Undefined, not a JSON null)
		for the side that has none.
*/
struct ProjectChange
{
	QString path;
	QString kind;
	QJsonValue oldValue;
	QJsonValue newValue;

	bool operator==(const ProjectChange& other) const = default;
};

/**
	\brief Compares two session summaries and lists what changed between them.
	Objects are compared key by key, whatever keys they have: a key both sides
	have is compared recursively, a key only in `before` gives one `removed`
	change carrying its whole value and a key only in `after` gives one `added`
	change carrying its whole value. The arrays under the top-level `tracks` and
	`mixerChannels` keys are matched by their entries' `name` and not by their
	position, so reordering them alone changes nothing; every other array is
	matched by position. A value that is not an object on both sides and not an
	array on both sides is compared as one value, by QJsonValue's own equality -
	numbers by their double value with no tolerance, strings case-sensitively,
	types never mixed - so a type change is one `changed` change carrying both
	whole values.
	The result is sorted by `path` and then by `kind` with QString's own
	code-unit comparison, so the same two objects always give the same list in
	the same order; empty when nothing changed. Both arguments are only read.
	\param before The summary as it was, e.g. before an operation.
	\param after The summary as it is now, e.g. after that operation.
	\return The changes, in the order described above; never an error - every
		pair of objects has an answer.
*/
LMMS_EXPORT std::vector<ProjectChange> diffProjectSummaries(
	const QJsonObject& before,
	const QJsonObject& after);

} // namespace lmms

#endif // LMMS_PROJECT_DIFF_H
