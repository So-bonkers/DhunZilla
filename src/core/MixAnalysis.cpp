/*
 * MixAnalysis.cpp - one mix read-out per track and the masking rule over it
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

#include "MixAnalysis.h"

#include <algorithm>
#include <cmath>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "AudioAnalysis.h"
#include "BandEnergy.h"
#include "Loudness1770.h"

namespace lmms {

namespace {

// The ten fixed bands, as 11 ascending edges in Hz - both inside the Nyquist of
// 44100 and of 48000.
const std::vector<double>& bandEdges()
{
	static const std::vector<double> edges = {20.0, 50.0, 100.0, 200.0, 400.0, 800.0,
		1600.0, 3200.0, 6400.0, 12800.0, 20000.0};
	return edges;
}

// The three thresholds of the masking rule, compared inclusively.
constexpr double minShare = 0.20;
constexpr double minDb = -60.0;
constexpr double maxDbDifference = 6.0;

// Rounding of a published double, as ControlCatalog.cpp does it.
double rounded(double value, double factor)
{
	return qRound64(value * factor) / factor;
}

QJsonValue roundedValue(std::optional<double> value, double factor)
{
	return value.has_value() ? QJsonValue(rounded(*value, factor))
		: QJsonValue(QJsonValue::Null);
}

} // namespace


auto mixTrackMetrics(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate) -> std::optional<MixTrackMetrics>
{
	if (buffer == nullptr || frames == 0
		|| (sampleRate != 44100 && sampleRate != 48000))
	{
		return std::nullopt;
	}

	MixTrackMetrics metrics;
	const auto levels = analyzeSamples(buffer, frames, sampleRate, 0.0);

	const double peak = std::max(levels.channels[0].peak, levels.channels[1].peak);
	if (peak > 0.0)
	{
		metrics.peakDbFs = 20.0 * std::log10(peak);
	}
	// One mono level out of the two channels' power, not the mean of their rms
	// values and not the mean of their dB values.
	const double monoRms = std::sqrt((levels.channels[0].rms * levels.channels[0].rms
		+ levels.channels[1].rms * levels.channels[1].rms) / 2.0);
	if (monoRms > 0.0)
	{
		metrics.rmsDbFs = 20.0 * std::log10(monoRms);
	}
	metrics.clippedSamples = levels.channels[0].clippedSamples
		+ levels.channels[1].clippedSamples;
	// A stereo SampleFrame is already two contiguous floats per frame.
	metrics.integratedLufs
		= measureLoudness(buffer[0].data(), frames, 2, sampleRate).integratedLufs;

	const auto energies = bandEnergies(buffer, frames, sampleRate, bandEdges());
	if (energies)
	{
		double totalPower = 0.0;
		for (const auto& band : energies->bands)
		{
			totalPower += band.monoMeanPower;
		}
		for (std::size_t band = 0; band < energies->bands.size(); ++band)
		{
			MixBandMetrics entry;
			entry.label = QString::number(static_cast<int>(bandEdges()[band]))
				+ '-' + QString::number(static_cast<int>(bandEdges()[band + 1]));
			entry.power = energies->bands[band].monoMeanPower;
			if (entry.power > 0.0)
			{
				entry.db = 10.0 * std::log10(entry.power);
			}
			entry.share = totalPower > 0.0 ? entry.power / totalPower : 0.0;
			metrics.bands.push_back(entry);
		}
	}
	return metrics;
}

auto maskingPairs(const std::vector<std::pair<QString, MixTrackMetrics>>& tracks)
	-> std::vector<MaskingPair>
{
	std::vector<MaskingPair> pairs;
	for (std::size_t i = 0; i < tracks.size(); ++i)
	{
		for (std::size_t j = i + 1; j < tracks.size(); ++j)
		{
			const auto& first = tracks[i].second.bands;
			const auto& second = tracks[j].second.bands;
			MaskingPair pair;
			pair.a = tracks[i].first;
			pair.b = tracks[j].first;
			// Bands are compared by index; the shorter list decides the range.
			for (std::size_t band = 0; band < std::min(first.size(), second.size()); ++band)
			{
				const auto& a = first[band];
				const auto& b = second[band];
				if (!a.db.has_value() || !b.db.has_value()
					|| a.share < minShare || b.share < minShare
					|| *a.db < minDb || *b.db < minDb
					|| std::fabs(*a.db - *b.db) > maxDbDifference)
				{
					continue;
				}
				pair.bands << a.label;
			}
			if (!pair.bands.isEmpty())
			{
				pairs.push_back(pair);
			}
		}
	}
	return pairs;
}

QByteArray mixTrackJson(const QString& name, const MixTrackMetrics& metrics)
{
	QJsonObject track;
	track.insert("name", name);
	track.insert("peakDbFs", roundedValue(metrics.peakDbFs, 100.0));
	track.insert("rmsDbFs", roundedValue(metrics.rmsDbFs, 100.0));
	track.insert("lufs", roundedValue(metrics.integratedLufs, 100.0));
	track.insert("clippedSamples", static_cast<qlonglong>(metrics.clippedSamples));
	track.insert("clips", metrics.clippedSamples > 0);

	QJsonArray bands;
	for (const auto& band : metrics.bands)
	{
		QJsonObject entry;
		entry.insert("hz", band.label);
		entry.insert("db", roundedValue(band.db, 100.0));
		entry.insert("share", rounded(band.share, 1000.0));
		bands.append(entry);
	}
	track.insert("bands", bands);

	return QJsonDocument(track).toJson(QJsonDocument::Compact);
}

QByteArray maskingPairsJson(const std::vector<MaskingPair>& pairs)
{
	QJsonArray array;
	for (const auto& pair : pairs)
	{
		QJsonObject entry;
		entry.insert("a", pair.a);
		entry.insert("b", pair.b);
		QJsonArray bands;
		for (const QString& label : pair.bands)
		{
			bands.append(label);
		}
		entry.insert("bands", bands);
		array.append(entry);
	}
	return QJsonDocument(array).toJson(QJsonDocument::Compact);
}

} // namespace lmms
