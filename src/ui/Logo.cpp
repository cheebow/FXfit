// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ui/Logo.h"


namespace fxfit::logo
{
namespace ui = cheebow::audio::ui;

namespace
{
// マーク: 154 × 100 の格子 (assets/branding/logo-mark.svg)。ふくらむ 7 本の棒 (x, y, 高さ。幅 10) と、終点の印 (幅 8 の線と旗)。
constexpr float bars[7][3] = { { 0, 44, 12 }, { 18, 40, 20 }, { 36, 35, 30 }, { 54, 29, 42 }, { 72, 22, 56 }, { 90, 14, 72 }, { 108, 5, 90 } };
const juce::Colour barStart (0xff3f8cff), barEnd (0xff5fe0a0), endMarker (0xff5fe0a0);

} // namespace

void drawMark (juce::Graphics& g, juce::Rectangle<float> area)
{
    const float scale = juce::jmin (area.getWidth() / 154.0f, area.getHeight() / 100.0f);
    const auto mark = area.withSizeKeepingCentre (154.0f * scale, 100.0f * scale);
    const float x0 = mark.getX(), y0 = mark.getY();

    g.setGradientFill (juce::ColourGradient (barStart, x0, 0.0f, barEnd, x0 + 118.0f * scale, 0.0f, false));
    const float w = juce::jmax (1.5f, 10.0f * scale);
    for (const auto& b : bars)
        g.fillRoundedRectangle (x0 + b[0] * scale, y0 + b[1] * scale, w, juce::jmax (w, b[2] * scale), w * 0.5f);

    g.setColour (endMarker);
    const float line = juce::jmax (1.2f, 8.0f * scale);
    g.fillRoundedRectangle (x0 + 128.0f * scale, y0, line, 100.0f * scale, line * 0.5f);
    g.fillRoundedRectangle (x0 + 128.0f * scale, y0, 26.0f * scale, 22.0f * scale, 4.0f * scale);
}

void drawTileWithMark (juce::Graphics& g, juce::Rectangle<float> area, const ui::Theme& theme)
{
    // シリーズのタイル (FMLUME・POLYBRISK・SONOVEIL の drawLogoMark と同じ: #2a2d4a から背景へのグラデーション、角 0.22)。
    // マークは横 0.17〜0.83 (assets/branding/icon.svg と同じ。docs/BRANDING.md)
    const float size = juce::jmin (area.getWidth(), area.getHeight());
    const auto box = area.withSizeKeepingCentre (size, size);
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff2a2d4a), box.getX(), box.getY(), theme.background, box.getRight(), box.getBottom(), false));
    g.fillRoundedRectangle (box, size * 0.22f);
    drawMark (g, box.reduced (size * 0.17f, 0.0f));
}
} // namespace fxfit::logo
