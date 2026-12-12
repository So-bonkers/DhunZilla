/*
 * SampleIndexTest.cpp - tests of the cached sample index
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

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <optional>
#include <vector>

#include "Engine.h"
#include "SampleIndex.h"

using namespace lmms;

namespace {

constexpr int Rate = 44100;

const QByteArray NoLengthFlac =
	"664c6143000000220240024000000000049501f400f000000000000000000000000000000000000000008400002e0d00"
	"00004c61766636302e31362e3130300100000015000000656e636f6465723d4c61766636302e31362e313030fff86408"
	"00ef604e0000056b0a320dc50fb60fcd0e050a94e599fdbb2c64978b609a8f200125ff268039ae241409828430877e98"
	"4c1142164e8d3e88888285177c31062c9050448ab7369a2424424b21adcc4c1180a20a25c68621a608c1222284621e9b"
	"2c49050892ff34d6488902604cb8d1f691090850ae76e8b051090988610359ae241409828430877e984c11421640140b";

//! A decaying sine of `freq` Hz, `seconds` long, written as a 16-bit stereo PCM WAV.
bool writeWav(const QString& path, double freq, double seconds, double gain = 0.8)
{
	QDir{}.mkpath(QFileInfo{path}.absolutePath());
	const auto frames = static_cast<quint32>(std::llround(seconds * Rate));
	auto out = QByteArray{};
	auto put16 = [&out](quint16 v) { out.append(char(v & 0xff)).append(char(v >> 8)); };
	auto put32 = [&put16](quint32 v) { put16(v & 0xffff); put16(v >> 16); };
	out.append("RIFF", 4);
	put32(36 + frames * 4);
	out.append("WAVEfmt ", 8);
	put32(16);
	put16(1);
	put16(2);
	put32(Rate);
	put32(Rate * 4);
	put16(4);
	put16(16);
	out.append("data", 4);
	put32(frames * 4);
	for (quint32 i = 0; i < frames; ++i)
	{
		const auto t = static_cast<double>(i) / Rate;
		const auto v = static_cast<qint16>(std::lround(
			32767.0 * gain * std::exp(-t / seconds * 3.0) * std::sin(2.0 * std::numbers::pi * freq * t)));
		put16(static_cast<quint16>(v));
		put16(static_cast<quint16>(v));
	}
	auto file = QFile{path};
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	file.write(out);
	return true;
}

QByteArray readAll(const QString& path)
{
	auto file = QFile{path};
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

//! A descriptor with `v` in element 0 and nothing else.
SampleDescriptor at(double v)
{
	auto d = SampleDescriptor{};
	d[0] = v;
	return d;
}

} // namespace


class SampleIndexTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void cache_is_version_1_with_relative_paths()
	{
		auto tmp = QTemporaryDir{};
		QVERIFY(tmp.isValid());
		const auto root = tmp.filePath("root");
		QVERIFY(writeWav(root + "/kick.wav", 80, 0.3));
		QVERIFY(writeWav(root + "/sub/HAT.WAV", 6000, 0.2));
		QVERIFY(writeWav(root + "/.hidden.wav", 500, 0.2));
		QVERIFY(writeWav(root + "/.dir/y.wav", 500, 0.2));
		QVERIFY(writeWav(root + "/sub/deep/pad.wav", 440, 0.5));
		QVERIFY(writeWav(root + "/other.mp3", 440, 0.2));
		QVERIFY(writeWav(root + "/notes.txt", 440, 0.2));

		const auto cache = tmp.filePath("cache/dir/index.json");
		auto index = SampleIndex{};
		auto calls = std::vector<std::pair<int, int>>{};
		QVERIFY(index.build(root, cache, [&](int done, int total) {
			calls.emplace_back(done, total);
			return true;
		}));
		const auto expected = std::vector<std::pair<int, int>>{{0, 3}, {1, 3}, {2, 3}, {3, 3}};
		QVERIFY(calls == expected);

		QCOMPARE(index.entries().size(), std::size_t{3});
		QCOMPARE(index.entries()[0].path, QString("kick.wav"));
		QCOMPARE(index.entries()[1].path, QString("sub/HAT.WAV"));
		QCOMPARE(index.entries()[2].path, QString("sub/deep/pad.wav"));
		QVERIFY(index.skipped().empty());

		const auto doc = QJsonDocument::fromJson(readAll(cache));
		QVERIFY(doc.isObject());
		QCOMPARE(doc.object().value("version").toInt(), 1);
		const auto list = doc.object().value("entries").toArray();
		QCOMPARE(list.size(), 3);
		for (auto i = 0; i < 3; ++i)
		{
			const auto o = list.at(i).toObject();
			const auto& e = index.entries()[static_cast<std::size_t>(i)];
			QCOMPARE(o.value("path").toString(), e.path);
			QCOMPARE(static_cast<qint64>(o.value("size").toDouble()), e.size);
			QCOMPARE(static_cast<qint64>(o.value("mtime").toDouble()), e.mtime);
			QCOMPARE(e.size, QFileInfo{root + "/" + e.path}.size());
			QCOMPARE(o.value("descriptor").toArray().size(), 24);
			QCOMPARE(o.value("descriptor").toArray().at(8).toDouble(), e.descriptor[8]);
		}

		// a missing root and a file as root: false, nothing written
		const auto other = tmp.filePath("other-cache.json");
		auto called = false;
		QVERIFY(!index.build(tmp.filePath("nope"), other, [&](int, int) { called = true; return true; }));
		QVERIFY(!called && !QFileInfo::exists(other));
		QVERIFY(index.entries().empty());
		QVERIFY(!index.build(root + "/kick.wav", other));
		QVERIFY(!QFileInfo::exists(other));

		// an unwritable cache does not fail the build
		QVERIFY(index.build(root, root + "/kick.wav/cache.json"));
		QCOMPARE(index.entries().size(), std::size_t{3});
	}

	void unchanged_files_are_reused()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		const auto cache = tmp.filePath("c.json");
		QVERIFY(writeWav(root + "/a.wav", 200, 0.3));
		QVERIFY(writeWav(root + "/b.wav", 900, 0.3));

		auto calls = 0;
		const auto describe = [&](const SampleDecoder::Result&) -> std::optional<SampleDescriptor> {
			return at(++calls);
		};
		auto index = SampleIndex{};
		QVERIFY(index.build(root, cache, {}, describe));
		QCOMPARE(calls, 2);

		QVERIFY(index.build(root, cache, {}, describe));
		QCOMPARE(calls, 2);
		QCOMPARE(index.entries()[0].descriptor[0], 1.0);

		// other audio of the same size and the same mtime: still believed
		const auto info = QFileInfo{root + "/a.wav"};
		const auto mtime = info.lastModified();
		QVERIFY(writeWav(root + "/a.wav", 3000, 0.3));
		QCOMPARE(QFileInfo{root + "/a.wav"}.size(), info.size());
		{
			auto f = QFile{root + "/a.wav"};
			QVERIFY(f.open(QIODevice::ReadWrite));
			QVERIFY(f.setFileTime(mtime, QFileDevice::FileModificationTime));
		}
		QVERIFY(index.build(root, cache, {}, describe));
		QCOMPARE(calls, 2);
		QCOMPARE(index.entries()[0].descriptor[0], 1.0);

		// another mtime, then another size: decoded again
		{
			auto f = QFile{root + "/a.wav"};
			QVERIFY(f.open(QIODevice::ReadWrite));
			QVERIFY(f.setFileTime(mtime.addSecs(60), QFileDevice::FileModificationTime));
		}
		QVERIFY(index.build(root, cache, {}, describe));
		QCOMPARE(calls, 3);
		QVERIFY(writeWav(root + "/b.wav", 900, 0.4));
		QVERIFY(index.build(root, cache, {}, describe));
		QCOMPARE(calls, 4);
	}

	void vanished_files_are_dropped()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		const auto cache = tmp.filePath("c.json");
		QVERIFY(writeWav(root + "/a.wav", 200, 0.3));
		QVERIFY(writeWav(root + "/b.wav", 900, 0.3));
		auto index = SampleIndex{};
		QVERIFY(index.build(root, cache));
		QCOMPARE(index.entries().size(), std::size_t{2});
		QVERIFY(QFile::remove(root + "/a.wav"));
		QVERIFY(index.build(root, cache));
		QCOMPARE(index.entries().size(), std::size_t{1});
		QCOMPARE(index.entries()[0].path, QString("b.wav"));
		QCOMPARE(QJsonDocument::fromJson(readAll(cache)).object().value("entries").toArray().size(), 1);

		// bad caches are ignored
		for (const auto& bad : {QByteArray{"not json"}, QByteArray{"[1,2]"},
				 QByteArray{"{\"version\":2,\"entries\":[]}"}})
		{
			auto f = QFile{cache};
			QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
			f.write(bad);
			f.close();
			auto calls = 0;
			QVERIFY(index.build(root, cache, {}, [&](const SampleDecoder::Result&) {
				++calls;
				return std::optional{at(1)};
			}));
			QCOMPARE(calls, 1);
		}
	}

	void unreadable_files_are_skipped()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		QVERIFY(writeWav(root + "/good.wav", 200, 0.3));
		QVERIFY(writeWav(root + "/silent.wav", 200, 0.3, 0.0));
		{
			auto f = QFile{root + "/broken.flac"};
			QDir{}.mkpath(root);
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write("fLaC this is not a flac file");
		}
		{
			// ffmpeg wrote it to a pipe: no total length in its header, which makes the decoder throw
			auto f = QFile{root + "/stream.flac"};
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write(QByteArray::fromHex(NoLengthFlac));
		}
		auto index = SampleIndex{};
		QVERIFY(index.build(root, tmp.filePath("c.json")));
		QCOMPARE(index.entries().size(), std::size_t{1});
		QCOMPARE(index.entries()[0].path, QString("good.wav"));
		QCOMPARE(index.skipped().size(), std::size_t{3});
		QCOMPARE(index.skipped()[0].path, QString("broken.flac"));
		QCOMPARE(index.skipped()[0].reason, QString("cannot decode"));
		QCOMPARE(index.skipped()[1].path, QString("silent.wav"));
		QCOMPARE(index.skipped()[1].reason, QString("no fingerprint"));
		QCOMPARE(index.skipped()[2].path, QString("stream.flac"));
		QCOMPARE(index.skipped()[2].reason, QString("cannot decode"));
		QVERIFY(!QJsonDocument::fromJson(readAll(tmp.filePath("c.json"))).isNull());
	}

	void nearest_orders_by_distance_then_path()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		// 25 files with the same descriptor distance, 3 closer ones, one identical to the query
		auto names = QStringList{};
		for (auto i = 0; i < 25; ++i) { names << QString("same%1.wav").arg(i, 2, 10, QChar('0')); }
		names << "q.wav" << "twin.wav" << "near.wav" << "nearer.wav" << "far.wav";
		for (const auto& name : names) { QVERIFY(writeWav(root + "/" + name, 300, 0.2)); }

		auto index = SampleIndex{};

		// now with chosen descriptors
		auto values = std::map<QString, double>{{"q.wav", 0.0}, {"twin.wav", 0.0}, {"near.wav", 1.0},
			{"nearer.wav", 0.5}, {"far.wav", 40.0}};
		for (const auto& name : names)
		{
			if (!values.count(name)) { values[name] = 2.0; }
		}
		auto order = std::vector<double>{};
		auto sorted = std::vector<QString>(names.begin(), names.end());
		std::sort(sorted.begin(), sorted.end());
		for (const auto& name : sorted) { order.push_back(values[name]); }
		auto next = std::size_t{0};
		QVERIFY(index.build(root, tmp.filePath("c.json"), {}, [&](const SampleDecoder::Result&) {
			return std::optional{at(order[next++])};
		}));

		const auto best = index.nearest(at(0.0), 4);
		QCOMPARE(best.size(), std::size_t{4});
		QCOMPARE(best[0].path, QString("q.wav"));
		QCOMPARE(best[1].path, QString("twin.wav"));
		QCOMPARE(best[2].path, QString("nearer.wav"));
		QCOMPARE(best[3].path, QString("near.wav"));

		const auto all = index.nearest(at(0.0), 1000);
		QCOMPARE(all.size(), std::size_t{30});
		for (auto i = 4; i < 28; ++i) { QVERIFY(all[i].path < all[i + 1].path); }
		QCOMPARE(all.back().path, QString("far.wav"));
		QVERIFY(index.nearest(at(0.0), 0).empty());
		QVERIFY(index.nearest(at(0.0), -3).empty());

		const auto byPath = index.nearest(QString("q.wav"), 2);
		QCOMPARE(byPath.size(), std::size_t{2});
		QCOMPARE(byPath[0].path, QString("twin.wav"));
		QCOMPARE(byPath[0].distance, 0.0);
		QCOMPARE(byPath[1].path, QString("nearer.wav"));
		QCOMPARE(index.nearest(QString("q.wav"), 1000).size(), std::size_t{29});
		QVERIFY(index.nearest(QString("missing.wav"), 5).empty());
		QVERIFY(SampleIndex{}.nearest(QString("q.wav"), 5).empty());
	}

	void cancel_leaves_the_cache_untouched()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		const auto cache = tmp.filePath("c.json");
		QVERIFY(writeWav(root + "/a.wav", 200, 0.3));
		QVERIFY(writeWav(root + "/b.wav", 900, 0.3));

		auto index = SampleIndex{};
		QVERIFY(!index.build(root, cache, [](int, int) { return false; }));
		QVERIFY(!QFileInfo::exists(cache));
		QVERIFY(index.entries().empty());

		QVERIFY(index.build(root, cache));
		const auto before = readAll(cache);
		QVERIFY(!before.isEmpty());
		QVERIFY(writeWav(root + "/c.wav", 500, 0.3));
		QVERIFY(!index.build(root, cache, [](int done, int) { return done < 2; }));
		QVERIFY(index.entries().empty());
		QVERIFY(index.skipped().empty());
		QCOMPARE(readAll(cache), before);
	}
};

QTEST_GUILESS_MAIN(SampleIndexTest)

#include "SampleIndexTest.moc"
