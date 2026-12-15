// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ui/WaveformView.h"

namespace fxfit
{
namespace ui = cheebow::audio::ui;

namespace
{
constexpr float handleStrip = 18.0f;    // 上: START・END の取っ手
constexpr float directionStrip = 20.0f; // 下: 再生の向きと、音が終わる所
constexpr float markerHitWidth = 7.0f;
constexpr float flagWidth = 16.0f;
} // namespace

WaveformView::WaveformView (Processor& p) : product (p)
{
    setOpaque (false);
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);
}

bool WaveformView::isSupportedFile (const juce::File& file)
{
    return file.hasFileExtension ("wav;wave;aif;aiff");
}

void WaveformView::refresh()
{
    const auto s = product.sample();
    const auto sel = product.selection();
    const auto st = product.loadStatus();
    const bool rev = product.apvts.getRawParameterValue (ids::reverse)->load() > 0.5f;

    double position = -1.0;
    const auto& es = product.engineStatus();
    if (s != nullptr && es.playing.load (std::memory_order_acquire) && es.playingSerial.load (std::memory_order_relaxed) == s->serial)
        position = es.sourcePosition.load (std::memory_order_relaxed);

    const bool changed = s != shown || ! (sel == selection) || st.loading != status.loading || st.error != status.error
                      || st.fileName != status.fileName || st.loadingName != status.loadingName || rev != reverse
                      || std::abs (position - playPosition) > 0.0;
    shown = s;
    selection = sel;
    status = st;
    reverse = rev;
    playPosition = position;
    if (changed)
        repaint();
}

juce::Rectangle<float> WaveformView::waveArea() const
{
    return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (handleStrip).withTrimmedBottom (directionStrip);
}

float WaveformView::xForFrame (std::int64_t frame) const
{
    const auto area = waveArea();
    if (shown == nullptr || shown->frames <= 0)
        return area.getX();
    return area.getX() + area.getWidth() * static_cast<float> (static_cast<double> (frame) / static_cast<double> (shown->frames));
}

std::int64_t WaveformView::frameForX (float x) const
{
    const auto area = waveArea();
    if (shown == nullptr || area.getWidth() <= 0.0f)
        return 0;
    const double t = juce::jlimit (0.0, 1.0, static_cast<double> ((x - area.getX()) / area.getWidth()));
    return static_cast<std::int64_t> (std::llround (t * static_cast<double> (shown->frames)));
}

WaveformView::Marker WaveformView::markerAt (juce::Point<float> p) const
{
    if (shown == nullptr)
        return Marker::none;
    const float sx = xForFrame (selection.start), ex = xForFrame (selection.end);
    // 上の取っ手: START は線の右、END は線の左に出す (印が近くても、取っ手で選べる)
    if (p.y < handleStrip)
    {
        if (p.x >= sx && p.x <= sx + flagWidth) return Marker::start;
        if (p.x >= ex - flagWidth && p.x <= ex) return Marker::end;
    }
    // つかめる幅は、画面の上で 8 px 以上 (ウィンドウを 70 % に縮めても、つかみやすいように。P3 の追加仕様 §5)
    const float scale = juce::jmax (0.1f, juce::Component::getApproximateScaleFactorForComponent (this));
    const float hit = juce::jmax (markerHitWidth, 8.0f / scale);
    const float ds = std::abs (p.x - sx), de = std::abs (p.x - ex);
    if (ds > hit && de > hit)
        return Marker::none;
    if (std::abs (ds - de) < 0.5f) // 重なっている: 内側へ向かって動かせる方
        return p.x >= sx ? Marker::start : Marker::end;
    return ds < de ? Marker::start : Marker::end;
}

// ---- 描画 ----
void WaveformView::paint (juce::Graphics& g)
{
    const auto& t = ui::themeOf (*this);
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (t.background.darker (0.25f));
    g.fillRoundedRectangle (bounds, 6.0f);

    if (dropHover)
    {
        g.setColour (t.accent);
        g.drawRoundedRectangle (bounds.reduced (1.0f), 6.0f, 2.0f);
    }

    if (shown == nullptr)
    {
        drawMessage (g, t);
        return;
    }

    const auto area = waveArea();
    const int lanes = shown->numChannels();
    const float laneGap = lanes > 1 ? 6.0f : 0.0f;
    const float laneHeight = (area.getHeight() - laneGap * static_cast<float> (lanes - 1)) / static_cast<float> (lanes);
    for (int c = 0; c < lanes; ++c)
        drawLane (g, { area.getX(), area.getY() + static_cast<float> (c) * (laneHeight + laneGap), area.getWidth(), laneHeight }, c, t);

    drawMarkers (g, area, t);

    if (status.loading)
    {
        g.setColour (t.textSecondary);
        g.setFont (t.font (12.0f));
        g.drawText ("Loading " + status.loadingName + "...", area.reduced (6.0f, 2.0f).removeFromTop (16.0f),
                    juce::Justification::centredRight);
    }
    if (dropHover)
    {
        g.setColour (t.accent);
        g.setFont (t.font (14.0f, true));
        g.drawText ("Drop to load", area, juce::Justification::centred);
    }
}

void WaveformView::drawLane (juce::Graphics& g, juce::Rectangle<float> lane, int channel, const ui::Theme& t) const
{
    const auto& peaks = shown->peaks;
    const auto frames = shown->frames;
    const float mid = lane.getCentreY(), half = lane.getHeight() * 0.5f - 1.0f;

    g.setColour (t.outline.withAlpha (0.6f));
    g.drawHorizontalLine (juce::roundToInt (mid), lane.getX(), lane.getRight());

    if (peaks.buckets > 0 && channel < static_cast<int> (peaks.minimum.size()))
    {
        const auto& lo = peaks.minimum[static_cast<std::size_t> (channel)];
        const auto& hi = peaks.maximum[static_cast<std::size_t> (channel)];
        const int width = juce::jmax (1, juce::roundToInt (lane.getWidth()));
        const auto inside = t.accent, outside = t.textSecondary.withAlpha (0.45f);
        for (int x = 0; x < width; ++x)
        {
            // この列のフレームの範囲と、それを覆うピークの区間
            const auto f0 = static_cast<std::int64_t> (static_cast<double> (x) * static_cast<double> (frames) / width);
            const auto f1 = juce::jmax (f0 + 1, static_cast<std::int64_t> (static_cast<double> (x + 1) * static_cast<double> (frames) / width));
            const auto b0 = juce::jlimit<std::int64_t> (0, peaks.buckets - 1, f0 * peaks.buckets / frames);
            const auto b1 = juce::jlimit<std::int64_t> (b0 + 1, peaks.buckets, (f1 * peaks.buckets + frames - 1) / frames);
            float mn = lo[static_cast<std::size_t> (b0)], mx = hi[static_cast<std::size_t> (b0)];
            for (auto b = b0 + 1; b < b1; ++b)
            {
                mn = juce::jmin (mn, lo[static_cast<std::size_t> (b)]);
                mx = juce::jmax (mx, hi[static_cast<std::size_t> (b)]);
            }
            const auto centre = (f0 + f1) / 2;
            g.setColour (centre >= selection.start && centre < selection.end ? inside : outside);
            const float top = mid - juce::jlimit (-1.0f, 1.0f, mx) * half, bottom = mid - juce::jlimit (-1.0f, 1.0f, mn) * half;
            g.fillRect (lane.getX() + static_cast<float> (x), top, 1.0f, juce::jmax (1.0f, bottom - top));
        }
    }

    if (shown->numChannels() > 1)
    {
        g.setColour (t.textSecondary);
        g.setFont (t.font (11.0f, true));
        g.drawText (channel == 0 ? "L" : "R", lane.withWidth (14.0f).withHeight (14.0f).translated (2.0f, 1.0f), juce::Justification::centred);
    }
}

void WaveformView::drawMarkers (juce::Graphics& g, juce::Rectangle<float> area, const ui::Theme& t) const
{
    const float sx = xForFrame (selection.start), ex = xForFrame (selection.end);
    const auto full = getLocalBounds().toFloat();

    // 範囲の外を暗く
    g.setColour (t.background.withAlpha (0.55f));
    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (area.getX(), area.getY(), sx, area.getBottom()));
    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (ex, area.getY(), area.getRight(), area.getBottom()));

    // 印と取っ手 (START は線の右、END は線の左)
    const auto drawMarker = [&] (float x, bool isStart, bool active) {
        const auto colour = active ? t.text : t.accent.brighter (0.3f);
        g.setColour (colour);
        g.fillRect (x - (active ? 1.0f : 0.5f), full.getY() + 2.0f, active ? 2.0f : 1.0f, area.getBottom() - full.getY() - 2.0f);
        const juce::Rectangle<float> flag (isStart ? x : x - flagWidth, full.getY() + 2.0f, flagWidth, handleStrip - 4.0f);
        g.fillRoundedRectangle (flag, 3.0f);
        g.setColour (t.onAccent);
        g.setFont (t.font (11.0f, true));
        g.drawText (isStart ? "S" : "E", flag, juce::Justification::centred);
    };
    drawMarker (sx, true, hover == Marker::start || dragging == Marker::start);
    drawMarker (ex, false, hover == Marker::end || dragging == Marker::end);

    // 再生の向きと、音が終わる所 (Reverse なら START の側)
    const auto strip = juce::Rectangle<float>::leftTopRightBottom (sx, area.getBottom() + 2.0f, ex, full.getBottom() - 2.0f);
    const float y = strip.getY() + 6.0f;
    const float from = reverse ? ex : sx, to = reverse ? sx : ex;
    g.setColour (reverse ? t.warn : t.accent);
    if (std::abs (to - from) > 14.0f)
        g.drawArrow ({ from, y, to, y }, 1.5f, 8.0f, 8.0f);
    g.fillRect (to - 1.5f, area.getBottom(), 3.0f, strip.getBottom() - area.getBottom()); // 音が終わる印
    g.setFont (t.font (11.0f, true));
    const auto label = juce::String (reverse ? "REVERSE: plays E to S, sound ends at S" : "plays S to E, sound ends at E");
    auto text = juce::Rectangle<float> (area.getX(), y + 1.0f, area.getWidth(), directionStrip - 8.0f);
    g.setColour (t.textSecondary);
    g.drawText (label, reverse ? text.withTrimmedLeft (juce::jmax (0.0f, sx - area.getX() + 6.0f))
                               : text.withRight (juce::jmax (area.getX() + 40.0f, ex - 6.0f)),
                reverse ? juce::Justification::centredLeft : juce::Justification::centredRight, true);

    // 再生位置
    if (playPosition >= 0.0 && shown->frames > 0)
    {
        const float px = area.getX() + area.getWidth() * static_cast<float> (playPosition / static_cast<double> (shown->frames));
        g.setColour (t.text);
        g.fillRect (px - 1.0f, area.getY(), 2.0f, area.getHeight());
    }
}

void WaveformView::drawMessage (juce::Graphics& g, const ui::Theme& t) const
{
    auto area = getLocalBounds().toFloat().reduced (20.0f);
    juce::String headline, detail;
    juce::Colour colour = t.textSecondary;
    if (dropHover)
    {
        headline = "Drop to load";
        colour = t.accent;
    }
    else if (status.loading)
    {
        headline = "Loading " + status.loadingName + "...";
    }
    else if (status.error.isNotEmpty())
    {
        headline = status.error;
        detail = "FXfit is silent until a sample is loaded. Drop a WAV or AIFF file here, or click Open.";
        colour = t.bad;
    }
    else
    {
        headline = "Drop a WAV or AIFF file here, or click Open";
        detail = "One file, mono or stereo, up to 60 seconds";
    }
    g.setColour (colour);
    g.setFont (t.font (15.0f, true));
    g.drawFittedText (headline, area.removeFromTop (area.getHeight() * 0.55f).toNearestInt(), juce::Justification::centredBottom, 3);
    g.setColour (t.textSecondary);
    g.setFont (t.font (12.0f));
    g.drawFittedText (detail, area.withTrimmedTop (6.0f).toNearestInt(), juce::Justification::centredTop, 2);
}

// ---- マウス ----
void WaveformView::mouseMove (const juce::MouseEvent& e)
{
    const auto m = markerAt (e.position);
    setMouseCursor (m != Marker::none ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
    if (m != hover)
    {
        hover = m;
        repaint();
    }
}

void WaveformView::mouseExit (const juce::MouseEvent&)
{
    if (hover != Marker::none && dragging == Marker::none)
    {
        hover = Marker::none;
        repaint();
    }
}

void WaveformView::mouseDown (const juce::MouseEvent& e)
{
    dragging = markerAt (e.position);
    dragAnchorX = e.position.x;
    dragAnchorFrame = dragging == Marker::start ? selection.start : selection.end;
}

void WaveformView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging != Marker::none)
        dragTo (e.position.x, e.mods.isShiftDown());
}

void WaveformView::mouseUp (const juce::MouseEvent&)
{
    dragging = Marker::none;
    repaint();
}

void WaveformView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (shown == nullptr)
        return;
    // 印のダブルクリック: その印を端へ戻す
    switch (markerAt (e.position))
    {
        case Marker::start: product.setSelection ({ 0, selection.end }); break;
        case Marker::end: product.setSelection ({ selection.start, shown->frames }); break;
        case Marker::none: break;
    }
    refresh();
}

void WaveformView::dragTo (float x, bool fine)
{
    if (shown == nullptr)
        return;
    std::int64_t frame;
    if (fine)
    {
        const double framesPerPixel = static_cast<double> (shown->frames) / juce::jmax (1.0f, waveArea().getWidth());
        frame = dragAnchorFrame + static_cast<std::int64_t> (std::llround ((x - dragAnchorX) * framesPerPixel * 0.1));
    }
    else
    {
        frame = frameForX (x);
    }
    // 動かしている印だけを変える (もう片方を押さない)
    auto s = selection;
    if (dragging == Marker::start)
        s.start = juce::jlimit<std::int64_t> (0, s.end - minimumSelectionFrames, frame);
    else
        s.end = juce::jlimit<std::int64_t> (s.start + minimumSelectionFrames, shown->frames, frame);
    product.setSelection (s);
    refresh();
}

// ---- ドロップ ----
bool WaveformView::isInterestedInFileDrag (const juce::StringArray& files) { return ! files.isEmpty(); }

void WaveformView::fileDragEnter (const juce::StringArray&, int, int)
{
    dropHover = true;
    repaint();
}

void WaveformView::fileDragExit (const juce::StringArray&)
{
    dropHover = false;
    repaint();
}

void WaveformView::filesDropped (const juce::StringArray& files, int, int)
{
    dropHover = false;
    repaint();
    if (files.size() != 1)
    {
        product.reportError ("Drop one file at a time (" + juce::String (files.size()) + " files were dropped).");
        return;
    }
    const juce::File file (files[0]);
    if (! isSupportedFile (file))
    {
        product.reportError ("Only WAV and AIFF files can be loaded (" + file.getFileName() + ").");
        return;
    }
    product.loadSample (file);
}
} // namespace fxfit
