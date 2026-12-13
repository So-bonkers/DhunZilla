/*
 * AiJobRecords.cpp - typed AI job records stored as <job> children of the
 *                    project's <aidata> element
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

#include "AiJobRecords.h"

#include <QDate>
#include <QDomDocument>
#include <QDomElement>
#include <QList>

#include "Song.h"

namespace lmms {
namespace {

// Reports the first problem found through `error`, if the caller wants one.
void reportError(QString* error, const QString& message)
{
	if (error != nullptr)
	{
		*error = message;
	}
}

// True if `c` is an ASCII digit - QChar::isDigit() would accept the digits of
// other scripts as well.
bool isAsciiDigit(QChar c)
{
	return c.unicode() >= u'0' && c.unicode() <= u'9';
}

// True if `s` is exactly YYYY-MM-DDTHH:MM:SSZ and names a real moment: the
// calendar date exists, the year is 0001 or later, the hour is 00-23 and the
// minute and second 00-59.
bool isIsoUtcTime(const QString& s)
{
	if (s.size() != 20)
	{
		return false;
	}
	if (!isAsciiDigit(s.at(0)) || !isAsciiDigit(s.at(1)) || !isAsciiDigit(s.at(2))
		|| !isAsciiDigit(s.at(3)) || s.at(4) != u'-' || !isAsciiDigit(s.at(5))
		|| !isAsciiDigit(s.at(6)) || s.at(7) != u'-' || !isAsciiDigit(s.at(8))
		|| !isAsciiDigit(s.at(9)) || s.at(10) != u'T' || !isAsciiDigit(s.at(11))
		|| !isAsciiDigit(s.at(12)) || s.at(13) != u':' || !isAsciiDigit(s.at(14))
		|| !isAsciiDigit(s.at(15)) || s.at(16) != u':' || !isAsciiDigit(s.at(17))
		|| !isAsciiDigit(s.at(18)) || s.at(19) != u'Z')
	{
		return false;
	}

	const int year = s.mid(0, 4).toInt();
	const int month = s.mid(5, 2).toInt();
	const int day = s.mid(8, 2).toInt();
	const int hour = s.mid(11, 2).toInt();
	const int minute = s.mid(14, 2).toInt();
	const int second = s.mid(17, 2).toInt();

	return year >= 1 && hour <= 23 && minute <= 59 && second <= 59
		&& QDate(year, month, day).isValid();
}

// True if `s` holds nothing but ASCII letters, ASCII digits, '.', '-' and '_'.
bool hasOnlyIdChars(const QString& s)
{
	for (const QChar& c : s)
	{
		const ushort u = c.unicode();
		if ((u >= u'A' && u <= u'Z') || (u >= u'a' && u <= u'z')
			|| (u >= u'0' && u <= u'9') || u == u'.' || u == u'-' || u == u'_')
		{
			continue;
		}
		return false;
	}
	return true;
}

// The direct <job> children of `aidata`, in document order - a <job> deeper
// in the tree is not a record and is never listed here.
QList<QDomElement> jobElements(const QDomElement& aidata)
{
	QList<QDomElement> jobs;
	for (QDomElement job = aidata.firstChildElement("job"); !job.isNull();
		job = job.nextSiblingElement("job"))
	{
		jobs << job;
	}
	return jobs;
}

// The record a <job> element describes, read exactly as stored: a missing
// attribute gives an empty string, a nonsense value comes back as that
// nonsense value. The direct <out> children give the output files in document
// order; an <out> whose "file" attribute is missing or empty is skipped. The
// direct <result> children - wherever they stand among the other children -
// give the results by name; one without a "name", or with an empty one, is
// skipped, and of several of one name the last in document order wins.
AiJobRecord recordFromElement(const QDomElement& job)
{
	AiJobRecord record;
	record.id = job.attribute("id");
	record.kind = job.attribute("kind");
	record.backend = job.attribute("backend");
	record.modelVersion = job.attribute("model");
	record.created = job.attribute("created");
	record.sourceFile = job.attribute("source");
	for (QDomElement out = job.firstChildElement("out"); !out.isNull();
		out = out.nextSiblingElement("out"))
	{
		const QString file = out.attribute("file");
		if (!file.isEmpty())
		{
			record.outputFiles << file;
		}
	}
	for (QDomElement result = job.firstChildElement("result"); !result.isNull();
		result = result.nextSiblingElement("result"))
	{
		const QString name = result.attribute("name");
		if (name.isEmpty())
		{
			continue;
		}
		// insert() replaces, so the last child of a repeated name is the one
		// that stands, an absent "value" attribute included
		record.results.insert(name, result.attribute("value"));
	}
	return record;
}

// The <job> element of `record`: the "id", "kind" and "created" attributes
// always, "backend", "model" and "source" only where the member is not empty,
// one <out file="..."> child per output file, in the order of the list, and one
// <result name=".." value=".."> child per result, after all of those. File
// names, result names and result values are stored verbatim.
QDomElement elementForRecord(QDomDocument& owner, const AiJobRecord& record)
{
	QDomElement job = owner.createElement("job");
	job.setAttribute("id", record.id);
	job.setAttribute("kind", record.kind);
	job.setAttribute("created", record.created);
	if (!record.backend.isEmpty())
	{
		job.setAttribute("backend", record.backend);
	}
	if (!record.modelVersion.isEmpty())
	{
		job.setAttribute("model", record.modelVersion);
	}
	if (!record.sourceFile.isEmpty())
	{
		job.setAttribute("source", record.sourceFile);
	}
	for (const QString& file : record.outputFiles)
	{
		QDomElement out = owner.createElement("out");
		out.setAttribute("file", file);
		job.appendChild(out);
	}
	// one <result> per result, after every <out>, in the map's own name order -
	// an empty map writes none of them at all. Both attributes are always
	// written, an empty value as value=""; names and values are stored verbatim.
	for (auto it = record.results.constBegin(); it != record.results.constEnd();
		++it)
	{
		QDomElement result = owner.createElement("result");
		result.setAttribute("name", it.key());
		result.setAttribute("value", it.value());
		job.appendChild(result);
	}
	return job;
}

} // namespace


std::vector<AiJobRecord> aiJobRecords(const Song* song)
{
	std::vector<AiJobRecord> records;
	if (song == nullptr)
	{
		return records;
	}

	const QDomElement aidata = song->aiData();
	if (aidata.isNull())
	{
		return records;
	}

	for (const QDomElement& job : jobElements(aidata))
	{
		if (job.attribute("id").isEmpty())
		{
			continue;
		}
		records.push_back(recordFromElement(job));
	}
	return records;
}

std::optional<AiJobRecord> findAiJobRecord(const Song* song, const QString& id)
{
	if (song == nullptr || id.isEmpty())
	{
		return std::nullopt;
	}

	const QDomElement aidata = song->aiData();
	if (aidata.isNull())
	{
		return std::nullopt;
	}

	for (const QDomElement& job : jobElements(aidata))
	{
		if (job.attribute("id") == id)
		{
			return recordFromElement(job);
		}
	}
	return std::nullopt;
}

bool addAiJobRecord(Song* song, const AiJobRecord& record, QString* error)
{
	if (song == nullptr)
	{
		reportError(error, QStringLiteral("no song"));
		return false;
	}
	if (record.id.isEmpty())
	{
		reportError(error, QStringLiteral("job id must not be empty"));
		return false;
	}
	if (!hasOnlyIdChars(record.id))
	{
		reportError(error,
			QStringLiteral("job id may only contain letters, digits, '.', '-' and '_'"));
		return false;
	}
	if (record.kind.isEmpty())
	{
		reportError(error, QStringLiteral("job kind must not be empty"));
		return false;
	}
	if (!isIsoUtcTime(record.created))
	{
		reportError(error,
			QStringLiteral("job created must be an ISO 8601 UTC time, YYYY-MM-DDTHH:MM:SSZ"));
		return false;
	}
	for (int i = 0; i < record.outputFiles.size(); ++i)
	{
		if (record.outputFiles.at(i).isEmpty())
		{
			reportError(error, QStringLiteral("job output file %1 must not be empty").arg(i + 1));
			return false;
		}
	}
	// the last rule: nothing else about a result name or value is validated
	for (auto it = record.results.constBegin(); it != record.results.constEnd();
		++it)
	{
		if (it.key().isEmpty())
		{
			reportError(error, QStringLiteral("job result name must not be empty"));
			return false;
		}
	}

	// aiData() is a detached deep copy, so all of this happens on a copy the
	// song does not see; setAiData() stores the copy at the very end, so a
	// rejected record leaves everything exactly as it was.
	QDomDocument fresh;
	QDomElement aidata = song->aiData();
	if (aidata.isNull())
	{
		// the project has none yet: <aidata> with no attributes at all
		aidata = fresh.createElement("aidata");
	}
	QDomDocument owner = aidata.ownerDocument();

	const QDomElement job = elementForRecord(owner, record);

	QList<QDomElement> sameId;
	for (const QDomElement& stored : jobElements(aidata))
	{
		if (stored.attribute("id") == record.id)
		{
			sameId << stored;
		}
	}

	if (sameId.isEmpty())
	{
		// after every child already stored, unknown ones such as <stems> too
		aidata.appendChild(job);
	}
	else
	{
		// the new element takes the place of the first record of that id,
		// every later one of that id goes away
		aidata.insertBefore(job, sameId.first());
		for (const QDomElement& stored : sameId)
		{
			aidata.removeChild(stored);
		}
	}

	return song->setAiData(aidata);
}

bool removeAiJobRecord(Song* song, const QString& id)
{
	if (song == nullptr || id.isEmpty())
	{
		return false;
	}

	QDomElement aidata = song->aiData();
	if (aidata.isNull())
	{
		return false;
	}

	QList<QDomElement> matching;
	for (const QDomElement& job : jobElements(aidata))
	{
		if (job.attribute("id") == id)
		{
			matching << job;
		}
	}

	if (matching.isEmpty())
	{
		return false;
	}

	// only the records of that id go away; the now record-less <aidata> is
	// never deleted, a later add reuses it
	for (const QDomElement& job : matching)
	{
		aidata.removeChild(job);
	}

	return song->setAiData(aidata);
}

} // namespace lmms
