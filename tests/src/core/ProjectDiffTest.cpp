/*
 * ProjectDiffTest.cpp - unit tests for lmms::diffProjectSummaries()
 *
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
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

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QtTest>

#include <initializer_list>
#include <vector>

#include "ProjectDiff.h"

namespace {

// A fixture object written as the JSON text it stands for. The fixtures are these
// strings - nothing here reads a file.
QJsonObject object(const char* json)
{
	QJsonParseError error;
	const QJsonDocument document = QJsonDocument::fromJson(QByteArray(json), &error);
	if (error.error != QJsonParseError::NoError || !document.isObject())
	{
		// A broken fixture is reported as a failure of the test that asked for it,
		// rather than with Q_ASSERT (this build defines NDEBUG, which would compile
		// an assert away and quietly hand back an empty object) or with QFAIL
		// (which returns from the enclosing function, so it cannot be used in one
		// that answers an object).
		QTest::qFail(qPrintable(QStringLiteral("bad test fixture: ") + error.errorString()), __FILE__,
			__LINE__);
	}
	return document.object();
}

// A list of QStrings written as a call, so its commas cannot be read as QCOMPARE's.
QStringList lines(std::initializer_list<const char*> items)
{
	QStringList out;
	for (const char* item : items)
	{
		out << QString::fromLatin1(item);
	}
	return out;
}

// One change as "<kind> <path>", so a whole answer - and its order - is asserted
// in one QCOMPARE.
QString describe(const lmms::ProjectChange& change)
{
	return change.kind + QLatin1Char(' ') + change.path;
}

QStringList describe(const std::vector<lmms::ProjectChange>& changes)
{
	QStringList out;
	for (const lmms::ProjectChange& change : changes)
	{
		out << describe(change);
	}
	return out;
}

// A QJsonValue as one short word. `==` cannot tell an undefined value from a JSON
// null here, `type()` can, so the empty side of an added or removed change has to
// be read this way.
QString valueText(const QJsonValue& value)
{
	switch (value.type())
	{
	case QJsonValue::Undefined:
		return QStringLiteral("undefined");
	case QJsonValue::Null:
		return QStringLiteral("null");
	case QJsonValue::Bool:
		return value.toBool() ? QStringLiteral("bool:true") : QStringLiteral("bool:false");
	case QJsonValue::Double:
		return QStringLiteral("number:") + QString::number(value.toDouble(), 'g', 15);
	case QJsonValue::String:
		return QStringLiteral("string:") + value.toString();
	case QJsonValue::Array:
		return QStringLiteral("array:")
			+ QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
	case QJsonValue::Object:
		return QStringLiteral("object:")
			+ QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
	}
	return QStringLiteral("unknown");
}

// A whole change: which kind, which path, and both of its values.
QString fullDescribe(const lmms::ProjectChange& change)
{
	return describe(change) + QLatin1Char(' ') + valueText(change.oldValue) + QLatin1String(" -> ")
		+ valueText(change.newValue);
}

QStringList fullDescribe(const std::vector<lmms::ProjectChange>& changes)
{
	QStringList out;
	for (const lmms::ProjectChange& change : changes)
	{
		out << fullDescribe(change);
	}
	return out;
}

} // namespace

class ProjectDiffTest : public QObject
{
	Q_OBJECT

private slots:
	// Criterion: identical objects, the same object twice, and two empty objects
	// give an empty list, and the same call twice gives the same list.
	void identical_summaries_give_an_empty_list()
	{
		QCOMPARE(static_cast<int>(lmms::diffProjectSummaries(QJsonObject(), QJsonObject()).size()), 0);

		const QJsonObject one = object(R"JSON({
			"length": 8,
			"tempo": 120.0,
			"timeSignature": {"numerator": 4, "denominator": 4},
			"tracks": [
				{"name": "Drums", "type": "pattern", "muted": false, "solo": false, "mixerChannel": 1,
					"clipCount": 2, "clips": [{"position": 0, "length": 4}, {"position": 4, "length": 4}]}
			],
			"mixerChannels": [
				{"index": 0, "name": "master", "volume": 1.0, "muted": false, "solo": false, "sends": []}
			]
		})JSON");

		// The same object handed in twice, and two objects built from the same
		// text: both answer an empty list.
		QCOMPARE(static_cast<int>(lmms::diffProjectSummaries(one, one).size()), 0);
		QCOMPARE(static_cast<int>(lmms::diffProjectSummaries(one, object(R"JSON({
			"length": 8,
			"tempo": 120.0,
			"timeSignature": {"numerator": 4, "denominator": 4},
			"tracks": [
				{"name": "Drums", "type": "pattern", "muted": false, "solo": false, "mixerChannel": 1,
					"clipCount": 2, "clips": [{"position": 0, "length": 4}, {"position": 4, "length": 4}]}
			],
			"mixerChannels": [
				{"index": 0, "name": "master", "volume": 1.0, "muted": false, "solo": false, "sends": []}
			]
		})JSON")).size()), 0);

		// A pair that does differ, called twice: the same list, values included.
		const QJsonObject before = object(R"JSON({"tempo": 120, "tracks": [{"name": "A", "muted": true}]})JSON");
		const QJsonObject after = object(R"JSON({"tempo": "120", "tracks": [{"name": "A", "muted": false}]})JSON");
		const std::vector<lmms::ProjectChange> first = lmms::diffProjectSummaries(before, after);
		const std::vector<lmms::ProjectChange> second = lmms::diffProjectSummaries(before, after);
		QCOMPARE(first, second);
		QCOMPARE(fullDescribe(first), fullDescribe(second));
		QCOMPARE(fullDescribe(first), lines({
			"changed tempo number:120 -> string:120",
			"changed tracks[0]/muted bool:true -> bool:false",
		}));
	}

	// Criterion: tracks are matched by name, not by index.
	void tracks_are_matched_by_name_not_by_index()
	{
		// Reordering alone gives nothing.
		QCOMPARE(describe(lmms::diffProjectSummaries(
			object(R"JSON({"tracks": [
				{"name": "Drums", "clips": [{"position": 0}]},
				{"name": "Bass", "clips": [{"position": 8}]}
			]})JSON"),
			object(R"JSON({"tracks": [
				{"name": "Bass", "clips": [{"position": 8}]},
				{"name": "Drums", "clips": [{"position": 0}]}
			]})JSON"))), QStringList());

		// A change inside a track that also moved is reported at its position in
		// the NEW summary.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"tracks": [{"name": "A", "muted": true}, {"name": "B"}]})JSON"),
			object(R"JSON({"tracks": [{"name": "B"}, {"name": "A", "muted": false}]})JSON"))), lines({
			"changed tracks[1]/muted bool:true -> bool:false",
		}));

		// Repeated names pair up by order of appearance: the first A with the
		// first A, the second A with the second A, wherever they sit.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"tracks": [{"name": "A", "v": 1}, {"name": "B", "v": 2}, {"name": "A", "v": 3}]})JSON"),
			object(R"JSON({"tracks": [{"name": "A", "v": 1}, {"name": "A", "v": 9}, {"name": "B", "v": 8}]})JSON"))),
			lines({
				"changed tracks[1]/v number:3 -> number:9",
				"changed tracks[2]/v number:2 -> number:8",
			}));

		// Renaming a track is one removed change and one added change, never a
		// changed change of its `name` - both whole entries, at the same path.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"tracks": [{"name": "Old", "muted": true}]})JSON"),
			object(R"JSON({"tracks": [{"name": "New", "muted": true}]})JSON"))), lines({
			"added tracks[0] undefined -> object:{\"muted\":true,\"name\":\"New\"}",
			"removed tracks[0] object:{\"muted\":true,\"name\":\"Old\"} -> undefined",
		}));

		// An entry whose `name` is missing, null or a number, and an entry that is
		// not an object at all, are never paired.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"tracks": [{"id": 1}, {"name": null, "x": 1}, {"name": 7, "x": 2}]})JSON"),
			object(R"JSON({"tracks": [{"id": 2}, {"name": null, "x": 2}, {"name": 8, "x": 2}]})JSON"))), lines({
			"added tracks[0] undefined -> object:{\"id\":2}",
			"removed tracks[0] object:{\"id\":1} -> undefined",
			"added tracks[1] undefined -> object:{\"name\":null,\"x\":2}",
			"removed tracks[1] object:{\"name\":null,\"x\":1} -> undefined",
			"added tracks[2] undefined -> object:{\"name\":8,\"x\":2}",
			"removed tracks[2] object:{\"name\":7,\"x\":2} -> undefined",
		}));
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"tracks": ["same"]})JSON"), object(R"JSON({"tracks": ["same"]})JSON"))), lines({
			"added tracks[0] undefined -> string:same",
			"removed tracks[0] string:same -> undefined",
		}));
	}

	// Criterion (rule 7): a change inside a pair found by name is addressed where
	// that entry sits in the NEW summary, even when it is something being removed.
	void a_change_inside_a_moved_pair_is_addressed_where_it_is_now()
	{
		// The pair named `A` sits at index 1 of the new summary, so everything
		// inside it is addressed there; the `1` of `clips[1]` is the position of
		// the removed clip itself in `before`.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"tracks": [
				{"name": "A", "x": 1, "clips": [{"position": 0}, {"position": 8}]},
				{"name": "B"}
			]})JSON"),
			object(R"JSON({"tracks": [
				{"name": "B"},
				{"name": "A", "clips": [{"position": 0}]}
			]})JSON"))), lines({
			"removed tracks[1]/clips[1] object:{\"position\":8} -> undefined",
			"removed tracks[1]/x number:1 -> undefined",
		}));

		// A mixer channel that moved the same way.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"mixerChannels": [
				{"name": "M", "sends": [{"amount": 1.0, "to": 0}, {"amount": 0.5, "to": 1}]},
				{"name": "N"}
			]})JSON"),
			object(R"JSON({"mixerChannels": [
				{"name": "N"},
				{"name": "M", "sends": [{"amount": 1.0, "to": 0}]}
			]})JSON"))), lines({
			"removed mixerChannels[1]/sends[1] object:{\"amount\":0.5,\"to\":1} -> undefined",
		}));

		// Mixer channels are matched by name too: putting one in the middle reports
		// one added channel plus the changed `index` of every channel after it.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"mixerChannels": [
				{"index": 0, "name": "master"},
				{"index": 1, "name": "vocals"},
				{"index": 2, "name": "drums"}
			]})JSON"),
			object(R"JSON({"mixerChannels": [
				{"index": 0, "name": "master"},
				{"index": 1, "name": "bass"},
				{"index": 2, "name": "vocals"},
				{"index": 3, "name": "drums"}
			]})JSON"))), lines({
			"added mixerChannels[1] undefined -> object:{\"index\":1,\"name\":\"bass\"}",
			"changed mixerChannels[2]/index number:1 -> number:2",
			"changed mixerChannels[3]/index number:2 -> number:3",
		}));
	}

	// Criterion: clips, sends and every other array are matched by position.
	void other_arrays_are_matched_by_position()
	{
		// `clips` inside a track.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"tracks": [{"name": "A", "clips": [{"position": 0}, {"position": 8}]}]})JSON"),
			object(R"JSON({"tracks": [{"name": "A", "clips": [{"position": 0}]}]})JSON"))), lines({
			"removed tracks[0]/clips[1] object:{\"position\":8} -> undefined",
		}));

		// `sends` inside a mixer channel.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"mixerChannels": [{"index": 0, "name": "master", "sends": [{"amount": 1.0, "to": 0}]}]})JSON"),
			object(R"JSON({"mixerChannels": [{"index": 0, "name": "master", "sends": [{"amount": 1.0, "to": 1}]}]})JSON"))),
			lines({
				"changed mixerChannels[0]/sends[0]/to number:0 -> number:1",
			}));

		// An array under an unknown key, of plain values.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"g": [1, 2, 3]})JSON"), object(R"JSON({"g": [1, 5]})JSON"))), lines({
			"changed g[1] number:2 -> number:5",
			"removed g[2] number:3 -> undefined",
		}));

		// An array nested inside an array.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"g": [[1, 2]]})JSON"), object(R"JSON({"g": [[1, 3, 4]]})JSON"))), lines({
			"changed g[0][1] number:2 -> number:3",
			"added g[0][2] undefined -> number:4",
		}));

		// A key called `tracks` or `mixerChannels` that is NOT at the top level is
		// an ordinary positional array.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"dz": {"tracks": [{"name": "A"}, {"name": "B"}]}})JSON"),
			object(R"JSON({"dz": {"tracks": [{"name": "B"}, {"name": "A"}]}})JSON"))), lines({
			"changed dz/tracks[0]/name string:A -> string:B",
			"changed dz/tracks[1]/name string:B -> string:A",
		}));
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"outer": {"mixerChannels": [1, 2, 3]}})JSON"),
			object(R"JSON({"outer": {"mixerChannels": [1, 5]}})JSON"))), lines({
			"changed outer/mixerChannels[1] number:2 -> number:5",
			"removed outer/mixerChannels[2] number:3 -> undefined",
		}));

		// Every added or removed entry: its whole value on the one side, an
		// undefined value on the other.
		const std::vector<lmms::ProjectChange> changes = lmms::diffProjectSummaries(
			object(R"JSON({"g": [{"deep": {"deeper": [1]}}], "h": []})JSON"),
			object(R"JSON({"g": [], "h": [{"deep": {"deeper": [2]}}]})JSON"));
		QCOMPARE(fullDescribe(changes), lines({
			"removed g[0] object:{\"deep\":{\"deeper\":[1]}} -> undefined",
			"added h[0] undefined -> object:{\"deep\":{\"deeper\":[2]}}",
		}));
		for (const lmms::ProjectChange& change : changes)
		{
			if (change.kind == QLatin1String("added"))
			{
				QVERIFY(change.oldValue.type() == QJsonValue::Undefined);
				QVERIFY(change.oldValue.isUndefined());
				QVERIFY(!change.newValue.isUndefined());
			}
			else
			{
				QVERIFY(change.newValue.type() == QJsonValue::Undefined);
				QVERIFY(change.newValue.isUndefined());
				QVERIFY(!change.oldValue.isUndefined());
			}
		}
	}

	// Criterion: numbers compare by their double value, with no tolerance at all.
	void numbers_compare_without_any_tolerance()
	{
		QCOMPARE(describe(lmms::diffProjectSummaries(
			object(R"JSON({"tempo": 1})JSON"), object(R"JSON({"tempo": 1.0})JSON"))), QStringList());
		QCOMPARE(describe(lmms::diffProjectSummaries(
			object(R"JSON({"tempo": 120})JSON"), object(R"JSON({"tempo": 120.0})JSON"))), QStringList());

		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"tempo": 1})JSON"), object(R"JSON({"tempo": 1.0000000001})JSON"))), lines({
			"changed tempo number:1 -> number:1.0000000001",
		}));
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"volume": 0.5})JSON"), object(R"JSON({"volume": 0.7})JSON"))), lines({
			"changed volume number:0.5 -> number:0.7",
		}));
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"muted": false})JSON"), object(R"JSON({"muted": 0})JSON"))), lines({
			"changed muted bool:false -> number:0",
		}));
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"tempo": 120})JSON"), object(R"JSON({"tempo": "120"})JSON"))), lines({
			"changed tempo number:120 -> string:120",
		}));
	}

	// Criterion (rules 8, 9): a value that is not an object or not an array on
	// both sides is one value, and a type change is ONE changed change carrying
	// both whole values, with no walk into either of them.
	void a_type_change_is_one_changed_change_carrying_both_whole_values()
	{
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"o": {"a": 1, "b": 2}})JSON"), object(R"JSON({"o": [1, 2, 3]})JSON"))), lines({
			"changed o object:{\"a\":1,\"b\":2} -> array:[1,2,3]",
		}));
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"o": 5})JSON"), object(R"JSON({"o": {"a": 1}})JSON"))), lines({
			"changed o number:5 -> object:{\"a\":1}",
		}));
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"a": [1], "n": null})JSON"), object(R"JSON({"a": {"0": 1}, "n": 5})JSON"))), lines({
			"changed a array:[1] -> object:{\"0\":1}",
			"changed n null -> number:5",
		}));
	}

	// Criterion (rules 1, 2, 4): a key only on one side is one change carrying the
	// whole value with the other side undefined, unknown keys are compared like
	// known ones, and a JSON null is a value.
	void keys_only_one_side_has_carry_their_whole_value()
	{
		// A whole nested object counts as one change.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"dz": {"stemBundle": {"v": 1, "files": ["a.wav", "b.wav"]}}})JSON"), QJsonObject())),
			lines({
				"removed dz object:{\"stemBundle\":{\"files\":[\"a.wav\",\"b.wav\"],\"v\":1}} -> undefined",
			}));

		// Unknown keys, and unknown keys nested under known ones, are compared
		// exactly like the keys the summary knows.
		QCOMPARE(fullDescribe(lmms::diffProjectSummaries(
			object(R"JSON({"dz": {"notes": {"key": "C"}}})JSON"), object(R"JSON({"dz": {"notes": {"key": "A"}}})JSON"))),
			lines({
				"changed dz/notes/key string:C -> string:A",
			}));

		// A key holding a JSON null is a value: `{"a": null}` against `{}` is one
		// removed change - and the other way round one added change. The empty side
		// is undefined, not null.
		const std::vector<lmms::ProjectChange> removed = lmms::diffProjectSummaries(
			object(R"JSON({"a": null})JSON"), QJsonObject());
		QCOMPARE(fullDescribe(removed), lines({"removed a null -> undefined"}));
		QVERIFY(removed.at(0).oldValue.isNull());
		QVERIFY(removed.at(0).newValue.type() == QJsonValue::Undefined);
		QVERIFY(removed.at(0).newValue.isUndefined());
		QVERIFY(!removed.at(0).newValue.isNull());

		const std::vector<lmms::ProjectChange> added = lmms::diffProjectSummaries(
			QJsonObject(), object(R"JSON({"a": null})JSON"));
		QCOMPARE(fullDescribe(added), lines({"added a undefined -> null"}));
		QVERIFY(added.at(0).oldValue.type() == QJsonValue::Undefined);
		QVERIFY(added.at(0).oldValue.isUndefined());
		QVERIFY(!added.at(0).oldValue.isNull());
		QVERIFY(added.at(0).newValue.isNull());

		// A `changed` change always carries both values.
		const std::vector<lmms::ProjectChange> changed = lmms::diffProjectSummaries(
			object(R"JSON({"sampleFile": "old.wav"})JSON"), object(R"JSON({"sampleFile": "new.wav"})JSON"));
		QCOMPARE(fullDescribe(changed), lines({"changed sampleFile string:old.wav -> string:new.wav"}));
		QVERIFY(!changed.at(0).oldValue.isUndefined());
		QVERIFY(!changed.at(0).newValue.isUndefined());

		// `kind` is always exactly one of the three words.
		const std::vector<lmms::ProjectChange> all = lmms::diffProjectSummaries(
			object(R"JSON({"a": 1, "b": [1], "c": {"d": 1}, "e": null})JSON"),
			object(R"JSON({"a": 2, "b": {"d": 1}, "c": [1], "f": 1})JSON"));
		for (const lmms::ProjectChange& change : all)
		{
			QVERIFY(change.kind == QLatin1String("added") || change.kind == QLatin1String("removed")
				|| change.kind == QLatin1String("changed"));
		}
	}

	// Criterion (rule 7, rule 10): the exact paths, and the exact order.
	void the_paths_and_the_order_are_exact()
	{
		const QJsonObject before = object(R"JSON({
			"Tempo": 1,
			"B": 1,
			"_x": 1,
			"a": 1,
			"b": 1,
			"tempo": 120,
			"timeSignature": {"numerator": 4, "denominator": 4},
			"tracks": [
				{"name": "t0"},
				{"name": "t1", "muted": true},
				{"name": "t2", "muted": true},
				{"name": "t3"},
				{"name": "t4"},
				{"name": "t5"},
				{"name": "t6"},
				{"name": "t7"},
				{"name": "t8"},
				{"name": "t9"},
				{"name": "t10", "muted": true},
				{"name": "t11"},
				{"clipCount": 0}
			],
			"mixerChannels": [
				{"index": 0, "name": "master", "volume": 1.0, "muted": false, "solo": false,
					"sends": [{"amount": 1.0, "to": 0}]},
				{"index": 1, "name": "vocals", "volume": 0.5, "muted": false, "solo": false,
					"sends": [{"amount": 1.0, "to": 0}]}
			]
		})JSON");
		const QJsonObject after = object(R"JSON({
			"B": 1,
			"_x": 1,
			"a": 1,
			"b": 2,
			"tempo": "120",
			"timeSignature": {"numerator": 3, "denominator": 4},
			"tracks": [
				{"name": "t0"},
				{"name": "t1", "muted": false},
				{"name": "t2", "muted": true, "solo": true},
				{"name": "t3"},
				{"name": "t4"},
				{"name": "t5"},
				{"name": "t6"},
				{"name": "t7"},
				{"name": "t8"},
				{"name": "t9"},
				{"name": "t10", "muted": false},
				{"name": "t11"},
				{"clipCount": 1}
			],
			"mixerChannels": [
				{"index": 0, "name": "master", "volume": 1.0, "muted": false, "solo": false, "sends": []},
				{"index": 1, "name": "vocals", "volume": 0.5, "muted": false, "solo": false,
					"sends": [{"amount": 0.5, "to": 0}]}
			],
			"zzz": 1
		})JSON");

		QCOMPARE(describe(lmms::diffProjectSummaries(before, after)), lines({
			"removed Tempo",
			"changed b",
			"removed mixerChannels[0]/sends[0]",
			"changed mixerChannels[1]/sends[0]/amount",
			"changed tempo",
			"changed timeSignature/numerator",
			"changed tracks[10]/muted",
			"added tracks[12]",
			"removed tracks[12]",
			"changed tracks[1]/muted",
			"added tracks[2]/solo",
			"added zzz",
		}));
		// `tracks[10]` before `tracks[1]`, and one and the same path answering
		// `added` before `removed`.
		QCOMPARE(describe(lmms::diffProjectSummaries(after, before)), lines({
			"added Tempo",
			"changed b",
			"added mixerChannels[0]/sends[0]",
			"changed mixerChannels[1]/sends[0]/amount",
			"changed tempo",
			"changed timeSignature/numerator",
			"changed tracks[10]/muted",
			"added tracks[12]",
			"removed tracks[12]",
			"changed tracks[1]/muted",
			"removed tracks[2]/solo",
			"removed zzz",
		}));

		// QString compares code units, case-sensitive and never locale-aware:
		// `B`, `Tempo`, `_x`, `a`, `b`.
		QCOMPARE(describe(lmms::diffProjectSummaries(
			QJsonObject(), object(R"JSON({"b": 1, "B": 1, "_x": 1, "a": 1, "Tempo": 1})JSON"))), lines({
			"added B",
			"added Tempo",
			"added _x",
			"added a",
			"added b",
		}));
		QCOMPARE(describe(lmms::diffProjectSummaries(
			object(R"JSON({"b": 1, "B": 1, "_x": 1, "a": 1, "Tempo": 1})JSON"), QJsonObject())), lines({
			"removed B",
			"removed Tempo",
			"removed _x",
			"removed a",
			"removed b",
		}));
	}

	// Criterion (rule 11): both arguments are only read.
	void both_arguments_are_only_read()
	{
		const QJsonObject before = object(R"JSON({
			"tempo": 120,
			"tracks": [{"name": "A", "clips": [{"position": 0}]}, {"name": "B"}, {"id": 1}],
			"mixerChannels": [{"index": 0, "name": "master", "sends": [{"amount": 1.0, "to": 0}]}],
			"a": null
		})JSON");
		const QJsonObject after = object(R"JSON({
			"tempo": 121,
			"tracks": [{"name": "B"}, {"name": "A", "clips": []}, {"id": 2}],
			"mixerChannels": [{"index": 0, "name": "master", "sends": []}],
			"dz": {"notes": {"key": "C"}}
		})JSON");
		const QJsonObject beforeCopy = before;
		const QJsonObject afterCopy = after;

		const std::vector<lmms::ProjectChange> first = lmms::diffProjectSummaries(before, after);
		QCOMPARE(before, beforeCopy);
		QCOMPARE(after, afterCopy);

		const std::vector<lmms::ProjectChange> second = lmms::diffProjectSummaries(before, after);
		QCOMPARE(first, second);
		QCOMPARE(before, beforeCopy);
		QCOMPARE(after, afterCopy);
	}
};

QTEST_GUILESS_MAIN(ProjectDiffTest)

#include "ProjectDiffTest.moc"
