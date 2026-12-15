// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit の波形 (画面の主役。仕様 §5.2)。
//   - モノラルは 1 列、ステレオは 2 列 (L・R)。選択範囲の中はアクセントの色、外は暗く。
//   - START・END の印を、波形の上で直接ドラッグする (フレーム単位。Shift を押しながらで 1/10 の細かさ。印のダブルクリックで、
//     その印を端へ戻す)。
//   - Reverse: 再生の向き (矢印) と、時間の上での終わり (音が終わる印) を示す。Reverse なら START の側で音が終わる。
//   - 再生位置: 鳴っている音の、トリガーで確定した範囲と向きで描く (編集中の値と混ぜない)。
//   - ファイルのドロップ (1 つだけ、WAV・AIFF)。空・読み込み中・エラーの表示。
// 描画は、読み込み・復元のときに作ったピーク (SampleData::peaks) だけを使う (描くたびに全フレームを走査しない)。
// メッセージスレッドで使う。サンプルは shared_ptr で持つ (表示中に入れ替わっても、手放されない)。
#pragma once

#include "plugin/PluginProcessor.h"

#include <cheebow/audio/ui/Theme.h>

namespace fxfit
{
class WaveformView final : public juce::Component, public juce::FileDragAndDropTarget
{
public:
    explicit WaveformView (Processor&);

    /** プロセッサーの状態 (サンプル、選択範囲、読み込み、再生位置、Reverse) を読み直す。変わったところがあれば描き直す。 */
    void refresh();

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override;
    void fileDragExit (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray& files, int, int) override;

    /** 受け付けるファイルか (拡張子)。 */
    static bool isSupportedFile (const juce::File& file);

    // テスト用
    enum class Marker { none, start, end };
    juce::Rectangle<float> waveArea() const;
    float xForFrame (std::int64_t frame) const;
    std::int64_t frameForX (float x) const;
    Marker markerAt (juce::Point<float> position) const;
    int lanesForTests() const noexcept { return shown != nullptr ? shown->numChannels() : 0; }

private:
    void drawLane (juce::Graphics&, juce::Rectangle<float> lane, int channel, const cheebow::audio::ui::Theme&) const;
    void drawMarkers (juce::Graphics&, juce::Rectangle<float> area, const cheebow::audio::ui::Theme&) const;
    void drawMessage (juce::Graphics&, const cheebow::audio::ui::Theme&) const;
    void dragTo (float x, bool fine);

    Processor& product;
    std::shared_ptr<const SampleData> shown;
    Selection selection;
    Processor::LoadStatus status;
    bool reverse = false, dropHover = false;
    double playPosition = -1.0; // 再生位置 (元のフレーム)。鳴っていなければ負
    Marker hover = Marker::none, dragging = Marker::none;
    float dragAnchorX = 0.0f;
    std::int64_t dragAnchorFrame = 0;
};
} // namespace fxfit
