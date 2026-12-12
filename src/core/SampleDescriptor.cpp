/*
 * SampleDescriptor.cpp - the sound fingerprint and its distance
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

#include "SampleDescriptor.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "BandEnergy.h"

namespace lmms {

namespace {

constexpr int MinSampleRate = 22000;
constexpr double MaxSeconds = 10.0;
constexpr double MinPeak = 1e-4;
constexpr int WindowFrames = 2048;
constexpr int HopFrames = 1024;
constexpr int FineBandCount = 16;

// Distance scales, in descriptor order.
constexpr std::array<double, SampleDescriptorSize> Scales = {
	1.0, 2.4, 1.6, 0.8, 1.1, 0.6, 0.6, 3.0,
	0.67, 0.3, 0.14, 0.05,
	1.0, 0.64, 1.4, 0.29, 8.0, 0.24,
	100.0, 100.0, 0.5, 0.9, 2.0, 0.3
};

double finiteOrZero(double v)
{
	return std::isfinite(v) ? v : 0.0;
}

struct Stats
{
	double mean = 0.0;
	double spread = 0.0;
};

Stats meanAndSpread(const std::vector<double>& values)
{
	if (values.empty()) { return {}; }
	auto sum = 0.0;
	for (const auto v : values) { sum += v; }
	const auto mean = sum / static_cast<double>(values.size());
	auto var = 0.0;
	for (const auto v : values) { var += (v - mean) * (v - mean); }
	return {mean, std::sqrt(var / static_cast<double>(values.size()))};
}

} // namespace

auto sampleDescriptor(const SampleFrame* buffer, f_cnt_t frames, int sampleRate)
	-> std::optional<SampleDescriptor>
{
	if (buffer == nullptr || frames == 0 || sampleRate < MinSampleRate) { return std::nullopt; }

	const auto rate = static_cast<double>(sampleRate);
	const auto n = std::min(frames, static_cast<f_cnt_t>(MaxSeconds * rate));

	// the mono signal and the zero padded stereo copy for the spectral parts
	const auto paddedSize = std::max<f_cnt_t>(n, WindowFrames);
	auto padded = std::vector<SampleFrame>(paddedSize);
	auto m = std::vector<double>(n);
	auto peakAbs = 0.0;
	for (f_cnt_t i = 0; i < n; ++i)
	{
		const auto l = finiteOrZero(buffer[i][0]);
		const auto r = finiteOrZero(buffer[i][1]);
		padded[i] = SampleFrame(static_cast<sample_t>(l), static_cast<sample_t>(r));
		m[i] = (l + r) / 2.0;
		peakAbs = std::max(peakAbs, std::abs(m[i]));
	}
	if (!(peakAbs >= MinPeak)) { return std::nullopt; }

	auto result = SampleDescriptor{};

	// 0-7: log band shares
	const auto coarse = bandEnergies(padded.data(), paddedSize, sampleRate,
		{0, 100, 200, 400, 800, 1600, 3200, 6400, 11000});
	if (!coarse || coarse->bands.size() != 8) { return std::nullopt; }
	auto total = 0.0;
	for (const auto& band : coarse->bands) { total += band.monoMeanPower; }
	if (!(total > 0.0)) { return std::nullopt; }
	for (std::size_t b = 0; b < 8; ++b)
	{
		result[b] = std::log10(coarse->bands[b].monoMeanPower / total + 1e-4);
	}

	// the fine band windows
	auto fineEdges = std::vector<double>(FineBandCount + 1);
	for (int k = 0; k <= FineBandCount; ++k) { fineEdges[k] = 40.0 * std::pow(2.0, k / 2.0); }

	auto windowPowers = std::vector<std::vector<double>>{};
	auto windowTotals = std::vector<double>{};
	auto maxP = 0.0;
	for (f_cnt_t start = 0; start + WindowFrames <= paddedSize; start += HopFrames)
	{
		const auto w = bandEnergies(padded.data() + start, WindowFrames, sampleRate, fineEdges);
		if (!w || w->bands.size() != FineBandCount) { return std::nullopt; }
		auto p = std::vector<double>(FineBandCount);
		auto sum = 0.0;
		for (int b = 0; b < FineBandCount; ++b)
		{
			p[b] = w->bands[b].monoMeanPower;
			sum += p[b];
		}
		maxP = std::max(maxP, sum);
		windowPowers.push_back(std::move(p));
		windowTotals.push_back(sum);
	}

	auto centroids = std::vector<double>{};
	auto flatnesses = std::vector<double>{};
	auto rolloffs = std::vector<double>{};
	auto fluxes = std::vector<double>{};
	auto firstCentroid = 0.0;
	for (std::size_t w = 0; w < windowPowers.size(); ++w)
	{
		const auto P = windowTotals[w];
		if (!(P > 0.0 && P >= 0.001 * maxP)) { continue; }
		const auto& p = windowPowers[w];

		auto centroid = 0.0;
		auto logSum = 0.0;
		auto dSum = 0.0;
		auto rolloff = std::log2(fineEdges.back());
		auto running = 0.0;
		auto rolloffFound = false;
		for (int b = 0; b < FineBandCount; ++b)
		{
			const auto lo = fineEdges[b];
			const auto hi = fineEdges[b + 1];
			centroid += p[b] * std::log2(std::sqrt(lo * hi));
			const auto d = p[b] / (hi - lo) + 1e-12;
			logSum += std::log(d);
			dSum += d;
			running += p[b];
			if (!rolloffFound && running >= 0.85 * P)
			{
				rolloff = std::log2(hi);
				rolloffFound = true;
			}
		}
		centroid /= P;
		const auto flatness = std::exp(logSum / FineBandCount) / (dSum / FineBandCount);

		if (centroids.empty()) { firstCentroid = centroid; }
		centroids.push_back(centroid);
		flatnesses.push_back(flatness);
		rolloffs.push_back(rolloff);

		if (w > 0)
		{
			const auto prevP = windowTotals[w - 1];
			if (prevP > 0.0 && prevP >= 0.001 * maxP)
			{
				const auto& q = windowPowers[w - 1];
				auto flux = 0.0;
				for (int b = 0; b < FineBandCount; ++b) { flux += std::abs(p[b] / P - q[b] / prevP); }
				fluxes.push_back(flux);
			}
		}
	}

	const auto centroidStats = meanAndSpread(centroids);
	const auto flatnessStats = meanAndSpread(flatnesses);
	const auto rolloffStats = meanAndSpread(rolloffs);
	const auto fluxStats = meanAndSpread(fluxes);
	result[8] = centroidStats.mean;
	result[9] = centroidStats.spread;
	result[10] = flatnessStats.mean;
	result[11] = flatnessStats.spread;

	// envelope
	const auto block = std::max<f_cnt_t>(1, std::lround(0.005 * rate));
	const auto blockCount = (n + block - 1) / block;
	auto env = std::vector<double>(blockCount, 0.0);
	for (f_cnt_t i = 0; i < n; ++i)
	{
		auto& e = env[i / block];
		e = std::max(e, std::abs(m[i]));
	}
	auto peak = 0.0;
	for (const auto e : env) { peak = std::max(peak, e); }
	f_cnt_t kPeak = 0;
	while (env[kPeak] != peak) { ++kPeak; }
	f_cnt_t k10 = 0;
	while (env[k10] < 0.1 * peak) { ++k10; }
	f_cnt_t k90 = 0;
	while (env[k90] < 0.9 * peak) { ++k90; }
	auto kDecay = blockCount;
	for (auto k = kPeak + 1; k < blockCount; ++k)
	{
		if (env[k] < 0.1 * peak)
		{
			kDecay = k;
			break;
		}
	}
	const auto blockSeconds = static_cast<double>(block) / rate;
	result[12] = std::log10(static_cast<double>(static_cast<long long>(k90) - static_cast<long long>(k10)) * blockSeconds + 0.001);
	result[13] = std::log10(static_cast<double>(kDecay - kPeak) * blockSeconds + 0.001);
	result[14] = std::log10(static_cast<double>(n) / rate);

	auto crossings = 0.0;
	for (f_cnt_t i = 1; i < n; ++i)
	{
		if ((m[i - 1] < 0) != (m[i] < 0)) { crossings += 1.0; }
	}
	result[15] = std::log10(1.0 + crossings * rate / static_cast<double>(n));

	auto energy = 0.0;
	auto early = 0.0;
	auto weighted = 0.0;
	const auto earlyEnd = std::min<f_cnt_t>(n, std::lround(0.05 * rate));
	for (f_cnt_t i = 0; i < n; ++i)
	{
		const auto sq = m[i] * m[i];
		energy += sq;
		weighted += static_cast<double>(i) * sq;
		if (i < earlyEnd) { early += sq; }
	}
	result[16] = 20.0 * std::log10(peakAbs / std::sqrt(energy / static_cast<double>(n)));
	result[17] = early / energy;
	result[18] = rolloffStats.mean;
	result[19] = rolloffStats.spread;
	result[20] = fluxStats.mean;
	result[21] = std::log10(weighted / energy / rate + 0.001);
	result[22] = firstCentroid;
	auto sustained = 0;
	for (const auto e : env)
	{
		if (e >= 0.31623 * peak) { ++sustained; }
	}
	result[23] = static_cast<double>(sustained) / static_cast<double>(blockCount);

	return result;
}

auto descriptorDistance(const SampleDescriptor& a, const SampleDescriptor& b) -> double
{
	auto sum = 0.0;
	for (std::size_t i = 0; i < SampleDescriptorSize; ++i)
	{
		const auto d = (a[i] - b[i]) / Scales[i];
		sum += d * d;
	}
	return std::sqrt(sum);
}

} // namespace lmms
