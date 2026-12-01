/*
 * EstimateTempoTest.cpp - unit tests for lmms::estimateTempo()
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
#include <cstdint>
#include <cstring>
#include <numbers>
#include <optional>
#include <random>
#include <utility>
#include <vector>

#include "EstimateTempo.h"
#include "LmmsTypes.h"
#include "SampleFrame.h"

namespace {

using lmms::f_cnt_t;
using lmms::sample_t;
using lmms::SampleFrame;
using lmms::TempoEstimate;

// The constants of the implementation, repeated here so that the expectations
// below read like the spec's formulas instead of like magic numbers.
constexpr int FRAME_SIZE = 512;
constexpr int HOP_SIZE = 256;
constexpr double BPM_MIN = 60.0;
constexpr double BPM_MAX = 200.0;
constexpr int BEAT_WINDOW = 256;

// The two rates that occur in practice, and the fixture length used unless a slot
// says otherwise: long enough to show the slowest tempo of the range twice over
// (88320 frames at 44100 Hz) and to hold several beats of every tested tempo.
constexpr int rateA = 44100;
constexpr int rateB = 48000;
constexpr double fixtureSeconds = 6.0;

// The search range of a sample rate as envelope lags, in hops. Measured: 52..172
// at 44100 Hz and 57..187 at 48000 Hz.
std::size_t lagMinFor(int sampleRate)
{
	return static_cast<std::size_t>(std::ceil(60.0 * sampleRate / (BPM_MAX * HOP_SIZE)));
}

std::size_t lagMaxFor(int sampleRate)
{
	return static_cast<std::size_t>(std::floor(60.0 * sampleRate / (BPM_MIN * HOP_SIZE)));
}

// The tempo an exact integer lag stands for.
double lagTempo(int sampleRate, std::size_t lag)
{
	return 60.0 * sampleRate / (static_cast<double>(lag) * HOP_SIZE);
}

// The integer lag the returned tempo itself sits on, the way the spec spells it.
double quantizedLagTempo(int sampleRate, double bpm)
{
	const auto lag = static_cast<std::size_t>(std::llround(60.0 * sampleRate / (bpm * HOP_SIZE)));
	return lagTempo(sampleRate, lag);
}

// The shortest buffer that gets a result: the slowest tempo of the range shown
// twice over, which is 88320 frames at 44100 Hz and 96000 at 48000 Hz.
f_cnt_t lengthBoundary(int sampleRate)
{
	return static_cast<f_cnt_t>((2 * lagMaxFor(sampleRate) - 1) * HOP_SIZE + FRAME_SIZE);
}

QString number(double value)
{
	return QString::number(value, 'f', 6);
}

QString caseOf(const QString& what, double bpm, int sampleRate, int width,
	double noise, double leadIn)
{
	return what + " [" + number(bpm) + " BPM, " + QString::number(sampleRate) + " Hz, width "
		+ QString::number(width) + ", noise " + number(noise) + ", lead-in " + number(leadIn) + "]";
}

// A frame count of `seconds` seconds of `sampleRate`.
f_cnt_t frameCount(double seconds, int sampleRate)
{
	return static_cast<f_cnt_t>(std::llround(seconds * sampleRate));
}

// White noise of a fixed seed, the same value in both channels of a frame.
void addWhiteNoise(std::vector<SampleFrame>& buffer, double amplitude, std::uint32_t seed)
{
	auto generator = std::mt19937(seed);
	auto distribution = std::uniform_real_distribution<sample_t>(
		-static_cast<sample_t>(amplitude), static_cast<sample_t>(amplitude));
	for (auto& frame : buffer)
	{
		const sample_t value = distribution(generator);
		frame[0] += value;
		frame[1] += value;
	}
}

/**
	\brief A click track, generated in code: a click every 60/`bpm` seconds, the
	first one `leadIn` seconds into the buffer, `width` samples long with every
	sample 0.6 of the one before it (so width 1 is a single-sample impulse),
	`duration` seconds long in total. Optional white noise of `noise` amplitude
	from a fixed seed, added to both channels alike.
*/
std::vector<SampleFrame> clickTrack(double bpm, int sampleRate, double duration,
	int width = 1, double leadIn = 0.0, double noise = 0.0, std::uint32_t seed = 20261130)
{
	auto buffer = std::vector<SampleFrame>(static_cast<std::size_t>(frameCount(duration, sampleRate)));
	const double secondsPerBeat = 60.0 / bpm;

	for (long long beat = 0;; ++beat)
	{
		const auto start = static_cast<std::size_t>(std::llround(
			leadIn * sampleRate + static_cast<double>(beat) * secondsPerBeat * sampleRate));
		if (start >= buffer.size())
		{
			break;
		}
		double amplitude = 1.0;
		for (int offset = 0; offset < width && start + offset < buffer.size(); ++offset)
		{
			buffer[start + static_cast<std::size_t>(offset)] += SampleFrame(static_cast<sample_t>(amplitude));
			amplitude *= 0.6;
		}
	}

	if (noise > 0.0)
	{
		addWhiteNoise(buffer, noise, seed);
	}
	return buffer;
}

// A steady sine of `frequency` Hz and `amplitude`, both channels equal.
std::vector<SampleFrame> tone(double frequency, double amplitude, double duration, int sampleRate)
{
	auto buffer = std::vector<SampleFrame>(static_cast<std::size_t>(frameCount(duration, sampleRate)));
	for (std::size_t frame = 0; frame < buffer.size(); ++frame)
	{
		const double phase = 2.0 * std::numbers::pi * frequency
			* static_cast<double>(frame) / static_cast<double>(sampleRate);
		buffer[frame] = SampleFrame(static_cast<sample_t>(amplitude * std::sin(phase)));
	}
	return buffer;
}

// A buffer of white noise and nothing else.
std::vector<SampleFrame> whiteNoise(double amplitude, double duration, int sampleRate,
	std::uint32_t seed = 4242)
{
	auto buffer = std::vector<SampleFrame>(static_cast<std::size_t>(frameCount(duration, sampleRate)));
	addWhiteNoise(buffer, amplitude, seed);
	return buffer;
}

// A buffer of `seconds` seconds of silence, with one impulse at `atSecond`.
std::vector<SampleFrame> singleClick(double atSecond, double duration, int sampleRate)
{
	auto buffer = std::vector<SampleFrame>(static_cast<std::size_t>(frameCount(duration, sampleRate)));
	buffer[static_cast<std::size_t>(frameCount(atSecond, sampleRate))] = SampleFrame(1.0f);
	return buffer;
}

// Only `channel` carries the signal, the other one stays silent.
void keepOnlyChannel(std::vector<SampleFrame>& buffer, std::size_t channel)
{
	for (auto& frame : buffer)
	{
		frame[1 - channel] = 0.0f;
	}
}

// right() = -left() of every frame.
void makeAntiPhase(std::vector<SampleFrame>& buffer)
{
	for (auto& frame : buffer)
	{
		frame[1] = -frame[0];
	}
}

// `bias` added to channel 0 and -`bias` to channel 1 of every frame.
void addChannelBias(std::vector<SampleFrame>& buffer, double bias)
{
	for (auto& frame : buffer)
	{
		frame[0] += static_cast<sample_t>(bias);
		frame[1] -= static_cast<sample_t>(bias);
	}
}

/**
	\brief `amplitude * (0.5 + 0.5 * sin(2 * pi * frame / sampleRate /
	`periodSeconds`))` added to both channels at every frame.

	`periodSeconds` is far slower than any tempo of the search range, so this is
	the loud/quiet shape of a song rather than a beat: an energy swell the tempo
	search has to look through.
*/
void addSlowSwell(std::vector<SampleFrame>& buffer, double amplitude, double periodSeconds,
	int sampleRate)
{
	for (std::size_t frame = 0; frame < buffer.size(); ++frame)
	{
		const double phase = 2.0 * std::numbers::pi * static_cast<double>(frame)
			/ (static_cast<double>(sampleRate) * periodSeconds);
		const sample_t value = static_cast<sample_t>(
			amplitude * (0.5 + 0.5 * std::sin(phase)));
		buffer[frame][0] += value;
		buffer[frame][1] += value;
	}
}

/**
	\brief One extra 1-frame impulse of `amplitude` at every
	`(index * 3 / 2 + 0.25)` beats of a `bpm` click grid, index = 0, 1, 2, ...

	The accents repeat over three beats of the grid in two of their own, so they
	put a metrical level of their own into the correlation - shorter than the beat
	period, and a fourth of it away - while the beat keeps its own comb.
*/
void addBeatAccents(std::vector<SampleFrame>& buffer, double bpm, int sampleRate,
	double amplitude)
{
	const double secondsPerBeat = 60.0 / bpm;
	for (long long index = 0;; ++index)
	{
		const auto frame = static_cast<std::size_t>(std::llround(
			(static_cast<double>(index) * 1.5 + 0.25) * secondsPerBeat
			* static_cast<double>(sampleRate)));
		if (frame >= buffer.size())
		{
			break;
		}
		buffer[frame] += SampleFrame(static_cast<sample_t>(amplitude));
	}
}

std::optional<TempoEstimate> estimateOf(const std::vector<SampleFrame>& buffer, int sampleRate)
{
	return lmms::estimateTempo(buffer.data(), static_cast<f_cnt_t>(buffer.size()), sampleRate);
}

// The distance from `frame` to the click grid, folded into one period, in ms.
double gridDistanceMs(f_cnt_t frame, double leadIn, double bpm, int sampleRate)
{
	const double periodFrames = 60.0 / bpm * sampleRate;
	const double gridStart = leadIn * sampleRate;
	double offset = std::fmod(static_cast<double>(frame) - gridStart, periodFrames);
	if (offset < 0.0)
	{
		offset += periodFrames;
	}
	return std::min(offset, periodFrames - offset) * 1000.0 / static_cast<double>(sampleRate);
}

// Everything a result has to hold anyway: a tempo inside the search range, a
// confidence inside [0, 1], and a beat frame inside the buffer.
QString boundsError(const TempoEstimate& estimate, f_cnt_t frames, const QString& what)
{
	if (!(estimate.bpm >= BPM_MIN && estimate.bpm <= BPM_MAX))
	{
		return what + ": bpm " + number(estimate.bpm) + " outside 60..200";
	}
	if (!(estimate.confidence >= 0.0 && estimate.confidence <= 1.0))
	{
		return what + ": confidence " + number(estimate.confidence) + " outside [0, 1]";
	}
	if (estimate.firstBeatFrame >= frames)
	{
		return what + ": firstBeatFrame " + QString::number(static_cast<qlonglong>(estimate.firstBeatFrame))
			+ " outside the buffer of " + QString::number(static_cast<qlonglong>(frames)) + " frames";
	}
	return {};
}

/**
	\brief A result, and its tempo within `tolerance` of `expected`.
	\return The failure message, or empty when everything holds. A buffer that
		gives no result at all is a failure here too.
*/
QString bpmError(const std::optional<TempoEstimate>& result, double expected,
	double tolerance, f_cnt_t frames, const QString& what)
{
	if (!result)
	{
		return what + ": no result, expected " + number(expected) + " BPM";
	}
	const QString bounds = boundsError(*result, frames, what);
	if (!bounds.isEmpty())
	{
		return bounds;
	}
	const double difference = std::fabs(result->bpm - expected);
	if (difference > tolerance)
	{
		return what + ": bpm " + number(result->bpm) + " is " + number(difference)
			+ " off " + number(expected) + " (tolerance " + number(tolerance) + ")";
	}
	return {};
}

} // namespace

/**
	\brief Unit tests for `estimateTempo`.

	The function needs no engine, no clip and no file: every fixture here is
	generated in code, so a failure says something about the measurement and never
	about a decoder or a resampler.
*/
class EstimateTempoTest : public QObject
{
	Q_OBJECT

private slots:
	void click_tracks_from_70_to_180_bpm_are_found_within_half_a_bpm();
	void silence_constant_and_too_short_input_give_no_result();
	void the_octave_rule_rejects_the_half_tempo_reading();
	void the_first_beat_sits_on_the_click_grid();
	void the_function_is_deterministic_and_only_reads_its_input();
	void bpm_and_confidence_stay_inside_their_bounds();
	void the_refinement_moves_the_answer_off_the_lag_grid();
	void a_peak_at_a_range_end_is_used_as_it_stands();
	void the_single_click_first_beat_is_the_earliest_tied_phase();
	void a_steady_tone_and_white_noise_get_a_result();
	void no_periodicity_inside_the_range_gives_confidence_zero();
	void the_first_beat_frame_is_a_frame_index_in_the_buffer();
	void both_channels_carry_the_energy();
	void the_first_beat_holds_on_a_long_buffer();
	void a_dc_bias_changes_the_answer_nothing();
	void the_same_buffer_at_two_sample_rates();
	void a_slow_energy_swell_does_not_win_at_the_fast_range_end();
	void a_three_two_accent_pattern_keeps_the_beat_period();
	void the_confidence_of_a_level_measured_only_once_is_halved();
	void a_level_the_range_sees_coming_back_keeps_its_confidence();
};

void EstimateTempoTest::click_tracks_from_70_to_180_bpm_are_found_within_half_a_bpm()
{
	// The fixed grid 60 + 5.5 * i inside 70..180 - 71, 76.5, ..., 175.5 - which
	// holds the tempos where the parabolic refinement decides whether the answer
	// is inside the tolerance. Impulse clicks and 440-sample bursts, clean and
	// with white noise up to 0.1.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (int step = 1; step <= 40; ++step)
		{
			const double bpm = 60.0 + 5.5 * step;
			if (bpm < 70.0)
			{
				continue;
			}
			if (bpm > 180.0)
			{
				break;
			}
			for (const int width : {1, 440})
			{
				for (const double noise : {0.0, 0.1})
				{
					const QString what = caseOf("click track", bpm, sampleRate, width, noise, 0.0);
					const auto buffer = clickTrack(bpm, sampleRate, fixtureSeconds, width, 0.0, noise);
					failures << bpmError(estimateOf(buffer, sampleRate), bpm, 0.5,
						static_cast<f_cnt_t>(buffer.size()), what);
				}
			}
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable(QString::number(failures.size())
		+ " click tracks off by more than 0.5 BPM:\n" + failures.join('\n')));
}

void EstimateTempoTest::silence_constant_and_too_short_input_give_no_result()
{
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		// Silence: energy, but nothing that varies.
		const auto silent = std::vector<SampleFrame>(static_cast<std::size_t>(frameCount(fixtureSeconds, sampleRate)));
		if (estimateOf(silent, sampleRate))
		{
			failures << QString::number(sampleRate) + " Hz: silence gave a result";
		}

		// A constant signal has energy too, and the same lack of variation.
		auto constant = silent;
		for (auto& frame : constant)
		{
			frame = SampleFrame(0.5f);
		}
		if (estimateOf(constant, sampleRate))
		{
			failures << QString::number(sampleRate) + " Hz: a constant 0.5 gave a result";
		}

		// One frame below the length boundary, and a result at exactly that
		// boundary: 88320 frames at 44100 Hz, 96000 at 48000 Hz.
		const auto boundary = lengthBoundary(sampleRate);
		auto belowBoundary = clickTrack(120.0, sampleRate, fixtureSeconds, 1, 0.0);
		belowBoundary.resize(static_cast<std::size_t>(boundary - 1));
		if (estimateOf(belowBoundary, sampleRate))
		{
			failures << QString::number(sampleRate) + " Hz: "
				+ QString::number(static_cast<qlonglong>(boundary - 1))
				+ " frames, one below the boundary, gave a result";
		}
		auto atBoundary = clickTrack(120.0, sampleRate, fixtureSeconds, 1, 0.0);
		atBoundary.resize(static_cast<std::size_t>(boundary));
		if (!estimateOf(atBoundary, sampleRate))
		{
			failures << QString::number(sampleRate) + " Hz: "
				+ QString::number(static_cast<qlonglong>(boundary))
				+ " frames, exactly the boundary, gave no result";
		}

		// A sample rate that leaves nothing to search: 200 Hz gives lagMax < lagMin
		// (1..0), whatever the buffer length.
		const auto longEnough = clickTrack(120.0, rateA, fixtureSeconds, 1, 0.0);
		if (lmms::estimateTempo(longEnough.data(), static_cast<f_cnt_t>(longEnough.size()), 200))
		{
			failures << "200 Hz with a long enough buffer gave a result";
		}
	}

	// No sample rate at all, and no samples. A null buffer is allowed exactly
	// where the call cannot produce a result without reading it.
	const auto clicks = clickTrack(120.0, rateA, fixtureSeconds, 1, 0.0);
	if (lmms::estimateTempo(clicks.data(), 0, 0))
	{
		failures << "sampleRate 0 gave a result";
	}
	if (lmms::estimateTempo(clicks.data(), frameCount(fixtureSeconds, rateA), -rateA))
	{
		failures << "a negative sample rate gave a result";
	}
	if (lmms::estimateTempo(nullptr, 0, rateA))
	{
		failures << "a null buffer with 0 frames gave a result";
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("no-result cases that returned a value:\n"
		+ failures.join('\n')));
}

void EstimateTempoTest::the_octave_rule_rejects_the_half_tempo_reading()
{
	// Taking the largest correlation instead of the shortest peak that competes
	// reads impulse clicks at 160 and 180 BPM as their half.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (const double bpm : {119.5, 120.0, 160.0, 180.0})
		{
			const QString what = caseOf("impulse clicks", bpm, sampleRate, 1, 0.0, 0.0);
			const auto buffer = clickTrack(bpm, sampleRate, fixtureSeconds, 1, 0.0);
			const auto result = estimateOf(buffer, sampleRate);
			failures << bpmError(result, bpm, 0.5, static_cast<f_cnt_t>(buffer.size()), what);
			if (!result)
			{
				continue;
			}
			// Spelled out: not at its half, not at its double.
			if (std::fabs(result->bpm - bpm / 2.0) <= 0.5)
			{
				failures << what + ": read at its half, " + number(result->bpm) + " BPM";
			}
			if (std::fabs(result->bpm - bpm * 2.0) <= 0.5)
			{
				failures << what + ": read at its double, " + number(result->bpm) + " BPM";
			}
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("octave rule failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::the_first_beat_sits_on_the_click_grid()
{
	// The distance to the click grid, folded into one period, has to stay inside
	// 20 ms - with and without a lead-in.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (const double bpm : {90.0, 120.0, 150.0})
		{
			for (const int width : {1, 440})
			{
				for (const double leadIn : {0.0, 0.7})
				{
					const QString what = caseOf("click track", bpm, sampleRate, width, 0.0, leadIn);
					const auto buffer = clickTrack(bpm, sampleRate, fixtureSeconds, width, leadIn);
					const auto result = estimateOf(buffer, sampleRate);
					if (!result)
					{
						failures << what + ": no result";
						continue;
					}
					const double distance = gridDistanceMs(result->firstBeatFrame, leadIn, bpm, sampleRate);
					if (distance > 20.0)
					{
						failures << what + ": firstBeatFrame "
							+ QString::number(static_cast<qlonglong>(result->firstBeatFrame))
							+ " is " + number(distance) + " ms off the click grid";
					}
				}
			}
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("first beat off the grid:\n" + failures.join('\n')));
}

void EstimateTempoTest::the_function_is_deterministic_and_only_reads_its_input()
{
	QStringList failures;
	std::optional<TempoEstimate> reference;

	for (const int sampleRate : {rateA, rateB})
	{
		auto buffer = clickTrack(120.0, sampleRate, fixtureSeconds, 440, 0.3, 0.05);
		const auto original = buffer;

		const auto first = estimateOf(buffer, sampleRate);
		const auto second = estimateOf(buffer, sampleRate);
		if (!first || !second)
		{
			failures << QString::number(sampleRate) + " Hz: no result for a click track";
			continue;
		}
		if (!reference)
		{
			reference = first;
		}

		// Same arguments, same result - byte for byte, not within a tolerance.
		if (first->bpm != second->bpm || first->confidence != second->confidence
			|| first->firstBeatFrame != second->firstBeatFrame)
		{
			failures << QString::number(sampleRate)
				+ " Hz: two calls on the same buffer differ (" + number(first->bpm) + " vs "
				+ number(second->bpm) + " BPM, " + number(first->confidence) + " vs "
				+ number(second->confidence) + " confidence, "
				+ QString::number(static_cast<qlonglong>(first->firstBeatFrame)) + " vs "
				+ QString::number(static_cast<qlonglong>(second->firstBeatFrame)) + " frame)";
		}

		// The buffer is only read: the samples are bit for bit what they were.
		if (std::memcmp(buffer.data(), original.data(), buffer.size() * sizeof(SampleFrame)) != 0)
		{
			failures << QString::number(sampleRate) + " Hz: the buffer was modified";
		}
	}

	// The same fixture built again from scratch gives the same answer as the first
	// one: no state carries over from one call to the next.
	const auto again = clickTrack(120.0, rateA, fixtureSeconds, 440, 0.3, 0.05);
	const auto fresh = estimateOf(again, rateA);
	if (!fresh || !reference || fresh->bpm != reference->bpm
		|| fresh->confidence != reference->confidence
		|| fresh->firstBeatFrame != reference->firstBeatFrame)
	{
		failures << "the same fixture built twice gives different fields";
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("determinism failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::bpm_and_confidence_stay_inside_their_bounds()
{
	// Tempos outside the search range still answer inside it: 240 BPM reads as
	// 120, and a tempo below the range reads near the top of it.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (const double bpm : {40.0, 50.0, 240.0, 300.0})
		{
			const QString what = caseOf("impulse clicks", bpm, sampleRate, 1, 0.0, 0.0);
			const auto buffer = clickTrack(bpm, sampleRate, fixtureSeconds, 1, 0.0);
			const auto result = estimateOf(buffer, sampleRate);
			if (!result)
			{
				failures << what + ": no result";
				continue;
			}
			failures << boundsError(*result, static_cast<f_cnt_t>(buffer.size()), what);
		}

		// 240 BPM is the double of a tempo inside the range, so it reads as 120.
		const auto fast = clickTrack(240.0, sampleRate, fixtureSeconds, 1, 0.0);
		failures << bpmError(estimateOf(fast, sampleRate), 120.0, 0.5,
			static_cast<f_cnt_t>(fast.size()), caseOf("impulse clicks", 240.0, sampleRate, 1, 0.0, 0.0));

		// A steady tone and white noise: no tempo to find, still a result, and
		// still inside the bounds.
		const auto steady = tone(440.0, 0.5, 10.0, sampleRate);
		const auto toneResult = estimateOf(steady, sampleRate);
		if (!toneResult)
		{
			failures << QString::number(sampleRate) + " Hz: a steady tone gave no result";
		}
		else
		{
			failures << boundsError(*toneResult, static_cast<f_cnt_t>(steady.size()),
				"440 Hz tone at " + QString::number(sampleRate) + " Hz");
		}

		const auto noise = whiteNoise(0.1, 10.0, sampleRate);
		const auto noiseResult = estimateOf(noise, sampleRate);
		if (!noiseResult)
		{
			failures << QString::number(sampleRate) + " Hz: white noise gave no result";
		}
		else
		{
			failures << boundsError(*noiseResult, static_cast<f_cnt_t>(noise.size()),
				"white noise at " + QString::number(sampleRate) + " Hz");
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("bounds failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::the_refinement_moves_the_answer_off_the_lag_grid()
{
	// The measured consequence of the parabolic refinement: on these fixtures the
	// answer is more than 0.4 BPM away from the tempo of its own integer lag while
	// staying inside 0.5 of the true tempo. Without the refinement the worst case
	// of the grid above is 1.43 BPM off instead of under 0.3.
	QStringList failures;

	const std::vector<std::pair<int, double>> cases = {
		{rateA, 131.5}, {rateA, 137.0}, {rateA, 142.5}, {rateA, 153.5},
		{rateB, 131.5}, {rateB, 164.5}, {rateB, 192.0},
	};

	for (const auto& entry : cases)
	{
		const int sampleRate = entry.first;
		const double bpm = entry.second;
		const QString what = caseOf("burst clicks", bpm, sampleRate, 440, 0.0, 0.0);
		const auto buffer = clickTrack(bpm, sampleRate, fixtureSeconds, 440, 0.0);
		const auto result = estimateOf(buffer, sampleRate);
		failures << bpmError(result, bpm, 0.5, static_cast<f_cnt_t>(buffer.size()), what);
		if (!result)
		{
			continue;
		}
		const double onGrid = quantizedLagTempo(sampleRate, result->bpm);
		const double offGrid = std::fabs(result->bpm - onGrid);
		if (!(offGrid > 0.4))
		{
			failures << what + ": bpm " + number(result->bpm) + " sits on its own integer lag ("
				+ number(onGrid) + "), only " + number(offGrid) + " BPM off it";
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("refinement failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::a_peak_at_a_range_end_is_used_as_it_stands()
{
	// Rules 9 and 10 at the two range ends: the neighbour the parabolic fit needs
	// is outside the search, so the integer lag stands - 60 BPM puts the peak on
	// lagMax, 199 BPM puts it on lagMin.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		const struct { double bpm; std::size_t lag; } ends[] = {
			{60.0, lagMaxFor(sampleRate)},
			{199.0, lagMinFor(sampleRate)},
		};

		for (const auto& end : ends)
		{
			const QString what = caseOf("impulse clicks", end.bpm, sampleRate, 1, 0.0, 0.0);
			const auto buffer = clickTrack(end.bpm, sampleRate, fixtureSeconds, 1, 0.0);
			const auto result = estimateOf(buffer, sampleRate);
			if (!result)
			{
				failures << what + ": no result";
				continue;
			}
			failures << boundsError(*result, static_cast<f_cnt_t>(buffer.size()), what);

			const double exact = lagTempo(sampleRate, end.lag);
			if (std::fabs(result->bpm - exact) > 1e-6)
			{
				failures << what + ": bpm " + number(result->bpm) + " is not the lag-"
					+ QString::number(static_cast<qlonglong>(end.lag)) + " tempo " + number(exact);
			}
			if (!(result->confidence > 0.0))
			{
				failures << what + ": confidence " + number(result->confidence) + ", expected above 0";
			}
		}
	}

	// The measured lag range, and the two tempos it ends on: 60.092655 and
	// 198.768029 at 44100 Hz, 60.160432 and 197.368421 at 48000 Hz. Those four
	// decimals are the formula values of `lagTempo` above widened to float, whose
	// spacing near 60 is 7.6e-6 - which is why they are compared with 1e-5 here
	// while the returned tempo is compared with 1e-6 against the formula itself.
	const struct { int sampleRate; std::size_t lagMin; std::size_t lagMax; double slow; double fast; }
		pinned[] = {
			{rateA, 52, 172, 60.092655, 198.768029},
			{rateB, 57, 187, 60.160432, 197.368421},
		};
	for (const auto& rate : pinned)
	{
		if (lagMinFor(rate.sampleRate) != rate.lagMin || lagMaxFor(rate.sampleRate) != rate.lagMax)
		{
			failures << QString::number(rate.sampleRate) + " Hz: lag range is "
				+ QString::number(static_cast<qlonglong>(lagMinFor(rate.sampleRate))) + ".."
				+ QString::number(static_cast<qlonglong>(lagMaxFor(rate.sampleRate))) + ", expected "
				+ QString::number(static_cast<qlonglong>(rate.lagMin)) + ".."
				+ QString::number(static_cast<qlonglong>(rate.lagMax));
		}
		const double slow = lagTempo(rate.sampleRate, rate.lagMax);
		const double fast = lagTempo(rate.sampleRate, rate.lagMin);
		if (std::fabs(slow - rate.slow) > 5e-6 || std::fabs(fast - rate.fast) > 1e-6)
		{
			failures << QString::number(rate.sampleRate) + " Hz: range-end tempos are " + number(slow)
				+ " and " + number(fast) + ", pinned " + number(rate.slow) + " and " + number(rate.fast);
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("range-end failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::the_single_click_first_beat_is_the_earliest_tied_phase()
{
	// One click in an otherwise silent buffer: the comb period is lagMin *
	// HOP_SIZE, every phase whose window reaches the click scores exactly the
	// same, and the smallest of them wins - so the answer is exactly
	// P % (lagMin * HOP_SIZE) - BEAT_WINDOW. A single click is not silence: it
	// still gives a result.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		const auto click = static_cast<std::size_t>(frameCount(3.0, sampleRate));
		const auto buffer = singleClick(3.0, 6.0, sampleRate);
		const auto result = estimateOf(buffer, sampleRate);
		if (!result)
		{
			failures << QString::number(sampleRate) + " Hz: a single click gave no result";
			continue;
		}
		failures << boundsError(*result, static_cast<f_cnt_t>(buffer.size()), "single click at frame "
			+ QString::number(static_cast<qlonglong>(click)) + ", " + QString::number(sampleRate) + " Hz");

		const auto expected = click % (lagMinFor(sampleRate) * static_cast<std::size_t>(HOP_SIZE))
			- static_cast<std::size_t>(BEAT_WINDOW);
		if (result->firstBeatFrame != static_cast<f_cnt_t>(expected))
		{
			failures << QString::number(sampleRate) + " Hz: firstBeatFrame "
				+ QString::number(static_cast<qlonglong>(result->firstBeatFrame)) + ", expected "
				+ QString::number(static_cast<qlonglong>(expected))
				+ " (12236 at 44100 Hz, 12416 at 48000 Hz)";
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("single click failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::a_steady_tone_and_white_noise_get_a_result()
{
	QStringList failures;

	// The whole chain's fingerprint: 10 s at 44100 Hz, 440 Hz, amplitude 0.5.
	const auto steady = tone(440.0, 0.5, 10.0, rateA);
	const auto toneResult = estimateOf(steady, rateA);
	if (!toneResult)
	{
		failures << "a steady 440 Hz tone gave no result";
	}
	else
	{
		if (std::fabs(toneResult->bpm - 186.757) > 0.01)
		{
			failures << "440 Hz tone: bpm " + number(toneResult->bpm) + ", pinned 186.757 within 0.01";
		}
		if (std::fabs(toneResult->confidence - 0.965) > 0.002)
		{
			failures << "440 Hz tone: confidence " + number(toneResult->confidence)
				+ ", pinned 0.965 within 0.002";
		}
	}

	// White noise has no tempo and is not rejected - it only says so with a low
	// confidence. The reference measured 84.192 BPM at 0.081 confidence with its
	// own generator; the criterion is the confidence threshold.
	const auto noise = whiteNoise(0.1, 10.0, rateA);
	const auto noiseResult = estimateOf(noise, rateA);
	if (!noiseResult)
	{
		failures << "white noise gave no result";
	}
	else if (!(noiseResult->confidence < 0.2))
	{
		failures << "white noise: confidence " + number(noiseResult->confidence) + ", expected below 0.2";
	}

	// A beat track scores high, and noise pulls that down while the tempo holds.
	for (const int sampleRate : {rateA, rateB})
	{
		const auto clean = clickTrack(120.0, sampleRate, fixtureSeconds, 1, 0.0);
		const auto noisy = clickTrack(120.0, sampleRate, fixtureSeconds, 1, 0.0, 0.1);
		const auto cleanResult = estimateOf(clean, sampleRate);
		const auto noisyResult = estimateOf(noisy, sampleRate);
		if (!cleanResult || !noisyResult)
		{
			failures << caseOf("120 BPM track", 120.0, sampleRate, 1, 0.0, 0.0) + ": no result";
			continue;
		}
		if (!(cleanResult->confidence > 0.8))
		{
			failures << QString::number(sampleRate) + " Hz: clean 120 BPM confidence "
				+ number(cleanResult->confidence) + ", expected above 0.8 (measured 0.944 and 0.915)";
		}
		if (!(noisyResult->confidence < cleanResult->confidence))
		{
			failures << QString::number(sampleRate) + " Hz: noise 0.1 did not lower the confidence ("
				+ number(noisyResult->confidence) + " vs " + number(cleanResult->confidence) + ")";
		}
		failures << bpmError(noisyResult, 120.0, 0.5, static_cast<f_cnt_t>(noisy.size()),
			caseOf("120 BPM track with noise 0.1", 120.0, sampleRate, 1, 0.1, 0.0));
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("tone and noise failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::no_periodicity_inside_the_range_gives_confidence_zero()
{
	// Nothing periodic inside 60..200 BPM: by rule 8 every correlation is 0, so
	// rule 9 picks lagMin and the tempo is exactly the top of the range - and the
	// input still gets a result, because it is not silence.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		const double topOfRange = lagTempo(sampleRate, lagMinFor(sampleRate));

		for (const double bpm : {40.0, 50.0})
		{
			const QString what = caseOf("impulse clicks below the range", bpm, sampleRate, 1, 0.0, 0.0);
			const auto buffer = clickTrack(bpm, sampleRate, fixtureSeconds, 1, 0.0);
			const auto result = estimateOf(buffer, sampleRate);
			if (!result)
			{
				failures << what + ": no result";
				continue;
			}
			failures << boundsError(*result, static_cast<f_cnt_t>(buffer.size()), what);
			if (result->confidence != 0.0)
			{
				failures << what + ": confidence " + number(result->confidence) + ", expected exactly 0";
			}
			if (std::fabs(result->bpm - topOfRange) > 1e-6)
			{
				failures << what + ": bpm " + number(result->bpm) + ", expected the lag-"
					+ QString::number(static_cast<qlonglong>(lagMinFor(sampleRate))) + " tempo "
					+ number(topOfRange) + " (198.768 at 44100 Hz, 197.368 at 48000 Hz)";
			}
		}

		const auto buffer = singleClick(2.5, fixtureSeconds, sampleRate);
		const auto single = estimateOf(buffer, sampleRate);
		if (!single)
		{
			failures << QString::number(sampleRate) + " Hz: a single click gave no result";
		}
		else if (single->confidence != 0.0 || std::fabs(single->bpm - topOfRange) > 1e-6)
		{
			failures << QString::number(sampleRate) + " Hz: a single click gave bpm "
				+ number(single->bpm) + " at confidence " + number(single->confidence)
				+ ", expected " + number(topOfRange) + " at exactly 0";
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("no-periodicity failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::the_first_beat_frame_is_a_frame_index_in_the_buffer()
{
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (const double bpm : {71.0, 120.0, 192.0})
		{
			for (const double leadIn : {0.0, 0.05, 1.3})
			{
				const QString what = caseOf("click track", bpm, sampleRate, 1, 0.0, leadIn);
				const auto buffer = clickTrack(bpm, sampleRate, fixtureSeconds, 1, leadIn);
				const auto result = estimateOf(buffer, sampleRate);
				if (!result)
				{
					failures << what + ": no result";
					continue;
				}
				if (result->firstBeatFrame >= static_cast<f_cnt_t>(buffer.size()))
				{
					failures << what + ": firstBeatFrame "
						+ QString::number(static_cast<qlonglong>(result->firstBeatFrame))
						+ " outside the buffer of "
						+ QString::number(static_cast<qlonglong>(buffer.size())) + " frames";
				}
			}
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("beat frame outside the buffer:\n" + failures.join('\n')));
}

void EstimateTempoTest::both_channels_carry_the_energy()
{
	// The energy is L^2 + R^2, never the energy of a downmix: the same clicks in
	// one channel alone give the same three fields, and an anti-phase signal -
	// which a downmix would silence completely - gives exactly what the same
	// signal in phase gives.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (const double leadIn : {0.0, 0.3})
		{
			auto left = clickTrack(120.0, sampleRate, fixtureSeconds, 1, leadIn);
			auto right = clickTrack(120.0, sampleRate, fixtureSeconds, 1, leadIn);
			keepOnlyChannel(left, 0);
			keepOnlyChannel(right, 1);

			const auto leftResult = estimateOf(left, sampleRate);
			const auto rightResult = estimateOf(right, sampleRate);
			if (!leftResult || !rightResult)
			{
				failures << caseOf("single-channel clicks", 120.0, sampleRate, 1, 0.0, leadIn)
					+ ": no result";
				continue;
			}
			if (leftResult->bpm != rightResult->bpm
				|| leftResult->confidence != rightResult->confidence
				|| leftResult->firstBeatFrame != rightResult->firstBeatFrame)
			{
				failures << caseOf("single-channel clicks", 120.0, sampleRate, 1, 0.0, leadIn)
					+ ": channel 0 alone and channel 1 alone differ (" + number(leftResult->bpm) + " vs "
					+ number(rightResult->bpm) + " BPM, " + number(leftResult->confidence) + " vs "
					+ number(rightResult->confidence) + " confidence, "
					+ QString::number(static_cast<qlonglong>(leftResult->firstBeatFrame)) + " vs "
					+ QString::number(static_cast<qlonglong>(rightResult->firstBeatFrame)) + " frame)";
			}
			for (const double distance : {gridDistanceMs(leftResult->firstBeatFrame, leadIn, 120.0, sampleRate),
					gridDistanceMs(rightResult->firstBeatFrame, leadIn, 120.0, sampleRate)})
			{
				if (distance > 20.0)
				{
					failures << caseOf("single-channel clicks", 120.0, sampleRate, 1, 0.0, leadIn)
						+ ": beat frame " + number(distance) + " ms off the grid";
				}
			}

			auto inPhase = clickTrack(120.0, sampleRate, fixtureSeconds, 440, leadIn);
			auto antiPhase = clickTrack(120.0, sampleRate, fixtureSeconds, 440, leadIn);
			makeAntiPhase(antiPhase);
			const auto phaseResult = estimateOf(inPhase, sampleRate);
			const auto antiResult = estimateOf(antiPhase, sampleRate);
			if (!phaseResult || !antiResult)
			{
				failures << caseOf("anti-phase clicks", 120.0, sampleRate, 440, 0.0, leadIn) + ": no result";
				continue;
			}
			if (phaseResult->bpm != antiResult->bpm || phaseResult->confidence != antiResult->confidence
				|| phaseResult->firstBeatFrame != antiResult->firstBeatFrame)
			{
				failures << caseOf("anti-phase clicks", 120.0, sampleRate, 440, 0.0, leadIn)
					+ ": R = -L differs from R = L";
			}
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("channel failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::the_first_beat_holds_on_a_long_buffer()
{
	// 20 s of burst clicks: the comb period of rule 12 is the refined one, so the
	// beat stays on the click grid over the whole buffer.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (const double bpm : {131.5, 137.0, 142.5, 153.5})
		{
			const QString what = caseOf("20 s burst clicks", bpm, sampleRate, 440, 0.0, 0.3);
			const auto buffer = clickTrack(bpm, sampleRate, 20.0, 440, 0.3);
			const auto result = estimateOf(buffer, sampleRate);
			if (!result)
			{
				failures << what + ": no result";
				continue;
			}
			const double distance = gridDistanceMs(result->firstBeatFrame, 0.3, bpm, sampleRate);
			if (distance > 20.0)
			{
				failures << what + ": firstBeatFrame "
					+ QString::number(static_cast<qlonglong>(result->firstBeatFrame)) + " is "
					+ number(distance) + " ms off the click grid";
			}
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("long buffer failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::a_dc_bias_changes_the_answer_nothing()
{
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		auto clean = clickTrack(120.0, sampleRate, fixtureSeconds, 1, 0.0);
		auto biased = clickTrack(120.0, sampleRate, fixtureSeconds, 1, 0.0);
		addChannelBias(biased, 0.01);

		const auto cleanResult = estimateOf(clean, sampleRate);
		const auto biasedResult = estimateOf(biased, sampleRate);
		if (!cleanResult)
		{
			failures << QString::number(sampleRate) + " Hz: the clean track gave no result";
			continue;
		}
		if (!biasedResult)
		{
			failures << QString::number(sampleRate) + " Hz: a +0.01 / -0.01 channel bias gave no result";
			continue;
		}
		const double difference = std::fabs(biasedResult->bpm - cleanResult->bpm);
		if (difference > 0.5)
		{
			failures << QString::number(sampleRate)
				+ " Hz: a +0.01 / -0.01 channel bias moves the tempo by " + number(difference)
				+ " BPM (" + number(biasedResult->bpm) + " vs " + number(cleanResult->bpm) + ")";
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("dc bias failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::the_same_buffer_at_two_sample_rates()
{
	// The same frames read at two rates: nothing forces the same tempo here - with
	// 24000 frames between clicks the buffer is a 120 BPM track to 48000 Hz and a
	// 110.25 BPM track to 44100 Hz - but each reading is its own rate's tempo.
	QStringList failures;

	const auto buffer = clickTrack(120.0, rateB, fixtureSeconds, 1, 0.0);
	const auto at48000 = estimateOf(buffer, rateB);
	const auto at44100 = estimateOf(buffer, rateA);

	failures << bpmError(at48000, 120.0, 0.5, static_cast<f_cnt_t>(buffer.size()),
		"clicks every 24000 frames, read at 48000 Hz");
	failures << bpmError(at44100, 120.0 * rateA / rateB, 0.5, static_cast<f_cnt_t>(buffer.size()),
		"clicks every 24000 frames, read at 44100 Hz");

	if (at48000 && at44100 && at48000->bpm == at44100->bpm)
	{
		failures << "the two rates gave the same tempo, which the sample rate argument cannot change";
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(), qPrintable("sample rate failures:\n" + failures.join('\n')));
}

void EstimateTempoTest::a_slow_energy_swell_does_not_win_at_the_fast_range_end()
{
	// The correlation of a real mix falls off from the first hop of the range: the
	// macro envelope - long notes, sustained pads, the loud/quiet shape of a song -
	// makes neighbouring envelope windows look alike, and that similarity decays as
	// the lag grows. The peak test at the fast range end compared only to the right,
	// so the last point of that falling slope counted as a local maximum, reached the
	// octave band on its own way down from the top of the slope, and won as the
	// shortest lag: the answer was then exactly `lagMin`'s own tempo, 198.768 BPM at
	// 44100 Hz - which is how a 140 BPM song came out at 198.768. A swell slower than
	// any tempo of the range reproduces that slope on generated audio, and now the
	// correlation computed one hop below the range has to be exceeded there.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (const double bpm : {140.0, 160.0})
		{
			const QString what = caseOf("clicks under a slow swell", bpm, sampleRate, 1, 0.0, 0.0);
			auto buffer = clickTrack(bpm, sampleRate, fixtureSeconds, 1, 0.0);
			addSlowSwell(buffer, 0.4, 3.2, sampleRate);
			const auto result = estimateOf(buffer, sampleRate);
			// Measured here: 139.880 and 159.953 at 44100 Hz, 140.183 and 160.280 at
			// 48000 Hz; before, 198.768 and 197.368 at the two rates alike.
			failures << bpmError(result, bpm, 1.0, static_cast<f_cnt_t>(buffer.size()), what);
			if (!result)
			{
				continue;
			}
			if (!(result->confidence > 0.4))
			{
				failures << what + ": confidence " + number(result->confidence)
					+ ", expected above 0.4 (measured 0.487 and 0.578 at 44100 Hz, "
					+ "0.480 and 0.591 at 48000 Hz)";
			}
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(),
		qPrintable("a slow swell answered at the fast range end:\n" + failures.join('\n')));
}

void EstimateTempoTest::a_three_two_accent_pattern_keeps_the_beat_period()
{
	// Accents over a three-two pattern put a metrical level of their own into the
	// correlation, shorter than the beat period and a fourth of it away. That level
	// can hold the higher single value while the beat is supported by its whole comb
	// instead, and choosing the competitor on one correlation value per candidate
	// then reads the beat a fourth above itself - 172.987 for 130 BPM, 186.199 for
	// 140 - the same read that made a 125 BPM song come out at 166.172 and a 130 BPM
	// one at 187.006. Scored over its whole multiples, the beat period wins.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (const double bpm : {130.0, 140.0})
		{
			const QString what = caseOf("clicks with three-two accents", bpm, sampleRate, 1, 0.0, 0.0);
			auto buffer = clickTrack(bpm, sampleRate, 12.0, 1, 0.0);
			addBeatAccents(buffer, bpm, sampleRate, 1.0);
			const auto result = estimateOf(buffer, sampleRate);
			// Measured here: 129.977 and 139.832 at 44100 Hz, 129.915 and 140.137 at
			// 48000 Hz; before, 172.987, 173.155, 186.199 and 187.172.
			failures << bpmError(result, bpm, 0.5, static_cast<f_cnt_t>(buffer.size()), what);
			if (!result)
			{
				continue;
			}
			if (!(result->confidence > 0.4))
			{
				failures << what + ": confidence " + number(result->confidence)
					+ ", expected above 0.4 (measured 0.452 and 0.527 at 44100 Hz, "
					+ "0.463 and 0.485 at 48000 Hz)";
			}
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(),
		qPrintable("an accent pattern took the beat period:\n" + failures.join('\n')));
}

void EstimateTempoTest::the_confidence_of_a_level_measured_only_once_is_halved()
{
	// A metrical level is a pattern that returns, and the second repetition inside
	// the searched lag range is the evidence that it returns. Let `P` be the refined
	// period of the chosen peak, in hops: when `floor(2 * P) > lagMax` the range
	// correlated that level at exactly one lag, and its single height - however high
	// - is one observation, so the answer keeps its tempo and carries half the
	// confidence. The range's own arithmetic decides it, at every tempo slower than
	// about 120 BPM: at 44100 Hz a 120 BPM period is 86.14 hops, 172.3 halved, and
	// `floor` 172 is still inside `lagMax` 172, while a 115 BPM period is 89.89 hops
	// and 179 > 172; at 48000 Hz 120 BPM is confirmed (187.5 -> `floor` 187 of
	// `lagMax` 187) and 115 BPM is not (194.7 -> 194 > 187). The floor matters at
	// that boundary: the integer-lag form `2 * round(P) <= lagMax` would refuse the
	// 120 BPM track at 48000 Hz, where 2 * 94 = 188.
	//
	// Nothing about the level itself changes here - the slow answers are still the
	// right tempo, only less sure of themselves - which is what the corpus needs: a
	// genuinely slow tempo and a half-speed read of a fast song have the same
	// correlation signature there and different truths, so the honest statement is
	// the confidence, not a selection rule.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (const double bpm : {71.0, 100.0, 115.0})
		{
			const QString what = caseOf("click track measured at one lag", bpm, sampleRate, 1, 0.1, 0.0);
			const auto buffer = clickTrack(bpm, sampleRate, fixtureSeconds, 1, 0.0, 0.1);
			const auto result = estimateOf(buffer, sampleRate);
			failures << bpmError(result, bpm, 0.5, static_cast<f_cnt_t>(buffer.size()), what);
			if (!result)
			{
				continue;
			}
			// Half of the height of the peak: the clean versions of these same slow
			// fixtures are answered at 0.406 to 0.483, the same half weight - still a
			// reportable answer, no longer one that claims to be more likely right
			// than wrong.
			if (!(result->confidence > 0.2 && result->confidence < 0.45))
			{
				failures << what + ": confidence " + number(result->confidence)
					+ ", expected inside (0.2, 0.45) (measured 0.347 to 0.426)";
			}
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(),
		qPrintable("a level measured at one lag kept its full confidence:\n" + failures.join('\n')));
}

void EstimateTempoTest::a_level_the_range_sees_coming_back_keeps_its_confidence()
{
	// The other side of the same rule: a level whose second repetition the lag range
	// did measure - `floor(2 * P) <= lagMax` - is confirmed, and its confidence is
	// exactly the height of its peak, as before. A confirmed answer therefore sits at
	// a period of at most half the searched range, which for these two rates means
	// down to about 120 BPM: at 130 BPM the period is 79.5 hops at 44100 Hz and
	// 86.5 at 48000, so the range correlates both it and its return.
	QStringList failures;

	for (const int sampleRate : {rateA, rateB})
	{
		for (const double bpm : {130.0, 140.0, 150.0})
		{
			const QString what = caseOf("click track measured twice", bpm, sampleRate, 1, 0.0, 0.0);
			const auto buffer = clickTrack(bpm, sampleRate, fixtureSeconds, 1, 0.0);
			const auto result = estimateOf(buffer, sampleRate);
			failures << bpmError(result, bpm, 0.5, static_cast<f_cnt_t>(buffer.size()), what);
			if (!result)
			{
				continue;
			}
			// The clean click tracks of these tempos peak at 0.83 to 0.97, and the
			// halving of the test above would put them near 0.45 - above 0.7 says the
			// confirmed answer kept the whole height of its peak.
			if (!(result->confidence > 0.7))
			{
				failures << what + ": confidence " + number(result->confidence)
					+ ", expected above 0.7 (measured 0.83 to 0.97)";
			}
		}
	}

	failures.removeAll(QString());
	QVERIFY2(failures.isEmpty(),
		qPrintable("a confirmed level lost confidence:\n" + failures.join('\n')));
}

QTEST_GUILESS_MAIN(EstimateTempoTest)

#include "EstimateTempoTest.moc"
