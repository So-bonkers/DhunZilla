/*
 * AiJobRecordsTest.cpp - unit tests for the typed AI job records lmms stores
 *                        as <job> children of the project's <aidata> element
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

#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QMap>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest>

#include "AiJobRecords.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "Song.h"

using namespace lmms;

namespace {

// Member-by-member comparison of two records.
bool recordsEqual(const AiJobRecord& a, const AiJobRecord& b)
{
	return a.id == b.id && a.kind == b.kind && a.backend == b.backend
		&& a.modelVersion == b.modelVersion && a.created == b.created
		&& a.sourceFile == b.sourceFile && a.outputFiles == b.outputFiles;
}

// The records of `song` as a QList, so counts and order read well.
QList<AiJobRecord> recordList(const Song* song)
{
	const std::vector<AiJobRecord> records = aiJobRecords(song);
	return QList<AiJobRecord>(records.begin(), records.end());
}

// The direct <job> children of <aidata> as their id attributes, in document
// order - a <job> without an id shows up as an empty string.
QStringList storedIds(const QDomElement& aidata)
{
	QStringList ids;
	for (QDomElement job = aidata.firstChildElement("job"); !job.isNull();
		job = job.nextSiblingElement("job"))
	{
		ids << job.attribute("id");
	}
	return ids;
}

// The direct <job> child of `aidata` carrying exactly this id, null if there
// is none.
QDomElement jobElementById(const QDomElement& aidata, const QString& id)
{
	for (QDomElement job = aidata.firstChildElement("job"); !job.isNull();
		job = job.nextSiblingElement("job"))
	{
		if (job.attribute("id") == id)
		{
			return job;
		}
	}
	return QDomElement();
}

// A complete record: every member set.
AiJobRecord fullRecord(const QString& id)
{
	AiJobRecord record;
	record.id = id;
	record.kind = "stem-split";
	record.backend = "demucs";
	record.modelVersion = "htdemucs";
	record.created = "2026-01-02T03:04:05Z";
	record.sourceFile = "/songs/in.wav";
	record.outputFiles << "stems/bass.wav" << "stems/drums.wav";
	return record;
}

// A record with nothing optional: only id, kind and created.
AiJobRecord minimalRecord(const QString& id)
{
	AiJobRecord record;
	record.id = id;
	record.kind = "stem-split";
	record.created = "2026-02-28T23:59:59Z";
	return record;
}

// The text a rejected record must report for a bad "created" value.
const QString badCreatedError()
{
	return QString("job created must be an ISO 8601 UTC time, YYYY-MM-DDTHH:MM:SSZ");
}

} // namespace


class AiJobRecordsTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	// A song whose project has no <aidata> has no records at all. Adding a
	// full record to it creates <aidata> with no attributes and one <job>
	// carrying id, kind, backend, model, created and source plus one
	// <out file="..."> per output file, in order; every member reads back
	// unchanged and a second record is listed after the first. A record with
	// empty optional members stores no attribute for them.
	void adding_a_record_creates_it_and_lists_it_back()
	{
		const QString project = writeProject("adding_plain.mmp", QString());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		QVERIFY(Engine::getSong()->aiData().isNull());
		QVERIFY(aiJobRecords(Engine::getSong()).empty());
		QVERIFY(!findAiJobRecord(Engine::getSong(), "j9").has_value());
		QVERIFY(!removeAiJobRecord(Engine::getSong(), "j9"));

		const AiJobRecord full = fullRecord("j9");
		QString error = "untouched";
		QVERIFY(addAiJobRecord(Engine::getSong(), full, &error));
		// a successful add leaves *error alone
		QCOMPARE(error, QString("untouched"));

		// <aidata> was created, with no attribute of its own, and holds the
		// one <job> as its only child
		const QDomElement created = Engine::getSong()->aiData();
		QVERIFY(!created.isNull());
		QCOMPARE(created.tagName(), QString("aidata"));
		QCOMPARE(created.attributes().count(), 0);
		QCOMPARE(created.childNodes().count(), 1);

		const QDomElement job = created.firstChildElement("job");
		QVERIFY(!job.isNull());
		QCOMPARE(job.attributes().count(), 6);
		QCOMPARE(job.attribute("id"), QString("j9"));
		QCOMPARE(job.attribute("kind"), QString("stem-split"));
		QCOMPARE(job.attribute("backend"), QString("demucs"));
		QCOMPARE(job.attribute("model"), QString("htdemucs"));
		QCOMPARE(job.attribute("created"), QString("2026-01-02T03:04:05Z"));
		QCOMPARE(job.attribute("source"), QString("/songs/in.wav"));

		// one <out> per output file, in the order of the list, carrying
		// nothing but the file name
		QCOMPARE(job.childNodes().count(), 2);
		const QDomElement firstOut = job.firstChildElement("out");
		QVERIFY(!firstOut.isNull());
		QCOMPARE(firstOut.attributes().count(), 1);
		QCOMPARE(firstOut.attribute("file"), QString("stems/bass.wav"));
		const QDomElement secondOut = firstOut.nextSiblingElement("out");
		QVERIFY(!secondOut.isNull());
		QCOMPARE(secondOut.attribute("file"), QString("stems/drums.wav"));
		QVERIFY(secondOut.nextSiblingElement("out").isNull());

		// every member reads back unchanged
		QList<AiJobRecord> records = recordList(Engine::getSong());
		QCOMPARE(records.size(), 1);
		QCOMPARE(records.at(0).id, full.id);
		QCOMPARE(records.at(0).kind, full.kind);
		QCOMPARE(records.at(0).backend, full.backend);
		QCOMPARE(records.at(0).modelVersion, full.modelVersion);
		QCOMPARE(records.at(0).created, full.created);
		QCOMPARE(records.at(0).sourceFile, full.sourceFile);
		QCOMPARE(records.at(0).outputFiles, full.outputFiles);
		QVERIFY(recordsEqual(records.at(0), full));

		// a second record with another id is listed after the first, in
		// document order
		AiJobRecord second = fullRecord("j10");
		second.kind = "render";
		second.outputFiles = QStringList() << "out/mix.wav";
		QVERIFY(addAiJobRecord(Engine::getSong(), second, &error));
		QCOMPARE(storedIds(Engine::getSong()->aiData()), QStringList() << "j9" << "j10");
		records = recordList(Engine::getSong());
		QCOMPARE(records.size(), 2);
		QVERIFY(recordsEqual(records.at(0), full));
		QVERIFY(recordsEqual(records.at(1), second));
		const auto found = findAiJobRecord(Engine::getSong(), "j10");
		QVERIFY(found.has_value());
		QVERIFY(recordsEqual(*found, second));

		// empty optional members leave no attribute behind at all
		const AiJobRecord minimal = minimalRecord("j.min-1");
		QVERIFY(addAiJobRecord(Engine::getSong(), minimal, &error));
		const QDomElement minimalElement = jobElementById(Engine::getSong()->aiData(), "j.min-1");
		QVERIFY(!minimalElement.isNull());
		QCOMPARE(minimalElement.attributes().count(), 3);
		QVERIFY(!minimalElement.hasAttribute("backend"));
		QVERIFY(!minimalElement.hasAttribute("model"));
		QVERIFY(!minimalElement.hasAttribute("source"));
		QCOMPARE(minimalElement.childNodes().count(), 0);
		const auto minimalFound = findAiJobRecord(Engine::getSong(), "j.min-1");
		QVERIFY(minimalFound.has_value());
		QVERIFY(minimalFound->backend.isEmpty());
		QVERIFY(minimalFound->modelVersion.isEmpty());
		QVERIFY(minimalFound->sourceFile.isEmpty());
		QVERIFY(minimalFound->outputFiles.isEmpty());
		QCOMPARE(storedIds(Engine::getSong()->aiData()),
			QStringList() << "j9" << "j10" << "j.min-1");
	}

	// A second add with an id already stored replaces that whole element where
	// it stands: the number of records and the position among the <job>
	// elements stay, an unknown attribute and a nested unknown element of the
	// replaced record are gone, and records with other ids are untouched.
	// Three stored records of one id end up as exactly one, at the position of
	// the first.
	void a_second_record_with_the_same_id_replaces_the_first()
	{
		const QString project = writeProject("replace.mmp", dupAiDataXml());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);

		const QDomElement before = Engine::getSong()->aiData();
		QCOMPARE(storedIds(before),
			QStringList() << "dup" << "keep1" << "dup" << "keep2" << "dup");
		QCOMPARE(recordList(Engine::getSong()).size(), 5);
		// the first "dup" carries an unknown attribute and an unknown child
		QCOMPARE(jobElementById(before, "dup").attribute("extra"), QString("yes"));
		QCOMPARE(jobElementById(before, "dup").firstChildElement("params").attribute("tempo"),
			QString("120"));

		const AiJobRecord replacement = minimalRecord("dup");
		QString error = "untouched";
		QVERIFY(addAiJobRecord(Engine::getSong(), replacement, &error));
		QCOMPARE(error, QString("untouched"));

		const QDomElement after = Engine::getSong()->aiData();
		// exactly one record of that id left, at the position of the first
		QCOMPARE(storedIds(after), QStringList() << "dup" << "keep1" << "keep2");
		QCOMPARE(recordList(Engine::getSong()).size(), 3);
		QVERIFY(recordsEqual(*findAiJobRecord(Engine::getSong(), "dup"), replacement));

		// a replacement is a whole new element: what the record does not
		// carry is gone
		const QDomElement newDup = jobElementById(after, "dup");
		QVERIFY(!newDup.isNull());
		QCOMPARE(newDup.attributes().count(), 3);
		QVERIFY(!newDup.hasAttribute("extra"));
		QVERIFY(!newDup.hasAttribute("backend"));
		QVERIFY(newDup.firstChildElement().isNull());

		// records with another id were never rewritten
		QVERIFY(nodesEqual(jobElementById(before, "keep1"), jobElementById(after, "keep1")));
		QVERIFY(nodesEqual(jobElementById(before, "keep2"), jobElementById(after, "keep2")));
		QCOMPARE(jobElementById(after, "keep1").attribute("extra"), QString("keep"));
		QCOMPARE(jobElementById(after, "keep1").firstChildElement("params").attribute("tempo"),
			QString("100"));

		// replacing the single record of an id keeps the record count and the
		// position
		AiJobRecord replacedKeep = minimalRecord("keep2");
		replacedKeep.kind = "render";
		replacedKeep.outputFiles << "out/mix.wav";
		QVERIFY(addAiJobRecord(Engine::getSong(), replacedKeep, &error));
		QCOMPARE(storedIds(Engine::getSong()->aiData()),
			QStringList() << "dup" << "keep1" << "keep2");
		QCOMPARE(recordList(Engine::getSong()).size(), 3);
		QVERIFY(recordsEqual(*findAiJobRecord(Engine::getSong(), "keep2"), replacedKeep));

		// a record replaced in the middle of the list stays in the middle
		const AiJobRecord replacedDup = minimalRecord("dup");
		QVERIFY(addAiJobRecord(Engine::getSong(), replacedDup, &error));
		QCOMPARE(storedIds(Engine::getSong()->aiData()),
			QStringList() << "dup" << "keep1" << "keep2");
		QVERIFY(recordsEqual(*findAiJobRecord(Engine::getSong(), "dup"), replacedDup));
	}

	// Everything this package knows nothing about stays verbatim: the
	// attributes of <aidata>, an unknown child element of <aidata>, an unknown
	// child inside an untouched <job>, a CDATA section and a comment - all
	// equal after an add and after a remove. A new record is the last child of
	// <aidata>, after the unknown children.
	void unknown_parts_of_aidata_survive_add_and_remove()
	{
		const QString project = writeProject("unknown_parts.mmp", richAiDataXml());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);

		const QDomElement fixture = parseAiData(richAiDataXml());
		QVERIFY(nodesEqual(fixture, Engine::getSong()->aiData()));
		const QDomElement before = Engine::getSong()->aiData();

		const AiJobRecord added = minimalRecord("j9");
		QString error = "untouched";
		QVERIFY(addAiJobRecord(Engine::getSong(), added, &error));

		const QDomElement afterAdd = Engine::getSong()->aiData();
		// the unknown attributes of <aidata> are still there
		QCOMPARE(afterAdd.attributes().count(), 2);
		QCOMPARE(afterAdd.attribute("version"), QString("1"));
		QCOMPARE(afterAdd.attribute("note"), QString("drums & bass"));
		// nothing but the <job> children changed: the unknown <stems> child,
		// the comment and the CDATA section are equal, in the same order
		QVERIFY(nonJobChildrenEqual(before, afterAdd));
		QVERIFY(nodesEqual(fixture.firstChildElement("stems"),
			afterAdd.firstChildElement("stems")));
		// the comment is still a comment, the CDATA section still CDATA
		QVERIFY(nodesEqual(commentChildOf(before), commentChildOf(afterAdd)));
		QVERIFY(nodesEqual(cdataChildOf(before), cdataChildOf(afterAdd)));
		// an untouched record keeps its unknown attribute and its unknown
		// child element
		QVERIFY(nodesEqual(jobElementById(before, "j1"), jobElementById(afterAdd, "j1")));
		QCOMPARE(jobElementById(afterAdd, "j1").attribute("extra"), QString("yes"));
		QCOMPARE(jobElementById(afterAdd, "j1").firstChildElement("params").attribute("tempo"),
			QString("120"));

		// the new record is the last child of <aidata>, after the unknown
		// <stems> child and after the comment and the CDATA section
		QCOMPARE(elementCount(afterAdd), elementCount(before) + 1);
		QCOMPARE(elementIndex(afterAdd, jobElementById(afterAdd, "j9")), elementCount(afterAdd) - 1);
		QVERIFY(elementIndex(afterAdd, jobElementById(afterAdd, "j9"))
			> elementIndex(afterAdd, afterAdd.firstChildElement("stems")));

		// removing it again leaves <aidata> exactly as it was loaded
		QVERIFY(removeAiJobRecord(Engine::getSong(), "j9"));
		const QDomElement afterRemove = Engine::getSong()->aiData();
		QVERIFY(nodesEqual(fixture, afterRemove));
		QCOMPARE(storedIds(afterRemove), storedIds(before));
		QVERIFY(nonJobChildrenEqual(before, afterRemove));
		QCOMPARE(jobElementById(afterRemove, "j1").attribute("extra"), QString("yes"));
		QCOMPARE(jobElementById(afterRemove, "j1").firstChildElement("params").attribute("tempo"),
			QString("120"));
		QCOMPARE(commentChildOf(afterRemove).data(), QString(" a comment "));
		QCOMPARE(cdataChildOf(afterRemove).data(), QString("raw <markup> & \"quotes\" here"));
	}

	// Every validation rule reports exactly its string, the first problem
	// winning when a record breaks several rules at once; a rejected record
	// changes nothing at all, and the null song comes before any record rule.
	void bad_records_are_rejected_with_their_error()
	{
		const QString project = writeProject("rejected.mmp", QString());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();

		// the null song first, even for a record that breaks its own rules
		AiJobRecord bad;
		QString error = "untouched";
		QVERIFY(!addAiJobRecord(nullptr, bad, &error));
		QCOMPARE(error, QString("no song"));

		// empty id, which also breaks the kind, created and output rules
		error.clear();
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job id must not be empty"));

		// id characters
		const QStringList badIds = QStringList()
			<< "j 1" << " j1" << "j1 " << "j/1" << "j\t1" << "j1?" << "j+1";
		for (const QString& id : badIds)
		{
			bad = AiJobRecord();
			bad.id = id;
			QVERIFY(!addAiJobRecord(song, bad, &error));
			QCOMPARE(error,
				QString("job id may only contain letters, digits, '.', '-' and '_'"));
		}
		// a letter that is not ASCII is rejected too: "j" + U+00E9
		bad.id = QString("j") + QChar(0x00e9);
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job id may only contain letters, digits, '.', '-' and '_'"));

		// kind, which also breaks the created and output rules
		bad = AiJobRecord();
		bad.id = "ok-1._2";
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job kind must not be empty"));

		// created, which also breaks the output rule
		bad.kind = "stem-split";
		bad.created = "yesterday";
		bad.outputFiles << "";
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, badCreatedError());

		// the first empty output file, reported 1-based
		bad.created = "2026-01-02T03:04:05Z";
		bad.outputFiles = QStringList() << "a.wav" << "" << "c.wav";
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job output file 2 must not be empty"));
		bad.outputFiles = QStringList() << "" << "c.wav";
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job output file 1 must not be empty"));

		// nothing at all was changed: the project still has no <aidata>
		QVERIFY(song->aiData().isNull());
		QVERIFY(aiJobRecords(song).empty());

		// the same rules in a project that already holds records
		const QString withRecords = writeProject("rejected_with_records.mmp", richAiDataXml());
		QVERIFY(!withRecords.isEmpty());
		song->loadProject(withRecords);
		const QDomElement before = song->aiData();
		const QStringList idsBefore = storedIds(song->aiData());

		bad = fullRecord("J1");
		bad.created = "2026-01-02T03:04:05";
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, badCreatedError());
		bad = fullRecord("j 1");
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job id may only contain letters, digits, '.', '-' and '_'"));
		bad = fullRecord("j9");
		bad.outputFiles = QStringList() << "ok.wav" << "";
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job output file 2 must not be empty"));
		bad = minimalRecord("j9");
		bad.id = "";
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job id must not be empty"));

		QVERIFY(nodesEqual(before, song->aiData()));
		QCOMPARE(storedIds(song->aiData()), idsBefore);
		QCOMPARE(recordList(song).size(), 3);

		// no rule against an id that is already stored, an output file listed
		// twice, or empty optional members
		error = "untouched";
		QVERIFY(addAiJobRecord(song, fullRecord("j1"), &error));
		QCOMPARE(error, QString("untouched"));
		AiJobRecord repeated = minimalRecord("repeated-out");
		repeated.outputFiles << "same.wav" << "same.wav";
		QVERIFY(addAiJobRecord(song, repeated, &error));
		QCOMPARE(error, QString("untouched"));
		QCOMPARE(findAiJobRecord(song, "repeated-out")->outputFiles,
			QStringList() << "same.wav" << "same.wav");
	}

	// Removing takes every record of that id, exactly and case sensitively,
	// returns false when nothing matched or the id is empty, and leaves
	// everything else in <aidata> where it is. The record-less <aidata> is
	// never deleted, and a later add reuses it with all of its attributes.
	void removing_a_record_leaves_the_others()
	{
		const QString project = writeProject("removing.mmp", dupAiDataXml());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();

		const QDomElement before = song->aiData();
		QCOMPARE(storedIds(before),
			QStringList() << "dup" << "keep1" << "dup" << "keep2" << "dup");

		// removing the middle record leaves the others where they were
		QVERIFY(removeAiJobRecord(song, "keep1"));
		const QDomElement afterKeep1 = song->aiData();
		QCOMPARE(storedIds(afterKeep1),
			QStringList() << "dup" << "dup" << "keep2" << "dup");
		QCOMPARE(recordList(song).size(), 4);
		QVERIFY(nodesEqual(jobElementById(before, "dup"), jobElementById(afterKeep1, "dup")));
		QVERIFY(nodesEqual(jobElementById(before, "keep2"), jobElementById(afterKeep1, "keep2")));

		// all records of one id go, everything else stays
		QVERIFY(removeAiJobRecord(song, "dup"));
		const QDomElement afterDup = song->aiData();
		QCOMPARE(storedIds(afterDup), QStringList() << "keep2");
		QCOMPARE(recordList(song).size(), 1);
		QVERIFY(nodesEqual(jobElementById(before, "keep2"), jobElementById(afterDup, "keep2")));

		// nothing matched: false, and the <aidata> is exactly as it was
		QVERIFY(!removeAiJobRecord(song, "no-such-id"));
		QVERIFY(nodesEqual(afterDup, song->aiData()));
		QCOMPARE(storedIds(song->aiData()), QStringList() << "keep2");
		// an empty id removes nothing
		QVERIFY(!removeAiJobRecord(song, ""));
		QVERIFY(nodesEqual(afterDup, song->aiData()));
		QCOMPARE(storedIds(song->aiData()), QStringList() << "keep2");

		// a project that also holds a <job> without an id
		const QString rich = writeProject("removing_rich.mmp", richAiDataXml());
		QVERIFY(!rich.isEmpty());
		song->loadProject(rich);
		QCOMPARE(storedIds(song->aiData()), QStringList() << "j1" << "J1" << "j2" << "");
		// ids are compared exactly and case sensitively
		const auto lower = findAiJobRecord(song, "j1");
		const auto upper = findAiJobRecord(song, "J1");
		QVERIFY(lower.has_value());
		QVERIFY(upper.has_value());
		QCOMPARE(lower->kind, QString("stem-split"));
		QCOMPARE(upper->kind, QString("upper"));
		QVERIFY(removeAiJobRecord(song, "j1"));
		QCOMPARE(storedIds(song->aiData()), QStringList() << "J1" << "j2" << "");
		QVERIFY(findAiJobRecord(song, "J1").has_value());

		// remove the rest: the record-less <aidata> is still there, with all
		// of its attributes, and the next add reuses it
		QVERIFY(removeAiJobRecord(song, "J1"));
		QVERIFY(removeAiJobRecord(song, "j2"));
		QCOMPARE(storedIds(song->aiData()), QStringList() << "");
		QVERIFY(!song->aiData().isNull());
		QVERIFY(!removeAiJobRecord(song, "J1"));
		QCOMPARE(song->aiData().attribute("version"), QString("1"));
		QCOMPARE(song->aiData().attribute("note"), QString("drums & bass"));
		QVERIFY(nonJobChildrenEqual(parseAiData(richAiDataXml()), song->aiData()));
		QVERIFY(addAiJobRecord(song, minimalRecord("after-all"), nullptr));
		QCOMPARE(storedIds(song->aiData()), QStringList() << "" << "after-all");
		QCOMPARE(song->aiData().attribute("version"), QString("1"));
		// the <job> without an id was never removed and is still no record
		QCOMPARE(recordList(song).size(), 1);
		QCOMPARE(recordList(song).at(0).id, QString("after-all"));
	}

	// Reading never validates: every attribute comes back as stored, a
	// missing one as an empty string and a nonsense value as that nonsense
	// value; <out> children without a usable file name are skipped, and the
	// other children of a <job> are ignored.
	void reading_a_stored_job_gives_what_is_stored()
	{
		const QString project = writeProject("reading.mmp", richAiDataXml());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();
		const QDomElement beforeReading = song->aiData();

		QList<AiJobRecord> records = recordList(song);
		QCOMPARE(records.size(), 3);

		// the record with everything: its unknown attribute, its unknown
		// child elements and its nested decoys are none of reading's business
		QCOMPARE(records.at(0).id, QString("j1"));
		QCOMPARE(records.at(0).kind, QString("stem-split"));
		QCOMPARE(records.at(0).backend, QString("demucs"));
		QCOMPARE(records.at(0).modelVersion, QString("htdemucs"));
		QCOMPARE(records.at(0).created, QString("2026-01-02T03:04:05Z"));
		QCOMPARE(records.at(0).sourceFile, QString("/songs/in.wav"));
		// in document order; the <out> without a file attribute and the one
		// with an empty file are skipped, and the one inside <params> is
		// deeper than the record, so it is ignored
		QCOMPARE(records.at(0).outputFiles,
			QStringList() << "stems/bass.wav" << "stems/drums.wav");

		// missing attributes give empty members
		QCOMPARE(records.at(1).id, QString("J1"));
		QCOMPARE(records.at(1).kind, QString("upper"));
		QVERIFY(records.at(1).backend.isEmpty());
		QVERIFY(records.at(1).modelVersion.isEmpty());
		QVERIFY(records.at(1).sourceFile.isEmpty());
		QVERIFY(records.at(1).outputFiles.isEmpty());
		// a nonsense value comes back as that nonsense value, and the record
		// is still listed
		QCOMPARE(records.at(2).id, QString("j2"));
		QVERIFY(records.at(2).kind.isEmpty());
		QCOMPARE(records.at(2).created, QString("yesterday"));

		// a <job> without an id is no record: it is not listed and never
		// found, and no record has an empty id
		QVERIFY(!findAiJobRecord(song, "").has_value());
		for (const AiJobRecord& record : records)
		{
			QVERIFY(!record.id.isEmpty());
		}

		// reading changed nothing at all, in either direction
		QVERIFY(nodesEqual(beforeReading, song->aiData()));
		QVERIFY(nodesEqual(parseAiData(richAiDataXml()), song->aiData()));
	}

	// A <job> that is not a direct child of <aidata> is no record: inside
	// <stems>, inside another <job> or outside <aidata>, it is never listed,
	// never found, never removed and stays untouched.
	void a_job_that_is_not_a_direct_child_is_never_a_record()
	{
		const QString project = writeProject("nested_jobs.mmp",
			richAiDataXml() + outsideJobXml());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();

		const QStringList decoyIds = QStringList() << "in_stems" << "in_job" << "outside";
		for (const QString& id : decoyIds)
		{
			QVERIFY(!findAiJobRecord(song, id).has_value());
			QVERIFY(!removeAiJobRecord(song, id));
			const QList<AiJobRecord> records = recordList(song);
			for (const AiJobRecord& record : records)
			{
				QVERIFY(record.id != id);
			}
		}

		// both decoys inside <aidata> are still there, untouched
		QDomElement aidata = song->aiData();
		QVERIFY(!jobElementById(aidata.firstChildElement("stems"), "in_stems").isNull());
		QCOMPARE(jobElementById(aidata.firstChildElement("stems"), "in_stems").attribute("kind"),
			QString("decoy"));
		QVERIFY(!jobElementById(jobElementById(aidata, "j1"), "in_job").isNull());
		QCOMPARE(jobElementById(jobElementById(aidata, "j1"), "in_job").attribute("kind"),
			QString("decoy"));

		// and they are still there after a real record was removed
		QVERIFY(removeAiJobRecord(song, "j1"));
		aidata = song->aiData();
		QVERIFY(!jobElementById(aidata.firstChildElement("stems"), "in_stems").isNull());
		QVERIFY(!findAiJobRecord(song, "in_job").has_value());
		QVERIFY(jobElementById(aidata, "in_job").isNull());
		QCOMPARE(nonJobCount(aidata), nonJobCount(parseAiData(richAiDataXml())));
	}

	// The accepted and rejected `created` values behave as specified: an
	// accepted one stores the record, a rejected one reports the created rule
	// and changes nothing.
	void accepted_and_rejected_created_values()
	{
		const QString project = writeProject("created.mmp", QString());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();

		const QStringList accepted = QStringList()
			<< "2026-01-02T03:04:05Z"
			<< "2026-02-28T23:59:59Z"
			<< "2024-02-29T00:00:00Z"
			<< "9999-12-31T23:59:59Z";
		QString error = "untouched";
		QStringList expectedIds;
		for (const QString& created : accepted)
		{
			const QString id = QStringLiteral("c%1").arg(expectedIds.size() + 1);
			AiJobRecord record = minimalRecord(id);
			record.created = created;
			QVERIFY(addAiJobRecord(song, record, &error));
			expectedIds << id;
			QCOMPARE(storedIds(song->aiData()), expectedIds);
			const auto found = findAiJobRecord(song, id);
			QVERIFY(found.has_value());
			QCOMPARE(found->created, created);
		}
		QCOMPARE(error, QString("untouched"));

		const QStringList rejected = QStringList()
			<< "yesterday"
			<< ""
			<< "2026-01-02T03:04:05"
			<< "2026-01-02t03:04:05Z"
			<< "2026-01-02T03:04:05z"
			<< "2026-01-02T03:04:05.5Z"
			<< "2026-1-2T03:04:05Z"
			<< "2026-01-02T24:00:00Z"
			<< "2026-01-02T03:60:05Z"
			<< "2026-01-02T03:04:60Z"
			<< "2026-02-30T00:00:00Z"
			<< "2026-13-01T00:00:00Z"
			<< "0000-01-01T00:00:00Z";
		for (const QString& created : rejected)
		{
			error.clear();
			AiJobRecord record = minimalRecord("rejected");
			record.created = created;
			QVERIFY(!addAiJobRecord(song, record, &error));
			QCOMPARE(error, badCreatedError());
			QVERIFY(!findAiJobRecord(song, "rejected").has_value());
			QCOMPARE(storedIds(song->aiData()), expectedIds);
		}
		QCOMPARE(recordList(song).size(), expectedIds.size());
	}

	// Null songs and empty ids do nothing at all; a song whose project has no
	// <aidata> simply has no records and gets none.
	void null_songs_and_empty_ids_do_nothing()
	{
		QVERIFY(aiJobRecords(nullptr).empty());
		QVERIFY(!findAiJobRecord(nullptr, "j1").has_value());
		QVERIFY(!removeAiJobRecord(nullptr, "j1"));

		const QString project = writeProject("nulls.mmp", richAiDataXml());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();
		const QDomElement before = song->aiData();

		QVERIFY(!findAiJobRecord(song, "").has_value());
		QVERIFY(!removeAiJobRecord(song, ""));
		QVERIFY(!addAiJobRecord(nullptr, minimalRecord("x"), nullptr));
		// nothing was changed, the <job> without an id included
		QVERIFY(nodesEqual(before, song->aiData()));
		QCOMPARE(storedIds(song->aiData()), QStringList() << "j1" << "J1" << "j2" << "");

		// a project without <aidata>
		const QString plain = writeProject("nulls_plain.mmp", QString());
		QVERIFY(!plain.isEmpty());
		song->loadProject(plain);
		QVERIFY(song->aiData().isNull());
		QVERIFY(aiJobRecords(song).empty());
		QVERIFY(!findAiJobRecord(song, "j1").has_value());
		QVERIFY(!removeAiJobRecord(song, "j1"));
		QVERIFY(song->aiData().isNull());
	}

	// Records added to a loaded song, and everything unknown around them,
	// survive saveProjectFile() and loading the saved file again - identically.
	void records_survive_a_save_and_a_reload()
	{
		const QString project = writeProject("round_trip.mmp", richAiDataXml());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();

		const AiJobRecord full = fullRecord("j9");
		const AiJobRecord minimal = minimalRecord("j.min-1");
		QVERIFY(addAiJobRecord(song, full, nullptr));
		QVERIFY(addAiJobRecord(song, minimal, nullptr));
		const QList<AiJobRecord> before = recordList(song);
		QCOMPARE(before.size(), 5);
		const QDomElement stored = song->aiData();

		const QString out = m_dir.filePath("round_trip_out.mmp");
		QVERIFY(song->saveProjectFile(out));

		const QDomDocument saved = parseProject(out);
		const QDomElement savedAiData = lastSongChild(saved);
		QCOMPARE(savedAiData.tagName(), QString("aidata"));
		// up to the whitespace the writer adds, the saved <aidata> is exactly
		// what was stored
		QVERIFY(nodesEqual(stored, savedAiData, true));

		song->loadProject(out);
		const QList<AiJobRecord> after = recordList(song);
		QCOMPARE(after.size(), before.size());
		for (int i = 0; i < before.size(); ++i)
		{
			QVERIFY(recordsEqual(before.at(i), after.at(i)));
		}
		QVERIFY(nodesEqual(stored, song->aiData(), true));
		QCOMPARE(storedIds(song->aiData()), storedIds(stored));

		// and the reloaded records can be replaced and removed again
		const AiJobRecord replacement = minimalRecord("j9");
		QVERIFY(addAiJobRecord(song, replacement, nullptr));
		QVERIFY(recordsEqual(*findAiJobRecord(song, "j9"), replacement));
		QVERIFY(removeAiJobRecord(song, "j.min-1"));
		QCOMPARE(storedIds(song->aiData()),
			QStringList() << "j1" << "J1" << "j2" << "" << "j9");
	}

	// Neither add nor remove touches the song's modified flag, and neither
	// writes a file: a project file already on disk stays exactly as it was.
	void adding_and_removing_change_nothing_on_disk_or_in_the_song()
	{
		const QString project = writeProject("no_write.mmp", richAiDataXml());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();

		const QString out = m_dir.filePath("no_write_out.mmp");
		QVERIFY(song->saveProjectFile(out));
		const QByteArray onDiskBefore = readBytes(out);
		QVERIFY(!onDiskBefore.isEmpty());
		QVERIFY(jobElementById(lastSongChild(parseProject(out)), "j9").isNull());

		const bool modifiedBefore = song->isModified();
		QVERIFY(addAiJobRecord(song, fullRecord("j9"), nullptr));
		QVERIFY(removeAiJobRecord(song, "j1"));
		QVERIFY(!removeAiJobRecord(song, "no-such-id"));
		QCOMPARE(song->isModified(), modifiedBefore);

		// the file on disk is byte for byte what it was and still holds no
		// j9 record
		QCOMPARE(readBytes(out), onDiskBefore);
		QVERIFY(jobElementById(lastSongChild(parseProject(out)), "j9").isNull());
	}

private:
	// The <aidata> most tests load: two attributes of its own, an unknown
	// <stems> child that itself holds a decoy <job>, three records - the first
	// with an unknown attribute, a decoy <out>, a nested unknown element
	// holding another decoy <out>, and a decoy <job> nested in the record - a
	// <job> without an id, a comment and a CDATA section.
	static QString richAiDataXml()
	{
		return "<aidata version=\"1\" note=\"drums &amp; bass\">"
			"<stems count=\"2\">"
				"<stem name=\"drums\"/>"
				"<job id=\"in_stems\" kind=\"decoy\" created=\"2020-01-01T00:00:00Z\"/>"
			"</stems>"
			"<job id=\"j1\" kind=\"stem-split\" backend=\"demucs\" model=\"htdemucs\""
				" created=\"2026-01-02T03:04:05Z\" source=\"/songs/in.wav\" extra=\"yes\">"
				"<out file=\"stems/bass.wav\"/>"
				"<out file=\"stems/drums.wav\"/>"
				"<out/>"
				"<out file=\"\"/>"
				"<params tempo=\"120\"><out file=\"ignored.wav\"/></params>"
				"<job id=\"in_job\" kind=\"decoy\" created=\"2020-01-01T00:00:00Z\"/>"
			"</job>"
			"<job id=\"J1\" kind=\"upper\" created=\"2026-02-28T23:59:59Z\"/>"
			"<job id=\"j2\" created=\"yesterday\"/>"
			"<job kind=\"no-id\" created=\"2026-03-01T00:00:00Z\"/>"
			"<!-- a comment -->"
			"<![CDATA[raw <markup> & \"quotes\" here]]></aidata>";
	}

	// A decoy <job> that is a direct child of <song>, so outside <aidata>.
	static QString outsideJobXml()
	{
		return "<job id=\"outside\" kind=\"decoy\" created=\"2020-01-01T00:00:00Z\"/>";
	}

	// The <aidata> of the replacement and removal tests: three records sharing
	// the id "dup" and two others that must stay untouched - "keep1" with an
	// unknown attribute and an unknown child.
	static QString dupAiDataXml()
	{
		return "<aidata version=\"1\">"
			"<job id=\"dup\" kind=\"first\" created=\"2026-01-01T00:00:00Z\" extra=\"yes\">"
				"<params tempo=\"120\"/>"
			"</job>"
			"<job id=\"keep1\" kind=\"kept\" backend=\"x\" created=\"2026-01-02T00:00:00Z\""
				" extra=\"keep\"><params tempo=\"100\"/></job>"
			"<job id=\"dup\" kind=\"second\" created=\"2026-01-03T00:00:00Z\"/>"
			"<job id=\"keep2\" kind=\"kept\" created=\"2026-01-04T00:00:00Z\"/>"
			"<job id=\"dup\" kind=\"third\" created=\"2026-01-05T00:00:00Z\"/>"
			"</aidata>";
	}

	// Saves the empty project template into the temporary dir, then inserts
	// `aidata` - and anything else appended to it - as the last children of
	// <song>. Returns the path of the fixture file, empty on failure.
	QString writeProject(const QString& fileName, const QString& aidata)
	{
		if (!m_dir.isValid())
		{
			return {};
		}

		Engine::getSong()->createNewProjectFromTemplate(
			ConfigManager::inst()->factoryProjectsDir() + "templates/Empty.mpt");

		const QString path = m_dir.filePath(fileName);
		if (!Engine::getSong()->saveProjectFile(path))
		{
			return {};
		}

		QString xml = readText(path);
		const int closing = xml.indexOf("</song>");
		if (closing < 0)
		{
			return {};
		}
		xml.insert(closing, aidata);

		QFile file(path);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
		{
			return {};
		}
		file.write(xml.toUtf8());
		file.close();
		return path;
	}

	static QDomDocument parseProject(const QString& path)
	{
		QDomDocument doc;
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly))
		{
			return doc;
		}
		doc.setContent(&file);
		file.close();
		return doc;
	}

	// The <aidata> root of an aidata XML string, parsed on its own.
	static QDomElement parseAiData(const QString& xml)
	{
		QDomDocument doc;
		doc.setContent(xml);
		return doc.documentElement();
	}

	// The <song> element of a parsed project document, and its last child -
	// which is where <aidata> is written.
	static QDomElement lastSongChild(const QDomDocument& doc)
	{
		return doc.documentElement().firstChildElement("song").lastChildElement();
	}

	// The first comment / CDATA section child of an element.
	static QDomComment commentChildOf(const QDomElement& element)
	{
		for (QDomNode node = element.firstChild(); !node.isNull(); node = node.nextSibling())
		{
			if (node.isComment())
			{
				return node.toComment();
			}
		}
		return QDomComment();
	}

	static QDomCDATASection cdataChildOf(const QDomElement& element)
	{
		for (QDomNode node = element.firstChild(); !node.isNull(); node = node.nextSibling())
		{
			if (node.isCDATASection())
			{
				return node.toCDATASection();
			}
		}
		return QDomCDATASection();
	}

	// The direct children of `element` that are not a <job> element, in
	// document order: everything the record code knows nothing about.
	static QList<QDomNode> nonJobChildren(const QDomElement& element)
	{
		QList<QDomNode> children;
		for (QDomNode node = element.firstChild(); !node.isNull(); node = node.nextSibling())
		{
			if (node.isElement() && node.toElement().tagName() == QLatin1String("job"))
			{
				continue;
			}
			children << node;
		}
		return children;
	}

	static int nonJobCount(const QDomElement& element)
	{
		return nonJobChildren(element).size();
	}

	static bool nonJobChildrenEqual(const QDomElement& a, const QDomElement& b)
	{
		const QList<QDomNode> childrenA = nonJobChildren(a);
		const QList<QDomNode> childrenB = nonJobChildren(b);
		if (childrenA.size() != childrenB.size())
		{
			return false;
		}
		for (int i = 0; i < childrenA.size(); ++i)
		{
			if (!nodesEqual(childrenA.at(i), childrenB.at(i)))
			{
				return false;
			}
		}
		return true;
	}

	// The number of element children of `parent`, and the position of `child`
	// among them (-1 if it is not one of them).
	static int elementCount(const QDomElement& parent)
	{
		int count = 0;
		for (QDomElement child = parent.firstChildElement(); !child.isNull();
			child = child.nextSiblingElement())
		{
			++count;
		}
		return count;
	}

	static int elementIndex(const QDomElement& parent, const QDomElement& child)
	{
		int index = 0;
		for (QDomElement element = parent.firstChildElement(); !element.isNull();
			element = element.nextSiblingElement(), ++index)
		{
			if (element == child)
			{
				return index;
			}
		}
		return -1;
	}

	// Deep comparison of two DOM nodes: attributes in any order, CDATA
	// sections told apart from plain text, comments kept, children in
	// document order. With `ignoreWhitespace`, whitespace-only text nodes are
	// skipped - the project writer re-indents, so a saved file holds more of
	// them than the XML it was loaded from.
	static bool nodesEqual(const QDomNode& a, const QDomNode& b,
		bool ignoreWhitespace = false)
	{
		if (a.isNull() != b.isNull())
		{
			return false;
		}
		if (a.isNull())
		{
			return true;
		}
		if (ignoreWhitespace && (isWhitespaceText(a) || isWhitespaceText(b)))
		{
			return isWhitespaceText(a) && isWhitespaceText(b);
		}
		if (a.isComment())
		{
			return b.isComment() && a.toComment().data() == b.toComment().data();
		}
		if (a.isCDATASection())
		{
			return b.isCDATASection() && a.toCDATASection().data() == b.toCDATASection().data();
		}
		if (a.isText())
		{
			return b.isText() && a.toText().data() == b.toText().data();
		}
		if (!a.isElement() || !b.isElement())
		{
			return false;
		}
		const QDomElement elementA = a.toElement();
		const QDomElement elementB = b.toElement();
		if (elementA.tagName() != elementB.tagName())
		{
			return false;
		}
		QMap<QString, QString> attributesA;
		QMap<QString, QString> attributesB;
		for (int i = 0; i < elementA.attributes().count(); ++i)
		{
			const QDomAttr attribute = elementA.attributes().item(i).toAttr();
			attributesA.insert(attribute.name(), attribute.value());
		}
		for (int i = 0; i < elementB.attributes().count(); ++i)
		{
			const QDomAttr attribute = elementB.attributes().item(i).toAttr();
			attributesB.insert(attribute.name(), attribute.value());
		}
		if (attributesA != attributesB)
		{
			return false;
		}
		QDomNode childA = skipWhitespace(elementA.firstChild(), ignoreWhitespace);
		QDomNode childB = skipWhitespace(elementB.firstChild(), ignoreWhitespace);
		while (!childA.isNull() || !childB.isNull())
		{
			if (!nodesEqual(childA, childB, ignoreWhitespace))
			{
				return false;
			}
			childA = skipWhitespace(childA.nextSibling(), ignoreWhitespace);
			childB = skipWhitespace(childB.nextSibling(), ignoreWhitespace);
		}
		return true;
	}

	// A text node holding nothing but whitespace - what the project writer
	// puts between the elements it re-indents. A CDATA section never counts,
	// however empty it looks.
	static bool isWhitespaceText(const QDomNode& node)
	{
		return node.isText() && !node.isCDATASection()
			&& node.toText().data().trimmed().isEmpty();
	}

	static QDomNode skipWhitespace(QDomNode node, bool ignoreWhitespace)
	{
		while (ignoreWhitespace && isWhitespaceText(node))
		{
			node = node.nextSibling();
		}
		return node;
	}

	static QByteArray readBytes(const QString& path)
	{
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly))
		{
			return {};
		}
		const QByteArray data = file.readAll();
		file.close();
		return data;
	}

	static QString readText(const QString& path)
	{
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
		{
			return {};
		}
		const QString text = QString::fromUtf8(file.readAll());
		file.close();
		return text;
	}

	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(AiJobRecordsTest)

#include "AiJobRecordsTest.moc"
