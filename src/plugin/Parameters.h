// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit のパラメーターと状態の形式。ここにあるものは、公開したら互換性の一部 (AGENTS.md「互換性の規則」):
//   - パラメーターの ID・登録順・範囲・既定値・versionHint・選択肢 (tests/expected_parameters.txt が固定する)
//   - 状態のルート名 (stateRoot) と版 (stateVersion)。形式を変えるときは版を上げ、StateFormat::migrate で古い版を読む
//
// FXfit は、製品のプリセット機能を持たない (利用者の決定 2026-12-08。docs/DECISIONS.md)。共通プリセット管理基盤
// (PresetLibrary・PresetSession・UserData・共通ブラウザー・.cheebowpreset) は使わず、共通の状態の基盤 (PluginState) だけを使う。
// DAW のプリセットは、ふつうの状態の保存で扱う。
#pragma once

#include <cheebow/audio/plugin/Parameters.h>
#include <cheebow/audio/plugin/PluginState.h>

#include <span>

namespace fxfit
{
namespace ids
{
    inline constexpr const char* length = "play.length";   // 1/4, 1/2, 1, 2, 4, 8 Bars
    inline constexpr const char* mode = "play.mode";       // 値: Stretch = 0、Repitch = 1、Original = 2 (既定)
    inline constexpr const char* reverse = "play.reverse";
    inline constexpr const char* gain = "out.gain";        // -24..+6 dB
    inline constexpr const char* pitch = "play.pitch";     // -12..+12 半音 (Stretch のときだけ効く)
    inline constexpr const char* fadeIn = "play.fadeIn";   // 0..100 % (Original で先頭を切り詰めたときだけ効く。D-011)
}

inline constexpr int stateVersion = 1;
inline constexpr const char* stateRoot = "FXFIT_STATE";

/** パラメーターの表。ID・登録順・範囲・versionHint は互換性の一部 (tests/expected_parameters.txt)。 */
std::span<const cheebow::audio::ParameterDescriptor> parameterTable();
/** DAW の状態の形式 (ルート stateRoot、stateVersion)。 */
const cheebow::audio::plugin::StateFormat& stateFormat();
} // namespace fxfit
