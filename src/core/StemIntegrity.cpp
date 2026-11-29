/*
 * StemIntegrity.cpp - verify the stem files of a stem bundle ("stems.json")
 *                     against the sample rate, channel count, frame count and
 *                     sha256 the bundle claims for them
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

#include "StemIntegrity.h"

#include <cstring>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

#include "StemBundle.h"

namespace {

quint32 littleEndian32(const char* bytes)
{
	return quint32(uchar(bytes[0]))
		| (quint32(uchar(bytes[1])) << 8)
		| (quint32(uchar(bytes[2])) << 16)
		| (quint32(uchar(bytes[3])) << 24);
}

quint16 littleEndian16(const char* bytes)
{
	return quint16(uchar(bytes[0])) | (quint16(uchar(bytes[1])) << 8);
}

// Reads exactly `count` bytes starting at `position`; false if the file ends first.
bool readAt(QFile& file, qint64 position, char* bytes, qint64 count)
{
	if (!file.seek(position))
	{
		return false;
	}
	qint64 read = 0;
	while (read < count)
	{
		const qint64 chunk = file.read(bytes + read, count - read);
		if (chunk <= 0)
		{
			return false;
		}
		read += chunk;
	}
	return true;
}

// The shape a WAVE file's own header declares - the sample rate, the channel
// count and the frame count, all straight from the header, no audio decoded.
struct WavShape
{
	quint32 sampleRate = 0;
	quint16 channels = 0;
	qint64 frames = 0;
};

/**
	\brief Reads a stem file's shape from its RIFF/WAVE header.
	\param file The stem file, opened read-only; left at an unspecified position.
	\param shape Set to the declared shape if the header is readable.
	\return False if the walk ends without both a usable `fmt ` and a `data`
		chunk, or if the block align the header implies is 0.
*/
bool readWavShape(QFile& file, WavShape* shape)
{
	char riff[12];
	if (!readAt(file, 0, riff, 12) || std::memcmp(riff, "RIFF", 4) != 0
		|| std::memcmp(riff + 8, "WAVE", 4) != 0)
	{
		return false;
	}

	bool haveFormat = false;
	bool haveData = false;
	quint32 sampleRate = 0;
	quint16 channels = 0;
	quint16 bitsPerSample = 0;
	quint32 dataSize = 0;

	qint64 position = 12;
	while (!haveFormat || !haveData)
	{
		char header[8];
		if (!readAt(file, position, header, 8))
		{
			break;
		}
		const quint32 size = littleEndian32(header + 4);
		// The first usable `fmt ` and the first `data ` win; later ones are ignored.
		if (!haveFormat && std::memcmp(header, "fmt ", 4) == 0 && size >= 16)
		{
			// Only the first 16 body bytes matter; a `fmt ` declaring more than
			// that is fine as long as those 16 are actually in the file.
			char format[16];
			if (!readAt(file, position + 8, format, 16))
			{
				break;
			}
			sampleRate = littleEndian32(format + 4);
			channels = littleEndian16(format + 2);
			bitsPerSample = littleEndian16(format + 14);
			haveFormat = true;
		}
		else if (!haveData && std::memcmp(header, "data", 4) == 0)
		{
			// The declared size is the size of the audio data, whether or not
			// that many body bytes fit in the file.
			dataSize = size;
			haveData = true;
		}
		// Chunk bodies are skipped by seeking, never read; an odd-sized body is
		// always followed by exactly one pad byte.
		position += 8 + qint64(size) + (qint64(size) & 1);
	}

	if (!haveFormat || !haveData)
	{
		return false;
	}
	// The block align as WAV defines it; the field of the same name in the
	// header is never read. A block align of 0 must never divide.
	const quint64 blockAlign = quint64(channels) * quint64(bitsPerSample) / 8;
	if (blockAlign == 0)
	{
		return false;
	}

	shape->sampleRate = sampleRate;
	shape->channels = channels;
	shape->frames = qint64(dataSize) / qint64(blockAlign);
	return true;
}

} // namespace

namespace lmms {

std::vector<StemIntegrityProblem> verifyStemBundle(const QString& path)
{
	std::vector<StemIntegrityProblem> problems;

	QString error;
	const auto bundle = loadStemBundle(path, &error);
	if (!bundle)
	{
		problems.push_back({-1, QString(), error});
		return problems;
	}

	// The bundle file is read a second time: loadStemBundle() sorts the stems by
	// name and has no place to keep a stem's "sha256".
	QFile bundleFile(path);
	if (!bundleFile.open(QIODevice::ReadOnly))
	{
		return problems;
	}
	const QJsonDocument document = QJsonDocument::fromJson(bundleFile.readAll());
	if (!document.isObject())
	{
		return problems;
	}
	const QJsonArray stems = document.object().value("stems").toArray();

	const QDir bundleDir = QFileInfo(path).absoluteDir();
	for (int i = 0; i < stems.size(); ++i)
	{
		const QJsonObject stem = stems.at(i).toObject();
		const QString name = stem.value("name").toString();
		const QString filePath = bundleDir.absoluteFilePath(stem.value("file").toString());
		const QString prefix = "stem '" + name + "': ";

		QFile file(filePath);
		WavShape shape;
		if (!file.open(QIODevice::ReadOnly) || !readWavShape(file, &shape))
		{
			problems.push_back({i, name, prefix + "not a readable WAV file " + filePath});
			continue;
		}

		if (qint64(shape.sampleRate) != qint64(bundle->sampleRate))
		{
			problems.push_back({i, name, prefix + "sample_rate " + QString::number(shape.sampleRate)
				+ " != " + QString::number(bundle->sampleRate)});
		}
		if (int(shape.channels) != bundle->channels)
		{
			problems.push_back({i, name, prefix + "channels " + QString::number(shape.channels)
				+ " != " + QString::number(bundle->channels)});
		}
		if (shape.frames != bundle->frames)
		{
			problems.push_back({i, name, prefix + "frames " + QString::number(shape.frames)
				+ " != " + QString::number(bundle->frames)});
		}

		const QJsonValue sha256 = stem.value("sha256");
		if (!sha256.isString() || sha256.toString().isEmpty())
		{
			problems.push_back({i, name, prefix + "invalid sha256"});
			continue;
		}
		file.seek(0); // the header walk left the read position inside the file
		QCryptographicHash hash(QCryptographicHash::Sha256);
		hash.addData(&file);
		const QString digest = QString::fromLatin1(hash.result().toHex());
		if (digest != sha256.toString())
		{
			problems.push_back({i, name, prefix + "sha256 " + digest + " != " + sha256.toString()});
		}
	}

	return problems;
}

} // namespace lmms
