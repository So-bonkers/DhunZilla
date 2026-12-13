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

	// A record with two output files and four results inserted in a scrambled
	// order is written as exactly four <result name=".." value=".."/> children,
	// after both <out> children, in the map's own name order, with value=""
	// written for the empty value. Added to a loaded song, saved with
	// saveProjectFile() into a real project file and loaded from it again, every
	// result of every record reads back identically and stands in the same place;
	// names and values are stored verbatim. Replacing a record by its id replaces
	// its results as a whole and never rewrites another record's results.
	void results_survive_a_save_and_a_reload_of_a_real_project()
	{
		const QString project = writeProject("results_round_trip.mmp", resultAiDataXml());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();

		// a record without any <result> child loads with an empty map
		const auto plainBefore = findAiJobRecord(song, "plain");
		QVERIFY(plainBefore.has_value());
		QVERIFY(plainBefore->results.isEmpty());

		const AiJobRecord four = fourResultsRecord("j9");
		const AiJobRecord verbatim = verbatimResultsRecord("j-verbatim");
		QString error = "untouched";
		QVERIFY(addAiJobRecord(song, four, &error));
		QVERIFY(addAiJobRecord(song, verbatim, &error));
		// a successful add leaves *error alone
		QCOMPARE(error, QString("untouched"));

		// the four results stand after both <out> children, in the map's own
		// order - "Beta" before "alpha" - and nothing but the two attributes
		const QDomElement job = jobElementById(song->aiData(), "j9");
		QVERIFY(!job.isNull());
		QCOMPARE(childTags(job),
			QStringList() << "out" << "out" << "result" << "result" << "result"
				<< "result");
		assertWrittenResults(job, QStringList() << "Beta" << "alpha" << "bpm" << "zeta",
			QStringList() << "one & two" << "A minor" << "" << "9");

		const QList<AiJobRecord> before = recordList(song);
		QCOMPARE(before.size(), 4);
		const QDomElement stored = song->aiData();

		const QString out = m_dir.filePath("results_round_trip_out.mmp");
		QVERIFY(song->saveProjectFile(out));

		const QDomElement savedAiData = lastSongChild(parseProject(out));
		QCOMPARE(savedAiData.tagName(), QString("aidata"));
		// up to the whitespace the writer adds, the saved <aidata> is exactly
		// what was stored - the results, and the ones nested in <params> and in
		// the decoy <job>, none of which are results, all included
		QVERIFY(nodesEqual(stored, savedAiData, true));
		assertWrittenResults(jobElementById(savedAiData, "j9"),
			QStringList() << "Beta" << "alpha" << "bpm" << "zeta",
			QStringList() << "one & two" << "A minor" << "" << "9");
		// the verbatim names and values are what the writer was given, escaping
		// and all
		assertWrittenResults(jobElementById(savedAiData, "j-verbatim"),
			verbatimResultsNames(), verbatimResultsValues());

		song->loadProject(out);
		const QList<AiJobRecord> after = recordList(song);
		QCOMPARE(after.size(), before.size());
		for (int i = 0; i < before.size(); ++i)
		{
			QVERIFY(recordsEqual(before.at(i), after.at(i)));
			QCOMPARE(before.at(i).results, after.at(i).results);
		}
		// and they came back in the same place in the file
		QVERIFY(nodesEqual(stored, song->aiData(), true));
		assertWrittenResults(jobElementById(song->aiData(), "j9"),
			QStringList() << "Beta" << "alpha" << "bpm" << "zeta",
			QStringList() << "one & two" << "A minor" << "" << "9");
		const QDomElement reloadedPlain = jobElementById(song->aiData(), "plain");
		QVERIFY(!reloadedPlain.isNull());
		QCOMPARE(resultElements(reloadedPlain).size(), 0);
		QVERIFY(findAiJobRecord(song, "plain")->results.isEmpty());

		// replacing a record by its id replaces its results as a whole: the ones
		// stored under the old element are gone with it, the new ones are there,
		// and the element keeps its position
		const QDomElement beforeReplacement = song->aiData();
		const int positionBefore = elementIndex(beforeReplacement,
			jobElementById(beforeReplacement, "j9"));
		AiJobRecord replacement = minimalRecord("j9");
		replacement.results.insert("key", "C major");
		QVERIFY(addAiJobRecord(song, replacement, &error));
		QCOMPARE(error, QString("untouched"));

		const auto replaced = findAiJobRecord(song, "j9");
		QVERIFY(replaced.has_value());
		QCOMPARE(replaced->results.size(), 1);
		QMap<QString, QString> oneResult;
		oneResult.insert("key", "C major");
		QCOMPARE(replaced->results, oneResult);
		const QDomElement afterReplacement = song->aiData();
		QCOMPARE(elementIndex(afterReplacement, jobElementById(afterReplacement, "j9")),
			positionBefore);
		QCOMPARE(storedIds(afterReplacement), storedIds(beforeReplacement));
		QCOMPARE(childTags(jobElementById(afterReplacement, "j9")),
			QStringList() << "result");

		// the records with another id were never rewritten, results included
		QVERIFY(nodesEqual(jobElementById(beforeReplacement, "messy"),
			jobElementById(afterReplacement, "messy")));
		QVERIFY(nodesEqual(jobElementById(beforeReplacement, "j-verbatim"),
			jobElementById(afterReplacement, "j-verbatim")));
		QCOMPARE(resultElements(jobElementById(afterReplacement, "messy")).size(), 10);
		QCOMPARE(findAiJobRecord(song, "j-verbatim")->results, verbatim.results);
	}

	// An empty results map writes no <result> element at all: the <job> element
	// carries exactly the attributes and the children it carries today, the saved
	// file holds no <result> anywhere, and the record loads again with an empty
	// map. One entry writes exactly one element.
	void empty_results_write_no_result_element()
	{
		const QString project = writeProject("empty_results.mmp", QString());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();

		const AiJobRecord full = fullRecord("j9");
		const AiJobRecord minimal = minimalRecord("j.min-1");
		QVERIFY(full.results.isEmpty());
		QVERIFY(addAiJobRecord(song, full, nullptr));
		QVERIFY(addAiJobRecord(song, minimal, nullptr));

		// the same element as before this package: six attributes and the two
		// <out> children, with no <result> among them
		const QDomElement fullJob = jobElementById(song->aiData(), "j9");
		QVERIFY(!fullJob.isNull());
		QCOMPARE(fullJob.attributes().count(), 6);
		QCOMPARE(fullJob.childNodes().count(), 2);
		QCOMPARE(childTags(fullJob), QStringList() << "out" << "out");
		QVERIFY(fullJob.firstChildElement("result").isNull());
		// and the minimal one is still three attributes and no child at all
		const QDomElement minimalJob = jobElementById(song->aiData(), "j.min-1");
		QVERIFY(!minimalJob.isNull());
		QCOMPARE(minimalJob.attributes().count(), 3);
		QCOMPARE(minimalJob.childNodes().count(), 0);
		QVERIFY(minimalJob.firstChildElement().isNull());

		QVERIFY(findAiJobRecord(song, "j9")->results.isEmpty());
		QVERIFY(findAiJobRecord(song, "j.min-1")->results.isEmpty());

		const QString noneOnDisk = m_dir.filePath("empty_results_out.mmp");
		QVERIFY(song->saveProjectFile(noneOnDisk));
		QCOMPARE(resultElementCount(lastSongChild(parseProject(noneOnDisk))), 0);

		// a project of the old shape loads with an empty map for every record
		song->loadProject(noneOnDisk);
		const QList<AiJobRecord> oldShape = recordList(song);
		QCOMPARE(oldShape.size(), 2);
		for (const AiJobRecord& record : oldShape)
		{
			QVERIFY(record.results.isEmpty());
		}

		// one entry writes exactly one element, next to the <out> children
		AiJobRecord one = minimalRecord("j.one");
		one.outputFiles << "stems/bass.wav";
		one.results.insert("key", "A minor");
		QVERIFY(addAiJobRecord(song, one, nullptr));
		const QDomElement oneJob = jobElementById(song->aiData(), "j.one");
		QVERIFY(!oneJob.isNull());
		QCOMPARE(childTags(oneJob), QStringList() << "out" << "result");
		assertWrittenResults(oneJob, QStringList() << "key", QStringList() << "A minor");

		const QString oneOnDisk = m_dir.filePath("one_result_out.mmp");
		QVERIFY(song->saveProjectFile(oneOnDisk));
		const QDomElement savedAiData = lastSongChild(parseProject(oneOnDisk));
		QCOMPARE(resultElementCount(savedAiData), 1);
		song->loadProject(oneOnDisk);
		QVERIFY(findAiJobRecord(song, "j9")->results.isEmpty());
		QVERIFY(findAiJobRecord(song, "j.min-1")->results.isEmpty());
		const auto oneAgain = findAiJobRecord(song, "j.one");
		QVERIFY(oneAgain.has_value());
		QCOMPARE(oneAgain->results.size(), 1);
		QCOMPARE(oneAgain->results, one.results);
	}

	// Reading takes the direct <result> children of a <job> wherever they stand
	// among its children: before, between and after the <out> children and the
	// unknown elements alike. A <result> without a name, or with an empty one, is
	// skipped and never gives an entry under an empty key; one without a "value"
	// attribute reads as an empty string; and of several children of one name the
	// last one in document order wins completely - including winning with an
	// empty value over a non-empty one. A <result> that is not a direct child of
	// the <job> is never read, and reading changes nothing at all.
	void duplicate_result_names_the_last_one_wins()
	{
		const QString project = writeProject("duplicate_results.mmp", resultAiDataXml());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();

		const QDomElement before = song->aiData();
		const QDomElement messyJob = jobElementById(before, "messy");
		QVERIFY(!messyJob.isNull());
		// as loaded: ten direct <result> children among the other children, in
		// the document order of the fixture, none of them sorted away
		QCOMPARE(childTags(messyJob), QStringList()
			<< "result" << "out" << "result" << "result" << "params" << "result"
			<< "result" << "result" << "out" << "result" << "result" << "result"
			<< "unknown" << "result" << "job");
		const QList<QDomElement> written = resultElements(messyJob);
		QCOMPARE(written.size(), 10);
		QCOMPARE(written.at(0).attribute("name"), QString("aaa-before"));
		QCOMPARE(written.at(9).attribute("name"), QString("zzz-after"));
		// both children of a repeated name are still in the file, the earlier one
		// of the "key" pair still without a "value" attribute, the later one of
		// the "mode" pair still without one
		QCOMPARE(written.at(5).attribute("name"), QString("key"));
		QCOMPARE(written.at(6).attribute("name"), QString("key"));
		QVERIFY(!written.at(5).hasAttribute("value"));
		QCOMPARE(written.at(6).attribute("value"), QString("A minor"));
		QCOMPARE(written.at(2).attribute("value"), QString("ionian"));
		QVERIFY(!written.at(7).hasAttribute("value"));
		// and the child with an explicitly empty value still has that attribute
		QCOMPARE(written.at(8).attribute("name"), QString("empty value"));
		QVERIFY(written.at(8).hasAttribute("value"));
		QCOMPARE(written.at(8).attribute("value"), QString());

		const auto messy = findAiJobRecord(song, "messy");
		QVERIFY(messy.has_value());
		const QMap<QString, QString> expected = messyResults();
		QCOMPARE(messy->results, expected);
		// the map is sorted by name, in QMap's own order
		QCOMPARE(messy->results.keys(), QStringList() << "aaa-before" << "empty value"
			<< "key" << "mid" << "mode" << "zzz-after");

		// read from before the <out> children, between them and after everything
		QCOMPARE(messy->results.value("aaa-before"), QString("first"));
		QCOMPARE(messy->results.value("mid"), QString("between the outs"));
		QCOMPARE(messy->results.value("zzz-after"), QString("last"));

		// of the two "key" children the later one won, value and all, and of the
		// two "mode" children the later one won with an empty value over the
		// earlier "ionian" - the entry is there, and it is empty
		QCOMPARE(messy->results.value("key"), QString("A minor"));
		QVERIFY(messy->results.contains("mode"));
		QCOMPARE(messy->results.value("mode"), QString());
		// the explicitly empty value reads as the same empty string
		QCOMPARE(messy->results.value("empty value"), QString());

		// a <result> with no name and one with an empty name are both skipped,
		// and no entry under an empty key was ever produced
		QCOMPARE(messy->results.size(), 6);
		QVERIFY(!messy->results.contains(QString()));
		for (auto it = messy->results.constBegin(); it != messy->results.constEnd();
			++it)
		{
			QVERIFY(!it.key().isEmpty());
		}

		// a <result> deeper than the record is never read: neither the one in
		// <params> nor the one in the decoy <job>, and both stay in the file
		QVERIFY(!messy->results.contains("nested"));
		QVERIFY(!messy->results.contains("inside_a_decoy"));
		QCOMPARE(messyJob.firstChildElement("params").firstChildElement("result")
			.attribute("name"), QString("nested"));
		QCOMPARE(jobElementById(messyJob, "in_job").firstChildElement("result")
			.attribute("value"), QString("no"));
		QCOMPARE(resultElementCount(messyJob), 12);

		// the record with no <result> child at all gives an empty map
		const auto plain = findAiJobRecord(song, "plain");
		QVERIFY(plain.has_value());
		QCOMPARE(plain->results, messyResultsEmpty());

		// reading validated nothing - a record whose attributes are none of its
		// business still reads - and changed nothing at all, in either direction
		const QDomElement messyElement = jobElementById(before, "messy");
		QCOMPARE(messy->kind, messyElement.attribute("kind"));
		QCOMPARE(messy->results, findAiJobRecord(song, "messy")->results);
		QVERIFY(nodesEqual(before, song->aiData()));
		QVERIFY(nodesEqual(parseAiData(resultAiDataXml()), song->aiData()));
	}

	// An empty result name is rejected with exactly
	// "job result name must not be empty" - and that rule is the last one
	// checked, so an empty output file and an invalid `created` are still the
	// errors reported. A rejected record changes nothing at all: a song without
	// <aidata> still has none, an existing <aidata> is exactly as it was. Nothing
	// else about a result is validated: a whitespace-only name, a name with any
	// other character in it, an empty value and many entries are all accepted,
	// and a successful add leaves *error alone.
	void an_empty_result_name_is_rejected_with_its_error()
	{
		const QString project = writeProject("rejected_results.mmp", QString());
		QVERIFY(!project.isEmpty());
		Engine::getSong()->loadProject(project);
		Song* song = Engine::getSong();

		AiJobRecord bad = minimalRecord("j9");
		bad.results.insert("", "an empty name");
		QString error;
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job result name must not be empty"));
		// nothing at all was changed: the project still has no <aidata>
		QVERIFY(song->aiData().isNull());
		QVERIFY(aiJobRecords(song).empty());

		// after the output-file rule: a record breaking both reports the output
		// file, and the empty name only shows once that one is fixed
		bad = minimalRecord("j9");
		bad.outputFiles = QStringList() << "a.wav" << "" << "c.wav";
		bad.results.insert("", "an empty name");
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job output file 2 must not be empty"));
		bad.outputFiles = QStringList() << "a.wav" << "c.wav";
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job result name must not be empty"));

		// after the created rule, and after the id, id-character and kind rules
		bad = minimalRecord("j9");
		bad.created = "yesterday";
		bad.results.insert("", "an empty name");
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, badCreatedError());
		bad = minimalRecord("j 1");
		bad.results.insert("", "an empty name");
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job id may only contain letters, digits, '.', '-' and '_'"));
		bad = AiJobRecord();
		bad.id = "j9";
		bad.created = "2026-01-02T03:04:05Z";
		bad.results.insert("", "an empty name");
		QVERIFY(!addAiJobRecord(song, bad, &error));
		QCOMPARE(error, QString("job kind must not be empty"));
		QVERIFY(song->aiData().isNull());

		// the same rule in a project that already holds records: the exact
		// string, and nothing there changes
		const QString withRecords = writeProject("rejected_results_with_records.mmp",
			resultAiDataXml());
		QVERIFY(!withRecords.isEmpty());
		song->loadProject(withRecords);
		const QDomElement before = song->aiData();
		const QStringList idsBefore = storedIds(song->aiData());

		const AiJobRecord emptyNamed = fourResultsRecord("j9");
		AiJobRecord withEmptyName = emptyNamed;
		withEmptyName.results.insert("", "an empty name");
		QVERIFY(!addAiJobRecord(song, withEmptyName, &error));
		QCOMPARE(error, QString("job result name must not be empty"));
		QVERIFY(!findAiJobRecord(song, "j9").has_value());

		QVERIFY(nodesEqual(before, song->aiData()));
		QCOMPARE(storedIds(song->aiData()), idsBefore);
		QCOMPARE(recordList(song).size(), 2);
		QCOMPARE(resultElementCount(song->aiData()), 12);
		for (const AiJobRecord& record : recordList(song))
		{
			for (auto it = record.results.constBegin(); it != record.results.constEnd();
				++it)
			{
				QVERIFY(!it.key().isEmpty());
			}
		}

		// accepted: a name of one space, a name of only whitespace, a name with
		// any character in it, an empty value, and many entries
		error = "untouched";
		AiJobRecord accepted = minimalRecord("accepted");
		accepted.results.insert(" ", "a single space as a name");
		accepted.results.insert(QString(" ") + QChar(0x00a0), "whitespace only");
		accepted.results.insert("key?", "a name with ? in it");
		accepted.results.insert(QString("t") + QChar(0x00e9) + QString("st"), QString());
		for (int i = 0; i < 50; ++i)
		{
			accepted.results.insert(QStringLiteral("n%1").arg(i, 2, 10, QLatin1Char('0')),
				QString::number(i));
		}
		QVERIFY(addAiJobRecord(song, accepted, &error));
		QCOMPARE(error, QString("untouched"));
		const auto found = findAiJobRecord(song, "accepted");
		QVERIFY(found.has_value());
		QCOMPARE(found->results.size(), 54);
		QCOMPARE(found->results, accepted.results);
		QCOMPARE(found->results.value(" "), QString("a single space as a name"));
		QCOMPARE(found->results.value("key?"), QString("a name with ? in it"));
		// an empty value is stored, and reads back as the empty string
		QCOMPARE(found->results.value(QString("t") + QChar(0x00e9) + QString("st")),
			QString());
		// every one of them written with both attributes, the empty value as
		// value="" and never as a missing attribute
		const QDomElement acceptedJob = jobElementById(song->aiData(), "accepted");
		QVERIFY(!acceptedJob.isNull());
		const QList<QDomElement> acceptedResults = resultElements(acceptedJob);
		QCOMPARE(acceptedResults.size(), 54);
		for (const QDomElement& result : acceptedResults)
		{
			QCOMPARE(result.attributes().count(), 2);
			QVERIFY(result.hasAttribute("name"));
			QVERIFY(result.hasAttribute("value"));
			QVERIFY(!result.attribute("name").isEmpty());
			QCOMPARE(result.childNodes().count(), 0);
		}
		QStringList expectedIds = idsBefore;
		expectedIds << "accepted";
		QCOMPARE(storedIds(song->aiData()), expectedIds);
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

	// The <aidata> of the result tests: one record whose direct <result> children
	// stand before, between and after its other children - among them one with no
	// name attribute, one with an empty name, one with no "value" attribute, one
	// with an explicitly empty value and two pairs sharing a name in the opposite
	// order - a <result> nested in <params> and one in a decoy <job>, neither of
	// which is a result, and one record with no <result> child at all.
	static QString resultAiDataXml()
	{
		return "<aidata version=\"1\">"
			"<job id=\"messy\" kind=\"key-detect\" created=\"2026-01-02T03:04:05Z\">"
				"<result name=\"aaa-before\" value=\"first\"/>"
				"<out file=\"notes/a.mid\"/>"
				"<result name=\"mid\" value=\"between the outs\"/>"
				"<result name=\"mode\" value=\"ionian\"/>"
				"<params tempo=\"120\"><result name=\"nested\" value=\"not a result\"/></params>"
				"<result value=\"no name at all\"/>"
				"<result name=\"\" value=\"an empty name\"/>"
				"<result name=\"key\"/>"
				"<out file=\"notes/b.mid\"/>"
				"<result name=\"key\" value=\"A minor\"/>"
				"<result name=\"mode\"/>"
				"<result name=\"empty value\" value=\"\"/>"
				"<unknown tag=\"keep\"/>"
				"<result name=\"zzz-after\" value=\"last\"/>"
				"<job id=\"in_job\" kind=\"decoy\" created=\"2020-01-01T00:00:00Z\">"
					"<result name=\"inside_a_decoy\" value=\"no\"/>"
				"</job>"
			"</job>"
			"<job id=\"plain\" kind=\"stem-split\" created=\"2026-01-03T00:00:00Z\">"
				"<out file=\"stems/bass.wav\"/>"
			"</job>"
			"</aidata>";
	}

	// What the messy record must read as: the last child of every repeated name,
	// no entry for the nameless ones and none for the nested ones.
	static QMap<QString, QString> messyResults()
	{
		QMap<QString, QString> results;
		results.insert("aaa-before", "first");
		results.insert("empty value", "");
		results.insert("key", "A minor");
		results.insert("mid", "between the outs");
		results.insert("mode", "");
		results.insert("zzz-after", "last");
		return results;
	}

	// An empty map under a name - QMap<QString, QString>() written straight
	// inside a QCOMPARE does not compile, its template comma is read as a macro
	// argument separator.
	static QMap<QString, QString> messyResultsEmpty()
	{
		return QMap<QString, QString>();
	}

	// A full record - two output files - plus four results inserted in a
	// scrambled order; QMap orders them "Beta", "alpha", "bpm", "zeta".
	static AiJobRecord fourResultsRecord(const QString& id)
	{
		AiJobRecord record = fullRecord(id);
		record.results.insert("zeta", "9");
		record.results.insert("bpm", "");
		record.results.insert("alpha", "A minor");
		record.results.insert("Beta", "one & two");
		return record;
	}

	// Names and values that must come back exactly as given: a name of one
	// single space, one with the characters XML needs to escape, one with a
	// non-ASCII letter, and a value that is empty.
	static AiJobRecord verbatimResultsRecord(const QString& id)
	{
		AiJobRecord record = minimalRecord(id);
		record.results.insert(" ", "a single space as a name");
		record.results.insert("a&b<c\"d", "x & y < z \" q");
		record.results.insert("key", "A minor");
		record.results.insert(verbatimNameWithAccent(), verbatimValueWithAccent());
		return record;
	}

	static QStringList verbatimResultsNames()
	{
		return QStringList() << " " << "a&b<c\"d" << "key" << verbatimNameWithAccent();
	}

	static QStringList verbatimResultsValues()
	{
		return QStringList() << "a single space as a name" << "x & y < z \" q"
			<< "A minor" << verbatimValueWithAccent();
	}

	// "t" + U+00E9 + "st" and "tr" + U+00E9 + "s", written with QChar so that the
	// test means the same characters whatever the encoding of this file is.
	static QString verbatimNameWithAccent()
	{
		return QString("t") + QChar(0x00e9) + QString("st");
	}

	static QString verbatimValueWithAccent()
	{
		return QString("tr") + QChar(0x00e9) + QString("s");
	}

	// The direct <result> children of `element`, in document order.
	static QList<QDomElement> resultElements(const QDomElement& element)
	{
		QList<QDomElement> elements;
		for (QDomElement result = element.firstChildElement("result"); !result.isNull();
			result = result.nextSiblingElement("result"))
		{
			elements << result;
		}
		return elements;
	}

	// Every <result> element below `element`, however deep - the direct children
	// plus the ones this package never reads.
	static int resultElementCount(const QDomElement& element)
	{
		int count = 0;
		for (QDomElement child = element.firstChildElement(); !child.isNull();
			child = child.nextSiblingElement())
		{
			if (child.tagName() == QLatin1String("result"))
			{
				++count;
			}
			count += resultElementCount(child);
		}
		return count;
	}

	// The tag names of the element children of `element`, in document order.
	static QStringList childTags(const QDomElement& element)
	{
		QStringList tags;
		for (QDomElement child = element.firstChildElement(); !child.isNull();
			child = child.nextSiblingElement())
		{
			tags << child.tagName();
		}
		return tags;
	}

	// Asserts that `job` holds exactly these <result> children, in this order,
	// each carrying nothing but a "name" and a "value" attribute - a "value" that
	// is written even when it is empty - and no children of its own.
	static void assertWrittenResults(const QDomElement& job, const QStringList& names,
		const QStringList& values)
	{
		QCOMPARE(names.size(), values.size());
		const QList<QDomElement> elements = resultElements(job);
		QCOMPARE(elements.size(), names.size());
		for (int i = 0; i < elements.size(); ++i)
		{
			const QDomElement& result = elements.at(i);
			QCOMPARE(result.attributes().count(), 2);
			QCOMPARE(result.attribute("name"), names.at(i));
			QVERIFY(result.hasAttribute("value"));
			QCOMPARE(result.attribute("value"), values.at(i));
			QCOMPARE(result.childNodes().count(), 0);
		}
	}

	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(AiJobRecordsTest)

#include "AiJobRecordsTest.moc"
