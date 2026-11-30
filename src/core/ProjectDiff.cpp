/*
 * ProjectDiff.cpp - compare two session summaries and list exactly what changed
 *                   between them, as one deterministic list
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

#include "ProjectDiff.h"

#include <algorithm>

#include <QJsonArray>
#include <QHash>
#include <QStringList>
#include <QVector>

namespace lmms {

namespace {

// Rule 2: the side of an `added` or `removed` change that has no value is an
// undefined QJsonValue. A default-constructed one is a JSON null in this Qt, so
// it would be the wrong marker here.
QJsonValue noValue()
{
	return QJsonValue(QJsonValue::Undefined);
}

// Rule 7: a key inside an object is the object's path plus "/" plus the key; the
// top level is empty, so a top-level key is just its name.
QString childPath(const QString& parentPath, const QString& key)
{
	return parentPath.isEmpty() ? key : parentPath + QLatin1String("/") + key;
}

// Rule 7: an entry of an array at path P is P[index].
QString entryPath(const QString& arrayPath, int index)
{
	return arrayPath + QLatin1Char('[') + QString::number(index) + QLatin1Char(']');
}

// Rule 5: the name an entry of the top-level `tracks` or `mixerChannels` array is
// matched by is its `name`, when the entry is an object whose `name` is a string.
// False means the entry has no such name and is therefore never paired with
// anything - a `name` that is missing, null or a number counts as no name.
bool nameOf(const QJsonValue& entry, QString* name)
{
	if (!entry.isObject())
	{
		return false;
	}
	const QJsonObject object = entry.toObject();
	if (!object.contains(QLatin1String("name")))
	{
		return false;
	}
	const QJsonValue value = object.value(QLatin1String("name"));
	if (!value.isString())
	{
		return false;
	}
	*name = value.toString();
	return true;
}

void diffValues(const QString& path,
	const QJsonValue& beforeValue,
	const QJsonValue& afterValue,
	bool matchEntriesByName,
	std::vector<ProjectChange>& changes);

// Rules 1 and 4: every key of either side is looked at, each exactly once, and a
// key is looked at in one object at a time - a lookup of a possibly missing key
// would answer a null here and even insert that key, which would turn an added
// or removed key into a `changed` one.
void diffObjects(const QString& objectPath,
	const QJsonObject& before,
	const QJsonObject& after,
	std::vector<ProjectChange>& changes)
{
	QStringList keys = before.keys();
	for (const QString& key : after.keys())
	{
		if (!keys.contains(key))
		{
			keys << key;
		}
	}

	for (const QString& key : qAsConst(keys))
	{
		const bool inBefore = before.contains(key);
		const bool inAfter = after.contains(key);
		const QString path = childPath(objectPath, key);

		if (inBefore && inAfter)
		{
			// Rule 5: only these two arrays are matched by name, and only at the
			// top level - a key of the same name anywhere else is compared by
			// rule 6 like any other array, and a key this function does not know
			// is compared exactly like one it does.
			const bool byName = objectPath.isEmpty()
				&& (key == QLatin1String("tracks") || key == QLatin1String("mixerChannels"));
			diffValues(path, before.value(key), after.value(key), byName, changes);
		}
		else if (inBefore)
		{
			changes.push_back(
				ProjectChange{path, QStringLiteral("removed"), before.value(key), noValue()});
		}
		else
		{
			changes.push_back(
				ProjectChange{path, QStringLiteral("added"), noValue(), after.value(key)});
		}
	}
}

// Rule 6: an array is matched by position - index 0 with index 0 and so on -
// whatever an entry is, and the entries past the end of the shorter array are
// reported whole: a removed one at its position in `before`, an added one at its
// position in `after` (rule 7).
void diffPositionalArrays(const QString& arrayPath,
	const QJsonArray& before,
	const QJsonArray& after,
	std::vector<ProjectChange>& changes)
{
	const int commonCount = qMin(before.size(), after.size());

	for (int index = 0; index < commonCount; ++index)
	{
		diffValues(entryPath(arrayPath, index), before.at(index), after.at(index), false, changes);
	}
	for (int index = commonCount; index < before.size(); ++index)
	{
		changes.push_back(
			ProjectChange{entryPath(arrayPath, index), QStringLiteral("removed"), before.at(index), noValue()});
	}
	for (int index = commonCount; index < after.size(); ++index)
	{
		changes.push_back(
			ProjectChange{entryPath(arrayPath, index), QStringLiteral("added"), noValue(), after.at(index)});
	}
}

// Rule 5: entries are paired by their `name`, the first entry of a name in
// `before` with the first entry of that name in `after`, the second with the
// second, whatever position either of them has; an entry with no name to pair by
// is reported whole. A pair, and everything reported inside it, is addressed by
// where the entry sits in `after` (rule 7).
void diffNamedArrays(const QString& arrayPath,
	const QJsonArray& before,
	const QJsonArray& after,
	std::vector<ProjectChange>& changes)
{
	// The positions of every name in `after`, in order of appearance.
	QHash<QString, QVector<int>> positionsOfName;
	for (int index = 0; index < after.size(); ++index)
	{
		QString name;
		if (nameOf(after.at(index), &name))
		{
			positionsOfName[name].append(index);
		}
	}

	// How often each name has been paired from `before` already, so the entry
	// with the n-th occurrence of a name pairs with the position at that index.
	QHash<QString, int> occurrencesOfName;
	QVector<bool> beforeIsPaired(before.size(), false);
	QVector<bool> afterIsPaired(after.size(), false);

	for (int index = 0; index < before.size(); ++index)
	{
		QString name;
		if (!nameOf(before.at(index), &name))
		{
			continue;
		}
		const int occurrence = occurrencesOfName.value(name);
		const QVector<int> positions = positionsOfName.value(name);
		if (occurrence >= positions.size())
		{
			continue;
		}

		const int afterIndex = positions.at(occurrence);
		occurrencesOfName.insert(name, occurrence + 1);
		beforeIsPaired[index] = true;
		afterIsPaired[afterIndex] = true;
		diffValues(
			entryPath(arrayPath, afterIndex), before.at(index), after.at(afterIndex), false, changes);
	}

	for (int index = 0; index < before.size(); ++index)
	{
		if (!beforeIsPaired.at(index))
		{
			changes.push_back(
				ProjectChange{entryPath(arrayPath, index), QStringLiteral("removed"), before.at(index), noValue()});
		}
	}
	for (int index = 0; index < after.size(); ++index)
	{
		if (!afterIsPaired.at(index))
		{
			changes.push_back(
				ProjectChange{entryPath(arrayPath, index), QStringLiteral("added"), noValue(), after.at(index)});
		}
	}
}

// Rules 2, 8 and 9: two objects are compared key by key, two arrays by whichever
// matching rule applies, and everything else - including an object where an array
// or a number is, and a JSON null, which is a value like any other - is one value
// compared by QJsonValue's own equality: numbers by their double value with no
// tolerance, strings exactly and case-sensitively, never across types.
void diffValues(const QString& path,
	const QJsonValue& beforeValue,
	const QJsonValue& afterValue,
	bool matchEntriesByName,
	std::vector<ProjectChange>& changes)
{
	if (beforeValue.isObject() && afterValue.isObject())
	{
		diffObjects(path, beforeValue.toObject(), afterValue.toObject(), changes);
		return;
	}
	if (beforeValue.isArray() && afterValue.isArray())
	{
		if (matchEntriesByName)
		{
			diffNamedArrays(path, beforeValue.toArray(), afterValue.toArray(), changes);
		}
		else
		{
			diffPositionalArrays(path, beforeValue.toArray(), afterValue.toArray(), changes);
		}
		return;
	}

	if (beforeValue == afterValue)
	{
		return;
	}
	changes.push_back(ProjectChange{path, QStringLiteral("changed"), beforeValue, afterValue});
}

} // namespace

std::vector<ProjectChange> diffProjectSummaries(const QJsonObject& before, const QJsonObject& after)
{
	std::vector<ProjectChange> changes;
	diffObjects(QString(), before, after, changes);

	// Rule 10: by plain QString comparison, code units and case-sensitive, never
	// locale-aware and never by the numbers inside `tracks[...]`; entries at one
	// and the same path go by `kind`: `added` before `changed` before `removed`.
	// The walk order of either object plays no part in the result.
	std::stable_sort(changes.begin(), changes.end(), [](const ProjectChange& a, const ProjectChange& b) {
		if (a.path != b.path)
		{
			return a.path < b.path;
		}
		return a.kind < b.kind;
	});

	return changes;
}

} // namespace lmms
