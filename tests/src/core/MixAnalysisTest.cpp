/*
 * MixAnalysisTest.cpp - unit tests for lmms::mixTrackMetrics(),
 *                       lmms::maskingPairs() and their JSON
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
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

#include "LmmsTypes.h"
#include "MixAnalysis.h"
#include "SampleFrame.h"

namespace {

using lmms::f_cnt_t;
using lmms::MixBandMetrics;
using lmms::MixTrackMetrics;
using lmms::sample_t;
using lmms::SampleFrame;

// The fixture length of the task file: 0.5 s at 44100.
constexpr f_cnt_t halfSecond = 22050;

const char* const bandLabels[10] = {
	"20-50", "50-100", "100-200", "200-400", "400-800",
	"800-1600", "1600-3200", "3200-6400", "6400-12800", "12800-20000"
};

// The published rounding: a value to 2 decimals, a share to 3.
double round2(double value)
{
	return qRound64(value * 100.0) / 100.0;
}

double round3(double value)
{
	return qRound64(value * 1000.0) / 1000.0;
}

QString shown(double value)
{
	return QString::number(value, 'e', 6);
}

void checkRounded(double actual, double expected, const QString& what)
{
	QVERIFY2(round2(actual) == expected,
		qPrintable(what + " is " + shown(actual) + ", rounds to " + shown(round2(actual))
			+ ", want " + shown(expected)));
}

void checkNear(double actual, double expected, double tolerance, const QString& what)
{
	QVERIFY2(std::fabs(actual - expected) <= tolerance,
		qPrintable(what + " is " + shown(actual) + ", want " + shown(expected)));
}

const MixBandMetrics* bandOf(const MixTrackMetrics& metrics, const QString& label)
{
	for (const auto& band : metrics.bands)
	{
		if (band.label == label)
		{
			return &band;
		}
	}
	return nullptr;
}

void checkBandLabels(const MixTrackMetrics& metrics, const QString& what)
{
	QVERIFY2(metrics.bands.size() == 10, qPrintable(what + ": "
		+ QString::number(static_cast<qint64>(metrics.bands.size())) + " bands, want 10"));
	for (std::size_t band = 0; band < metrics.bands.size() && band < 10; ++band)
	{
		QVERIFY2(metrics.bands[band].label == QLatin1String(bandLabels[band]),
			qPrintable(what + ": band " + QString::number(band) + " is labelled \""
				+ metrics.bands[band].label + "\", want \""
				+ QLatin1String(bandLabels[band]) + "\""));
	}
}

void checkEmptyBand(const MixBandMetrics& band, const QString& what)
{
	QVERIFY2(band.power == 0.0, qPrintable(what + " " + band.label + " power is "
		+ shown(band.power) + ", want exactly 0"));
	QVERIFY2(!band.db.has_value(), qPrintable(what + " " + band.label + ": db is not empty"));
	QVERIFY2(band.share == 0.0, qPrintable(what + " " + band.label + " share is "
		+ shown(band.share) + ", want 0"));
}

//! `frames` frames of `amplitude * sin(2 * pi * hz * frame / 44100)` in both
//! channels, in phase.
std::vector<SampleFrame> tone(f_cnt_t frames, double hz, double amplitude)
{
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t frame = 0; frame < frames; ++frame)
	{
		const double value = amplitude * std::sin(2.0 * std::numbers::pi * hz
			* static_cast<double>(frame) / 44100.0);
		buffer[frame].setLeft(static_cast<sample_t>(value));
		buffer[frame].setRight(static_cast<sample_t>(value));
	}
	return buffer;
}

//! A tone of `leftHz` in the left and a tone of `rightHz` in the right channel.
std::vector<SampleFrame> twoTones(f_cnt_t frames, double leftHz, double leftAmplitude,
	double rightHz, double rightAmplitude)
{
	std::vector<SampleFrame> buffer(frames);
	for (f_cnt_t frame = 0; frame < frames; ++frame)
	{
		const double angle = 2.0 * std::numbers::pi * static_cast<double>(frame) / 44100.0;
		buffer[frame].setLeft(static_cast<sample_t>(leftAmplitude * std::sin(leftHz * angle)));
		buffer[frame].setRight(static_cast<sample_t>(rightAmplitude * std::sin(rightHz * angle)));
	}
	return buffer;
}

//! `frames` frames of the constant frame (`left`, `right`).
std::vector<SampleFrame> constant(f_cnt_t frames, double left, double right)
{
	std::vector<SampleFrame> buffer(frames);
	for (auto& frame : buffer)
	{
		frame.setLeft(static_cast<sample_t>(left));
		frame.setRight(static_cast<sample_t>(right));
	}
	return buffer;
}

MixBandMetrics handBand(const QString& label, double dbValue, double shareValue)
{
	MixBandMetrics band;
	band.label = label;
	band.power = std::pow(10.0, dbValue / 10.0);
	band.db = dbValue;
	band.share = shareValue;
	return band;
}

MixTrackMetrics handTrack(const std::vector<MixBandMetrics>& bands)
{
	MixTrackMetrics metrics;
	metrics.bands = bands;
	return metrics;
}

} // namespace


class MixAnalysisTest : public QObject
{
	Q_OBJECT

private slots:
	// The reference fixture: 22050 frames of a 150 Hz tone at amplitude 0.5 in
	// both channels.
	void the_150_hz_fixture_reads_out_as_verified()
	{
		auto buffer = tone(halfSecond, 150.0, 0.5);
		const auto metrics = lmms::mixTrackMetrics(buffer.data(), halfSecond, 44100);
		QVERIFY2(metrics.has_value(), "150 Hz tone: refused");

		checkRounded(*metrics->peakDbFs, -6.02, "150 Hz peakDbFs");
		checkRounded(*metrics->rmsDbFs, -9.03, "150 Hz rmsDbFs");
		QCOMPARE(static_cast<qint64>(metrics->clippedSamples), static_cast<qint64>(0));
		QVERIFY2(metrics->integratedLufs.has_value(), "150 Hz integratedLufs: empty");
		checkRounded(*metrics->integratedLufs, -7.21, "150 Hz integratedLufs");

		checkBandLabels(*metrics, "150 Hz tone");
		const auto* own = bandOf(*metrics, "100-200");
		QVERIFY2(own != nullptr, "150 Hz tone: no 100-200 band");
		QVERIFY2(own->db.has_value(), "150 Hz 100-200: empty db");
		checkRounded(*own->db, -9.03, "150 Hz 100-200 db");
		checkNear(own->power, 0.125, 1e-4, "150 Hz 100-200 power");
		QVERIFY2(own->share > 0.95, qPrintable("150 Hz 100-200 share " + shown(own->share)
			+ ", want above 0.95"));
		QCOMPARE(round3(own->share), 1.0);
		const auto* next = bandOf(*metrics, "200-400");
		QVERIFY2(next != nullptr, "150 Hz tone: no 200-400 band");
		QVERIFY2(next->share < 0.05, qPrintable("150 Hz 200-400 share " + shown(next->share)
			+ ", want below 0.05"));
		// Every other band is leakage only: nowhere near the rule's floor.
		for (const auto& band : metrics->bands)
		{
			if (band.label == QLatin1String("100-200"))
			{
				continue;
			}
			QVERIFY2(band.share < 0.001, qPrintable("150 Hz " + band.label + " share "
				+ shown(band.share) + ", want leakage"));
		}

		// No state survives a call, and the buffer is only read.
		const auto again = lmms::mixTrackMetrics(buffer.data(), halfSecond, 44100);
		QVERIFY2(again.has_value(), "150 Hz tone, second call: refused");
		QVERIFY2(lmms::mixTrackJson("Lead", *metrics) == lmms::mixTrackJson("Lead", *again),
			"two calls on the same buffer give different JSON");
	}

	// A buffer that clips and a buffer whose two channels sit at 1.0 and -1.0:
	// both are measured, not refused.
	void clipping_buffers_are_measured()
	{
		auto loud = tone(halfSecond, 150.0, 1.2);
		const auto clipped = lmms::mixTrackMetrics(loud.data(), halfSecond, 44100);
		QVERIFY2(clipped.has_value(), "1.2 amplitude tone: refused");
		QVERIFY2(clipped->clippedSamples > 0, "1.2 amplitude tone: no clipped samples");
		QCOMPARE(static_cast<qint64>(clipped->clippedSamples), static_cast<qint64>(16200));
		checkRounded(*clipped->peakDbFs, 1.58, "1.2 amplitude peakDbFs");
		checkRounded(*clipped->rmsDbFs, -1.43, "1.2 amplitude rmsDbFs");
		const auto loudJson = QString::fromUtf8(lmms::mixTrackJson("Loud", *clipped));
		QVERIFY2(loudJson.contains("\"clippedSamples\":16200"), qPrintable("1.2 JSON: " + loudJson));
		QVERIFY2(loudJson.contains("\"clips\":true"), qPrintable("1.2 JSON: " + loudJson));

		// (1.0, -1.0): every sample of both channels clips, the mono mix is
		// silence, and the two dB values are exactly 0 - not null.
		auto flipped = constant(halfSecond, 1.0, -1.0);
		const auto antiPhase = lmms::mixTrackMetrics(flipped.data(), halfSecond, 44100);
		QVERIFY2(antiPhase.has_value(), "(1.0, -1.0): refused");
		QCOMPARE(static_cast<qint64>(antiPhase->clippedSamples), static_cast<qint64>(2 * halfSecond));
		QVERIFY2(antiPhase->peakDbFs.has_value(), "(1.0, -1.0): peakDbFs is null");
		QVERIFY2(antiPhase->rmsDbFs.has_value(), "(1.0, -1.0): rmsDbFs is null");
		QVERIFY2(std::fabs(*antiPhase->peakDbFs) < 1e-9,
			qPrintable("(1.0, -1.0) peakDbFs is " + shown(*antiPhase->peakDbFs) + ", want 0"));
		QVERIFY2(std::fabs(*antiPhase->rmsDbFs) < 1e-9,
			qPrintable("(1.0, -1.0) rmsDbFs is " + shown(*antiPhase->rmsDbFs) + ", want 0"));
		QVERIFY2(antiPhase->integratedLufs.has_value(), "(1.0, -1.0): integratedLufs is null");
		checkRounded(*antiPhase->integratedLufs, -23.26, "(1.0, -1.0) integratedLufs");
		checkBandLabels(*antiPhase, "(1.0, -1.0)");
		for (const auto& band : antiPhase->bands)
		{
			checkEmptyBand(band, "(1.0, -1.0)");
		}
	}

	// Two channels of different level: the peak is the louder channel's, and the
	// rms level is one mono level - not the mean of the two channels' dB values
	// and not the mean of their rms values.
	void two_channels_of_different_level()
	{
		auto buffer = constant(halfSecond, 0.3, 0.9);
		const auto metrics = lmms::mixTrackMetrics(buffer.data(), halfSecond, 44100);
		QVERIFY2(metrics.has_value(), "(0.3, 0.9): refused");
		checkRounded(*metrics->peakDbFs, -0.92, "(0.3, 0.9) peakDbFs");
		checkRounded(*metrics->rmsDbFs, -3.47, "(0.3, 0.9) rmsDbFs");
		QCOMPARE(static_cast<qint64>(metrics->clippedSamples), static_cast<qint64>(0));
	}

	// One tone per channel: the mono mix holds each at half amplitude, so each
	// band is a quarter of the dual-mono number and the two share the spectrum.
	void one_tone_per_channel_splits_the_mono_mix()
	{
		auto buffer = twoTones(halfSecond, 150.0, 0.5, 440.0, 0.5);
		const auto metrics = lmms::mixTrackMetrics(buffer.data(), halfSecond, 44100);
		QVERIFY2(metrics.has_value(), "150 Hz left against 440 Hz right: refused");
		checkRounded(*metrics->peakDbFs, -6.02, "150/440 peakDbFs");
		checkRounded(*metrics->rmsDbFs, -9.03, "150/440 rmsDbFs");

		for (const QString& label : {QStringLiteral("100-200"), QStringLiteral("400-800")})
		{
			const auto* own = bandOf(*metrics, label);
			QVERIFY2(own != nullptr, qPrintable("150/440: no " + label + " band"));
			checkNear(own->power, 0.03125, 1e-4, "150/440 " + label + " power");
			QVERIFY2(own->db.has_value(), qPrintable("150/440 " + label + ": empty db"));
			checkRounded(*own->db, -15.05, "150/440 " + label + " db");
			QCOMPARE(round3(own->share), 0.5);
		}
		double elsewhere = 0.0;
		for (const auto& band : metrics->bands)
		{
			if (band.label != QLatin1String("100-200") && band.label != QLatin1String("400-800"))
			{
				elsewhere += band.share;
			}
		}
		QVERIFY2(elsewhere < 0.01, qPrintable("150/440: the other eight bands hold a share of "
			+ shown(elsewhere) + ", want below 0.01"));
	}

	// Silence, a buffer shorter than one analysis window and a single frame are
	// all measured.
	void silence_and_short_buffers_are_measured()
	{
		auto quiet = std::vector<SampleFrame>(halfSecond);
		const auto silent = lmms::mixTrackMetrics(quiet.data(), halfSecond, 44100);
		QVERIFY2(silent.has_value(), "silence: refused");
		QVERIFY2(!silent->peakDbFs.has_value(), "silence: peakDbFs is not empty");
		QVERIFY2(!silent->rmsDbFs.has_value(), "silence: rmsDbFs is not empty");
		QVERIFY2(!silent->integratedLufs.has_value(), "silence: integratedLufs is not empty");
		QCOMPARE(static_cast<qint64>(silent->clippedSamples), static_cast<qint64>(0));
		checkBandLabels(*silent, "silence");
		for (const auto& band : silent->bands)
		{
			checkEmptyBand(band, "silence");
		}

		// 1000 frames: too short for a gating block and for an analysis window,
		// so no LUFS and no bands - but the levels are still measured.
		auto shortTone = tone(1000, 150.0, 0.5);
		const auto brief = lmms::mixTrackMetrics(shortTone.data(), 1000, 44100);
		QVERIFY2(brief.has_value(), "1000 frames: refused");
		checkRounded(*brief->peakDbFs, -6.02, "1000 frames peakDbFs");
		checkRounded(*brief->rmsDbFs, -8.94, "1000 frames rmsDbFs");
		QVERIFY2(!brief->integratedLufs.has_value(), "1000 frames: integratedLufs is not empty");
		checkBandLabels(*brief, "1000 frames");
		for (const auto& band : brief->bands)
		{
			checkEmptyBand(band, "1000 frames");
		}

		// One frame is a length like any other.
		auto single = tone(1, 150.0, 0.5);
		const auto one = lmms::mixTrackMetrics(single.data(), 1, 44100);
		QVERIFY2(one.has_value(), "1 frame: refused");
		checkBandLabels(*one, "1 frame");
	}

	// Only the three refusals of the spec refuse; 48000 Hz is measured.
	void only_a_null_buffer_zero_frames_and_another_rate_are_refused()
	{
		auto buffer = tone(halfSecond, 150.0, 0.5);
		QVERIFY2(!lmms::mixTrackMetrics(nullptr, halfSecond, 44100).has_value(),
			"null buffer: answered instead of refusing");
		QVERIFY2(!lmms::mixTrackMetrics(buffer.data(), 0, 44100).has_value(),
			"0 frames: answered instead of refusing");
		QVERIFY2(!lmms::mixTrackMetrics(buffer.data(), halfSecond, 22050).has_value(),
			"22050 Hz: answered instead of refusing");
		QVERIFY2(!lmms::mixTrackMetrics(buffer.data(), halfSecond, 0).has_value(),
			"0 Hz: answered instead of refusing");

		auto at48 = std::vector<SampleFrame>(24000);
		for (f_cnt_t frame = 0; frame < 24000; ++frame)
		{
			const double value = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0
				* static_cast<double>(frame) / 48000.0);
			at48[frame].setLeft(static_cast<sample_t>(value));
			at48[frame].setRight(static_cast<sample_t>(value));
		}
		const auto wide = lmms::mixTrackMetrics(at48.data(), 24000, 48000);
		QVERIFY2(wide.has_value(), "48000 Hz: refused");
		QVERIFY2(wide->integratedLufs.has_value(), "48000 Hz: integratedLufs is empty");
		checkBandLabels(*wide, "48000 Hz");
		const auto* own = bandOf(*wide, "800-1600");
		QVERIFY2(own != nullptr, "48000 Hz: no 800-1600 band");
		QVERIFY2(own->share > 0.95,
			qPrintable("48000 Hz 800-1600 share " + shown(own->share) + ", want above 0.95"));
	}

	// The masking rule on real fixtures: two neighbouring bass tones mask each
	// other, a bass tone and a top-end tone do not.
	void masking_pairs_on_the_fixtures()
	{
		auto bass = tone(halfSecond, 150.0, 0.5);
		auto bass2 = tone(halfSecond, 160.0, 0.35);
		auto high = tone(halfSecond, 3000.0, 0.5);

		const auto first = lmms::mixTrackMetrics(bass.data(), halfSecond, 44100);
		const auto second = lmms::mixTrackMetrics(bass2.data(), halfSecond, 44100);
		const auto third = lmms::mixTrackMetrics(high.data(), halfSecond, 44100);
		QVERIFY2(first.has_value() && second.has_value() && third.has_value(),
			"masking fixtures: refused");

		const auto muddy = lmms::maskingPairs({{"bass", *first}, {"bass 2", *second}});
		QCOMPARE(static_cast<int>(muddy.size()), 1);
		QCOMPARE(muddy[0].a, QStringLiteral("bass"));
		QCOMPARE(muddy[0].b, QStringLiteral("bass 2"));
		QCOMPARE(muddy[0].bands, QStringList{QStringLiteral("100-200")});

		const auto apart = lmms::maskingPairs({{"bass", *first}, {"high", *third}});
		QCOMPARE(static_cast<int>(apart.size()), 0);
		QCOMPARE(static_cast<int>(lmms::maskingPairs({{"solo", *first}}).size()), 0);
		QCOMPARE(static_cast<int>(lmms::maskingPairs({}).size()), 0);

		// The 3000 Hz fixture names only its own band.
		const auto* top = bandOf(*third, "1600-3200");
		QVERIFY2(top != nullptr, "3000 Hz: no 1600-3200 band");
		QCOMPARE(round3(top->share), 1.0);
		checkRounded(*top->db, -9.03, "3000 Hz 1600-3200 db");

		// One entry per pair, in i-then-j order, with the names as given.
		const auto many = lmms::maskingPairs({{"", *first}, {"bass 2", *second},
			{"", *second}, {"bass", *first}});
		QStringList order;
		for (const auto& pair : many)
		{
			order << pair.a + "|" + pair.b;
		}
		const QStringList wanted = {"|bass 2", "|", "|bass", "bass 2|", "bass 2|bass", "|bass"};
		QCOMPARE(order, wanted);
	}

	// The three thresholds of the rule, and the band-by-index comparison, on
	// hand-built metrics.
	void the_masking_rule_thresholds()
	{
		// Both at the threshold itself, and 6.0 dB apart: still a pair, the
		// thresholds compare inclusively.
		const auto at = handTrack({handBand("20-50", -10.0, 0.2), handBand("50-100", -60.0, 0.5)});
		const auto alsoAt = handTrack({handBand("20-50", -16.0, 0.2),
			handBand("50-100", -60.0, 0.5)});
		const auto inclusive = lmms::maskingPairs({{"a", at}, {"b", alsoAt}});
		QCOMPARE(static_cast<int>(inclusive.size()), 1);
		QCOMPARE(inclusive[0].bands, (QStringList{"20-50", "50-100"}));

		// 6.01 dB apart, a share of 0.199, a db of -60.01, and an empty db: none
		// of those qualifies.
		const auto widerGap = handTrack({handBand("20-50", -16.01, 0.2)});
		QCOMPARE(static_cast<int>(lmms::maskingPairs({{"a", at}, {"b", widerGap}}).size()), 0);
		const auto quietShare = handTrack({handBand("20-50", -10.0, 0.199)});
		QCOMPARE(static_cast<int>(lmms::maskingPairs({{"a", at}, {"b", quietShare}}).size()), 0);
		const auto quietDb = handTrack({handBand("20-50", -16.0, 0.2),
			handBand("50-100", -60.01, 0.5)});
		const auto halfQuiet = lmms::maskingPairs({{"a", at}, {"b", quietDb}});
		QCOMPARE(static_cast<int>(halfQuiet.size()), 1);
		QCOMPARE(halfQuiet[0].bands, QStringList{QStringLiteral("20-50")});
		const auto noDb = handTrack({MixBandMetrics{}});
		QCOMPARE(static_cast<int>(lmms::maskingPairs({{"a", at}, {"b", noDb}}).size()), 0);

		// Bands are compared by index, and the label of track i is reported; the
		// shorter list decides how far the comparison goes.
		const auto shortTrack = handTrack({handBand("own label", -10.0, 0.5)});
		const auto longTrack = handTrack({handBand("other label", -10.0, 0.5),
			handBand("20-50", -10.0, 0.5)});
		const auto byIndex = lmms::maskingPairs({{"i", shortTrack}, {"j", longTrack}});
		QCOMPARE(static_cast<int>(byIndex.size()), 1);
		QCOMPARE(byIndex[0].bands, QStringList{QStringLiteral("own label")});
	}

	// The JSON: exact keys, exact rounding, one line, deterministic bytes.
	void the_json()
	{
		const MixTrackMetrics emptyMetrics;
		QCOMPARE(lmms::mixTrackJson(QString(), emptyMetrics),
			QByteArray("{\"bands\":[],\"clippedSamples\":0,\"clips\":false,\"lufs\":null,"
				"\"name\":\"\",\"peakDbFs\":null,\"rmsDbFs\":null}"));
		QCOMPARE(lmms::maskingPairsJson({}), QByteArray("[]"));

		auto bass = tone(halfSecond, 150.0, 0.5);
		auto same = tone(halfSecond, 150.0, 0.5);
		const auto first = lmms::mixTrackMetrics(bass.data(), halfSecond, 44100);
		const auto second = lmms::mixTrackMetrics(same.data(), halfSecond, 44100);
		QVERIFY2(first.has_value() && second.has_value(), "JSON fixtures: refused");
		const QString json = QString::fromUtf8(lmms::mixTrackJson("Lead", *first));
		QVERIFY2(lmms::mixTrackJson("Lead", *first) == lmms::mixTrackJson("Lead", *second),
			"two equal buffers give different JSON bytes");
		QVERIFY2(!json.contains('\n'), qPrintable("track JSON is not one line: " + json));
		QVERIFY2(json.contains("\"lufs\":-7.21,\"name\":\"Lead\",\"peakDbFs\":-6.02,"
			"\"rmsDbFs\":-9.03"), qPrintable("track JSON: " + json));
		QVERIFY2(json.contains("{\"db\":-9.03,\"hz\":\"100-200\",\"share\":1}"),
			qPrintable("track JSON: " + json));
		QVERIFY2(json.contains("\"clippedSamples\":0,\"clips\":false"),
			qPrintable("track JSON: " + json));
		QVERIFY2(json.contains("\"hz\":\"12800-20000\""), qPrintable("track JSON: " + json));

		auto bass2 = tone(halfSecond, 160.0, 0.35);
		const auto other = lmms::mixTrackMetrics(bass2.data(), halfSecond, 44100);
		const auto pairs = lmms::maskingPairs({{"bass", *first}, {"bass 2", *other}});
		QCOMPARE(lmms::maskingPairsJson(pairs),
			QByteArray("[{\"a\":\"bass\",\"b\":\"bass 2\",\"bands\":[\"100-200\"]}]"));
	}
};

QTEST_GUILESS_MAIN(MixAnalysisTest)

#include "MixAnalysisTest.moc"
