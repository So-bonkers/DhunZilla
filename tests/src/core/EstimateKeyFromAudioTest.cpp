/*
 * EstimateKeyFromAudioTest.cpp - unit tests for lmms::estimateKeyFromAudio()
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
#include <string>
#include <utility>
#include <vector>

#include "EstimateKey.h"
#include "EstimateKeyFromAudio.h"
#include "SampleFrame.h"

namespace {

using lmms::ChromaAnalysis;
using lmms::estimateKeyFromAudio;
using lmms::f_cnt_t;
using lmms::KeyMode;
using lmms::SampleFrame;
using lmms::sample_t;

// The hidden check's tolerances: relative 1e-5 on a weight, 1.0 absolute on
// a weight whose true answer is 0.
constexpr double weightRelTolerance = 1e-5;
constexpr double zeroWeightAbsTolerance = 1.0;

// The anchor rows of the task file are stated to four decimals.
constexpr double scoreAbsTolerance = 1e-4;

const std::array<double, 12> noWeights = {};

std::vector<SampleFrame> tone(f_cnt_t frames, int sampleRate, double frequencyHz,
	double leftAmplitude, double rightAmplitude)
{
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t n = 0; n < frames; ++n)
	{
		const auto sine = std::sin(2.0 * std::numbers::pi * frequencyHz
			* static_cast<double>(n) / static_cast<double>(sampleRate));
		buffer[n] = SampleFrame(static_cast<sample_t>(leftAmplitude * sine),
			static_cast<sample_t>(rightAmplitude * sine));
	}
	return buffer;
}

// A dual-mono sine whose frequency sits exactly on a bin centre.
std::vector<SampleFrame> binTone(f_cnt_t frames, int sampleRate, int bin, double amplitude)
{
	const auto frequencyHz = static_cast<double>(bin) * static_cast<double>(sampleRate)
		/ 8192.0;
	return tone(frames, sampleRate, frequencyHz, amplitude, amplitude);
}

// `frames` silent frames with a dual-mono impulse of 1.0 at `impulseFrame`.
std::vector<SampleFrame> impulse(f_cnt_t frames, f_cnt_t impulseFrame)
{
	std::vector<SampleFrame> buffer(frames);
	buffer[impulseFrame] = SampleFrame(1.0f, 1.0f);
	return buffer;
}

auto analyse(const std::vector<SampleFrame>& buffer, int sampleRate)
	-> std::optional<ChromaAnalysis>
{
	return estimateKeyFromAudio(buffer.data(),
		static_cast<f_cnt_t>(buffer.size()), sampleRate);
}

bool weightOk(const ChromaAnalysis& analysis, int pitchClass, double expected)
{
	const auto actual = analysis.pitchClassWeight[pitchClass];
	const auto tolerance = expected == 0.0
		? zeroWeightAbsTolerance
		: weightRelTolerance * std::fabs(expected);
	return std::fabs(actual - expected) <= tolerance;
}

QString weightMismatches(const ChromaAnalysis& analysis, const std::array<double, 12>& expected)
{
	QString failures;
	for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
	{
		if (!weightOk(analysis, pitchClass, expected[pitchClass]))
		{
			failures += QString("pitch class %1: expected %2, got %3; ")
				.arg(pitchClass)
				.arg(expected[pitchClass], 0, 'f', 4)
				.arg(analysis.pitchClassWeight[pitchClass], 0, 'f', 4);
		}
	}
	return failures;
}

// Rule 9: twelve notes, key 0..11 in that order, each length the weight
// scaled to a million of the heaviest one.
QString lengthMismatches(const ChromaAnalysis& analysis)
{
	QString failures;
	if (analysis.notes.size() != 12)
	{
		return QString("expected twelve notes, got %1; ").arg(analysis.notes.size());
	}

	auto heaviestWeight = 0.0;
	for (const auto weight : analysis.pitchClassWeight)
	{
		heaviestWeight = std::max(heaviestWeight, weight);
	}

	for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
	{
		const auto expectedLength = heaviestWeight > 0.0
			? static_cast<int>(std::llround(
				analysis.pitchClassWeight[pitchClass] * 1000000.0 / heaviestWeight))
			: 0;
		if (analysis.notes[pitchClass].key != pitchClass)
		{
			failures += QString("note %1 has key %2; ")
				.arg(pitchClass).arg(analysis.notes[pitchClass].key);
		}
		if (analysis.notes[pitchClass].length != expectedLength)
		{
			failures += QString("note %1: expected length %2, got %3; ")
				.arg(pitchClass).arg(expectedLength).arg(analysis.notes[pitchClass].length);
		}
	}
	return failures;
}

QString explicitLengthMismatches(const ChromaAnalysis& analysis, const std::array<int, 12>& expected)
{
	QString failures;
	if (analysis.notes.size() != 12)
	{
		return QString("expected twelve notes, got %1; ").arg(analysis.notes.size());
	}
	for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
	{
		if (analysis.notes[pitchClass].key != pitchClass)
		{
			failures += QString("note %1 has key %2; ")
				.arg(pitchClass).arg(analysis.notes[pitchClass].key);
		}
		if (analysis.notes[pitchClass].length != expected[pitchClass])
		{
			failures += QString("note %1: expected length %2, got %3; ")
				.arg(pitchClass).arg(expected[pitchClass]).arg(analysis.notes[pitchClass].length);
		}
	}
	return failures;
}

double weightSum(const ChromaAnalysis& analysis)
{
	auto sum = 0.0;
	for (const auto weight : analysis.pitchClassWeight)
	{
		sum += weight;
	}
	return sum;
}

QString sumMismatch(const ChromaAnalysis& analysis, double expectedSum)
{
	const auto actual = weightSum(analysis);
	if (std::fabs(actual - expectedSum) > weightRelTolerance * std::fabs(expectedSum))
	{
		return QString("expected weight sum %1, got %2; ")
			.arg(expectedSum, 0, 'f', 4).arg(actual, 0, 'f', 4);
	}
	return {};
}

// Bit-identical comparison of everything an analysis reports: the anchor
// rows for non-finite samples demand this, not merely a tolerance.
bool bitIdentical(const ChromaAnalysis& a, const ChromaAnalysis& b)
{
	return a.sampleRate == b.sampleRate
		&& a.frames == b.frames
		&& a.windows == b.windows
		&& std::memcmp(a.pitchClassWeight.data(), b.pitchClassWeight.data(),
			sizeof(double) * a.pitchClassWeight.size()) == 0
		&& a.notes == b.notes
		&& a.key.tonic == b.key.tonic
		&& a.key.mode == b.key.mode
		&& a.key.score == b.key.score
		&& a.key.runnerUpTonic == b.key.runnerUpTonic
		&& a.key.runnerUpMode == b.key.runnerUpMode
		&& a.key.runnerUpScore == b.key.runnerUpScore;
}

bool allFinite(const ChromaAnalysis& analysis)
{
	for (const auto weight : analysis.pitchClassWeight)
	{
		if (!std::isfinite(weight))
		{
			return false;
		}
	}
	return std::isfinite(analysis.key.score) && std::isfinite(analysis.key.runnerUpScore);
}

// A fixed linear congruential generator for the fixtures' noise, not
// std::mt19937 with an unspecified seed.
class LcgNoise
{
public:
	explicit LcgNoise(unsigned long long seed) :
		m_state(seed)
	{
	}

	// The next noise value, in [-1, 1).
	double next()
	{
		m_state = m_state * 6364136223846793005ULL + 1442695040888963407ULL;
		return static_cast<double>(m_state >> 11) * (2.0 / 9007199254740992.0) - 1.0;
	}

private:
	unsigned long long m_state;
};

struct Chord
{
	int rootOffset;   // semitone offset of the chord root from the fixture tonic
	int lengthFactor; // 1, or 4 for the minor fixtures' tonic chord
};

struct ChordFixture
{
	std::string name;
	int tonic;         // pitch class 0..11
	KeyMode mode;
	int sampleRate;
	double noiseLevel;
	int chordFrames;   // frames of one chord
	std::vector<Chord> chords;
};

// I-V-IV-I, every triad major, every chord one length.
const std::vector<Chord> majorProgramme = {{0, 1}, {7, 1}, {5, 1}, {0, 1}};

// i-vi-iii-vii, every triad minor, the tonic chord four times as long.
const std::vector<Chord> minorProgramme = {{0, 4}, {8, 1}, {3, 1}, {10, 1}};

// Back-to-back root-position triads doubled an octave up, every note the sum
// of three sine partials at f, 2 f and 3 f with amplitudes 1/6, 1/12 and
// 1/18; the triad's root sits at MIDI 48 + tonic + offset; noise from a
// fixed seed on both channels of every sample. Every triad of a fixture
// takes that fixture's mode.
std::vector<SampleFrame> chordProgression(const ChordFixture& fixture)
{
	f_cnt_t frames = 0;
	for (const auto& chord : fixture.chords)
	{
		frames += static_cast<f_cnt_t>(chord.lengthFactor) * fixture.chordFrames;
	}
	std::vector<SampleFrame> buffer(frames);

	auto noise = LcgNoise(20261130ULL);
	const auto third = fixture.mode == KeyMode::Major ? 4 : 3;

	f_cnt_t n = 0;
	for (const auto& chord : fixture.chords)
	{
		const auto chordFrames = static_cast<f_cnt_t>(chord.lengthFactor) * fixture.chordFrames;
		const auto root = 48 + fixture.tonic + chord.rootOffset;
		const int notes[6] = {root, root + third, root + 7,
			root + 12, root + third + 12, root + 7 + 12};

		double frequencies[6];
		for (int note = 0; note < 6; ++note)
		{
			frequencies[note] = 440.0
				* std::pow(2.0, static_cast<double>(notes[note] - 69) / 12.0);
		}

		for (f_cnt_t k = 0; k < chordFrames; ++k, ++n)
		{
			auto sample = 0.0;
			for (int note = 0; note < 6; ++note)
			{
				const auto phase = 2.0 * std::numbers::pi * frequencies[note]
					* static_cast<double>(n) / static_cast<double>(fixture.sampleRate);
				sample += std::sin(phase) / 6.0
					+ std::sin(2.0 * phase) / 12.0
					+ std::sin(3.0 * phase) / 18.0;
			}
			sample += fixture.noiseLevel * noise.next();

			const auto value = static_cast<sample_t>(sample);
			buffer[n] = SampleFrame(value, value);
		}
	}
	return buffer;
}

QString keyName(int tonic, KeyMode mode)
{
	static const char* const names[12] = {"C", "C#", "D", "D#", "E", "F",
		"F#", "G", "G#", "A", "A#", "B"};
	return QString(names[tonic]) + (mode == KeyMode::Major ? " major" : " minor");
}

} // namespace


class EstimateKeyFromAudioTest : public QObject
{
	Q_OBJECT

private slots:

	// The 440 Hz anchor: the whole sine lands on pitch class 9 (A), nothing
	// on the other eleven, and the notes, the echoed fields and the geometry
	// come with it. Also purity: the same buffer analysed twice gives
	// bit-identical numbers, the buffer is not modified and nothing leaks
	// between calls.
	void a_sine_lands_entirely_on_its_pitch_class()
	{
		const auto buffer = tone(8192, 8192, 440.0, 0.5, 0.5);
		const auto untouched = buffer;

		const auto first = analyse(buffer, 8192);
		QVERIFY2(first != std::nullopt, "the 440 Hz anchor must be answered");

		QCOMPARE(first->sampleRate, 8192);
		QCOMPARE(first->frames, static_cast<f_cnt_t>(8192));
		QCOMPARE(first->windows, static_cast<f_cnt_t>(1));

		auto expected = noWeights;
		expected[9] = 1572864.0;
		QVERIFY2(weightMismatches(*first, expected).isEmpty(),
			qPrintable(weightMismatches(*first, expected)));

		auto expectedLengths = std::array<int, 12>{};
		expectedLengths[9] = 1000000;
		QVERIFY2(explicitLengthMismatches(*first, expectedLengths).isEmpty(),
			qPrintable(explicitLengthMismatches(*first, expectedLengths)));
		QVERIFY2(lengthMismatches(*first).isEmpty(),
			qPrintable(lengthMismatches(*first)));
		QVERIFY(allFinite(*first));

		// Purity and determinism: an unrelated analysis in between, then the
		// same buffer again, bit for bit, and the buffer untouched.
		const auto other = analyse(tone(8192, 48000, 439.453125, 0.5, 0.5), 48000);
		QVERIFY(other != std::nullopt);
		const auto second = analyse(buffer, 8192);
		QVERIFY(second != std::nullopt);
		QVERIFY2(bitIdentical(*first, *second),
			"the same buffer gave different numbers in the same process");

		const auto again = analyse(buffer, 8192);
		QVERIFY(again != std::nullopt);
		QVERIFY2(bitIdentical(*first, *again), "state leaked between calls");
		QCOMPARE(std::memcmp(buffer.data(), untouched.data(),
			sizeof(SampleFrame) * buffer.size()), 0);
	}

	// Rule 7 with A4 = 440 Hz: 452 Hz still rounds to A but its neighbour bin
	// 453 rounds to A#, and 455 Hz moves the whole tone to A#. The same rule
	// holds at the real sample rates, per bin number.
	void the_tuning_reference_is_a4_at_440_hz()
	{
		{
			const auto result = analyse(tone(8192, 8192, 452.0, 0.5, 0.5), 8192);
			QVERIFY(result != std::nullopt);
			auto expected = noWeights;
			expected[9] = 1310720.0;
			expected[10] = 262144.0;
			QVERIFY2(weightMismatches(*result, expected).isEmpty(),
				qPrintable(weightMismatches(*result, expected)));
			auto expectedLengths = std::array<int, 12>{};
			expectedLengths[9] = 1000000;
			expectedLengths[10] = 200000;
			QVERIFY2(explicitLengthMismatches(*result, expectedLengths).isEmpty(),
				qPrintable(explicitLengthMismatches(*result, expectedLengths)));
		}
		{
			const auto result = analyse(tone(8192, 8192, 455.0, 0.5, 0.5), 8192);
			QVERIFY(result != std::nullopt);
			auto expected = noWeights;
			expected[10] = 1572864.0;
			QVERIFY2(weightMismatches(*result, expected).isEmpty(),
				qPrintable(weightMismatches(*result, expected)));
		}
		{
			// Bin 82 of 8192 at 44100 Hz = 441.430664 Hz: bins 81, 82 and 83
			// are semitones 68.84, 69.06 and 69.27, all rounding to A, so the
			// number is the same 1572864 as the 440 Hz anchor.
			const auto result = analyse(binTone(8192, 44100, 82, 0.5), 44100);
			QVERIFY(result != std::nullopt);
			auto expected = noWeights;
			expected[9] = 1572864.0;
			QVERIFY2(weightMismatches(*result, expected).isEmpty(),
				qPrintable(weightMismatches(*result, expected)));
		}
		{
			// Bin 75 of 8192 at 48000 Hz = 439.453125 Hz, semitone 68.98,
			// rounding back up to A.
			const auto result = analyse(binTone(8192, 48000, 75, 0.5), 48000);
			QVERIFY(result != std::nullopt);
			auto expected = noWeights;
			expected[9] = 1572864.0;
			QVERIFY2(weightMismatches(*result, expected).isEmpty(),
				qPrintable(weightMismatches(*result, expected)));
		}
	}

	// Rule 6, per bin and with both edges included: 56 Hz keeps its bin-55
	// quarter, 54 Hz contributes only its sidelobe in bin 55, 1046 Hz keeps
	// bins 1045 and 1046 but not the out-of-range bin 1047, 1047 Hz
	// contributes only its sidelobe in bin 1046, and at 8372 Hz, where bin
	// 1024 is exactly 1046.5 Hz, a 1046.5 Hz sine is inside the range.
	void the_analysed_range_ends_at_55_and_1046_5_hz()
	{
		{
			const auto result = analyse(tone(8192, 8192, 56.0, 0.5, 0.5), 8192);
			QVERIFY(result != std::nullopt);
			auto expected = noWeights;
			expected[9] = 1310720.0;
			expected[10] = 262144.0;
			QVERIFY2(weightMismatches(*result, expected).isEmpty(),
				qPrintable(weightMismatches(*result, expected)));
		}
		{
			// Bin 54 is below 55.0 and counts nowhere; its Hann sidelobe in
			// bin 55 does.
			const auto result = analyse(tone(8192, 8192, 54.0, 0.5, 0.5), 8192);
			QVERIFY(result != std::nullopt);
			auto expected = noWeights;
			expected[9] = 262144.0;
			QVERIFY2(weightMismatches(*result, expected).isEmpty(),
				qPrintable(weightMismatches(*result, expected)));
		}
		{
			const auto result = analyse(tone(8192, 8192, 1046.0, 0.5, 0.5), 8192);
			QVERIFY(result != std::nullopt);
			auto expected = noWeights;
			expected[0] = 1310720.0;
			QVERIFY2(weightMismatches(*result, expected).isEmpty(),
				qPrintable(weightMismatches(*result, expected)));
		}
		{
			const auto result = analyse(tone(8192, 8192, 1047.0, 0.5, 0.5), 8192);
			QVERIFY(result != std::nullopt);
			auto expected = noWeights;
			expected[0] = 262144.0;
			QVERIFY2(weightMismatches(*result, expected).isEmpty(),
				qPrintable(weightMismatches(*result, expected)));
		}
		{
			// At 8372 Hz bin 1024 is exactly 1046.5 Hz: the top edge is
			// included (an exclusive top would give 262144).
			const auto result = analyse(tone(8192, 8372, 1046.5, 0.5, 0.5), 8372);
			QVERIFY(result != std::nullopt);
			QCOMPARE(result->sampleRate, 8372);
			auto expected = noWeights;
			expected[0] = 1310720.0;
			QVERIFY2(weightMismatches(*result, expected).isEmpty(),
				qPrintable(weightMismatches(*result, expected)));
		}
	}

	// Rule 2 and rule 1: windows counts the windows that fit, frames and
	// sampleRate come back as given, one more window over the same tone adds
	// exactly one more copy of the weight, and a buffer shorter than one
	// window is refused.
	void windows_are_counted_and_a_shorter_buffer_has_no_answer()
	{
		const struct
		{
			f_cnt_t frames;
			f_cnt_t windows;
		} geometry[] = {
			{8192, 1}, {12287, 1}, {12288, 2}, {16384, 3}, {20480, 4}
		};

		for (const auto& row : geometry)
		{
			const auto buffer = tone(row.frames, 8192, 440.0, 0.5, 0.5);
			const auto result = analyse(buffer, 8192);
			QVERIFY2(result != std::nullopt, qPrintable(QString("frames %1 refused")
				.arg(row.frames)));
			QCOMPARE(result->windows, row.windows);
			QCOMPARE(result->frames, row.frames);
			QCOMPARE(result->sampleRate, 8192);
		}

		// The same tone over twice as many windows weighs exactly twice as
		// much.
		const auto one = analyse(tone(8192, 8192, 440.0, 0.5, 0.5), 8192);
		const auto two = analyse(tone(12288, 8192, 440.0, 0.5, 0.5), 8192);
		QVERIFY(one != std::nullopt && two != std::nullopt);
		QVERIFY2(weightOk(*one, 9, 1572864.0),
			qPrintable(weightMismatches(*one, []{ auto e = noWeights; e[9] = 1572864.0; return e; }())));
		QVERIFY2(weightOk(*two, 9, 3145728.0),
			qPrintable(weightMismatches(*two, []{ auto e = noWeights; e[9] = 3145728.0; return e; }())));

		// A buffer shorter than one analysis window is refused outright.
		const auto small = tone(8192, 8192, 440.0, 0.5, 0.5);
		for (const f_cnt_t frames : {f_cnt_t{0}, f_cnt_t{1}, f_cnt_t{4096}, f_cnt_t{8191}})
		{
			QVERIFY2(estimateKeyFromAudio(small.data(), frames, 8192) == std::nullopt,
				qPrintable(QString("frames %1 should be refused").arg(frames)));
		}
	}

	// Rule 3: the mono mix (left + right) / 2 is averaged per channel sample
	// in double before the transform - a tone in one channel only has a
	// quarter of the dual-mono weight, both channels give the same number,
	// anti-phase averages to silence, and a non-finite sample counts as 0.0
	// per channel before that average, on both channels.
	void the_mono_mix_of_the_two_channels_is_analysed()
	{
		const auto dual = analyse(tone(8192, 8192, 440.0, 0.5, 0.5), 8192);
		const auto left = analyse(tone(8192, 8192, 440.0, 0.5, 0.0), 8192);
		const auto right = analyse(tone(8192, 8192, 440.0, 0.0, 0.5), 8192);
		QVERIFY(dual != std::nullopt && left != std::nullopt && right != std::nullopt);

		QVERIFY2(weightOk(*left, 9, 393216.0),
			qPrintable(weightMismatches(*left, []{ auto e = noWeights; e[9] = 393216.0; return e; }())));
		QVERIFY2(weightOk(*right, 9, 393216.0),
			qPrintable(weightMismatches(*right, []{ auto e = noWeights; e[9] = 393216.0; return e; }())));
		QVERIFY2(weightOk(*dual, 9, 1572864.0), "dual mono must weigh 1572864");
		QVERIFY(allFinite(*left) && allFinite(*right));

		// The same tone anti-phase in the two channels mixes to exact
		// silence and gives no answer at all.
		const auto antiPhase = analyse(tone(8192, 8192, 440.0, 0.5, -0.5), 8192);
		QVERIFY2(antiPhase == std::nullopt, "an anti-phase tone must mix to silence");

		// NaN, +Inf and -Inf in the left channel of a right-only tone are
		// bit-identical to that tone with the left channel at 0.0...
		auto rightOnly = tone(8192, 8192, 440.0, 0.0, 0.5);
		const auto rightOnlyPlain = analyse(rightOnly, 8192);
		QVERIFY(rightOnlyPlain != std::nullopt);
		const sample_t poisons[] = {std::numeric_limits<sample_t>::quiet_NaN(),
			std::numeric_limits<sample_t>::infinity(),
			-std::numeric_limits<sample_t>::infinity()};
		for (const auto poison : poisons)
		{
			auto poisoned = rightOnly;
			for (auto& frame : poisoned)
			{
				frame.setLeft(poison);
			}
			const auto result = analyse(poisoned, 8192);
			QVERIFY2(result != std::nullopt, "a poisoned left channel must not refuse the tone");
			QVERIFY2(bitIdentical(*result, *rightOnlyPlain),
				"a non-finite left channel must measure like 0.0");
		}

		// ... and the same three in the right channel of a left-only tone
		// against a right channel of 0.0: rule 3 is per channel.
		auto leftOnly = tone(8192, 8192, 440.0, 0.5, 0.0);
		const auto leftOnlyPlain = analyse(leftOnly, 8192);
		QVERIFY(leftOnlyPlain != std::nullopt);
		for (const auto poison : poisons)
		{
			auto poisoned = leftOnly;
			for (auto& frame : poisoned)
			{
				frame.setRight(poison);
			}
			const auto result = analyse(poisoned, 8192);
			QVERIFY2(result != std::nullopt, "a poisoned right channel must not refuse the tone");
			QVERIFY2(bitIdentical(*result, *leftOnlyPlain),
				"a non-finite right channel must measure like 0.0");
		}
	}

	// Rule 1 and rule 10: every refused request and every silent buffer gives
	// no answer at all.
	void silence_and_refused_requests_give_no_answer()
	{
		QVERIFY2(estimateKeyFromAudio(nullptr, 8192, 8192) == std::nullopt,
			"a null buffer must be refused");

		const auto loud = tone(8192, 8192, 440.0, 0.5, 0.5);
		QVERIFY2(estimateKeyFromAudio(loud.data(), 8192, 0) == std::nullopt,
			"sampleRate 0 must be refused");
		QVERIFY2(estimateKeyFromAudio(loud.data(), 8192, -44100) == std::nullopt,
			"a negative sampleRate must be refused");

		// Digital silence: twelve weights of exactly 0, twelve lengths of
		// exactly 0, and estimateKey refuses.
		const std::vector<SampleFrame> silence8192(8192);
		const std::vector<SampleFrame> silence16384(16384);
		QVERIFY2(analyse(silence8192, 8192) == std::nullopt, "digital silence must give no answer");
		QVERIFY2(analyse(silence16384, 8192) == std::nullopt, "digital silence must give no answer");

		// Both channels non-finite is silence once every non-finite sample
		// is taken as 0.0.
		std::vector<SampleFrame> poisoned(8192, SampleFrame(
			std::numeric_limits<sample_t>::quiet_NaN(),
			std::numeric_limits<sample_t>::infinity()));
		QVERIFY2(analyse(poisoned, 8192) == std::nullopt,
			"two non-finite channels must mix to silence and give no answer");
	}

	// Rule 8 and rule 9: the weight is a squared magnitude - doubling the
	// amplitude quadruples it - and the twelve notes carry lengths scaled to
	// a million of the heaviest weight. The twelve-tone buffer of the anchor
	// table shows that a low-score answer is returned as it is: rule 10 adds
	// no score, confidence or gap threshold of its own.
	void the_weight_is_a_squared_magnitude_and_the_notes_are_scaled_to_a_million()
	{
		const struct
		{
			double amplitude;
			double expectedWeight;
		} amplitudes[] = {{0.5, 1572864.0}, {1.0, 6291456.0}, {0.125, 98304.0}};

		for (const auto& row : amplitudes)
		{
			const auto result = analyse(tone(8192, 8192, 440.0, row.amplitude, row.amplitude), 8192);
			QVERIFY(result != std::nullopt);
			auto expected = noWeights;
			expected[9] = row.expectedWeight;
			QVERIFY2(weightMismatches(*result, expected).isEmpty(), qPrintable(QString(
				"amplitude %1: ") + qPrintable(weightMismatches(*result, expected))));
		}

		// The 452 Hz anchor pins the lengths: 1000000 on A and 200000 on A#.
		{
			const auto result = analyse(tone(8192, 8192, 452.0, 0.5, 0.5), 8192);
			QVERIFY(result != std::nullopt);
			auto expectedLengths = std::array<int, 12>{};
			expectedLengths[9] = 1000000;
			expectedLengths[10] = 200000;
			QVERIFY2(explicitLengthMismatches(*result, expectedLengths).isEmpty(),
				qPrintable(explicitLengthMismatches(*result, expectedLengths)));
		}

		// Twelve dual-mono tones, one per pitch class, on bins 220 ... 415,
		// every one at amplitude 0.5 except the bin-220 tone at 0.4.
		std::vector<SampleFrame> buffer(8192);
		const int bins[12] = {220, 233, 247, 262, 277, 294, 311, 330, 349, 370, 392, 415};
		for (f_cnt_t n = 0; n < 8192; ++n)
		{
			auto sample = 0.0;
			for (int toneIndex = 0; toneIndex < 12; ++toneIndex)
			{
				const auto amplitude = toneIndex == 0 ? 0.4 : 0.5;
				sample += amplitude * std::sin(2.0 * std::numbers::pi
					* static_cast<double>(bins[toneIndex]) * static_cast<double>(n) / 8192.0);
			}
			const auto value = static_cast<sample_t>(sample);
			buffer[n] = SampleFrame(value, value);
		}

		const auto result = analyse(buffer, 8192);
		QVERIFY2(result != std::nullopt,
			"the twelve-tone buffer must be answered whatever its score");

		auto expected = noWeights;
		for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
		{
			// Bin 220 is pitch class 9; the tones sit on bins far enough
			// apart for each pitch class to hold exactly its own tone.
			expected[pitchClass] = pitchClass == 9 ? 1006632.96 : 1572864.0;
		}
		QVERIFY2(weightMismatches(*result, expected).isEmpty(),
			qPrintable(weightMismatches(*result, expected)));

		auto expectedLengths = std::array<int, 12>{};
		expectedLengths.fill(1000000);
		expectedLengths[9] = 640000;
		QVERIFY2(explicitLengthMismatches(*result, expectedLengths).isEmpty(),
			qPrintable(explicitLengthMismatches(*result, expectedLengths)));

		// estimateKey's near-flat-chromagram answer, intact: score 0.3378,
		// runner-up 0.3052, a gap of 0.0326 - any score or gap filter of this
		// package's own would refuse exactly this.
		QVERIFY2(std::fabs(result->key.score - 0.3378) <= scoreAbsTolerance,
			qPrintable(QString("expected score 0.3378, got %1")
				.arg(result->key.score, 0, 'f', 6)));
		QVERIFY2(std::fabs(result->key.runnerUpScore - 0.3052) <= scoreAbsTolerance,
			qPrintable(QString("expected runner-up score 0.3052, got %1")
				.arg(result->key.runnerUpScore, 0, 'f', 6)));
		const auto gap = result->key.score - result->key.runnerUpScore;
		QVERIFY2(std::fabs(gap - 0.0326) <= 2.0 * scoreAbsTolerance,
			qPrintable(QString("expected a gap of 0.0326, got %1").arg(gap, 0, 'f', 6)));
		QVERIFY(allFinite(*result));
	}

	// The seven chord fixtures of the task file's table - both modes, both
	// real sample rates, with and without noise, every triad of a fixture in
	// that fixture's mode - detected to the stated tolerance: exactly the
	// fixture's tonic and mode, score >= 0.75 and at least 0.05 above the
	// runner-up.
	void a_chord_progression_is_detected_in_its_key()
	{
		const std::vector<ChordFixture> fixtures = {
			{"C major",  0, KeyMode::Major, 44100, 0.05, 22050, majorProgramme},
			{"C# major", 1, KeyMode::Major, 44100, 0.05, 22050, majorProgramme},
			{"F# major", 6, KeyMode::Major, 48000, 0.05, 24000, majorProgramme},
			{"A major",  9, KeyMode::Major, 48000, 0.00, 24000, majorProgramme},
			{"A minor",  9, KeyMode::Minor, 44100, 0.05, 22050, minorProgramme},
			{"C# minor", 1, KeyMode::Minor, 48000, 0.05, 24000, minorProgramme},
			{"E minor",  4, KeyMode::Minor, 48000, 0.00, 24000, minorProgramme},
		};

		for (const auto& fixture : fixtures)
		{
			const auto buffer = chordProgression(fixture);
			const auto result = analyse(buffer, fixture.sampleRate);
			const auto context = [&](const char* what)
				{
					return qPrintable(QString("%1 @ %2: %3")
						.arg(fixture.name.c_str()).arg(fixture.sampleRate).arg(what));
				};

			QVERIFY2(result != std::nullopt, context("a chord progression must be answered"));
			QVERIFY2(result->key.tonic == fixture.tonic
					&& result->key.mode == fixture.mode,
				qPrintable(QString("%1 @ %2: expected %3, got %4")
					.arg(fixture.name.c_str()).arg(fixture.sampleRate)
					.arg(keyName(fixture.tonic, fixture.mode))
					.arg(keyName(result->key.tonic, result->key.mode))));
			QVERIFY2(result->key.score >= 0.75, qPrintable(QString("%1 @ %2: score %3 below 0.75")
				.arg(fixture.name.c_str()).arg(fixture.sampleRate)
				.arg(result->key.score, 0, 'f', 4)));
			const auto gap = result->key.score - result->key.runnerUpScore;
			QVERIFY2(gap >= 0.05, qPrintable(QString("%1 @ %2: gap %3 below 0.05")
				.arg(fixture.name.c_str()).arg(fixture.sampleRate)
				.arg(gap, 0, 'f', 4)));
			QVERIFY2(lengthMismatches(*result).isEmpty(),
				qPrintable(QString("%1 @ %2: ").arg(fixture.name.c_str())
					.arg(fixture.sampleRate) + lengthMismatches(*result)));
			QCOMPARE(result->sampleRate, fixture.sampleRate);
			QCOMPARE(result->frames, static_cast<f_cnt_t>(buffer.size()));
		}
	}

	// Rule 2 pins where the windows sit, not only how many: a single
	// non-zero sample has the window's value at every bin, so the sum of the
	// twelve weights is 992 used bins times the squared window values of the
	// windows that reach the impulse.
	void the_window_positions_are_pinned_by_an_impulse()
	{
		// Impulse at frame 5120 of 12288 silent frames: window 0 holds it at
		// its local index 5120 and window 1 at its local index 1024, so the
		// sum is 992 * (0.8535534^2 + 0.1464466^2) = 992 * 0.75 = 744.
		const auto at5120of12288 = analyse(impulse(12288, 5120), 8192);
		QVERIFY(at5120of12288 != std::nullopt);
		QCOMPARE(at5120of12288->windows, static_cast<f_cnt_t>(2));
		QVERIFY2(sumMismatch(*at5120of12288, 744.0).isEmpty(),
			qPrintable(sumMismatch(*at5120of12288, 744.0)));

		// At frame 4096 it is the first window's peak (w[4096] = 1) and the
		// second window's first sample (w[0] = 0): 992 * (1 + 0) = 992.
		const auto at4096of12288 = analyse(impulse(12288, 4096), 8192);
		QVERIFY(at4096of12288 != std::nullopt);
		QCOMPARE(at4096of12288->windows, static_cast<f_cnt_t>(2));
		QVERIFY2(sumMismatch(*at4096of12288, 992.0).isEmpty(),
			qPrintable(sumMismatch(*at4096of12288, 992.0)));

		// Frame 12288 of 16384 silent frames is reached only by the window
		// starting at frame 8192, at its local index 4096: 992 again.
		const auto at12288of16384 = analyse(impulse(16384, 12288), 8192);
		QVERIFY(at12288of16384 != std::nullopt);
		QCOMPARE(at12288of16384->windows, static_cast<f_cnt_t>(3));
		QVERIFY2(sumMismatch(*at12288of16384, 992.0).isEmpty(),
			qPrintable(sumMismatch(*at12288of16384, 992.0)));

		// The same frame 5120 in that 16384-frame buffer is 744 again,
		// because the third window (frames 8192 ... 16383) does not reach it.
		const auto at5120of16384 = analyse(impulse(16384, 5120), 8192);
		QVERIFY(at5120of16384 != std::nullopt);
		QCOMPARE(at5120of16384->windows, static_cast<f_cnt_t>(3));
		QVERIFY2(sumMismatch(*at5120of16384, 744.0).isEmpty(),
			qPrintable(sumMismatch(*at5120of16384, 744.0)));

		// One window, one copy: 992 * w[5120]^2.
		const auto at5120of8192 = analyse(impulse(8192, 5120), 8192);
		QVERIFY(at5120of8192 != std::nullopt);
		QCOMPARE(at5120of8192->windows, static_cast<f_cnt_t>(1));
		QVERIFY2(sumMismatch(*at5120of8192, 722.7249634505312).isEmpty(),
			qPrintable(sumMismatch(*at5120of8192, 722.7249634505312)));
	}

	// Rule 2: window m covers exactly the frames m * 4096 ... m * 4096 + 8191
	// or nothing at all - a window is never zero-padded, clipped at the end
	// of the buffer or slid back to end at the last sample.
	void no_partial_tail_window_is_analysed()
	{
		// 12287 frames that are exactly 0.0 for frames 0 ... 8191 and a
		// 440 Hz tone from frame 8192 on: the one window that fits is frames
		// 0 ... 8191, which is silence, so the twelve weights are exactly 0
		// and there is no answer - the 4095 non-zero tail samples are never
		// read.
		std::vector<SampleFrame> withTail(12287);
		for (f_cnt_t n = 8192; n < 12287; ++n)
		{
			const auto sine = 0.5 * std::sin(2.0 * std::numbers::pi * 440.0
				* static_cast<double>(n) / 8192.0);
			const auto value = static_cast<sample_t>(sine);
			withTail[n] = SampleFrame(value, value);
		}
		const auto shortResult = analyse(withTail, 8192);
		QVERIFY2(shortResult == std::nullopt,
			"a silent fitted window must give no answer, tail samples or not");

		// The same signal in 12288 frames has two windows, the second of
		// which reaches the tone, and does give an answer.
		std::vector<SampleFrame> withTailFull(12288);
		for (f_cnt_t n = 8192; n < 12288; ++n)
		{
			const auto sine = 0.5 * std::sin(2.0 * std::numbers::pi * 440.0
				* static_cast<double>(n) / 8192.0);
			const auto value = static_cast<sample_t>(sine);
			withTailFull[n] = SampleFrame(value, value);
		}
		const auto fullResult = analyse(withTailFull, 8192);
		QVERIFY2(fullResult != std::nullopt,
			"the same buffer with one more frame must be answered");
		QCOMPARE(fullResult->windows, static_cast<f_cnt_t>(2));
		QCOMPARE(fullResult->frames, static_cast<f_cnt_t>(12288));
		QVERIFY2(fullResult->pitchClassWeight[9] > 10000.0,
			qPrintable(QString("expected pitch class 9 well above 0, got %1")
				.arg(fullResult->pitchClassWeight[9], 0, 'f', 4)));
		QVERIFY2(lengthMismatches(*fullResult).isEmpty(),
			qPrintable(lengthMismatches(*fullResult)));
	}
};

QTEST_GUILESS_MAIN(EstimateKeyFromAudioTest)

#include "EstimateKeyFromAudioTest.moc"
