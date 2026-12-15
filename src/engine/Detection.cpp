// SPDX-License-Identifier: AGPL-3.0-or-later
// peak の移植元: FXtend src/sample/SamplePeak.cpp findSamplePeak (406fcec32ae779c8388cad4f7aa24c8803292eca、AGPL-3.0、同じ作者)。
// 変更点: 0..1 の位置でなくフレームで扱う、探す区間 (動かさない側の印とファイルの端の間)、Reverse、半開区間の境界と余白。
#include "engine/Detection.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace fxfit::detect
{
namespace
{
double energyAt (const SampleData& s, std::int64_t frame) noexcept
{
    double sum = 0.0;
    for (int c = 0; c < s.numChannels(); ++c)
    {
        const double v = s.channel (c)[frame];
        sum += std::isfinite (v) ? v * v : 0.0;
    }
    return sum;
}

double toDb (double meanSquare) noexcept { return meanSquare > 1.0e-14 ? 10.0 * std::log10 (meanSquare) : -140.0; }
} // namespace

std::optional<std::int64_t> onset (const SampleData& s, Selection fixedSide, bool reverse)
{
    if (s.frames < minimumSelectionFrames || s.numChannels() < 1 || ! (s.sampleRate > 0.0))
        return std::nullopt;
    // 探す区間 (元のフレーム)。再生の向きの添字 i は、通常は from + i、Reverse は to − 1 − i
    const std::int64_t from = reverse ? std::clamp<std::int64_t> (fixedSide.start, 0, s.frames) : 0;
    const std::int64_t to = reverse ? s.frames : std::clamp<std::int64_t> (fixedSide.end, 0, s.frames);
    const std::int64_t length = to - from;
    if (length < minimumSelectionFrames)
        return std::nullopt;

    const auto window = std::max<std::int64_t> (1, std::llround (0.001 * s.sampleRate));
    const auto count = (length + window - 1) / window;
    std::vector<double> db (static_cast<std::size_t> (count));
    const double channels = static_cast<double> (s.numChannels());
    for (std::int64_t w = 0; w < count; ++w)
    {
        const auto a = w * window, b = std::min (length, a + window);
        double sum = 0.0;
        for (auto i = a; i < b; ++i)
            sum += energyAt (s, reverse ? to - 1 - i : from + i);
        db[static_cast<std::size_t> (w)] = toDb (sum / (channels * static_cast<double> (b - a)));
    }

    const double maxDb = *std::max_element (db.begin(), db.end());
    if (maxDb <= -100.0)
        return std::nullopt; // 音がない
    auto sorted = db;
    const auto nth = sorted.begin() + static_cast<std::ptrdiff_t> (sorted.size() / 20);
    std::nth_element (sorted.begin(), nth, sorted.end());
    const double floorDb = *nth;
    const double threshold = std::max ({ maxDb - 50.0, floorDb + 10.0, -80.0 });

    constexpr std::int64_t sustainWindows = 20; // 20 ms
    std::int64_t found = -1;
    for (std::int64_t w = 0; w < count && found < 0; ++w)
    {
        if (db[static_cast<std::size_t> (w)] < threshold)
            continue;
        const auto end = std::min (count, w + sustainWindows);
        std::int64_t above = 0;
        for (auto k = w; k < end; ++k)
            above += db[static_cast<std::size_t> (k)] >= threshold - 6.0 ? 1 : 0;
        if (above * 2 >= end - w)
            found = w;
    }
    if (found < 0)
        return std::nullopt;
    // 小さな立ち上がりを切り落とさない: 雑音の床から出たところまで、手前へさかのぼる
    while (found > 0 && db[static_cast<std::size_t> (found - 1)] > floorDb + 3.0)
        --found;

    const auto preRoll = std::llround (onsetPreRollSeconds * s.sampleRate);
    const auto index = std::max<std::int64_t> (0, found * window - preRoll); // 再生の向きの添字
    return reverse ? to - index : from + index; // 通常は START、Reverse は END (半開区間の終わり) の値
}

std::optional<std::int64_t> peak (const SampleData& s, Selection fixedSide, bool reverse)
{
    if (s.frames < 1 || s.numChannels() < 1 || ! (s.sampleRate > 0.0))
        return std::nullopt;
    const std::int64_t from = reverse ? 0 : std::clamp<std::int64_t> (fixedSide.start, 0, s.frames);
    const std::int64_t to = reverse ? std::clamp<std::int64_t> (fixedSide.end, 0, s.frames) : s.frames;
    if (to - from < 1)
        return std::nullopt;

    // エネルギーが最大の窓 (1 フレームずつずらす。累積和)
    const auto window = std::clamp<std::int64_t> (std::llround (0.01 * s.sampleRate), 1, to - from);
    double energy = 0.0;
    for (auto n = from; n < from + window; ++n)
        energy += energyAt (s, n);
    double bestEnergy = energy;
    std::int64_t bestStart = from;
    for (auto start = from + 1; start + window <= to; ++start)
    {
        energy += energyAt (s, start + window - 1) - energyAt (s, start - 1);
        if (energy > bestEnergy)
        {
            bestEnergy = energy;
            bestStart = start;
        }
    }
    // 累積和は丸めでずれるので、無音かどうかは測り直す
    double windowEnergy = 0.0;
    for (auto n = bestStart; n < bestStart + window; ++n)
        windowEnergy += energyAt (s, n);
    // いちばん大きいフレームは、窓と、その前の 1 窓の中で探す (FXtend からの変更: 低い音 (キックなど) では、エネルギーが最大の窓が
    // 本当のピークより後から始まることがある。窓の前の半周期の山を取りこぼさない。P3 のテストで確かめた)
    double loudestEnergy = -1.0;
    std::int64_t loudest = bestStart;
    for (auto n = std::max (from, bestStart - window); n < bestStart + window; ++n)
    {
        const double e = energyAt (s, n);
        if (e > loudestEnergy)
        {
            loudestEnergy = e;
            loudest = n;
        }
    }
    if (windowEnergy < 1.0e-12 * static_cast<double> (window))
        return std::nullopt; // -120 dB 未満: 見つけるものがない

    const auto margin = std::llround (peakMarginSeconds * s.sampleRate);
    return reverse ? std::max<std::int64_t> (0, loudest - margin)            // START: P を含む
                   : std::min<std::int64_t> (s.frames, loudest + 1 + margin); // END (半開区間の終わり): P を含む
}

Selection applyOnset (Selection c, std::int64_t frame, std::int64_t frames, bool reverse) noexcept
{
    c = clampSelection (c, frames);
    if (reverse)
        c.end = std::clamp (frame, c.start + minimumSelectionFrames, frames);
    else
        c.start = std::clamp (frame, std::int64_t { 0 }, c.end - minimumSelectionFrames);
    return c;
}

Selection applyPeak (Selection c, std::int64_t boundary, std::int64_t frames, bool reverse) noexcept
{
    c = clampSelection (c, frames);
    if (reverse)
        c.start = std::clamp (boundary, std::int64_t { 0 }, c.end - minimumSelectionFrames);
    else
        c.end = std::clamp (boundary, c.start + minimumSelectionFrames, frames);
    return c;
}
} // namespace fxfit::detect
