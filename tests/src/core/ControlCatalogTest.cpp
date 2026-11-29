/*
 * ControlCatalogTest.cpp - unit tests for lmms::controlCatalogJson(), every
 *                          automatable control of a song as one JSON list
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

#include <cmath>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest>

#include "AutomatableModel.h"
#include "Clip.h"
#include "ComboBoxModel.h"
#include "ControlCatalog.h"
#include "Engine.h"
#include "Mixer.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TempoSyncKnobModel.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;

class ControlCatalogTest : public QObject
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

	// Only the null song gives "[]".
	void null_song_gives_an_empty_array()
	{
		QCOMPARE(controlCatalogJson(nullptr), QStringLiteral("[]"));
	}

	// The whole walk of a loaded song with two sample tracks (Alpha, Beta)
	// and two mixer channels (Master and one more): the song's own models in
	// construction order, then every track's models in the track's
	// construction order, then per mixer channel volume, mute, solo - and
	// every entry carries exactly the nine keys and the model's own numbers.
	void song_then_tracks_then_mixer_in_order()
	{
		loadProjectFile(writeProject("catalog.mmp", twoTracksProjectXml()));

		const QString text = controlCatalogJson(Engine::getSong());

		// one line, compact: no newline anywhere, and re-parsing plus
		// writing back with Compact gives byte-identical text
		QVERIFY(!text.contains('\n'));
		QCOMPARE(text, QString::fromUtf8(
			QJsonDocument::fromJson(text.toUtf8()).toJson(QJsonDocument::Compact)));

		QJsonArray catalog;
		parseCatalog(text, catalog);
		const QList<AutomatableModel*> models = expectedModels(Engine::getSong());
		QCOMPARE(catalog.size(), static_cast<int>(models.size()));

		// the full entry order - scope, owner, name and kind as one string
		const QStringList expectedEntries = {
			"song|song|Tempo|int",
			"song|song|Master volume|int",
			"song|song|Master pitch|int",
			"track|Alpha|Mute|bool",
			"track|Alpha|Solo|bool",
			"track|Alpha|Volume|float",
			"track|Alpha|Panning|float",
			"track|Alpha|Mixer channel|int",
			"track|Beta|Mute|bool",
			"track|Beta|Solo|bool",
			"track|Beta|Volume|float",
			"track|Beta|Panning|float",
			"track|Beta|Mixer channel|int",
			"mixer|Master|Master>Volume|float",
			"mixer|Master|Master>Mute|bool",
			"mixer|Master|Master>Solo|bool",
			// the stale display name: the channel is named "Drums" in the
			// file, LMMS named its models while it was still "Channel 1"
			"mixer|Drums|Channel 1>Volume|float",
			"mixer|Drums|Channel 1>Mute|bool",
			"mixer|Drums|Channel 1>Solo|bool",
		};
		QStringList actualEntries;
		for (const auto& value : catalog)
		{
			actualEntries << shapeOf(value.toObject());
		}
		QCOMPARE(actualEntries, expectedEntries);
		QCOMPARE(catalog.size(), 19);

		for (int i = 0; i < catalog.size(); ++i)
		{
			const QJsonObject entry = catalog.at(i).toObject();
			// exactly these keys, no options outside a combo
			QCOMPARE(keyNames(entry), QStringList({"default", "kind", "max", "min",
				"name", "owner", "scope", "step", "value"}));
			compareNumbers(entry, models.at(i));
			// the load quirk: loadSettings re-bases the initial value, so
			// right after a project load default equals value
			QCOMPARE(entry["default"], entry["value"]);
		}

		// spot checks on the numbers themselves
		const QJsonObject tempo = catalog.at(0).toObject();
		QCOMPARE(tempo["min"].toInt(), 10);
		QCOMPARE(tempo["max"].toInt(), 999);
		QCOMPARE(tempo["step"].toInt(), 1);
		QCOMPARE(tempo["value"].toInt(), 132);
		const QJsonObject masterVolume = catalog.at(13).toObject();
		QCOMPARE(masterVolume["min"].toDouble(), 0.0);
		QCOMPARE(masterVolume["max"].toDouble(), 2.0);
		QCOMPARE(masterVolume["step"].toDouble(), 0.001);
		QVERIFY2(!text.contains("0.00100000004"), "the float step was not rounded");

		// a model made as a direct child of the song joins the walk right
		// after Master pitch - and is gone again once it is deleted
		const QString textBefore = text;
		auto* extra = new IntModel(5, 0, 100, Engine::getSong(), "Extra control");
		QJsonArray withExtra;
		parseCatalog(controlCatalogJson(Engine::getSong()), withExtra);
		QCOMPARE(withExtra.size(), catalog.size() + 1);
		const QJsonObject extraEntry = withExtra.at(3).toObject();
		QCOMPARE(shapeOf(extraEntry), QStringLiteral("song|song|Extra control|int"));
		QCOMPARE(extraEntry["value"].toInt(), 5);
		QCOMPARE(extraEntry["default"].toInt(), 5);
		delete extra;
		QCOMPARE(controlCatalogJson(Engine::getSong()), textBefore);
	}

	// A combo reports its kind, its index range and its option texts in item
	// order - and an empty combo still reports 0..0 with an empty option
	// list, never -1. A FloatModel subclass reports "float", and every float
	// number is rounded to 6 decimals.
	void combo_lists_its_options()
	{
		loadProjectFile(writeProject("combos.mmp", twoTracksProjectXml()));
		const QString textWithoutCombos = controlCatalogJson(Engine::getSong());

		auto* withItems = new ComboBoxModel(Engine::getSong(), "Combo one");
		withItems->addItem("Kick");
		withItems->addItem("Snare");
		withItems->addItem("Hat");
		withItems->setValue(1);
		auto* empty = new ComboBoxModel(Engine::getSong(), "Empty combo");
		auto* knob = new TempoSyncKnobModel(100.f, 1.f, 2000.f, 0.1f, 1.f,
			Engine::getSong(), "Sync knob");
		auto* tinyStep = new FloatModel(0.1f, -0.1f, 0.7f, 0.000001f,
			Engine::getSong(), "Tiny step");

		QJsonArray catalog;
		parseCatalog(controlCatalogJson(Engine::getSong()), catalog);
		// the four new models are direct children of the song, so they join
		// the walk right after its three own models
		QCOMPARE(catalog.size(), 23);

		const QJsonObject combo = catalog.at(3).toObject();
		QCOMPARE(shapeOf(combo), QStringLiteral("song|song|Combo one|combo"));
		QCOMPARE(combo["min"].toInt(), 0);
		QCOMPARE(combo["max"].toInt(), 2);
		QCOMPARE(combo["step"].toInt(), 1);
		QCOMPARE(combo["value"].toInt(), 1);
		// default stays the initial value - setValue did not move it
		QCOMPARE(combo["default"].toInt(), 0);
		QCOMPARE(stringList(combo["options"].toArray()),
			QStringList({"Kick", "Snare", "Hat"}));
		QCOMPARE(keyNames(combo), QStringList({"default", "kind", "max", "min",
			"name", "options", "owner", "scope", "step", "value"}));

		const QJsonObject emptyCombo = catalog.at(4).toObject();
		QCOMPARE(shapeOf(emptyCombo), QStringLiteral("song|song|Empty combo|combo"));
		QCOMPARE(emptyCombo["min"].toInt(), 0);
		QCOMPARE(emptyCombo["max"].toInt(), 0);
		QCOMPARE(stringList(emptyCombo["options"].toArray()), QStringList());

		// a FloatModel subclass comes out as "float", not as anything else
		const QJsonObject knobEntry = catalog.at(5).toObject();
		QCOMPARE(shapeOf(knobEntry), QStringLiteral("song|song|Sync knob|float"));

		const QJsonObject tiny = catalog.at(6).toObject();
		QCOMPARE(shapeOf(tiny), QStringLiteral("song|song|Tiny step|float"));
		QCOMPARE(tiny["min"].toDouble(), -0.1);
		QCOMPARE(tiny["max"].toDouble(), 0.7);
		QCOMPARE(tiny["step"].toDouble(), 0.000001);
		QCOMPARE(tiny["value"].toDouble(), 0.1);
		QCOMPARE(tiny["default"].toDouble(), 0.1);

		delete knob;
		delete tinyStep;
		delete empty;
		delete withItems;
		QCOMPARE(controlCatalogJson(Engine::getSong()), textWithoutCombos);
	}

	// A clip created on a track adds no entry: the walk does not recurse into
	// the clip's own models, even though the clip really has some.
	void clip_controls_are_not_in_the_catalog()
	{
		loadProjectFile(writeProject("clips.mmp", twoTracksProjectXml()));
		const QString before = controlCatalogJson(Engine::getSong());

		auto* alpha = dynamic_cast<SampleTrack*>(Engine::getSong()->tracks().at(0));
		QVERIFY(alpha != nullptr);
		Clip* clip = alpha->createClip(TimePos(0));
		QVERIFY(clip != nullptr);

		// the clip is a child of the track and does own an automatable model
		// of its own - it is under a child, so it must stay out of the walk
		bool clipOwnsAModel = false;
		for (QObject* child : clip->children())
		{
			clipOwnsAModel = clipOwnsAModel
				|| qobject_cast<AutomatableModel*>(child) != nullptr;
		}
		QVERIFY(clipOwnsAModel);

		QCOMPARE(controlCatalogJson(Engine::getSong()), before);

		delete clip;
		QCOMPARE(controlCatalogJson(Engine::getSong()), before);
	}

	// Reading the catalog changes nothing: two calls give byte-identical
	// text, no value, initial value or model count changes, and no model
	// emits dataChanged or propertiesChanged while the function runs.
	void reading_the_catalog_changes_nothing()
	{
		loadProjectFile(writeProject("unchanged.mmp", twoTracksProjectXml()));
		// if the catalog cleared the modified flag, this would show
		Engine::getSong()->setModified();

		const QList<AutomatableModel*> models = expectedModels(Engine::getSong());
		const QStringList stateBefore = engineState();

		int dataChanges = 0;
		int propertiesChanges = 0;
		QList<QMetaObject::Connection> connections;
		for (AutomatableModel* model : models)
		{
			connections << connect(model, &Model::dataChanged,
				[&dataChanges] { ++dataChanges; });
			connections << connect(model, &Model::propertiesChanged,
				[&propertiesChanges] { ++propertiesChanges; });
		}

		const QString first = controlCatalogJson(Engine::getSong());
		const QString second = controlCatalogJson(Engine::getSong());

		for (const QMetaObject::Connection& connection : connections)
		{
			disconnect(connection);
		}

		QCOMPARE(first, second);
		QCOMPARE(dataChanges, 0);
		QCOMPARE(propertiesChanges, 0);
		QCOMPARE(engineState(), stateBefore);
		QCOMPARE(Engine::getSong()->isModified(), true);
	}

	// A song with no tracks is not special: it still lists the song's three
	// controls and three controls per mixer channel - six with Master alone.
	void a_project_without_tracks_is_not_empty()
	{
		loadProjectFile(writeProject("empty.mmp", emptyProjectXml()));

		QJsonArray catalog;
		parseCatalog(controlCatalogJson(Engine::getSong()), catalog);
		QStringList actualEntries;
		for (const auto& value : catalog)
		{
			actualEntries << shapeOf(value.toObject());
		}
		QCOMPARE(actualEntries, QStringList({
			"song|song|Tempo|int",
			"song|song|Master volume|int",
			"song|song|Master pitch|int",
			"mixer|Master|Master>Volume|float",
			"mixer|Master|Master>Mute|bool",
			"mixer|Master|Master>Solo|bool",
		}));
	}

private:
	// The kind the catalog has to decide for a model - ComboBoxModel first,
	// then BoolModel, then IntModel, then FloatModel, as specified.
	static QString kindOf(AutomatableModel* model)
	{
		if (qobject_cast<ComboBoxModel*>(model) != nullptr) return "combo";
		if (qobject_cast<BoolModel*>(model) != nullptr) return "bool";
		if (qobject_cast<IntModel*>(model) != nullptr) return "int";
		if (qobject_cast<FloatModel*>(model) != nullptr) return "float";
		return {};
	}

	// The automatable direct children of one owner, in children() order -
	// the same walk the catalog does.
	static QList<AutomatableModel*> modelsOf(const QObject* owner)
	{
		QList<AutomatableModel*> models;
		for (QObject* child : owner->children())
		{
			if (auto* model = qobject_cast<AutomatableModel*>(child))
			{
				models << model;
			}
		}
		return models;
	}

	// The models the catalog must list for this song, in exactly the order
	// it must list them, so that entry i can be compared against model i.
	static QList<AutomatableModel*> expectedModels(Song* song)
	{
		QList<AutomatableModel*> models = modelsOf(song);
		for (Track* track : song->tracks())
		{
			models << modelsOf(track);
		}
		Mixer* mixer = Engine::mixer();
		for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
		{
			MixerChannel* channel = mixer->mixerChannel(i);
			models << &channel->m_volumeModel;
			models << &channel->m_muteModel;
			models << &channel->m_soloModel;
		}
		return models;
	}

	// "scope|owner|name|kind" of one entry.
	static QString shapeOf(const QJsonObject& entry)
	{
		return QString("%1|%2|%3|%4").arg(entry["scope"].toString(),
			entry["owner"].toString(), entry["name"].toString(),
			entry["kind"].toString());
	}

	// The keys of an object, sorted, so that a key set can be compared as one.
	static QStringList keyNames(const QJsonObject& object)
	{
		QStringList keys = object.keys();
		keys.sort();
		return keys;
	}

	static QStringList stringList(const QJsonArray& array)
	{
		QStringList out;
		for (const auto& value : array)
		{
			out << value.toString();
		}
		return out;
	}

	// The same 6-decimal rounding the catalog promises for float numbers.
	static double rounded6(float value)
	{
		return qRound64(static_cast<double>(value) * 1000000.0) / 1000000.0;
	}

	// An entry's kind and its five numbers against the live model's own: a
	// bool reports JSON booleans for all five, an int and a combo JSON
	// integers, a float numbers rounded to 6 decimals.
	static void compareNumbers(const QJsonObject& entry, AutomatableModel* model)
	{
		const QString kind = entry["kind"].toString();
		QCOMPARE(kind, kindOf(model));

		if (kind == "bool")
		{
			for (const char* key : {"min", "max", "step", "value", "default"})
			{
				QVERIFY2(entry[key].isBool(),
					qPrintable(QString("%1 of a bool is not a boolean").arg(key)));
			}
			QCOMPARE(entry["min"].toBool(), false);
			QCOMPARE(entry["max"].toBool(), true);
			QCOMPARE(entry["step"].toBool(), true);
			QCOMPARE(entry["value"].toBool(), model->value<bool>());
			QCOMPARE(entry["default"].toBool(), model->initValue<bool>());
		}
		else if (kind == "int" || kind == "combo")
		{
			for (const char* key : {"min", "max", "step", "value", "default"})
			{
				QVERIFY2(entry[key].isDouble()
						&& std::floor(entry[key].toDouble()) == entry[key].toDouble(),
					qPrintable(QString("%1 of an %2 is not an integer").arg(key, kind)));
			}
			QCOMPARE(entry["min"].toDouble(), static_cast<double>(model->minValue<int>()));
			QCOMPARE(entry["max"].toDouble(), static_cast<double>(model->maxValue<int>()));
			QCOMPARE(entry["step"].toDouble(), static_cast<double>(model->step<int>()));
			QCOMPARE(entry["value"].toDouble(), static_cast<double>(model->value<int>()));
			QCOMPARE(entry["default"].toDouble(), static_cast<double>(model->initValue<int>()));
		}
		else if (kind == "float")
		{
			QCOMPARE(entry["min"].toDouble(), rounded6(model->minValue<float>()));
			QCOMPARE(entry["max"].toDouble(), rounded6(model->maxValue<float>()));
			QCOMPARE(entry["step"].toDouble(), rounded6(model->step<float>()));
			QCOMPARE(entry["value"].toDouble(), rounded6(model->value<float>()));
			QCOMPARE(entry["default"].toDouble(), rounded6(model->initValue<float>()));
		}
		else
		{
			QVERIFY2(false, qPrintable(QString("unknown kind \"%1\"").arg(kind)));
		}
	}

	// Parses the returned text and fails the test unless it is a JSON array.
	static void parseCatalog(const QString& text, QJsonArray& catalog)
	{
		const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8());
		QVERIFY2(document.isArray(), qPrintable(text));
		catalog = document.array();
	}

	// Everything the catalog reads and may not change, as strings: the song's
	// modified flag, every model with its range, step, value and initial
	// value, and how many children every walked object has. Reading it
	// before and after a call shows a change in any of them.
	static QStringList engineState()
	{
		Song* song = Engine::getSong();
		QStringList state;
		state << QString("modified=%1").arg(int(song->isModified()));
		state << QString("songChildren=%1").arg(int(song->children().size()));
		state << QString("tracks=%1").arg(int(song->tracks().size()));
		state << QString("channels=%1")
			.arg(int(Engine::mixer()->numChannels()));

		for (AutomatableModel* model : expectedModels(song))
		{
			state << QString("model name=%1 kind=%2 min=%3 max=%4 step=%5 value=%6 init=%7")
				.arg(model->displayName())
				.arg(kindOf(model))
				.arg(static_cast<double>(model->minValue<float>()), 0, 'g', 9)
				.arg(static_cast<double>(model->maxValue<float>()), 0, 'g', 9)
				.arg(static_cast<double>(model->step<float>()), 0, 'g', 9)
				.arg(static_cast<double>(model->value<float>()), 0, 'g', 9)
				.arg(static_cast<double>(model->initValue<float>()), 0, 'g', 9);
		}

		for (Track* track : song->tracks())
		{
			state << QString("trackChildren name=%1 count=%2")
				.arg(track->name())
				.arg(int(track->children().size()));
		}
		return state;
	}

	static void loadProjectFile(const QString& path)
	{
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

	// The catalog project: 132 bpm, two mixer channels - Master and one the
	// file names "Drums" - and two sample tracks "Alpha" and "Beta", neither
	// with a clip.
	static QString twoTracksProjectXml()
	{
		const QString channels =
			"      <mixerchannel num=\"0\" muted=\"0\" volume=\"1\" name=\"Master\" soloed=\"0\">\n"
			"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"      </mixerchannel>\n"
			"      <mixerchannel num=\"1\" muted=\"0\" volume=\"0.5\" name=\"Drums\" soloed=\"0\">\n"
			"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"        <send channel=\"0\" amount=\"1\"/>\n"
			"      </mixerchannel>\n";

		const QString tracks =
			"    <trackcontainer visible=\"1\" width=\"600\" height=\"300\" type=\"song\""
			" x=\"6\" y=\"5\" maximized=\"0\" minimized=\"0\">\n"
			"      <track muted=\"0\" name=\"Alpha\" solo=\"0\" type=\"2\""
			" mutedBeforeSolo=\"0\">\n"
			"        <sampletrack vol=\"1\" pan=\"0\" mixch=\"0\"/>\n"
			"      </track>\n"
			"      <track muted=\"0\" name=\"Beta\" solo=\"0\" type=\"2\""
			" mutedBeforeSolo=\"0\">\n"
			"        <sampletrack vol=\"0.5\" pan=\"-20\" mixch=\"1\"/>\n"
			"      </track>\n"
			"    </trackcontainer>\n";

		return projectHead()
			+ "  <head timesig_denominator=\"4\" bpm=\"132\" masterpitch=\"0\""
			" mastervol=\"100\" timesig_numerator=\"4\"/>\n"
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

QTEST_GUILESS_MAIN(ControlCatalogTest)

#include "ControlCatalogTest.moc"
