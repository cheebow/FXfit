// SPDX-License-Identifier: AGPL-3.0-or-later
// ホストのトランスポートの情報 (ブロックの先頭) を、途切れのない四分音符の時間軸にする。JUCE に依存しない。
//
// 移植元: FXtend src/engine/TransportClock.{h,cpp} (コミット 406fcec32ae779c8388cad4f7aa24c8803292eca、AGPL-3.0、同じ作者)。
// 変更点 (docs/DECISIONS.md の P1):
//   - 代わりの BPM: FXtend の manualBpm パラメーターをやめ、「最後に受け取った有効なホストの BPM、なければ 120」にした (仕様 §6.3)。
//   - 有効な BPM・拍子の判定を足した (NaN・無限大・範囲外は「情報なし」として扱う)。
//   - ブロックを分けて描く仕組み (sampleOffset) は使わないので外した。
#pragma once

namespace fxfit
{
struct TimeSignature
{
    int numerator = 4;
    int denominator = 4;
};

/** ブロックの最初のサンプルでホストが知らせたこと。isPlaying 以外は、ホストによってはない。 */
struct TransportState
{
    bool isPlaying = false;

    bool hasPpq = false;
    double ppq = 0.0;

    bool hasBpm = false;
    double bpm = 120.0;

    bool hasTimeSig = false;
    TimeSignature timeSig;
};

/** 1 つのブロックの音楽の時間。 */
struct BlockTiming
{
    double ppqStart = 0.0;    // サンプル 0 の四分音符の位置
    double qnPerSample = 0.0; // 1 サンプルで進む四分音符
    double bpm = 120.0;
    TimeSignature timeSig;

    bool hostSynced = false;      // ppqStart は再生中のホストから
    bool tempoFromHost = false;   // false: 代わりの BPM (最後の有効な値か 120)
    bool timeSigFromHost = false; // false: 4/4
    bool discontinuity = false;   // 前のブロックからのシーク・ループ・再生開始・停止

    double ppqAt (double sample) const noexcept { return ppqStart + sample * qnPerSample; }
    /** 四分音符の位置が、このブロックの先頭から何サンプル目か (小数)。 */
    double positionOf (double ppq) const noexcept { return (ppq - ppqStart) / qnPerSample; }
};

/** ホストが再生している間は、ホストの PPQ を毎ブロック正とする。停止中 (または PPQ がない) は、試聴と停止中の MIDI のために
    自分で進む。オーディオスレッドだけが使う (確保・待ちなし)。 */
class TransportClock
{
public:
    static constexpr double fallbackBpm = 120.0;
    static constexpr double minBpm = 1.0, maxBpm = 999.0;

    void prepare (double sampleRate) noexcept;
    /** 時間軸を初めからにする。最後の有効な BPM は覚えたまま。 */
    void reset() noexcept;

    BlockTiming beginBlock (const TransportState& state, int numSamples) noexcept;

    static bool isValidBpm (double bpm) noexcept { return bpm >= minBpm && bpm <= maxBpm; } // NaN は false
    static bool isValidTimeSignature (TimeSignature t) noexcept
    {
        return t.numerator >= 1 && t.numerator <= 64 && (t.denominator == 1 || t.denominator == 2 || t.denominator == 4
                                                          || t.denominator == 8 || t.denominator == 16 || t.denominator == 32);
    }

private:
    double sampleRate = 44100.0;
    double lastValidBpm = fallbackBpm;
    double nextPpq = 0.0;     // 次のブロックの最初のサンプルの、予測の位置
    double lastBlockQn = 0.0; // 前のブロックの長さ (そのときのテンポで)
    bool wasSynced = false;
    bool wasPlaying = false;
    bool firstBlock = true;
};
} // namespace fxfit
