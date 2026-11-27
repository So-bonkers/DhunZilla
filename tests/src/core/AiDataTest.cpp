/*
 * AiDataTest.cpp - unit tests for the <aidata> element lmms::Song keeps
 *                  verbatim through load and save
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

#include <QDomDocument>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include "ConfigManager.h"
#include "Engine.h"
#include "Song.h"

class AiDataTest : public QObject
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

	// A project with an <aidata> element (attributes, nested elements, an
	// &amp; entity, a CDATA section and a comment) loaded and saved through
	// the song model must have an equal <aidata> as the last child of
	// <song> - up to attribute order.
	void testLoadSaveKeepsAiData()
	{
		using namespace lmms;

		const QString in = writeProject("with_aidata.mmp", aiDataXml(), QString());
		QVERIFY(!in.isEmpty());
		Engine::getSong()->loadProject(in);

		const QDomElement kept = Engine::getSong()->aiData();
		QVERIFY(!kept.isNull());
		QVERIFY(nodesEqual(parseAiData(aiDataXml()), kept));

		const QString out = m_dir.filePath("with_aidata_out.mmp");
		QVERIFY(Engine::getSong()->saveProjectFile(out));

		const QDomElement saved = lastSongChild(parseProject(out));
		QCOMPARE(saved.tagName(), QString("aidata"));
		QVERIFY(nodesEqual(parseAiData(aiDataXml()), saved));
		// written exactly once
		QCOMPARE(parseProject(out).elementsByTagName("aidata").count(), 1);
	}

	// Only the FIRST <aidata> that is a direct child of <song> is kept;
	// later ones are ignored. An <aidata> deeper in the project or outside
	// <song> is ignored entirely.
	void testOnlyFirstDirectAiDataKept()
	{
		using namespace lmms;

		// two more <aidata> as later direct children of <song>, plus a
		// nested one inside <trackcontainer> and one outside <song>
		const QString in = writeProject("two_aidata.mmp", aiDataXml(),
			"<aidata first=\"no\"/><aidata second=\"no\"/>", true);
		QVERIFY(!in.isEmpty());
		Engine::getSong()->loadProject(in);

		const QDomElement kept = Engine::getSong()->aiData();
		QVERIFY(!kept.isNull());
		QVERIFY(kept.hasAttribute("note"));
		QVERIFY(!kept.hasAttribute("first"));
		QVERIFY(!kept.hasAttribute("second"));

		const QString out = m_dir.filePath("two_aidata_out.mmp");
		QVERIFY(Engine::getSong()->saveProjectFile(out));
		const QDomDocument saved = parseProject(out);
		// neither the later siblings nor the nested/external ones survived
		QCOMPARE(saved.elementsByTagName("aidata").count(), 1);
	}

	// Loading a project without <aidata> after one with it leaves none, and
	// the next save writes none.
	void testLoadWithoutAiDataClears()
	{
		using namespace lmms;

		const QString in = writeProject("with_aidata2.mmp", aiDataXml(), QString());
		QVERIFY(!in.isEmpty());
		Engine::getSong()->loadProject(in);
		QVERIFY(!Engine::getSong()->aiData().isNull());

		const QString plain = writeProject("no_aidata.mmp", QString(), QString());
		QVERIFY(!plain.isEmpty());
		Engine::getSong()->loadProject(plain);
		QVERIFY(Engine::getSong()->aiData().isNull());

		const QString out = m_dir.filePath("no_aidata_out.mmp");
		QVERIFY(Engine::getSong()->saveProjectFile(out));
		QCOMPARE(parseProject(out).elementsByTagName("aidata").count(), 0);
	}

	// setAiData rejects another tag (returns false, data unchanged), a null
	// element clears, and neither touches the modified flag.
	void testSetAiData()
	{
		using namespace lmms;

		const QString in = writeProject("set_aidata.mmp", aiDataXml(), QString());
		QVERIFY(!in.isEmpty());
		Engine::getSong()->loadProject(in);

		const bool modifiedBefore = Engine::getSong()->isModified();

		QDomDocument other;
		QDomElement wrongTag = other.createElement("notaidata");
		wrongTag.setAttribute("x", "1");
		QVERIFY(!Engine::getSong()->setAiData(wrongTag));
		// previous data unchanged
		QVERIFY(nodesEqual(parseAiData(aiDataXml()), Engine::getSong()->aiData()));

		QVERIFY(Engine::getSong()->setAiData(QDomElement()));
		QVERIFY(Engine::getSong()->aiData().isNull());

		QCOMPARE(Engine::getSong()->isModified(), modifiedBefore);
	}

	// aiData() returns a deep copy: changing the returned element never
	// changes the song's data.
	void testAiDataIsCopy()
	{
		using namespace lmms;

		const QString in = writeProject("copy_aidata.mmp", aiDataXml(), QString());
		QVERIFY(!in.isEmpty());
		Engine::getSong()->loadProject(in);

		QDomElement copy = Engine::getSong()->aiData();
		copy.setAttribute("injected", "yes");
		if (copy.firstChildElement().isNull())
		{
			QFAIL("expected child elements");
		}
		copy.removeChild(copy.firstChildElement());

		QVERIFY(!Engine::getSong()->aiData().hasAttribute("injected"));
		QVERIFY(nodesEqual(parseAiData(aiDataXml()), Engine::getSong()->aiData()));
	}

	// Saving twice writes the same <aidata> twice and leaves aiData()
	// unchanged; read-modify-write via aiData() + setAiData() keeps the old
	// children, adds the change, and the next save has it.
	void testSaveTwiceAndReadModifyWrite()
	{
		using namespace lmms;

		const QString in = writeProject("twice_aidata.mmp", aiDataXml(), QString());
		QVERIFY(!in.isEmpty());
		Engine::getSong()->loadProject(in);

		const QString out1 = m_dir.filePath("twice_out1.mmp");
		const QString out2 = m_dir.filePath("twice_out2.mmp");
		QVERIFY(Engine::getSong()->saveProjectFile(out1));
		QVERIFY(Engine::getSong()->saveProjectFile(out2));

		const QDomElement saved1 = lastSongChild(parseProject(out1));
		const QDomElement saved2 = lastSongChild(parseProject(out2));
		QCOMPARE(saved1.tagName(), QString("aidata"));
		QCOMPARE(saved2.tagName(), QString("aidata"));
		QVERIFY(nodesEqual(saved1, saved2));
		// saving did not consume the stored node
		QVERIFY(nodesEqual(parseAiData(aiDataXml()), Engine::getSong()->aiData()));

		// read-modify-write
		QDomElement edited = Engine::getSong()->aiData();
		edited.setAttribute("edited", "yes");
		QVERIFY(Engine::getSong()->setAiData(edited));

		const QString out3 = m_dir.filePath("twice_out3.mmp");
		QVERIFY(Engine::getSong()->saveProjectFile(out3));
		const QDomElement saved3 = lastSongChild(parseProject(out3));
		QCOMPARE(saved3.tagName(), QString("aidata"));
		QCOMPARE(saved3.attribute("edited"), QString("yes"));
		// the old children are still there
		QCOMPARE(saved3.firstChildElement("stem").attribute("name"), QString("drums"));
	}

private:
	// The <aidata> used throughout the tests: attributes, a nested element
	// with attributes and text, a &amp; entity, a CDATA section and a
	// comment.
	static QString aiDataXml()
	{
		return "<aidata version=\"1\" note=\"drums &amp; bass\">"
			"<stem name=\"drums\" path=\"stems/drums.wav\"><peak>0.98</peak></stem>"
			"<stem name=\"bass\"/>"
			"<![CDATA[raw <markup> & \"quotes\" here]]></aidata>";
	}

	// Saves the empty project template into the temporary dir, then inserts
	// `aidata` (and, after it, `extraAidata`) as direct children of <song>.
	// With `withDecoys` it also inserts an <aidata> as the first child of
	// <trackcontainer> (deeper than <song>) and one as a sibling of <song>
	// under <lmms-project> (outside <song>). Returns the file path.
	QString writeProject(const QString& fileName, const QString& aidata,
		const QString& extraAidata = QString(), bool withDecoys = false)
	{
		using namespace lmms;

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

		QString xml = readFile(path);
		const int songTag = xml.indexOf("<song");
		const int closing = xml.indexOf("</song>");
		const int trackContainer = withDecoys ? xml.indexOf("<trackcontainer") : 0;
		if (songTag < 0 || closing < 0 || trackContainer < 0)
		{
			return {};
		}
		const int trackContainerEnd = withDecoys ? xml.indexOf('>', trackContainer) : -1;
		if (withDecoys && trackContainerEnd < 0)
		{
			return {};
		}

		// insert back to front so earlier positions stay valid
		xml.insert(closing, aidata + extraAidata);
		if (withDecoys)
		{
			// the empty template's <trackcontainer/> is self-closing, so it
			// has to be opened for the decoy to end up inside it
			if (xml[trackContainerEnd - 1] == '/')
			{
				xml.replace(trackContainerEnd - 1, 2,
					"><aidata deep=\"yes\"/></trackcontainer>");
			}
			else
			{
				xml.insert(trackContainerEnd + 1, "<aidata deep=\"yes\"/>");
			}
			xml.insert(songTag, "<aidata outside=\"yes\"/>");
		}

		if (!writeFile(path, xml))
		{
			return {};
		}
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
		return doc;
	}

	// The <song> element of a parsed project document.
	static QDomElement songElement(const QDomDocument& doc)
	{
		return doc.documentElement().firstChildElement("song");
	}

	static QDomElement lastSongChild(const QDomDocument& doc)
	{
		return songElement(doc).lastChildElement();
	}

	// The <aidata> root of an aidata XML string, parsed on its own.
	static QDomElement parseAiData(const QString& xml)
	{
		QDomDocument doc;
		doc.setContent(xml);
		return doc.documentElement();
	}

	// Deep, order-insensitive (attributes) comparison of two DOM nodes,
	// distinguishing CDATA sections from plain text and keeping comments.
	static bool nodesEqual(const QDomNode& a, const QDomNode& b)
	{
		if (a.isNull() != b.isNull())
		{
			return false;
		}
		if (a.isNull())
		{
			return true;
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
		const QDomElement ea = a.toElement();
		const QDomElement eb = b.toElement();
		if (ea.tagName() != eb.tagName())
		{
			return false;
		}
		QMap<QString, QString> attrsA;
		QMap<QString, QString> attrsB;
		for (int i = 0; i < ea.attributes().count(); ++i)
		{
			const QDomAttr attr = ea.attributes().item(i).toAttr();
			attrsA.insert(attr.name(), attr.value());
		}
		for (int i = 0; i < eb.attributes().count(); ++i)
		{
			const QDomAttr attr = eb.attributes().item(i).toAttr();
			attrsB.insert(attr.name(), attr.value());
		}
		if (attrsA != attrsB)
		{
			return false;
		}
		QDomNode childA = ea.firstChild();
		QDomNode childB = eb.firstChild();
		while (!childA.isNull() || !childB.isNull())
		{
			if (!nodesEqual(childA, childB))
			{
				return false;
			}
			childA = childA.nextSibling();
			childB = childB.nextSibling();
		}
		return true;
	}

	static QString readFile(const QString& path)
	{
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
		{
			return {};
		}
		return QString::fromUtf8(file.readAll());
	}

	static bool writeFile(const QString& path, const QString& content)
	{
		QFile file(path);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
		{
			return false;
		}
		file.write(content.toUtf8());
		return true;
	}

	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(AiDataTest)

#include "AiDataTest.moc"
