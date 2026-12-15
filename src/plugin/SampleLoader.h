// SPDX-License-Identifier: AGPL-3.0-or-later
// オーディオファイル (WAV・AIFF、モノラル・ステレオ) を読み、SampleData にする。オーディオスレッドでは使わない
// (ファイル I/O、デコード、確保をする)。読み込みのワーカー (Processor) と、P2 の状態の復元から呼ぶ。
//
// 上限 (仕様 §8.1。仮の製品の設計値で、実測で調整できる): 60 秒以下、かつデコードした float の PCM が 64 MiB 以下。
// ファイルの大きさは 128 MiB まで (状態に元のバイト列を埋め込むため。P2 で見直す)。サンプルレートは 4 kHz〜768 kHz。
//
// 移植元: FXtend src/sample/SampleManager.cpp の loadFile と上限 (406fcec)。変更点: 管理フォルダーへの複製と SHA-256 の参照を
// やめた (状態に埋め込むため)、モノラルを 1 チャンネルのまま保つ、3 チャンネル以上を断る (FXtend は最初の 2 つを使う)、
// 64 MiB の上限、Kit の RegularFileReader でバイト列を読んでからメモリーの上でデコードする、有限でない値を 0 にする。
#pragma once

#include "engine/SampleData.h"

#include <juce_core/juce_core.h>

#include <memory>

namespace fxfit
{
namespace limits
{
    inline constexpr double maxSeconds = 60.0;
    inline constexpr std::int64_t maxDecodedBytes = 64ll * 1024 * 1024;
    inline constexpr std::int64_t maxFileBytes = 128ll * 1024 * 1024;
    inline constexpr double minSampleRate = 4000.0, maxSampleRate = 768000.0;
}

struct LoadResult
{
    std::shared_ptr<const SampleData> data; // 失敗なら nullptr
    juce::String error;                     // 失敗の理由 (利用者に見せる短い英文)
    bool ok() const noexcept { return data != nullptr; }
};

/** ファイルを読んでデコードする。serial は SampleData::serial に入れる番号。 */
LoadResult loadSampleFile (const juce::File& file, std::uint64_t serial);
/** メモリーの上のバイト列 (元のファイルの中身) をデコードする。fileName は表示用。sha256 は、既に計算したもの (状態の復元で
    確かめた値。空なら、ここで計算する)。波形のピークも、ここ (呼んだスレッド) で作る。 */
LoadResult decodeSample (std::string bytes, const juce::String& fileName, std::uint64_t serial, std::string sha256 = {});
/** バイト列の SHA-256 (小文字の 16 進)。 */
std::string sha256Of (const std::string& bytes);
} // namespace fxfit
