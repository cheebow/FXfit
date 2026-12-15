// SPDX-License-Identifier: AGPL-3.0-or-later
// 再生のタイムライン (P3、利用者の追加仕様 §4)。表示だけ (操作しない)。波形 (元のサンプルの編集の場所) の下に置く。
//   - 横幅 = Length の全体 (再生枠)。小節・拍の目盛り。右端が終点 (END の印)。
//   - 実際に鳴る区間と、その波形 (再生の向きに並べる: Reverse でも、左から右へ時間が進む)。
//       Original: 元の速さのまま右端に合わせる。短ければ左に待ちの区間、長ければ先頭を切り詰めた印 (Fade In があれば、
//       その曲線と長さ)。
//       Stretch・Repitch: 枠の全体に収める。Stretch の波形は元の波形を時間に合わせて並べた目安 (処理の後の波形ではない。そう書く)。
//   - 再生中の位置 (ノートオンからの、枠の中の位置)。
//   - 終点の後ろ (サンプルがあるとき、右の tailFraction): 終点の後に続く素材 (鳴らない部分。Reverse なら START より前を逆向きに)
//     を、枠と同じ時間の尺度で暗く描く (Stretch・Repitch は同じ倍率で伸縮した目安)。入りきらなければ右端で薄れる。
// 計算は engine の planPlayback (テストが、同じ値を実際の出力と比べる)。メッセージスレッドで使う。
#pragma once

#include "plugin/PluginProcessor.h"

#include <cheebow/audio/ui/Theme.h>

namespace fxfit
{
class TimelineView final : public juce::Component
{
public:
    explicit TimelineView (Processor&);

    /** 設定・テンポ・再生位置を読み直す。変わったところがあれば描き直す。 */
    void refresh();
    void paint (juce::Graphics&) override;

    static constexpr int preferredHeight = 58;
    /** サンプルがあるとき、終点の後ろに使う横幅の割合。 */
    static constexpr double tailFraction = 0.2;

    // テスト用
    struct Model
    {
        bool hasSample = false;
        PlayMode mode = PlayMode::original;
        bool reverse = false;
        double lengthQn = 4.0;
        int numerator = 4, denominator = 4;
        double bpm = 120.0;
        PlaybackPlan plan;
        double progress = -1.0; // 再生中の、枠の中の位置 (0..1)。鳴っていなければ負
        double tailSeconds = 0.0; // 終点の後に続く素材の長さ (画面の時間。Stretch・Repitch は倍率を掛ける)
        double fadeIn = 0.0;      // Fade In (0..1)
    };
    const Model& modelForTests() const noexcept { return model; }
    /** 音の鳴る区間 (横の位置、0..1)。 */
    juce::Range<double> soundRange() const noexcept;
    /** 情報の文 (上の行の右)。 */
    juce::String summaryText() const;
    /** 終点の後ろの素材を描く区間 (横の位置。barArea の全体を 0..1)。なければ空。 */
    juce::Range<double> tailRange() const noexcept;
    /** 切り詰めたときのフェードインの秒数 (Original で切り詰め、Fade In があるとき。ほかは 0)。 */
    double fadeInSeconds() const noexcept;

private:
    juce::Rectangle<float> barArea() const;
    /** barArea のうち再生枠 (Length の全体) の部分。サンプルがあれば、右の tailFraction を終点の後ろに空ける。 */
    juce::Rectangle<float> frameArea() const;
    void drawWave (juce::Graphics&, juce::Rectangle<float> area, std::int64_t fromFrame, std::int64_t toFrame, bool reversed,
                   juce::Colour colour) const;

    Processor& product;
    std::shared_ptr<const SampleData> shown;
    Selection selection;
    Model model;
};
} // namespace fxfit
