/*
 * StemIntegrityTest.cpp - unit tests for lmms::verifyStemBundle()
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
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest>

#include "StemBundle.h"
#include "StemIntegrity.h"

namespace {

constexpr quint16 pcm = 1;         // WAVE_FORMAT_PCM
constexpr quint16 ieeeFloat = 3;   // IEEE float
constexpr quint16 extensible = 0xFFFE; // WAVE_FORMAT_EXTENSIBLE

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

QString sha256Of(const QByteArray& bytes)
{
	return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QByteArray le32b(quint32 value)
{
	QByteArray out;
	out.append(char(value & 0xff)).append(char((value >> 8) & 0xff))
		.append(char((value >> 16) & 0xff)).append(char((value >> 24) & 0xff));
	return out;
}

QByteArray le16b(quint16 value)
{
	QByteArray out;
	out.append(char(value & 0xff)).append(char((value >> 8) & 0xff));
	return out;
}

// A RIFF chunk: id, declared body size, body, and (by default) the single pad
// byte an odd-sized body is followed by.
QByteArray chunkOf(const QByteArray& id, const QByteArray& body, bool withPad = true)
{
	QByteArray out = id + le32b(quint32(body.size())) + body;
	if (withPad && body.size() % 2 == 1)
	{
		out.append('\0');
	}
	return out;
}

// A whole RIFF/WAVE file from already-built chunks; the RIFF size is correct but
// is ignored by the code under test anyway.
QByteArray riffWave(const QList<QByteArray>& chunks)
{
	QByteArray body = "WAVE";
	for (const QByteArray& chunk : chunks)
	{
		body += chunk;
	}
	return "RIFF" + le32b(quint32(body.size() - 4)) + body;
}

// The 16 first bytes of a `fmt ` body.
QByteArray fmtBody(quint16 audioFormat, quint16 channels, quint32 sampleRate, quint16 blockAlign,
	quint16 bitsPerSample)
{
	return le16b(audioFormat) + le16b(channels) + le32b(sampleRate)
		+ le32b(sampleRate * quint32(blockAlign)) + le16b(blockAlign) + le16b(bitsPerSample);
}

// A plain `fmt ` chunk whose block-align field matches channels * bits / 8.
QByteArray fmtChunk(quint16 audioFormat, quint16 channels, quint32 sampleRate, quint16 bitsPerSample)
{
	const quint16 blockAlign = quint16(quint32(channels) * quint32(bitsPerSample) / 8);
	return chunkOf("fmt ", fmtBody(audioFormat, channels, sampleRate, blockAlign, bitsPerSample));
}

// Deterministic audio bytes: the content depends on the length.
QByteArray pattern(qint64 bytes)
{
	QByteArray out;
	out.resize(int(bytes));
	for (int i = 0; i < out.size(); ++i)
	{
		out[i] = char((i * 31 + 7) % 251);
	}
	return out;
}

QByteArray dataBody(qint64 frames, int channels, int bitsPerSample)
{
	return pattern(frames * qint64(channels) * qint64(bitsPerSample) / 8);
}

// A plain WAV: fmt, then any extra chunks, then data holding `frames` frames.
QByteArray plainWav(quint16 audioFormat, quint16 channels, quint32 sampleRate, quint16 bitsPerSample,
	qint64 frames, const QList<QByteArray>& extraChunks = {})
{
	QList<QByteArray> chunks;
	chunks << fmtChunk(audioFormat, channels, sampleRate, bitsPerSample);
	for (const QByteArray& chunk : extraChunks)
	{
		chunks << chunk;
	}
	chunks << chunkOf("data", dataBody(frames, channels, bitsPerSample));
	return riffWave(chunks);
}

QByteArray bundleJson(int sampleRate, int channels, qint64 frames, const QByteArray& stems)
{
	return QByteArray("{\"schema\": 1, \"sample_rate\": ") + QByteArray::number(sampleRate)
		+ ", \"channels\": " + QByteArray::number(channels)
		+ ", \"frames\": " + QByteArray::number(frames)
		+ ", \"stems\": [" + stems + "]}";
}

// A stem element; a null `sha256` leaves the key out entirely.
QByteArray stemJson(const QString& name, const QString& file, qint64 frames,
	const QString& sha256 = QString())
{
	QByteArray out = "{\"name\": \"" + name.toUtf8() + "\", \"file\": \"" + file.toUtf8()
		+ "\", \"frames\": " + QByteArray::number(frames);
	if (!sha256.isNull())
	{
		out += ", \"sha256\": \"" + sha256.toUtf8() + "\"";
	}
	return out + "}";
}

QByteArray stemsOf(const QList<QByteArray>& stems)
{
	QByteArray out;
	for (int i = 0; i < stems.size(); ++i)
	{
		if (i > 0)
		{
			out += ',';
		}
		out += stems[i];
	}
	return out;
}

void checkProblem(const lmms::StemIntegrityProblem& problem, int stemIndex, const QString& stemName,
	const QString& message)
{
	QCOMPARE(problem.stemIndex, stemIndex);
	QCOMPARE(problem.stemName, stemName);
	QCOMPARE(problem.message, message);
}

} // namespace

class StemIntegrityTest : public QObject
{
	Q_OBJECT
private slots:
	// Two separate valid bundles report nothing: a 16-bit stereo stem, and a mono
	// 8-bit stem carrying an extra LIST chunk before `fmt `. The first one gives
	// the same empty result when called a second time.
	void a_valid_bundle_reports_no_problems()
	{
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray stereo = plainWav(pcm, 2, 44100, 16, 1000);
			QVERIFY(writeFile(dir.path() + "/stereo.wav", stereo));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("drums", "stereo.wav", 1000, sha256Of(stereo))}))));
			QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
			// the same bundle again
			QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({chunkOf("LIST", "INFOisra"),
				fmtChunk(pcm, 1, 22050, 8), chunkOf("data", dataBody(200, 1, 8))});
			QVERIFY(writeFile(dir.path() + "/mono.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(22050, 1, 200,
				stemsOf({stemJson("bass", "mono.wav", 200, sha256Of(wav))}))));
			QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
		}
	}

	// One bundle claiming channels 2 and the stereo stem's rate and frames, holding
	// both files: exactly the mono stem's three mismatch lines.
	void a_bundle_holding_both_files_reports_the_mono_stem_three_times()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QByteArray stereo = plainWav(pcm, 2, 44100, 16, 1000);
		// mono, 8 bit: block align 1, so its 4000 data bytes declare 4000 frames
		const QByteArray mono = plainWav(pcm, 1, 44100, 8, 4000);
		QVERIFY(writeFile(dir.path() + "/stereo.wav", stereo));
		QVERIFY(writeFile(dir.path() + "/mono.wav", mono));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000, stemsOf({
			stemJson("stereo", "stereo.wav", 1000, sha256Of(stereo)),
			stemJson("mono", "mono.wav", 1000, sha256Of(stereo))})))); // the wrong digest

		const auto problems = lmms::verifyStemBundle(bundlePath(dir));
		QCOMPARE(static_cast<int>(problems.size()), 3);
		if (problems.size() == 3)
		{
			checkProblem(problems[0], 1, "mono", "stem 'mono': channels 1 != 2");
			checkProblem(problems[1], 1, "mono", "stem 'mono': frames 4000 != 1000");
			checkProblem(problems[2], 1, "mono", "stem 'mono': sha256 " + sha256Of(mono)
				+ " != " + sha256Of(stereo));
		}
	}

	// Rewriting the stem's bytes after the bundle was written gives exactly the
	// sha256 line, with both digests, and nothing else for that stem.
	void a_changed_stem_file_is_reported_with_both_hashes()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QByteArray wav = plainWav(pcm, 2, 44100, 16, 1000);
		const QString written = sha256Of(wav);
		QVERIFY(writeFile(dir.path() + "/stereo.wav", wav));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
			stemsOf({stemJson("drums", "stereo.wav", 1000, written)}))));
		QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);

		// same length, one byte of the audio data flipped
		wav[wav.size() - 500] = char(wav.at(wav.size() - 500) ^ 0x40);
		QVERIFY(writeFile(dir.path() + "/stereo.wav", wav));

		const auto problems = lmms::verifyStemBundle(bundlePath(dir));
		QCOMPARE(static_cast<int>(problems.size()), 1);
		if (problems.size() == 1)
		{
			checkProblem(problems[0], 0, "drums",
				"stem 'drums': sha256 " + sha256Of(wav) + " != " + written);
		}
	}

	// The stems array is [zeta, alpha, mid]: the problems come in that order, with
	// stemIndex 0, 1, 2 - not sorted by name.
	void every_stem_is_reported_in_stems_array_order()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QByteArray zeta = plainWav(pcm, 1, 8000, 16, 300);
		const QByteArray alpha = plainWav(pcm, 1, 8000, 16, 200);
		const QByteArray mid = plainWav(pcm, 1, 8000, 16, 400);
		QVERIFY(writeFile(dir.path() + "/zeta.wav", zeta));
		QVERIFY(writeFile(dir.path() + "/alpha.wav", alpha));
		QVERIFY(writeFile(dir.path() + "/mid.wav", mid));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(8000, 1, 500, stemsOf({
			stemJson("zeta", "zeta.wav", 500, sha256Of(zeta)),
			stemJson("alpha", "alpha.wav", 500, sha256Of(alpha)),
			stemJson("mid", "mid.wav", 500, sha256Of(mid))}))));

		const auto problems = lmms::verifyStemBundle(bundlePath(dir));
		QCOMPARE(static_cast<int>(problems.size()), 3);
		if (problems.size() == 3)
		{
			checkProblem(problems[0], 0, "zeta", "stem 'zeta': frames 300 != 500");
			checkProblem(problems[1], 1, "alpha", "stem 'alpha': frames 200 != 500");
			checkProblem(problems[2], 2, "mid", "stem 'mid': frames 400 != 500");
		}
	}

	// Sample rate, channels, frames and digest all wrong: four problems, in that
	// order, next to each other.
	void one_stem_reports_every_problem_in_the_fixed_order()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QByteArray wav = plainWav(pcm, 1, 8000, 16, 300);
		const QString claim(64, '0');
		QVERIFY(writeFile(dir.path() + "/solo.wav", wav));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
			stemsOf({stemJson("solo", "solo.wav", 1000, claim)}))));

		const auto problems = lmms::verifyStemBundle(bundlePath(dir));
		QCOMPARE(static_cast<int>(problems.size()), 4);
		if (problems.size() == 4)
		{
			checkProblem(problems[0], 0, "solo", "stem 'solo': sample_rate 8000 != 44100");
			checkProblem(problems[1], 0, "solo", "stem 'solo': channels 1 != 2");
			checkProblem(problems[2], 0, "solo", "stem 'solo': frames 300 != 1000");
			checkProblem(problems[3], 0, "solo",
				"stem 'solo': sha256 " + sha256Of(wav) + " != " + claim);
		}
	}

	// Three stems with all four problems each: twelve problems, four per stem, in
	// stem order.
	void three_stems_with_every_problem_give_twelve_problems()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QByteArray a = plainWav(pcm, 1, 8000, 16, 300);
		const QByteArray b = plainWav(pcm, 1, 8000, 16, 400);
		const QByteArray c = plainWav(pcm, 1, 8000, 16, 500);
		QVERIFY(writeFile(dir.path() + "/a.wav", a));
		QVERIFY(writeFile(dir.path() + "/b.wav", b));
		QVERIFY(writeFile(dir.path() + "/c.wav", c));
		const QString claim(64, '1');
		QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000, stemsOf({
			stemJson("one", "a.wav", 1000, claim),
			stemJson("two", "b.wav", 1000, claim),
			stemJson("three", "c.wav", 1000, claim)}))));

		const auto problems = lmms::verifyStemBundle(bundlePath(dir));
		QCOMPARE(static_cast<int>(problems.size()), 12);
		if (problems.size() != 12)
		{
			return;
		}
		const QList<QPair<QString, QByteArray>> stems = {{"one", a}, {"two", b}, {"three", c}};
		for (int i = 0; i < 3; ++i)
		{
			const QString name = stems[i].first;
			const qint64 frames = 300 + 100 * i;
			checkProblem(problems[4 * i], i, name, "stem '" + name + "': sample_rate 8000 != 44100");
			checkProblem(problems[4 * i + 1], i, name, "stem '" + name + "': channels 1 != 2");
			checkProblem(problems[4 * i + 2], i, name,
				"stem '" + name + "': frames " + QString::number(frames) + " != 1000");
			checkProblem(problems[4 * i + 3], i, name, "stem '" + name + "': sha256 "
				+ sha256Of(stems[i].second) + " != " + claim);
		}
	}

	// A stem file that is a text file gives exactly one problem - the not-readable
	// line - and no digest line; a zero-byte file is the same.
	void a_file_that_is_not_a_readable_wav_is_reported_once()
	{
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray text = "this is not a WAV file, it is prose\n";
			const QByteArray good = plainWav(pcm, 2, 44100, 16, 1000);
			QVERIFY(writeFile(dir.path() + "/notes.txt", text));
			QVERIFY(writeFile(dir.path() + "/stereo.wav", good));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000, stemsOf({
				stemJson("notes", "notes.txt", 1000, sha256Of(text)),
				stemJson("stereo", "stereo.wav", 1000, sha256Of(good))}))));

			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "notes",
					"stem 'notes': not a readable WAV file " + dir.path() + "/notes.txt");
			}
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			QVERIFY(writeFile(dir.path() + "/empty.wav", QByteArray()));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("empty", "empty.wav", 1000, sha256Of(QByteArray()))}))));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "empty",
					"stem 'empty': not a readable WAV file " + dir.path() + "/empty.wav");
			}
		}
	}

	// A `data ` chunk of 0 bytes is readable: its frame count is 0 and is reported
	// as a frame mismatch, not as an unreadable file.
	void a_data_chunk_of_zero_gives_a_frame_mismatch()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QByteArray wav = riffWave({fmtChunk(pcm, 1, 8000, 16), chunkOf("data", QByteArray())});
		QVERIFY(writeFile(dir.path() + "/silence.wav", wav));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(8000, 1, 100,
			stemsOf({stemJson("silence", "silence.wav", 100, sha256Of(wav))}))));

		const auto problems = lmms::verifyStemBundle(bundlePath(dir));
		QCOMPARE(static_cast<int>(problems.size()), 1);
		if (problems.size() == 1)
		{
			checkProblem(problems[0], 0, "silence", "stem 'silence': frames 0 != 100");
		}
	}

	// A bundle that does not load is the only problem: stemIndex -1, empty name,
	// loadStemBundle's own message, and no stem file is looked at.
	void a_bundle_file_that_does_not_load_is_the_only_problem()
	{
		// default-constructed: index -1, two empty strings
		const lmms::StemIntegrityProblem none;
		QCOMPARE(none.stemIndex, -1);
		QCOMPARE(none.stemName, QString());
		QCOMPARE(none.message, QString());

		{
			// a "schema": 2 bundle whose stem file is garbage: only the schema line
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			QVERIFY(writeFile(dir.path() + "/solo.wav", "not a wav"));
			QVERIFY(writeFile(bundlePath(dir),
				QByteArray("{\"schema\": 2, \"sample_rate\": 8000, \"channels\": 1,"
					" \"frames\": 100, \"stems\": [")
				+ stemJson("solo", "solo.wav", 100, QString(64, '2')) + "]}"));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], -1, QString(), "unsupported schema 2 (want 1)");
			}
		}
		{
			// a bundle file that cannot be opened keeps the path exactly as given
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QString missing = dir.path() + "/no-such-bundle.json";
			const auto problems = lmms::verifyStemBundle(missing);
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], -1, QString(), "cannot read " + missing);
			}
			const auto relative = lmms::verifyStemBundle("no-such-dir/stems.json");
			QCOMPARE(static_cast<int>(relative.size()), 1);
			if (relative.size() == 1)
			{
				checkProblem(relative[0], -1, QString(), "cannot read no-such-dir/stems.json");
			}
		}
		{
			// a stem file that is not there: loadStemBundle's missing-file line
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			QVERIFY(writeFile(bundlePath(dir), bundleJson(8000, 1, 100,
				stemsOf({stemJson("bass", "ghost.wav", 100, QString(64, '3'))}))));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], -1, QString(),
					"stem 'bass': missing file " + dir.path() + "/ghost.wav");
			}
		}
	}

	// A 32-bit float stereo WAV of 1000 frames verifies against a bundle claiming
	// 1000 frames - a 16-bit assumption would claim 2000.
	void a_32_bit_float_stem_uses_its_own_block_align()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QByteArray wav = plainWav(ieeeFloat, 2, 48000, 32, 1000);
		QVERIFY(writeFile(dir.path() + "/float.wav", wav));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(48000, 2, 1000,
			stemsOf({stemJson("pad", "float.wav", 1000, sha256Of(wav))}))));
		QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);

		// the same file against a bundle that claims the 16-bit frame count
		QVERIFY(writeFile(bundlePath(dir), bundleJson(48000, 2, 2000,
			stemsOf({stemJson("pad", "float.wav", 2000, sha256Of(wav))}))));
		const auto problems = lmms::verifyStemBundle(bundlePath(dir));
		QCOMPARE(static_cast<int>(problems.size()), 1);
		if (problems.size() == 1)
		{
			checkProblem(problems[0], 0, "pad", "stem 'pad': frames 1000 != 2000");
		}
	}

	// WAVE_FORMAT_EXTENSIBLE: a 40-byte `fmt ` read from its first 16 bytes, with
	// an extra chunk after it.
	void a_wave_format_extensible_file_parses()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QByteArray body = fmtBody(extensible, 2, 44100, 4, 16)
			+ le16b(22) + le16b(16) + le32b(3) + QByteArray(16, '\0'); // 40 bytes
		QByteArray wav = riffWave({chunkOf("fmt ", body), chunkOf("fact", le32b(1000)),
			chunkOf("data", dataBody(1000, 2, 16))});
		QVERIFY(writeFile(dir.path() + "/ext.wav", wav));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
			stemsOf({stemJson("strings", "ext.wav", 1000, sha256Of(wav))}))));
		QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
	}

	// A `fmt ` declaring 15 body bytes is ignored - the stem is not readable; one
	// declaring exactly 16 is used.
	void a_fmt_chunk_shorter_than_16_bytes_is_ignored()
	{
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({chunkOf("fmt ", fmtBody(pcm, 2, 44100, 4, 16).left(15)),
				chunkOf("data", dataBody(1000, 2, 16))});
			QVERIFY(writeFile(dir.path() + "/short.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("short", "short.wav", 1000, sha256Of(wav))}))));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "short",
					"stem 'short': not a readable WAV file " + dir.path() + "/short.wav");
			}
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({chunkOf("fmt ", fmtBody(pcm, 2, 44100, 4, 16)),
				chunkOf("data", dataBody(1000, 2, 16))});
			QVERIFY(writeFile(dir.path() + "/exact.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("exact", "exact.wav", 1000, sha256Of(wav))}))));
			QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
		}
	}

	// Chunk walk: an odd-sized LIST before `fmt ` keeps the walk on the right byte
	// through its pad byte, and an odd-sized `fmt ` as the file's last chunk needs
	// no pad byte of its own.
	void odd_sized_chunks_are_padded_by_one_byte()
	{
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({chunkOf("LIST", "abang"), // 5 body bytes + pad
				fmtChunk(pcm, 2, 44100, 16), chunkOf("data", dataBody(1000, 2, 16))});
			QVERIFY(writeFile(dir.path() + "/list.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("list", "list.wav", 1000, sha256Of(wav))}))));
			QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			// `fmt ` last: 17 declared body bytes, all present, no pad byte after
			const QByteArray wav = riffWave({chunkOf("data", dataBody(1000, 2, 16)),
				"fmt " + le32b(17) + fmtBody(pcm, 2, 44100, 4, 16) + QByteArray(1, '\0')});
			QVERIFY(writeFile(dir.path() + "/oddfmt.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("odd", "oddfmt.wav", 1000, sha256Of(wav))}))));
			QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
		}
	}

	// A `fmt ` declaring 40 body bytes is usable with 20 of them in the file; with
	// only 10 the walk ends there and the header is unreadable.
	void a_fmt_body_may_be_shorter_than_it_declares()
	{
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({chunkOf("data", dataBody(1000, 2, 16)),
				"fmt " + le32b(40) + fmtBody(pcm, 2, 44100, 4, 16) + QByteArray(4, '\0')});
			QVERIFY(writeFile(dir.path() + "/fmt20.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("wide", "fmt20.wav", 1000, sha256Of(wav))}))));
			QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({chunkOf("data", dataBody(1000, 2, 16)),
				"fmt " + le32b(40) + fmtBody(pcm, 2, 44100, 4, 16).left(10)});
			QVERIFY(writeFile(dir.path() + "/fmt10.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("thin", "fmt10.wav", 1000, sha256Of(wav))}))));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "thin",
					"stem 'thin': not a readable WAV file " + dir.path() + "/fmt10.wav");
			}
		}
	}

	// A `data ` header near the end of the file whose declared body does not fit
	// still gives its frames from the declared size.
	void a_short_data_body_still_gives_its_declared_frame_count()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// declares 4000 data bytes (2000 frames of mono 16 bit), 8 are in the file
		const QByteArray wav = riffWave({fmtChunk(pcm, 1, 8000, 16),
			"data" + le32b(4000) + QByteArray(8, 'q')});
		QVERIFY(writeFile(dir.path() + "/short.wav", wav));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(8000, 1, 2000,
			stemsOf({stemJson("cut", "short.wav", 2000, sha256Of(wav))}))));
		QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
	}

	// The block-align field stored in `fmt ` is never read: a stem whose field
	// contradicts channels * bits / 8 still verifies clean.
	void the_block_align_field_of_fmt_is_not_read()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QByteArray wav = riffWave({chunkOf("fmt ", fmtBody(pcm, 2, 44100, 999, 16)),
			chunkOf("data", dataBody(1000, 2, 16))});
		QVERIFY(writeFile(dir.path() + "/bogus.wav", wav));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
			stemsOf({stemJson("bogus", "bogus.wav", 1000, sha256Of(wav))}))));
		QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
	}

	// A block align of 0 - channels 0, or mono at 4 bits per sample - is not
	// readable, and is never used as a divisor.
	void a_zero_block_align_is_not_readable()
	{
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({chunkOf("fmt ", fmtBody(pcm, 0, 44100, 0, 16)),
				chunkOf("data", dataBody(100, 2, 16))});
			QVERIFY(writeFile(dir.path() + "/nochan.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 100,
				stemsOf({stemJson("nochan", "nochan.wav", 100, sha256Of(wav))}))));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "nochan",
					"stem 'nochan': not a readable WAV file " + dir.path() + "/nochan.wav");
			}
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({chunkOf("fmt ", fmtBody(pcm, 1, 44100, 0, 4)),
				chunkOf("data", dataBody(100, 1, 8))});
			QVERIFY(writeFile(dir.path() + "/fourbit.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 1, 100,
				stemsOf({stemJson("four", "fourbit.wav", 100, sha256Of(wav))}))));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "four",
					"stem 'four': not a readable WAV file " + dir.path() + "/fourbit.wav");
			}
		}
	}

	// A valid `fmt ` with no `data ` chunk, and a `RIFF`/`WAVE` file with no chunks
	// at all, are both unreadable.
	void a_file_without_a_data_chunk_is_not_readable()
	{
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({fmtChunk(pcm, 2, 44100, 16)});
			QVERIFY(writeFile(dir.path() + "/nodata.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("nodata", "nodata.wav", 1000, sha256Of(wav))}))));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "nodata",
					"stem 'nodata': not a readable WAV file " + dir.path() + "/nodata.wav");
			}
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({}); // just RIFF, size, WAVE
			QVERIFY(writeFile(dir.path() + "/empty.wav", wav));
			QCOMPARE(static_cast<int>(wav.size()), 12);
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("empty", "empty.wav", 1000, sha256Of(wav))}))));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "empty",
					"stem 'empty': not a readable WAV file " + dir.path() + "/empty.wav");
			}
		}
	}

	// Not a WAVE file: a `RIFF`...`AVI ` file whose chunks would otherwise parse,
	// and a file shorter than the 12-byte RIFF header.
	void a_file_that_is_not_wave_is_not_readable()
	{
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			QByteArray body = "AVI " + chunkOf("fmt ", fmtBody(pcm, 2, 44100, 4, 16))
				+ chunkOf("data", dataBody(1000, 2, 16));
			const QByteArray wav = "RIFF" + le32b(quint32(body.size())) + body;
			QVERIFY(writeFile(dir.path() + "/movie.avi", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("movie", "movie.avi", 1000, sha256Of(wav))}))));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "movie",
					"stem 'movie': not a readable WAV file " + dir.path() + "/movie.avi");
			}
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = "RIFF";
			QVERIFY(writeFile(dir.path() + "/tiny.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("tiny", "tiny.wav", 1000, sha256Of(wav))}))));
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "tiny",
					"stem 'tiny': not a readable WAV file " + dir.path() + "/tiny.wav");
			}
		}
	}

	// The first usable `fmt ` and the first `data ` win: a second `fmt ` with a
	// different sample rate and a second `data ` with a different size are ignored.
	void the_first_fmt_and_data_chunks_win()
	{
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = riffWave({fmtChunk(pcm, 2, 44100, 16),
				fmtChunk(pcm, 2, 8000, 16), chunkOf("data", dataBody(1000, 2, 16))});
			QVERIFY(writeFile(dir.path() + "/two_fmt.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("first", "two_fmt.wav", 1000, sha256Of(wav))}))));
			QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			// a second `data ` declaring 8000 bytes (2000 frames) after the first
			const QByteArray wav = riffWave({fmtChunk(pcm, 2, 44100, 16),
				chunkOf("data", dataBody(1000, 2, 16)),
				chunkOf("data", dataBody(2000, 2, 16))});
			QVERIFY(writeFile(dir.path() + "/two_data.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("first", "two_data.wav", 1000, sha256Of(wav))}))));
			QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
		}
	}

	// The comparison against the bundle's "sha256" is exact and case sensitive.
	void sha256_comparison_is_case_sensitive()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QByteArray wav = plainWav(pcm, 2, 44100, 16, 1000);
		QVERIFY(writeFile(dir.path() + "/stereo.wav", wav));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
			stemsOf({stemJson("stereo", "stereo.wav", 1000, sha256Of(wav).toUpper())}))));

		const auto problems = lmms::verifyStemBundle(bundlePath(dir));
		QCOMPARE(static_cast<int>(problems.size()), 1);
		if (problems.size() == 1)
		{
			checkProblem(problems[0], 0, "stereo",
				"stem 'stereo': sha256 " + sha256Of(wav) + " != " + sha256Of(wav).toUpper());
		}
	}

	// No "sha256" key, an empty one and a non-string one all give `invalid sha256`
	// and no digest problem.
	void a_stem_without_a_usable_sha256_string_is_reported_as_invalid()
	{
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = plainWav(pcm, 2, 44100, 16, 1000);
			QVERIFY(writeFile(dir.path() + "/stereo.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("stereo", "stereo.wav", 1000)})))); // no key
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "stereo", "stem 'stereo': invalid sha256");
			}
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = plainWav(pcm, 2, 44100, 16, 1000);
			QVERIFY(writeFile(dir.path() + "/stereo.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				stemsOf({stemJson("stereo", "stereo.wav", 1000, QString(""))})))); // empty
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "stereo", "stem 'stereo': invalid sha256");
			}
		}
		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QByteArray wav = plainWav(pcm, 2, 44100, 16, 1000);
			QVERIFY(writeFile(dir.path() + "/stereo.wav", wav));
			QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, 1000,
				QByteArray("{\"name\": \"stereo\", \"file\": \"stereo.wav\", \"frames\": 1000,"
					" \"sha256\": 5}")))); // not a string
			const auto problems = lmms::verifyStemBundle(bundlePath(dir));
			QCOMPARE(static_cast<int>(problems.size()), 1);
			if (problems.size() == 1)
			{
				checkProblem(problems[0], 0, "stereo", "stem 'stereo': invalid sha256");
			}
		}
	}

	// Frames come from the declared `data ` size: a file truncated below what it
	// declares, whose digest matches the truncated bytes, verifies clean.
	void frames_come_from_the_declared_data_size()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QByteArray wav = plainWav(pcm, 1, 8000, 16, 100); // declares 200 data bytes
		wav.chop(wav.size() - 150);                       // truncated file
		QVERIFY(writeFile(dir.path() + "/cut.wav", wav));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(8000, 1, 100,
			stemsOf({stemJson("cut", "cut.wav", 100, sha256Of(wav))}))));
		QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);
	}

	// A relative bundle path is used exactly as given, with the stems next to it.
	void a_relative_bundle_path_is_read_with_the_stems_next_to_it()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(QDir(dir.path()).mkpath("sub"));
		const QByteArray wav = plainWav(pcm, 2, 44100, 16, 1000);
		QVERIFY(writeFile(dir.path() + "/sub/stereo.wav", wav));
		QVERIFY(writeFile(dir.path() + "/sub/stems.json", bundleJson(44100, 2, 1000,
			stemsOf({stemJson("stereo", "stereo.wav", 1000, sha256Of(wav))}))));

		const QString old = QDir::currentPath();
		QVERIFY(QDir::setCurrent(dir.path()));
		const auto problems = lmms::verifyStemBundle("sub/stems.json");
		QVERIFY(QDir::setCurrent(old));
		QCOMPARE(static_cast<int>(problems.size()), 0);
	}

	// A stem of about 20 MB verifies clean; flipping one byte in its middle gives
	// exactly the sha256 problem.
	void a_large_stem_file_verifies_and_one_flipped_byte_is_reported()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const qint64 frames = 5000000; // stereo 16 bit: 20 MB of audio data
		const QByteArray wav = plainWav(pcm, 2, 44100, 16, frames);
		QCOMPARE(quint64(wav.size()), quint64(20000000) + 44);
		const QString written = sha256Of(wav);
		QVERIFY(writeFile(dir.path() + "/big.wav", wav));
		QVERIFY(writeFile(bundlePath(dir), bundleJson(44100, 2, frames,
			stemsOf({stemJson("big", "big.wav", frames, written)}))));
		QCOMPARE(static_cast<int>(lmms::verifyStemBundle(bundlePath(dir)).size()), 0);

		QFile file(dir.path() + "/big.wav");
		QVERIFY(file.open(QIODevice::ReadWrite));
		const qint64 middle = file.size() / 2;
		QVERIFY(file.seek(middle));
		const QByteArray byte = file.peek(1);
		QVERIFY2(byte.size() == 1, "could not read the middle byte");
		QVERIFY(file.seek(middle));
		QVERIFY(file.putChar(byte.at(0) ^ 0x20));
		file.close();

		QFile again(dir.path() + "/big.wav");
		QVERIFY(again.open(QIODevice::ReadOnly));
		const QString flipped = QString::fromLatin1(
			QCryptographicHash::hash(again.readAll(), QCryptographicHash::Sha256).toHex());

		const auto problems = lmms::verifyStemBundle(bundlePath(dir));
		QCOMPARE(static_cast<int>(problems.size()), 1);
		if (problems.size() == 1)
		{
			checkProblem(problems[0], 0, "big",
				"stem 'big': sha256 " + flipped + " != " + written);
		}
	}
};

QTEST_GUILESS_MAIN(StemIntegrityTest)
#include "StemIntegrityTest.moc"
