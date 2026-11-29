/*
 * AudioAnalysisTest.cpp - unit tests for lmms::analyzeSamples() and
 *                        lmms::analyzeSampleFile()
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
#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QString>
#include <QTemporaryDir>

#include "AudioAnalysis.h"
#include "Engine.h"
#include "LmmsTypes.h"
#include "SampleFrame.h"

namespace {

using lmms::AudioLevels;
using lmms::ChannelLevels;
using lmms::ch_cnt_t;
using lmms::f_cnt_t;
using lmms::SampleFrame;
using lmms::sample_t;

// The tolerance the level comparisons have to hold to - 1e-9, as in the spec.
constexpr double tolerance = 1e-9;

QString number(double value)
{
	return QString::number(value, 'e', 15);
}

bool near(double actual, double expected)
{
	return std::fabs(actual - expected) <= tolerance;
}

//! Compares one channel's statistics against `expected`, naming the field that
//! is off, so a failing run says what went wrong instead of just failing.
void checkChannel(const ChannelLevels& out, const ChannelLevels& expected, const QString& what)
{
	QVERIFY2(near(out.peak, expected.peak),
		qPrintable(what + ": peak " + number(out.peak) + ", want " + number(expected.peak)));
	QVERIFY2(near(out.rms, expected.rms),
		qPrintable(what + ": rms " + number(out.rms) + ", want " + number(expected.rms)));
	QVERIFY2(near(out.dcOffset, expected.dcOffset),
		qPrintable(what + ": dcOffset " + number(out.dcOffset) + ", want " + number(expected.dcOffset)));
	QCOMPARE(out.clippedSamples, expected.clippedSamples);
	QCOMPARE(out.longestClippedRun, expected.longestClippedRun);
	QCOMPARE(out.leadingSilentFrames, expected.leadingSilentFrames);
	QCOMPARE(out.trailingSilentFrames, expected.trailingSilentFrames);
}

//! Every field of both channels is 0.
void checkAllZero(const AudioLevels& out, const QString& what)
{
	QCOMPARE(out.frames, f_cnt_t(0));
	QCOMPARE(out.duration, 0.0);
	for (ch_cnt_t channel = 0; channel < lmms::DEFAULT_CHANNELS; ++channel)
	{
		checkChannel(out.channels[channel], ChannelLevels{}, what + ", channel " + QString::number(channel));
	}
}

//! A buffer of `count` frames holding `value` in both channels.
std::vector<SampleFrame> constant(f_cnt_t count, float value)
{
	return std::vector<SampleFrame>(size_t(count), SampleFrame(value, value));
}

//! A square wave: alternating +-`amplitude`, `count` frames.
std::vector<SampleFrame> squareWave(f_cnt_t count, float amplitude)
{
	auto buffer = std::vector<SampleFrame>(size_t(count));
	for (f_cnt_t frame = 0; frame < count; ++frame)
	{
		const float value = frame % 2 == 0 ? amplitude : -amplitude;
		buffer[size_t(frame)] = SampleFrame(value, value);
	}
	return buffer;
}

//! A sine of `count` frames, `amplitude`, `framesPerPeriod` frames per period -
//! sampled at the zero crossings and the extremes when the period is a whole
//! number of frames, so the exact answers are known.
std::vector<SampleFrame> sineWave(f_cnt_t count, float amplitude, f_cnt_t framesPerPeriod)
{
	auto buffer = std::vector<SampleFrame>(size_t(count));
	for (f_cnt_t frame = 0; frame < count; ++frame)
	{
		const double phase = 2.0 * std::numbers::pi * double(frame) / double(framesPerPeriod);
		const auto value = sample_t(amplitude * std::sin(phase));
		buffer[size_t(frame)] = SampleFrame(value, value);
	}
	return buffer;
}

//! A buffer from explicit (left, right) pairs.
std::vector<SampleFrame> stereo(const std::vector<std::pair<float, float>>& values)
{
	auto buffer = std::vector<SampleFrame>();
	buffer.reserve(values.size());
	for (const auto& [left, right] : values)
	{
		buffer.emplace_back(left, right);
	}
	return buffer;
}

//! An independent pass over `samples`: the seven per-channel fields computed
//! straight from the values, with their own loops and their own accumulators.
ChannelLevels referenceLevels(const std::vector<double>& samples, double silenceThreshold)
{
	auto out = ChannelLevels{};
	if (samples.empty())
	{
		return out;
	}

	const auto count = static_cast<double>(samples.size());
	const double sum = std::accumulate(samples.begin(), samples.end(), 0.0);
	const double sumOfSquares = std::accumulate(samples.begin(), samples.end(), 0.0,
		[](double total, double sample) { return total + sample * sample; });

	out.peak = std::fabs(*std::max_element(samples.begin(), samples.end(),
		[](double a, double b) { return std::fabs(a) < std::fabs(b); }));
	out.rms = std::sqrt(sumOfSquares / count);
	out.dcOffset = sum / count;

	for (const double sample : samples)
	{
		if (std::fabs(sample) >= 1.0)
		{
			++out.clippedSamples;
		}
	}

	// Longest run: every start position is walked to its own end.
	for (size_t start = 0; start < samples.size(); ++start)
	{
		if (std::fabs(samples[start]) < 1.0)
		{
			continue;
		}
		size_t length = 0;
		while (start + length < samples.size() && std::fabs(samples[start + length]) >= 1.0)
		{
			++length;
		}
		out.longestClippedRun = std::max(out.longestClippedRun, static_cast<f_cnt_t>(length));
	}

	for (size_t frame = 0; frame < samples.size() && std::fabs(samples[frame]) < silenceThreshold; ++frame)
	{
		++out.leadingSilentFrames;
	}
	for (size_t frame = samples.size(); frame > 0 && std::fabs(samples[frame - 1]) < silenceThreshold; --frame)
	{
		++out.trailingSilentFrames;
	}

	return out;
}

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

void appendFloat(QByteArray& out, float value)
{
	quint32 bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	append32(out, bits);
}

//! Writes a little-endian 32-bit float WAV (format 3) of `interleaved`, which
//! holds `channels` channels - the decoder passes float samples through
//! unchanged, so what is written is exactly what gets analyzed.
bool writeFloatWav(const QString& path, int sampleRate, int channels,
	const std::vector<float>& interleaved)
{
	QByteArray out;
	const quint32 rate = quint32(sampleRate);
	const quint32 dataSize = quint32(interleaved.size()) * 4;

	out.append("RIFF", 4);
	append32(out, 36 + dataSize);
	out.append("WAVE", 4);
	out.append("fmt ", 4);
	append32(out, 16); // fmt chunk size
	append16(out, 3); // IEEE float
	append16(out, quint16(channels));
	append32(out, rate);
	append32(out, rate * quint32(channels) * 4); // byte rate
	append16(out, quint16(channels * 4)); // block align
	append16(out, 32); // bits per sample
	out.append("data", 4);
	append32(out, dataSize);
	for (const float sample : interleaved)
	{
		appendFloat(out, sample);
	}

	QFile file(path);
	if (!file.open(QIODevice::WriteOnly))
	{
		return false;
	}
	file.write(out);
	return true;
}

bool writeBytes(const QString& path, const QByteArray& bytes)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly))
	{
		return false;
	}
	file.write(bytes);
	return true;
}

//! The sample written at `frame` of `channel` into the test WAVs: small exact
//! dyadic values between -1.25 and 1.25, with six silent frames at the start and
//! four near-silent frames at the end, so clipping, values above 1.0, silence at
//! both ends and two thresholds disagreeing all occur in a known pattern.
double written(f_cnt_t frame, f_cnt_t frames, int channel)
{
	if (frame < 6)
	{
		return 0.0;
	}
	if (frame + 4 >= frames)
	{
		return double(int((frame * 5 + channel) % 3)) / 16.0;
	}
	return double(int((frame * 7 + channel * 11) % 21) - 10) / 8.0;
}

//! The `channels` channel, `frames` frame, `sampleRate` Hz float WAV of the
//! `written()` samples, plus the values of each channel as doubles.
bool writeTestWav(const QString& path, int sampleRate, int channels, f_cnt_t frames,
	std::vector<std::vector<double>>* writtenChannels)
{
	auto interleaved = std::vector<float>();
	interleaved.reserve(size_t(frames) * size_t(channels));
	*writtenChannels = std::vector<std::vector<double>>(size_t(channels));

	for (f_cnt_t frame = 0; frame < frames; ++frame)
	{
		for (int channel = 0; channel < channels; ++channel)
		{
			const double value = written(frame, frames, channel);
			interleaved.push_back(float(value));
			(*writtenChannels)[size_t(channel)].push_back(value);
		}
	}

	return writeFloatWav(path, sampleRate, channels, interleaved);
}

} // namespace

class AudioAnalysisTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		lmms::Engine::init(true);
	}

	void cleanupTestCase()
	{
		lmms::Engine::destroy();
	}

	// Generated signals whose answers are known in closed form: a square wave of
	// +-0.5 is 0.5 peak, 0.5 rms and 0 DC, a sine of amplitude 0.5 at a quarter
	// of the sample rate is 0.5 peak and 0.5/sqrt(2) rms - in both channels, to
	// within 1e-9, and nothing clipped or silent.
	void levels_of_generated_signals_match_the_known_answers()
	{
		const f_cnt_t count = 1000;
		const int rate = 44100;

		// Square wave of +-0.5: every sample is +-0.5, so peak and rms are both
		// 0.5 exactly and the mean of the pairs cancels to 0.
		const auto square = squareWave(count, 0.5f);
		const auto squareLevels = lmms::analyzeSamples(square.data(), count, rate, 0.001);
		QCOMPARE(squareLevels.frames, count);
		QCOMPARE(squareLevels.sampleRate, rate);
		QVERIFY2(near(squareLevels.duration, double(count) / rate),
			qPrintable("square: duration " + number(squareLevels.duration)));
		const auto squareExpected = ChannelLevels{
			0.5, 0.5, 0.0, f_cnt_t(0), f_cnt_t(0), f_cnt_t(0), f_cnt_t(0)};
		checkChannel(squareLevels.channels[0], squareExpected, "square, left");
		checkChannel(squareLevels.channels[1], squareExpected, "square, right");

		// Sine of amplitude 0.5 at a quarter of the sample rate: the samples are
		// 0, 0.5, 0, -0.5, ... so peak 0.5, rms 0.5/sqrt(2), DC 0. Its very first
		// sample is exactly 0.0, which is silent at any positive threshold, so
		// the leading count is 1; the last frame lands on -0.5, so the trailing
		// count is 0.
		const auto sine = sineWave(count, 0.5f, 4);
		const auto sineLevels = lmms::analyzeSamples(sine.data(), count, rate, 0.001);
		const auto sineExpected = ChannelLevels{
			0.5, 0.5 / std::sqrt(2.0), 0.0, f_cnt_t(0), f_cnt_t(0), f_cnt_t(1), f_cnt_t(0)};
		checkChannel(sineLevels.channels[0], sineExpected, "sine, left");
		checkChannel(sineLevels.channels[1], sineExpected, "sine, right");

		// Two channels of different content: both match their own known answer,
		// and their rms values differ.
		auto mixed = std::vector<SampleFrame>();
		mixed.reserve(size_t(count));
		for (f_cnt_t frame = 0; frame < count; ++frame)
		{
			mixed.emplace_back(square[size_t(frame)][0], sine[size_t(frame)][1]);
		}
		const auto mixedLevels = lmms::analyzeSamples(mixed.data(), count, rate, 0.001);
		checkChannel(mixedLevels.channels[0], squareExpected, "mixed, left (square)");
		checkChannel(mixedLevels.channels[1], sineExpected, "mixed, right (sine)");
		QVERIFY2(std::fabs(mixedLevels.channels[0].rms - mixedLevels.channels[1].rms) > 1e-3,
			"rms must differ between channels holding different content");

		// DC offset keeps its sign: everything at -0.25 gives DC -0.25, not 0.25.
		const auto negative = constant(count, -0.25f);
		const auto negativeLevels = lmms::analyzeSamples(negative.data(), count, rate, 0.001);
		const auto negativeExpected = ChannelLevels{
			0.25, 0.25, -0.25, f_cnt_t(0), f_cnt_t(0), f_cnt_t(0), f_cnt_t(0)};
		checkChannel(negativeLevels.channels[0], negativeExpected, "all -0.25, left");
		checkChannel(negativeLevels.channels[1], negativeExpected, "all -0.25, right");
		QVERIFY2(negativeLevels.channels[0].dcOffset < 0.0, "dcOffset has to keep its sign");

		// A signal that only just stays under 1.0 is not clipped at all.
		const auto justUnder = constant(count, 0.999999f);
		const auto justUnderLevels = lmms::analyzeSamples(justUnder.data(), count, rate, 1e-9);
		QCOMPARE(justUnderLevels.channels[0].clippedSamples, f_cnt_t(0));
		QCOMPARE(justUnderLevels.channels[0].longestClippedRun, f_cnt_t(0));
		// Compared against the float itself: 0.999999 is not representable in
		// float, and the sample stored is double(0.999999f).
		QVERIFY2(near(justUnderLevels.channels[0].peak, double(0.999999f)),
			qPrintable("peak of 0.999999f: " + number(justUnderLevels.channels[0].peak)));
	}

	// Clipping is per channel and counts at least 1.0: a sample of exactly 1.0
	// and one of 1.5 count, 0.999999 does not, and the longest run is the longest
	// run of that channel - not cut short at the end, not replaced by a shorter
	// run that comes later, and not joined across channels.
	void clipping_counts_and_longest_clipped_run_per_channel()
	{
		// A run of three that reaches the last frame, and a right channel that
		// stays under 1.0 the whole time (0.9, and 0.999999f at the end).
		const auto reachingEnd = stereo({
			{1.0f, 0.9f}, {-1.0f, 0.9f}, {0.5f, 0.9f}, {0.25f, 0.9f},
			{0.25f, 0.9f}, {1.0f, 0.9f}, {1.0f, 0.999999f}, {1.0f, 0.999999f}});
		const auto endLevels = lmms::analyzeSamples(reachingEnd.data(), f_cnt_t(reachingEnd.size()), 44100, 0.001);
		QCOMPARE(endLevels.channels[0].clippedSamples, f_cnt_t(5));
		QCOMPARE(endLevels.channels[0].longestClippedRun, f_cnt_t(3));
		QVERIFY2(near(endLevels.channels[0].peak, 1.0), "peak of a clipped channel");
		QCOMPARE(endLevels.channels[1].clippedSamples, f_cnt_t(0));
		QCOMPARE(endLevels.channels[1].longestClippedRun, f_cnt_t(0));

		// A shorter clipped run after a longer one: 4 clipped samples, longest
		// run 3, in the left channel; 3 clipped, longest 2, in the right.
		const auto longThenShort = stereo({
			{1.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 1.0f},
			{1.0f, 0.0f}, {0.0f, 0.0f}});
		const auto runLevels = lmms::analyzeSamples(longThenShort.data(), f_cnt_t(longThenShort.size()), 44100, 0.001);
		QCOMPARE(runLevels.channels[0].clippedSamples, f_cnt_t(4));
		QCOMPARE(runLevels.channels[0].longestClippedRun, f_cnt_t(3));
		QCOMPARE(runLevels.channels[1].clippedSamples, f_cnt_t(3));
		QCOMPARE(runLevels.channels[1].longestClippedRun, f_cnt_t(2));

		// Clipped samples in the same frame are two runs of one, not a run of
		// two: each channel sees 2 clipped samples with a longest run of 2.
		const auto bothClipped = stereo({{1.0f, 1.0f}, {-1.0f, -1.0f}, {0.0f, 0.0f}});
		const auto bothLevels = lmms::analyzeSamples(bothClipped.data(), f_cnt_t(bothClipped.size()), 44100, 0.001);
		QCOMPARE(bothLevels.channels[0].clippedSamples, f_cnt_t(2));
		QCOMPARE(bothLevels.channels[0].longestClippedRun, f_cnt_t(2));
		QCOMPARE(bothLevels.channels[1].clippedSamples, f_cnt_t(2));
		QCOMPARE(bothLevels.channels[1].longestClippedRun, f_cnt_t(2));

		// Above 1.0: counted once, and peak keeps its full magnitude.
		const auto over = stereo({{1.5f, 0.5f}, {-1.0f, 0.5f}, {1.0f, 0.5f}});
		const auto overLevels = lmms::analyzeSamples(over.data(), f_cnt_t(over.size()), 44100, 0.001);
		QCOMPARE(overLevels.channels[0].clippedSamples, f_cnt_t(3));
		QCOMPARE(overLevels.channels[0].longestClippedRun, f_cnt_t(3));
		QVERIFY2(near(overLevels.channels[0].peak, 1.5),
			qPrintable("peak above 1.0: " + number(overLevels.channels[0].peak)));
		QCOMPARE(overLevels.channels[1].clippedSamples, f_cnt_t(0));
		QVERIFY2(near(overLevels.channels[1].peak, 0.5), "peak of a channel that stays under 1.0");
	}

	// Silence follows the threshold: strictly below it, counted from each end in,
	// stopping at the first sample that is not silent, per channel, and never
	// below a threshold of 0.
	void silence_at_the_start_and_the_end_follows_the_threshold()
	{
		// Left: three quiet frames, five loud, two quiet. Right: quiet
		// throughout, at 0.0002.
		auto ends = std::vector<SampleFrame>();
		for (f_cnt_t frame = 0; frame < 10; ++frame)
		{
			const float left = frame < 3 || frame >= 8 ? 0.0005f : 0.75f;
			ends.emplace_back(left, 0.0002f);
		}

		// 0.0005 and 0.0002 are silent at 0.001; the 0.75 frames are not.
		const auto wide = lmms::analyzeSamples(ends.data(), f_cnt_t(ends.size()), 44100, 0.001);
		QCOMPARE(wide.channels[0].leadingSilentFrames, f_cnt_t(3));
		QCOMPARE(wide.channels[0].trailingSilentFrames, f_cnt_t(2));
		QCOMPARE(wide.channels[1].leadingSilentFrames, f_cnt_t(10));
		QCOMPARE(wide.channels[1].trailingSilentFrames, f_cnt_t(10));

		// The same buffer at a lower threshold: nothing is silent at 0.0001.
		const auto narrow = lmms::analyzeSamples(ends.data(), f_cnt_t(ends.size()), 44100, 0.0001);
		QCOMPARE(narrow.channels[0].leadingSilentFrames, f_cnt_t(0));
		QCOMPARE(narrow.channels[0].trailingSilentFrames, f_cnt_t(0));
		QCOMPARE(narrow.channels[1].leadingSilentFrames, f_cnt_t(0));
		QCOMPARE(narrow.channels[1].trailingSilentFrames, f_cnt_t(0));

		// A threshold of 0 or less makes nothing silent - not even an all-zero
		// channel.
		const auto silentChannel = constant(10, 0.0f);
		for (const double threshold : {0.0, -0.5})
		{
			const auto levels = lmms::analyzeSamples(silentChannel.data(), f_cnt_t(silentChannel.size()), 44100, threshold);
			QCOMPARE(levels.channels[0].leadingSilentFrames, f_cnt_t(0));
			QCOMPARE(levels.channels[0].trailingSilentFrames, f_cnt_t(0));
			QCOMPARE(levels.channels[1].leadingSilentFrames, f_cnt_t(0));
			QCOMPARE(levels.channels[1].trailingSilentFrames, f_cnt_t(0));
		}

		// Exactly at the threshold is not silent; below it is.
		const auto atThreshold = lmms::analyzeSamples(constant(7, 0.5f).data(), 7, 44100, 0.5);
		QCOMPARE(atThreshold.channels[0].leadingSilentFrames, f_cnt_t(0));
		QCOMPARE(atThreshold.channels[0].trailingSilentFrames, f_cnt_t(0));
		const auto belowThreshold = lmms::analyzeSamples(constant(7, 0.4999f).data(), 7, 44100, 0.5);
		QCOMPARE(belowThreshold.channels[0].leadingSilentFrames, f_cnt_t(7));
		QCOMPARE(belowThreshold.channels[0].trailingSilentFrames, f_cnt_t(7));
		// Compared in double: 0.9f widens to just under 0.9, so it is silent at
		// the threshold 0.9 - narrowing the threshold to float would say no.
		const auto floatThreshold = lmms::analyzeSamples(constant(7, 0.9f).data(), 7, 44100, 0.9);
		QCOMPARE(floatThreshold.channels[0].leadingSilentFrames, f_cnt_t(7));
		QCOMPARE(floatThreshold.channels[0].trailingSilentFrames, f_cnt_t(7));

		// The count stops at the first non-silent sample: it never skips over a
		// loud sample to reach quieter ones.
		const auto middle = stereo({{0.0f, 0.0f}, {0.9f, 0.0f}, {0.0f, 0.9f}, {0.0f, 0.0f}});
		const auto middleLevels = lmms::analyzeSamples(middle.data(), f_cnt_t(middle.size()), 44100, 0.5);
		QCOMPARE(middleLevels.channels[0].leadingSilentFrames, f_cnt_t(1));
		QCOMPARE(middleLevels.channels[0].trailingSilentFrames, f_cnt_t(2));
		QCOMPARE(middleLevels.channels[1].leadingSilentFrames, f_cnt_t(2));
		QCOMPARE(middleLevels.channels[1].trailingSilentFrames, f_cnt_t(1));
	}

	// A missing path, an empty path, a directory, a text file, a zero-byte file
	// and a truncated header all give no result at all.
	void an_unreadable_file_gives_no_result()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		QVERIFY(writeBytes(dir.path() + "/text.txt", "this is not audio, it is a text file\n"));
		QVERIFY(writeBytes(dir.path() + "/empty.wav", QByteArray()));
		QByteArray truncated;
		truncated.append("RIFF", 4);
		truncated.append(4, char(0));
		truncated.append("WAVE", 4);
		truncated.append("fmt ", 4);
		truncated.append(8, char(0)); // a fmt chunk cut short
		QVERIFY(writeBytes(dir.path() + "/truncated.wav", truncated));

		const std::vector<std::pair<QString, QString>> unreadable = {
			{"missing file", dir.path() + "/does_not_exist.wav"},
			{"empty path", QString()},
			{"a directory", dir.path()},
			{"a text file", dir.path() + "/text.txt"},
			{"a zero-byte file", dir.path() + "/empty.wav"},
			{"a truncated header", dir.path() + "/truncated.wav"},
		};
		for (const auto& [what, path] : unreadable)
		{
			const auto levels = lmms::analyzeSampleFile(path, 0.001);
			QVERIFY2(!levels.has_value(), qPrintable(what + " has to give no result"));
		}
	}

	// 100000 frames of 0.1f and a constant 0.9f: a float accumulator misses the
	// first by ~1e-5 and a float product misses the second by ~8e-9.
	void the_exact_answers_a_float_accumulator_would_miss()
	{
		const f_cnt_t count = 100000;
		const auto pointOne = constant(count, 0.1f);
		const auto levels = lmms::analyzeSamples(pointOne.data(), count, 44100, 0.001);
		const double exact = double(0.1f);
		for (ch_cnt_t channel = 0; channel < lmms::DEFAULT_CHANNELS; ++channel)
		{
			QVERIFY2(near(levels.channels[channel].peak, exact),
				qPrintable("100000 x 0.1f peak: " + number(levels.channels[channel].peak)));
			QVERIFY2(near(levels.channels[channel].rms, exact),
				qPrintable("100000 x 0.1f rms: " + number(levels.channels[channel].rms)));
			QVERIFY2(near(std::fabs(levels.channels[channel].dcOffset), exact),
				qPrintable("100000 x 0.1f dcOffset: " + number(levels.channels[channel].dcOffset)));
		}

		const auto nine = constant(count, 0.9f);
		const auto nineLevels = lmms::analyzeSamples(nine.data(), count, 44100, 0.001);
		const double nineExact = double(0.9f);
		QVERIFY2(near(nineLevels.channels[0].rms, nineExact),
			qPrintable("constant 0.9f rms: " + number(nineLevels.channels[0].rms)));
		QVERIFY2(near(nineLevels.channels[1].rms, nineExact),
			qPrintable("constant 0.9f rms, right: " + number(nineLevels.channels[1].rms)));
	}

	// duration is frames / sampleRate, and 0 for a sample rate that is not
	// positive; frames and sampleRate come back exactly as they were given.
	void duration_and_the_given_frame_count_and_sample_rate()
	{
		const auto buffer = constant(480, 0.5f);

		const auto rate48 = lmms::analyzeSamples(buffer.data(), 480, 48000, 0.001);
		QCOMPARE(rate48.frames, f_cnt_t(480));
		QCOMPARE(rate48.sampleRate, 48000);
		QVERIFY2(near(rate48.duration, 0.01), qPrintable("480/48000: " + number(rate48.duration)));

		const auto rateZero = lmms::analyzeSamples(buffer.data(), 480, 0, 0.001);
		QCOMPARE(rateZero.frames, f_cnt_t(480));
		QCOMPARE(rateZero.sampleRate, 0);
		QCOMPARE(rateZero.duration, 0.0);

		const auto rateNegative = lmms::analyzeSamples(buffer.data(), 480, -44100, 0.001);
		QCOMPARE(rateNegative.frames, f_cnt_t(480));
		QCOMPARE(rateNegative.sampleRate, -44100);
		QCOMPARE(rateNegative.duration, 0.0);
	}

	// Nothing to measure is not an error: a null buffer with 0 frames and a
	// decoded file with 0 frames both give a result of all zeros.
	void zero_frames_give_all_zeros()
	{
		checkAllZero(lmms::analyzeSamples(nullptr, 0, 44100, 0.5), "null buffer, 0 frames");
		checkAllZero(lmms::analyzeSamples(nullptr, 0, 0, 0.0), "null buffer, 0 frames, 0 Hz");

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const auto path = dir.path() + "/empty_frames.wav";
		QVERIFY(writeFloatWav(path, 8000, 2, std::vector<float>()));

		const auto levels = lmms::analyzeSampleFile(path, 0.5);
		QVERIFY2(levels.has_value(), "a decoded file with zero frames is a successful analysis");
		QCOMPARE(levels->sampleRate, 8000);
		checkAllZero(*levels, "zero-frame file");
	}

	// A real file: its own sample rate and frame count, and its numbers match an
	// independent pass over the samples written, at a low and at a high silence
	// threshold. Mono gives two identical channels; a 4-channel file is analyzed
	// as its first two. A relative path is read from the current directory.
	void a_real_file_is_measured_like_an_independent_pass_over_its_samples()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const f_cnt_t frames = 100;

		std::vector<std::vector<double>> channels;

		// Stereo, at a rate the engine does not run at, so the file's own rate
		// has to show up.
		const auto stereoPath = dir.path() + "/stereo.wav";
		QVERIFY(writeTestWav(stereoPath, 22050, 2, frames, &channels));
		QCOMPARE(channels.size(), size_t(2));

		for (const double threshold : {0.01, 0.5})
		{
			const auto levels = lmms::analyzeSampleFile(stereoPath, threshold);
			QVERIFY2(levels.has_value(), "a valid float WAV decodes");
			QCOMPARE(levels->sampleRate, 22050);
			QCOMPARE(levels->frames, frames);
			QVERIFY2(near(levels->duration, double(frames) / 22050.0),
				qPrintable("duration: " + number(levels->duration)));
			for (ch_cnt_t channel = 0; channel < lmms::DEFAULT_CHANNELS; ++channel)
			{
				checkChannel(levels->channels[channel],
					referenceLevels(channels[size_t(channel)], threshold),
					"stereo, channel " + QString::number(channel) + ", threshold " + number(threshold));
			}
			// The two thresholds really do disagree on this file.
			if (near(threshold, 0.5))
			{
				QVERIFY(levels->channels[0].leadingSilentFrames > 0);
				QVERIFY(levels->channels[0].trailingSilentFrames > 0);
			}
		}

		// Mono: the decoder up-mixes, so both channels hold the same thing.
		const auto monoPath = dir.path() + "/mono.wav";
		QVERIFY(writeTestWav(monoPath, 11025, 1, frames, &channels));
		const auto mono = lmms::analyzeSampleFile(monoPath, 0.5);
		QVERIFY(mono.has_value());
		QCOMPARE(mono->sampleRate, 11025);
		QCOMPARE(mono->frames, frames);
		checkChannel(mono->channels[0], referenceLevels(channels[0], 0.5), "mono, left");
		checkChannel(mono->channels[1], referenceLevels(channels[0], 0.5), "mono, right");

		// 4 channels: analyzed as the first two - channels 3 and 4 hold a loud
		// constant, which must not show up anywhere.
		auto interleaved = std::vector<float>();
		interleaved.reserve(size_t(frames) * 4);
		std::vector<std::vector<double>> four;
		four.resize(4);
		for (f_cnt_t frame = 0; frame < frames; ++frame)
		{
			for (int channel = 0; channel < 4; ++channel)
			{
				const double value = channel < 2 ? written(frame, frames, channel) : 4.0;
				interleaved.push_back(float(value));
				four[size_t(channel)].push_back(value);
			}
		}
		const auto fourPath = dir.path() + "/four.wav";
		QVERIFY(writeFloatWav(fourPath, 8000, 4, interleaved));
		const auto fourLevels = lmms::analyzeSampleFile(fourPath, 0.5);
		QVERIFY(fourLevels.has_value());
		QCOMPARE(fourLevels->sampleRate, 8000);
		QCOMPARE(fourLevels->frames, frames);
		checkChannel(fourLevels->channels[0], referenceLevels(four[0], 0.5), "4-channel, first");
		checkChannel(fourLevels->channels[1], referenceLevels(four[1], 0.5), "4-channel, second");
		QVERIFY2(fourLevels->channels[0].peak < 4.0, "the third and fourth channel must not be analyzed");

		// A relative path resolves against the current working directory.
		const QString previous = QDir::currentPath();
		QVERIFY(QDir::setCurrent(dir.path()));
		const auto relative = lmms::analyzeSampleFile("stereo.wav", 0.5);
		QVERIFY(QDir::setCurrent(previous));
		const auto absolute = lmms::analyzeSampleFile(stereoPath, 0.5);
		QVERIFY(relative.has_value());
		QVERIFY(absolute.has_value());
		checkChannel(relative->channels[0], absolute->channels[0], "relative path, left");
		checkChannel(relative->channels[1], absolute->channels[1], "relative path, right");
	}

	// The buffer is only read: analyzing leaves it alone, and doing it twice
	// gives exactly the same numbers.
	void the_buffer_is_not_modified_and_the_analysis_repeats()
	{
		auto buffer = stereo({{1.0f, 0.0f}, {-1.0f, 0.25f}, {0.5f, -1.5f}, {0.0f, 0.0f},
			{0.75f, 0.999999f}, {-0.001f, 0.0f}});
		const auto copy = buffer;

		const auto first = lmms::analyzeSamples(buffer.data(), f_cnt_t(buffer.size()), 44100, 0.01);
		const auto second = lmms::analyzeSamples(buffer.data(), f_cnt_t(buffer.size()), 44100, 0.01);

		for (size_t frame = 0; frame < buffer.size(); ++frame)
		{
			for (ch_cnt_t channel = 0; channel < lmms::DEFAULT_CHANNELS; ++channel)
			{
				QCOMPARE(buffer[frame][channel], copy[frame][channel]);
			}
		}
		checkChannel(first.channels[0], second.channels[0], "repeat, left");
		checkChannel(first.channels[1], second.channels[1], "repeat, right");
		QCOMPARE(first.frames, second.frames);
		QCOMPARE(first.sampleRate, second.sampleRate);
		QCOMPARE(first.duration, second.duration);
	}
};

QTEST_GUILESS_MAIN(AudioAnalysisTest)

#include "AudioAnalysisTest.moc"
