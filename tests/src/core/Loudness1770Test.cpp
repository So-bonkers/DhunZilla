/*
 * Loudness1770Test.cpp - unit tests for lmms::measureLoudness()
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

#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

#include "LmmsTypes.h"
#include "Loudness1770.h"

namespace {

using lmms::f_cnt_t;
using lmms::LoudnessLevels;
using lmms::sample_t;

// The tolerances the spec sets: loudness to 0.15 LU, sample peak to 0.02 dB.
constexpr double lufsTolerance = 0.15;
constexpr double peakTolerance = 0.02;

QString number(double value)
{
	return QString::number(value, 'f', 4);
}

bool near(double actual, double expected, double tolerance)
{
	return std::fabs(actual - expected) <= tolerance;
}

//! Fails naming `what`, the actual value and the wanted one, so a failing run
//! says which signal went wrong instead of just failing.
void checkLufs(const LoudnessLevels& levels, double expected, const QString& what)
{
	QVERIFY2(levels.integratedLufs.has_value(), qPrintable(what + ": no integrated loudness, want " + number(expected)));
	QVERIFY2(near(*levels.integratedLufs, expected, lufsTolerance),
		qPrintable(what + ": loudness " + number(*levels.integratedLufs) + ", want " + number(expected)));
}

void checkPeak(const LoudnessLevels& levels, double expected, const QString& what)
{
	QVERIFY2(levels.samplePeakDbFs.has_value(), qPrintable(what + ": no sample peak, want " + number(expected)));
	QVERIFY2(near(*levels.samplePeakDbFs, expected, peakTolerance),
		qPrintable(what + ": peak " + number(*levels.samplePeakDbFs) + ", want " + number(expected)));
}

void checkNoLoudness(const LoudnessLevels& levels, const QString& what)
{
	QVERIFY2(!levels.integratedLufs.has_value(),
		qPrintable(what + ": integrated loudness "
			+ (levels.integratedLufs ? number(*levels.integratedLufs) : QString("none")) + ", want none"));
}

void checkNoPeak(const LoudnessLevels& levels, const QString& what)
{
	QVERIFY2(!levels.samplePeakDbFs.has_value(),
		qPrintable(what + ": sample peak "
			+ (levels.samplePeakDbFs ? number(*levels.samplePeakDbFs) : QString("none")) + ", want none"));
}

//! `frames` frames of `channels` channels of a sine of `amplitude` and
//! `frequency`, channel-major, sampled at n / sampleRate from frame 0.
std::vector<sample_t> makeSine(f_cnt_t frames, int channels, int sampleRate,
	double amplitude, double frequency)
{
	std::vector<sample_t> buffer(frames * channels);
	for (f_cnt_t frame = 0; frame < frames; ++frame)
	{
		const double value = amplitude
			* std::sin(2.0 * std::numbers::pi_v<double> * frequency
				* static_cast<double>(frame) / static_cast<double>(sampleRate));
		for (int channel = 0; channel < channels; ++channel)
		{
			buffer[frame * channels + channel] = static_cast<sample_t>(value);
		}
	}
	return buffer;
}

//! Stereo 1 kHz clip: `loudFrames` frames at 0.05 in both channels, then
//! `quietFrames` frames 0.05 * 10^(-quietDownDb / 20), then `silentFrames`
//! frames of zeros.
std::vector<sample_t> makeTwoPartClip(f_cnt_t loudFrames, f_cnt_t quietFrames,
	double quietDownDb, f_cnt_t silentFrames)
{
	const double quietAmplitude = 0.05 * std::pow(10.0, -quietDownDb / 20.0);
	std::vector<sample_t> buffer((loudFrames + quietFrames + silentFrames) * 2);
	for (f_cnt_t frame = 0; frame < loudFrames + quietFrames; ++frame)
	{
		const double amplitude = frame < loudFrames ? 0.05 : quietAmplitude;
		const double value = amplitude
			* std::sin(2.0 * std::numbers::pi_v<double> * 1000.0
				* static_cast<double>(frame) / 48000.0);
		buffer[frame * 2] = static_cast<sample_t>(value);
		buffer[frame * 2 + 1] = static_cast<sample_t>(value);
	}
	return buffer;
}

} // namespace


class Loudness1770Test : public QObject
{
	Q_OBJECT

private slots:
	// The known answers for generated sines at both rates, with the metadata
	// echo, the K-weighting shape, DC and non-finite samples.
	void integrated_loudness_of_a_generated_sine_matches_the_known_answer()
	{
		// A 1 kHz sine of amplitude 0.25 over 5 s at 48 kHz: the reference
		// signal of the package. -15.0510 LUFS, peak -12.0412 dBFS.
		auto tone = makeSine(240000, 1, 48000, 0.25, 1000.0);
		const auto before = tone;
		auto levels = lmms::measureLoudness(tone.data(), 240000, 1, 48000);
		checkLufs(levels, -15.0510, "1 kHz 0.25 mono 5 s 48 kHz");
		checkPeak(levels, -12.0412, "1 kHz 0.25 mono 5 s 48 kHz");
		// The four plain fields echo the request.
		QCOMPARE(levels.sampleRate, 48000);
		QCOMPARE(levels.channels, 1);
		QCOMPARE(static_cast<qint64>(levels.frames), static_cast<qint64>(240000));
		QVERIFY2(near(levels.duration, 5.0, 1e-9), qPrintable("duration " + number(levels.duration) + ", want 5.0"));

		// The same signal at 44.1 kHz.
		auto tone44 = makeSine(220500, 1, 44100, 0.25, 1000.0);
		levels = lmms::measureLoudness(tone44.data(), 220500, 1, 44100);
		checkLufs(levels, -15.0466, "1 kHz 0.25 mono 5 s 44.1 kHz");
		checkPeak(levels, -12.0413, "1 kHz 0.25 mono 5 s 44.1 kHz");
		QVERIFY2(near(levels.duration, 5.0, 1e-9), qPrintable("duration " + number(levels.duration) + ", want 5.0"));

		// The K-weighting shape: a 50 Hz tone is ~4.6 LU under the 1 kHz one
		// (the high-pass), a 5 kHz tone ~3.3 LU over it (the shelf).
		auto low = makeSine(240000, 1, 48000, 0.25, 50.0);
		levels = lmms::measureLoudness(low.data(), 240000, 1, 48000);
		checkLufs(levels, -19.6780, "50 Hz 0.25 mono 5 s 48 kHz");
		QVERIFY2(near(*levels.integratedLufs, -15.0510 - 4.6, 0.2),
			qPrintable("50 Hz is " + number(-15.0510 - *levels.integratedLufs) + " LU under 1 kHz, want ~4.6"));

		auto high = makeSine(240000, 1, 48000, 0.25, 5000.0);
		levels = lmms::measureLoudness(high.data(), 240000, 1, 48000);
		checkLufs(levels, -11.7337, "5 kHz 0.25 mono 5 s 48 kHz");
		QVERIFY2(near(*levels.integratedLufs, -15.0510 + 3.3, 0.2),
			qPrintable("5 kHz is " + number(*levels.integratedLufs + 15.0510) + " LU over 1 kHz, want ~3.3"));

		// The classic anchor: a full-scale 1 kHz sine is -3.01 LUFS.
		auto full = makeSine(144000, 1, 48000, 1.0, 1000.0);
		levels = lmms::measureLoudness(full.data(), 144000, 1, 48000);
		checkLufs(levels, -3.0098, "1 kHz 1.0 mono 3 s 48 kHz");
		checkPeak(levels, 0.0, "1 kHz 1.0 mono 3 s 48 kHz");

		// DC is attenuated by the high-pass: a constant 0.5 measures -32.30.
		std::vector<sample_t> dc(144000, 0.5f);
		levels = lmms::measureLoudness(dc.data(), 144000, 1, 48000);
		checkLufs(levels, -32.2985, "constant 0.5 mono 3 s 48 kHz");
		checkPeak(levels, -6.0206, "constant 0.5 mono 3 s 48 kHz");

		// A sample that is not finite counts as 0.0: an all-NaN and an all-Inf
		// buffer each give neither loudness nor peak, and NaNs inside a tone
		// leave the tone's own answer intact.
		std::vector<sample_t> nans(144000, std::numeric_limits<sample_t>::quiet_NaN());
		levels = lmms::measureLoudness(nans.data(), 144000, 1, 48000);
		checkNoLoudness(levels, "all-NaN buffer");
		checkNoPeak(levels, "all-NaN buffer");

		std::vector<sample_t> infs(144000, std::numeric_limits<sample_t>::infinity());
		levels = lmms::measureLoudness(infs.data(), 144000, 1, 48000);
		checkNoLoudness(levels, "all-Inf buffer");
		checkNoPeak(levels, "all-Inf buffer");

		auto withNans = makeSine(240000, 1, 48000, 0.25, 1000.0);
		for (f_cnt_t frame = 0; frame < 240000; frame += 997)
		{
			withNans[frame] = std::numeric_limits<sample_t>::quiet_NaN();
		}
		levels = lmms::measureLoudness(withNans.data(), 240000, 1, 48000);
		checkLufs(levels, -15.0510, "1 kHz tone with a NaN every 997th frame");

		// The buffer is only read.
		QVERIFY2(before == tone, "measureLoudness modified the buffer");

		// No state survives a call and none leaks: the same buffer measures the
		// same number twice, and a tone measured before and after a very loud
		// call (a constant 1000.0, peak +60 dBFS) gives the same answer.
		const auto first = lmms::measureLoudness(tone.data(), 240000, 1, 48000);
		const auto again = lmms::measureLoudness(tone.data(), 240000, 1, 48000);
		QVERIFY2(first.integratedLufs.has_value() && again.integratedLufs.has_value()
				&& *first.integratedLufs == *again.integratedLufs,
			"measuring the same buffer twice gave different loudness");
		std::vector<sample_t> loud(19200, 1000.0f);
		const auto loudLevels = lmms::measureLoudness(loud.data(), 19200, 1, 48000);
		checkPeak(loudLevels, 60.0, "constant 1000.0 mono 19200 frames");
		const auto after = lmms::measureLoudness(tone.data(), 240000, 1, 48000);
		QVERIFY2(after.integratedLufs.has_value() && *after.integratedLufs == *again.integratedLufs,
			"a tone measured after a loud call measures differently");
	}

	// Every channel counts with weight 1.0: dual mono is +3.0103 LU over mono,
	// a silent channel changes nothing, uneven channels sum in power.
	void channel_weights_dual_mono_and_silent_channel()
	{
		const auto mono = lmms::measureLoudness(makeSine(240000, 1, 48000, 0.25, 1000.0).data(),
			240000, 1, 48000);
		checkLufs(mono, -15.0510, "1 kHz 0.25 mono 5 s 48 kHz");

		// The same tone duplicated into both channels: stereo power is summed,
		// not averaged, so exactly 3.0103 LU louder (within 0.02 LU).
		auto dual = makeSine(240000, 2, 48000, 0.25, 1000.0);
		const auto dualLevels = lmms::measureLoudness(dual.data(), 240000, 2, 48000);
		checkLufs(dualLevels, -12.0407, "1 kHz 0.25 dual mono 5 s 48 kHz");
		QVERIFY2(dualLevels.integratedLufs.has_value() && mono.integratedLufs.has_value()
				&& near(*dualLevels.integratedLufs - *mono.integratedLufs, 3.0103, 0.02),
			qPrintable("dual mono is "
				+ number(*dualLevels.integratedLufs - *mono.integratedLufs)
				+ " LU over mono, want 3.0103"));

		// A stereo buffer whose right channel is all zeros measures the same
		// as the mono one; with the silent channel on the left the same, so
		// every channel keeps its own filter state.
		auto leftOnly = makeSine(240000, 2, 48000, 0.25, 1000.0);
		for (f_cnt_t frame = 0; frame < 240000; ++frame)
		{
			leftOnly[frame * 2 + 1] = 0.0f;
		}
		const auto leftLevels = lmms::measureLoudness(leftOnly.data(), 240000, 2, 48000);
		checkLufs(leftLevels, -15.0510, "1 kHz 0.25 stereo with silent right channel");

		auto rightOnly = makeSine(240000, 2, 48000, 0.25, 1000.0);
		for (f_cnt_t frame = 0; frame < 240000; ++frame)
		{
			rightOnly[frame * 2] = 0.0f;
		}
		const auto rightLevels = lmms::measureLoudness(rightOnly.data(), 240000, 2, 48000);
		checkLufs(rightLevels, -15.0510, "1 kHz 0.25 stereo with silent left channel");

		// Uneven channels sum in power: 0.125 left with 0.5 right gives
		// -8.77 LUFS, and the peak is the loudest sample of either channel.
		std::vector<sample_t> uneven(240000 * 2);
		for (f_cnt_t frame = 0; frame < 240000; ++frame)
		{
			const double value = std::sin(2.0 * std::numbers::pi_v<double> * 1000.0
				* static_cast<double>(frame) / 48000.0);
			uneven[frame * 2] = static_cast<sample_t>(0.125 * value);
			uneven[frame * 2 + 1] = static_cast<sample_t>(0.5 * value);
		}
		const auto unevenLevels = lmms::measureLoudness(uneven.data(), 240000, 2, 48000);
		checkLufs(unevenLevels, -8.7671, "1 kHz stereo 0.125 left, 0.5 right");
		checkPeak(unevenLevels, -6.0206, "1 kHz stereo 0.125 left, 0.5 right");
	}

	// The -70 LUFS absolute gate and the 10 LU relative gate at their
	// boundaries, and the two gates chained onto each other.
	void gates_absolute_and_relative_at_their_boundaries()
	{
		// Absolute gate, both sides of -70 LUFS: amplitude 0.00043199 sits at
		// about -70.3 LUFS and must give no value at all; 0.000462416 at about
		// -69.7 LUFS must give one. The sample peak is reported either way.
		auto below = makeSine(144000, 1, 48000, 0.00043199, 1000.0);
		auto levels = lmms::measureLoudness(below.data(), 144000, 1, 48000);
		checkNoLoudness(levels, "1 kHz 0.00043199 (about -70.3 LUFS)");
		checkPeak(levels, -67.2905, "1 kHz 0.00043199");

		auto above = makeSine(144000, 1, 48000, 0.000462416, 1000.0);
		levels = lmms::measureLoudness(above.data(), 144000, 1, 48000);
		checkLufs(levels, -69.7091, "1 kHz 0.000462416 (about -69.7 LUFS)");
		checkPeak(levels, -66.6993, "1 kHz 0.000462416");

		// Relative gate: 4 s at 0.05 then 4 s 20 dB down measures the loud
		// part alone; a separation just under the flip (12.5 dB) keeps both
		// halves, just over it (13.5 dB) drops the quiet half. The threshold
		// is exactly 10 LU below the ungated mean, not more and not less.
		auto down20 = makeTwoPartClip(192000, 192000, 20.0, 0);
		levels = lmms::measureLoudness(down20.data(), 384000, 2, 48000);
		checkLufs(levels, -26.1844, "4 s 0.05 + 4 s 20 dB quieter, stereo");

		auto down125 = makeTwoPartClip(192000, 192000, 12.5, 0);
		levels = lmms::measureLoudness(down125.data(), 384000, 2, 48000);
		checkLufs(levels, -28.7927, "quiet half 12.5 dB down - both halves kept");

		auto down135 = makeTwoPartClip(192000, 192000, 13.5, 0);
		levels = lmms::measureLoudness(down135.data(), 384000, 2, 48000);
		checkLufs(levels, -26.1785, "quiet half 13.5 dB down - quiet half dropped");

		// The gates are chained: G is measured against, and selects from, the
		// absolute-gated blocks only. Appending 20 s of digital silence to the
		// 13.5 dB clip above changes the answer not at all - a G taken over all
		// blocks would give -28.95 here.
		auto withSilence = makeTwoPartClip(192000, 192000, 13.5, 960000);
		levels = lmms::measureLoudness(withSilence.data(), 1344000, 2, 48000);
		checkLufs(levels, -26.1785, "13.5 dB clip with 20 s of silence appended");

		// And a quiet part below -70 LUFS is out before the relative gate is
		// reached: 4 s at 0.000795 (about -65) followed by 4 s at 0.000355
		// (about -72) measures the loud half alone; selecting every block above
		// G instead would give -67.22.
		// makeTwoPartClip is built around the 0.05 reference level, so this
		// case builds its own buffer with the absolute amplitudes.
		std::vector<sample_t> quiet(384000);
		for (f_cnt_t frame = 0; frame < 384000; ++frame)
		{
			const double amplitude = frame < 192000 ? 0.000795 : 0.000355;
			quiet[frame] = static_cast<sample_t>(amplitude
				* std::sin(2.0 * std::numbers::pi_v<double> * 1000.0
					* static_cast<double>(frame) / 48000.0));
		}
		levels = lmms::measureLoudness(quiet.data(), 384000, 1, 48000);
		checkLufs(levels, -65.1348, "4 s at 0.000795 + 4 s at 0.000355 - loud half alone");
		checkPeak(levels, -61.9927, "4 s at 0.000795 + 4 s at 0.000355");
	}

	// 400 ms blocks with 75 % overlap, and only complete blocks count - at
	// both rates.
	void gating_block_geometry_and_overlap()
	{
		// A 1 kHz tone in the first 400 ms of a 1 s clip: the blocks straddling
		// the tone's end are silent and gate out, and the remaining mean is
		// diluted by the straddling ones - -17.09 LUFS, about 2 LU under the
		// same tone playing the whole second (-15.05). Without overlap the
		// tone's own block would stand alone at -15.05; with 50 % overlap it
		// would be -16.30.
		auto clip = makeSine(48000, 1, 48000, 0.25, 1000.0);
		for (f_cnt_t frame = 19200; frame < 48000; ++frame)
		{
			clip[frame] = 0.0f;
		}
		auto levels = lmms::measureLoudness(clip.data(), 48000, 1, 48000);
		checkLufs(levels, -17.0920, "tone in the first 400 ms of a 1 s clip");
		checkPeak(levels, -12.0412, "tone in the first 400 ms of a 1 s clip");

		// Only blocks lying completely inside the buffer count: at 48 kHz a
		// block is 19200 frames, so exactly 19200 frames measure, 19199 do not
		// (but still have a peak), and one frame more gives the same value.
		auto block48 = makeSine(19201, 1, 48000, 0.25, 1000.0);
		levels = lmms::measureLoudness(block48.data(), 19200, 1, 48000);
		checkLufs(levels, -15.0513, "exactly 19200 frames at 48 kHz");
		checkPeak(levels, -12.0412, "exactly 19200 frames at 48 kHz");

		levels = lmms::measureLoudness(block48.data(), 19199, 1, 48000);
		checkNoLoudness(levels, "19199 frames at 48 kHz - no complete block");
		checkPeak(levels, -12.0412, "19199 frames at 48 kHz - the peak is still there");

		levels = lmms::measureLoudness(block48.data(), 19201, 1, 48000);
		checkLufs(levels, -15.0513, "19201 frames at 48 kHz - still one block");

		// The same at 44.1 kHz, where a block is 17640 frames.
		auto block44 = makeSine(17640, 1, 44100, 0.25, 1000.0);
		levels = lmms::measureLoudness(block44.data(), 17640, 1, 44100);
		checkLufs(levels, -15.0468, "exactly 17640 frames at 44.1 kHz");
		checkPeak(levels, -12.0413, "exactly 17640 frames at 44.1 kHz");

		levels = lmms::measureLoudness(block44.data(), 17639, 1, 44100);
		checkNoLoudness(levels, "17639 frames at 44.1 kHz - no complete block");
		checkPeak(levels, -12.0413, "17639 frames at 44.1 kHz");
	}

	// The peak comes from the unfiltered input; refused requests echo the
	// request and measure nothing.
	void sample_peak_of_the_unfiltered_input()
	{
		// A full-scale 20 Hz tone: peak 0.0 dBFS, although the high-pass pulls
		// its K-weighted loudness down to -17.0 LUFS.
		auto low = makeSine(144000, 1, 48000, 1.0, 20.0);
		auto levels = lmms::measureLoudness(low.data(), 144000, 1, 48000);
		checkPeak(levels, 0.0, "20 Hz 1.0 mono 3 s 48 kHz");
		checkLufs(levels, -16.9771, "20 Hz 1.0 mono 3 s 48 kHz");
		QVERIFY2(levels.samplePeakDbFs.has_value() && levels.integratedLufs.has_value()
				&& *levels.samplePeakDbFs - *levels.integratedLufs > 16.5,
			"a full-scale 20 Hz tone is not ~17 LU quieter than its peak");

		// A single sample of -1.25: peak +1.94 dBFS, and a click of K-weighted
		// ringing measures -37.76 LUFS.
		std::vector<sample_t> click(144000, 0.0f);
		click[72000] = -1.25f;
		levels = lmms::measureLoudness(click.data(), 144000, 1, 48000);
		checkPeak(levels, 1.9382, "single sample of -1.25 in 3 s of zeros");
		checkLufs(levels, -37.7597, "single sample of -1.25 in 3 s of zeros");

		// A buffer shorter than one gating block still gets a peak, and exact
		// silence gets neither a peak nor a loudness.
		auto shortTone = makeSine(1000, 1, 48000, 0.25, 1000.0);
		levels = lmms::measureLoudness(shortTone.data(), 1000, 1, 48000);
		checkNoLoudness(levels, "1000 frames - no complete block");
		checkPeak(levels, -12.0412, "1000 frames - the peak is still there");

		std::vector<sample_t> silence(144000 * 2, 0.0f);
		levels = lmms::measureLoudness(silence.data(), 144000, 2, 48000);
		checkNoLoudness(levels, "3 s stereo silence");
		checkNoPeak(levels, "3 s stereo silence");

		// Nothing survives a call: 19200 mono frames of zeros measured right
		// after the constant 1000.0 (peak +60 dBFS) give neither loudness nor
		// peak.
		std::vector<sample_t> loud(19200, 1000.0f);
		levels = lmms::measureLoudness(loud.data(), 19200, 1, 48000);
		checkPeak(levels, 60.0, "constant 1000.0");
		std::vector<sample_t> zeros(19200, 0.0f);
		levels = lmms::measureLoudness(zeros.data(), 19200, 1, 48000);
		checkNoLoudness(levels, "zeros right after a constant 1000.0");
		checkNoPeak(levels, "zeros right after a constant 1000.0");

		// Unsupported requests are refused without measuring, but the four
		// plain fields echo the request, duration included.
		auto tone = makeSine(48000, 2, 48000, 0.25, 1000.0);
		for (int channels : {0, 3, -1})
		{
			levels = lmms::measureLoudness(tone.data(), 48000, channels, 48000);
			checkNoLoudness(levels, "channels " + QString::number(channels));
			checkNoPeak(levels, "channels " + QString::number(channels));
			QCOMPARE(levels.sampleRate, 48000);
			QCOMPARE(levels.channels, channels);
			QCOMPARE(static_cast<qint64>(levels.frames), static_cast<qint64>(48000));
			QVERIFY2(near(levels.duration, 1.0, 1e-9), qPrintable("duration " + number(levels.duration) + ", want 1.0"));
		}
		for (int sampleRate : {8000, 22050, 44101, 96000})
		{
			levels = lmms::measureLoudness(tone.data(), 48000, 2, sampleRate);
			checkNoLoudness(levels, "sample rate " + QString::number(sampleRate));
			checkNoPeak(levels, "sample rate " + QString::number(sampleRate));
			QCOMPARE(levels.sampleRate, sampleRate);
			QCOMPARE(levels.channels, 2);
		}

		// frames 0 measures nothing, and a null buffer is refused the same way
		// however large frames is.
		levels = lmms::measureLoudness(nullptr, 0, 2, 48000);
		checkNoLoudness(levels, "null buffer, 0 frames");
		checkNoPeak(levels, "null buffer, 0 frames");
		QCOMPARE(static_cast<qint64>(levels.frames), static_cast<qint64>(0));
		QVERIFY2(levels.duration == 0.0, qPrintable("duration " + number(levels.duration) + ", want 0.0"));

		levels = lmms::measureLoudness(nullptr, 48000, 2, 48000);
		checkNoLoudness(levels, "null buffer, 48000 frames");
		checkNoPeak(levels, "null buffer, 48000 frames");
		QCOMPARE(levels.sampleRate, 48000);
		QCOMPARE(levels.channels, 2);
		QCOMPARE(static_cast<qint64>(levels.frames), static_cast<qint64>(48000));
		QVERIFY2(near(levels.duration, 1.0, 1e-9), qPrintable("duration " + number(levels.duration) + ", want 1.0"));

		// A sample rate of 0 or less echoes duration 0.0.
		levels = lmms::measureLoudness(tone.data(), 48000, 2, 0);
		checkNoLoudness(levels, "sample rate 0");
		checkNoPeak(levels, "sample rate 0");
		QVERIFY2(levels.duration == 0.0, qPrintable("duration " + number(levels.duration) + ", want 0.0"));
		levels = lmms::measureLoudness(tone.data(), 48000, 2, -48000);
		checkNoLoudness(levels, "sample rate -48000");
		checkNoPeak(levels, "sample rate -48000");
		QVERIFY2(levels.duration == 0.0, qPrintable("duration " + number(levels.duration) + ", want 0.0"));

		// A default-constructed LoudnessLevels: 0, 0, 0, 0.0 and both empty.
		const LoudnessLevels empty{};
		QCOMPARE(empty.sampleRate, 0);
		QCOMPARE(empty.channels, 0);
		QCOMPARE(static_cast<qint64>(empty.frames), static_cast<qint64>(0));
		QVERIFY2(empty.duration == 0.0, qPrintable("duration " + number(empty.duration) + ", want 0.0"));
		checkNoLoudness(empty, "default-constructed LoudnessLevels");
		checkNoPeak(empty, "default-constructed LoudnessLevels");
	}
};

QTEST_GUILESS_MAIN(Loudness1770Test)

#include "Loudness1770Test.moc"
