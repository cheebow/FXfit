// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit のロゴのマーク (assets/branding の SVG と同じ図形): 音がふくらみ、終点の印でちょうど終わる。
// 製品名は、シリーズの他の製品と同じく Kit のヘッダーの標準 (テーマの太字とアクセントのグラデーション) で描く。
#pragma once

#include <cheebow/audio/ui/Theme.h>

namespace fxfit::logo
{
/** シリーズのタイル (FMLUME・POLYBRISK・SONOVEIL と同じ) の上に、マークを描く。ヘッダーの drawLogo。 */
void drawTileWithMark (juce::Graphics&, juce::Rectangle<float> area, const cheebow::audio::ui::Theme&);
/** マークだけを area の中央に描く (154 × 100 の比)。 */
void drawMark (juce::Graphics&, juce::Rectangle<float> area);
} // namespace fxfit::logo
