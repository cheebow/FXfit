// SPDX-License-Identifier: AGPL-3.0-or-later
// DAW の状態の外側の包み (FXfit 固有のバイナリーコンテナ。docs/DECISIONS.md D-004)。JUCE に依存しない。
//
//   位置  大きさ  内容
//   0     4      "FXFT" (マジック)
//   4     4      包みの版 (uint32、リトルエンディアン)。今は 1
//   8     8      Kit の状態の長さ K (uint64、リトルエンディアン)。1 以上、maxKitStateBytes 以下
//   16    K      Kit の状態 (PluginState: パラメーター + EXTRA の JSON。サンプルの情報・START/END は EXTRA)
//   16+K  8      サンプルの区画の長さ S (uint64、リトルエンディアン)。0 (サンプルなし) か、maxSampleBytes 以下
//   24+K  S      サンプルの区画: 元のオーディオファイル (WAV・AIFF) のバイト列そのもの (案 A)
//   全体の長さは、ちょうど 24 + K + S (後ろに余りがあれば壊れているとみなす)
//
// 音声を Kit の EXTRA (JSON の文字列、XML の中) に入れない理由: 数十 MB の音声を base64 にして JSON と XML で扱うと、文字列の複製が
// 何重にもなる。包みなら、Kit の形式と検証はそのまま使い、音声はバイト列のまま扱える。
// 読み取りは、長さを確かめてから中身を指すだけ (確保しない)。大きすぎる長さの申告は、何も確保せずに断る。
#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace fxfit::container
{
inline constexpr char magic[4] { 'F', 'X', 'F', 'T' };
inline constexpr std::uint32_t version = 1;
inline constexpr std::size_t headerBytes = 16, sampleLengthBytes = 8;
inline constexpr std::uint64_t maxKitStateBytes = 1024 * 1024;               // パラメーターと情報だけ (実際は 1 KB 程度)
inline constexpr std::uint64_t maxSampleBytes = 128ull * 1024 * 1024;        // 読み込みの上限 (limits::maxFileBytes) と同じ
inline constexpr std::uint64_t maxTotalBytes = headerBytes + maxKitStateBytes + sampleLengthBytes + maxSampleBytes;

/** 包みの全体の大きさ。 */
inline std::uint64_t sizeFor (std::uint64_t kitBytes, std::uint64_t sampleBytes) noexcept
{
    return headerBytes + kitBytes + sampleLengthBytes + sampleBytes;
}

/** out (sizeFor の大きさ) に書く。 */
void write (char* out, std::span<const char> kitState, std::span<const char> sample) noexcept;

struct Parsed
{
    bool ok = false;
    std::string error;            // ok でないとき (利用者に見せる短い英文)
    std::span<const char> kitState;
    std::span<const char> sample; // 空ならサンプルなし
};

/** 包みを読む。中身は data を指す (data より長く使わない)。 */
Parsed parse (std::span<const char> data) noexcept;
} // namespace fxfit::container
