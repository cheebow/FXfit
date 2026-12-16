// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit のプロセッサー: 再生エンジン (engine/) と、Kit の仕組み (パラメーター、状態、ホストへの通知、MIDI の読み取り) をつなぐ。
//
// スレッドの約束:
//   - オーディオスレッド (processBlock): パラメーターの atomic、SampleHandoff の atomic、プレビューの atomic を読むだけ。
//     確保・解放・ロック・ファイル I/O・ログ・UI の呼び出しをしない。テスト (Real time: ...) が確保のないことを確かめる。
//   - 読み込み (loadSample): メッセージスレッドから呼ぶ。読み込みとデコードはワーカーのスレッド (loadPool) で行い、成功したものだけを
//     SampleHandoff に公開する (失敗したら、前のサンプルと設定を保つ。仕様 §4.2・§8.1)。後から頼んだ読み込み・Clear・状態の復元が
//     あれば、前の読み込みの結果は捨てる (依頼の番号。loadMutex の下で比べて公開する)。
//   - 状態 (仕様 §8.2、docs/DECISIONS.md D-004): 外側に FXfit の包み (plugin/StateContainer.h)、中に Kit の PluginState
//     (パラメーター + EXTRA にサンプルの情報と START/END) と、元のファイルのバイト列。
//       保存: stateLock の下で、パラメーターと (サンプル、選択範囲) の組を同時に読む。
//       復元: 包み・Kit の状態・サンプルの情報・ハッシュ・デコードの結果を全部確かめてから (ロックの外で、呼んだスレッドで)、
//       ApplyScope の中でパラメーターを適用し、サンプルを公開する。公開のときに依頼の番号を進め、読み込み中のものの結果を捨てる
//       (復元の後に古い読み込みが完了しても、上書きしない)。
//       サンプルを復元できなければ、古いサンプルを鳴らさない: サンプルを外し (無音)、理由を loadStatus().error に出す。
//       パラメーターの部分が読めれば、パラメーターは適用する。
//       理由が「大きすぎる値」だけなら (ほかの検査は全部通った)、原本を withheld に持ち、保存で書き戻す (D-017)。
//   - Stretch (P3、D-005): 処理済みデータは StretchWorker (低い優先度のスレッド 1 本) が作り、stretchHandoff (サンプルと同じ
//     寿命の管理。オーディオスレッドが使い終わるまで手放さない) で渡す。依頼はメッセージスレッドのタイマー (20 Hz) が、今の設定と
//     テンポから必要な鍵を求め、同じ鍵が 120 ms 続いてから出す (ドラッグや連続の変更で依頼を出しすぎない)。新しい依頼は古い処理を
//     中止させる。結果は、依頼がまだ最新で、元のサンプルが同じときだけ公開する。サンプルが変われば (読み込み・Clear・復元) 捨てる。
//     オフラインの処理 (isNonRealtime) では、Stretch のノートオンのあるブロックで、必要な処理済みデータができるまで待つ
//     (最大 offlineStretchTimeoutMs。オーディオスレッドの規則の例外として、オフラインのときだけ。失敗・時間切れは鳴らさず、
//     stretchStatus().offlineFailures に数える)。
//   - Detect Onset・Detect Peak: 読み込みのワーカーで検出し (全フレームを走査するので画面を止めない)、結果は、サンプルが同じとき
//     だけ、動かす側の印に当てはめる (もう片方の印は動かさない)。
//   - 製品のプリセット機能は持たない (docs/DECISIONS.md D-002)。
#pragma once

#include "engine/PlaybackEngine.h"
#include "engine/SampleHandoff.h"
#include "plugin/Parameters.h"
#include "plugin/SampleLoader.h"
#include "plugin/StretchRenderer.h"

#include <cheebow/audio/plugin/ApplyScope.h>

#include <juce_audio_utils/juce_audio_utils.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>

namespace fxfit
{
/** 表示上の製品名 (Dev 版は "FXfit Dev")。 */
inline juce::String productName() { return JucePlugin_Name; }

class Processor final : public juce::AudioProcessor, public juce::ChangeBroadcaster, private juce::Timer
{
    // ほかのどのメンバーより先: 最初に作り、最後に壊す (HostNotifier.h)
    cheebow::audio::plugin::HostNotifier hostNotifier;

public:
    Processor();
    ~Processor() override;

    void addListener (juce::AudioProcessorListener* listener) override { hostNotifier.add (listener); }
    void removeListener (juce::AudioProcessorListener* listener) override { hostNotifier.remove (listener); }

    void prepareToPlay (double sampleRate, int maxBlockSize) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    /** リアルタイム: 確保・ロック・I/O をしない。 */
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; } // 終点の後に音を残さない (仕様 §6.2)

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;
    /** setStateInformation と同じ。結果を返す (空 = 全部を復元した。テスト用)。 */
    juce::String restoreState (const void* data, std::size_t sizeInBytes);

    // ---- サンプル (メッセージスレッド) ----
    /** 読み込みを始める (非同期)。結果は loadStatus() と変更の通知 (ChangeBroadcaster) で分かる。 */
    void loadSample (const juce::File& file);
    /** サンプルを外す (空にする)。読み込み中のものがあれば捨てる。 */
    void clearSample();
    /** 読み込みが終わるまで待つ (テストと、オフラインの処理の準備用)。時間内に終われば true。 */
    bool waitForLoads (int timeoutMilliseconds);
    /** 利用者に見せるエラーを出す (読み込む前に断ったとき。例: 複数のファイルのドロップ)。サンプルは変えない。 */
    void reportError (const juce::String& message);

    struct LoadStatus
    {
        bool loading = false;
        juce::String loadingName; // 読み込み中のファイル
        juce::String fileName;    // 今のサンプル (なければ空)
        juce::String error;       // 最後の読み込み・復元の失敗 (成功したら空)
        juce::String notice;      // 最後の知らせ (検出の結果など)。noticeSerial が変わったら出す
        std::uint64_t noticeSerial = 0;
        bool withheld = false;    // 大きすぎて鳴らさない素材の原本を持っている (状態の保存で書き戻す。D-017)
    };
    LoadStatus loadStatus() const;

    // ---- Detect Onset・Detect Peak (メッセージスレッド。結果は非同期。waitForLoads で待てる) ----
    enum class Detect { onset, peak };
    void detect (Detect kind);

    // ---- Stretch ----
    struct StretchStatus
    {
        bool wanted = false;      // Mode が Stretch で、サンプルがある
        StretchRange range = StretchRange::ok;
        double ratio = 1.0;       // 目標の長さ ÷ 範囲の長さ
        bool ready = false;       // 今の設定の処理済みデータがある
        bool provisional = false; // 目標の長さだけが違う処理済みデータで、暫定で鳴らせる
        bool preparing = false;   // 作っている、または依頼を待っている
        bool failed = false;      // 今の設定の処理に失敗した
        std::uint64_t offlineFailures = 0;
        StretchStats lastRender;  // 最後にできた処理の、出力の長さと時間
    };
    StretchStatus stretchStatus() const;
    /** 今の設定とテンポで必要な処理済みデータを依頼する (ふだんはタイマー)。immediate なら、変更が続くのを待たない。 */
    void updateStretchRequests (bool immediate = false);
    /** 必要な処理済みデータができる (か失敗する) まで待つ (テスト用)。時間内に終われば true。 */
    bool waitForStretch (int timeoutMilliseconds);
    std::shared_ptr<const SampleData> stretchedSample() const { return stretchHandoff.current(); }
    static constexpr int offlineStretchTimeoutMs = 120000;

    std::shared_ptr<const SampleData> sample() const { return handoff.current(); }
    Selection selection() const { return handoff.selection(); }
    /** 選択範囲を変える (サンプルに合わせて直す)。次のノートオンから効く。直した後の値を返す。 */
    Selection setSelection (Selection s);

    // ---- 試聴 (どのスレッドからでも) ----
    /** 止まっていれば 1 回鳴らし、鳴っていれば止める (仕様 §6.4)。次のブロックの先頭で効く。 */
    void togglePreview() noexcept { previewRequests.fetch_add (1, std::memory_order_acq_rel); }

    const EngineStatus& engineStatus() const noexcept { return engine.status(); }
    /** テスト用: 最後に鳴らし始めたボイスの記録と、処理したサンプルの通し番号 (処理の後に、同じスレッドで読む)。 */
    const VoiceRecord& lastVoiceRecord() const noexcept { return engine.lastRecord(); }
    std::int64_t samplesProcessed() const noexcept { return engine.samplesProcessed(); }
    std::size_t retiredSampleCount() const { return handoff.retiredCount() + stretchHandoff.retiredCount(); }
    /** テスト用: 退いたサンプルのうち、オーディオスレッドが参照していないものを今すぐ手放す (ふだんはタイマーで)。 */
    void collectRetiredSamples()
    {
        handoff.collect();
        stretchHandoff.collect();
    }
    std::uint64_t handoffContention() const noexcept { return handoff.contention(); }

    /** 直近のブロックの出力ピーク (リニア)。オーディオスレッドが書き、エディターが読む。 */
    float outputPeak (int channel) const noexcept { return peaks[static_cast<std::size_t> (channel & 1)].load (std::memory_order_relaxed); }

    juce::AudioProcessorValueTreeState apvts;

    static constexpr int maxEventsPerBlock = 1024;

private:
    void timerCallback() override;
    void finishLoad (std::uint64_t request, LoadResult result);
    juce::String describeFailureLocked (const juce::String& message) const; // loadMutex の下で
    void dropStretchLocked();                           // loadMutex の下で: サンプルが変わった
    bool requestStretchLocked (const StretchKey& key, const std::shared_ptr<const SampleData>& source); // loadMutex の下で
    void stretchFinished (std::uint64_t generation, const StretchKey& key, std::shared_ptr<const SampleData> result, StretchStats stats);
    StretchKey wantedStretchKey (std::shared_ptr<const SampleData>& source) const; // 今の設定と、エンジンが最後に見たテンポで
    void waitForOfflineStretch (const BlockTiming& timing, const TriggerSettings& settings);

    PlaybackEngine engine;
    TransportClock clock;
    SampleHandoff handoff;
    SampleHandoff stretchHandoff; // Stretch の処理済みデータ (選択範囲は使わない: {0, frames})
    std::array<EngineEvent, maxEventsPerBlock> events {};
    std::atomic<int> previewRequests { 0 };

    std::atomic<float>* lengthChoice = nullptr;
    std::atomic<float>* modeChoice = nullptr;
    std::atomic<float>* reverseToggle = nullptr;
    std::atomic<float>* gainDb = nullptr;
    std::atomic<float>* pitchValue = nullptr;
    std::atomic<float>* fadeInValue = nullptr;
    std::array<std::atomic<float>, 2> peaks { 0.0f, 0.0f };

    // 状態のロック (Kit の標準の形。ApplyScope.h)。オーディオスレッドでは使わない。順序: stateLock → loadMutex → handoff の mutex
    juce::CriticalSection stateLock;
    std::uint64_t applySerial = 0;

    // 読み込み: 依頼の番号 (後のものが勝つ) と、利用者に見せる状態
    mutable std::mutex loadMutex;
    std::uint64_t latestRequest = 0;        // loadMutex
    std::uint64_t nextSerial = 1;           // loadMutex
    int pendingLoads = 0;                   // loadMutex
    juce::String loadedFileName, lastError, loadingName, notice; // loadMutex
    std::uint64_t noticeSerial = 0;          // loadMutex
    // 状態にあったが、大きすぎる値のために鳴らさない素材の原本 (D-017)。あるとき、handoff のサンプルは必ず nullptr。オーディオスレッドは
    // 触れない。Clear・読み込みの成功・次の状態の復元で手放す。読み込みの失敗では保つ
    std::shared_ptr<const WithheldSample> withheld; // loadMutex
    std::condition_variable loadsDone;

    // Stretch の依頼 (loadMutex)
    StretchKey requestedKey, failedKey, lastWanted;
    std::uint64_t requestedGeneration = 0;
    double lastWantedSince = 0.0;           // メッセージスレッドだけ
    std::uint64_t stretchOfflineFailures = 0;
    StretchStats lastStretchStats;
    std::condition_variable stretchDone;
    std::unique_ptr<StretchWorker> stretchWorker;

    // 最後に宣言する (最初に壊れる): 実行中の読み込みを待ってから、ほかのメンバーが消える。デストラクターでも先に待つ
    juce::ThreadPool loadPool { juce::ThreadPoolOptions{}.withThreadName ("FXfit loader").withNumberOfThreads (1) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Processor)
};
} // namespace fxfit
