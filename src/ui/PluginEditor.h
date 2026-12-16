// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit の画面 (仕様 §5、P3 の追加仕様 §4・§5)。Kit の共通 UI で組む:
//   - ヘッダー: 製品名、ホストのテンポと拍子 (製品が足す部品の場所)、OUT = Gain とメーター。プリセットの部分は出さない (D-002)。
//     Gain はヘッダーの OUT だけで操作する (画面の中に重ねて置かない)。
//   - サンプルの行: Open、Clear、ファイル名と情報、Preview / Stop。
//   - 波形 (主役。ui/WaveformView): START・END のドラッグ (Shift で細かく)、範囲の外を暗く、Reverse の向き、再生位置、ドロップ、
//     空・読み込み中・エラー。
//   - 印の行: START・END の秒、Detect Onset・Detect Peak (再生の向きの始まり・終わりの印を動かす)、Reset S/E、範囲の元の長さ。
//     フレーム数は見せない (内部はフレーム)。1 フレームずつのボタンは P3 で外した。
//   - タイムライン (ui/TimelineView): Length の全体に対する、実際に鳴る区間・待ち・切り詰め・終点・再生位置。表示だけ。
//   - Play: Length (共通の SegmentedControl)、Mode (Original / Stretch / Repitch。パラメーターの値の順とは別)、Reverse、
//     Fade In (Original で先頭を切り詰めたときのフェードイン。Original のときだけ操作できる)、Pitch (Stretch のときだけ操作できる)。Mode の下に Stretch の状態 (準備中・範囲の外など)。
//   - 知らせの 1 行。
// 基準の大きさで組み、ウィンドウに合わせて拡大・縮小する (70〜200 %、縦横比は固定)。
#pragma once

#include "plugin/PluginProcessor.h"
#include "ui/TimelineView.h"
#include "ui/WaveformView.h"

#include <cheebow/audio/ui/About.h>
#include <cheebow/audio/ui/Controls.h>
#include <cheebow/audio/ui/Focus.h>
#include <cheebow/audio/ui/Header.h>
#include <cheebow/audio/ui/Resize.h>

namespace fxfit
{
/** 選択のパラメーターを、共通の SegmentedControl で操作する (上に名前)。values があれば、i 番目の区画がパラメーターの値
    values[i] (画面の並びと、パラメーターの値の順を分ける)。 */
class ParamSegments final : public juce::Component
{
public:
    ParamSegments (juce::AudioProcessorValueTreeState&, const juce::String& paramId, const juce::StringArray& labels, const juce::String& caption,
                   std::vector<int> values = {});
    void paint (juce::Graphics&) override;
    void resized() override;
    cheebow::audio::ui::SegmentedControl& control() noexcept { return segments; }

    static constexpr int captionHeight = 16, controlHeight = 28, preferredHeight = captionHeight + 4 + controlHeight;

private:
    int valueOf (int index) const;
    int indexOf (int value) const;

    cheebow::audio::ui::SegmentedControl segments;
    juce::String captionText;
    std::vector<int> values;
    std::unique_ptr<juce::ParameterAttachment> attachment;
};

class Editor final : public juce::AudioProcessorEditor, private juce::Timer, private juce::ChangeListener
{
public:
    explicit Editor (Processor&);
    ~Editor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int baseWidth = 900, baseHeight = 640;

    /** 製品のテーマ (製品名とアクセントの 2 色。plugin.json の theme)。 */
    static cheebow::audio::ui::Theme theme();
    /** ヘッダーのロゴと製品名の場所の幅 (マーク 36 + 間 8 + 名前 70、Dev 版は DEV の印の 48 を足す)。Kit のヘッダーは、
        名前の場所 (マークと間の 44 を除く) が 60 px を超えるときだけ名前を描く。 */
    static constexpr int logoAreaWidth (bool devBuild) noexcept { return 36 + 8 + 70 + (devBuild ? 48 : 0); }

    // テスト用
    /** About の画面の情報 (ヘッダーのロゴと製品名のクリックで開く。Kit docs/ABOUT_AND_UPDATES.md)。版・ビルドの種別・コミットは
        CMake が作る CheebowBuildInfo.h から (手で書かない)。アップデートの確認は、利用者がボタンを押したときだけ。 */
    static cheebow::audio::ui::ProductInfo productInfo (juce::AudioProcessor::WrapperType);
    void showAbout (cheebow::audio::ui::FetchFunction fetch = cheebow::audio::ui::fetchHttps);
    cheebow::audio::ui::AboutLauncher& aboutForTests() noexcept { return about; }

    cheebow::audio::ui::Header& headerForTests() noexcept { return content.header; }
    juce::Component& contentForTests() noexcept { return content; }
    WaveformView& waveformForTests() noexcept { return content.waveform; }
    TimelineView& timelineForTests() noexcept { return content.timeline; }
    ParamSegments& lengthForTests() noexcept { return content.length; }
    ParamSegments& modeForTests() noexcept { return content.mode; }
    juce::String statusTextForTests() const { return content.status.getText(); }
    juce::String infoTextForTests() const { return content.info.getText(); }
    juce::String tempoTextForTests() const { return tempoText; }
    juce::String modeNoteForTests() const { return content.modeNote.getText(); }
    juce::String markerTextForTests() const
    {
        return content.startLabel.getText() + " | " + content.endLabel.getText() + " | " + content.rangeLabel.getText();
    }
    juce::TextButton& previewForTests() noexcept { return content.preview; }
    juce::TextButton& clearForTests() noexcept { return content.clear; }
    juce::TextButton& resetForTests() noexcept { return content.reset; }
    juce::TextButton& detectOnsetForTests() noexcept { return content.detectOnset; }
    juce::TextButton& detectPeakForTests() noexcept { return content.detectPeak; }
    cheebow::audio::ui::ParamKnob& pitchForTests() noexcept { return content.pitch; }
    cheebow::audio::ui::ParamKnob& fadeInForTests() noexcept { return content.fadeIn; }
    // 使えないノブの説明 (Fade In の下 | Pitch の下)
    juce::String knobNoteForTests() const { return content.fadeInNote.getText() + " | " + content.pitchNote.getText(); }
    juce::Rectangle<int> fadeInNoteBoundsForTests() const { return content.fadeInNote.getBounds(); }
    juce::Rectangle<int> pitchNoteBoundsForTests() const { return content.pitchNote.getBounds(); }
    juce::Component& reverseForTests() noexcept { return content.reverse; }
    void refreshForTests() { timerCallback(); refreshSample(); }

private:
    struct Content final : juce::Component
    {
        explicit Content (Processor&);
        void paint (juce::Graphics&) override;
        void resized() override;

        cheebow::audio::ui::Header header;
        cheebow::audio::ui::ValueReadout tempo { "Host tempo" };
        juce::TextButton open { "Open..." }, clear { "Clear" }, preview { "Preview" };
        juce::Label info;
        WaveformView waveform;
        TimelineView timeline;
        juce::Label startLabel, endLabel, rangeLabel;
        juce::TextButton detectOnset { "Detect Onset" }, detectPeak { "Detect Peak" }, reset { "Reset S/E" };
        ParamSegments length, mode;
        cheebow::audio::ui::ParamToggle reverse;
        cheebow::audio::ui::ParamKnob fadeIn, pitch;
        juce::Label modeNote, fadeInNote, pitchNote; // 使えないノブの説明 (ノブの真下)
        cheebow::audio::ui::StatusLine status;
        juce::Rectangle<int> playPanel;
    };

    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override { refreshSample(); }
    void refreshSample();
    void refreshMarkers();
    void refreshMode();
    void chooseFile();

    Processor& product;
    cheebow::audio::ui::LookAndFeel lookAndFeel;
    Content content;
    std::unique_ptr<juce::FileChooser> chooser;
    std::uint64_t notReadyShown = 0, outOfRangeShown = 0, abnormalShown = 0, noticeShown = 0;
    bool shownLoading = false;
    juce::String shownError, shownFile, tempoText;
    std::unique_ptr<cheebow::audio::ui::KeyboardFocusGuard> focusGuard;
    cheebow::audio::ui::AboutLauncher about;    // About の画面 (エディターの中に重ねる。別のウィンドウもモーダルも使わない)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Editor)
};
} // namespace fxfit
