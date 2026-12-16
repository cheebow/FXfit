// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ui/PluginEditor.h"
#include "ui/Logo.h"

#include <CheebowBuildInfo.h> // 版・ビルドの種別 (Release / Trial / Dev)・コミット (cheebow_product_build_info が作る)

namespace fxfit
{
namespace ui = cheebow::audio::ui;

namespace
{
juce::String secondsText (std::int64_t frames, double rate)
{
    const auto seconds = rate > 0.0 ? static_cast<double> (frames) / rate : 0.0;
    return juce::String (seconds, 3) + " s"; // 内部はフレーム。見せるのは秒だけ (P3 の追加仕様 §5)
}

juce::String sampleInfoText (const SampleData& s)
{
    juce::String text = juce::String::fromUTF8 (s.fileName.c_str());
    text << "   " << juce::String (s.sampleRate / 1000.0, 1) << " kHz  " << (s.numChannels() > 1 ? "Stereo" : "Mono");
    if (s.bitsPerSample > 0)
        text << "  " << s.bitsPerSample << "-bit";
    text << "  " << juce::String (static_cast<double> (s.frames) / s.sampleRate, 3) << " s";
    return text;
}
} // namespace

// ---- ParamSegments ----
ParamSegments::ParamSegments (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId, const juce::StringArray& labels,
                              const juce::String& caption, std::vector<int> valuesToUse)
    : segments (labels), captionText (caption), values (std::move (valuesToUse))
{
    addAndMakeVisible (segments);
    auto* param = apvts.getParameter (paramId);
    jassert (param != nullptr);
    attachment = std::make_unique<juce::ParameterAttachment> (
        *param, [this] (float value) { segments.setSelectedIndex (indexOf (juce::roundToInt (value))); }, nullptr);
    segments.onChange = [this] (int index) { attachment->setValueAsCompleteGesture (static_cast<float> (valueOf (index))); };
    attachment->sendInitialUpdate();
}

int ParamSegments::valueOf (int index) const
{
    return values.empty() ? index : values[static_cast<std::size_t> (juce::jlimit (0, static_cast<int> (values.size()) - 1, index))];
}

int ParamSegments::indexOf (int value) const
{
    if (values.empty())
        return value;
    for (std::size_t i = 0; i < values.size(); ++i)
        if (values[i] == value)
            return static_cast<int> (i);
    return 0;
}

void ParamSegments::paint (juce::Graphics& g)
{
    const auto& t = ui::themeOf (*this);
    g.setColour (t.textSecondary);
    g.setFont (t.font (12.0f, true));
    g.drawText (captionText, getLocalBounds().removeFromTop (captionHeight), juce::Justification::centredLeft);
}

void ParamSegments::resized()
{
    segments.setBounds (getLocalBounds().withTrimmedTop (captionHeight + 4).withHeight (controlHeight));
}

// ---- Editor ----
ui::Theme Editor::theme()
{
    // 製品ごとのトークン: 製品名 (Dev 版は "... Dev" の印をヘッダーが出す) とアクセントの 2 色
    return ui::Theme::series ("FXfit", juce::Colour (0xff5fe0a0), juce::Colour (0xff5fe0a0));
}

ui::ProductInfo Editor::productInfo (juce::AudioProcessor::WrapperType wrapper)
{
    ui::ProductInfo info;
    info.id = "fxfit"; // versions.json の製品の ID (総合サイトの slug と同じ。小文字)
    info.name = "FXfit";
    info.version = CHEEBOW_BUILD_VERSION;
    info.kind = ui::buildKindFromString (CHEEBOW_BUILD_KIND);
    info.commit = CHEEBOW_BUILD_COMMIT;
    info.format = ui::formatName (wrapper);
    info.license = "GNU AGPL v3.0 or later";
    info.copyright = juce::String (juce::CharPointer_UTF8 ("\xc2\xa9")) + " 2026 CHEEBOW";
    // 製品のページとユーザーガイド (シリーズの公式サイト。https だけ。docs/DECISIONS.md D-015)
    info.productUrl = "https://cheebow.info/AudioPlugins/fxfit/";
    info.guideUrl = "https://cheebow.info/AudioPlugins/fxfit/guide.html";
    // THIRD_PARTY_NOTICES.md と同じ内容にする (依存を足したら、両方を直す)
    info.thirdParty = { { "JUCE 9", "AGPL-3.0" },
                        { "Rubber Band Library 4", "GPL-2.0+" },
                        { "CheebowAudioKit-Shared", "AGPL-3.0+" },
                        { "VST3 / Audio Unit SDK", "in JUCE" } };
    return info;
}

namespace
{
ui::Header::Options headerOptions()
{
    const bool dev = CHEEBOW_DEV_IDENTITY != 0;
    // ヘッダーの印は DEV だけ。試用版 (Trial) と正式版は印を出さず、同じ配置 (種別・版・コミットは About に出る。D-014 の追記)
    return ui::Header::Options { dev, false, false, false, Editor::logoAreaWidth (dev) };
}
} // namespace

Editor::Content::Content (Processor& p)
    // プリセットの部分 (前後・名前・Save) は出さない: FXfit は製品のプリセット機能を持たない (docs/DECISIONS.md D-002)
    // ロゴの場所の幅は固定する: Kit の既定 (名前の幅 + 8) では、短い "FXfit" の名前の場所が 60 px に届かず、製品版で名前が出ない (D-011)
    : header (headerOptions()),
      waveform (p),
      timeline (p),
      length (p.apvts, ids::length, { "1/4", "1/2", "1", "2", "4", "8" }, "LENGTH (BARS)"),
      // 画面の並びは Original / Stretch / Repitch。パラメーターの値は Original = 2、Stretch = 0、Repitch = 1 (互換のため)
      mode (p.apvts, ids::mode, { "Original", "Stretch", "Repitch" }, "MODE",
            { static_cast<int> (PlayMode::original), static_cast<int> (PlayMode::stretch), static_cast<int> (PlayMode::repitch) }),
      reverse (p.apvts, ids::reverse, "Reverse"),
      fadeIn (p.apvts, ids::fadeIn, "Fade In"),
      pitch (p.apvts, ids::pitch, "Pitch"),
      status ("")
{
    header.drawLogo = logo::drawTileWithMark; // assets/branding と同じマーク。製品名は Kit の標準 (シリーズと共通)
    header.attachOutput (p.apvts, ids::gain); // OUT = Gain (-24..+6 dB)。画面の中には置かない
    header.setExtraComponent (&tempo, 190);

    const auto& t = ui::themeOf (*this);
    for (auto* l : { &info, &startLabel, &endLabel, &rangeLabel })
        ui::styleLabel (*l, 13.0f, t.text);
    ui::styleLabel (rangeLabel, 12.0f, t.textSecondary, juce::Justification::centredRight);
    ui::styleLabel (modeNote, 12.0f, t.textSecondary);
    for (auto* l : { &fadeInNote, &pitchNote })
        ui::styleLabel (*l, 10.5f, t.textSecondary, juce::Justification::centred);
    fadeIn.slider.setTooltip ("Original: when the selection is longer than Length and its start is cut, fade in over this share of the sound "
                       "instead (0 % = cut)");

    detectOnset.setTooltip ("Move the marker where playback starts (START, or END when Reverse) to where the sound begins");
    detectPeak.setTooltip ("Move the marker where playback ends (END, or START when Reverse) just after the loudest peak");
    reset.setTooltip ("Use the whole file (START at the beginning, END at the end)");
    preview.setTooltip ("Play once at the host's tempo; press again to stop");

    for (auto* c : std::initializer_list<juce::Component*> { &header, &open, &clear, &preview, &info, &waveform, &timeline, &startLabel,
                                                             &endLabel, &rangeLabel, &detectOnset, &detectPeak, &reset, &length, &mode,
                                                             &reverse, &fadeIn, &pitch, &modeNote, &fadeInNote, &pitchNote, &status })
        addAndMakeVisible (*c);
    setSize (baseWidth, baseHeight);
}

void Editor::Content::paint (juce::Graphics& g)
{
    const auto& t = ui::themeOf (*this);
    g.fillAll (t.background);
    ui::paintPanel (g, playPanel, t, "Play");
}

void Editor::Content::resized()
{
    auto r = getLocalBounds();
    header.setBounds (r.removeFromTop (ui::Header::height));
    r.reduce (12, 8);

    status.setBounds (r.removeFromBottom (22));
    r.removeFromBottom (4);
    playPanel = r.removeFromBottom (112);
    r.removeFromBottom (6);

    // サンプルの行
    auto row = r.removeFromTop (30);
    open.setBounds (row.removeFromLeft (84));
    row.removeFromLeft (6);
    clear.setBounds (row.removeFromLeft (64));
    preview.setBounds (row.removeFromRight (96));
    row.removeFromRight (8);
    row.removeFromLeft (10);
    info.setBounds (row);
    r.removeFromTop (6);

    // 波形、印の行、タイムライン (下から)
    timeline.setBounds (r.removeFromBottom (TimelineView::preferredHeight));
    r.removeFromBottom (4);
    auto markers = r.removeFromBottom (28);
    r.removeFromBottom (4);
    waveform.setBounds (r);

    startLabel.setBounds (markers.removeFromLeft (140));
    endLabel.setBounds (markers.removeFromLeft (140));
    detectOnset.setBounds (markers.removeFromLeft (108).reduced (0, 2));
    markers.removeFromLeft (6);
    detectPeak.setBounds (markers.removeFromLeft (100).reduced (0, 2));
    markers.removeFromLeft (6);
    reset.setBounds (markers.removeFromLeft (88).reduced (0, 2));
    rangeLabel.setBounds (markers);

    // Play
    auto area = ui::panelContent (playPanel);
    const int controlsY = area.getY() + 2;
    length.setBounds (area.getX(), controlsY, 280, ParamSegments::preferredHeight);
    mode.setBounds (length.getRight() + 24, controlsY, 260, ParamSegments::preferredHeight);
    reverse.setBounds (mode.getRight() + 20, controlsY + ParamSegments::captionHeight + 4, 104, ParamSegments::controlHeight);
    pitch.setDialSize (ui::knobSize::S);
    pitch.setTopLeftPosition (area.getRight() - pitch.getWidth(), area.getY() - 6);
    fadeIn.setDialSize (ui::knobSize::S);
    fadeIn.setTopLeftPosition (pitch.getX() - fadeIn.getWidth() - 10, area.getY() - 6);
    // 使えないノブの説明: そのノブの真下 (パネルの枠の内側)
    const int noteY = pitch.getBottom() - 1, noteH = playPanel.getBottom() - 2 - noteY;
    fadeInNote.setBounds (fadeIn.getBounds().getCentreX() - 36, noteY, 72, noteH);
    pitchNote.setBounds (pitch.getBounds().getCentreX() - 36, noteY, 72, noteH);
    modeNote.setBounds (length.getX(), mode.getBottom() + 6, fadeIn.getX() - 8 - length.getX(), 18);
}

Editor::Editor (Processor& p)
    : juce::AudioProcessorEditor (p),
      product (p),
      lookAndFeel (theme()),
      content (p)
{
    setLookAndFeel (&lookAndFeel);
    addAndMakeVisible (content);

    content.header.setOnLogoClicked ([this] { showAbout(); }); // ロゴと製品名: About を開く
    content.open.onClick = [this] { chooseFile(); };
    content.clear.onClick = [this] { product.clearSample(); };
    content.preview.onClick = [this] { product.togglePreview(); };
    content.detectOnset.onClick = [this] { product.detect (Processor::Detect::onset); };
    content.detectPeak.onClick = [this] { product.detect (Processor::Detect::peak); };
    content.reset.onClick = [this] {
        if (const auto s = product.sample())
            product.setSelection ({ 0, s->frames });
    };
    product.addChangeListener (this);
    notReadyShown = product.engineStatus().stretchNotReadyTriggers.load();
    outOfRangeShown = product.engineStatus().stretchOutOfRangeTriggers.load();
    abnormalShown = product.engineStatus().abnormalOutputs.load();
    noticeShown = product.loadStatus().noticeSerial;

    // キーを受け取るのは文字の入力欄だけ。ほかの部品がフォーカスを受け取ったら content へ移す (キーはホストへ渡る)
    focusGuard = std::make_unique<ui::KeyboardFocusGuard> (*this, content);

    ui::configureResize (*this, { baseWidth, baseHeight, 0.7f, 2.0f, true });
    setSize (baseWidth, baseHeight);
    refreshSample();
    timerCallback();
    startTimerHz (30);
}

void Editor::showAbout (ui::FetchFunction fetch)
{
    // 中身 (基準の大きさ) の上に重ねる。通信は、About の Check for Updates を押したときだけ (開いただけではしない)
    about.show (content, productInfo (product.wrapperType), logo::drawTileWithMark, std::move (fetch));
}

Editor::~Editor()
{
    about.close(); // 確認中なら、その結果は捨てられる
    stopTimer();
    product.removeChangeListener (this);
    focusGuard.reset();
    setLookAndFeel (nullptr);
}

void Editor::paint (juce::Graphics& g) { g.fillAll (lookAndFeel.theme().background); }

void Editor::resized() { ui::layoutScaled (content, getLocalBounds(), baseWidth, baseHeight); }

void Editor::chooseFile()
{
    chooser = std::make_unique<juce::FileChooser> ("Open a sample", juce::File(), "*.wav;*.wave;*.aif;*.aiff");
    juce::Component::SafePointer<Editor> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe] (const juce::FileChooser& fc) {
        if (safe == nullptr) return;
        const auto file = fc.getResult();
        if (file != juce::File())
            safe->product.loadSample (file);
    });
}

void Editor::refreshMarkers()
{
    const auto s = product.sample();
    const auto sel = product.selection();
    const bool has = s != nullptr;
    const double rate = has ? s->sampleRate : 0.0;
    content.startLabel.setText (has ? "START  " + secondsText (sel.start, rate) : "START  -", juce::dontSendNotification);
    content.endLabel.setText (has ? "END  " + secondsText (sel.end, rate) : "END  -", juce::dontSendNotification);
    content.rangeLabel.setText (has ? "Selection  " + secondsText (sel.length(), rate) : juce::String(), juce::dontSendNotification);
    for (auto* b : { &content.detectOnset, &content.detectPeak, &content.reset })
        b->setEnabled (has);
}

void Editor::refreshMode()
{
    const auto mode = playModeFromParameter (juce::roundToInt (product.apvts.getRawParameterValue (ids::mode)->load()));
    const bool stretch = mode == PlayMode::stretch;
    const bool original = mode == PlayMode::original;
    content.pitch.setEnabled (stretch);   // Pitch は Stretch のときだけ (Original・Repitch では効かない)
    content.fadeIn.setEnabled (original); // Fade In は Original のときだけ (切り詰めたときに効く)
    content.fadeInNote.setText (original ? juce::String() : "Original only", juce::dontSendNotification);
    content.pitchNote.setText (stretch ? juce::String() : "Stretch only", juce::dontSendNotification);

    const auto& t = ui::themeOf (content);
    juce::String text;
    juce::Colour colour = t.textSecondary;
    if (stretch)
    {
        const auto st = product.stretchStatus();
        const auto ratio = "x" + juce::String (st.ratio, 2);
        if (! st.wanted)
            text = {};
        else if (st.range == StretchRange::tooShort)
            text = "Too short to stretch (at least 64 frames). Notes are not played.", colour = t.bad;
        else if (st.range == StretchRange::tooFast || st.range == StretchRange::tooSlow)
            text = "Stretch " + ratio + " is out of range (x" + juce::String (stretchLimits::minRatio, 2) + " to x"
                 + juce::String (stretchLimits::maxRatio, 2) + "). Notes are not played: change Length or the selection.",
            colour = t.bad;
        else if (st.range == StretchRange::tooLarge)
            text = "The stretched sound would be too long. Notes are not played.", colour = t.bad;
        else if (st.failed)
            text = "Stretch failed for these settings. Notes are not played.", colour = t.bad;
        else if (st.ready)
            text = "Stretch ready  " + ratio, colour = t.good;
        else if (st.provisional)
            text = "Preparing stretch " + ratio + "...  meanwhile notes play the previous stretch, fitted to the length", colour = t.warn;
        else
            text = "Preparing stretch " + ratio + "...  notes are silent until it is ready", colour = t.warn;
    }
    content.modeNote.setText (text, juce::dontSendNotification);
    content.modeNote.setColour (juce::Label::textColourId, colour);
}

void Editor::refreshSample()
{
    const auto st = product.loadStatus();
    const auto s = product.sample();
    auto& status = content.status;

    if (st.error.isNotEmpty())
    {
        if (st.error != shownError)
            status.show (st.error, ui::StatusLine::Tone::error, 0);
    }
    else if (st.loading)
    {
        status.show ("Loading " + st.loadingName + "...", ui::StatusLine::Tone::info, 0);
    }
    else if (s != nullptr && st.fileName != shownFile)
    {
        status.show ("Loaded " + st.fileName, ui::StatusLine::Tone::good, 4000);
    }
    else if (shownLoading || shownError.isNotEmpty())
    {
        status.clear(); // 読み込みが終わった (結果を捨てた)、エラーが消えた
    }
    if (st.noticeSerial != noticeShown)
    {
        noticeShown = st.noticeSerial;
        if (st.notice.isNotEmpty() && st.error.isEmpty())
            status.show (st.notice, ui::StatusLine::Tone::info, 5000);
    }
    shownError = st.error;
    shownLoading = st.loading;
    shownFile = st.fileName;

    content.info.setText (s != nullptr ? sampleInfoText (*s) : juce::String ("No sample"), juce::dontSendNotification);
    content.info.setColour (juce::Label::textColourId, s != nullptr ? ui::themeOf (content).text : ui::themeOf (content).textSecondary);
    content.clear.setEnabled (s != nullptr || st.withheld); // 大きすぎて鳴らさない素材も、Clear で外せる (D-017)
    content.preview.setEnabled (s != nullptr);
    refreshMarkers();
    refreshMode();
    content.waveform.refresh();
    content.timeline.refresh();
}

void Editor::timerCallback()
{
    const auto& es = product.engineStatus();
    content.header.setMeter (product.outputPeak (0), product.outputPeak (1));
    // 鳴っているのが今のサンプルのときだけ Stop (Clear・復元の失敗の後は、オーディオが止まっていても Preview に戻す)
    const auto current = product.sample();
    const bool playing = current != nullptr && es.playing.load() && es.playingSerial.load() == current->serial;
    content.preview.setButtonText (playing ? "Stop" : "Preview");

    // ホストのテンポと拍子 (ホストがくれなければ、使っている値と、その旨)
    const bool fromHost = es.tempoFromHost.load() && es.timeSigFromHost.load();
    tempoText = juce::String (es.bpm.load(), 1) + " BPM  " + juce::String (es.numerator.load()) + "/" + juce::String (es.denominator.load());
    content.tempo.setCaption (fromHost ? "Host tempo" : "No host tempo, using");
    content.tempo.setValueText (tempoText);
    content.tempo.setTone (fromHost ? ui::ValueReadout::Tone::normal : ui::ValueReadout::Tone::warn);

    refreshMode();
    const auto notReady = es.stretchNotReadyTriggers.load(), outOfRange = es.stretchOutOfRangeTriggers.load();
    if (notReady != notReadyShown)
    {
        notReadyShown = notReady;
        content.status.show ("A note was not played: Stretch is still preparing", ui::StatusLine::Tone::info, 5000);
    }
    if (outOfRange != outOfRangeShown)
    {
        outOfRangeShown = outOfRange;
        content.status.show ("A note was not played: Stretch is out of range for these settings", ui::StatusLine::Tone::error, 5000);
    }

    if (const auto abnormal = es.abnormalOutputs.load(); abnormal != abnormalShown)
    {
        abnormalShown = abnormal;
        content.status.show ("The sound was stopped: its level was abnormal", ui::StatusLine::Tone::error, 5000);
    }

    refreshMarkers();
    content.waveform.refresh();
    content.timeline.refresh();
}
} // namespace fxfit
