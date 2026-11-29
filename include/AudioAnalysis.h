/*
 * AudioAnalysis.h - peak, RMS, DC offset, clipping and silence statistics of
 *                   audio, per channel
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

#ifndef LMMS_AUDIO_ANALYSIS_H
#define LMMS_AUDIO_ANALYSIS_H

#include <array>
#include <optional>

#include <QString>

#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_constants.h"
#include "lmms_export.h"

namespace lmms {

struct ChannelLevels
{
	double peak = 0;                    // largest abs(sample)
	double rms = 0;                     // sqrt(mean(sample * sample))
	double dcOffset = 0;                // mean(sample)
	f_cnt_t clippedSamples = 0;         // samples with abs(sample) >= 1.0
	f_cnt_t longestClippedRun = 0;      // longest run of consecutive clipped samples
	f_cnt_t leadingSilentFrames = 0;    // silent samples counted from the first frame
	f_cnt_t trailingSilentFrames = 0;   // silent samples counted from the last frame
};

struct AudioLevels
{
	int sampleRate = 0;
	f_cnt_t frames = 0;
	double duration = 0;                        // frames / sampleRate, in seconds
	std::array<ChannelLevels, DEFAULT_CHANNELS> channels;   // [0] left, [1] right
};

/**
	\brief Measures the level statistics of `frames` frames of `buffer`, per channel.
	\param buffer The samples to measure; read only. May be null when `frames` is 0.
	\param frames Number of frames in `buffer`; reported back as given.
	\param sampleRate Sample rate to report; the statistics do not depend on it.
	\param silenceThreshold A sample is silent when abs(sample) < `silenceThreshold`,
		comparing in double. A threshold of 0 or less makes nothing silent.
	\return The statistics; all zeros for `frames` 0.
*/
LMMS_EXPORT AudioLevels analyzeSamples(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate, double silenceThreshold);

/**
	\brief Decodes an audio file with `SampleDecoder` and measures its levels.
	The file's own sample rate and the decoder's channel handling (mono up-mix,
	first two channels of anything wider) are what gets analyzed.
	\param filePath Path of the file, relative paths against the current directory.
	\param silenceThreshold See `analyzeSamples`.
	\return The statistics, or std::nullopt if the file cannot be decoded. A decoded
	file with zero frames is a successful analysis: a value with everything 0.
	Needs an initialized engine (`Engine::init(true)`), because the decoder does.
*/
LMMS_EXPORT std::optional<AudioLevels> analyzeSampleFile(const QString& filePath,
	double silenceThreshold);

} // namespace lmms

#endif // LMMS_AUDIO_ANALYSIS_H
