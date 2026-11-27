/*
 * SongLoadTest.cpp - unit tests for lmms::Song::loadProject()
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include "ConfigManager.h"
#include "Engine.h"
#include "SampleTrack.h"
#include "Song.h"
#include "Track.h"

class SongLoadTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		using namespace lmms;
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	// A <trackcontainer> with comments and non-blank text before, between and
	// after its <track> elements must load (no hang) with exactly its tracks.
	void testLoadProjectWithCommentAndTextInTrackContainer()
	{
		using namespace lmms;

		const QString fileName = writeEditedProject(false);
		QVERIFY(!fileName.isEmpty());
		Engine::getSong()->loadProject(fileName);

		const auto& tracks = Engine::getSong()->tracks();
		QCOMPARE(int(tracks.size()), 2);
		if (tracks.size() == 2)
		{
			QCOMPARE(static_cast<int>(tracks[0]->type()), static_cast<int>(Track::Type::Sample));
			QCOMPARE(static_cast<int>(tracks[1]->type()), static_cast<int>(Track::Type::Sample));
			QCOMPARE(tracks[0]->name(), QString("First track"));
			QCOMPARE(tracks[1]->name(), QString("Second track"));
		}
	}

	// An unknown element among the tracks must not hang the counting loop
	// either; the real tracks load in order. What TrackContainer makes of the
	// unknown element itself is out of scope, so only the sample tracks are
	// checked here.
	void testLoadProjectWithUnknownElementInTrackContainer()
	{
		using namespace lmms;

		const QString fileName = writeEditedProject(true);
		QVERIFY(!fileName.isEmpty());
		Engine::getSong()->loadProject(fileName);

		QStringList sampleTrackNames;
		for (const auto& track : Engine::getSong()->tracks())
		{
			if (track->type() == Track::Type::Sample)
			{
				sampleTrackNames << track->name();
			}
		}
		QCOMPARE(sampleTrackNames, QStringList({"First track", "Second track"}));
	}

private:
	// Saves a project with two sample tracks (onto the empty project
	// template), then hand-edits comments, text and (optionally) an unknown
	// element into its <trackcontainer>, before, between and after the two
	// <track> elements. Returns the path of the edited file.
	QString writeEditedProject(bool withUnknownElement)
	{
		using namespace lmms;

		if (!m_dir.isValid())
		{
			return {};
		}

		// the default template of createNewProject() already contains tracks,
		// so start from the empty one
		Engine::getSong()->createNewProjectFromTemplate(
			ConfigManager::inst()->factoryProjectsDir() + "templates/Empty.mpt");
		auto trackA = new SampleTrack(Engine::getSong());
		trackA->setName("First track");
		auto trackB = new SampleTrack(Engine::getSong());
		trackB->setName("Second track");

		const QString edited = m_dir.filePath(
			withUnknownElement ? "edited_unknown.mmp" : "edited.mmp");
		if (!Engine::getSong()->saveProjectFile(edited))
		{
			return {};
		}

		QString xml;
		{
			QFile file(edited);
			if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
			{
				return {};
			}
			xml = QString::fromUtf8(file.readAll());
		}

		// positions of the container's opening tag, the second <track>
		// element and the container's closing tag
		const int trackContainer = xml.indexOf("<trackcontainer");
		const int secondTrack = [&xml] {
			int pos = -1;
			for (int i = 0; i < 2; ++i)
			{
				pos = xml.indexOf("<track ", pos + 1);
			}
			return pos;
		}();
		const int closing = xml.indexOf("</trackcontainer>");
		if (trackContainer < 0 || secondTrack < 0 || closing < 0)
		{
			return {};
		}
		const int openTagEnd = xml.indexOf('>', trackContainer);
		if (openTagEnd < 0 || openTagEnd > secondTrack)
		{
			return {};
		}

		// insert back to front so earlier positions stay valid
		QString out = xml;
		out.insert(closing, "<!-- comment after --> text after ");
		const QString betweenGarbage = withUnknownElement
			? QStringLiteral("<unknownwidget foo=\"bar\"/><!-- comment between --> text between ")
			: QStringLiteral("<!-- comment between --> text between ");
		out.insert(secondTrack, betweenGarbage);
		out.insert(openTagEnd + 1, "<!-- comment before --> text before ");

		QFile file(edited);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
		{
			return {};
		}
		file.write(out.toUtf8());
		return edited;
	}

	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(SongLoadTest)

#include "SongLoadTest.moc"
