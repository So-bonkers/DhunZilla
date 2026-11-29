/*
 * StemResidualTest.cpp - unit tests for lmms::writeStemResidual() and
 *                        lmms::addResidualAndOriginalTracks()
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QString>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "Engine.h"
#include "Mixer.h"
#include "PathUtil.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StemBundle.h"
#include "StemImport.h"
#include "Track.h"

namespace {

/* Fixtures are 16-bit PCM WAVs: every decoded sample is a multiple of 1/32768,
   so adding and subtracting them in float is exact. */

void append16(QByteArray& out, quint16 value)
{
	out.append(char(value & 0xff));
	out.append(char((value >> 8) & 0xff));
}

void append32(QByteArray& out, quint32 value)
{
	out.append(char(value & 0xff));
	out.append(char((value >> 8) & 0xff));
	out.append(char((value >> 16) & 0xff));
	out.append(char((value >> 24) & 0xff));
}

quint16 read16(const QByteArray& data, int at)
{
	return quint16(quint8(data[at])) | (quint16(quint8(data[at + 1])) << 8);
}

quint32 read32(const QByteArray& data, int at)
{
	return quint32(quint8(data[at])) | (quint32(quint8(data[at + 1])) << 8)
		| (quint32(quint8(data[at + 2])) << 16) | (quint32(quint8(data[at + 3])) << 24);
}

//! A deterministic sample in [-1, 1], different for every frame, channel and
//! stream, so a wrong channel, a wrong frame or a copied file all show up.
float sampleAt(std::int64_t frame, int channel, int stream)
{
	const int value = int(frame * 13 + channel * 7 + stream * 31) % 97 - 48;
	return float(value) / 48.f;
}

qint16 quantize(float sample)
{
	return qint16(std::lround(std::clamp(sample, -1.f, 1.f) * 32767.f));
}

//! Writes a `channels` channel, 16-bit PCM, `sampleRate` Hz WAV of `frames`
//! frames, holding sampleAt(frame, channel, stream) - decodable by LMMS's own
//! sample loader, which upmixes mono to stereo.
bool writeWav(const QString& path, int sampleRate, int channels, int frames, int stream)
{
	QByteArray out;

	const quint32 rate = quint32(sampleRate);
	const quint32 dataSize = quint32(frames) * quint32(channels) * 2;

	out.append("RIFF", 4);
	append32(out, 36 + dataSize);
	out.append("WAVE", 4);
	out.append("fmt ", 4);
	append32(out, 16); // fmt chunk size
	append16(out, 1); // PCM
	append16(out, quint16(channels));
	append32(out, rate);
	append32(out, rate * quint32(channels) * 2); // byte rate
	append16(out, quint16(channels * 2)); // block align
	append16(out, 16); // bits per sample
	out.append("data", 4);
	append32(out, dataSize);
	for (int frame = 0; frame < frames; ++frame)
	{
		for (int channel = 0; channel < channels; ++channel)
		{
			append16(out, quint16(quantize(sampleAt(frame, channel, stream))));
		}
	}

	QFile file(path);
	if (!file.open(QIODevice::WriteOnly))
	{
		return false;
	}
	file.write(out);
	return true;
}

//! The sample written by writeWav() as LMMS's loader sees it: 16-bit PCM
//! decodes to the integer value over 32768.
float decodedSample(std::int64_t frame, int channel, int stream)
{
	return float(quantize(sampleAt(frame, channel, stream))) / 32768.f;
}

//! What writeStemResidual() has to hold: the source minus the stems of the
//! given streams, per channel, at the source's frame count.
std::vector<float> expectedResidual(int frames, int sourceStream,
	const std::vector<int>& stemStreams)
{
	std::vector<float> expected;
	expected.reserve(size_t(frames) * 2);
	for (int frame = 0; frame < frames; ++frame)
	{
		for (int channel = 0; channel < 2; ++channel)
		{
			float value = decodedSample(frame, channel, sourceStream);
			for (const int stream : stemStreams)
			{
				value -= decodedSample(frame, channel, stream);
			}
			expected.push_back(value);
		}
	}
	return expected;
}

struct WavContents
{
	quint32 chunkCount = 0;
	quint16 format = 0;
	quint16 channels = 0;
	quint32 sampleRate = 0;
	quint16 bitsPerSample = 0;
	quint32 dataBytes = 0;
	std::vector<float> samples;
};

//! Reads back a WAV file written by writeStemResidual() - its fmt fields and
//! its samples as 32-bit little-endian floats - without any library help, so
//! the file's own format is what gets checked.
bool readWav(const QString& path, WavContents* contents)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
	{
		return false;
	}
	const QByteArray data = file.readAll();
	if (data.size() < 12 || data.left(4) != "RIFF" || data.mid(8, 4) != "WAVE")
	{
		return false;
	}

	int position = 12;
	while (position + 8 <= data.size())
	{
		const QByteArray id = data.mid(position, 4);
		const quint32 size = read32(data, position + 4);
		const int body = position + 8;

		if (id == "fmt " && size >= 16 && body + 16 <= data.size())
		{
			contents->format = read16(data, body);
			contents->channels = read16(data, body + 2);
			contents->sampleRate = read32(data, body + 4);
			contents->bitsPerSample = read16(data, body + 14);
		}
		else if (id == "data")
		{
			contents->dataBytes = size;
			contents->samples.clear();
			for (quint32 i = 0; i + 4 <= size && body + int(i) + 4 <= data.size(); i += 4)
			{
				const quint32 bits = read32(data, body + int(i));
				float value = 0.f;
				std::memcpy(&value, &bits, sizeof(value));
				contents->samples.push_back(value);
			}
		}

		++contents->chunkCount;
		position = body + int(size) + int(size % 2); // chunks are word aligned
	}

	return true;
}

struct StemSpec
{
	QString name;
	QString filePath;
	int stream;
};

lmms::StemBundle makeBundle(const std::vector<StemSpec>& specs)
{
	lmms::StemBundle bundle;
	for (const auto& spec : specs)
	{
		lmms::StemBundleEntry entry;
		entry.name = spec.name;
		entry.filePath = spec.filePath;
		bundle.stems.push_back(entry);
	}
	return bundle;
}

bool writeFile(const QString& path, const QByteArray& content)
{
	QFile file(path);
	return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

} // namespace

class StemResidualTest : public QObject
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

	// The residual is source - sum(stems), per channel, and a stereo 32-bit
	// float WAV at the source's rate and frame count.
	void residualIsSourceMinusStems()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		const int frames = 44100;
		QVERIFY(writeWav(path + "/source.wav", 44100, 2, frames, 0));
		QVERIFY(writeWav(path + "/drums.wav", 44100, 2, frames, 1));
		QVERIFY(writeWav(path + "/bass.wav", 44100, 2, frames, 2));
		QVERIFY(writeWav(path + "/keys.wav", 44100, 2, frames, 3));

		const auto bundle = makeBundle({
			{"drums", path + "/drums.wav", 1},
			{"bass", path + "/bass.wav", 2},
			{"keys", path + "/keys.wav", 3},
		});

		const QString residualPath = path + "/out_residual.wav";
		QString error;
		QVERIFY2(writeStemResidual(bundle, path + "/source.wav", residualPath, &error),
			error.toUtf8().constData());
		QVERIFY(error.isEmpty());

		WavContents written;
		QVERIFY(readWav(residualPath, &written));
		QCOMPARE(written.format, quint16(3)); // 32-bit float IEEE
		QCOMPARE(written.channels, quint16(2));
		QCOMPARE(written.sampleRate, quint32(44100));
		QCOMPARE(written.bitsPerSample, quint16(32));
		QCOMPARE(written.samples.size(), size_t(frames) * 2);

		// sample by sample, never clamped
		const auto expected = expectedResidual(frames, 0, {1, 2, 3});
		QCOMPARE(written.samples.size(), expected.size());
		for (std::size_t i = 0; i < expected.size(); ++i)
		{
			QCOMPARE(written.samples[i], expected[i]);
		}
	}

	// A mono source and mono stems still give a stereo residual: LMMS's sample
	// loader upmixes mono to stereo, so both channels hold the same difference.
	void monoFixturesGiveStereoResidual()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		const int frames = 2048;
		QVERIFY(writeWav(path + "/source.wav", 44100, 1, frames, 0));
		QVERIFY(writeWav(path + "/drums.wav", 44100, 1, frames, 1));

		const auto bundle = makeBundle({{"drums", path + "/drums.wav", 1}});
		const QString residualPath = path + "/out_residual.wav";
		QString error;
		QVERIFY2(writeStemResidual(bundle, path + "/source.wav", residualPath, &error),
			error.toUtf8().constData());

		WavContents written;
		QVERIFY(readWav(residualPath, &written));
		QCOMPARE(written.channels, quint16(2));
		QCOMPARE(written.samples.size(), size_t(frames) * 2);
		for (int frame = 0; frame < frames; ++frame)
		{
			const float expected = decodedSample(frame, 0, 0) - decodedSample(frame, 0, 1);
			QCOMPARE(written.samples[size_t(frame) * 2], expected);
			QCOMPARE(written.samples[size_t(frame) * 2 + 1], expected);
		}
	}

	// An empty bundle writes a residual equal to the source.
	void emptyBundleCopiesSource()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		const int frames = 22050;
		QVERIFY(writeWav(path + "/source.wav", 44100, 2, frames, 0));

		const StemBundle bundle;
		const QString residualPath = path + "/out_residual.wav";
		QString error;
		QVERIFY2(writeStemResidual(bundle, path + "/source.wav", residualPath, &error),
			error.toUtf8().constData());

		WavContents written;
		QVERIFY(readWav(residualPath, &written));
		QCOMPARE(written.samples.size(), size_t(frames) * 2);
		for (int frame = 0; frame < frames; ++frame)
		{
			for (int channel = 0; channel < 2; ++channel)
			{
				QCOMPARE(written.samples[size_t(frame) * 2 + size_t(channel)],
					decodedSample(frame, channel, 0));
			}
		}
	}

	// +0.9 minus -0.9 has to come out as +1.8: the residual is not clamped,
	// otherwise it would not close the gap to the source.
	void residualIsNotClamped()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		const int frames = 512;

		// fixed, non-fixture values: +0.9 and -0.9
		auto writeConstant = [](const QString& file, qint16 value) {
			QByteArray out;
			const quint32 dataSize = quint32(frames) * 2;
			out.append("RIFF", 4);
			append32(out, 36 + dataSize);
			out.append("WAVE", 4);
			out.append("fmt ", 4);
			append32(out, 16);
			append16(out, 1); // PCM
			append16(out, 1); // mono
			append32(out, 44100);
			append32(out, 44100 * 2);
			append16(out, 2);
			append16(out, 16);
			out.append("data", 4);
			append32(out, dataSize);
			for (int frame = 0; frame < frames; ++frame)
			{
				append16(out, quint16(value));
			}
			QFile fileOut(file);
			return fileOut.open(QIODevice::WriteOnly) && fileOut.write(out) == out.size();
		};
		QVERIFY(writeConstant(path + "/source.wav", 29490)); // +0.9
		QVERIFY(writeConstant(path + "/keys.wav", -29490)); // -0.9

		const auto bundle = makeBundle({{"keys", path + "/keys.wav", 0}});
		const QString residualPath = path + "/out_residual.wav";
		QString error;
		QVERIFY2(writeStemResidual(bundle, path + "/source.wav", residualPath, &error),
			error.toUtf8().constData());

		WavContents written;
		QVERIFY(readWav(residualPath, &written));
		QCOMPARE(written.samples.size(), size_t(frames) * 2);
		for (const float sample : written.samples)
		{
			QCOMPARE(sample, 2.f * 29490.f / 32768.f); // = 1.800018..., not 1.0
			QVERIFY2(sample > 1.7f, QString::number(sample).toUtf8().constData());
		}
	}

	// Rate and frame count come from the source file: a 48000 Hz source with
	// 48000 Hz stems gives a 48000 Hz residual of the same frame count.
	void residualKeepsTheSourceRate()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		const int frames = 48000;
		QVERIFY(writeWav(path + "/source.wav", 48000, 2, frames, 0));
		QVERIFY(writeWav(path + "/drums.wav", 48000, 2, frames, 1));

		const auto bundle = makeBundle({{"drums", path + "/drums.wav", 1}});
		const QString residualPath = path + "/out_residual.wav";
		QString error;
		QVERIFY2(writeStemResidual(bundle, path + "/source.wav", residualPath, &error),
			error.toUtf8().constData());

		WavContents written;
		QVERIFY(readWav(residualPath, &written));
		QCOMPARE(written.sampleRate, quint32(48000));
		QCOMPARE(written.dataBytes, quint32(frames) * 2 * 4);
		QCOMPARE(written.samples.size(), size_t(frames) * 2);

		const auto expected = expectedResidual(frames, 0, {1});
		for (std::size_t i = 0; i < expected.size(); ++i)
		{
			QCOMPARE(written.samples[i], expected[i]);
		}
	}

	// Two tracks are appended after the existing ones: "residual" playing,
	// "original mix" muted, each on its own new channel named after the track,
	// each with one auto-resized clip at position 0.
	void addsResidualAndMutedOriginalMix()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		QVERIFY(writeWav(path + "/residual.wav", 44100, 2, 22050, 4));
		QVERIFY(writeWav(path + "/source.wav", 44100, 2, 22050, 0));

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = Engine::mixer()->numChannels();

		QCOMPARE(addResidualAndOriginalTracks(path + "/residual.wav",
			path + "/source.wav", song), 2);

		const QString names[2] = {"residual", "original mix"};
		const QString files[2] = {path + "/residual.wav", path + "/source.wav"};
		const bool muted[2] = {false, true};

		const auto& tracks = song->tracks();
		QCOMPARE(static_cast<int>(tracks.size()), tracksBefore + 2);
		for (int i = 0; i < 2; ++i)
		{
			Track* track = tracks[tracksBefore + i];
			QCOMPARE(static_cast<int>(track->type()), static_cast<int>(Track::Type::Sample));
			QCOMPARE(track->name(), names[i]);
			QCOMPARE(track->isMuted(), muted[i]);

			auto sampleTrack = static_cast<SampleTrack*>(track);
			const int channelIndex = channelsBefore + i;
			QCOMPARE(sampleTrack->mixerChannelModel()->value(), channelIndex);
			MixerChannel* channel = Engine::mixer()->mixerChannel(channelIndex);
			QCOMPARE(channel->m_name, names[i]);
			QCOMPARE(static_cast<int>(channel->m_sends.size()), 1);
			QCOMPARE(int(channel->m_sends.front()->receiverIndex()), 0);

			QCOMPARE(track->numOfClips(), 1);
			auto clip = static_cast<SampleClip*>(track->getClips().front());
			QCOMPARE(clip->startPosition().getTicks(), 0);
			QCOMPARE(PathUtil::toAbsolute(clip->sampleFile()),
				PathUtil::toAbsolute(files[i]));
			QVERIFY(clip->getAutoResize());
			QCOMPARE(clip->length().getTicks(), clip->sampleLength().getTicks());
			QVERIFY(clip->length().getTicks() > 0);
		}
	}

	// An existing residual path - file or directory - is an error before
	// anything is read, and the existing file keeps its content.
	void neverOverwritesAnExistingResidual()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		const StemBundle bundle;

		const QString existingFile = path + "/out_residual.wav";
		QVERIFY(writeFile(existingFile, "old content"));
		QString error;
		QVERIFY(!writeStemResidual(bundle, path + "/source.wav", existingFile, &error));
		QCOMPARE(error, QString("residual file %1 already exists").arg(existingFile));
		{
			QFile kept(existingFile);
			QVERIFY(kept.open(QIODevice::ReadOnly));
			QCOMPARE(kept.readAll(), QByteArray("old content"));
		}

		const QString existingDir = path + "/a_directory";
		QVERIFY(QDir(path).mkpath(existingDir));
		error.clear();
		QVERIFY(!writeStemResidual(bundle, path + "/source.wav", existingDir, &error));
		QCOMPARE(error, QString("residual file %1 already exists").arg(existingDir));
	}

	// A source that cannot be read wins over every stem problem.
	void sourceProblems()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		QVERIFY(writeFile(path + "/not_audio.txt", "just text, no audio header\n"));
		QVERIFY(QDir(path).mkpath(path + "/a_directory"));
		// a stem that would fail too - the source error has to win
		QVERIFY(writeFile(path + "/keys.wav", "just text, no audio header\n"));
		const auto bundle = makeBundle({{"keys", path + "/keys.wav", 0}});

		const std::vector<QString> badSources = {
			path + "/missing.wav",
			path + "/a_directory",
			path + "/not_audio.txt",
		};
		for (const auto& source : badSources)
		{
			const QString residualPath = path + "/out_residual.wav";
			QString error;
			QVERIFY2(!writeStemResidual(bundle, source, residualPath, &error),
				source.toUtf8().constData());
			QCOMPARE(error, QString("cannot read source file %1").arg(source));
			QVERIFY(!QFile::exists(residualPath));
		}
	}

	// A stem that cannot be read, has another sample rate or another frame
	// count is named with its own message.
	void stemProblems()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		const int frames = 8192;
		QVERIFY(writeWav(path + "/source.wav", 44100, 2, frames, 0));
		QVERIFY(writeFile(path + "/broken.wav", "just text, no audio header\n"));
		QVERIFY(writeWav(path + "/slow.wav", 48000, 2, frames, 1));
		QVERIFY(writeWav(path + "/short.wav", 44100, 2, frames / 2, 2));

		struct Case
		{
			QString stem;
			QString message;
		};
		const std::vector<Case> cases = {
			{path + "/broken.wav", "cannot read stem file " + path + "/broken.wav"},
			{path + "/slow.wav", "stem keys has sample rate 48000 Hz, the source has 44100 Hz"},
			{path + "/short.wav", "stem keys has 4096 frames, the source has 8192 frames"},
		};
		for (const auto& testCase : cases)
		{
			const auto bundle = makeBundle({{"keys", testCase.stem, 0}});
			const QString residualPath = path + "/out_residual.wav";
			QString error;
			QVERIFY2(!writeStemResidual(bundle, path + "/source.wav", residualPath, &error),
				testCase.message.toUtf8().constData());
			QCOMPARE(error, testCase.message);
			QVERIFY(!QFile::exists(residualPath));
		}
	}

	// The checks run one stem at a time, in bundle order, rate before frame
	// count, and the source before any stem.
	void checkOrder()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		const int frames = 8192;
		QVERIFY(writeWav(path + "/source.wav", 44100, 2, frames, 0));
		QVERIFY(writeWav(path + "/short.wav", 44100, 2, frames / 2, 1));
		QVERIFY(writeWav(path + "/wrong_rate.wav", 48000, 2, frames / 2, 2));
		QVERIFY(writeFile(path + "/broken.wav", "just text, no audio header\n"));

		// an early stem's frame count beats a later stem that is not audio
		const auto frameCountWins = makeBundle({
			{"drums", path + "/short.wav", 1},
			{"keys", path + "/broken.wav", 0},
		});
		QString error;
		QVERIFY(!writeStemResidual(frameCountWins, path + "/source.wav",
			path + "/out1_residual.wav", &error));
		QCOMPARE(error, QString("stem drums has 4096 frames, the source has 8192 frames"));

		// the rate message comes before the frame count of the same stem
		const auto rateWins = makeBundle({{"keys", path + "/wrong_rate.wav", 2}});
		error.clear();
		QVERIFY(!writeStemResidual(rateWins, path + "/source.wav",
			path + "/out2_residual.wav", &error));
		QCOMPARE(error, QString("stem keys has sample rate 48000 Hz, the source has 44100 Hz"));

		// the residual path is checked before anything is read at all, so an
		// existing one wins over an unreadable source
		QVERIFY(writeFile(path + "/out3_residual.wav", "old content"));
		error.clear();
		QVERIFY(!writeStemResidual(frameCountWins, path + "/not_audio.txt",
			path + "/out3_residual.wav", &error));
		QCOMPARE(error, QString("residual file %1 already exists").arg(path + "/out3_residual.wav"));

		// the stems are checked before the output file is opened: a bad stem
		// beats an unwritable residual path
		error.clear();
		QVERIFY(!writeStemResidual(frameCountWins, path + "/source.wav",
			path + "/no_such_directory/out4_residual.wav", &error));
		QCOMPARE(error, QString("stem drums has 4096 frames, the source has 8192 frames"));
	}

	// A residual path that cannot be opened is the last check left.
	void unwritableResidualPath()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		const int frames = 4096;
		QVERIFY(writeWav(path + "/source.wav", 44100, 1, frames, 0));
		QVERIFY(writeWav(path + "/drums.wav", 44100, 1, frames, 1));
		const auto bundle = makeBundle({{"drums", path + "/drums.wav", 1}});

		const QString residualPath = path + "/no_such_directory/out_residual.wav";
		QString error;
		QVERIFY(!writeStemResidual(bundle, path + "/source.wav", residualPath, &error));
		QCOMPARE(error, QString("cannot write residual file %1").arg(residualPath));
		QVERIFY(!QDir(path + "/no_such_directory").exists());
	}

	// A null error pointer changes nothing but how the failure is reported.
	void failureWithoutAnErrorPointer()
	{
		using namespace lmms;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.path();
		const QString residualPath = path + "/out_residual.wav";

		QVERIFY(!writeStemResidual(StemBundle{}, path + "/missing.wav", residualPath, nullptr));
		QVERIFY(!QFile::exists(residualPath));

		QVERIFY(writeFile(residualPath, "old content"));
		QVERIFY(!writeStemResidual(StemBundle{}, path + "/missing.wav", residualPath, nullptr));
		{
			QFile kept(residualPath);
			QVERIFY(kept.open(QIODevice::ReadOnly));
			QCOMPARE(kept.readAll(), QByteArray("old content"));
		}
	}
};

QTEST_GUILESS_MAIN(StemResidualTest)

#include "StemResidualTest.moc"
