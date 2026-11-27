/*
 * StemBundleTest.cpp - unit tests for lmms::loadStemBundle()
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

#include <QDir>
#include <QFile>
#include <QString>
#include <QTemporaryDir>
#include <QtTest>

#include "StemBundle.h"

namespace {

bool writeFile(const QString& path, const QByteArray& content)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly))
	{
		return false;
	}
	file.write(content);
	return true;
}

QString bundlePath(const QTemporaryDir& dir)
{
	return dir.path() + "/stems.json";
}

} // namespace

class StemBundleTest : public QObject
{
	Q_OBJECT
private slots:
	// A valid 2-stem bundle with extra keys (sha256, peak, rms) parses: fields,
	// stems sorted by name, absolute file paths.
	void validBundle()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 44100, \"channels\": 2, \"frames\": 441000,"
			" \"stems\": ["
			" {\"name\": \"drums\", \"file\": \"drums.wav\", \"frames\": 441000,"
			" \"sha256\": \"abcd\", \"peak\": 0.4, \"rms\": 0.1},"
			" {\"name\": \"bass\", \"file\": \"bass.wav\", \"frames\": 441000}"
			"]}"));
		QVERIFY(writeFile(dir.path() + "/drums.wav", "RIFF"));
		QVERIFY(writeFile(dir.path() + "/bass.wav", "RIFF"));
		QString error = "unchanged";
		const auto bundle = lmms::loadStemBundle(bundlePath(dir), &error);
		QVERIFY2(bundle.has_value(), qPrintable(error));
		QCOMPARE(error, QStringLiteral("unchanged")); // left unchanged on success
		QVERIFY(bundle.has_value());
		QCOMPARE(bundle->sampleRate, 44100);
		QCOMPARE(bundle->channels, 2);
		QCOMPARE(bundle->frames, qint64(441000));
		QCOMPARE(static_cast<int>(bundle->stems.size()), 2);
		// sorted by name: "bass" before "drums", though "drums" came first in the file
		QCOMPARE(bundle->stems[0].name, QStringLiteral("bass"));
		QCOMPARE(bundle->stems[0].filePath, dir.path() + "/bass.wav");
		QCOMPARE(bundle->stems[0].frames, qint64(441000));
		QCOMPARE(bundle->stems[1].name, QStringLiteral("drums"));
		QCOMPARE(bundle->stems[1].filePath, dir.path() + "/drums.wav");
		QCOMPARE(bundle->stems[1].frames, qint64(441000));
	}

	// Sorting uses QString::operator< (code units), so "Zeta" sorts before "alpha".
	void sortCaseSensitive()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": ["
			" {\"name\": \"alpha\", \"file\": \"a.wav\", \"frames\": 1},"
			" {\"name\": \"Zeta\", \"file\": \"z.wav\", \"frames\": 1},"
			" {\"name\": \"Bass\", \"file\": \"b.wav\", \"frames\": 1}"
			"]}"));
		QVERIFY(writeFile(dir.path() + "/a.wav", "RIFF"));
		QVERIFY(writeFile(dir.path() + "/z.wav", "RIFF"));
		QVERIFY(writeFile(dir.path() + "/b.wav", "RIFF"));
		const auto bundle = lmms::loadStemBundle(bundlePath(dir));
		QVERIFY(bundle.has_value());
		QCOMPARE(static_cast<int>(bundle->stems.size()), 3);
		QCOMPARE(bundle->stems[0].name, QStringLiteral("Bass"));
		QCOMPARE(bundle->stems[1].name, QStringLiteral("Zeta"));
		QCOMPARE(bundle->stems[2].name, QStringLiteral("alpha"));
	}

	// A mono, 1 Hz, 1-frame bundle with a single stem loads ("1 is valid everywhere").
	void oneFrameBundle()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"solo\", \"file\": \"solo.wav\", \"frames\": 1}]}"));
		QVERIFY(writeFile(dir.path() + "/solo.wav", "RIFF"));
		const auto bundle = lmms::loadStemBundle(bundlePath(dir));
		QVERIFY(bundle.has_value());
		QCOMPARE(bundle->sampleRate, 1);
		QCOMPARE(bundle->channels, 1);
		QCOMPARE(bundle->frames, qint64(1));
		QCOMPARE(static_cast<int>(bundle->stems.size()), 1);
	}

	// Absolute paths are produced even when `path` is relative (resolved against
	// the current directory).
	void relativePath()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"bass\", \"file\": \"bass.wav\", \"frames\": 1}]}"));
		QVERIFY(writeFile(dir.path() + "/bass.wav", "RIFF"));
		const QString old = QDir::currentPath();
		QVERIFY(QDir::setCurrent(dir.path()));
		const auto bundle = lmms::loadStemBundle("stems.json");
		QVERIFY(QDir::setCurrent(old));
		QVERIFY(bundle.has_value());
		QCOMPARE(static_cast<int>(bundle->stems.size()), 1);
		QCOMPARE(bundle->stems[0].filePath, dir.path() + "/bass.wav");
	}

	// Step 1: file cannot be opened - `<path>` stays exactly as given.
	void cannotRead()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		const QString missing = dir.path() + "/no-such-file.json";
		QVERIFY(!lmms::loadStemBundle(missing, &error));
		QCOMPARE(error, "cannot read " + missing);
		error.clear();
		QVERIFY(!lmms::loadStemBundle("./also-not-here.json", &error));
		QCOMPARE(error, QStringLiteral("cannot read ./also-not-here.json"));
	}

	// Step 2: content is not a JSON object.
	void notJsonObject()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		QVERIFY(writeFile(bundlePath(dir), "[]"));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("not a JSON object"));
		error.clear();
		QVERIFY(writeFile(bundlePath(dir), "not json at all"));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("not a JSON object"));
		error.clear();
		QVERIFY(writeFile(bundlePath(dir), ""));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("not a JSON object"));
		error.clear();
		QVERIFY(writeFile(bundlePath(dir), "{\"schema\": 1,"));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("not a JSON object"));
	}

	// Step 3: schema is a number but not 1.
	void schemaUnsupported()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 2, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\", \"frames\": 1}]}"));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("unsupported schema 2 (want 1)"));
		error.clear();
		QVERIFY(writeFile(bundlePath(dir), "{\"schema\": 1.5}"));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("unsupported schema 1.5 (want 1)"));
	}

	// Step 3: schema absent or not a number.
	void schemaMissing()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		QVERIFY(writeFile(bundlePath(dir),
			"{\"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\", \"frames\": 1}]}"));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("unsupported schema missing (want 1)"));
		error.clear();
		QVERIFY(writeFile(bundlePath(dir), "{\"schema\": \"1\"}"));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("unsupported schema missing (want 1)"));
		error.clear();
		QVERIFY(writeFile(bundlePath(dir), "{\"schema\": null}"));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("unsupported schema missing (want 1)"));
	}

	// Step 4: sample_rate is not a positive integer.
	void invalidSampleRate()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		const char* bad[] = {"\"44100\"", "0", "-1", "2.5", "3000000000", "1e300"};
		for (const char* value : bad)
		{
			QVERIFY(writeFile(bundlePath(dir),
				QByteArray("{\"schema\": 1, \"sample_rate\": ") + value
				+ ", \"channels\": 1, \"frames\": 1,"
				" \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\", \"frames\": 1}]}"));
			error.clear();
			QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
			QCOMPARE(error, QStringLiteral("invalid sample_rate"));
		}
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\", \"frames\": 1}]}"));
		error.clear();
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("invalid sample_rate"));
	}

	// Step 4: channels is not a positive integer.
	void invalidChannels()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		const char* bad[] = {"\"2\"", "0", "-1", "2.5", "3000000000"};
		for (const char* value : bad)
		{
			QVERIFY(writeFile(bundlePath(dir),
				QByteArray("{\"schema\": 1, \"sample_rate\": 1, \"channels\": ") + value
				+ ", \"frames\": 1,"
				" \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\", \"frames\": 1}]}"));
			error.clear();
			QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
			QCOMPARE(error, QStringLiteral("invalid channels"));
		}
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\", \"frames\": 1}]}"));
		error.clear();
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("invalid channels"));
	}

	// Step 4: frames is not a positive integer.
	void invalidFrames()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		const char* bad[] = {"\"100\"", "0", "-1", "99.5", "3000000000", "1e300"};
		for (const char* value : bad)
		{
			QVERIFY(writeFile(bundlePath(dir),
				QByteArray("{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": ")
				+ value
				+ ", \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\", \"frames\": 1}]}"));
			error.clear();
			QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
			QCOMPARE(error, QStringLiteral("invalid frames"));
		}
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1,"
			" \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\", \"frames\": 1}]}"));
		error.clear();
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("invalid frames"));
	}

	// Step 5: stems missing, not an array, or an empty array.
	void noStems()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		const char* bad[] = {"{}", "3", "\"stems\"", "[]"};
		for (const char* value : bad)
		{
			QVERIFY(writeFile(bundlePath(dir),
				QByteArray("{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1,"
					" \"frames\": 1, \"stems\": ") + value + "}"));
			error.clear();
			QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
			QCOMPARE(error, QStringLiteral("no stems"));
		}
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1}"));
		error.clear();
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("no stems"));
	}

	// Step 6a: stem is not an object, or name is missing, not a string, or empty.
	void stemInvalidName()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		const char* bad[] = {
			"[\"just a string\"]",                          // stem is not an object
			"[{\"file\": \"b.wav\", \"frames\": 1}]",     // name missing
			"[{\"name\": 5, \"file\": \"b.wav\", \"frames\": 1}]",   // name not a string
			"[{\"name\": \"\", \"file\": \"b.wav\", \"frames\": 1}]", // name empty
		};
		for (const char* stems : bad)
		{
			QVERIFY(writeFile(bundlePath(dir),
				QByteArray("{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1,"
					" \"frames\": 1, \"stems\": ") + stems + "}"));
			error.clear();
			QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
			QCOMPARE(error, QStringLiteral("stem 0: invalid name"));
		}
		// index of the offending stem
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"a\", \"file\": \"a.wav\", \"frames\": 1},"
			" {\"file\": \"b.wav\"}]}"));
		QVERIFY(writeFile(dir.path() + "/a.wav", "RIFF"));
		error.clear();
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("stem 1: invalid name"));
	}

	// Step 6b: file is missing, not a string, empty, contains a slash or a
	// backslash, or is "." or "..".
	void stemInvalidFile()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		const char* bad[] = {
			"{\"name\": \"b\", \"frames\": 1}",             // file missing
			"{\"name\": \"b\", \"file\": \"\", \"frames\": 1}", // file empty
			"{\"name\": \"b\", \"file\": 7, \"frames\": 1}",    // file not a string
			"{\"name\": \"b\", \"file\": \"sub/b.wav\", \"frames\": 1}",
			"{\"name\": \"b\", \"file\": \"sub\\\\b.wav\", \"frames\": 1}",
			"{\"name\": \"b\", \"file\": \".\", \"frames\": 1}",
			"{\"name\": \"b\", \"file\": \"..\", \"frames\": 1}",
		};
		for (const char* stem : bad)
		{
			QVERIFY(writeFile(bundlePath(dir),
				QByteArray("{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1,"
					" \"frames\": 1, \"stems\": [") + stem + "]}"));
			error.clear();
			QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
			QCOMPARE(error, QStringLiteral("stem 0: invalid file"));
		}
	}

	// Step 6c: a name already used by an earlier stem.
	void duplicateName()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"bass\", \"file\": \"b1.wav\", \"frames\": 1},"
			" {\"name\": \"bass\", \"file\": \"b2.wav\", \"frames\": 1}]}"));
		QVERIFY(writeFile(dir.path() + "/b1.wav", "RIFF"));
		QVERIFY(writeFile(dir.path() + "/b2.wav", "RIFF"));
		QString error;
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("duplicate stem name 'bass'"));
	}

	// Step 6d: stem frames not a positive integer, or different from top-level frames.
	void stemFramesMismatch()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeFile(dir.path() + "/b.wav", "RIFF"));
		QString error;
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 100,"
			" \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\", \"frames\": 99}]}"));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("stem 'b': frames 99 != 100"));
		// 0, -1, 99.5, "100" and missing all print "invalid"
		const char* bad[] = {"\"frames\": 0", "\"frames\": -1", "\"frames\": 99.5",
			"\"frames\": \"100\"", nullptr};
		for (const char* frames : bad)
		{
			QByteArray json = "{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1,"
				" \"frames\": 100,"
				" \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\"";
			if (frames != nullptr)
			{
				json += ", " + QByteArray(frames) + "}]}";
			}
			else
			{
				json += "}]}";
			}
			QVERIFY(writeFile(bundlePath(dir), json));
			error.clear();
			QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
			QCOMPARE(error, QStringLiteral("stem 'b': frames invalid != 100"));
		}
	}

	// Step 6e: <dir>/<file> is not an existing regular file (a directory is not
	// a regular file).
	void stemMissingFile()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"bass\", \"file\": \"ghost.wav\", \"frames\": 1}]}"));
		QString error;
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, "stem 'bass': missing file " + dir.path() + "/ghost.wav");
		// a directory is not a regular file
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"bass\", \"file\": \"sub\", \"frames\": 1}]}"));
		QVERIFY(QDir(dir.path()).mkdir("sub"));
		error.clear();
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, "stem 'bass': missing file " + dir.path() + "/sub");
	}

	// Stem 0 is fully checked (a-e) before stem 1 is looked at, and 6c comes
	// before 6d/6e.
	void checkOrder()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString error;
		// stem 0 has an invalid file (6b), stem 1 an invalid name (6a): the stem
		// 0 error wins.
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"a\", \"file\": \"no/slash.wav\", \"frames\": 1},"
			" {\"file\": \"b.wav\", \"frames\": 1}]}"));
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("stem 0: invalid file"));
		// stem 0's file is missing (6e) before stem 1's invalid name (6a).
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"a\", \"file\": \"ghost.wav\", \"frames\": 1},"
			" {\"file\": \"b.wav\", \"frames\": 1}]}"));
		error.clear();
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, "stem 'a': missing file " + dir.path() + "/ghost.wav");
		// duplicate name (6c) before the frames mismatch (6d) on the same stem.
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"bass\", \"file\": \"b1.wav\", \"frames\": 1},"
			" {\"name\": \"bass\", \"file\": \"b2.wav\", \"frames\": 999}]}"));
		QVERIFY(writeFile(dir.path() + "/b1.wav", "RIFF"));
		error.clear();
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir), &error));
		QCOMPARE(error, QStringLiteral("duplicate stem name 'bass'"));
	}

	// `error == nullptr` works for both success and failure.
	void errorPointerNull()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(!lmms::loadStemBundle(bundlePath(dir))); // failure, no error pointer
		QVERIFY(writeFile(bundlePath(dir),
			"{\"schema\": 1, \"sample_rate\": 1, \"channels\": 1, \"frames\": 1,"
			" \"stems\": [{\"name\": \"b\", \"file\": \"b.wav\", \"frames\": 1}]}"));
		QVERIFY(writeFile(dir.path() + "/b.wav", "RIFF"));
		QVERIFY(lmms::loadStemBundle(bundlePath(dir))); // success, no error pointer
	}
};

QTEST_GUILESS_MAIN(StemBundleTest)
#include "StemBundleTest.moc"
