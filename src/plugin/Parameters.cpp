// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/Parameters.h"

namespace fxfit
{
// 登録順・ID・範囲・versionHint は互換性の一部。変えるときは tests/expected_parameters.txt も意図して更新する
// (FXFIT_UPDATE_EXPECTED=1 でテストを 1 回実行すると書き直す。差分を確かめてからコミットする)。
// 公開した後は、既存のパラメーターを変えない・消さない・並べ替えない。足すときは末尾に、新しい versionHint で。
// 仕様 §5.3・§8.3: Gain は再生中も効く。ほかは次のノートオンから効く。
std::span<const cheebow::audio::ParameterDescriptor> parameterTable()
{
    using cheebow::audio::choiceParam;
    using cheebow::audio::continuousParam;
    using cheebow::audio::toggleParam;
    // 選択肢の順は engine/PlaybackEngine.h の lengthChoicesInBars・PlayMode と同じ
    static constexpr std::string_view lengths[] { "1/4 Bar", "1/2 Bar", "1 Bar", "2 Bars", "4 Bars", "8 Bars" };
    // Mode の値は互換のため Stretch = 0、Repitch = 1 (P2 までの状態)。Original は末尾に足した (2)。既定は Original (P3 の追加仕様 §2)。
    // 画面の並び (Original / Stretch / Repitch) は、画面の側で値に対応させる (ui/PluginEditor.cpp)。
    static constexpr std::string_view modes[] { "Stretch", "Repitch", "Original" };
    static constexpr cheebow::audio::ParameterDescriptor table[] {
        //               id            name       group     range / choices
        choiceParam     (ids::length,  "Length",  "Play",   lengths, 2),
        choiceParam     (ids::mode,    "Mode",    "Play",   modes, 2),
        toggleParam     (ids::reverse, "Reverse", "Play",   false),
        continuousParam (ids::gain,    "Gain",    "Output", -24.0f, 6.0f,  0.0f, "dB", 0.1f),
        continuousParam (ids::pitch,   "Pitch",   "Play",   -12.0f, 12.0f, 0.0f, "st", 1.0f),
        // 末尾に足した (D-011)。0 % は切り詰め (今までの音)
        continuousParam (ids::fadeIn,  "Fade In", "Play",   0.0f,   100.0f, 0.0f, "%", 1.0f),
    };
    return table;
}

const cheebow::audio::plugin::StateFormat& stateFormat()
{
    static const cheebow::audio::plugin::StateFormat format = [] {
        cheebow::audio::plugin::StateFormat f;
        f.rootTag = stateRoot;
        f.currentVersion = stateVersion;
        f.parameters = parameterTable();
        f.productName = "FXfit";
        return f;
    }();
    return format;
}
} // namespace fxfit
