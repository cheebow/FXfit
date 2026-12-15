// SPDX-License-Identifier: AGPL-3.0-or-later
// 元の音声 (または Stretch の処理済みデータ) の、小数の位置の値を読む。JUCE に依存しない。オーディオスレッドで使う (確保なし)。
//
//   - 遅く読む・等速 (1 出力サンプルあたり 1 元フレーム以下): 4 点 3 次 Hermite (P1 と同じ。FXtend SampleLayer.cpp から移植)。
//     等速で整数の位置なら、元の値そのもの。
//   - 速く読む (Repitch で縮める、元のサンプルレートがホストより高い Original など): Hermite は折り返し (エイリアシング) を防がない。
//     P3 の評価 (docs/DECISIONS.md D-005) で、折り返しが大きいことを確かめたので、窓付き sinc で帯域を制限して読む
//     (遮断 = 元のナイキスト ÷ 速さ)。遅延はない (前後の元のサンプルを直接読む)。
//   - 近傍は、選択範囲 (読む区間) の端で止める: 範囲の外の音を混ぜない (仕様 §5.2。端の値を繰り返す)。
#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace fxfit::interp
{
inline float hermite (float y0, float y1, float y2, float y3, float t) noexcept
{
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + y1;
}

/** 窓付き sinc の表 (Kaiser 窓、β = 8.6)。中心から zeroCrossings 個の零点まで、零点の間を resolution 個に分ける。
    プログラムの読み込みのときに 1 回だけ作る (オーディオスレッドでは作らない)。 */
struct SincTable
{
    static constexpr int zeroCrossings = 8;
    static constexpr int resolution = 512;
    static constexpr int size = zeroCrossings * resolution + 2;
    std::array<float, size> values {};

    SincTable() noexcept
    {
        const double beta = 8.6;
        const auto bessel0 = [] (double x) {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 32; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
            }
            return sum;
        };
        const double norm = bessel0 (beta);
        for (int i = 0; i < size; ++i)
        {
            const double x = static_cast<double> (i) / resolution; // 零点の数で数えた中心からの距離
            const double r = x / zeroCrossings;
            const double window = r < 1.0 ? bessel0 (beta * std::sqrt (1.0 - r * r)) / norm : 0.0;
            const double pi = 3.14159265358979323846;
            const double sinc = x == 0.0 ? 1.0 : std::sin (pi * x) / (pi * x);
            values[static_cast<std::size_t> (i)] = static_cast<float> (sinc * window);
        }
    }

    /** 中心からの距離 x (零点の数、0 以上) の値。範囲の外は 0。 */
    float at (double x) const noexcept
    {
        const double p = x * resolution;
        if (! (p < static_cast<double> (size - 1)))
            return 0.0f;
        const auto i = static_cast<int> (p);
        const auto f = static_cast<float> (p - i);
        return values[static_cast<std::size_t> (i)] + f * (values[static_cast<std::size_t> (i + 1)] - values[static_cast<std::size_t> (i)]);
    }
};

inline const SincTable sincTable {}; // プログラムの読み込みのときに作る (C++17 の inline 変数。名前空間の静的な初期化)

/** 表ができているか (中心の値は 1)。プロセッサーの構築 (メッセージスレッド) で呼ぶ: 実装が初期化を最初の使用まで遅らせる場合でも、
    ここで作られ、オーディオスレッドで初めて作られることはない (P4。D-006)。表は作った後は読むだけで、インスタンスの間で共有してよい。 */
inline bool tablesReady() noexcept { return sincTable.values[0] == 1.0f; }

/** 速さ (1 出力サンプルあたりの元フレーム) がこれを越えたら sinc で読む。等速は Hermite のまま (P1・P2 の音を変えない)。 */
inline constexpr double sincAboveSpeed = 1.0 + 1.0e-6;
/** sinc の遮断を下げる上限の速さ (これより速くても、32 倍の遮断で読む。1 サンプルあたりの計算の上限: 片側 8 × 32 = 256 点)。 */
inline constexpr double maxSincSpeed = 32.0;

/** data の [0, length) を、位置 pos (0..length-1) で読む。speed は 1 出力サンプルあたりの元フレーム (> 1 なら帯域を制限する)。 */
inline float read (const float* data, std::int64_t length, double pos, double speed) noexcept
{
    const auto at = [length] (std::int64_t i) { return i < 0 ? std::int64_t { 0 } : (i >= length ? length - 1 : i); };
    if (! (speed > sincAboveSpeed))
    {
        const auto index = at (static_cast<std::int64_t> (pos));
        const auto t = static_cast<float> (pos - static_cast<double> (index));
        return hermite (data[at (index - 1)], data[index], data[at (index + 1)], data[at (index + 2)], t);
    }

    const double s = speed < maxSincSpeed ? speed : maxSincSpeed;
    const double cutoff = 1.0 / s; // 元のナイキストに対する割合
    const double reach = SincTable::zeroCrossings / cutoff;
    const auto first = static_cast<std::int64_t> (std::ceil (pos - reach));
    const auto last = static_cast<std::int64_t> (std::floor (pos + reach));
    double sum = 0.0, weights = 0.0;
    for (auto k = first; k <= last; ++k)
    {
        const double w = sincTable.at (std::abs (pos - static_cast<double> (k)) * cutoff);
        sum += w * data[at (k)];
        weights += w;
    }
    // 重みの合計で割る: 直流を正しく保つ (表の離散化と端の繰り返しの誤差を打ち消す)
    return weights > 0.0 ? static_cast<float> (sum / weights) : 0.0f;
}
} // namespace fxfit::interp
