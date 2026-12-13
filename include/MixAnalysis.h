/*
 * MixAnalysis.h - one mix read-out per track (peak, rms, LUFS, clipping, ten
 *                 fixed bands) and which track pairs mask each other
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

#ifndef LMMS_MIX_ANALYSIS_H
#define LMMS_MIX_ANALYSIS_H

#include <optional>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QString>
#include <QStringList>

#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms {

struct MixBandMetrics
{
	QString label;                  // "<lower>-<upper>", e.g. "100-200"
	double power = 0.0;             // monoMeanPower of this band
	std::optional<double> db;       // 10 * log10(power), empty when power is 0
	double share = 0.0;             // power / sum of the ten powers, 0 when that sum is 0
};

struct MixTrackMetrics
{
	std::optional<double> peakDbFs;         // empty when the loudest sample is exactly 0
	std::optional<double> rmsDbFs;          // empty when the mono rms level is exactly 0
	std::optional<double> integratedLufs;   // as measureLoudness answers; may be empty
	f_cnt_t clippedSamples = 0;             // left + right clipped samples
	std::vector<MixBandMetrics> bands;      // the ten fixed bands, ascending
};

struct MaskingPair
{
	QString a;              // name of the earlier track
	QString b;              // name of the later track
	QStringList bands;      // labels of the masking bands, ascending band order
};

/**
	\brief Measures one track's mix read-out over `frames` frames of a stereo
	buffer: sample peak and mono rms level in dBFS, integrated loudness per
	BS.1770-4, the clipped sample count of both channels, and the mean power of
	the ten fixed bands 20-50, 50-100, 100-200, ..., 12800-20000 Hz in the mono
	mix, each with its dB value and its share of the ten powers.
	`peakDbFs` is the loudest sample of EITHER channel, `rmsDbFs` one mono level
	from the two channels' power - never the mean of their dB values. A band's
	`db` is empty exactly when its `power` is 0. Refused, returning nothing, are a
	null `buffer`, `frames` 0 and a `sampleRate` other than 44100 and 48000; a
	silent, a very short and a clipping buffer are all measured. The buffer is
	only read, no engine is needed and no state survives a call. Values are
	returned unrounded; only the JSON rounds.
*/
LMMS_EXPORT auto mixTrackMetrics(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate) -> std::optional<MixTrackMetrics>;

/**
	\brief Which tracks mask each other, per band and by index.
	Two tracks `i < j` mask each other in a band when both have `share` at or
	above 0.20 there, both have a `db` present and at or above -60.0, and their
	two `db` values differ by at most 6.0. One entry per pair with at least one
	such band, in i-then-j order and not sorted by name, listing every qualifying
	band label of that pair in ascending band order and taken from track `i`.
*/
LMMS_EXPORT auto maskingPairs(const std::vector<std::pair<QString, MixTrackMetrics>>& tracks)
	-> std::vector<MaskingPair>;

/// One track as one compact JSON line: doubles to 2 decimals, shares to 3,
/// an empty optional as null. Byte-equal for equal input.
LMMS_EXPORT QByteArray mixTrackJson(const QString& name, const MixTrackMetrics& metrics);

/// The pairs as one compact JSON array, in the order of the vector; `[]` for
/// none. Byte-equal for equal input.
LMMS_EXPORT QByteArray maskingPairsJson(const std::vector<MaskingPair>& pairs);

} // namespace lmms

#endif // LMMS_MIX_ANALYSIS_H
