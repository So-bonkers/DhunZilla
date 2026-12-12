/*
 * ReduceNoiseTest.cpp - unit tests for lmms::reduceNoise()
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

#include <QString>
#include <QtTest>

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>
#include <random>
#include <vector>

#include "ReduceNoise.h"
#include "SampleFrame.h"

namespace {

using lmms::f_cnt_t;
using lmms::reduceNoise;
using lmms::SampleFrame;
using lmms::sample_t;

// Rule 11's ceiling: the output may never carry more energy than the input,
// up to the rounding of the whole transform chain.
constexpr double energyCeiling = 1.000001;

// The sum of squares of one channel over the frames from..to: the energy of
// that stretch of the buffer.
auto channelEnergy(const std::vector<SampleFrame>& buffer, int channel,
	f_cnt_t from, f_cnt_t to) -> double
{
	auto energy = 0.0;
	for (f_cnt_t t = from; t < to; ++t)
	{
		const auto sample = static_cast<double>(
			buffer[static_cast<size_t>(t)][static_cast<size_t>(channel)]);
		energy += sample * sample;
	}
	return energy;
}

auto channelEnergy(const std::vector<SampleFrame>& buffer, int channel) -> double
{
	return channelEnergy(buffer, channel, 0, static_cast<f_cnt_t>(buffer.size()));
}

// The level of `measurement` against `reference` in decibels: negative means
// less energy in the output than in the input.
auto levelDb(double reference, double measurement) -> double
{
	return 10.0 * std::log10(measurement / reference);
}

// The relative rms error of `out` against `reference` over one channel.
auto relativeRmsError(const std::vector<SampleFrame>& out,
	const std::vector<SampleFrame>& reference, int channel) -> double
{
	auto error = 0.0;
	auto referenceEnergy = 0.0;
	for (size_t t = 0; t < reference.size(); ++t)
	{
		const auto a = static_cast<double>(out[t][channel]);
		const auto b = static_cast<double>(reference[t][channel]);
		error += (a - b) * (a - b);
		referenceEnergy += b * b;
	}
	return std::sqrt(error / referenceEnergy);
}

// Two channels of a buffer, sample for sample, as they sit in memory: -0.0 and
// 0.0 are different, a NaN stays a NaN.
auto channelIsBitIdentical(const std::vector<SampleFrame>& a,
	const std::vector<SampleFrame>& b, int channel) -> bool
{
	if (a.size() != b.size())
	{
		return false;
	}
	for (size_t t = 0; t < a.size(); ++t)
	{
		if (std::bit_cast<std::uint32_t>(a[t][channel])
			!= std::bit_cast<std::uint32_t>(b[t][channel]))
		{
			return false;
		}
	}
	return true;
}

auto isBitIdentical(const std::vector<SampleFrame>& a,
	const std::vector<SampleFrame>& b) -> bool
{
	return channelIsBitIdentical(a, b, 0) && channelIsBitIdentical(a, b, 1);
}

// Gaussian white noise, a fixed engine so every fixture is the same fixture on
// every run: the two channels are drawn independently of each other.
auto whiteNoise(f_cnt_t frames, double rms, std::mt19937& engine) -> std::vector<SampleFrame>
{
	auto distribution = std::normal_distribution<double>(0.0, rms);
	auto buffer = std::vector<SampleFrame>(static_cast<size_t>(frames));
	for (f_cnt_t t = 0; t < frames; ++t)
	{
		buffer[static_cast<size_t>(t)] = SampleFrame(
			static_cast<sample_t>(distribution(engine)),
			static_cast<sample_t>(distribution(engine)));
	}
	return buffer;
}

auto sine(f_cnt_t frames, int sampleRate, double frequencyHz, double amplitude) -> std::vector<SampleFrame>
{
	auto buffer = std::vector<SampleFrame>(static_cast<size_t>(frames));
	for (f_cnt_t t = 0; t < frames; ++t)
	{
		const auto value = amplitude * std::sin(2.0 * std::numbers::pi * frequencyHz
			* static_cast<double>(t) / static_cast<double>(sampleRate));
		buffer[static_cast<size_t>(t)] = SampleFrame(
			static_cast<sample_t>(value), static_cast<sample_t>(value));
	}
	return buffer;
}

auto added(const std::vector<SampleFrame>& a, const std::vector<SampleFrame>& b)
	-> std::vector<SampleFrame>
{
	auto buffer = std::vector<SampleFrame>(a.size());
	for (size_t t = 0; t < a.size(); ++t)
	{
		buffer[t] = SampleFrame(a[t][0] + b[t][0], a[t][1] + b[t][1]);
	}
	return buffer;
}

// The amplitude of `frequencyHz` over the frames from..to, by one DFT bin of
// the exact frequency: the same measurement on the input and on the output, so
// the leakage of a non-integer number of cycles cancels in the comparison.
auto sineAmplitude(const std::vector<SampleFrame>& buffer, int channel,
	double frequencyHz, int sampleRate, f_cnt_t from, f_cnt_t to) -> double
{
	const auto omega = 2.0 * std::numbers::pi * frequencyHz / static_cast<double>(sampleRate);
	auto real = 0.0;
	auto imaginary = 0.0;
	for (f_cnt_t t = from; t < to; ++t)
	{
		const auto phase = omega * static_cast<double>(t);
		const auto sample = static_cast<double>(
			buffer[static_cast<size_t>(t)][static_cast<size_t>(channel)]);
		real += sample * std::cos(phase);
		imaginary -= sample * std::sin(phase);
	}
	return 2.0 * std::sqrt(real * real + imaginary * imaginary)
		/ static_cast<double>(to - from);
}

// What is left of a buffer once a known clean sine is subtracted from it: the
// noise the cleaning had to remove, measured on the same frames on both sides.
auto minusSine(const std::vector<SampleFrame>& buffer,
	const std::vector<SampleFrame>& cleanSine) -> std::vector<SampleFrame>
{
	auto bufferWithout = std::vector<SampleFrame>(buffer.size());
	for (size_t t = 0; t < buffer.size(); ++t)
	{
		bufferWithout[t] = SampleFrame(buffer[t][0] - cleanSine[t][0],
			buffer[t][1] - cleanSine[t][1]);
	}
	return bufferWithout;
}

} // namespace


class ReduceNoiseTest : public QObject
{
	Q_OBJECT

private slots:

	// Rule 1: everything that cannot be judged is refused with no result at
	// all - no buffer, no rate, less than one window of audio, an amount that
	// is not an amount, and a sample that is not a number, in either channel,
	// at the start, in the middle or at the end, and also at amountDb 0. The
	// edges themselves are accepted: exactly 2048 frames, sampleRate 1,
	// amountDb 0 and 60. Audio beyond the requested frame count is not looked
	// at, not even a NaN.
	void refusesWhatItCannotJudge()
	{
		auto buffer = std::vector<SampleFrame>(3000, SampleFrame(0.25f, -0.125f));

		QVERIFY(reduceNoise(nullptr, 2048, 44100, 20.0) == std::nullopt);
		QVERIFY(reduceNoise(buffer.data(), 2048, 0, 20.0) == std::nullopt);
		QVERIFY(reduceNoise(buffer.data(), 2048, -1, 20.0) == std::nullopt);
		QVERIFY(reduceNoise(buffer.data(), 2048,
			std::numeric_limits<int>::min(), 20.0) == std::nullopt);

		// 2047 frames are refused, 2048 are not: one whole window of audio is
		// the smallest thing the floor can be measured from.
		QVERIFY(reduceNoise(buffer.data(), 2047, 44100, 20.0) == std::nullopt);
		QVERIFY(reduceNoise(buffer.data(), 2048, 44100, 20.0) != std::nullopt);

		// The amount, at both edges and outside both.
		const auto amounts = {std::numeric_limits<double>::quiet_NaN(),
			-std::numeric_limits<double>::infinity(),
			std::numeric_limits<double>::infinity(), -0.0001, -1.0, 60.0001,
			1000.0};
		for (const double amount : amounts)
		{
			QVERIFY2(reduceNoise(buffer.data(), 3000, 44100, amount) == std::nullopt,
				qPrintable(QString("amountDb %1 must be refused").arg(amount)));
		}
		for (const double amount : {0.0, 60.0})
		{
			QVERIFY(reduceNoise(buffer.data(), 3000, 44100, amount) != std::nullopt);
		}

		// Any sample rate of 1 or more is a rate; the algorithm never uses it.
		for (const int rate : {1, 8000, 44100, 192000})
		{
			QVERIFY(reduceNoise(buffer.data(), 3000, rate, 20.0) != std::nullopt);
		}

		// A sample that is not a number, in either channel, at the first, a
		// middle and the last frame of the request, at amountDb 12 and at 0:
		// at 0 nothing is transformed, and it is still refused.
		const auto bad = {std::numeric_limits<float>::quiet_NaN(),
			std::numeric_limits<float>::infinity(),
			-std::numeric_limits<float>::infinity()};
		const std::vector<f_cnt_t> positions = {0, 1500, 2999};
		for (const float value : bad)
		{
			for (const f_cnt_t position : positions)
			{
				for (int channel = 0; channel < 2; ++channel)
				{
					for (const double amount : {12.0, 0.0})
					{
						auto broken = buffer;
						broken[static_cast<size_t>(position)][
							static_cast<size_t>(channel)] = value;
						QVERIFY2(reduceNoise(
								broken.data(), 3000, 44100, amount) == std::nullopt,
							qPrintable(QString("%1 at frame %2 of channel %3 at "
								"amountDb %4 must be refused")
								.arg(value).arg(position).arg(channel).arg(amount)));
					}
				}
			}
		}

		// Only the requested frames are read: a NaN sitting beyond them is
		// somebody else's audio and does not refuse this request.
		buffer[2500][0] = std::numeric_limits<float>::quiet_NaN();
		const auto answer = reduceNoise(buffer.data(), 2048, 44100, 20.0);
		QVERIFY2(answer != std::nullopt, "a NaN past the requested frames is not asked about");
		QCOMPARE(answer->size(), static_cast<size_t>(2048));
	}

	// Rules 2-4 for length and copying: a new vector of exactly `frames` frames
	// at every length - including the three lengths around the second window -
	// at amountDb 0 and at 20, the input untouched, and amountDb 0 a bit-for-bit
	// copy of the input, -0.0 included.
	void amountZeroIsACopyAndTheLengthIsKept()
	{
		auto engine = std::mt19937(11);
		const auto input = added(
			sine(44100, 44100, 1000.0, 0.25), whiteNoise(44100, 0.0559, engine));
		const auto untouched = input;

		const std::vector<f_cnt_t> lengths
			= {2048, 2049, 2559, 2560, 2561, 3333, 44100};

		for (const f_cnt_t frames : lengths)
		{
			const auto copy = reduceNoise(input.data(), frames, 44100, 0.0);
			QVERIFY2(copy != std::nullopt, qPrintable(QString("%1 frames refused").arg(frames)));
			QCOMPARE(copy->size(), static_cast<size_t>(frames));

			auto expected = std::vector<SampleFrame>(input.begin(),
				input.begin() + static_cast<size_t>(frames));
			QVERIFY2(isBitIdentical(*copy, expected),
				qPrintable(QString("amountDb 0 changed the audio at %1 frames").arg(frames)));

			const auto cleaned = reduceNoise(input.data(), frames, 44100, 20.0);
			QVERIFY2(cleaned != std::nullopt,
				qPrintable(QString("%1 frames refused at amountDb 20").arg(frames)));
			QCOMPARE(cleaned->size(), static_cast<size_t>(frames));
		}

		// The input is only ever read.
		QCOMPARE(std::memcmp(input.data(), untouched.data(),
			sizeof(SampleFrame) * input.size()), 0);

		// Bit for bit means bit for bit: a buffer of negative zeros comes back
		// as negative zeros, not as zeros.
		auto zeros = std::vector<SampleFrame>(2048,
			SampleFrame(-0.0f, std::bit_cast<float>(0x80000000u)));
		zeros[1000] = SampleFrame(0.5f, -0.25f);
		const auto copied = reduceNoise(zeros.data(), 2048, 44100, 0.0);
		QVERIFY(copied != std::nullopt);
		QVERIFY(isBitIdentical(*copied, zeros));
		QVERIFY(std::bit_cast<std::uint32_t>((*copied)[0][0]) == 0x80000000u);
		QVERIFY(std::bit_cast<std::uint32_t>((*copied)[0][1]) == 0x80000000u);
	}

	// Rule 10 and the zero floor of rule 7: a channel of exact zeros comes back
	// as exact zeros at amountDb 1 and at 60, next to a loud other channel too,
	// and a buffer whose quietest tenth of windows is digital silence - here a
	// second of nothing in front of a second of noise - is reproduced as it is
	// even at amountDb 40, with the frames at least 2048 before the first
	// non-zero sample coming back as exact zeros.
	void silenceStaysSilent()
	{
		auto engine = std::mt19937(5);

		for (const double amount : {1.0, 60.0})
		{
			const auto silence = std::vector<SampleFrame>(44100, SampleFrame(0.0f, 0.0f));
			const auto out = reduceNoise(silence.data(), 44100, 44100, amount);
			QVERIFY2(out != std::nullopt, qPrintable(QString("silence refused at %1 dB").arg(amount)));
			QCOMPARE(out->size(), static_cast<size_t>(44100));
			for (const SampleFrame& frame : *out)
			{
				QVERIFY2(frame.left() == 0.0f && frame.right() == 0.0f,
					"a silent channel came back with something in it");
			}

			// Silence beside a loud channel: the loud one is cleaned, the quiet
			// one stays exactly quiet - the two never share a floor.
			auto mixed = std::vector<SampleFrame>(44100, SampleFrame(0.0f, 0.0f));
			const auto loud = added(
				sine(44100, 44100, 440.0, 0.3), whiteNoise(44100, 0.03, engine));
			for (size_t t = 0; t < mixed.size(); ++t)
			{
				mixed[t][1] = loud[t][1];
			}
			const auto beside = reduceNoise(mixed.data(), 44100, 44100, amount);
			QVERIFY(beside != std::nullopt);
			for (const SampleFrame& frame : *beside)
			{
				QVERIFY2(frame.left() == 0.0f,
					"a silent channel picked up energy from the other one");
			}
		}

		// Rule 7's zero floor: the first second is exact 0.0 in both channels,
		// so the ten quietest percent of the windows are silent, the floor of
		// every bin is 0 - and a floor of 0 is no reason to turn anything down.
		const auto quiet = static_cast<f_cnt_t>(44100);
		const auto total = static_cast<f_cnt_t>(132300);
		auto leadIn = whiteNoise(total, 0.05, engine);
		for (f_cnt_t t = 0; t < quiet; ++t)
		{
			leadIn[static_cast<size_t>(t)] = SampleFrame(0.0f, 0.0f);
		}

		const auto out = reduceNoise(leadIn.data(), total, 44100, 40.0);
		QVERIFY(out != std::nullopt);
		for (int channel = 0; channel < 2; ++channel)
		{
			const auto error = relativeRmsError(*out, leadIn, channel);
			QVERIFY2(error < 1e-4, qPrintable(
				QString("a zero floor attenuated the buffer: relative rms error %1")
					.arg(error)));
		}

		// Every frame at least 2048 frames before the first non-zero sample is
		// far enough from it that no window reaching it holds a non-zero sample:
		// those frames come back as exact zeros.
		for (f_cnt_t t = 0; t + 2048 <= quiet; ++t)
		{
			QVERIFY2((*out)[static_cast<size_t>(t)][0] == 0.0f
				&& (*out)[static_cast<size_t>(t)][1] == 0.0f,
				qPrintable(QString("frame %1 before the audio is not silent").arg(t)));
		}
	}

	// Rule 11 and rule 12's monotony: cleaning never adds energy - the sum of
	// squares of a channel stays at or below 1.000001 times the input's at
	// amountDb 1, 6, 24 and 60 - and in a stretch of nothing but noise a larger
	// amountDb never leaves more energy than a smaller one.
	void neverAddsEnergy()
	{
		auto engine = std::mt19937(17);
		const auto frames = static_cast<f_cnt_t>(88200);
		const auto input = whiteNoise(frames, 0.08, engine);
		// An interior stretch, away from the lead-in and the tail, where the
		// windows are all full and the floor is the noise's own level.
		const f_cnt_t from = 4096;
		const f_cnt_t to = frames - 4096;

		auto previousEnergy = std::vector<double>(2, -1.0);
		for (const double amount : {1.0, 6.0, 24.0, 60.0})
		{
			const auto out = reduceNoise(input.data(), frames, 44100, amount);
			QVERIFY2(out != std::nullopt, qPrintable(QString("refused at %1 dB").arg(amount)));
			QCOMPARE(out->size(), static_cast<size_t>(frames));

			for (const SampleFrame& frame : *out)
			{
				QVERIFY2(std::isfinite(frame.left()) && std::isfinite(frame.right()),
					"the output holds a non-finite sample");
			}

			for (int channel = 0; channel < 2; ++channel)
			{
				const auto in = channelEnergy(input, channel);
				const auto energy = channelEnergy(*out, channel);
				QVERIFY2(energy <= energyCeiling * in, qPrintable(
					QString("channel %1 at amountDb %2: energy up by %3 dB")
						.arg(channel).arg(amount).arg(levelDb(in, energy))));

				const auto stretch = channelEnergy(*out, channel, from, to);
				QVERIFY2(previousEnergy[static_cast<size_t>(channel)] < 0.0
					|| stretch
						<= previousEnergy[static_cast<size_t>(channel)] * (1.0 + 1e-9),
					qPrintable(QString("channel %1: %2 dB left more noise energy in than %3 dB")
						.arg(channel).arg(amount).arg(previousEnergy[static_cast<size_t>(channel)])));
				previousEnergy[static_cast<size_t>(channel)] = stretch;
			}
		}
	}

	// Rule 13 on the three fixtures this WP is judged by, and rules 5-9 with
	// them. (a) A 1000 Hz tone of 0.25 in white noise of rms 0.0559 - 10 dB
	// signal to noise, 5 s at 44100 Hz, amountDb 24: the noise falls by at least
	// 12 dB while the tone stays within 0.25 dB, and within 1 dB in the first
	// and in the last 3000 frames; the other channel, noise only, falls by at
	// least 12 dB. (b) Coloured noise swelling by 3 dB around a 440 Hz tone: the
	// noise-only stretch 0.1-1.9 s falls by at least 10 dB, the rest changes by
	// less than 1 dB and the tone's own signal to noise improves by at least
	// 6 dB - the median from bin 16 up is what keeps that tone. (c) A 100 Hz
	// hum: bin 4, below bin 16, so it is noise here and falls with it - the
	// total energy drops by at least 10 dB in each channel.
	void aToneInNoiseKeepsItsLevelWhileTheNoiseFalls()
	{
		constexpr auto rate = 44100;

		// (a) the tone in white noise.
		auto engine = std::mt19937(23);
		const auto frames = static_cast<f_cnt_t>(5 * rate);
		const auto clean = sine(frames, rate, 1000.0, 0.25);
		const auto noise = whiteNoise(frames, 0.0559, engine);
		const auto input = added(clean, noise);

		// The fixture's other channel is the noise on its own, with none of the
		// tone in it: whatever happens to the noise there happens without a tone
		// to protect.
		auto mixed = input;
		for (size_t t = 0; t < mixed.size(); ++t)
		{
			mixed[t] = SampleFrame(input[t][0], noise[t][1]);
		}

		const auto out = reduceNoise(mixed.data(), frames, rate, 24.0);
		QVERIFY(out != std::nullopt);

		// The noise that has to fall: on the tone's channel that is what is left
		// once the clean sine is taken out, on the other channel it is the
		// channel itself - there is no tone in it to take out.
		const auto withoutTone = minusSine(mixed, clean);
		const auto withoutToneOut = minusSine(*out, clean);
		const f_cnt_t insideFrom = 2048;
		const f_cnt_t insideTo = frames - 2048;
		for (int channel = 0; channel < 2; ++channel)
		{
			const auto before = channel == 0
				? channelEnergy(withoutTone, channel, insideFrom, insideTo)
				: channelEnergy(mixed, channel, insideFrom, insideTo);
			const auto after = channel == 0
				? channelEnergy(withoutToneOut, channel, insideFrom, insideTo)
				: channelEnergy(*out, channel, insideFrom, insideTo);
			const auto drop = levelDb(before, after);
			QVERIFY2(drop <= -12.0, qPrintable(
				QString("channel %1: the noise fell by only %2 dB").arg(channel).arg(-drop)));
		}

		const auto toneIn = sineAmplitude(mixed, 0, 1000.0, rate, insideFrom, insideTo);
		const auto toneOut = sineAmplitude(*out, 0, 1000.0, rate, insideFrom, insideTo);
		const auto toneChange = 20.0 * std::log10(toneOut / toneIn);
		QVERIFY2(std::abs(toneChange) <= 0.25, qPrintable(
			QString("the tone moved by %1 dB").arg(toneChange)));

		// The edges of the buffer belong to the tone as much as the middle does.
		for (const auto& edge : {std::pair<f_cnt_t, f_cnt_t>{0, 3000},
				{frames - 3000, frames}})
		{
			const auto edgeIn = sineAmplitude(mixed, 0, 1000.0, rate, edge.first, edge.second);
			const auto edgeOut = sineAmplitude(*out, 0, 1000.0, rate, edge.first, edge.second);
			const auto edgeChange = 20.0 * std::log10(edgeOut / edgeIn);
			QVERIFY2(std::abs(edgeChange) <= 1.0, qPrintable(
				QString("the tone moved by %1 dB over frames %2-%3")
					.arg(edgeChange).arg(edge.first).arg(edge.second)));
		}
		// (b) coloured noise that swells by 3 dB, with a 440 Hz tone on top from
		// 2 s on. One-pole low-pass white noise, its own state per channel.
		auto colourEngine = std::mt19937(41);
		const auto longFrames = static_cast<f_cnt_t>(8 * rate);
		auto lowPass = std::array<double, 2>{0.0, 0.0};
		auto colourDistribution = std::normal_distribution<double>(0.0, 1.0);
		auto coloured = std::vector<SampleFrame>(static_cast<size_t>(longFrames));
		for (f_cnt_t t = 0; t < longFrames; ++t)
		{
			for (int channel = 0; channel < 2; ++channel)
			{
				lowPass[static_cast<size_t>(channel)]
					= colourDistribution(colourEngine)
						+ 0.995 * lowPass[static_cast<size_t>(channel)];
			}
			coloured[static_cast<size_t>(t)] = SampleFrame(
				static_cast<sample_t>(lowPass[0]), static_cast<sample_t>(lowPass[1]));
		}
		// Scaled to rms 0.03, then the slow swell of plus minus 3 dB.
		auto rms = std::array<double, 2>{0.0, 0.0};
		for (const SampleFrame& frame : coloured)
		{
			rms[0] += static_cast<double>(frame[0]) * frame[0];
			rms[1] += static_cast<double>(frame[1]) * frame[1];
		}
		for (int channel = 0; channel < 2; ++channel)
		{
			rms[static_cast<size_t>(channel)] = std::sqrt(rms[static_cast<size_t>(channel)]
				/ static_cast<double>(longFrames));
		}
		auto swell = std::vector<SampleFrame>(static_cast<size_t>(longFrames));
		for (f_cnt_t t = 0; t < longFrames; ++t)
		{
			const auto seconds = static_cast<double>(t) / static_cast<double>(rate);
			const auto envelope = std::pow(10.0,
				3.0 * std::sin(2.0 * std::numbers::pi * 0.37 * seconds) / 20.0);
			const auto tone = t >= 2 * rate
				? 0.2 * (0.6 + 0.4 * std::sin(2.0 * std::numbers::pi * 0.5 * seconds)) : 0.0;
			for (int channel = 0; channel < 2; ++channel)
			{
				const auto noise = 0.03 / rms[static_cast<size_t>(channel)]
					* static_cast<double>(coloured[static_cast<size_t>(t)][
						static_cast<size_t>(channel)]) * envelope;
				const auto value = noise + tone * std::sin(
					2.0 * std::numbers::pi * 440.0 * seconds);
				swell[static_cast<size_t>(t)][static_cast<size_t>(channel)]
					= static_cast<sample_t>(value);
			}
		}

		const auto swellOut = reduceNoise(swell.data(), longFrames, rate, 20.0);
		QVERIFY(swellOut != std::nullopt);

		const f_cnt_t quietFrom = static_cast<f_cnt_t>(0.1 * rate);
		const f_cnt_t quietTo = static_cast<f_cnt_t>(1.9 * rate);
		const f_cnt_t musicFrom = 2 * rate;
		for (int channel = 0; channel < 2; ++channel)
		{
			const auto drop = levelDb(
				channelEnergy(swell, channel, quietFrom, quietTo),
				channelEnergy(*swellOut, channel, quietFrom, quietTo));
			QVERIFY2(drop <= -10.0, qPrintable(
				QString("the swell: channel %1 noise-only stretch fell by only %2 dB")
					.arg(channel).arg(-drop)));

			const auto change = levelDb(channelEnergy(swell, channel, musicFrom, longFrames),
				channelEnergy(*swellOut, channel, musicFrom, longFrames));
			QVERIFY2(std::abs(change) < 1.0, qPrintable(
				QString("the swell: channel %1 music changed by %2 dB").arg(channel).arg(change)));

			// The tone's own signal to noise, output against input, measured as
			// the energy left after the clean 440 Hz sine is taken out.
			const auto cleanSwell = sine(longFrames, rate, 440.0, 1.0);
			auto noiseIn = 0.0;
			auto noiseOut = 0.0;
			for (f_cnt_t t = musicFrom; t < longFrames; ++t)
			{
				// The tone's own amplitude at this frame, so the subtraction is
				// the tone that is actually in the buffer.
				const auto seconds = static_cast<double>(t) / static_cast<double>(rate);
				const auto amplitude = 0.2 * (0.6
					+ 0.4 * std::sin(2.0 * std::numbers::pi * 0.5 * seconds));
				const auto value = amplitude * static_cast<double>(
					cleanSwell[static_cast<size_t>(t)][0]);
				const auto in = static_cast<double>(swell[static_cast<size_t>(t)][
					static_cast<size_t>(channel)]) - value;
				const auto after = static_cast<double>((*swellOut)[static_cast<size_t>(t)][
					static_cast<size_t>(channel)]) - value;
				noiseIn += in * in;
				noiseOut += after * after;
			}
			const auto signal = channelEnergy(swell, channel, musicFrom, longFrames) - noiseIn;
			const auto signalOut = channelEnergy(*swellOut, channel, musicFrom, longFrames)
				- noiseOut;
			const auto snrIn = 10.0 * std::log10(signal / noiseIn);
			const auto snrOut = 10.0 * std::log10(signalOut / noiseOut);
			QVERIFY2(snrOut - snrIn >= 6.0, qPrintable(
				QString("the swell: channel %1 tone SNR %2 to %3 dB")
					.arg(channel).arg(snrIn).arg(snrOut)));
		}

		// (c) the hum: 100 Hz sits in bin 4, below the medianed bins, so a hum
		// that lasts through the whole buffer is noise here and falls with it.
		auto humEngine = std::mt19937(3);
		const auto humFrames = static_cast<f_cnt_t>(6 * rate);
		const auto hum = added(sine(humFrames, rate, 100.0, 0.05),
			whiteNoise(humFrames, 0.01, humEngine));
		const auto humOut = reduceNoise(hum.data(), humFrames, rate, 20.0);
		QVERIFY(humOut != std::nullopt);
		for (int channel = 0; channel < 2; ++channel)
		{
			const auto drop = levelDb(channelEnergy(hum, channel), channelEnergy(*humOut, channel));
			QVERIFY2(drop <= -10.0, qPrintable(
				QString("the hum: channel %1 total energy fell by only %2 dB")
					.arg(channel).arg(-drop)));
		}
	}

	// Rules 4 and 12: the two channels never look at each other - replacing the
	// other channel's content leaves this one bit-identical, in both directions,
	// and identical channels give identical outputs - the result does not depend
	// on the sample rate it was measured at, and the whole thing is repeatable:
	// the same arguments twice are bit-identical, with a refused call in between.
	void channelsAreIndependentAndTheResultIsDeterministic()
	{
		auto engine = std::mt19937(31);
		const auto frames = static_cast<f_cnt_t>(44100);
		const auto toneInNoise = added(sine(frames, 44100, 1000.0, 0.25), whiteNoise(frames, 0.0559, engine));
		const auto otherNoise = whiteNoise(frames, 0.09, engine);
		const auto nothing = std::vector<SampleFrame>(static_cast<size_t>(frames),
			SampleFrame(0.0f, 0.0f));

		// The same left channel, three different right channels.
		auto withOther = toneInNoise;
		for (size_t t = 0; t < withOther.size(); ++t)
		{
			withOther[t] = SampleFrame(toneInNoise[t][0], otherNoise[t][1]);
		}
		auto withSilence = toneInNoise;
		for (size_t t = 0; t < withSilence.size(); ++t)
		{
			withSilence[t] = SampleFrame(toneInNoise[t][0], nothing[t][1]);
		}

		const auto first = reduceNoise(toneInNoise.data(), frames, 44100, 20.0);
		const auto second = reduceNoise(withOther.data(), frames, 44100, 20.0);
		const auto third = reduceNoise(withSilence.data(), frames, 44100, 20.0);
		QVERIFY(first != std::nullopt && second != std::nullopt && third != std::nullopt);
		QVERIFY2(channelIsBitIdentical(*first, *second, 0),
			"the left channel changed when the right one did");
		QVERIFY2(channelIsBitIdentical(*first, *third, 0),
			"the left channel changed when the right one went silent");
		QVERIFY2(!channelIsBitIdentical(*first, *second, 1),
			"the right channel did not change when its own audio did");

		// And the other way round: a right channel of its own, left replaced.
		auto rightAlone = toneInNoise;
		for (size_t t = 0; t < rightAlone.size(); ++t)
		{
			rightAlone[t] = SampleFrame(otherNoise[t][0], toneInNoise[t][1]);
		}
		const auto withOtherLeft = reduceNoise(rightAlone.data(), frames, 44100, 20.0);
		QVERIFY(withOtherLeft != std::nullopt);
		QVERIFY2(channelIsBitIdentical(*first, *withOtherLeft, 1),
			"the right channel changed when the left one did");

		// Identical channels: the same audio in both ears gives the same answer
		// in both ears - no channel ever lends its floor to the other.
		auto engineTwo = std::mt19937(37);
		const auto oneChannel = whiteNoise(frames, 0.05, engineTwo);
		auto sameBoth = std::vector<SampleFrame>(static_cast<size_t>(frames));
		for (size_t t = 0; t < sameBoth.size(); ++t)
		{
			sameBoth[t] = SampleFrame(oneChannel[t][0], oneChannel[t][0]);
		}
		const auto twin = reduceNoise(sameBoth.data(), frames, 44100, 24.0);
		QVERIFY(twin != std::nullopt);
		for (size_t t = 0; t < twin->size(); ++t)
		{
			QVERIFY2((*twin)[t][0] == (*twin)[t][1],
				"identical channels came back different");
		}

		// The sample rate is only checked, never used: the very same frames at
		// 44100, 48000 and 8000 Hz come back bit-identical.
		for (const int rate : {48000, 8000, 1})
		{
			const auto otherRate = reduceNoise(toneInNoise.data(), frames, rate, 20.0);
			QVERIFY2(otherRate != std::nullopt, qPrintable(QString("%1 Hz refused").arg(rate)));
			QVERIFY2(isBitIdentical(*first, *otherRate),
				qPrintable(QString("the answer depends on the sample rate (%1 Hz)").arg(rate)));
		}

		// Repeatable: the same arguments again, with a refused call in between,
		// and nothing at all changed in the result.
		QVERIFY(reduceNoise(nullptr, frames, 44100, 20.0) == std::nullopt);
		QVERIFY(reduceNoise(toneInNoise.data(), 100, -3, 999.0) == std::nullopt);
		const auto again = reduceNoise(toneInNoise.data(), frames, 44100, 20.0);
		QVERIFY(again != std::nullopt);
		QVERIFY2(isBitIdentical(*first, *again),
			"the same arguments gave a different answer in the same process");
	}
};

QTEST_GUILESS_MAIN(ReduceNoiseTest)

#include "ReduceNoiseTest.moc"
