/*
 * EstimatePitchTrackTest.cpp - unit tests for lmms::estimatePitchTrack()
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>
#include <random>
#include <utility>
#include <vector>

#include "EstimatePitchTrack.h"
#include "SampleFrame.h"

namespace {

using lmms::estimatePitchTrack;
using lmms::f_cnt_t;
using lmms::PitchEntry;
using lmms::PitchTrack;
using lmms::sample_t;
using lmms::SampleFrame;

// Rule 2: the geometry is fixed - a 2048-frame frame with a 512-frame hop.
constexpr auto frameFrames = 2048;
constexpr auto hopFrames = 512;

// Rule 8: the judged range, both edges included.
constexpr auto lowestJudgedHz = 50.0;
constexpr auto highestJudgedHz = 1000.0;

// The two specified sample rates.
constexpr std::array<int, 2> rates = {44100, 48000};

// Tolerances of the worked examples: cent tolerances are the task file's, the
// absolute ones are for the rows that state an exact frequency.
constexpr double fiveCents = 5.0;
constexpr double oneCent = 1.0;
constexpr double exactHz = 1e-6;

// The seed of the noise fixture: fixed, so "noise" means the same noise in
// every run of this test.
constexpr auto noiseSeed = 20261201u;


// The interval between two frequencies in cents.
double cents(double frequencyHz, double referenceHz)
{
	return 1200.0 * std::log2(frequencyHz / referenceHz);
}


// `frames` frames of a sine at `frequencyHz`, `leftAmplitude` in the left
// channel and `rightAmplitude` in the right one, silent before buffer frame
// `startFrame`. Every fixture of this test is generated here or below - never
// read from a file.
std::vector<SampleFrame> tone(f_cnt_t frames, int sampleRate, double frequencyHz,
	double leftAmplitude, double rightAmplitude, f_cnt_t startFrame = 0)
{
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		if (n < startFrame)
		{
			buffer[n] = SampleFrame(0.0f, 0.0f);
			continue;
		}
		const auto sine = std::sin(2.0 * std::numbers::pi * frequencyHz
			* static_cast<double>(n) / static_cast<double>(sampleRate));
		buffer[n] = SampleFrame(static_cast<sample_t>(leftAmplitude * sine),
			static_cast<sample_t>(rightAmplitude * sine));
	}
	return buffer;
}

// A tone of `leftAmplitude` in one channel and nothing in the other.
std::vector<SampleFrame> oneChannelTone(f_cnt_t frames, int sampleRate,
	double frequencyHz, double amplitude, int channel)
{
	return tone(frames, sampleRate, frequencyHz,
		channel == 0 ? amplitude : 0.0, channel == 1 ? amplitude : 0.0);
}


// A `harmonics`-harmonic sawtooth-like voice at `fundamentalHz`, harmonic k at
// amplitude `amplitude` / k: a bright voice, whose fundamental is still the
// period of the samples.
std::vector<SampleFrame> sawtooth(f_cnt_t frames, int sampleRate,
	double fundamentalHz, int harmonics, double amplitude)
{
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		const auto t = static_cast<double>(n) / static_cast<double>(sampleRate);
		auto sum = 0.0;
		for (int k = 1; k <= harmonics; ++k)
		{
			sum += std::sin(2.0 * std::numbers::pi * fundamentalHz
				* static_cast<double>(k) * t) / static_cast<double>(k);
		}
		const auto value = static_cast<sample_t>(amplitude * sum);
		buffer[n] = SampleFrame(value, value);
	}
	return buffer;
}


// Two sine partials at `firstHz` and `secondHz`, `firstWeight` and
// `secondWeight` loud, in both channels.
std::vector<SampleFrame> dyad(f_cnt_t frames, int sampleRate, double firstHz,
	double secondHz, double firstWeight, double secondWeight)
{
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		const auto t = static_cast<double>(n) / static_cast<double>(sampleRate);
		const auto value = static_cast<sample_t>(firstWeight
			* std::sin(2.0 * std::numbers::pi * firstHz * t)
			+ secondWeight * std::sin(2.0 * std::numbers::pi * secondHz * t));
		buffer[n] = SampleFrame(value, value);
	}
	return buffer;
}


// A note whose frequency rises exponentially from `firstHz` to `secondHz` over
// `durationSeconds`, phase-integrated so that the sample-to-sample rate really
// is the instantaneous frequency: with k = ln(f1 / f0) / T the phase is
// 2 * pi * f0 / k * (exp(k * t) - 1) and the frequency at t is f0 * exp(k * t).
double glideFrequencyAt(double t, double firstHz, double secondHz,
	double durationSeconds)
{
	return firstHz * std::exp(std::log(secondHz / firstHz) * t / durationSeconds);
}


std::vector<SampleFrame> glide(f_cnt_t frames, int sampleRate, double firstHz,
	double secondHz, double durationSeconds)
{
	const auto k = std::log(secondHz / firstHz) / durationSeconds;
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		const auto t = static_cast<double>(n) / static_cast<double>(sampleRate);
		const auto phase = 2.0 * std::numbers::pi * firstHz / k
			* (std::exp(k * t) - 1.0);
		const auto value = static_cast<sample_t>(0.5 * std::sin(phase));
		buffer[n] = SampleFrame(value, value);
	}
	return buffer;
}


// A note at `centreHz` whose frequency swings +- `swingCents` at `rateHz`,
// phase-integrated: the phase is 2 * pi * fc * t - depth / rate * cos(2 * pi *
// rate * t) radians, so the frequency at t is fc + depth * sin(2 * pi * rate *
// t) Hz with depth = fc * (2^(cents/1200) - 1).
double vibratoDepthHz(double centreHz, double swingCents)
{
	return centreHz * (std::pow(2.0, swingCents / 1200.0) - 1.0);
}


double vibratoFrequencyAt(double t, double centreHz, double depthHz, double rateHz)
{
	return centreHz + depthHz * std::sin(2.0 * std::numbers::pi * rateHz * t);
}


std::vector<SampleFrame> vibrato(f_cnt_t frames, int sampleRate, double centreHz,
	double swingCents, double rateHz)
{
	const auto depthHz = vibratoDepthHz(centreHz, swingCents);
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		const auto t = static_cast<double>(n) / static_cast<double>(sampleRate);
		const auto phase = 2.0 * std::numbers::pi * centreHz * t
			- depthHz / rateHz * std::cos(2.0 * std::numbers::pi * rateHz * t);
		const auto value = static_cast<sample_t>(0.5 * std::sin(phase));
		buffer[n] = SampleFrame(value, value);
	}
	return buffer;
}


// White noise, uniform in -0.5 .. +0.5, from a fixed seed, the same value in
// both channels.
std::vector<SampleFrame> noise(f_cnt_t frames)
{
	std::mt19937 generator(noiseSeed);
	std::uniform_real_distribution<double> distribution(-0.5, 0.5);
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		const auto value = static_cast<sample_t>(distribution(generator));
		buffer[n] = SampleFrame(value, value);
	}
	return buffer;
}


// `frames` frames of exactly 0.0 in both channels.
std::vector<SampleFrame> silence(f_cnt_t frames)
{
	return std::vector<SampleFrame>(frames, SampleFrame(0.0f, 0.0f));
}


std::optional<PitchTrack> analyse(const std::vector<SampleFrame>& buffer,
	int sampleRate)
{
	return estimatePitchTrack(buffer.data(),
		static_cast<f_cnt_t>(buffer.size()), sampleRate);
}


// The number of entries rule 2 gives a buffer of `frames` frames.
f_cnt_t expectedEntries(f_cnt_t frames)
{
	return (frames - static_cast<f_cnt_t>(frameFrames))
		/ static_cast<f_cnt_t>(hopFrames) + 1;
}


// Rule 11: an unvoiced entry has no frequency at all and a confidence of
// exactly 0.0.
QString unvoicedMismatches(const PitchTrack& track)
{
	auto mismatches = 0;
	auto entries = 0;
	for (const auto& entry : track.pitch)
	{
		++entries;
		if (entry.frequency.has_value() || entry.confidence != 0.0)
		{
			++mismatches;
		}
	}
	if (mismatches == 0)
	{
		return {};
	}
	return QString("%1 of %2 entries are not unvoiced with confidence exactly "
		"0.0; ").arg(mismatches).arg(entries);
}


// Every entry voiced, within `toleranceCents` of `expectedHz`, with confidence
// at least `minimumConfidence`.
QString voicedMismatches(const PitchTrack& track, double expectedHz,
	double toleranceCents, double minimumConfidence)
{
	QString failures;
	for (const auto& entry : track.pitch)
	{
		if (!entry.frequency)
		{
			failures += QString("entry at %1 s is unvoiced; ")
				.arg(entry.time, 0, 'f', 4);
			continue;
		}
		const auto error = cents(*entry.frequency, expectedHz);
		if (std::fabs(error) > toleranceCents)
		{
			failures += QString("entry at %1 s: expected %2 Hz within %3 cents, "
				"got %4 Hz (%5 cents off); ")
				.arg(entry.time, 0, 'f', 4).arg(expectedHz, 0, 'f', 3)
				.arg(toleranceCents).arg(*entry.frequency, 0, 'f', 6)
				.arg(error, 0, 'f', 2);
		}
		if (entry.confidence < minimumConfidence)
		{
			failures += QString("entry at %1 s: expected confidence >= %2, got "
				"%3; ").arg(entry.time, 0, 'f', 4).arg(minimumConfidence, 0, 'f', 4)
				.arg(entry.confidence, 0, 'f', 6);
		}
	}
	return failures;
}


// Every voiced entry within `toleranceHz` of `expectedHz`, whatever its
// confidence.
QString frequencyMismatches(const PitchTrack& track, double expectedHz,
	double toleranceHz)
{
	QString failures;
	for (const auto& entry : track.pitch)
	{
		if (!entry.frequency)
		{
			failures += QString("entry at %1 s is unvoiced; ")
				.arg(entry.time, 0, 'f', 4);
			continue;
		}
		if (std::fabs(*entry.frequency - expectedHz) > toleranceHz)
		{
			failures += QString("entry at %1 s: expected %2 Hz within %3 Hz, got "
				"%4 Hz; ").arg(entry.time, 0, 'f', 4)
				.arg(expectedHz, 0, 'f', 6).arg(toleranceHz, 0, 'f', 6)
				.arg(*entry.frequency, 0, 'f', 6);
		}
	}
	return failures;
}


// Rule 8: no entry of any buffer ever reports a frequency outside the judged
// range, and rule 12: nothing in the answer is NaN or infinite.
QString outOfRangeMismatches(const PitchTrack& track)
{
	QString failures;
	for (const auto& entry : track.pitch)
	{
		if (!std::isfinite(entry.time) || !std::isfinite(entry.confidence))
		{
			failures += QString("entry at %1 s has a non-finite time or "
				"confidence; ").arg(entry.time, 0, 'f', 6);
		}
		if (entry.confidence < 0.0 || entry.confidence > 1.0)
		{
			failures += QString("entry at %1 s has confidence %2 outside "
				"0..1; ").arg(entry.time, 0, 'f', 4).arg(entry.confidence, 0, 'f', 6);
		}
		if (!entry.frequency)
		{
			continue;
		}
		if (!std::isfinite(*entry.frequency))
		{
			failures += "an entry reports a non-finite frequency; ";
			continue;
		}
		if (*entry.frequency < lowestJudgedHz || *entry.frequency > highestJudgedHz)
		{
			failures += QString("entry at %1 s reports %2 Hz outside %3-%4 Hz; ")
				.arg(entry.time, 0, 'f', 4).arg(*entry.frequency, 0, 'f', 6)
				.arg(lowestJudgedHz).arg(highestJudgedHz);
		}
	}
	return failures;
}


// Rule 2: `time` is the centre of the frame, exactly.
QString timeMismatches(const PitchTrack& track)
{
	QString failures;
	if (track.pitch.size() != static_cast<size_t>(track.entries))
	{
		failures += QString("pitch holds %1 entries, entries says %2; ")
			.arg(static_cast<int>(track.pitch.size())).arg(
				static_cast<int>(track.entries));
	}
	f_cnt_t entry = 0;
	for (const auto& e : track.pitch)
	{
		const auto expected = static_cast<double>(
			entry * static_cast<f_cnt_t>(hopFrames) + frameFrames / 2)
			/ static_cast<double>(track.sampleRate);
		if (std::fabs(e.time - expected) > 1e-12)
		{
			failures += QString("entry %1: expected time %2 s, got %3 s; ")
				.arg(static_cast<int>(entry)).arg(expected, 0, 'f', 15)
				.arg(e.time, 0, 'f', 15);
		}
		++entry;
	}
	return failures;
}


// Rule 12: two answers of the same buffer agree bit for bit.
bool bitIdentical(const PitchTrack& first, const PitchTrack& second)
{
	if (first.sampleRate != second.sampleRate || first.frames != second.frames
		|| first.entries != second.entries
		|| first.pitch.size() != second.pitch.size())
	{
		return false;
	}
	for (size_t entry = 0; entry < first.pitch.size(); ++entry)
	{
		const auto& a = first.pitch[entry];
		const auto& b = second.pitch[entry];
		if (std::memcmp(&a.time, &b.time, sizeof(double)) != 0
			|| std::memcmp(&a.confidence, &b.confidence, sizeof(double)) != 0)
		{
			return false;
		}
		if (a.frequency.has_value() != b.frequency.has_value())
		{
			return false;
		}
		if (a.frequency
			&& std::memcmp(&*a.frequency, &*b.frequency, sizeof(double)) != 0)
		{
			return false;
		}
	}
	return true;
}


// The peak-to-peak swing of the reported frequencies, in cents.
double swingCents(const PitchTrack& track)
{
	auto lowest = std::numeric_limits<double>::infinity();
	auto highest = -std::numeric_limits<double>::infinity();
	for (const auto& entry : track.pitch)
	{
		if (!entry.frequency)
		{
			continue;
		}
		lowest = std::min(lowest, *entry.frequency);
		highest = std::max(highest, *entry.frequency);
	}
	return std::isfinite(lowest) ? cents(highest, lowest) : 0.0;
}

} // namespace


class EstimatePitchTrackTest : public QObject
{
	Q_OBJECT

private slots:

	// Rule 1: a request that cannot be judged is refused with nullopt - not
	// with a track of unvoiced entries. A null buffer, a sample rate of 0 or
	// negative, and a buffer shorter than one 2048-frame analysis frame; 2048
	// frames is one frame and is answered.
	void refusesWhatItCannotJudge()
	{
		const auto buffer = tone(4096, 44100, 220.0, 0.5, 0.5);

		QVERIFY2(estimatePitchTrack(nullptr, 4096, 44100) == std::nullopt,
			"a null buffer must be refused");
		QVERIFY2(estimatePitchTrack(nullptr, 0, 44100) == std::nullopt,
			"a null buffer must be refused whatever the frame count says");

		for (const int sampleRate : {0, -1, -44100})
		{
			QVERIFY2(analyse(buffer, sampleRate) == std::nullopt,
				qPrintable(QString("a sample rate of %1 must be refused; ")
					.arg(sampleRate)));
		}

		for (const int sampleRate : rates)
		{
			const std::array<f_cnt_t, 4> tooShort = {{0, 1, 1024, 2047}};
			for (const f_cnt_t frames : tooShort)
			{
				const auto shortBuffer = tone(frames, sampleRate, 220.0, 0.5, 0.5);
				QVERIFY2(analyse(shortBuffer, sampleRate) == std::nullopt,
					qPrintable(QString("%1 frames at %2 Hz is shorter than one "
						"analysis frame and must be refused; ")
						.arg(static_cast<int>(frames)).arg(sampleRate)));
			}

			// One whole frame is the first buffer that is answered at all.
			const auto exactlyOneFrame = tone(2048, sampleRate, 220.0, 0.5, 0.5);
			const auto track = analyse(exactlyOneFrame, sampleRate);
			QVERIFY2(track != std::nullopt,
				qPrintable(QString("2048 frames at %1 Hz is one whole analysis "
					"frame and must be answered; ").arg(sampleRate)));
			QCOMPARE(track->entries, static_cast<f_cnt_t>(1));
		}
	}

	// Rule 2: entry m covers exactly the buffer frames m * 512 ... m * 512 +
	// 2047, the entry count is (frames - 2048) / 512 + 1, `sampleRate` and
	// `frames` come back exactly as given, and `time` is the centre of the
	// frame - all of it at both sample rates.
	void entryGeometry()
	{
		const std::array<std::pair<f_cnt_t, f_cnt_t>, 6> cases = {{
			{2048, 1}, {2559, 1}, {2560, 2}, {4096, 5}, {6000, 8}, {2048 + 8 * 512, 9}
		}};

		for (const int sampleRate : rates)
		{
			for (const auto& [frames, entries] : cases)
			{
				const auto buffer = tone(frames, sampleRate, 220.0, 0.5, 0.5);
				const auto track = analyse(buffer, sampleRate);
				QVERIFY2(track != std::nullopt,
					qPrintable(QString("%1 frames at %2 Hz must be answered; ")
						.arg(static_cast<int>(frames)).arg(sampleRate)));

				QCOMPARE(track->sampleRate, sampleRate);
				QCOMPARE(track->frames, frames);
				QCOMPARE(track->entries, entries);
				QCOMPARE(expectedEntries(frames), entries);
				if (track->pitch.size() != static_cast<size_t>(entries))
				{
					QFAIL(qPrintable(QString("%1 frames at %2 Hz: expected %3 "
						"entries, got %4; ").arg(static_cast<int>(frames))
						.arg(sampleRate).arg(static_cast<int>(entries))
						.arg(static_cast<int>(track->pitch.size()))));
				}
				QVERIFY2(timeMismatches(*track).isEmpty(),
					qPrintable(QString("%1 frames at %2 Hz: ")
						.arg(static_cast<int>(frames)).arg(sampleRate)
						+ timeMismatches(*track)));
			}

			// The first three times at 6000 frames, as the worked examples give
			// them: 0.0232199546, 0.0347845805 and 0.0463492063 at 44100 Hz,
			// 0.0213333333 and 0.0320000000 at 48000 Hz, 512 frames apart.
			const auto track = analyse(tone(6000, sampleRate, 220.0, 0.5, 0.5),
				sampleRate);
			QVERIFY(track != std::nullopt);
			const auto step = static_cast<double>(hopFrames) / static_cast<double>(sampleRate);
			for (size_t entry = 1; entry < track->pitch.size(); ++entry)
			{
				const auto spacing = track->pitch[entry].time - track->pitch[entry - 1].time;
				if (std::fabs(spacing - step) > 1e-12)
				{
					QFAIL(qPrintable(QString("entries %1 and %2 at %3 Hz are "
						"%4 s apart, expected %5 s; ").arg(entry).arg(entry - 1)
						.arg(sampleRate).arg(spacing, 0, 'f', 15)
						.arg(step, 0, 'f', 15)));
				}
			}
		}

		// The worked example's times, to the digits it states: 0.0213333333,
		// 0.0320000000 and 0.0426666667 s at 48000 Hz, which are exactly
		// (m * 512 + 1024) / 48000. The row's 44100 Hz digits 0.0347845805 and
		// 0.0463492063 are (1024 + 510 * m) / 44100 - 510 frames apart, which
		// contradicts rule 2 and the same row's own "+512 frames apart", so
		// only its first time, 0.0232199546 s = 1024 / 44100, is asserted here;
		// the 44100 Hz spacing is asserted by the loop above and by
		// timeMismatches() against rule 2's formula.
		const std::array<std::pair<int, std::array<double, 3>>, 2> firstTimes = {{
			{44100, {0.0232199546, 0.0, 0.0}},
			{48000, {0.0213333333, 0.0320000000, 0.0426666667}}
		}};
		for (const auto& [sampleRate, expected] : firstTimes)
		{
			const auto track = analyse(tone(6000, sampleRate, 220.0, 0.5, 0.5),
				sampleRate);
			QVERIFY(track != std::nullopt);
			for (size_t entry = 0; entry < expected.size(); ++entry)
			{
				if (expected[entry] == 0.0)
				{
					continue;
				}
				if (std::fabs(track->pitch[entry].time - expected[entry]) > 1e-9)
				{
					QFAIL(qPrintable(QString("entry %1 at %2 Hz: expected time %3 "
						"s, got %4 s; ").arg(entry).arg(sampleRate)
						.arg(expected[entry], 0, 'f', 10)
						.arg(track->pitch[entry].time, 0, 'f', 10)));
				}
			}
		}
	}

	// The 220 Hz anchor: every entry voiced within 5 cents of 220 Hz with
	// confidence >= 0.999 at both rates, at amplitude 0.5 - the reference gives
	// 220.001 at 44100 Hz and 220.002-220.003 at 48000 Hz.
	void plainTones()
	{
		for (const int sampleRate : rates)
		{
			const auto track = analyse(tone(6000, sampleRate, 220.0, 0.5, 0.5),
				sampleRate);
			QVERIFY2(track != std::nullopt, "a 220 Hz tone must be answered");
			QCOMPARE(track->entries, static_cast<f_cnt_t>(8));
			QVERIFY2(voicedMismatches(*track, 220.0, fiveCents, 0.999).isEmpty(),
				qPrintable(QString("220 Hz at %1 Hz: ")
					.arg(sampleRate)
					+ voicedMismatches(*track, 220.0, fiveCents, 0.999)));
			QVERIFY2(outOfRangeMismatches(*track).isEmpty(),
				qPrintable(outOfRangeMismatches(*track)));
		}
	}

	// Rule 8: the judged range is exactly 50-1000 Hz, in lags ceil(sampleRate /
	// 1000.0) .. min(1024, floor(sampleRate / 50.0)) - 45 through 882 at 44100
	// Hz and 48 through 960 at 48000 Hz. 50 Hz sits exactly on the longest
	// judged lag and answers exactly 50.000 with no interpolation; 51 Hz is
	// refined to within a cent; 1000 Hz sits exactly on the shortest judged lag
	// at 48000 Hz and answers exactly 1000.000, while at 44100 Hz its 44.1-frame
	// period lands nearer lag 44 than lag 45 and is refused; 990 Hz at 44100 Hz
	// is judged at the edge lag 45 and answers 980.000.
	void judgedRangeEdges()
	{
		for (const int sampleRate : rates)
		{
			const auto fifty = analyse(tone(6000, sampleRate, 50.0, 0.5, 0.5),
				sampleRate);
			QVERIFY2(fifty != std::nullopt, "50 Hz is the lowest judged pitch");
			QVERIFY2(frequencyMismatches(*fifty, 50.0, exactHz).isEmpty(),
				qPrintable(QString("50 Hz at %1 Hz: ")
					.arg(sampleRate) + frequencyMismatches(*fifty, 50.0, exactHz)));
			for (const auto& entry : fifty->pitch)
			{
				QVERIFY2(entry.frequency && *entry.frequency == 50.0,
					qPrintable(QString("50 Hz at %1 Hz: expected the longest "
						"judged lag exactly, got %2 Hz; ").arg(sampleRate)
						.arg(entry.frequency ? *entry.frequency : 0.0, 0, 'f', 6)));
				QVERIFY2(entry.confidence >= 0.9999,
					qPrintable(QString("50 Hz at %1 Hz: expected confidence 1.0, "
						"got %2; ").arg(sampleRate)
						.arg(entry.confidence, 0, 'f', 6)));
			}

			const auto fiftyOne = analyse(tone(6000, sampleRate, 51.0, 0.5, 0.5),
				sampleRate);
			QVERIFY(fiftyOne != std::nullopt);
			QVERIFY2(voicedMismatches(*fiftyOne, 51.0, oneCent, 0.0).isEmpty(),
				qPrintable(QString("51 Hz at %1 Hz: ").arg(sampleRate)
					+ voicedMismatches(*fiftyOne, 51.0, oneCent, 0.0)));

			// The shortest judged lag: 48 frames at 48000 Hz is exactly 1000 Hz,
			// and an edge of the range gets no interpolation.
			const auto shortestLagFrames = static_cast<int>(std::ceil(
				static_cast<double>(sampleRate) / highestJudgedHz));
			const auto edgeHz = static_cast<double>(sampleRate)
				/ static_cast<double>(shortestLagFrames);

			if (sampleRate == 48000)
			{
				const auto thousand = analyse(tone(6000, sampleRate, 1000.0, 0.5, 0.5),
					sampleRate);
				QVERIFY2(thousand != std::nullopt,
					"1000 Hz is the highest judged pitch and is the shortest "
					"judged lag exactly at 48000 Hz");
				QVERIFY2(frequencyMismatches(*thousand, 1000.0, exactHz).isEmpty(),
					qPrintable(frequencyMismatches(*thousand, 1000.0, exactHz)));
				for (const auto& entry : thousand->pitch)
				{
					QVERIFY2(entry.frequency && *entry.frequency == 1000.0,
						"1000 Hz at 48000 Hz must answer the shortest judged lag "
						"exactly, with no interpolation at the edge");
					QVERIFY2(entry.confidence >= 0.9999,
						qPrintable(QString("1000 Hz at 48000 Hz: expected "
							"confidence 1.0, got %1; ")
							.arg(entry.confidence, 0, 'f', 6)));
				}
			}
			else
			{
				// At 44100 Hz a 1000 Hz period is 44.1 frames, nearer lag 44
				// than the shortest judged lag 45, so it lies outside the range
				// and the frame is unvoiced - not reported as 980 Hz.
				const auto thousand = analyse(tone(6000, sampleRate, 1000.0, 0.5, 0.5),
					sampleRate);
				QVERIFY(thousand != std::nullopt);
				QCOMPARE(thousand->entries, static_cast<f_cnt_t>(8));
				QVERIFY2(unvoicedMismatches(*thousand).isEmpty(),
					"1000 Hz at 44100 Hz has a period shorter than the shortest "
					"judged lag and must be refused, not reported at the edge");
			}

			// Near the top edge the lag resolution is 20 cents wide, so several
			// tones collapse onto the edge lag; that is stated, not hidden.
			const auto nearTop = analyse(tone(6000, sampleRate, 990.0, 0.5, 0.5),
				sampleRate);
			QVERIFY2(nearTop != std::nullopt, "990 Hz must be answered");
			QVERIFY2(frequencyMismatches(*nearTop, edgeHz, exactHz).isEmpty(),
				qPrintable(QString("990 Hz at %1 Hz: expected the edge frequency "
					"%2 Hz, got: ").arg(sampleRate).arg(edgeHz, 0, 'f', 6)
					+ frequencyMismatches(*nearTop, edgeHz, exactHz)));
			if (sampleRate == 48000)
			{
				// The row's own tolerance: the edge is 17.5 cents above 990 Hz
				// here, inside the 20 cents it states.
				QVERIFY2(edgeHz == 1000.0, "the shortest judged lag at 48000 Hz "
					"is 48 frames, i.e. 1000 Hz");
				QVERIFY2(std::fabs(cents(edgeHz, 990.0)) <= 20.0,
					qPrintable(QString("the edge frequency %1 Hz at 48000 Hz is "
						"more than 20 cents from 990 Hz; ").arg(edgeHz)));
			}
			if (sampleRate == 44100)
			{
				QVERIFY2(edgeHz == 980.0, "the shortest judged lag at 44100 Hz "
					"is 45 frames, i.e. 980 Hz");
				for (const double hz : {985.0, 970.0})
				{
					const auto also = analyse(tone(6000, sampleRate, hz, 0.5, 0.5),
						sampleRate);
					QVERIFY(also != std::nullopt);
					QVERIFY2(frequencyMismatches(*also, 980.0, exactHz).isEmpty(),
						qPrintable(QString("%1 Hz at 44100 Hz: expected 980.000 at "
							"the edge, got: ").arg(hz)
							+ frequencyMismatches(*also, 980.0, exactHz)));
				}
			}

			QVERIFY2(outOfRangeMismatches(*fifty).isEmpty(), "50 Hz");
			QVERIFY2(outOfRangeMismatches(*fiftyOne).isEmpty(), "51 Hz");
			QVERIFY2(outOfRangeMismatches(*nearTop).isEmpty(), "990 Hz");
		}
	}

	// Rule 8 again, the refusal side: a period longer than the longest judged
	// lag or shorter than the shortest one is refused as it is. 49.5, 49, 44,
	// 43 and 30 Hz and 1050, 1200 and 1500 Hz are unvoiced in every entry at
	// both rates, and so is a 1200 Hz sawtooth with 6 harmonics - its harmonics
	// do not make a period inside the range.
	void refusesOutOfRangePeriods()
	{
		for (const int sampleRate : rates)
		{
			for (const double hz : {49.5, 49.0, 44.0, 43.0, 30.0, 1050.0, 1200.0,
				1500.0})
			{
				const auto track = analyse(tone(6000, sampleRate, hz, 0.5, 0.5),
					sampleRate);
				QVERIFY2(track != std::nullopt,
					qPrintable(QString("%1 Hz at %2 Hz: the buffer is long enough "
						"to answer; ").arg(hz).arg(sampleRate)));
				QCOMPARE(track->entries, static_cast<f_cnt_t>(8));
				QVERIFY2(unvoicedMismatches(*track).isEmpty(),
					qPrintable(QString("%1 Hz at %2 Hz is outside the judged "
						"range: ").arg(hz).arg(sampleRate)
						+ unvoicedMismatches(*track)));
			}

			const auto saw = analyse(sawtooth(6000, sampleRate, 1200.0, 6, 0.5),
				sampleRate);
			QVERIFY(saw != std::nullopt);
			QVERIFY2(unvoicedMismatches(*saw).isEmpty(),
				qPrintable(QString("a 1200 Hz sawtooth at %1 Hz: ")
					.arg(sampleRate) + unvoicedMismatches(*saw)));
		}
	}

	// The octave trap: 220 Hz with a second harmonic twice as loud. A plain
	// autocorrelation locks onto 440 Hz here; the difference function of rules
	// 5 and 6 does not. Every entry answers 220 Hz within 5 cents with
	// confidence >= 0.999, and no entry is anywhere near 440 Hz.
	void doesNotFallForAStrongSecondHarmonic()
	{
		for (const int sampleRate : rates)
		{
			const auto track = analyse(dyad(6000, sampleRate, 220.0, 440.0, 0.25,
				0.5), sampleRate);
			QVERIFY2(track != std::nullopt, "the octave trap must be answered");
			QVERIFY2(voicedMismatches(*track, 220.0, fiveCents, 0.999).isEmpty(),
				qPrintable(QString("220 Hz with a 440 Hz second harmonic at "
					"%1 Hz: ").arg(sampleRate)
					+ voicedMismatches(*track, 220.0, fiveCents, 0.999)));
			QVERIFY2(outOfRangeMismatches(*track).isEmpty(),
				qPrintable(outOfRangeMismatches(*track)));

			for (const auto& entry : track->pitch)
			{
				QVERIFY2(entry.frequency
					&& std::fabs(cents(*entry.frequency, 440.0)) > 50.0,
					qPrintable(QString("entry at %1 s answers %2 Hz - an octave "
						"error; ").arg(entry.time, 0, 'f', 4)
						.arg(entry.frequency ? *entry.frequency : 0.0, 0, 'f', 3)));
			}
		}
	}

	// A bright voice is still judged at its fundamental: a sawtooth at 220 Hz
	// with 12 harmonics at 1/k amplitudes answers 220 Hz within 5 cents with
	// confidence >= 0.999 at both rates.
	void followsTheFundamentalOfABrightVoice()
	{
		for (const int sampleRate : rates)
		{
			const auto track = analyse(sawtooth(6000, sampleRate, 220.0, 12, 0.5),
				sampleRate);
			QVERIFY2(track != std::nullopt, "a 12-harmonic 220 Hz voice must be "
				"answered");
			QVERIFY2(voicedMismatches(*track, 220.0, fiveCents, 0.999).isEmpty(),
				qPrintable(QString("220 Hz sawtooth at %1 Hz: ").arg(sampleRate)
					+ voicedMismatches(*track, 220.0, fiveCents, 0.999)));
		}
	}

	// Rule 11 and rule 6: digital silence, a constant 0.4 in both channels and
	// fixed-seed white noise give the geometry's entry count with every entry
	// unvoiced - no frequency at all, confidence exactly 0.0. Silence and a
	// constant give a difference function of exactly 0 everywhere, so the
	// cumulative mean is 0 and c is 1.
	void refusesSilenceNoiseAndDc()
	{
		for (const int sampleRate : rates)
		{
			const auto silent = analyse(silence(6000), sampleRate);
			QVERIFY2(silent != std::nullopt, "silence is still analysed");
			QCOMPARE(silent->entries, static_cast<f_cnt_t>(8));
			QVERIFY2(unvoicedMismatches(*silent).isEmpty(),
				qPrintable(QString("digital silence at %1 Hz: ")
					.arg(sampleRate) + unvoicedMismatches(*silent)));

			std::vector<SampleFrame> directCurrent(6000, SampleFrame(0.4f, 0.4f));
			const auto dc = analyse(directCurrent, sampleRate);
			QVERIFY(dc != std::nullopt);
			QCOMPARE(dc->entries, static_cast<f_cnt_t>(8));
			QVERIFY2(unvoicedMismatches(*dc).isEmpty(),
				qPrintable(QString("a constant 0.4 at %1 Hz: ")
					.arg(sampleRate) + unvoicedMismatches(*dc)));

			const auto noisy = analyse(noise(6000), sampleRate);
			QVERIFY(noisy != std::nullopt);
			QCOMPARE(noisy->entries, static_cast<f_cnt_t>(8));
			QVERIFY2(unvoicedMismatches(*noisy).isEmpty(),
				qPrintable(QString("white noise at %1 Hz: ")
					.arg(sampleRate) + unvoicedMismatches(*noisy)));

			QVERIFY2(outOfRangeMismatches(*silent).isEmpty(), "silence");
			QVERIFY2(outOfRangeMismatches(*dc).isEmpty(), "dc");
			QVERIFY2(outOfRangeMismatches(*noisy).isEmpty(), "noise");
		}
	}

	// No magnitude, energy or RMS gate anywhere: the measurement is a ratio, so
	// a 220 Hz tone at amplitude 0.002 is judged like one at 0.5 - same pitch
	// within 5 cents, confidence >= 0.999.
	void judgesAQuietTone()
	{
		for (const int sampleRate : rates)
		{
			const auto track = analyse(tone(6000, sampleRate, 220.0, 0.002, 0.002),
				sampleRate);
			QVERIFY2(track != std::nullopt, "a tone at amplitude 0.002 must be "
				"answered");
			QVERIFY2(voicedMismatches(*track, 220.0, fiveCents, 0.999).isEmpty(),
				qPrintable(QString("220 Hz at amplitude 0.002 and %1 Hz: ")
					.arg(sampleRate)
					+ voicedMismatches(*track, 220.0, fiveCents, 0.999)));

			// Ten thousand times quieter still: the level cancels in the ratio.
			const auto quieter = analyse(tone(6000, sampleRate, 220.0, 0.0000002,
				0.0000002), sampleRate);
			QVERIFY(quieter != std::nullopt);
			QVERIFY2(voicedMismatches(*quieter, 220.0, fiveCents, 0.999).isEmpty(),
				qPrintable(QString("220 Hz at amplitude 2e-7 and %1 Hz: ")
					.arg(sampleRate)
					+ voicedMismatches(*quieter, 220.0, fiveCents, 0.999)));
		}
	}

	// Rule 3: the mono mix is measured, not the channels. A tone in the left
	// channel only is judged at its pitch - the mix halves the amplitude and the
	// answer is unchanged - and the same tone anti-phase in the two channels
	// mixes to exact silence and is unvoiced in every entry.
	void mixesDownToMonoFirst()
	{
		for (const int sampleRate : rates)
		{
			for (const int channel : {0, 1})
			{
				const auto only = analyse(oneChannelTone(6000, sampleRate, 220.0,
					0.5, channel), sampleRate);
				QVERIFY2(only != std::nullopt, "a tone in one channel must be "
					"answered");
				QVERIFY2(voicedMismatches(*only, 220.0, fiveCents, 0.999).isEmpty(),
					qPrintable(QString("220 Hz in channel %1 at %2 Hz: ")
						.arg(channel).arg(sampleRate)
						+ voicedMismatches(*only, 220.0, fiveCents, 0.999)));
			}

			const auto antiPhase = analyse(tone(6000, sampleRate, 220.0, 0.5, -0.5),
				sampleRate);
			QVERIFY2(antiPhase != std::nullopt, "the buffer is long enough");
			QCOMPARE(antiPhase->entries, static_cast<f_cnt_t>(8));
			QVERIFY2(unvoicedMismatches(*antiPhase).isEmpty(),
				"an anti-phase tone mixes down to exact silence and nothing is "
				"measured per channel");
		}
	}

	// Rule 4: a sample that is not finite counts as 0.0 per channel, before the
	// mix. A NaN, +Inf or -Inf in one channel of a tone living in the other
	// gives bit-identical frequencies and confidences to that same buffer with
	// the sample at 0.0, in both channels at both rates; and nothing in the
	// answer is NaN.
	void treatsNonFiniteSamplesAsZero()
	{
		const std::array<sample_t, 3> bad = {{
			std::numeric_limits<sample_t>::quiet_NaN(),
			std::numeric_limits<sample_t>::infinity(),
			-std::numeric_limits<sample_t>::infinity()
		}};
		const auto badFrame = static_cast<f_cnt_t>(3000);

		for (const int sampleRate : rates)
		{
			for (const int channel : {0, 1})
			{
				auto base = oneChannelTone(6000, sampleRate, 220.0, 0.5, channel);
				// The live channel keeps its sample; the dead one holds 0.0
				// here and one of the bad values below.
				base[badFrame] = channel == 0
					? SampleFrame(base[badFrame].left(), 0.0f)
					: SampleFrame(0.0f, base[badFrame].right());
				const auto reference = analyse(base, sampleRate);
				QVERIFY2(reference != std::nullopt, "the tone itself must be "
					"answered");

				for (const auto value : bad)
				{
					// The bad value goes into the dead channel - the one that
					// holds nothing, so that the tone itself is untouched and
					// the only question is what a non-finite sample counts as.
					auto poisoned = base;
					poisoned[badFrame] = channel == 0
						? SampleFrame(base[badFrame].left(), value)
						: SampleFrame(value, base[badFrame].right());
					const auto track = analyse(poisoned, sampleRate);
					QVERIFY2(track != std::nullopt, "a non-finite sample is not a "
						"refused request");
					QVERIFY2(bitIdentical(*reference, *track),
						qPrintable(QString("a non-finite sample in channel %1 at "
							"%2 Hz changed the answer; ").arg(channel)
							.arg(sampleRate)));
					QVERIFY2(outOfRangeMismatches(*track).isEmpty(),
						qPrintable(QString("a non-finite sample in channel %1 at "
							"%2 Hz put a non-finite number in the answer; ")
							.arg(channel).arg(sampleRate)));
				}
			}
		}
	}

	// A frame that would lie partly outside the buffer is never invented: a
	// tone starting at buffer frame 2048 of a 2048 + 8 * 512 frame buffer leaves
	// entries 0, 1 and 2 unvoiced, and entry 4 - the frame starting exactly at
	// frame 2048 - voiced at 220 Hz. Nothing is padded, clipped or slid back,
	// and 2047 frames give no track at all.
	void windowsLieFullyInsideTheBuffer()
	{
		const auto toneStart = static_cast<f_cnt_t>(frameFrames);
		const auto frames = toneStart + 8 * static_cast<f_cnt_t>(hopFrames);

		for (const int sampleRate : rates)
		{
			const auto buffer = tone(frames, sampleRate, 220.0, 0.5, 0.5,
				toneStart);
			const auto track = analyse(buffer, sampleRate);
			QVERIFY2(track != std::nullopt, "the buffer is ten frames longer than "
				"one analysis frame");
			QCOMPARE(track->entries, static_cast<f_cnt_t>(9));
			QCOMPARE(static_cast<int>(track->pitch.size()), 9);

			for (const auto entry : {0, 1, 2})
			{
				const auto& e = track->pitch[entry];
				QVERIFY2(!e.frequency && e.confidence == 0.0,
					qPrintable(QString("entry %1 at %2 Hz starts %3 frames before "
						"the tone and must be unvoiced; ").arg(entry)
						.arg(sampleRate).arg(entry * hopFrames)));
			}

			// Entry 4 starts at exactly frame 2048 and sees the tone whole.
			const auto& whole = track->pitch[4];
			QVERIFY2(whole.frequency.has_value(),
				qPrintable(QString("entry 4 starts exactly at buffer frame 2048 "
					"and must be voiced at %1 Hz; ").arg(sampleRate)));
			if (whole.frequency)
			{
				const auto error = cents(*whole.frequency, 220.0);
				QVERIFY2(std::fabs(error) <= fiveCents,
					qPrintable(QString("entry 4 at %1 Hz: got %2 Hz (%3 cents off "
						"220); ").arg(sampleRate).arg(*whole.frequency, 0, 'f', 6)
						.arg(error, 0, 'f', 2)));
			}
			QVERIFY2(std::fabs(whole.time
				- static_cast<double>(toneStart + frameFrames / 2)
				/ static_cast<double>(sampleRate)) <= 1e-12,
				"entry 4 is the centre of the frame that starts at buffer frame "
				"2048");

			// And the last entry ends at or before the last sample - never past
			// it with a slid-back window.
			const auto& last = track->pitch.back();
			QVERIFY2(last.time + static_cast<double>(frameFrames / 2) / static_cast<double>(sampleRate)
				<= static_cast<double>(frames) / static_cast<double>(sampleRate),
				"the last frame lies inside the buffer");
		}

		for (const int sampleRate : rates)
		{
			const auto oneFrameShort = tone(frames - 1, sampleRate, 220.0, 0.5,
				0.5, toneStart);
			QVERIFY2(analyse(oneFrameShort, sampleRate) != std::nullopt,
				"one frame short of this buffer still gives eight entries");
			const auto wholeFrameShort = tone(2047, sampleRate, 220.0, 0.5, 0.5,
				toneStart);
			QVERIFY2(analyse(wholeFrameShort, sampleRate) == std::nullopt,
				"2047 frames are shorter than one analysis frame");
		}
	}

	// Rule 12, and the reason `time` is the centre: an exponential 200 -> 600 Hz
	// glide over 2 s is followed within 60 cents of the fixture's instantaneous
	// frequency in every entry at both rates, and the answer climbs with the
	// glide instead of locking onto one end.
	void followsAGlide()
	{
		const double firstHz = 200.0;
		const double lastHz = 600.0;
		const double durationSeconds = 2.0;

		for (const int sampleRate : rates)
		{
			const auto buffer = glide(2 * static_cast<f_cnt_t>(sampleRate),
				sampleRate, firstHz, lastHz, durationSeconds);
			const auto track = analyse(buffer, sampleRate);
			QVERIFY2(track != std::nullopt, "a glide must be answered");
			QCOMPARE(track->entries, expectedEntries(buffer.size()));

			QString failures;
			auto previousHz = -std::numeric_limits<double>::infinity();
			for (const auto& entry : track->pitch)
			{
				if (!entry.frequency)
				{
					failures += QString("entry at %1 s is unvoiced; ")
						.arg(entry.time, 0, 'f', 4);
					continue;
				}
				const auto wantHz = glideFrequencyAt(entry.time, firstHz, lastHz,
					durationSeconds);
				const auto error = cents(*entry.frequency, wantHz);
				if (std::fabs(error) > 60.0)
				{
					failures += QString("entry at %1 s: expected %2 Hz within 60 "
						"cents, got %3 Hz (%4 cents off); ")
						.arg(entry.time, 0, 'f', 4).arg(wantHz, 0, 'f', 3)
						.arg(*entry.frequency, 0, 'f', 3).arg(error, 0, 'f', 2);
				}
				if (*entry.frequency < previousHz - 1.0)
				{
					failures += QString("entry at %1 s falls to %2 Hz after %3 "
						"Hz; ").arg(entry.time, 0, 'f', 4)
						.arg(*entry.frequency, 0, 'f', 3)
						.arg(previousHz, 0, 'f', 3);
				}
				previousHz = *entry.frequency;
			}
			QVERIFY2(failures.isEmpty(),
				qPrintable(QString("glide 200 -> 600 Hz at %1 Hz: ")
					.arg(sampleRate) + failures));
			QVERIFY2(outOfRangeMismatches(*track).isEmpty(), "glide");

			// 200 -> 600 Hz is 1902 cents; an answer that locked onto one end
			// of the glide swings far less than that.
			const auto swing = swingCents(*track);
			QVERIFY2(swing >= 1500.0,
				qPrintable(QString("glide 200 -> 600 Hz at %1 Hz swings only %2 "
					"cents; ").arg(sampleRate).arg(swing, 0, 'f', 2)));
		}
	}

	// A vibrato is followed too: 220 Hz swinging +-25 cents at 5 Hz for 2 s is
	// voiced in every entry, every entry within 40 cents of the fixture's
	// instantaneous frequency, and the answer's own swing is at least 35 cents
	// peak to peak - the reference spans 216.876-223.130 Hz at 44100 Hz.
	void followsVibrato()
	{
		const double centreHz = 220.0;
		const double swingCentsOfTheNote = 25.0;
		const double rateHz = 5.0;
		const auto depthHz = vibratoDepthHz(centreHz, swingCentsOfTheNote);

		for (const int sampleRate : rates)
		{
			const auto buffer = vibrato(2 * static_cast<f_cnt_t>(sampleRate),
				sampleRate, centreHz, swingCentsOfTheNote, rateHz);
			const auto track = analyse(buffer, sampleRate);
			QVERIFY2(track != std::nullopt, "a vibrato must be answered");
			QCOMPARE(track->entries, expectedEntries(buffer.size()));

			QString failures;
			for (const auto& entry : track->pitch)
			{
				if (!entry.frequency)
				{
					failures += QString("entry at %1 s is unvoiced; ")
						.arg(entry.time, 0, 'f', 4);
					continue;
				}
				const auto wantHz = vibratoFrequencyAt(entry.time, centreHz,
					depthHz, rateHz);
				const auto error = cents(*entry.frequency, wantHz);
				if (std::fabs(error) > 40.0)
				{
					failures += QString("entry at %1 s: expected %2 Hz within 40 "
						"cents, got %3 Hz (%4 cents off); ")
						.arg(entry.time, 0, 'f', 4).arg(wantHz, 0, 'f', 3)
						.arg(*entry.frequency, 0, 'f', 3).arg(error, 0, 'f', 2);
				}
				if (entry.confidence <= 0.0)
				{
					failures += QString("entry at %1 s is voiced with confidence "
						"%2; ").arg(entry.time, 0, 'f', 4)
						.arg(entry.confidence, 0, 'f', 6);
				}
			}
			QVERIFY2(failures.isEmpty(),
				qPrintable(QString("vibrato 220 Hz +-25 cents at 5 Hz, %1 Hz: ")
					.arg(sampleRate) + failures));
			QVERIFY2(outOfRangeMismatches(*track).isEmpty(), "vibrato");

			// The note itself swings 50 cents peak to peak; an answer that
			// reported one steady 220 Hz would swing nothing at all.
			const auto swing = swingCents(*track);
			QVERIFY2(swing >= 35.0,
				qPrintable(QString("vibrato 220 Hz +-25 cents at %1 Hz: the answer "
					"swings only %2 cents; ").arg(sampleRate).arg(swing, 0, 'f', 2)));
		}
	}

	// Rule 12: the same buffer analysed twice gives bit-identical times,
	// frequencies and confidences, `buffer` is not modified, and no state leaks
	// between calls - silence analysed straight after a loud buffer is still
	// silent.
	void isDeterministic()
	{
		for (const int sampleRate : rates)
		{
			const auto buffer = tone(6000, sampleRate, 220.0, 0.5, 0.5);
			const auto untouched = buffer;

			const auto first = analyse(buffer, sampleRate);
			QVERIFY2(first != std::nullopt, "a 220 Hz tone must be answered");

			// An unrelated analysis in between - another rate, then silence -
			// then the same buffer again.
			const auto otherRate = analyse(tone(6000, sampleRate == 44100 ? 48000
				: 44100, 440.0, 0.5, 0.5), sampleRate == 44100 ? 48000 : 44100);
			QVERIFY(otherRate != std::nullopt);
			const auto quiet = analyse(silence(6000), sampleRate);
			QVERIFY2(quiet != std::nullopt, "silence is still analysed");
			QVERIFY2(unvoicedMismatches(*quiet).isEmpty(),
				"silence analysed after a loud buffer must still be silent");

			const auto second = analyse(buffer, sampleRate);
			QVERIFY(second != std::nullopt);
			QVERIFY2(bitIdentical(*first, *second),
				"the same buffer gave different numbers in the same process");

			const auto third = analyse(buffer, sampleRate);
			QVERIFY(third != std::nullopt);
			QVERIFY2(bitIdentical(*first, *third), "state leaked between calls");

			QCOMPARE(std::memcmp(buffer.data(), untouched.data(),
				sizeof(SampleFrame) * buffer.size()), 0);
		}
	}

	// The deviation note: notes that share a period are answered at the period
	// their samples really repeat at. 330 + 440 Hz answer 110.000 Hz in every
	// entry at both rates - 401 frames at 44100 Hz - 110 + 165 Hz answer 55 Hz,
	// and the equal-tempered A minor triad, whose notes share no period in the
	// range, is unvoiced in every entry. Nothing in this package can tell a
	// shared period from a single voice at it.
	void relatedNotesAnswerAtTheirCommonFundamental()
	{
		for (const int sampleRate : rates)
		{
			const auto dyadTrack = analyse(dyad(6000, sampleRate, 330.0, 440.0,
				0.25, 0.25), sampleRate);
			QVERIFY2(dyadTrack != std::nullopt, "the 330 + 440 dyad must be "
				"answered");
			QVERIFY2(voicedMismatches(*dyadTrack, 110.0, oneCent, 0.9995).isEmpty(),
				qPrintable(QString("dyad 330 + 440 Hz at %1 Hz: ")
					.arg(sampleRate)
					+ voicedMismatches(*dyadTrack, 110.0, oneCent, 0.9995)));

			const auto fifth = analyse(dyad(6000, sampleRate, 110.0, 165.0, 0.25,
				0.25), sampleRate);
			QVERIFY(fifth != std::nullopt);
			QVERIFY2(voicedMismatches(*fifth, 55.0, oneCent, 0.9995).isEmpty(),
				qPrintable(QString("dyad 110 + 165 Hz at %1 Hz: ")
					.arg(sampleRate)
					+ voicedMismatches(*fifth, 55.0, oneCent, 0.9995)));

			// A triad whose notes share no period in the judged range: refused,
			// like every other frame with no shared period.
			std::vector<SampleFrame> minorTriad(6000);
			for (f_cnt_t n = 0; n < 6000; ++n)
			{
				const auto t = static_cast<double>(n) / static_cast<double>(sampleRate);
				const auto value = static_cast<sample_t>((
					std::sin(2.0 * std::numbers::pi * 220.0 * t)
					+ std::sin(2.0 * std::numbers::pi * 261.63 * t)
					+ std::sin(2.0 * std::numbers::pi * 329.63 * t)) / 3.0);
				minorTriad[n] = SampleFrame(value, value);
			}
			const auto triad = analyse(minorTriad, sampleRate);
			QVERIFY(triad != std::nullopt);
			QVERIFY2(unvoicedMismatches(*triad).isEmpty(),
				qPrintable(QString("A minor triad at %1 Hz shares no period in "
					"the judged range: ").arg(sampleRate)
					+ unvoicedMismatches(*triad)));
		}
	}
};

QTEST_GUILESS_MAIN(EstimatePitchTrackTest)

#include "EstimatePitchTrackTest.moc"
