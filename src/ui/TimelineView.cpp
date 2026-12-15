// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ui/TimelineView.h"

namespace fxfit
{
namespace ui = cheebow::audio::ui;

namespace
{
constexpr float textRow = 16.0f;

juce::String seconds (double s) { return juce::String (s, 3) + " s"; }

juce::String lengthName (double bars)
{
    if (bars < 1.0)
        return (bars < 0.375 ? "1/4" : "1/2") + juce::String (" Bar");
    return juce::String (juce::roundToInt (bars)) + (bars > 1.0 ? " Bars" : " Bar");
}
} // namespace

TimelineView::TimelineView (Processor& p) : product (p)
{
    setOpaque (false);
    setInterceptsMouseClicks (false, false); // 表示だけ
}

void TimelineView::refresh()
{
    const auto s = product.sample();
    const auto sel = product.selection();
    const auto& es = product.engineStatus();
    Model m;
    m.hasSample = s != nullptr;
    m.mode = playModeFromParameter (juce::roundToInt (product.apvts.getRawParameterValue (ids::mode)->load()));
    m.reverse = product.apvts.getRawParameterValue (ids::reverse)->load() > 0.5f;
    m.fadeIn = juce::jlimit (0.0, 1.0, product.apvts.getRawParameterValue (ids::fadeIn)->load() / 100.0);
    m.numerator = es.numerator.load();
    m.denominator = es.denominator.load();
    m.bpm = es.bpm.load();
    m.lengthQn = lengthInQuarterNotes (juce::roundToInt (product.apvts.getRawParameterValue (ids::length)->load()),
                                       { m.numerator, m.denominator });
    if (s != nullptr)
    {
        m.plan = planPlayback (m.mode, clampSelection (sel, s->frames).length(), s->sampleRate, m.lengthQn, m.bpm);
        if (es.playing.load (std::memory_order_acquire) && es.playingSerial.load() == s->serial)
            m.progress = es.frameProgress.load();
        // 終点の後に続く素材: 再生の向きで END (Reverse なら START) の先
        const auto c = clampSelection (sel, s->frames);
        const auto tailFrames = m.reverse ? c.start : s->frames - c.end;
        const double scale = m.mode == PlayMode::original ? 1.0 : m.plan.ratio;
        if (s->sampleRate > 0.0 && tailFrames > 0)
            m.tailSeconds = static_cast<double> (tailFrames) / s->sampleRate * scale;
    }
    else
    {
        m.plan = planPlayback (m.mode, 0, 0.0, m.lengthQn, m.bpm);
    }

    const auto same = [] (double a, double b) { return std::abs (a - b) <= 0.0; };
    const bool changed = s != shown || ! (sel == selection) || m.hasSample != model.hasSample || m.mode != model.mode
                      || m.reverse != model.reverse || m.numerator != model.numerator || m.denominator != model.denominator
                      || ! same (m.bpm, model.bpm) || ! same (m.lengthQn, model.lengthQn) || ! same (m.progress, model.progress)
                      || ! same (m.tailSeconds, model.tailSeconds) || ! same (m.fadeIn, model.fadeIn);
    shown = s;
    selection = sel;
    model = m;
    if (changed)
        repaint();
}

juce::Range<double> TimelineView::soundRange() const noexcept
{
    if (! model.hasSample || model.plan.frameSeconds <= 0.0)
        return {};
    if (model.mode == PlayMode::original)
        return { juce::jlimit (0.0, 1.0, model.plan.waitSeconds / model.plan.frameSeconds), 1.0 };
    return { 0.0, 1.0 };
}

juce::Range<double> TimelineView::tailRange() const noexcept
{
    if (! model.hasSample || model.tailSeconds <= 0.0 || model.plan.frameSeconds <= 0.0)
        return {};
    // 終点の後ろの幅が表す時間 (枠と同じ尺度)
    const double zoneSeconds = model.plan.frameSeconds * tailFraction / (1.0 - tailFraction);
    const double shown = std::min (1.0, model.tailSeconds / zoneSeconds);
    return { 1.0 - tailFraction, 1.0 - tailFraction + tailFraction * shown };
}

double TimelineView::fadeInSeconds() const noexcept
{
    // エンジンと同じ: 1 フレーム以上切り詰めたときだけ、鳴る長さの割合
    if (! model.hasSample || model.mode != PlayMode::original || model.fadeIn <= 0.0 || shown == nullptr
        || model.plan.trimmedSeconds * shown->sampleRate < 1.0)
        return 0.0;
    return model.fadeIn * model.plan.soundSeconds;
}

juce::String TimelineView::summaryText() const
{
    if (! model.hasSample)
        return {};
    const auto& p = model.plan;
    if (model.mode == PlayMode::original)
    {
        juce::String t = "Original speed  ";
        if (p.waitSeconds > 0.0005)
            return t + "waits " + seconds (p.waitSeconds) + ", plays " + seconds (p.soundSeconds);
        if (p.trimmedSeconds > 0.0005 && fadeInSeconds() > 0.0)
            return t + "first " + seconds (p.trimmedSeconds) + " cut, fades in over " + seconds (fadeInSeconds());
        if (p.trimmedSeconds > 0.0005)
            return t + "first " + seconds (p.trimmedSeconds) + " of the selection cut";
        return t + "fits the length";
    }
    juce::String t = (model.mode == PlayMode::stretch ? "Stretch  x" : "Repitch  x") + juce::String (p.ratio, 2) + "  "
                   + seconds (p.selectionSeconds) + " -> " + seconds (p.frameSeconds);
    if (model.mode == PlayMode::repitch && p.ratio > 0.0)
    {
        const double st = -12.0 * std::log2 (p.ratio);
        t << "  " << (st >= 0.0 ? "+" : "") << juce::String (st, 1) << " st";
    }
    return t;
}

juce::Rectangle<float> TimelineView::barArea() const
{
    return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (textRow + 2.0f).withTrimmedBottom (2.0f);
}

juce::Rectangle<float> TimelineView::frameArea() const
{
    const auto all = barArea();
    return model.hasSample ? all.withWidth (all.getWidth() * static_cast<float> (1.0 - tailFraction)) : all;
}

void TimelineView::drawWave (juce::Graphics& g, juce::Rectangle<float> area, std::int64_t fromFrame, std::int64_t toFrame,
                             bool reversed, juce::Colour colour) const
{
    if (shown == nullptr || shown->peaks.buckets <= 0 || toFrame <= fromFrame || area.getWidth() < 1.0f)
        return;
    const auto& pk = shown->peaks;
    const double frames = static_cast<double> (shown->frames);
    const double perBucket = frames / static_cast<double> (pk.buckets);
    const int width = juce::roundToInt (area.getWidth());
    const float mid = area.getCentreY(), half = area.getHeight() * 0.5f - 1.0f;
    g.setColour (colour);
    for (int x = 0; x < width; ++x)
    {
        // 左から右へ時間が進む: Reverse なら、範囲の後ろから読む
        const double a = static_cast<double> (x) / width, b = static_cast<double> (x + 1) / width;
        const double fa = reversed ? 1.0 - b : a, fb = reversed ? 1.0 - a : b;
        const double from = static_cast<double> (fromFrame) + fa * static_cast<double> (toFrame - fromFrame);
        const double to = static_cast<double> (fromFrame) + fb * static_cast<double> (toFrame - fromFrame);
        auto b0 = static_cast<std::int64_t> (from / perBucket), b1 = static_cast<std::int64_t> (std::ceil (to / perBucket));
        b0 = juce::jlimit<std::int64_t> (0, pk.buckets - 1, b0);
        b1 = juce::jlimit<std::int64_t> (b0 + 1, pk.buckets, b1);
        float lo = 0.0f, hi = 0.0f;
        for (std::size_t c = 0; c < pk.minimum.size(); ++c)
            for (auto i = b0; i < b1; ++i)
            {
                lo = std::min (lo, pk.minimum[c][static_cast<std::size_t> (i)]);
                hi = std::max (hi, pk.maximum[c][static_cast<std::size_t> (i)]);
            }
        const float y0 = mid - juce::jlimit (0.0f, 1.0f, hi) * half, y1 = mid - juce::jlimit (-1.0f, 0.0f, lo) * half;
        g.fillRect (area.getX() + static_cast<float> (x), y0, 1.0f, std::max (1.0f, y1 - y0));
    }
}

void TimelineView::paint (juce::Graphics& g)
{
    const auto& t = ui::themeOf (*this);
    const auto bounds = getLocalBounds().toFloat();
    const auto whole = barArea();
    const auto area = frameArea();

    // 上の行: Length と、モードの情報
    g.setFont (t.font (11.5f, true));
    g.setColour (t.textSecondary);
    const auto top = bounds.reduced (8.0f, 0.0f).withHeight (textRow);
    const double bars = model.lengthQn * model.denominator / (4.0 * std::max (1, model.numerator));
    g.drawText ("TIMELINE  " + lengthName (bars) + "  " + seconds (model.plan.frameSeconds), top, juce::Justification::centredLeft);
    g.setFont (t.font (11.5f, false));
    g.setColour (t.text);
    g.drawText (summaryText(), top, juce::Justification::centredRight);

    const auto background = t.panel.darker (0.2f);
    g.setColour (background);
    g.fillRoundedRectangle (whole, 3.0f);

    // 小節・拍の目盛り (終点の後ろにも、同じ間隔で薄く続ける)
    const double beats = model.lengthQn * model.denominator / 4.0;
    const int beatCount = juce::jmax (1, static_cast<int> (std::llround (beats)));
    const float beatWidth = area.getWidth() / static_cast<float> (beatCount);
    for (int i = 0;; ++i)
    {
        const float x = area.getX() + beatWidth * static_cast<float> (i);
        if (x > whole.getRight() - 1.0f)
            break;
        const bool after = i > beatCount;
        const bool bar = i % juce::jmax (1, model.numerator) == 0;
        g.setColour (t.textSecondary.withAlpha ((bar ? 0.55f : 0.25f) * (after ? 0.5f : 1.0f)));
        g.fillRect (x - 0.5f, area.getY(), 1.0f, bar ? area.getHeight() : area.getHeight() * 0.35f);
    }

    if (model.hasSample && shown != nullptr)
    {
        const auto range = soundRange();
        const auto sound = area.withX (area.getX() + area.getWidth() * static_cast<float> (range.getStart()))
                               .withWidth (area.getWidth() * static_cast<float> (range.getLength()));
        const auto sel = clampSelection (selection, shown->frames);
        std::int64_t from = sel.start, to = sel.end;
        if (model.mode == PlayMode::original && model.plan.trimmedSeconds > 0.0)
        {
            // 再生の向きの先頭を切り詰めた残り (元の速さで枠に収まる部分)
            const auto keep = juce::jlimit<std::int64_t> (1, sel.length(), std::llround (model.plan.frameSeconds * shown->sampleRate));
            if (model.reverse) to = sel.start + keep;
            else from = sel.end - keep;
        }
        g.setColour (t.accent.withAlpha (0.12f));
        g.fillRect (sound);
        const bool approximate = model.mode == PlayMode::stretch;
        drawWave (g, sound.reduced (0.0f, 2.0f), from, to, model.reverse, t.accent.withAlpha (approximate ? 0.45f : 0.85f));

        g.setFont (t.font (10.5f, false));
        if (approximate)
        {
            g.setColour (t.textSecondary);
            g.drawText ("approximate (original waveform)", sound.reduced (4.0f, 1.0f), juce::Justification::bottomLeft);
        }
        if (range.getStart() > 0.0)
        {
            // 待ちの区間: 斜線
            const auto wait = area.withRight (sound.getX());
            g.saveState();
            g.reduceClipRegion (wait.toNearestInt());
            g.setColour (t.textSecondary.withAlpha (0.22f));
            for (float x = wait.getX() - wait.getHeight(); x < wait.getRight(); x += 7.0f)
                g.drawLine (x, wait.getBottom(), x + wait.getHeight(), wait.getY(), 1.0f);
            g.restoreState();
            if (wait.getWidth() > 70.0f)
            {
                g.setColour (t.textSecondary);
                g.drawText ("wait " + seconds (model.plan.waitSeconds), wait, juce::Justification::centred);
            }
        }
        if (model.mode == PlayMode::original && model.plan.trimmedSeconds > 0.0)
        {
            if (const double fade = fadeInSeconds(); fade > 0.0 && model.plan.frameSeconds > 0.0)
            {
                // フェードイン: 曲線 (2 乗。エンジンと同じ) の上を暗く覆い、線を引く
                const float w = area.getWidth() * static_cast<float> (fade / model.plan.frameSeconds);
                const auto f = sound.withWidth (juce::jmin (w, sound.getWidth()));
                juce::Path curve, cover;
                cover.startNewSubPath (f.getX(), f.getY());
                constexpr int steps = 32;
                for (int i = 0; i <= steps; ++i)
                {
                    const float x = static_cast<float> (i) / steps;
                    const juce::Point<float> pt (f.getX() + f.getWidth() * x, f.getBottom() - f.getHeight() * x * x);
                    if (i == 0) curve.startNewSubPath (pt);
                    else curve.lineTo (pt);
                    cover.lineTo (pt);
                }
                cover.lineTo (f.getRight(), f.getY());
                cover.closeSubPath();
                g.setColour (background.withAlpha (0.6f));
                g.fillPath (cover);
                g.setColour (t.accent);
                g.strokePath (curve, juce::PathStrokeType (1.5f));
            }
            // 切り詰め: 左端のぎざぎざと、その長さ
            juce::Path zig;
            const float x = sound.getX() + 1.0f;
            zig.startNewSubPath (x, sound.getY());
            for (float y = sound.getY(); y < sound.getBottom(); y += 6.0f)
            {
                zig.lineTo (x + 4.0f, y + 3.0f);
                zig.lineTo (x, std::min (sound.getBottom(), y + 6.0f));
            }
            g.setColour (t.warn);
            g.strokePath (zig, juce::PathStrokeType (1.5f));
            g.drawText ("cut " + seconds (model.plan.trimmedSeconds), sound.reduced (10.0f, 1.0f), juce::Justification::topLeft);

        }
    }

    if (model.hasSample && shown != nullptr)
    {
        // 終点の後に続く素材 (鳴らない): 枠と同じ時間の尺度で暗く。入りきらなければ右端で薄れる
        const auto zone = whole.withLeft (area.getRight());
        const auto tr = tailRange();
        if (! tr.isEmpty())
        {
            const auto tail = whole.withX (whole.getX() + whole.getWidth() * static_cast<float> (tr.getStart()))
                                  .withWidth (whole.getWidth() * static_cast<float> (tr.getLength()));
            const auto sel = clampSelection (selection, shown->frames);
            const auto available = model.reverse ? sel.start : shown->frames - sel.end;
            const double visible = tr.getLength() / tailFraction; // 0..1: 見えている割合 (の、終点の後ろの幅に対する)
            const double zoneSeconds = model.plan.frameSeconds * tailFraction / (1.0 - tailFraction);
            const double scale = model.mode == PlayMode::original ? 1.0 : model.plan.ratio;
            auto frames = scale > 0.0 ? std::llround (visible * zoneSeconds / scale * shown->sampleRate) : available;
            frames = juce::jlimit<std::int64_t> (1, available, frames);
            const auto from = model.reverse ? sel.start - frames : sel.end;
            const auto to = model.reverse ? sel.start : sel.end + frames;
            drawWave (g, tail.reduced (0.0f, 2.0f), from, to, model.reverse, t.textSecondary.withAlpha (0.45f));
            if (model.tailSeconds > zoneSeconds * 1.0001)
            {
                const auto fade = zone.withLeft (zone.getRight() - juce::jmin (28.0f, zone.getWidth() * 0.3f));
                g.setGradientFill (juce::ColourGradient (background.withAlpha (0.0f), fade.getX(), 0.0f, background, fade.getRight(), 0.0f, false));
                g.fillRect (fade);
            }
        }
        if (zone.getWidth() > 50.0f)
        {
            g.setFont (t.font (10.5f, false));
            g.setColour (t.textSecondary);
            g.drawText (model.reverse ? "before S" : "after E", zone.reduced (6.0f, 1.0f), juce::Justification::topLeft);
        }
    }

    // 終点
    g.setColour (t.accent);
    g.fillRect (area.getRight() - 2.0f, area.getY(), 2.0f, area.getHeight());

    if (model.progress >= 0.0)
    {
        const float x = area.getX() + area.getWidth() * static_cast<float> (model.progress);
        g.setColour (juce::Colours::white.withAlpha (0.9f));
        g.fillRect (x - 1.0f, area.getY(), 2.0f, area.getHeight());
    }
}
} // namespace fxfit
