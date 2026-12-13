/*
 * CopilotContextTest.cpp - unit tests for lmms::estimateCopilotTokens and
 *                          lmms::copilotContextJson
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

#include <QtTest>

#include <memory>

#include <QDomDocument>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>

#include "AutomatableModel.h"
#include "ComboBoxModel.h"
#include "CopilotContext.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "Model.h"
#include "ProjectSummary.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "Song.h"
#include "Track.h"

namespace {

using namespace lmms;

// A control set holding one model of every kind a parameter can be, plus a
// child that is no automatable model at all and an automatable model one level
// too deep - so no plugin binary has to be found from this test binary. The
// JSON fixtures and the project XML below are ordinary escaped C++ strings:
// raw string literals in a QtTest file break moc 5.15 (see the same note in
// AiSidecarClientTest.cpp).
class TestControls : public EffectControls
{
public:
	explicit TestControls(Effect* effect) :
		EffectControls(effect),
		m_float(0.1234567f, 0.0f, 10.0f, 0.001f, this, "Volume"),
		m_bool(true, this, "On"),
		m_int(42, 0, 100, this, "Count"),
		m_combo(this, "Shape"),
		m_plain(this, "Not a model"),
		m_deepParent(this, "Deep parent"),
		m_deepChild(0.5f, 0.0f, 1.0f, 0.1f, &m_deepParent, "Grandchild")
	{
		m_combo.addItem("round");
		m_combo.addItem("square");
		m_combo.setValue(1);
	}

	int controlCount() override { return 4; }

	gui::EffectControlDialog* createView() override { return nullptr; }

	void saveSettings(QDomDocument&, QDomElement&) override {}

	void loadSettings(const QDomElement&) override {}

	QString nodeName() const override { return "testcontrols"; }

private:
	FloatModel m_float;
	BoolModel m_bool;
	IntModel m_int;
	ComboBoxModel m_combo;
	// a child of the controls that is no automatable model at all
	Model m_plain;
	// and an automatable model that is only a grandchild of them, the way
	// LADSPA effects keep their models - v0 does not list those
	Model m_deepParent;
	FloatModel m_deepChild;
};

// The controls of an effect whose only parameter is a combo that has no
// options at all.
class EmptyComboControls : public EffectControls
{
public:
	explicit EmptyComboControls(Effect* effect) :
		EffectControls(effect),
		m_combo(this, "Shape")
	{
	}

	int controlCount() override { return 1; }

	gui::EffectControlDialog* createView() override { return nullptr; }

	void saveSettings(QDomDocument&, QDomElement&) override {}

	void loadSettings(const QDomElement&) override {}

	QString nodeName() const override { return "emptycombocontrols"; }

private:
	ComboBoxModel m_combo;
};

// An effect with controls, the kind the copilot context reads. Its controls are
// handed in after it, because they take the effect as their parent.
class TestEffect : public Effect
{
public:
	explicit TestEffect(const QString& name) :
		Effect(nullptr, nullptr, nullptr)
	{
		setDisplayName(name);
	}

	//! Hands the effect the controls that were built with it as their parent.
	void takeControls(std::unique_ptr<EffectControls> controls)
	{
		m_controls = std::move(controls);
	}

	EffectControls* controls() override { return m_controls.get(); }

	ProcessStatus processImpl(SampleFrame*, const f_cnt_t) override
	{
		return ProcessStatus::Sleep;
	}

private:
	std::unique_ptr<EffectControls> m_controls;
};

// Builds one of the test effects with the controls that belong to it.
TestEffect* makeTestEffect(const QString& name, bool emptyCombo)
{
	auto* effect = new TestEffect(name);
	effect->takeControls(emptyCombo
		? std::unique_ptr<EffectControls>(new EmptyComboControls(effect))
		: std::unique_ptr<EffectControls>(new TestControls(effect)));
	return effect;
}

} // namespace

class CopilotContextTest : public QObject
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

	// The byte estimate: UTF-8 bytes divided by 4, rounded up.
	void testEstimateTokens()
	{
		QCOMPARE(estimateCopilotTokens(QByteArray()), 0);
		QCOMPARE(estimateCopilotTokens(QByteArray("a")), 1);
		QCOMPARE(estimateCopilotTokens(QByteArray("abcd")), 1);
		QCOMPARE(estimateCopilotTokens(QByteArray("abcde")), 2);
		// bytes, not characters
		QCOMPARE(estimateCopilotTokens(QString::fromUtf8("\xC3\xA4\xC3\xB6").toUtf8()), 1);
	}

	// No song, no document.
	void testNullSongGivesEmptyObject()
	{
		QCOMPARE(copilotContextJson(nullptr), QByteArray("{}"));
		QCOMPARE(copilotContextJson(nullptr, 1, "anything"), QByteArray("{}"));
	}

	// The top-level keys, the reserved null mix, and nothing cut when
	// everything fits.
	void testTopLevelKeys()
	{
		loadFixtureWithChains();

		const QJsonObject document = documentWith(HugeBudget, QString());

		QCOMPARE(keyNames(document), QStringList({"length", "mix", "mixerChannels",
			"tempo", "timeSignature", "tracks", "truncated"}));
		QVERIFY(document["mix"].isNull());
		QCOMPARE(document["truncated"].toArray().size(), 0);

		// the tempo is the project's own integer tempo straight from the
		// summary, and the summary's own keys stay exactly as they are
		const QJsonObject summary = projectSummary(Engine::getSong());
		QCOMPARE(document["tempo"].toInt(), summary["tempo"].toInt());
		QCOMPARE(document["tempo"].toInt(), 140);
		QCOMPARE(document["timeSignature"].toObject(),
			summary["timeSignature"].toObject());
		QCOMPARE(document["length"].toInt(), summary["length"].toInt());

		// one line, no newline anywhere
		const QByteArray json = copilotContextJson(Engine::getSong(), HugeBudget);
		QVERIFY(!json.contains('\n'));
	}

	// The effect chain shows up on instrument tracks and sample tracks and on
	// every mixer channel - and nowhere else.
	void testChainsOnTheRightTracksAndChannels()
	{
		loadFixtureWithChains();

		const QJsonObject document = documentWith(HugeBudget, QString());
		const QJsonArray tracks = document["tracks"].toArray();
		QCOMPARE(tracks.size(), 4);

		// the fixture's order: instrument, sample, pattern, automation
		QCOMPARE(tracks.at(0).toObject()["type"].toString(), QString("instrument"));
		QCOMPARE(tracks.at(1).toObject()["type"].toString(), QString("sample"));
		QCOMPARE(tracks.at(2).toObject()["type"].toString(), QString("pattern"));
		QCOMPARE(tracks.at(3).toObject()["type"].toString(), QString("automation"));

		QVERIFY(tracks.at(0).toObject().contains("effectChain"));
		QVERIFY(tracks.at(1).toObject().contains("effectChain"));
		QVERIFY(!tracks.at(2).toObject().contains("effectChain"));
		QVERIFY(!tracks.at(3).toObject().contains("effectChain"));

		// a track entry's chain is the chain of the track at the same index
		auto* instrument =
			dynamic_cast<InstrumentTrack*>(Engine::getSong()->tracks()[0]);
		QCOMPARE(chainOf(tracks.at(0).toObject())["effects"].toArray().size(),
			static_cast<int>(instrument->audioBusHandle()->effects()->effects().size()));

		const QJsonArray channels = document["mixerChannels"].toArray();
		QCOMPARE(channels.size(), 3);
		for (int i = 0; i < channels.size(); ++i)
		{
			QVERIFY(channels.at(i).toObject().contains("effectChain"));
			QCOMPARE(channels.at(i).toObject()["index"].toInt(), i);
			QCOMPARE(chainOf(channels.at(i).toObject())["effects"].toArray().size(),
				static_cast<int>(
					Engine::mixer()->mixerChannel(i)->m_fxChain.effects().size()));
		}
	}

	// The chain object and the effect objects: their keys, the chain order and
	// the plugin name a project file holds for a plugin that cannot be loaded.
	void testChainContents()
	{
		loadFixtureWithChains();

		const QJsonObject document = documentWith(HugeBudget, QString());
		const QJsonObject chain = chainOf(tracksOf(document).at(0).toObject());

		QCOMPARE(keyNames(chain), QStringList({"effects", "enabled"}));
		// the project file stores this chain switched off; appendEffect turned
		// it on
		QCOMPARE(chain["enabled"].toBool(), true);

		const QJsonArray effects = chain["effects"].toArray();
		QCOMPARE(effects.size(), 3);
		QStringList names;
		for (const auto& value : effects)
		{
			names << value.toObject()["name"].toString();
		}
		// chain order, which moveDown changed and children() did not
		QCOMPARE(names, QStringList({"NOT FOUND (nosuchplugin)", "test second",
			"test lead"}));

		for (const auto& value : effects)
		{
			QCOMPARE(keyNames(value.toObject()),
				QStringList({"enabled", "name", "parameters"}));
			// the freshly built effects are on, and so is the dummy the file
			// stores with on="1"
			QCOMPARE(value.toObject()["enabled"].toBool(), true);
		}

		// the dummy names the plugin the project file holds and gives no
		// parameters, because its controls have no models
		const QJsonObject dummy = effects.at(0).toObject();
		QCOMPARE(dummy["name"].toString(), QString("NOT FOUND (nosuchplugin)"));
		QCOMPARE(dummy["parameters"].toArray().size(), 0);

		// the sample track's chain was never switched on and holds nothing
		const QJsonObject sampleChain = chainOf(tracksOf(document).at(1).toObject());
		QCOMPARE(sampleChain["enabled"].toBool(), false);
		QCOMPARE(sampleChain["effects"].toArray().size(), 0);

		// master: off and empty, exactly as the project file stores it
		const QJsonObject masterChain =
			chainOf(channelsOf(document).at(0).toObject());
		QCOMPARE(masterChain["enabled"].toBool(), false);
		QCOMPARE(masterChain["effects"].toArray().size(), 0);
	}

	// One parameter per automatable direct child of the controls, in children()
	// order, each with its value by kind - and nothing else.
	void testParameters()
	{
		loadFixtureWithChains();

		const QJsonObject document = documentWith(HugeBudget, QString());
		const QJsonArray effects =
			chainOf(tracksOf(document).at(0).toObject())["effects"].toArray();

		const QJsonArray parameters = effects.at(2).toObject()["parameters"].toArray();
		QCOMPARE(parameters.size(), 4);

		QStringList names;
		for (const auto& value : parameters)
		{
			QCOMPARE(keyNames(value.toObject()), QStringList({"name", "value"}));
			names << value.toObject()["name"].toString();
		}
		// construction order: float, bool, int, combo - the plain Model child
		// and the grandchild model are no parameters
		QCOMPARE(names, QStringList({"Volume", "On", "Count", "Shape"}));

		// the float rounded to 6 decimals exactly as the control catalog does
		// it, the bool as a JSON bool, the int as a JSON integer, the combo as
		// the text of its selected option
		QCOMPARE(parameters.at(0).toObject()["value"].toDouble(), 0.123457);
		QVERIFY(parameters.at(0).toObject()["value"].isDouble());
		QVERIFY(parameters.at(1).toObject()["value"].isBool());
		QCOMPARE(parameters.at(1).toObject()["value"].toBool(), true);
		QVERIFY(parameters.at(2).toObject()["value"].isDouble());
		QCOMPARE(parameters.at(2).toObject()["value"].toInt(), 42);
		QCOMPARE(parameters.at(3).toObject()["value"].toString(), QString("square"));

		// a combo without options has no text to give
		const QJsonArray busEffects =
			chainOf(channelsOf(document).at(1).toObject())["effects"].toArray();
		QCOMPARE(busEffects.size(), 1);
		const QJsonArray busParameters = busEffects.at(0).toObject()["parameters"].toArray();
		QCOMPARE(busParameters.size(), 1);
		QCOMPARE(busParameters.at(0).toObject()["name"].toString(), QString("Shape"));
		QCOMPARE(busParameters.at(0).toObject()["value"].toString(), QString());
	}

	// The same song, budget and question always give the same bytes, and
	// reading the context changes nothing in the song.
	void testDeterministicAndReadOnly()
	{
		loadFixtureWithChains();

		Song* song = Engine::getSong();
		const QString question = "How loud is the Lead synth?";
		QCOMPARE(copilotContextJson(song, HugeBudget, question),
			copilotContextJson(song, HugeBudget, question));

		const bool modified = song->isModified();
		EffectChain* chain =
			dynamic_cast<InstrumentTrack*>(song->tracks()[0])->audioBusHandle()->effects();
		const bool chainEnabled = chain->isEnabled();
		const int effects = static_cast<int>(chain->effects().size());
		auto* volume = chain->effects()[2]->controls()->findChild<FloatModel*>();
		const float volumeValue = volume->value();

		// a cut document is deterministic the same way
		QCOMPARE(copilotContextJson(song, 3, question),
			copilotContextJson(song, 3, question));

		QCOMPARE(song->isModified(), modified);
		QCOMPARE(chain->isEnabled(), chainEnabled);
		QCOMPARE(static_cast<int>(chain->effects().size()), effects);
		QCOMPARE(volume->value(), volumeValue);
	}

	// Budget 1: every cut step, in the stated order, and nothing else cut.
	void testAllCutSteps()
	{
		loadFixtureWithChains();

		const QJsonObject document = documentWith(1, QString());
		QCOMPARE(document["truncated"].toArray(), QJsonArray::fromStringList(
			{"parameters:unnamed", "parameters:all", "clips:unnamed",
				"clips:all"}));

		// no track and no channel is dropped, no other key removed
		const QJsonArray tracks = tracksOf(document);
		QCOMPARE(tracks.size(), 4);
		for (const auto& value : tracks)
		{
			const QJsonObject track = value.toObject();
			QVERIFY(!track.contains("clips"));
			// clipCount is the one clip fact that stays
			QVERIFY(track.contains("clipCount"));
			QVERIFY(track.contains("name"));
			QVERIFY(track.contains("mixerChannel"));
			for (const auto& effect : chainOf(track)["effects"].toArray())
			{
				QVERIFY(!effect.toObject().contains("parameters"));
			}
		}
		for (const auto& value : channelsOf(document))
		{
			for (const auto& effect : chainOf(value.toObject())["effects"].toArray())
			{
				QVERIFY(!effect.toObject().contains("parameters"));
			}
		}
	}

	// A budget one token below the size of a document applies exactly the next
	// cut step; a budget that fits applies none.
	void testBudgetStepsAtTheirExactSize()
	{
		loadFixtureWithChains();

		Song* song = Engine::getSong();
		const QString question = "How loud is the Lead synth?";

		// no step at all: the full document fits its own size
		const QByteArray full = copilotContextJson(song, HugeBudget, question);
		QCOMPARE(documentOf(full)["truncated"].toArray().size(), 0);
		const int fullTokens = estimateCopilotTokens(full);
		QCOMPARE(cutSteps(copilotContextJson(song, fullTokens, question)), 0);

		// one token less: step 1, which leaves the named track's parameters
		// and takes everybody else's
		const QByteArray step1 = copilotContextJson(song, fullTokens - 1, question);
		const QJsonObject cut1 = documentOf(step1);
		QCOMPARE(cut1["truncated"].toArray(),
			QJsonArray::fromStringList({"parameters:unnamed"}));
		QCOMPARE(effectOf(cut1, 0, 2).contains("parameters"), true);
		QCOMPARE(effectOf(cut1, 0, 2)["parameters"].toArray().isEmpty(), false);
		for (int i = 1; i < tracksOf(cut1).size(); ++i)
		{
			QVERIFY(tracksOf(cut1).at(i).toObject().contains("clips"));
		}
		// every mixer channel is unnamed here, so all of them lost theirs
		for (const auto& value : channelsOf(cut1))
		{
			for (const auto& effect : chainOf(value.toObject())["effects"].toArray())
			{
				QVERIFY(!effect.toObject().contains("parameters"));
			}
		}

		// one token below what step 1 gives: step 2
		const int step1Tokens = estimateCopilotTokens(step1);
		QCOMPARE(cutSteps(copilotContextJson(song, step1Tokens, question)), 1);
		const QByteArray step2 = copilotContextJson(song, step1Tokens - 1, question);
		const QJsonObject cut2 = documentOf(step2);
		QCOMPARE(cut2["truncated"].toArray(), QJsonArray::fromStringList(
			{"parameters:unnamed", "parameters:all"}));
		// now even the named track has no parameters, and the clips all stay
		QCOMPARE(effectOf(cut2, 0, 2).contains("parameters"), false);
		for (const auto& value : tracksOf(cut2))
		{
			QVERIFY(value.toObject().contains("clips"));
		}

		// one token below what step 2 gives: step 3, which takes the clips of
		// the tracks the question does not name
		const int step2Tokens = estimateCopilotTokens(step2);
		QCOMPARE(cutSteps(copilotContextJson(song, step2Tokens, question)), 2);
		const QByteArray step3 = copilotContextJson(song, step2Tokens - 1, question);
		const QJsonObject cut3 = documentOf(step3);
		QCOMPARE(cut3["truncated"].toArray(), QJsonArray::fromStringList(
			{"parameters:unnamed", "parameters:all", "clips:unnamed"}));
		// "Lead synth" is named, so its clips stay, and the other three go
		QVERIFY(tracksOf(cut3).at(0).toObject().contains("clips"));
		for (int i = 1; i < tracksOf(cut3).size(); ++i)
		{
			QVERIFY(!tracksOf(cut3).at(i).toObject().contains("clips"));
		}

		// one token below what step 3 gives: step 4, which takes them all
		const int step3Tokens = estimateCopilotTokens(step3);
		QCOMPARE(cutSteps(copilotContextJson(song, step3Tokens, question)), 3);
		const QByteArray step4 = copilotContextJson(song, step3Tokens - 1, question);
		const QJsonObject cut4 = documentOf(step4);
		QCOMPARE(cut4["truncated"].toArray(), QJsonArray::fromStringList(
			{"parameters:unnamed", "parameters:all", "clips:unnamed",
				"clips:all"}));
		for (const auto& value : tracksOf(cut4))
		{
			QVERIFY(!value.toObject().contains("clips"));
		}

		// a budget even the 4-step document does not fit still returns that
		// document, cut exactly like that
		QCOMPARE(copilotContextJson(song, 1, question), step4);
	}

	// Naming is by the entry's own name, case-insensitive; an empty name is
	// never named and an empty question names nothing.
	void testQuestionNaming()
	{
		loadFixtureWithChains();

		Song* song = Engine::getSong();
		const int fullTokens =
			estimateCopilotTokens(copilotContextJson(song, HugeBudget));

		// the same track named in another case
		const QJsonObject upper = documentOf(
			copilotContextJson(song, fullTokens - 1, "what about the LEAD SYNTH now"));
		QCOMPARE(upper["truncated"].toArray(),
			QJsonArray::fromStringList({"parameters:unnamed"}));
		QCOMPARE(effectOf(upper, 0, 2)["parameters"].toArray().isEmpty(), false);

		// the named mixer channel keeps its parameters, and the channel that
		// is not named by the question loses them
		const QJsonObject other = documentOf(
			copilotContextJson(song, fullTokens - 1, "what about the Lead out bus"));
		QCOMPARE(other["truncated"].toArray(),
			QJsonArray::fromStringList({"parameters:unnamed"}));
		QCOMPARE(channelsOf(other).at(1).toObject()["name"].toString(),
			QString("Lead out"));
		QCOMPARE(channelEffectOf(other, 1, 0).contains("parameters"), true);
		QCOMPARE(channelEffectOf(other, 2, 0).contains("parameters"), false);

		// a channel whose name is empty can never be named by a question, not
		// even one that talks about nothing else
		const QJsonObject emptyName = documentOf(copilotContextJson(song,
			fullTokens - 1, "how loud is the bus without a name"));
		QCOMPARE(channelsOf(emptyName).at(2).toObject()["name"].toString(),
			QString());
		QCOMPARE(channelEffectOf(emptyName, 2, 0).contains("parameters"), false);

		// an empty question names nothing
		const QJsonObject unnamed = documentOf(
			copilotContextJson(song, fullTokens - 1, QString()));
		QVERIFY(!effectOf(unnamed, 0, 0).contains("parameters"));
		QVERIFY(!effectOf(unnamed, 0, 2).contains("parameters"));

		// a budget below 1 counts as 1
		QCOMPARE(cutSteps(copilotContextJson(song, 0)), 4);
		QCOMPARE(cutSteps(copilotContextJson(song, -5)), 4);
	}

private:
	// A budget nothing can exceed, so that nothing is cut.
	static constexpr int HugeBudget = 100000000;

	static QStringList keyNames(const QJsonObject& object)
	{
		// QJsonObject lists its keys sorted, which is what the document's
		// determinism rests on
		return object.keys();
	}

	// The document read back as an object. Every caller checks its own keys and
	// values, so a document that came back empty fails a check right away.
	static QJsonObject documentOf(const QByteArray& json)
	{
		return QJsonDocument::fromJson(json).object();
	}

	// The document for a budget and a question, read back as an object.
	QJsonObject documentWith(int budget, const QString& question)
	{
		return documentOf(copilotContextJson(Engine::getSong(), budget, question));
	}

	static int cutSteps(const QByteArray& json)
	{
		return documentOf(json)["truncated"].toArray().size();
	}

	static QJsonArray tracksOf(const QJsonObject& document)
	{
		return document["tracks"].toArray();
	}

	static QJsonArray channelsOf(const QJsonObject& document)
	{
		return document["mixerChannels"].toArray();
	}

	static QJsonObject chainOf(const QJsonObject& entry)
	{
		return entry["effectChain"].toObject();
	}

	//! The effect at `effect` of track `track`.
	static QJsonObject effectOf(const QJsonObject& document, int track, int effect)
	{
		return chainOf(tracksOf(document).at(track).toObject())["effects"].toArray()
			.at(effect).toObject();
	}

	//! The effect at `effect` of mixer channel `channel`.
	static QJsonObject channelEffectOf(const QJsonObject& document, int channel,
		int effect)
	{
		return chainOf(channelsOf(document).at(channel).toObject())["effects"].toArray()
			.at(effect).toObject();
	}

	/**
		\brief Loads the fixture project and puts test effects on its chains.

		The chains start exactly as the project file has them: the instrument
		track's holds one effect of a plugin that cannot be loaded, the sample
		track's and all three mixer channels' are empty and switched off. Then
		two test effects go onto the instrument track's chain - the first of the
		two moved down, so that the chain order is not the order they were built
		in - and one effect each onto the chains of mixer channel 1 (with a combo
		without options) and of channel 2, the one without a name.
	*/
	void loadFixtureWithChains()
	{
		const QString path = writeProject("copilot.mmp", fixtureProjectXml());
		QVERIFY(!path.isEmpty());
		Engine::getSong()->loadProject(path);

		auto* instrument =
			dynamic_cast<InstrumentTrack*>(Engine::getSong()->tracks()[0]);
		QVERIFY(instrument != nullptr);
		EffectChain* trackChain = instrument->audioBusHandle()->effects();
		EffectChain* busChain =
			&Engine::mixer()->mixerChannel(1)->m_fxChain;
		EffectChain* unnamedChain =
			&Engine::mixer()->mixerChannel(2)->m_fxChain;

		QCOMPARE(static_cast<int>(trackChain->effects().size()), 1);
		QCOMPARE(trackChain->isEnabled(), false);
		QCOMPARE(static_cast<int>(busChain->effects().size()), 0);
		QCOMPARE(busChain->isEnabled(), false);
		// master keeps no effect at all, so that the context has an empty chain
		// on a mixer channel too
		QCOMPARE(static_cast<int>(
			Engine::mixer()->mixerChannel(0)->m_fxChain.effects().size()), 0);

		trackChain->appendEffect(makeTestEffect("test lead", false));
		trackChain->appendEffect(makeTestEffect("test second", false));
		// chain order is what the context reports, and this changes it without
		// touching any object's parent
		trackChain->moveDown(trackChain->effects()[1]);
		QCOMPARE(trackChain->isEnabled(), true);

		busChain->appendEffect(makeTestEffect("test bus", true));
		// the chain of the channel without a name gets one too, so that a
		// question can be shown to be unable to name it
		unnamedChain->appendEffect(makeTestEffect("test unnamed bus", false));
		QCOMPARE(busChain->isEnabled(), true);
		QCOMPARE(unnamedChain->isEnabled(), true);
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

	// Four tracks - instrument, sample, pattern, automation - and three mixer
	// channels, one of them without a name. Every chain is stored empty except
	// the instrument track's, which holds one effect LMMS cannot load.
	static QString fixtureProjectXml()
	{
		const QString channels =
			"      <mixerchannel num=\"0\" muted=\"0\" volume=\"1\" name=\"Master\" soloed=\"0\">\n"
			"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"      </mixerchannel>\n"
			"      <mixerchannel num=\"1\" muted=\"0\" volume=\"0.5\" name=\"Lead out\" soloed=\"0\">\n"
			"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"      </mixerchannel>\n"
			"      <mixerchannel num=\"2\" muted=\"0\" volume=\"0.25\" name=\"\" soloed=\"0\">\n"
			"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"      </mixerchannel>\n";

		const QString tracks =
			"    <trackcontainer visible=\"1\" width=\"600\" height=\"300\" type=\"song\""
			" x=\"6\" y=\"5\" maximized=\"0\" minimized=\"0\">\n"
			"      <track muted=\"0\" name=\"Lead synth\" solo=\"0\" type=\"0\""
			" mutedBeforeSolo=\"0\">\n"
			"        <instrumenttrack pitch=\"0\" mixch=\"1\" basenote=\"57\""
			" usemasterpitch=\"1\" pitchrange=\"1\" vol=\"100\" pan=\"0\">\n"
			"          <fxchain numofeffects=\"1\" enabled=\"0\">\n"
			"            <effect autoquit=\"1\" wet=\"1\" on=\"1\""
			" name=\"nosuchplugin\">\n"
			"              <key/>\n"
			"            </effect>\n"
			"          </fxchain>\n"
			"        </instrumenttrack>\n"
			"        <midiclip name=\"C\" pos=\"0\" len=\"480\" steps=\"16\""
			" muted=\"0\" autoresize=\"0\" off=\"0\"/>\n"
			"      </track>\n"
			"      <track muted=\"0\" name=\"Drum breaks\" solo=\"0\" type=\"2\""
			" mutedBeforeSolo=\"0\">\n"
			"        <sampletrack vol=\"1\" pan=\"0\" mixch=\"2\">\n"
			"          <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"        </sampletrack>\n"
			"        <sampleclip src=\"drums/kick01.ogg\" name=\"kick\" pos=\"0\""
			" len=\"96\" muted=\"0\" off=\"0\" autoresize=\"0\""
			" sample_rate=\"44100\"/>\n"
			"      </track>\n"
			"      <track muted=\"0\" name=\"Pattern loop\" solo=\"0\" type=\"1\""
			" mutedBeforeSolo=\"0\">\n"
			"        <patterntrack/>\n"
			"        <patternclip name=\"first\" pos=\"0\" len=\"192\" off=\"0\""
			" muted=\"0\" autoresize=\"0\"/>\n"
			"      </track>\n"
			"      <track muted=\"0\" name=\"Tempo ramp\" solo=\"0\" type=\"5\""
			" mutedBeforeSolo=\"0\">\n"
			"        <automationtrack/>\n"
			"      </track>\n"
			"    </trackcontainer>\n";

		return "<?xml version=\"1.0\"?>\n"
			"<!DOCTYPE lmms-project>\n"
			"<lmms-project type=\"song\" version=\"1.0\" creator=\"LMMS\""
			" creatorversion=\"1.3.0\">\n"
			"  <head timesig_denominator=\"4\" bpm=\"140\" masterpitch=\"0\""
			" mastervol=\"100\" timesig_numerator=\"4\"/>\n"
			"  <song>\n"
			+ tracks
			+ "    <mixer visible=\"1\" width=\"561\" height=\"332\" x=\"5\" y=\"310\""
			" maximized=\"0\" minimized=\"0\">\n"
			+ channels
			+ "    </mixer>\n"
			"    <controllers/>\n"
			"  </song>\n"
			"</lmms-project>\n";
	}

	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(CopilotContextTest)

#include "CopilotContextTest.moc"
