/*
 * BandEnergyTest.cpp - unit tests for lmms::bandEnergies()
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
#include <random>
#include <vector>

#include "BandEnergy.h"
#include "LmmsTypes.h"
#include "SampleFrame.h"

namespace {

using lmms::BandEnergies;
using lmms::BandEnergy;
using lmms::f_cnt_t;
using lmms::sample_t;
using lmms::SampleFrame;

// The tolerances the spec sets: a band value to 1 % relative, and a band whose
// true answer is 0.0 because the signal leaks no power there to 1e-9 absolute.
// A band that is empty by construction is 0.0 exactly.
constexpr double relativeTolerance = 0.01;
constexpr double zeroTolerance = 1e-9;

// The three measured signals of a BandEnergy, as the struct spells them.
constexpr int sigMono = 0;
constexpr int sigLeft = 1;
constexpr int sigRight = 2;

QString number(double value)
{
	return QString::number(value, 'e', 6);
}

QString field(int signal)
{
	switch (signal)
	{
	case sigLeft: return QStringLiteral("leftMeanPower");
	case sigRight: return QStringLiteral("rightMeanPower");
	default: return QStringLiteral("monoMeanPower");
	}
}

double powerOf(const BandEnergy& band, int signal)
{
	switch (signal)
	{
	case sigLeft: return band.leftMeanPower;
	case sigRight: return band.rightMeanPower;
	default: return band.monoMeanPower;
	}
}

QString where(const BandEnergies& energies, std::size_t band, int signal)
{
	return "band [" + QString::number(energies.bands[band].lowerHz, 'f', 4)
		+ ", " + QString::number(energies.bands[band].upperHz, 'f', 4) + "] " + field(signal);
}

//! Fails naming the band, the field, the actual value and the wanted one, so a
//! failing run says which measurement went wrong instead of just failing.
void checkValue(const BandEnergies& energies, std::size_t band, int signal,
	double expected, const QString& what)
{
	const double actual = powerOf(energies.bands[band], signal);
	const double tolerance = relativeTolerance * std::fabs(expected);
	QVERIFY2(std::fabs(actual - expected) <= tolerance,
		qPrintable(what + ": " + where(energies, band, signal) + " is " + number(actual)
			+ ", want " + number(expected)));
	QVERIFY2(!std::isnan(actual), qPrintable(what + ": " + where(energies, band, signal) + " is NaN"));
}

// A band that holds no power of this signal at all.
void checkNoPower(const BandEnergies& energies, std::size_t band, int signal, const QString& what)
{
	const double actual = powerOf(energies.bands[band], signal);
	QVERIFY2(std::fabs(actual) <= zeroTolerance,
		qPrintable(what + ": " + where(energies, band, signal) + " is " + number(actual) + ", want no power"));
}

// A band that is empty by construction: silence, an unused channel, a band with
// no bin in it. Such a band is 0.0 exactly, not just close.
void checkExactlyZero(const BandEnergies& energies, std::size_t band, int signal, const QString& what)
{
	const double actual = powerOf(energies.bands[band], signal);
	QVERIFY2(actual == 0.0,
		qPrintable(what + ": " + where(energies, band, signal) + " is " + number(actual) + ", want exactly 0.0"));
}

// Sum of every band of one signal: the total the edge set reports.
double totalOf(const BandEnergies& energies, int signal)
{
	double total = 0.0;
	for (const auto& band : energies.bands)
	{
		total += powerOf(band, signal);
	}
	return total;
}

void checkTotal(const BandEnergies& energies, int signal, double expected, const QString& what)
{
	const double total = totalOf(energies, signal);
	QVERIFY2(std::fabs(total - expected) <= relativeTolerance * std::fabs(expected),
		qPrintable(what + ": the sum of all bands in " + field(signal) + " is " + number(total)
			+ ", want " + number(expected)));
}

// The window power of the analysis window is 768, so a whole-buffer mean power
// is what a full edge set adds up to.
double meanPower(const std::vector<SampleFrame>& buffer, int signal)
{
	auto sum = 0.0;
	for (const auto& frame : buffer)
	{
		const auto l = std::isfinite(frame.left()) ? static_cast<double>(frame.left()) : 0.0;
		const auto r = std::isfinite(frame.right()) ? static_cast<double>(frame.right()) : 0.0;
		const double value = signal == sigLeft ? l : (signal == sigRight ? r : (l + r) * 0.5);
		sum += value * value;
	}
	return sum / static_cast<double>(buffer.size());
}

//! `frames` frames of a sine of `frequency` Hz sampled at n / sampleRate from
//! frame 0, `leftAmplitude` in the left and `rightAmplitude` in the right
//! channel.
std::vector<SampleFrame> makeSine(f_cnt_t frames, double sampleRate, double frequency,
	double leftAmplitude, double rightAmplitude)
{
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t frame = 0; frame < frames; ++frame)
	{
		const double angle = 2.0 * std::numbers::pi * frequency
			* static_cast<double>(frame) / sampleRate;
		buffer[frame].setLeft(static_cast<sample_t>(leftAmplitude * std::sin(angle)));
		buffer[frame].setRight(static_cast<sample_t>(rightAmplitude * std::sin(angle)));
	}
	return buffer;
}

//! `frames` frames of a constant `value` in both channels.
std::vector<SampleFrame> makeConstant(f_cnt_t frames, double value)
{
	std::vector<SampleFrame> buffer(frames);
	for (auto& frame : buffer)
	{
		frame.setLeft(static_cast<sample_t>(value));
		frame.setRight(static_cast<sample_t>(value));
	}
	return buffer;
}

//! `frames` frames of +value, -value, +value, ... in both channels: power in the
//! Nyquist bin and nowhere else.
std::vector<SampleFrame> makeAlternating(f_cnt_t frames, double value)
{
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t frame = 0; frame < frames; ++frame)
	{
		const double signedValue = frame % 2 == 0 ? value : -value;
		buffer[frame].setLeft(static_cast<sample_t>(signedValue));
		buffer[frame].setRight(static_cast<sample_t>(signedValue));
	}
	return buffer;
}

//! `frames` frames of white noise, both channels drawn independently from the
//! same fixed sequence: mean power 1/3 per channel.
std::vector<SampleFrame> makeNoise(f_cnt_t frames)
{
	std::mt19937 generator(20261130u);
	std::uniform_real_distribution<double> distribution(-1.0, 1.0);

	std::vector<SampleFrame> buffer(frames);
	for (auto& frame : buffer)
	{
		frame.setLeft(static_cast<sample_t>(distribution(generator)));
		frame.setRight(static_cast<sample_t>(distribution(generator)));
	}
	return buffer;
}

// The frequency of bin `bin` at `sampleRate`: 47 stands for 1012.06 Hz at
// 44100 and every bin for exactly 1 Hz at 2048.
double binFrequency(int bin, double sampleRate)
{
	return static_cast<double>(bin) * sampleRate / 2048.0;
}

} // namespace


class BandEnergyTest : public QObject
{
	Q_OBJECT

private slots:
	// A 300 Hz sine of amplitude 0.5 in the left channel only: it powers its own
	// band and no other band, leaves the right channel at exactly 0.0, and the
	// mono mix is a quarter of the channel number. The band count, the edges and
	// the metadata come back as they were given.
	void a_sine_powers_the_band_holding_its_bins_and_no_other()
	{
		// sr 2048 makes bin k exactly k Hz, so the edges below are bin numbers.
		auto buffer = makeSine(4096, 2048.0, 300.0, 0.5, 0.0);
		const auto edges = std::vector<double>{0.0, 100.0, 200.0, 400.0, 600.0, 1024.0};
		const auto energies = lmms::bandEnergies(buffer.data(), 4096, 2048, edges);

		QVERIFY2(energies.has_value(), "300 Hz left-only tone: refused");
		QCOMPARE(static_cast<int>(energies->bands.size()), 5);
		QCOMPARE(energies->sampleRate, 2048);
		QCOMPARE(static_cast<qint64>(energies->frames), static_cast<qint64>(4096));
		QCOMPARE(static_cast<qint64>(energies->windows), static_cast<qint64>(3));
		for (std::size_t band = 0; band + 1 < edges.size(); ++band)
		{
			QCOMPARE(energies->bands[band].lowerHz, edges[band]);
			QCOMPARE(energies->bands[band].upperHz, edges[band + 1]);
		}

		// Amplitude 0.5 means A^2 / 2 = 0.125, all of it in the band
		// [200, 400), which holds bins 299, 300 and 301 - the tone's own bin and
		// the two the Hann window leaks into.
		checkValue(*energies, 2, sigLeft, 0.125, "300 Hz left-only tone");
		// Every other band of the left channel, and every mono band but its own,
		// holds no power of this tone.
		for (std::size_t band = 0; band < energies->bands.size(); ++band)
		{
			if (band != 2)
			{
				checkNoPower(*energies, band, sigLeft, "300 Hz left-only tone");
				checkNoPower(*energies, band, sigMono, "300 Hz left-only tone");
			}
			// The right channel carries nothing at all: empty by construction.
			checkExactlyZero(*energies, band, sigRight, "300 Hz left-only tone");
		}
		// The mix halves the amplitude, so it is a quarter of the power.
		checkValue(*energies, 2, sigMono, 0.03125, "300 Hz left-only tone");

		// The low-frequency view of the plan: the same answer for a 1012 Hz tone
		// at 44100, where the mud is not below 800 Hz. The tone sits on bin 47,
		// and bin 46 - the one the window leaks into - is at 990.5 Hz, still
		// above the 800 Hz edge, so all of its power is in the top band.
		const double toneHz = binFrequency(47, 44100.0);
		auto lowView = makeSine(87040, 44100.0, toneHz, 0.5, 0.5);
		const auto viewEdges = std::vector<double>{0.0, 60.0, 120.0, 200.0, 400.0, 800.0, 22050.0};
		const auto view = lmms::bandEnergies(lowView.data(), 87040, 44100, viewEdges);

		QVERIFY2(view.has_value(), "1012 Hz tone, low-frequency view: refused");
		QCOMPARE(static_cast<int>(view->bands.size()), 6);
		QCOMPARE(static_cast<qint64>(view->windows), static_cast<qint64>(84));
		for (std::size_t band = 0; band < 5; ++band)
		{
			checkNoPower(*view, band, sigMono, "1012 Hz tone, low-frequency view");
			checkNoPower(*view, band, sigLeft, "1012 Hz tone, low-frequency view");
			checkNoPower(*view, band, sigRight, "1012 Hz tone, low-frequency view");
		}
		checkValue(*view, 5, sigMono, 0.125, "1012 Hz tone, low-frequency view");
		checkValue(*view, 5, sigLeft, 0.125, "1012 Hz tone, low-frequency view");
		checkValue(*view, 5, sigRight, 0.125, "1012 Hz tone, low-frequency view");
	}

	// monoMeanPower is the power of the averaged samples, never the average of
	// the two channels' powers: dual mono equals the channel number, left-only is
	// a quarter of it, and anti-phase gives no mono power at all while both
	// channels keep their own value.
	void the_mono_mix_is_the_power_of_the_channel_average()
	{
		// One band over the whole spectrum, so the whole tone is always in it.
		const auto edges = std::vector<double>{0.0, 1024.0};

		// Dual mono: the mix is the signal itself.
		auto dualMono = makeSine(4096, 2048.0, 300.0, 0.5, 0.5);
		const auto monoCase = lmms::bandEnergies(dualMono.data(), 4096, 2048, edges);
		QVERIFY2(monoCase.has_value(), "dual mono: refused");
		checkValue(*monoCase, 0, sigMono, 0.125, "dual mono");
		checkValue(*monoCase, 0, sigLeft, 0.125, "dual mono");
		checkValue(*monoCase, 0, sigRight, 0.125, "dual mono");

		// Left only: the mix is half the amplitude, so a quarter of the power.
		auto leftOnly = makeSine(4096, 2048.0, 300.0, 0.5, 0.0);
		const auto leftCase = lmms::bandEnergies(leftOnly.data(), 4096, 2048, edges);
		QVERIFY2(leftCase.has_value(), "left only: refused");
		checkValue(*leftCase, 0, sigLeft, 0.125, "left only");
		checkValue(*leftCase, 0, sigMono, 0.03125, "left only");
		for (std::size_t band = 0; band < leftCase->bands.size(); ++band)
		{
			checkExactlyZero(*leftCase, band, sigRight, "left only");
		}

		// The case that tells the two apart: the same tone anti-phase in the
		// right channel. Averaging the two channels' powers would report 0.125;
		// averaging the samples reports no mono power at all, and both channels
		// still stand at their own value.
		auto antiPhase = makeSine(4096, 2048.0, 300.0, 0.5, -0.5);
		const auto phaseCase = lmms::bandEnergies(antiPhase.data(), 4096, 2048, edges);
		QVERIFY2(phaseCase.has_value(), "anti-phase: refused");
		checkValue(*phaseCase, 0, sigLeft, 0.125, "anti-phase");
		checkValue(*phaseCase, 0, sigRight, 0.125, "anti-phase");
		checkExactlyZero(*phaseCase, 0, sigMono, "anti-phase");
		// The average of the two channel powers would be four times too big here.
		QVERIFY2(powerOf(phaseCase->bands[0], sigMono) + 0.0625
				< powerOf(phaseCase->bands[0], sigLeft),
			"anti-phase: mono looks like the average of the channel powers");

		// Anti-phase in a wider band set too: no mono power in any band.
		const auto wideEdges = std::vector<double>{0.0, 100.0, 200.0, 400.0, 600.0, 1024.0};
		const auto wide = lmms::bandEnergies(antiPhase.data(), 4096, 2048, wideEdges);
		QVERIFY2(wide.has_value(), "anti-phase, five bands: refused");
		for (std::size_t band = 0; band < wide->bands.size(); ++band)
		{
			checkExactlyZero(*wide, band, sigMono, "anti-phase, five bands");
		}
		checkValue(*wide, 2, sigLeft, 0.125, "anti-phase, five bands");
		checkValue(*wide, 2, sigRight, 0.125, "anti-phase, five bands");
	}

	// Rule 7 to the letter: interior edges send a bin up, the last band keeps a
	// bin on its top edge, and bins outside the edge list are reported nowhere.
	void the_bin_to_band_rule_at_the_edges()
	{
		// A tone exactly on an interior edge: 200 Hz with an edge at 200, so bin
		// 200 goes up into [200, 400) and only the bin the Hann window leaks into
		// (bin 199) stays in [100, 200): 1/12 below, 5/12 above.
		auto onEdge = makeSine(4096, 2048.0, 200.0, 1.0, 1.0);
		const auto edgeSet = std::vector<double>{0.0, 100.0, 200.0, 400.0, 1024.0};
		const auto split = lmms::bandEnergies(onEdge.data(), 4096, 2048, edgeSet);
		QVERIFY2(split.has_value(), "200 Hz on an edge: refused");
		checkValue(*split, 1, sigLeft, 1.0 / 12.0, "200 Hz on an edge");
		checkValue(*split, 2, sigLeft, 5.0 / 12.0, "200 Hz on an edge");
		checkValue(*split, 1, sigMono, 1.0 / 12.0, "200 Hz on an edge");
		checkValue(*split, 1, sigRight, 1.0 / 12.0, "200 Hz on an edge");
		checkNoPower(*split, 0, sigLeft, "200 Hz on an edge");
		checkNoPower(*split, 3, sigLeft, "200 Hz on an edge");

		// A tone exactly between two bins: 200.5 Hz with an edge at 200.5, so the
		// window's leakage is symmetric about the edge and each band gets half.
		auto betweenBins = makeSine(4096, 2048.0, 200.5, 1.0, 1.0);
		const auto halfEdge = std::vector<double>{0.0, 200.5, 1024.0};
		const auto half = lmms::bandEnergies(betweenBins.data(), 4096, 2048, halfEdge);
		QVERIFY2(half.has_value(), "200.5 Hz between bins: refused");
		checkValue(*half, 0, sigLeft, 0.25, "200.5 Hz between bins");
		checkValue(*half, 1, sigLeft, 0.25, "200.5 Hz between bins");
		checkValue(*half, 0, sigMono, 0.25, "200.5 Hz between bins");
		checkValue(*half, 1, sigMono, 0.25, "200.5 Hz between bins");

		// DC: bin 0 counts once (c_0 = 1) and the window's own leakage lands in
		// bin 1, still inside the band holding bin 0.
		auto directCurrent = makeConstant(4096, 0.5);
		const auto directEdges = std::vector<double>{0.0, 100.0, 1024.0};
		const auto dc = lmms::bandEnergies(directCurrent.data(), 4096, 2048, directEdges);
		QVERIFY2(dc.has_value(), "DC 0.5: refused");
		checkValue(*dc, 0, sigLeft, 0.25, "DC 0.5");
		checkValue(*dc, 0, sigRight, 0.25, "DC 0.5");
		checkValue(*dc, 0, sigMono, 0.25, "DC 0.5");
		checkNoPower(*dc, 1, sigLeft, "DC 0.5");
		checkNoPower(*dc, 1, sigRight, "DC 0.5");
		checkNoPower(*dc, 1, sigMono, "DC 0.5");

		// The Nyquist bin: alternating +-1 puts everything in bin 1024 and the two
		// bins beside it. With a top edge at Nyquist that bin is kept, so the band
		// holds the whole 1.0; with the top edge at 1023 it is above the last edge
		// and unreported, and only bin 1023 - sitting exactly on that top edge -
		// is kept, which is a third of the power.
		auto nyquist = makeAlternating(4096, 1.0);
		const auto toNyquist = std::vector<double>{0.0, 100.0, 1024.0};
		const auto kept = lmms::bandEnergies(nyquist.data(), 4096, 2048, toNyquist);
		QVERIFY2(kept.has_value(), "alternating +-1 to Nyquist: refused");
		checkValue(*kept, 1, sigLeft, 1.0, "alternating +-1, top edge at Nyquist");
		checkValue(*kept, 1, sigMono, 1.0, "alternating +-1, top edge at Nyquist");
		checkNoPower(*kept, 0, sigLeft, "alternating +-1, top edge at Nyquist");

		const auto to1023 = std::vector<double>{0.0, 100.0, 1023.0};
		const auto dropped = lmms::bandEnergies(nyquist.data(), 4096, 2048, to1023);
		QVERIFY2(dropped.has_value(), "alternating +-1 to 1023: refused");
		checkValue(*dropped, 1, sigLeft, 1.0 / 3.0, "alternating +-1, top edge at 1023");
		checkValue(*dropped, 1, sigMono, 1.0 / 3.0, "alternating +-1, top edge at 1023");

		// A band narrower than one bin holds no bin at all: 1000 .. 1000.5 Hz at
		// 44100, where bin 46 is at 990.5 and bin 47 at 1012.06. Its neighbours
		// keep their bins.
		const double toneHz = binFrequency(47, 44100.0);
		auto tone = makeSine(87040, 44100.0, toneHz, 0.5, 0.5);
		const auto narrowEdges = std::vector<double>{0.0, 1000.0, 1000.5, 22050.0};
		const auto narrow = lmms::bandEnergies(tone.data(), 87040, 44100, narrowEdges);
		QVERIFY2(narrow.has_value(), "1000 .. 1000.5 Hz band: refused");
		checkExactlyZero(*narrow, 1, sigLeft, "1000 .. 1000.5 Hz band");
		checkExactlyZero(*narrow, 1, sigMono, "1000 .. 1000.5 Hz band");
		checkValue(*narrow, 0, sigLeft, 1.0 / 48.0, "1000 .. 1000.5 Hz band");
		checkValue(*narrow, 2, sigLeft, 5.0 / 48.0, "1000 .. 1000.5 Hz band");
		checkValue(*narrow, 0, sigMono, 1.0 / 48.0, "1000 .. 1000.5 Hz band");
		checkValue(*narrow, 2, sigMono, 5.0 / 48.0, "1000 .. 1000.5 Hz band");

		// Bins below the first edge and above the last edge are reported
		// nowhere: the same tone measured between 1000 and 10000 Hz loses bin 46
		// below the first edge, and measured below 1000 Hz loses bins 47 and 48
		// above the last one.
		const auto insideEdges = std::vector<double>{1000.0, 10000.0};
		const auto inside = lmms::bandEnergies(tone.data(), 87040, 44100, insideEdges);
		QVERIFY2(inside.has_value(), "1000 .. 10000 Hz only: refused");
		QCOMPARE(static_cast<int>(inside->bands.size()), 1);
		checkValue(*inside, 0, sigLeft, 5.0 / 48.0, "1000 .. 10000 Hz only");
		QVERIFY2(totalOf(*inside, sigLeft) < 0.125 - 1e-6,
			qPrintable("1000 .. 10000 Hz only: total " + number(totalOf(*inside, sigLeft))
				+ " must leave bin 46 unreported"));

		const auto belowEdges = std::vector<double>{0.0, 1000.0};
		const auto below = lmms::bandEnergies(tone.data(), 87040, 44100, belowEdges);
		QVERIFY2(below.has_value(), "below 1000 Hz only: refused");
		checkValue(*below, 0, sigLeft, 1.0 / 48.0, "below 1000 Hz only");
		QVERIFY2(totalOf(*below, sigLeft) < 0.125 - 1e-6,
			qPrintable("below 1000 Hz only: total " + number(totalOf(*below, sigLeft))
				+ " must leave bins 47 and 48 unreported"));
	}

	// A full 0 .. Nyquist edge set adds up to the signal's own mean power over
	// the analysed frames, for a sine and for noise, in all three fields; a
	// partial edge set adds up to strictly less.
	void the_bands_add_up_to_the_signal_power()
	{
		// A sine on bin 47 at 44100, 84 windows, dual mono.
		const double toneHz = binFrequency(47, 44100.0);
		auto tone = makeSine(87040, 44100.0, toneHz, 0.5, 0.5);
		const auto view = std::vector<double>{0.0, 60.0, 120.0, 200.0, 400.0, 800.0, 22050.0};
		const auto toneBands = lmms::bandEnergies(tone.data(), 87040, 44100, view);
		QVERIFY2(toneBands.has_value(), "tone, full edge set: refused");
		QCOMPARE(static_cast<qint64>(toneBands->windows), static_cast<qint64>(84));
		checkTotal(*toneBands, sigMono, meanPower(tone, sigMono), "tone, full edge set");
		checkTotal(*toneBands, sigLeft, meanPower(tone, sigLeft), "tone, full edge set");
		checkTotal(*toneBands, sigRight, meanPower(tone, sigRight), "tone, full edge set");
		checkTotal(*toneBands, sigMono, 0.125, "tone, full edge set against A^2 / 2");

		// The same tone over every band of the whole spectrum: still A^2 / 2, and
		// strictly more than the partial 1000 .. 10000 Hz edge set reports.
		const auto whole = std::vector<double>{0.0, 22050.0};
		const auto wholeTone = lmms::bandEnergies(tone.data(), 87040, 44100, whole);
		QVERIFY2(wholeTone.has_value(), "tone, one band: refused");
		checkTotal(*wholeTone, sigMono, 0.125, "tone, one band");
		const auto partialTone = lmms::bandEnergies(tone.data(), 87040, 44100,
			std::vector<double>{1000.0, 10000.0});
		QVERIFY2(partialTone.has_value(), "tone, partial edge set: refused");
		QVERIFY2(totalOf(*partialTone, sigLeft) < totalOf(*wholeTone, sigLeft),
			qPrintable("tone: partial edge set " + number(totalOf(*partialTone, sigLeft))
				+ " is not less than the full one " + number(totalOf(*wholeTone, sigLeft))));

		// White noise at 44100 over 8 equal bin-aligned bands: the bands add up to
		// the buffer's own mean power, in the mix and in both channels.
		auto noise = makeNoise(87040);
		auto eighthEdges = std::vector<double>{};
		for (int i = 0; i <= 8; ++i)
		{
			eighthEdges.push_back(static_cast<double>(i) * 22050.0 / 8.0);
		}
		const auto noiseBands = lmms::bandEnergies(noise.data(), 87040, 44100, eighthEdges);
		QVERIFY2(noiseBands.has_value(), "noise, full edge set: refused");
		checkTotal(*noiseBands, sigMono, meanPower(noise, sigMono), "noise, full edge set");
		checkTotal(*noiseBands, sigLeft, meanPower(noise, sigLeft), "noise, full edge set");
		checkTotal(*noiseBands, sigRight, meanPower(noise, sigRight), "noise, full edge set");

		// A partial edge set reports strictly less: 1000 .. 4000 Hz is 139 of the
		// 1025 bins, so a band of that width holds a fraction of the power - and
		// nothing else decides that fraction.
		const auto noisePartial = lmms::bandEnergies(noise.data(), 87040, 44100,
			std::vector<double>{1000.0, 4000.0});
		QVERIFY2(noisePartial.has_value(), "noise, partial edge set: refused");
		const double ownPower = meanPower(noise, sigLeft);
		const double bandPower = noisePartial->bands[0].leftMeanPower;
		QVERIFY2(bandPower > 0.08 * ownPower && bandPower < 0.20 * ownPower,
			qPrintable("noise 1000 .. 4000 Hz: " + number(bandPower) + " is not between 8 % and 20 % of "
				+ number(ownPower)));
		QVERIFY2(totalOf(*noisePartial, sigLeft) < totalOf(*noiseBands, sigLeft),
			qPrintable("noise: partial edge set " + number(totalOf(*noisePartial, sigLeft))
				+ " is not less than the full one " + number(totalOf(*noiseBands, sigLeft))));
	}

	// Power follows the number of bins: 8 equal-width bands of 128 bins each hold
	// about an eighth of the total, and a 256-bin band holds about four times what
	// a 64-bin band holds.
	void white_noise_power_follows_the_band_width()
	{
		auto noise = makeNoise(87040);

		// Edges every 2756.25 Hz are edges every 128 bins at 44100.
		auto edges = std::vector<double>{};
		for (int i = 0; i <= 8; ++i)
		{
			edges.push_back(static_cast<double>(i) * 2756.25);
		}
		const auto bands = lmms::bandEnergies(noise.data(), 87040, 44100, edges);
		QVERIFY2(bands.has_value(), "noise, 8 equal bands: refused");
		QCOMPARE(static_cast<int>(bands->bands.size()), 8);
		const double total = totalOf(*bands, sigLeft);
		const double eighth = total / 8.0;
		for (std::size_t band = 0; band < bands->bands.size(); ++band)
		{
			const double value = bands->bands[band].leftMeanPower;
			QVERIFY2(std::fabs(value - eighth) <= 0.25 * eighth,
				qPrintable(where(*bands, band, sigLeft) + " is " + number(value)
					+ ", want within 25 % of " + number(eighth)));
		}
		// The eight bands together are the buffer's own mean power.
		QVERIFY2(std::fabs(total - meanPower(noise, sigLeft)) <= 0.01 * meanPower(noise, sigLeft),
			qPrintable("8 equal bands add up to " + number(total) + ", want the buffer's mean power "
				+ number(meanPower(noise, sigLeft))));

		// 64 bins against 256 bins: the wider band holds between 3 and 4+ times
		// the narrower one, because it simply holds four times as many bins.
		const auto widths = lmms::bandEnergies(noise.data(), 87040, 44100,
			std::vector<double>{0.0, 1378.125, 6890.625, 22050.0});
		QVERIFY2(widths.has_value(), "noise, 64 bins against 256: refused");
		const double narrow64 = widths->bands[0].leftMeanPower;
		const double wide256 = widths->bands[1].leftMeanPower;
		QVERIFY2(narrow64 > 0.0, "noise, 64 bins against 256: the 64-bin band is empty");
		const double ratio = wide256 / narrow64;
		QVERIFY2(ratio > 3.0 && ratio < 5.0,
			qPrintable("256 bins / 64 bins = " + number(ratio) + ", want between 3 and 5"));
	}

	// Nothing to measure, and requests that are refused outright.
	void silence_short_buffers_and_refused_requests()
	{
		const auto edges = std::vector<double>{0.0, 100.0, 1000.0, 22050.0};

		// Digital silence: exactly 0.0 in every band of every signal, with the
		// window count of a real measurement.
		auto silence = std::vector<SampleFrame>(87040);
		const auto quiet = lmms::bandEnergies(silence.data(), 87040, 44100, edges);
		QVERIFY2(quiet.has_value(), "silence: refused");
		QCOMPARE(static_cast<qint64>(quiet->windows), static_cast<qint64>(84));
		QCOMPARE(static_cast<qint64>(quiet->frames), static_cast<qint64>(87040));
		QCOMPARE(quiet->sampleRate, 44100);
		for (std::size_t band = 0; band < quiet->bands.size(); ++band)
		{
			checkExactlyZero(*quiet, band, sigMono, "silence");
			checkExactlyZero(*quiet, band, sigLeft, "silence");
			checkExactlyZero(*quiet, band, sigRight, "silence");
		}

		// The window boundaries: a buffer shorter than one window is not refused,
		// it just measures nothing.
		const auto lengths = std::vector<f_cnt_t>{2047, 2048, 3071, 3072, 4096};
		const auto windowCounts = std::vector<f_cnt_t>{0, 1, 1, 2, 3};
		auto shortBuffer = makeSine(4096, 44100.0, binFrequency(47, 44100.0), 0.5, 0.5);
		for (std::size_t i = 0; i < lengths.size(); ++i)
		{
			const auto measured = lmms::bandEnergies(shortBuffer.data(), lengths[i], 44100, edges);
			QVERIFY2(measured.has_value(), "short buffer: refused");
			QCOMPARE(static_cast<qint64>(measured->windows), static_cast<qint64>(windowCounts[i]));
			QCOMPARE(static_cast<qint64>(measured->frames), static_cast<qint64>(lengths[i]));
			QCOMPARE(static_cast<int>(measured->bands.size()), 3);
			if (windowCounts[i] == 0)
			{
				for (std::size_t band = 0; band < measured->bands.size(); ++band)
				{
					checkExactlyZero(*measured, band, sigMono, "2047 frames");
					checkExactlyZero(*measured, band, sigLeft, "2047 frames");
					checkExactlyZero(*measured, band, sigRight, "2047 frames");
				}
			}
			else
			{
				QVERIFY2(measured->bands[1].leftMeanPower > 0.0,
					"buffer with a window measures no left power");
			}
		}
		// 0 frames is geometry too: measured, not refused.
		const auto none = lmms::bandEnergies(shortBuffer.data(), 0, 44100, edges);
		QVERIFY2(none.has_value(), "0 frames: refused");
		QCOMPARE(static_cast<qint64>(none->windows), static_cast<qint64>(0));

		// Every refused request of rule 1 gives nothing back at all - not an empty
		// result with empty bands.
		const auto refused = std::vector<std::pair<QString, std::vector<double>>>{
			{"no edges", std::vector<double>{}},
			{"one edge", std::vector<double>{440.0}},
			{"two equal edges", std::vector<double>{440.0, 440.0}},
			{"decreasing edges", std::vector<double>{0.0, 1000.0, 500.0, 22050.0}},
			{"NaN edge", std::vector<double>{0.0, std::numeric_limits<double>::quiet_NaN(), 22050.0}},
			{"infinite edge", std::vector<double>{0.0, 1000.0, std::numeric_limits<double>::infinity()}},
			{"negative infinite edge", std::vector<double>{std::numeric_limits<double>::lowest() * 2.0, 22050.0}},
			{"negative first edge", std::vector<double>{-1.0, 1000.0, 22050.0}},
			{"negative second edge", std::vector<double>{0.0, -100.0, 22050.0}},
			{"top edge above Nyquist", std::vector<double>{0.0, 1000.0, 22050.1}},
			{"top edge far above Nyquist", std::vector<double>{0.0, 100000.0}},
			{"edges equal to each other at the end", std::vector<double>{0.0, 22050.0, 22050.0}},
		};
		for (const auto& [what, badEdges] : refused)
		{
			const auto answer = lmms::bandEnergies(silence.data(), 87040, 44100, badEdges);
			QVERIFY2(!answer.has_value(), qPrintable(what + ": answered instead of refusing"));
		}
		// A sample rate at or below 0, and a null buffer, are refused as well.
		QVERIFY2(!lmms::bandEnergies(silence.data(), 87040, 0, edges).has_value(),
			"sample rate 0: answered instead of refusing");
		QVERIFY2(!lmms::bandEnergies(silence.data(), 87040, -44100, edges).has_value(),
			"sample rate -44100: answered instead of refusing");
		QVERIFY2(!lmms::bandEnergies(nullptr, 87040, 44100, edges).has_value(),
			"null buffer: answered instead of refusing");
		QVERIFY2(!lmms::bandEnergies(nullptr, 0, 44100, edges).has_value(),
			"null buffer, 0 frames: answered instead of refusing");

		// Exactly Nyquist as the top edge is not refused, and the bin sitting on it
		// is kept.
		const auto atNyquist = lmms::bandEnergies(silence.data(), 87040, 44100,
			std::vector<double>{0.0, 22050.0});
		QVERIFY2(atNyquist.has_value(), "top edge exactly at Nyquist: refused");
		QCOMPARE(static_cast<int>(atNyquist->bands.size()), 1);
		// An odd sample rate: Nyquist is 22050.5, and 22050.5 is allowed.
		QVERIFY2(lmms::bandEnergies(silence.data(), 87040, 44101,
			std::vector<double>{0.0, 22050.5}).has_value(), "top edge at Nyquist of 44101: refused");

		// A sample that is not finite counts as 0.0: a buffer of nothing but NaN
		// and infinities measures exactly 0.0 and no band comes back NaN.
		auto garbage = std::vector<SampleFrame>(87040);
		for (auto& frame : garbage)
		{
			frame.setLeft(std::numeric_limits<sample_t>::quiet_NaN());
			frame.setRight(std::numeric_limits<sample_t>::infinity());
		}
		const auto nanCase = lmms::bandEnergies(garbage.data(), 87040, 44100, edges);
		QVERIFY2(nanCase.has_value(), "all-non-finite buffer: refused");
		QCOMPARE(static_cast<qint64>(nanCase->windows), static_cast<qint64>(84));
		for (std::size_t band = 0; band < nanCase->bands.size(); ++band)
		{
			checkExactlyZero(*nanCase, band, sigMono, "all-non-finite buffer");
			checkExactlyZero(*nanCase, band, sigLeft, "all-non-finite buffer");
			checkExactlyZero(*nanCase, band, sigRight, "all-non-finite buffer");
		}

		// A non-finite sample inside a real signal does not poison the answer
		// either: every field stays finite.
		auto noisyTone = makeSine(87040, 44100.0, binFrequency(47, 44100.0), 0.5, 0.5);
		for (f_cnt_t frame = 0; frame < 87040; frame += 1000)
		{
			noisyTone[frame].setLeft(std::numeric_limits<sample_t>::quiet_NaN());
			noisyTone[frame + 1].setRight(-std::numeric_limits<sample_t>::infinity());
		}
		const auto spoiled = lmms::bandEnergies(noisyTone.data(), 87040, 44100,
			std::vector<double>{0.0, 22050.0});
		QVERIFY2(spoiled.has_value(), "tone with non-finite samples: refused");
		for (const auto& band : spoiled->bands)
		{
			QVERIFY2(std::isfinite(band.monoMeanPower) && std::isfinite(band.leftMeanPower)
					&& std::isfinite(band.rightMeanPower),
				qPrintable("tone with non-finite samples: " + number(band.monoMeanPower) + ", "
					+ number(band.leftMeanPower) + ", " + number(band.rightMeanPower)));
		}

		// The buffer is only read.
		auto pristine = makeSine(87040, 44100.0, binFrequency(47, 44100.0), 0.5, -0.5);
		const auto untouched = pristine;
		const auto first = lmms::bandEnergies(pristine.data(), 87040, 44100, edges);
		QVERIFY2(first.has_value(), "tone: refused");
		QCOMPARE(static_cast<int>(pristine.size()), 87040);
		for (std::size_t frame = 0; frame < pristine.size(); ++frame)
		{
			if (pristine[frame].left() != untouched[frame].left()
				|| pristine[frame].right() != untouched[frame].right())
			{
				QFAIL(qPrintable("buffer frame " + QString::number(frame) + " was modified"));
			}
		}

		// No state survives a call: the same buffer measured twice gives the same
		// numbers exactly.
		const auto second = lmms::bandEnergies(pristine.data(), 87040, 44100, edges);
		QVERIFY2(second.has_value(), "tone, second call: refused");
		QCOMPARE(static_cast<qint64>(second->bands.size()), static_cast<qint64>(first->bands.size()));
		for (std::size_t band = 0; band < first->bands.size(); ++band)
		{
			QCOMPARE(first->bands[band].monoMeanPower, second->bands[band].monoMeanPower);
			QCOMPARE(first->bands[band].leftMeanPower, second->bands[band].leftMeanPower);
			QCOMPARE(first->bands[band].rightMeanPower, second->bands[band].rightMeanPower);
		}
		// And a loud measurement followed by silence still reports silence.
		const auto afterLoud = lmms::bandEnergies(silence.data(), 87040, 44100, edges);
		QVERIFY2(afterLoud.has_value(), "silence after a loud buffer: refused");
		for (std::size_t band = 0; band < afterLoud->bands.size(); ++band)
		{
			checkExactlyZero(*afterLoud, band, sigMono, "silence after a loud buffer");
			checkExactlyZero(*afterLoud, band, sigLeft, "silence after a loud buffer");
			checkExactlyZero(*afterLoud, band, sigRight, "silence after a loud buffer");
		}
	}
};

QTEST_GUILESS_MAIN(BandEnergyTest)

#include "BandEnergyTest.moc"
