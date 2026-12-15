// SPDX-License-Identifier: AGPL-3.0-or-later
// Stretch の処理済みデータを作る (P3、docs/DECISIONS.md D-005)。
//
// 移植元: FXtend src/dsp/TimeStretchProcessor.cpp の stretchSample と、src/PluginProcessor.cpp の StretchWorker
// (406fcec32ae779c8388cad4f7aa24c8803292eca、AGPL-3.0、同じ作者)。Rubber Band v4.0.0 のオフライン方式 (study → process)、
// OptionEngineFiner | OptionChannelsTogether、目標の長さを指定、移調も同じ処理で (pitchScale = 2^(半音/12))。
// 変更点:
//   - 実際に出力されたフレーム数を、処理済みデータの長さにする (FXtend は目標の長さまで無音で埋めた。FXfit は無音で埋めない。
//     再生は、その長さを四分音符の位置に合わせて読むので、範囲の最後の音が終点に来る)。
//   - チャンネル数は元のまま (モノラルは 1 チャンネルで処理する)。範囲は 0..1 でなくフレーム (StretchKey)。
//   - 依頼は 1 つ (最新のものが勝つ)。結果を渡す前に、まだ必要かを呼ぶ側が確かめる。
// 遅い処理 (秒の単位) なので、オーディオスレッドでは呼ばない。
#pragma once

#include "engine/PlaybackEngine.h"

#include <juce_core/juce_core.h>

#include <functional>
#include <memory>
#include <mutex>

namespace fxfit
{
struct StretchStats
{
    std::int64_t outputFrames = 0; // 実際に出力されたフレーム数
    double milliseconds = 0.0;
};

/** key の範囲を、key.targetFrames に伸縮する (元のサンプルレート、元のチャンネル数)。serial は結果の SampleData::serial。
    中止されたら、範囲の外なら、確保に失敗したら nullptr。 */
std::shared_ptr<const SampleData> renderStretch (const SampleData& source, const StretchKey& key, std::uint64_t serial,
                                                 const std::function<bool()>& shouldAbort = {}, StretchStats* stats = nullptr);

/** 1 本の低い優先度のスレッドで、Stretch の処理済みデータを作る。新しい依頼は、処理中の古い依頼を中止させる (世代番号)。
    結果は、作ったスレッドで onFinished に渡す (中止されたものは渡さない。失敗は nullptr で渡す)。 */
class StretchWorker final : private juce::Thread
{
public:
    using Callback = std::function<void (std::uint64_t generation, const StretchKey&, std::shared_ptr<const SampleData>, StretchStats)>;

    explicit StretchWorker (Callback onFinished);
    ~StretchWorker() override;

    /** 依頼する (前の依頼は中止)。世代番号を返す。 */
    std::uint64_t request (std::shared_ptr<const SampleData> source, const StretchKey& key, std::uint64_t serial);
    /** 依頼を取り消す (処理中のものも中止)。 */
    void cancel();
    /** 依頼の世代 (最新)。結果の世代がこれと違えば、古い。 */
    std::uint64_t generation() const;
    /** 処理中か、待っている依頼がある。 */
    bool busy() const;

private:
    void run() override;

    Callback callback;
    mutable std::mutex lock;
    std::shared_ptr<const SampleData> pendingSource;
    StretchKey pendingKey;
    std::uint64_t pendingSerial = 0;
    bool hasPending = false, running = false;
    std::uint64_t latest = 0;
};
} // namespace fxfit
