// SPDX-License-Identifier: AGPL-3.0-or-later
// Detect Onset・Detect Peak (P3、利用者の追加仕様 §3。docs/DECISIONS.md D-005)。JUCE に依存しない。
// 全フレームを走査するので、オーディオスレッドと画面のスレッドでは呼ばない (プロセッサーがワーカーで呼ぶ)。
//
// どちらも「再生の向き」で考える。探す区間は、動かさない側の印と、ファイルの端の間 (動かす印の今の位置には依らない。
// 何度押しても同じ結果)。見つからなければ nullopt (呼ぶ側は印を動かさない)。
//   - Onset (再生の向きの始まりの印を動かす): 通常は START を [0, END) の中で、Reverse は END を [START, frames) の中で (後ろから)。
//   - Peak (再生の向きの終わりの印を動かす): 通常は END を [START, frames) の中で、Reverse は START を [0, END) の中で。
#pragma once

#include "engine/SampleData.h"

#include <optional>

namespace fxfit::detect
{
/** 立ち上がり: 再生の向きで最初に「音が始まる」フレーム (元のフレーム番号)。少し手前 (onsetPreRollSeconds) を含める
    (始まりの 1 ms のフェードで、立ち上がりを弱めないため)。
    方式: 1 ms ごとの RMS の包絡。しきい値 = max(区間の最大 − 50 dB、雑音の床 + 10 dB、−80 dBFS)。しきい値を越え、その後の
    20 ms の半分以上でしきい値 − 6 dB を保つ最初の位置 (1 回のクリックや短い雑音では決めない)。そこから手前へ、包絡が
    雑音の床 + 3 dB より上にある間さかのぼる (徐々に大きくなる Riser の、小さな立ち上がりを切り落とさない)。
    雑音の床 = 区間の包絡の 5 パーセンタイル。区間の最大が −100 dBFS 以下なら、音はないとみなす。 */
std::optional<std::int64_t> onset (const SampleData& s, Selection fixedSide, bool reverse);

/** 最大のピーク: 再生の向きの終わりに置くフレーム境界 (半開区間の終わり。通常は END の値、Reverse は START の値)。
    方式 (FXtend src/sample/SamplePeak.cpp の findSamplePeak を移植): 10 ms の窓のエネルギー (全チャンネルの 2 乗の和) が最大の窓の中で、
    最大のフレーム P。通常は END = P + 1 + 余白、Reverse は START = P − 余白 (P を範囲に含める)。余白は peakMarginSeconds:
    終点の 1 ms のフェードでピークを弱めないため (docs/DECISIONS.md D-005)。窓のエネルギーが −120 dB 未満なら nullopt。 */
std::optional<std::int64_t> peak (const SampleData& s, Selection fixedSide, bool reverse);

inline constexpr double onsetPreRollSeconds = 0.001;
inline constexpr double peakMarginSeconds = 0.001;

/** 検出の結果を、動かす側の印に当てはめた選択範囲 (もう片方は動かさない。交差しない: 最小の幅を保つ)。 */
Selection applyOnset (Selection current, std::int64_t frame, std::int64_t frames, bool reverse) noexcept;
Selection applyPeak (Selection current, std::int64_t boundary, std::int64_t frames, bool reverse) noexcept;
} // namespace fxfit::detect
