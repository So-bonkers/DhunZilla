/*
 * StemBundle.cpp - read and validate a stem bundle ("stems.json") written by
 *                  the DhunZilla AI sidecar next to its stem WAV files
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

#include "StemBundle.h"

#include <algorithm>
#include <cmath>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>

namespace {

// Largest accepted value of the "positive integers" of stems.json - 2^31 - 1.
constexpr double maxPositiveInt = 2147483647.0;

// True if `value` is a JSON number that is a whole number from 1 to
// 2147483647 inclusive; stores it in `out` if so.
bool positiveInt(const QJsonValue& value, qint64* out)
{
	if (!value.isDouble())
	{
		return false;
	}
	const double number = value.toDouble();
	if (number < 1 || number > maxPositiveInt || number != std::floor(number))
	{
		return false;
	}
	*out = static_cast<qint64>(number);
	return true;
}

} // namespace

namespace lmms {

std::optional<StemBundle> loadStemBundle(const QString& path, QString* error)
{
	auto fail = [error](const QString& message) -> std::optional<StemBundle>
	{
		if (error != nullptr)
		{
			*error = message;
		}
		return std::nullopt;
	};

	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
	{
		return fail("cannot read " + path);
	}
	const QByteArray content = file.readAll();

	QJsonParseError parseError;
	const QJsonDocument document = QJsonDocument::fromJson(content, &parseError);
	if (parseError.error != QJsonParseError::NoError || !document.isObject())
	{
		return fail("not a JSON object");
	}
	const QJsonObject root = document.object();

	const QJsonValue schema = root.value("schema");
	if (!schema.isDouble() || schema.toDouble() != 1.0)
	{
		const QString value = schema.isDouble()
			? QString::number(schema.toDouble())
			: QStringLiteral("missing");
		return fail("unsupported schema " + value + " (want 1)");
	}

	StemBundle bundle;
	qint64 number = 0;
	if (!positiveInt(root.value("sample_rate"), &number))
	{
		return fail("invalid sample_rate");
	}
	bundle.sampleRate = static_cast<int>(number);
	if (!positiveInt(root.value("channels"), &number))
	{
		return fail("invalid channels");
	}
	bundle.channels = static_cast<int>(number);
	if (!positiveInt(root.value("frames"), &number))
	{
		return fail("invalid frames");
	}
	bundle.frames = number;

	const QJsonValue stemsValue = root.value("stems");
	if (!stemsValue.isArray() || stemsValue.toArray().isEmpty())
	{
		return fail("no stems");
	}
	const QJsonArray stems = stemsValue.toArray();

	const QDir bundleDir = QFileInfo(path).absoluteDir();
	QSet<QString> seenNames;
	for (int i = 0; i < stems.size(); ++i)
	{
		const QJsonValue stemValue = stems.at(i);
		if (!stemValue.isObject())
		{
			return fail(QStringLiteral("stem %1: invalid name").arg(i));
		}
		const QJsonObject stem = stemValue.toObject();

		const QJsonValue nameValue = stem.value("name");
		if (!nameValue.isString() || nameValue.toString().isEmpty())
		{
			return fail(QStringLiteral("stem %1: invalid name").arg(i));
		}
		const QString name = nameValue.toString();

		const QJsonValue fileValue = stem.value("file");
		const QString fileName = fileValue.isString() ? fileValue.toString() : QString();
		if (fileName.isEmpty() || fileName.contains('/') || fileName.contains('\\')
			|| fileName == "." || fileName == "..")
		{
			return fail(QStringLiteral("stem %1: invalid file").arg(i));
		}

		if (seenNames.contains(name))
		{
			return fail("duplicate stem name '" + name + "'");
		}
		seenNames.insert(name);

		qint64 stemFrames = 0;
		const bool framesValid = positiveInt(stem.value("frames"), &stemFrames);
		if (!framesValid || stemFrames != bundle.frames)
		{
			const QString frames = framesValid
				? QString::number(stemFrames)
				: QStringLiteral("invalid");
			return fail("stem '" + name + "': frames " + frames
				+ " != " + QString::number(bundle.frames));
		}

		const QString filePath = bundleDir.absoluteFilePath(fileName);
		if (!QFileInfo(filePath).isFile())
		{
			return fail("stem '" + name + "': missing file " + filePath);
		}

		bundle.stems.push_back({name, filePath, stemFrames});
	}

	std::sort(bundle.stems.begin(), bundle.stems.end(),
		[](const StemBundleEntry& a, const StemBundleEntry& b)
		{
			return a.name < b.name;
		});

	return bundle;
}

} // namespace lmms
