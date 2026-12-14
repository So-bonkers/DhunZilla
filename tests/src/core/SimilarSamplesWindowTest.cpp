/*
 * SimilarSamplesWindowTest.cpp - tests of the similar samples window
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

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProgressBar>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include "SampleIndex.h"
#include "SimilarSamplesWindow.h"

using namespace lmms;
using namespace lmms::gui;

namespace {

constexpr int Rate = 22050;

//! A decaying sine of `freq` Hz, `seconds` long, as a 16-bit stereo PCM WAV.
bool writeWav(const QString& path, double freq, double seconds)
{
	QDir{}.mkpath(QFileInfo{path}.absolutePath());
	auto file = QFile{path};
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	const auto frames = static_cast<quint32>(std::llround(seconds * Rate));
	auto header = QByteArray{};
	auto put16 = [&header](quint16 v) { header.append(char(v & 0xff)).append(char(v >> 8)); };
	auto put32 = [&put16](quint32 v) { put16(v & 0xffff); put16(v >> 16); };
	header.append("RIFF", 4);
	put32(36 + frames * 4);
	header.append("WAVEfmt ", 8);
	put32(16);
	put16(1);
	put16(2);
	put32(Rate);
	put32(Rate * 4);
	put16(4);
	put16(16);
	header.append("data", 4);
	put32(frames * 4);
	file.write(header);

	auto chunk = QByteArray{};
	for (quint32 i = 0; i < frames; ++i)
	{
		const auto t = static_cast<double>(i) / Rate;
		const auto v = static_cast<qint16>(std::lround(
			26000.0 * std::exp(-std::fmod(t, 1.0) * 3.0) * std::sin(2.0 * std::numbers::pi * freq * t)));
		for (auto k = 0; k < 2; ++k) { chunk.append(char(v & 0xff)).append(char((v >> 8) & 0xff)); }
		if (chunk.size() >= (1 << 16)) { file.write(chunk); chunk.clear(); }
	}
	file.write(chunk);
	return true;
}

QByteArray readAll(const QString& path)
{
	auto file = QFile{path};
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

//! 14 files: 6 in the root, 8 below it.
void makeFolder(const QString& root)
{
	for (auto i = 0; i < 6; ++i) { QVERIFY(writeWav(QString("%1/r%2.wav").arg(root).arg(i), 100 + 170 * i, 0.3)); }
	for (auto i = 0; i < 8; ++i) { QVERIFY(writeWav(QString("%1/sub/s%2.wav").arg(root).arg(i), 150 + 210 * i, 0.4)); }
}

} // namespace


class SimilarSamplesWindowTest : public QObject
{
	Q_OBJECT
private slots:
	void cache_file_path_rule()
	{
		const auto hex = [](const QString& s) {
			return QString::fromLatin1(QCryptographicHash::hash(s.toUtf8(), QCryptographicHash::Sha1).toHex());
		};
		const auto expected = QDir{"/work"}.filePath("similar-samples/" + hex("/data/samples") + ".json");
		QCOMPARE(SimilarSamplesWindow::cacheFileFor("/data/samples", "/work"), expected);
		QCOMPARE(SimilarSamplesWindow::cacheFileFor("/data/samples/", "/work"), expected);
		QCOMPARE(SimilarSamplesWindow::cacheFileFor("/data/samples/x/..", "/work"), expected);
		QVERIFY(SimilarSamplesWindow::cacheFileFor("/data/other", "/work") != expected);

		QCOMPARE(SimilarSamplesWindow::browserRoot("/a/b/c/kick.wav", 0), QString("/a/b/c"));
		QCOMPARE(SimilarSamplesWindow::browserRoot("/a/b/c/kick.wav", 1), QString("/a/b"));
		QCOMPARE(SimilarSamplesWindow::browserRoot("/a/b/c/kick.wav", 3), QString("/"));
		QCOMPARE(SimilarSamplesWindow::browserRoot("/a/b/c/kick.wav", 7), QString("/"));
		QCOMPARE(SimilarSamplesWindow::browserRoot("/a/b/c/kick.wav", -1), QString("/a/b/c"));

		for (const auto& yes : {"a.wav", "a.OGG", "/x/y.Flac"}) { QVERIFY(SimilarSamplesWindow::canFindSimilar(yes)); }
		for (const auto& no : {"a.ds", "a.mp3", "x.wav.txt", "wav", ""}) { QVERIFY(!SimilarSamplesWindow::canFindSimilar(no)); }
	}

	void lists_the_ten_nearest()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		makeFolder(root);
		const auto cache = tmp.filePath("cache/c.json");

		auto window = SimilarSamplesWindow{root + "/r2.wav", root + "/", cache, {}};
		QVERIFY(window.isBuilding());
		QCOMPARE(window.statusText(), QString("Indexing samples..."));
		QCOMPARE(window.rowCount(), 0);
		QTRY_VERIFY_WITH_TIMEOUT(!window.isBuilding(), 30000);

		auto index = SampleIndex{};
		QVERIFY(index.build(root, tmp.filePath("other.json")));
		const auto expected = index.nearest(QString("r2.wav"), 10);
		QCOMPARE(expected.size(), std::size_t{10});
		QCOMPARE(window.rowCount(), 10);
		for (auto i = 0; i < 10; ++i)
		{
			const auto& match = expected[static_cast<std::size_t>(i)];
			QCOMPARE(window.rowText(i, 0), QFileInfo{match.path}.fileName());
			QCOMPARE(window.rowText(i, 1), QFileInfo{match.path}.path());
			QCOMPARE(window.rowText(i, 2), QString::number(match.distance, 'f', 3));
		}
		QVERIFY(std::any_of(expected.begin(), expected.end(), [](const auto& m) { return !m.path.contains('/'); }));
		for (auto i = 0; i < 10; ++i)
		{
			if (!expected[static_cast<std::size_t>(i)].path.contains('/')) { QCOMPARE(window.rowText(i, 1), QString(".")); }
		}
		QCOMPARE(window.rowText(10, 0), QString());
		QCOMPARE(window.statusText(), QString("Samples that sound like r2.wav:"));
		QVERIFY(QFileInfo::exists(cache));

		// a query without any similar sample
		QVERIFY(writeWav(tmp.filePath("lonely/only.wav"), 300, 0.3));
		auto lonely = SimilarSamplesWindow{tmp.filePath("lonely/only.wav"), tmp.filePath("lonely"), tmp.filePath("l.json"), {}};
		QTRY_VERIFY_WITH_TIMEOUT(!lonely.isBuilding(), 30000);
		QCOMPARE(lonely.rowCount(), 0);
		QCOMPARE(lonely.statusText(), QString("No similar samples found."));
	}

	void cancel_stops_the_build()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		makeFolder(root);
		const auto cache = tmp.filePath("c.json");

		{
			auto window = SimilarSamplesWindow{root + "/r2.wav", root, cache, {}};
			window.show();
			window.cancel();
			QVERIFY(!window.isBuilding());
			QCOMPARE(window.statusText(), QString("Cancelled."));
			QCOMPARE(window.rowCount(), 0);
			QVERIFY(!window.findChild<QPushButton*>()->isEnabled());
			QTest::qWait(300);
			QVERIFY(!QFileInfo::exists(cache));
			QCOMPARE(window.statusText(), QString("Cancelled."));
		}

		// a complete build, then a cancelled one: the cache bytes stay
		{
			auto first = SimilarSamplesWindow{root + "/r2.wav", root, cache, {}};
			QTRY_VERIFY_WITH_TIMEOUT(!first.isBuilding(), 30000);
			QCOMPARE(first.rowCount(), 10);
			first.cancel();
			QCOMPARE(first.rowCount(), 10);
		}
		const auto before = readAll(cache);
		QVERIFY(!before.isEmpty());
		QVERIFY(writeWav(root + "/new.wav", 777, 0.3));
		{
			auto window = SimilarSamplesWindow{root + "/r2.wav", root, cache, {}};
			window.show();
			window.close();
			QVERIFY(!window.isVisible());
			QVERIFY(!window.isBuilding());
			QTest::qWait(300);
		}
		QCOMPARE(readAll(cache), before);

		// destroying a window mid-build is safe
		{
			auto window = SimilarSamplesWindow{root + "/r2.wav", root, cache, {}};
		}
		QTest::qWait(300);
		QCOMPARE(readAll(cache), before);

		// the next window reuses the cache and sees the new file too
		auto next = SimilarSamplesWindow{root + "/r2.wav", root, cache, {}};
		QTRY_VERIFY_WITH_TIMEOUT(!next.isBuilding(), 30000);
		QCOMPARE(next.rowCount(), 10);
		QVERIFY(readAll(cache) != before);
	}

	void double_click_previews()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		makeFolder(root);

		auto played = QStringList{};
		auto window = SimilarSamplesWindow{root + "/r2.wav", root, tmp.filePath("c.json"),
			[&played](const QString& path) { played << path; }};
		QTRY_VERIFY_WITH_TIMEOUT(!window.isBuilding(), 30000);
		QCOMPARE(window.rowCount(), 10);

		auto tree = window.findChild<QTreeWidget*>();
		QVERIFY(tree != nullptr);
		emit tree->itemDoubleClicked(tree->topLevelItem(3), 0);
		QCOMPARE(played.size(), 1);
		QVERIFY(QFileInfo{played[0]}.isAbsolute());
		QVERIFY(QFileInfo::exists(played[0]));
		QCOMPARE(QFileInfo{played[0]}.fileName(), window.rowText(3, 0));

		window.previewRow(99);
		window.previewRow(-1);
		QCOMPARE(played.size(), 1);
		window.previewRow(0);
		QCOMPARE(played.size(), 2);

		auto silent = SimilarSamplesWindow{root + "/r2.wav", root, tmp.filePath("c.json"), {}};
		QTRY_VERIFY_WITH_TIMEOUT(!silent.isBuilding(), 30000);
		silent.previewRow(0);
	}

	void blocked_gui_thread_lets_the_worker_finish_at_most_one_file()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		makeFolder(root);

		auto window = SimilarSamplesWindow{root + "/r2.wav", root, tmp.filePath("c.json"), {}};
		QTest::qSleep(1500);
		QCoreApplication::processEvents();
		QVERIFY(window.findChild<QProgressBar*>()->value() <= 1);
		QTRY_VERIFY_WITH_TIMEOUT(!window.isBuilding(), 30000);
		QCOMPARE(window.rowCount(), 10);
	}

	void the_event_loop_does_not_stall_while_a_long_file_is_indexed()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		QVERIFY(writeWav(root + "/long.wav", 220, 600.0));
		QVERIFY(writeWav(root + "/short.wav", 330, 0.5));

		auto window = SimilarSamplesWindow{root + "/short.wav", root, tmp.filePath("c.json"), {}};
		auto gaps = QElapsedTimer{};
		auto longest = qint64{0};
		auto timer = QTimer{};
		timer.setInterval(5);
		gaps.start();
		connect(&timer, &QTimer::timeout, [&] {
			longest = std::max(longest, gaps.restart());
		});
		timer.start();
		QTRY_VERIFY_WITH_TIMEOUT(!window.isBuilding(), 60000);
		timer.stop();
		QCOMPARE(window.rowCount(), 1);
		QVERIFY2(longest < 100, qPrintable(QString("longest gap %1 ms").arg(longest)));
	}

	void cancel_button_only_shown_while_indexing()
	{
		auto tmp = QTemporaryDir{};
		const auto root = tmp.filePath("root");
		makeFolder(root);
		const auto cache = tmp.filePath("c.json");

		{
			auto window = SimilarSamplesWindow{root + "/r2.wav", root, cache, {}};
			window.show();
			auto button = window.findChild<QPushButton*>();
			QVERIFY(button != nullptr);
			// while the search runs the button is there and clickable
			QVERIFY(window.isBuilding());
			QCOMPARE(window.rowCount(), 0);
			QVERIFY(button->isVisible());
			QVERIFY(button->isEnabled());

			QTRY_VERIFY_WITH_TIMEOUT(!window.isBuilding(), 30000);
			QCOMPARE(window.rowCount(), 10);
			QCOMPARE(window.statusText(), QString("Samples that sound like r2.wav:"));
			// everything else in the window stays as it was
			auto progress = window.findChild<QProgressBar*>();
			QVERIFY(progress != nullptr);
			QVERIFY(progress->isVisible());
			QCOMPARE(progress->maximum(), 14);
			QCOMPARE(progress->value(), 14);
			QVERIFY(!button->isVisible());
			QVERIFY(!button->isEnabled());

			// a window whose search has ended is not a new search: close() only hides it
			window.close();
			window.show();
			QCOMPARE(window.rowCount(), 10);
			QVERIFY(!button->isVisible());
			QVERIFY(!button->isEnabled());
		}

		// the next search is a new window: the button shows again, then hides again
		{
			auto next = SimilarSamplesWindow{root + "/r2.wav", root, cache, {}};
			next.show();
			auto button = next.findChild<QPushButton*>();
			QVERIFY(button != nullptr);
			QVERIFY(next.isBuilding());
			QCOMPARE(next.rowCount(), 0);
			QVERIFY(button->isVisible());
			QVERIFY(button->isEnabled());

			QTRY_VERIFY_WITH_TIMEOUT(!next.isBuilding(), 30000);
			QCOMPARE(next.rowCount(), 10);
			QVERIFY(!button->isVisible());
			QVERIFY(!button->isEnabled());
		}
	}
};

QTEST_MAIN(SimilarSamplesWindowTest)

#include "SimilarSamplesWindowTest.moc"
