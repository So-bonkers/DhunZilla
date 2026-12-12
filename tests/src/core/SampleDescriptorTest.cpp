/*
 * SampleDescriptorTest.cpp - tests of the sound fingerprint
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
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

#include "Engine.h"
#include "SampleDescriptor.h"

using namespace lmms;

namespace {

using Frames = std::vector<SampleFrame>;

constexpr double twoPi = 2.0 * std::numbers::pi;

f_cnt_t framesOf(double seconds, int rate)
{
	return static_cast<f_cnt_t>(std::llround(seconds * rate));
}

template<typename Fn>
Frames make(double seconds, int rate, Fn fn)
{
	auto out = Frames(static_cast<std::size_t>(framesOf(seconds, rate)));
	for (std::size_t i = 0; i < out.size(); ++i)
	{
		const auto v = static_cast<sample_t>(fn(static_cast<double>(i) / rate));
		out[i] = SampleFrame(v, v);
	}
	return out;
}

Frames tone(int rate = 44100)
{
	return make(1.0, rate, [](double t) {
		const auto a = t < 0.1 ? t / 0.1 : std::exp(-(t - 0.1) / 0.1);
		return 0.8 * a * std::sin(twoPi * 1000.0 * t);
	});
}

Frames kick(int rate = 44100)
{
	auto phase = 0.0;
	auto last = 0.0;
	return make(0.6, rate, [&](double t) {
		phase += twoPi * (50.0 + 100.0 * std::exp(-t / 0.05)) * (t - last);
		last = t;
		return 0.9 * std::exp(-t / 0.15) * std::sin(phase);
	});
}

Frames noiseBurst(int rate = 44100)
{
	auto x = std::uint32_t{1};
	return make(0.4, rate, [&](double t) {
		x = x * 1664525u + 1013904223u;
		return (static_cast<double>(x) / 4294967296.0 * 2.0 - 1.0) * 0.7 * std::exp(-t / 0.05);
	});
}

Frames pad(int rate = 44100)
{
	return make(2.0, rate, [](double t) {
		return 0.4 * std::min(1.0, t / 0.3) * (std::sin(twoPi * 440.0 * t) + 0.5 * std::sin(twoPi * 660.0 * t));
	});
}

Frames click(int rate = 44100)
{
	auto out = Frames(static_cast<std::size_t>(framesOf(0.3, rate)));
	out[static_cast<std::size_t>(framesOf(0.01, rate))] = SampleFrame(0.9f, 0.9f);
	return out;
}

Frames scaled(Frames in, float gain)
{
	for (auto& f : in) { f = SampleFrame(f[0] * gain, f[1] * gain); }
	return in;
}

std::optional<SampleDescriptor> describe(const Frames& f, int rate = 44100)
{
	return sampleDescriptor(f.data(), f.size(), rate);
}

} // namespace


class SampleDescriptorTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void values_follow_the_stated_order()
	{
		const auto d = describe(tone());
		QVERIFY(d);
		const double expected[SampleDescriptorSize] = {-4, -4, -3.99999, -3.99862, 4.33e-05, -3.99998, -4, -4,
			10.0719, 8.5e-07, 7.9e-06, 1.3e-05, -1.09054, -0.635409, 0, 3.30103, 13.7804, 0.0499994, 10.3219, 0,
			1.9e-06, -0.917214, 10.0719, 0.185};
		for (std::size_t i = 0; i < SampleDescriptorSize; ++i)
		{
			QVERIFY2(std::abs((*d)[i] - expected[i]) <= 2e-4 + 2e-4 * std::abs(expected[i]),
				qPrintable(QString("value %1: %2 vs %3").arg(i).arg((*d)[i]).arg(expected[i])));
		}
	}

	void refuses_exactly_the_stated_inputs()
	{
		const auto t = tone();
		QVERIFY(!sampleDescriptor(nullptr, 1000, 44100));
		QVERIFY(!sampleDescriptor(t.data(), 0, 44100));
		QVERIFY(!sampleDescriptor(t.data(), t.size(), 21999));
		QVERIFY(!sampleDescriptor(t.data(), t.size(), 0));
		QVERIFY(!sampleDescriptor(t.data(), t.size(), -44100));
		QVERIFY(describe(tone(22000), 22000));
		QVERIFY(describe(tone(22050), 22050));

		QVERIFY(!describe(Frames(5000)));
		QVERIFY(!describe(scaled(tone(), 0.00009f / 0.8f)));
		QVERIFY(describe(scaled(tone(), 0.0002f / 0.8f)));

		// anti-phase tone: no mono signal
		auto anti = tone();
		for (auto& f : anti) { f = SampleFrame(f[0], -f[0]); }
		QVERIFY(!describe(anti));

		// short buffers are fingerprinted, not refused
		for (const auto n : {1000, 2047})
		{
			auto shortTone = tone();
			shortTone.resize(static_cast<std::size_t>(n));
			QVERIFY(describe(shortTone));
		}
	}

	void only_the_first_ten_seconds_count()
	{
		const auto rate = 22050;
		auto longer = make(12.0, rate, [](double t) { return 0.5 * std::sin(twoPi * 300.0 * t * (1.0 + t / 20.0)); });
		auto first = Frames(longer.begin(), longer.begin() + framesOf(10.0, rate));
		const auto a = describe(longer, rate);
		const auto b = describe(first, rate);
		QVERIFY(a && b);
		QCOMPARE(*a, *b);

		auto nan = tone();
		auto zero = nan;
		nan[500] = SampleFrame(std::numeric_limits<float>::quiet_NaN(), 0.0f);
		zero[500] = SampleFrame(0.0f, 0.0f);
		const auto c = describe(nan);
		const auto d = describe(zero);
		QVERIFY(c && d);
		QCOMPARE(*c, *d);
	}

	void same_sound_at_two_rates_and_gains_is_close()
	{
		struct Case { const char* name; Frames (*make)(int); };
		const Case cases[] = {{"kick", kick}, {"noise", noiseBurst}, {"pad", pad}};
		for (const auto& c : cases)
		{
			const auto a = describe(c.make(44100), 44100);
			const auto b = describe(c.make(48000), 48000);
			QVERIFY(a && b);
			QVERIFY2(descriptorDistance(*a, *b) < 1.0, c.name);
			const auto quiet = describe(scaled(c.make(44100), 0.25f), 44100);
			QVERIFY(quiet);
			QVERIFY2(descriptorDistance(*a, *quiet) < 0.01, c.name);
		}
	}

	void click_noise_and_pad_are_far_apart()
	{
		const auto c = describe(click());
		const auto n = describe(noiseBurst());
		const auto p = describe(pad());
		QVERIFY(c && n && p);
		QVERIFY(descriptorDistance(*c, *n) > 5.0);
		QVERIFY(descriptorDistance(*c, *p) > 5.0);
		QVERIFY(descriptorDistance(*n, *p) > 5.0);
	}

	void deterministic()
	{
		const auto in = kick();
		const auto copy = in;
		const auto a = describe(in);
		const auto b = describe(in);
		QVERIFY(a && b);
		QCOMPARE(*a, *b);
		QVERIFY(std::equal(in.begin(), in.end(), copy.begin(),
			[](const SampleFrame& x, const SampleFrame& y) { return x[0] == y[0] && x[1] == y[1]; }));
	}

	void distance_uses_the_stated_scales()
	{
		const double scales[SampleDescriptorSize] = {1.0, 2.4, 1.6, 0.8, 1.1, 0.6, 0.6, 3.0, 0.67, 0.3, 0.14,
			0.05, 1.0, 0.64, 1.4, 0.29, 8.0, 0.24, 100.0, 100.0, 0.5, 0.9, 2.0, 0.3};
		const auto zero = SampleDescriptor{};
		QCOMPARE(descriptorDistance(zero, zero), 0.0);
		for (std::size_t i = 0; i < SampleDescriptorSize; ++i)
		{
			auto one = zero;
			one[i] = scales[i];
			QVERIFY(std::abs(descriptorDistance(zero, one) - 1.0) < 1e-12);
			QVERIFY(std::abs(descriptorDistance(one, zero) - 1.0) < 1e-12);
			auto two = one;
			two[(i + 1) % SampleDescriptorSize] = scales[(i + 1) % SampleDescriptorSize];
			QVERIFY(std::abs(descriptorDistance(zero, two) - std::sqrt(2.0)) < 1e-12);
		}
	}
};

QTEST_GUILESS_MAIN(SampleDescriptorTest)

#include "SampleDescriptorTest.moc"
