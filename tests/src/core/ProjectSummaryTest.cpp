/*
 * ProjectSummaryTest.cpp - unit tests for lmms::projectSummary(), the session
 *                          (tempo, tracks with clips, mixer) of a song as one
 *                          JSON object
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

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include "Engine.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "ProjectSummary.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

class ProjectSummaryTest : public QObject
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

	// No song, no object.
	void testNullSongGivesEmptyObject()
	{
		using namespace lmms;
		QCOMPARE(projectSummary(nullptr), QJsonObject());
	}

	// A project without any track still gives tracks, and inside the tracks
	// clips, and inside the channels sends, as arrays - never a missing key.
	// A fresh mixer has exactly one channel: index 0, "Master", volume 1.
	void testEmptyProjectStillGivesArrays()
	{
		using namespace lmms;

		loadProjectFile(writeProject("empty.mmp", emptyProjectXml()));

		const QJsonObject summary = projectSummary(Engine::getSong());

		// exactly these top-level keys
		QCOMPARE(keyNames(summary),
			QStringList({"length", "mixerChannels", "tempo", "timeSignature", "tracks"}));

		QCOMPARE(summary["tempo"].toInt(), 120);
		const QJsonObject timeSignature = summary["timeSignature"].toObject();
		QCOMPARE(timeSignature.keys().size(), 2);
		QCOMPARE(timeSignature["numerator"].toInt(), 4);
		QCOMPARE(timeSignature["denominator"].toInt(), 4);
		QCOMPARE(summary["length"].toInt(), 0);
		QVERIFY(summary.contains("tracks"));
		QCOMPARE(summary["tracks"].toArray().size(), 0);

		const QJsonArray channels = summary["mixerChannels"].toArray();
		QCOMPARE(channels.size(), 1);
		const QJsonObject master = channels.at(0).toObject();
		QCOMPARE(keyNames(master),
			QStringList({"index", "muted", "name", "sends", "solo", "volume"}));
		QCOMPARE(master["index"].toInt(), 0);
		QCOMPARE(master["name"].toString(), QString("Master"));
		QCOMPARE(master["volume"].toDouble(), 1.0);
		QCOMPARE(master["muted"].toBool(), false);
		QCOMPARE(master["solo"].toBool(), false);
		QCOMPARE(master["sends"].toArray().size(), 0);
	}

	// The whole shape: track order and type words, mute/solo, mixer channels
	// (-1 for the pattern track, which has no mixer-channel model of its own),
	// clips sorted by position with ties in the order the track lists them,
	// sampleFile only on sample clips, and the channels in index order with
	// their sends sorted by target.
	void testSummaryOfLoadedProject()
	{
		using namespace lmms;

		loadProjectFile(writeProject("session.mmp", sessionProjectXml()));

		// nothing in the engine reacts to a soloed mixer channel outside the
		// GUI, so soloing one here only changes the value that is read back
		Engine::mixer()->mixerChannel(2)->m_soloModel.setValue(true);

		const QJsonObject summary = projectSummary(Engine::getSong());

		QCOMPARE(summary["tempo"].toInt(), 132);
		const QJsonObject timeSignature = summary["timeSignature"].toObject();
		QCOMPARE(timeSignature["numerator"].toInt(), 5);
		QCOMPARE(timeSignature["denominator"].toInt(), 4);
		// 5/4 means 240 ticks per bar; the clip furthest to the right is the
		// pattern track's at 720 + 240 = 960 ticks, so 4 whole bars
		QCOMPARE(summary["length"].toInt(), 4);

		// ------------------------------------------------------------- tracks
		const QJsonArray tracks = summary["tracks"].toArray();

		// the tracks come in the order of Song::tracks(), the project file's
		// order, whatever their clips look like
		QStringList trackNames;
		for (const auto& value : tracks)
		{
			trackNames << value.toObject()["name"].toString();
		}
		QCOMPARE(trackNames, QStringList(
			{"Synth lead", "Pattern loop", "Drum breaks", "Tempo ramp"}));
		QCOMPARE(tracks.size(), 4);

		// ------------------------------------------------------------ track 1
		const QJsonObject instrumentTrack = tracks.at(0).toObject();
		// exactly these keys for a track
		QCOMPARE(keyNames(instrumentTrack), QStringList(
			{"clipCount", "clips", "mixerChannel", "muted", "name", "solo", "type"}));
		QCOMPARE(instrumentTrack["type"].toString(), QString("instrument"));
		QCOMPARE(instrumentTrack["muted"].toBool(), false);
		QCOMPARE(instrumentTrack["solo"].toBool(), false);
		QCOMPARE(instrumentTrack["mixerChannel"].toInt(), 2);
		QCOMPARE(instrumentTrack["clipCount"].toInt(), 3);
		// the file lists them at 480, 0, 240
		QCOMPARE(clipShapes(instrumentTrack["clips"].toArray()),
			QStringList({"0:480", "240:240", "480:240"}));
		// a clip of an instrument track is no sample clip, so no sampleFile
		for (const auto& value : instrumentTrack["clips"].toArray())
		{
			QCOMPARE(keyNames(value.toObject()), QStringList({"length", "position"}));
		}

		// ------------------------------------------------------------ track 2
		const QJsonObject patternTrack = tracks.at(1).toObject();
		QCOMPARE(patternTrack["type"].toString(), QString("pattern"));
		QCOMPARE(patternTrack["muted"].toBool(), true);
		QCOMPARE(patternTrack["solo"].toBool(), false);
		// a pattern track plays instruments but is not an InstrumentTrack, so
		// it has no mixer-channel model
		QCOMPARE(patternTrack["mixerChannel"].toInt(), -1);
		// the 53 clips the file lists, and the summary reports exactly what
		// Track::getClips() gives - nothing filtered, nothing added
		QCOMPARE(patternTrack["clipCount"].toInt(), 53);
		QCOMPARE(patternTrack["clips"].toArray().size(),
			patternTrack["clipCount"].toInt());
		QCOMPARE(patternTrack["clipCount"].toInt(),
			int(Engine::getSong()->tracks().at(1)->getClips().size()));
		// sorted by position only: at position 240 the file lists the lengths
		// 149 down to 100, and they have to stay in exactly that order
		QStringList expectedPatternClips{"0:192"};
		for (int length = 149; length >= 100; --length)
		{
			expectedPatternClips << QString("240:%1").arg(length);
		}
		expectedPatternClips << "480:96" << "720:240";
		const QStringList actualPatternClips = clipShapes(patternTrack["clips"].toArray());
		QCOMPARE(actualPatternClips.size(), expectedPatternClips.size());
		for (int i = 0; i < expectedPatternClips.size(); ++i)
		{
			QCOMPARE(actualPatternClips.at(i), expectedPatternClips.at(i));
		}
		for (const auto& value : patternTrack["clips"].toArray())
		{
			QCOMPARE(keyNames(value.toObject()), QStringList({"length", "position"}));
		}

		// ------------------------------------------------------------ track 3
		const QJsonObject sampleTrack = tracks.at(2).toObject();
		QCOMPARE(sampleTrack["type"].toString(), QString("sample"));
		QCOMPARE(sampleTrack["muted"].toBool(), false);
		QCOMPARE(sampleTrack["solo"].toBool(), true);
		QCOMPARE(sampleTrack["mixerChannel"].toInt(), 1);
		QCOMPARE(sampleTrack["clipCount"].toInt(), 2);
		QCOMPARE(clipShapes(sampleTrack["clips"].toArray()),
			QStringList({"0:96", "480:192"}));
		const QJsonArray sampleClips = sampleTrack["clips"].toArray();
		// a sample that cannot be found keeps its empty sample file
		QCOMPARE(sampleClips.at(0).toObject()["sampleFile"].toString(), QString());
		QCOMPARE(sampleClips.at(1).toObject()["sampleFile"].toString(),
			QString("factorysample:drums/kick01.ogg"));
		QCOMPARE(keyNames(sampleClips.at(0).toObject()),
			QStringList({"length", "position", "sampleFile"}));
		QCOMPARE(keyNames(sampleClips.at(1).toObject()),
			QStringList({"length", "position", "sampleFile"}));

		// ------------------------------------------------------------ track 4
		const QJsonObject automationTrack = tracks.at(3).toObject();
		QCOMPARE(automationTrack["type"].toString(), QString("automation"));
		QCOMPARE(automationTrack["mixerChannel"].toInt(), -1);
		QCOMPARE(automationTrack["clipCount"].toInt(), 0);
		QCOMPARE(automationTrack["clips"].toArray().size(), 0);

		// ----------------------------------------------------- mixerChannels
		const QJsonArray channels = summary["mixerChannels"].toArray();
		// num="0", num="1", num="2", num="4": the hole at index 3 is a channel
		// like any other, with the name LMMS allocated it
		QCOMPARE(channels.size(), 5);
		const struct
		{
			int index;
			QString name;
			double volume;
			bool muted;
			bool solo;
			QStringList sends;
		} expectedChannels[] = {
			{0, "Master", 1.0, false, false, {}},
			{1, "Drums", 0.5, false, false, {"0:1", "4:0.25"}},
			{2, "Lead", 0.33, true, true, {"0:1"}},
			{3, "Channel 3", 1.0, false, false, {}},
			{4, "Reverb", 0.2, false, false, {"0:0.5"}},
		};
		for (int i = 0; i < 5; ++i)
		{
			const QJsonObject channel = channels.at(i).toObject();
			QCOMPARE(keyNames(channel), QStringList(
				{"index", "muted", "name", "sends", "solo", "volume"}));
			QCOMPARE(channel["index"].toInt(), expectedChannels[i].index);
			QCOMPARE(channel["name"].toString(), expectedChannels[i].name);
			QCOMPARE(channel["volume"].toDouble(), expectedChannels[i].volume);
			QCOMPARE(channel["muted"].toBool(), expectedChannels[i].muted);
			QCOMPARE(channel["solo"].toBool(), expectedChannels[i].solo);
			// the file lists Drums' sends to 4 first and to 0 second
			QCOMPARE(sendShapes(channel["sends"].toArray()), expectedChannels[i].sends);
		}
	}

	// A sample path stays exactly as the project stores it: the shortened
	// "drums/kick01.ogg" of the file comes back as "factorysample:...", and the
	// summary never grows a machine-specific absolute path.
	void testSampleFileStaysExactlyAsStored()
	{
		using namespace lmms;

		loadProjectFile(writeProject("session2.mmp", sessionProjectXml()));

		const QJsonObject summary = projectSummary(Engine::getSong());
		const QJsonArray clips = summary["tracks"].toArray().at(2).toObject()["clips"].toArray();
		QCOMPARE(clips.at(1).toObject()["sampleFile"].toString(),
			QString("factorysample:drums/kick01.ogg"));

		const QString json = QString::fromUtf8(
			QJsonDocument(summary).toJson(QJsonDocument::Compact));
		QVERIFY(json.contains("factorysample:drums/kick01.ogg"));
		QVERIFY2(!json.contains("/home/"), "the summary contains an absolute path");
		QVERIFY2(!json.contains("session2.mmp"), "the summary resolved a project path");
	}

	// Two calls on an unchanged song give the same object, down to the bytes,
	// and change nothing that a summary reads.
	void testRepeatableAndReadOnly()
	{
		using namespace lmms;

		loadProjectFile(writeProject("session3.mmp", sessionProjectXml()));
		Engine::mixer()->mixerChannel(4)->m_soloModel.setValue(true);
		// if the summary cleared the modified flag, this would show
		Engine::getSong()->setModified();
		QCOMPARE(Engine::getSong()->isModified(), true);

		const QStringList stateBefore = engineState();

		const QJsonObject first = projectSummary(Engine::getSong());
		const QJsonObject second = projectSummary(Engine::getSong());

		QCOMPARE(first, second);
		QCOMPARE(QJsonDocument(first).toJson(), QJsonDocument(second).toJson());

		QCOMPARE(Engine::getSong()->isModified(), true);
		QCOMPARE(engineState(), stateBefore);
	}

private:
	// The keys of an object, sorted, so that a key set can be compared as one.
	static QStringList keyNames(const QJsonObject& object)
	{
		QStringList keys = object.keys();
		keys.sort();
		return keys;
	}

	// "position:length" of every clip, in the order the summary lists them.
	static QStringList clipShapes(const QJsonArray& clips)
	{
		QStringList out;
		for (const auto& value : clips)
		{
			const QJsonObject clip = value.toObject();
			out << QString("%1:%2").arg(clip["position"].toInt()).arg(clip["length"].toInt());
		}
		return out;
	}

	// "to:amount" of every send, in the order the summary lists them.
	static QStringList sendShapes(const QJsonArray& sends)
	{
		QStringList out;
		for (const auto& value : sends)
		{
			const QJsonObject send = value.toObject();
			out << QString("%1:%2").arg(send["to"].toInt()).arg(send["amount"].toDouble());
		}
		return out;
	}

	// Everything projectSummary() is allowed to read, as strings: the song's
	// modified flag, length and tempo, every track with its mute/solo, mixer
	// channel and clips (position, length, sample file), and every mixer
	// channel with its name, volume, mute, solo and sends. Reading it before
	// and after a call shows a change in any of them.
	static QStringList engineState()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		QStringList state;
		state << QString("modified=%1").arg(int(song->isModified()));
		state << QString("length=%1").arg(song->length());
		state << QString("tempo=%1").arg(song->getTempo());
		state << QString("numerator=%1").arg(
			song->getTimeSigModel().numeratorModel().value());
		state << QString("denominator=%1").arg(
			song->getTimeSigModel().denominatorModel().value());
		state << QString("tracks=%1").arg(song->tracks().size());

		for (Track* track : song->tracks())
		{
			int mixerChannel = -1;
			if (auto* sampleTrack = dynamic_cast<SampleTrack*>(track))
			{
				mixerChannel = sampleTrack->mixerChannelModel()->value();
			}
			else if (auto* instrumentTrack = dynamic_cast<InstrumentTrack*>(track))
			{
				mixerChannel = instrumentTrack->mixerChannelModel()->value();
			}

			state << QString("track name=%1 type=%2 muted=%3 solo=%4 channel=%5 clips=%6")
				.arg(track->name())
				.arg(static_cast<int>(track->type()))
				.arg(int(track->isMuted()))
				.arg(int(track->isSolo()))
				.arg(mixerChannel)
				.arg(track->getClips().size());

			for (Clip* clip : track->getClips())
			{
				QString entry = QString("  clip pos=%1 len=%2")
					.arg(clip->startPosition().getTicks())
					.arg(clip->length().getTicks());
				if (auto* sampleClip = dynamic_cast<SampleClip*>(clip))
				{
					entry += " sampleFile=" + sampleClip->sampleFile();
				}
				state << entry;
			}
		}

		Mixer* mixer = Engine::mixer();
		state << QString("channels=%1").arg(static_cast<int>(mixer->numChannels()));
		for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
		{
			MixerChannel* channel = mixer->mixerChannel(i);
			state << QString("channel index=%1 name=%2 volume=%3 muted=%4 solo=%5 sends=%6")
				.arg(channel->index())
				.arg(channel->m_name)
				.arg(channel->m_volumeModel.value())
				.arg(int(channel->m_muteModel.value()))
				.arg(int(channel->m_soloModel.value()))
				.arg(static_cast<int>(channel->m_sends.size()));
			for (auto* route : channel->m_sends)
			{
				state << QString("  send from=%1 to=%2 amount=%3")
					.arg(int(route->senderIndex()))
					.arg(int(route->receiverIndex()))
					.arg(route->amount()->value());
			}
		}
		return state;
	}

	static void loadProjectFile(const QString& path)
	{
		using namespace lmms;

		QVERIFY(!path.isEmpty());
		Engine::getSong()->loadProject(path);
	}

	// Writes `xml` into the temporary dir under `fileName` and returns the path.
	QString writeProject(const QString& fileName, const QString& xml)
	{
		if (!m_dir.isValid())
		{
			return {};
		}
		const QString path = m_dir.filePath(fileName);
		QFile file(path);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
		{
			return {};
		}
		file.write(xml.toUtf8());
		return path;
	}

	static QString projectHead()
	{
		return "<?xml version=\"1.0\"?>\n"
			"<!DOCTYPE lmms-project>\n"
			"<lmms-project type=\"song\" version=\"1.0\" creator=\"LMMS\""
			" creatorversion=\"1.3.0\">\n";
	}

	static QString projectTail()
	{
		return "  </song>\n"
			"</lmms-project>\n";
	}

	static QString mixerXml(const QString& channels)
	{
		return "    <mixer visible=\"1\" width=\"561\" height=\"332\" x=\"5\" y=\"310\""
			" maximized=\"0\" minimized=\"0\">\n"
			+ channels +
			"    </mixer>\n";
	}

	// The project of the acceptance run: 5/4 at 132 bpm (240 ticks per bar),
	// five mixer channels with names, sends, a muted one and a hole where
	// num="3" would be, and four tracks - instrument, pattern, sample,
	// automation. The clips of every track are listed out of order on purpose.
	static QString sessionProjectXml()
	{
		// the 50 clips at position 240, lengths 149 down to 100, so that a
		// sort which is not stable visibly reorders them
		QString tiedClips;
		for (int length = 149; length >= 100; --length)
		{
			tiedClips += QString("      <patternclip name=\"tied %1\" pos=\"240\" len=\"%2\""
				" off=\"0\" muted=\"0\" autoresize=\"0\"/>\n").arg(length).arg(length);
		}

		const QString channels =
			"      <mixerchannel num=\"0\" muted=\"0\" volume=\"1\" name=\"Master\" soloed=\"0\">\n"
			"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"      </mixerchannel>\n"
			"      <mixerchannel num=\"1\" muted=\"0\" volume=\"0.5\" name=\"Drums\" soloed=\"0\">\n"
			"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"        <send channel=\"4\" amount=\"0.25\"/>\n"
			"        <send channel=\"0\" amount=\"1\"/>\n"
			"      </mixerchannel>\n"
			"      <mixerchannel num=\"2\" muted=\"1\" volume=\"0.333\" name=\"Lead\" soloed=\"0\">\n"
			"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"        <send channel=\"0\" amount=\"1\"/>\n"
			"      </mixerchannel>\n"
			// no num="3": loading allocates the hole and names it
			"      <mixerchannel num=\"4\" muted=\"0\" volume=\"0.2\" name=\"Reverb\" soloed=\"0\">\n"
			"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"        <send channel=\"0\" amount=\"0.5\"/>\n"
			"      </mixerchannel>\n";

		const QString tracks =
			"    <trackcontainer visible=\"1\" width=\"600\" height=\"300\" type=\"song\""
			" x=\"6\" y=\"5\" maximized=\"0\" minimized=\"0\">\n"
			"      <track muted=\"0\" name=\"Synth lead\" solo=\"0\" type=\"0\""
			" mutedBeforeSolo=\"0\">\n"
			"        <instrumenttrack pitch=\"0\" mixch=\"2\" basenote=\"57\""
			" usemasterpitch=\"1\" pitchrange=\"1\" vol=\"100\" pan=\"0\"/>\n"
			"        <midiclip name=\"C\" pos=\"480\" len=\"240\" steps=\"16\" muted=\"0\""
			" autoresize=\"0\" off=\"0\"/>\n"
			"        <midiclip name=\"A\" pos=\"0\" len=\"480\" steps=\"16\" muted=\"0\""
			" autoresize=\"0\" off=\"0\"/>\n"
			"        <midiclip name=\"B\" pos=\"240\" len=\"240\" steps=\"16\" muted=\"0\""
			" autoresize=\"0\" off=\"0\"/>\n"
			"      </track>\n"
			"      <track muted=\"1\" name=\"Pattern loop\" solo=\"0\" type=\"1\""
			" mutedBeforeSolo=\"0\">\n"
			"        <patterntrack/>\n"
			"        <patternclip name=\"late\" pos=\"720\" len=\"240\" off=\"0\" muted=\"0\""
			" autoresize=\"0\"/>\n"
			"        <patternclip name=\"first\" pos=\"0\" len=\"192\" off=\"0\" muted=\"0\""
			" autoresize=\"0\"/>\n"
			+ tiedClips +
			"        <patternclip name=\"middle\" pos=\"480\" len=\"96\" off=\"0\" muted=\"0\""
			" autoresize=\"0\"/>\n"
			"      </track>\n"
			"      <track muted=\"0\" name=\"Drum breaks\" solo=\"1\" type=\"2\""
			" mutedBeforeSolo=\"0\">\n"
			"        <sampletrack vol=\"1\" pan=\"0\" mixch=\"1\"/>\n"
			// as the shortened form a project really stores it
			"        <sampleclip src=\"drums/kick01.ogg\" name=\"kick\" pos=\"480\" len=\"192\""
			" muted=\"0\" off=\"0\" autoresize=\"0\" sample_rate=\"44100\"/>\n"
			"        <sampleclip src=\"drums/definitely_not_there.ogg\" name=\"missing\""
			" pos=\"0\" len=\"96\" muted=\"0\" off=\"0\" autoresize=\"0\""
			" sample_rate=\"44100\"/>\n"
			"      </track>\n"
			// Track::Type::Automation is 5 - 3 would be Event, which can never
			// be created and so never reaches a summary
			"      <track muted=\"0\" name=\"Tempo ramp\" solo=\"0\" type=\"5\""
			" mutedBeforeSolo=\"0\">\n"
			"        <automationtrack/>\n"
			"      </track>\n"
			"    </trackcontainer>\n";

		return projectHead()
			+ "  <head timesig_denominator=\"4\" bpm=\"132\" masterpitch=\"0\""
			" mastervol=\"100\" timesig_numerator=\"5\"/>\n"
			+ "  <song>\n"
			+ tracks
			+ mixerXml(channels)
			+ "    <controllers/>\n"
			+ projectTail();
	}

	// A project with an empty song track container and a mixer with only
	// master.
	static QString emptyProjectXml()
	{
		const QString channels =
			"      <mixerchannel num=\"0\" muted=\"0\" volume=\"1\" name=\"Master\" soloed=\"0\">\n"
			"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"      </mixerchannel>\n";

		return projectHead()
			+ "  <head timesig_denominator=\"4\" bpm=\"120\" masterpitch=\"0\""
			" mastervol=\"100\" timesig_numerator=\"4\"/>\n"
			+ "  <song>\n"
			+ "    <trackcontainer visible=\"1\" width=\"600\" height=\"300\" type=\"song\""
			" x=\"6\" y=\"5\" maximized=\"0\" minimized=\"0\"/>\n"
			+ mixerXml(channels)
			+ "    <controllers/>\n"
			+ projectTail();
	}

	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(ProjectSummaryTest)

#include "ProjectSummaryTest.moc"
