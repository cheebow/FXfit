// SPDX-License-Identifier: AGPL-3.0-or-later
// 読み込んだ 1 つのサンプル。作った後は変えない (不変)。JUCE に依存しない。
//
// - 音声は、元のチャンネル数 (1 か 2) のまま、元のサンプルレートの float で持つ (FXtend はモノラルを 2 チャンネルに複製していた。
//   FXfit はモノラルを 1 列で表示し、出力で両側へ配る)。
// - 元のファイルのバイト列 (originalBytes) と、その SHA-256 を、状態への埋め込み (P2、案 A) のために保つ。オーディオスレッドは読まない。
// - 波形の表示用のピーク (peaks) は、デコードと同じスレッド (読み込みのワーカー、状態の復元のスレッド) で作る。画面の描画と
//   オーディオスレッドでは作らない。
// - 所有は shared_ptr (SampleHandoff、画面、状態の保存が持つ)。オーディオスレッドは生のポインターで読むだけで、解放しない。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace fxfit
{
/** 波形の表示用の、区間ごとの最小・最大。区間の数は frames と maxBuckets の小さい方で、区間 i はフレーム
    [i × frames / buckets, (i + 1) × frames / buckets) を表す。 */
struct WaveformPeaks
{
    static constexpr std::int64_t maxBuckets = 8192;
    std::int64_t buckets = 0;
    std::vector<std::vector<float>> minimum, maximum; // チャンネルごと、buckets 個

    std::int64_t firstFrameOf (std::int64_t bucket, std::int64_t frames) const noexcept
    {
        return buckets > 0 ? bucket * frames / buckets : 0;
    }
};

/** Stretch の処理済みデータが、何から作られたか (P3、D-005)。全部が一致したものだけを、そのまま使う。
    sourceSerial は元の SampleData::serial (64 ビット。周回しない)。targetFrames は元のサンプルレートでの目標の長さ。 */
struct StretchKey
{
    std::uint64_t sourceSerial = 0;
    std::int64_t start = 0, end = 0; // 選択範囲 (元のフレーム、半開区間)
    bool reverse = false;            // 逆にしてから伸縮した
    int pitchSemitones = 0;
    std::int64_t targetFrames = 0;

    bool valid() const noexcept { return sourceSerial != 0 && end > start && targetFrames > 0; }
    /** 目標の長さだけが違う (同じ素材・範囲・向き・Pitch)。暫定の再生に使えるかの最初の条件。 */
    bool sameMaterial (const StretchKey& o) const noexcept
    {
        return sourceSerial == o.sourceSerial && start == o.start && end == o.end && reverse == o.reverse && pitchSemitones == o.pitchSemitones;
    }
    bool operator== (const StretchKey&) const = default;
};

struct SampleData
{
    std::vector<std::vector<float>> channels; // 1 か 2。どれも frames 個
    std::int64_t frames = 0;
    double sampleRate = 0.0;
    int bitsPerSample = 0;     // 表示用 (元のファイルの値)
    std::string fileName;      // 表示用 (UTF-8)
    std::string originalBytes; // 元のファイルのバイト列 (状態に埋め込む)
    std::string sha256;        // originalBytes の SHA-256 (小文字の 16 進、64 文字)
    std::uint64_t serial = 0;  // 読み込みごとに違う番号 (同じファイルを読み直しても違う)。0 は使わない
    WaveformPeaks peaks;
    // Stretch の処理済みデータ (StretchRenderer が作る) なら、その鍵。元のサンプルでは valid() でない。
    // 処理済みデータは、元のサンプルレートで、実際に出力されたフレーム数を frames に持つ (無音で埋めない)。
    StretchKey stretch;

    int numChannels() const noexcept { return static_cast<int> (channels.size()); }
    const float* channel (int index) const noexcept { return channels[static_cast<std::size_t> (index < numChannels() ? index : 0)].data(); }
};

/** 元の音声の選択範囲。半開区間 [start, end) のフレーム番号 (仕様 §6.1)。end は最後に鳴るフレームの次の境界。 */
struct Selection
{
    std::int64_t start = 0;
    std::int64_t end = 0;

    std::int64_t length() const noexcept { return end - start; }
    bool operator== (const Selection&) const = default;
};

/** 選択範囲の最小の幅 (フレーム)。仕様 §5.2 の最低 2 フレーム。Stretch の制約 (64 フレーム) は PlaybackEngine.h の stretchLimits。 */
inline constexpr std::int64_t minimumSelectionFrames = 2;

/** frames 個のサンプルに対して、正しい選択範囲にする (逆転・範囲外・短すぎを直す)。frames < 2 なら空。 */
inline Selection clampSelection (Selection s, std::int64_t frames) noexcept
{
    if (frames < minimumSelectionFrames)
        return {};
    auto clamp = [] (std::int64_t v, std::int64_t lo, std::int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); };
    s.start = clamp (s.start, 0, frames - minimumSelectionFrames);
    s.end = clamp (s.end, s.start + minimumSelectionFrames, frames);
    return s;
}

/** 波形のピークを作る (確保と全フレームの走査をする。オーディオスレッドでは呼ばない)。 */
inline WaveformPeaks makePeaks (const std::vector<std::vector<float>>& channels, std::int64_t frames)
{
    WaveformPeaks p;
    p.buckets = frames < WaveformPeaks::maxBuckets ? frames : WaveformPeaks::maxBuckets;
    if (p.buckets <= 0)
        return p;
    for (const auto& c : channels)
    {
        std::vector<float> lo (static_cast<std::size_t> (p.buckets)), hi (static_cast<std::size_t> (p.buckets));
        for (std::int64_t b = 0; b < p.buckets; ++b)
        {
            const auto from = p.firstFrameOf (b, frames), to = p.firstFrameOf (b + 1, frames);
            float mn = c[static_cast<std::size_t> (from)], mx = mn;
            for (auto i = from + 1; i < to; ++i)
            {
                const float v = c[static_cast<std::size_t> (i)];
                mn = v < mn ? v : mn;
                mx = v > mx ? v : mx;
            }
            lo[static_cast<std::size_t> (b)] = mn;
            hi[static_cast<std::size_t> (b)] = mx;
        }
        p.minimum.push_back (std::move (lo));
        p.maximum.push_back (std::move (hi));
    }
    return p;
}
} // namespace fxfit
