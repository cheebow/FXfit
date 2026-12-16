// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit の再生エンジン: 1 つのサンプルの選択範囲を、ノートオンから Length の長さに収めて 1 回だけ鳴らす (ワンショット)。
// JUCE に依存しない。オーディオスレッドで使う: 確保・ロック・I/O・ログをしない。
//
// 終点の決め方 (仕様 §6。FXtend の FxVoice の方式を移植):
//   - ノートオンの出力位置 S (ブロック内のオフセットを含む) の四分音符の位置 B と、そのときの拍子から決めた長さ L で、目標の位置
//     E = B + L を四分音符で持つ。毎ブロック、E がそのブロックの何サンプル目かを計算し直す (テンポが変わったら追う)。
//   - 終点の境界 (最初の無音のサンプル) は、その位置を最も近い整数に丸めたもの。一定のテンポでは S + round(L × 60 / BPM × fs)。
//     音はその直前のサンプルまでで、境界とその後には何も書かない。
//   - 選択範囲の中の位置は、四分音符の進み具合 x = (今の位置 - B) / L (0..1) から、x × 範囲の長さ (Repitch)。範囲の外は読まない
//     (補間の近傍も範囲の端で止める)。Reverse は同じ位置を範囲の後ろから読む。
//   - 終点の手前のフェード (1 ms) と、始まりのフェード (同じ長さ)。短い範囲では、長さの 1/4 までに縮める。
//
// モード (P3。docs/DECISIONS.md D-005。パラメーターの値は互換のため Stretch = 0、Repitch = 1、Original = 2。画面の並びとは別):
//   - Repitch: 上の進み具合で範囲を出力の長さにちょうど写す (速さが変わればピッチも変わる)。
//   - Stretch: 範囲 (Reverse なら逆にしたもの) を Rubber Band で目標の長さに伸縮した処理済みデータ (別のスレッドで作る) を、
//     同じ進み具合で読む。読む長さは実際に出力されたフレーム数 (無音で埋めない)。処理済みデータの鍵 (StretchKey) が今の設定と
//     一致すればそのまま、目標の長さだけが違い、速さの違いが provisionalSemitones 以内なら暫定で (終点は正確、ピッチがわずかに違う)、
//     どちらでもなければ鳴らさない (準備中。黙って別のモードで鳴らさない)。範囲の外 (stretchLimits) も鳴らさない。
//   - Original: 元の速さ (元とホストのサンプルレートの違いだけを補正する) で、範囲の再生の向きの終わりを終点に合わせる。
//     元の長さが Length より短ければ、その差だけ待ってから鳴らし、長ければ再生の向きの先頭を切り詰める (START・END は変えない)。
//     待っている間は、毎ブロック終点の位置 (四分音符) から鳴り始めの位置を計算し直す (テンポが変わっても追う)。鳴り始めた後は
//     元の速さを保ち、終点 (四分音符の位置から毎ブロック計算) を越えては鳴らさない: 鳴っている間にテンポが変わると、早く終わるか、
//     末尾が切れることがある (固定テンポと同じ精度は保証しない。仕様の追加 §2)。待っている間のノートオフは無視する (ワンショット)。
//     先頭を切り詰めたときだけ、Fade In (鳴る長さに対する割合) でフェードインする (曲線は 2 乗。0 なら今までどおり。D-011)。
//   - 速く読むとき (1 出力サンプルあたり 1 元フレームを越える) は、帯域を制限して読む (engine/Interpolation.h)。
//
// ボイス: 鳴っているもの (Original の待機中を含む) は 1 つ。新しいノートオン、停止 (CC120・CC123)、トランスポートの不連続
// (シーク・ループ・再生/停止)、サンプルの入れ替え (Clear・読み込み・状態の復元) では、鳴っていた音を短いフェード (終点を越えない)
// で消し、待機中の予約は捨てる。フェードの途中のものは 1 つまで持つ。Stretch の処理済みデータが作り直されても、鳴っている音は
// 自分の処理済みデータで最後まで鳴る (SampleHandoff が、使い終わるまで手放さない)。
#pragma once

#include "engine/SampleData.h"
#include "engine/TransportClock.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace fxfit
{
enum class PlayMode : int
{
    stretch = 0,  // パラメーターの値 (P2 までの状態と同じ)
    repitch = 1,
    original = 2  // 既定 (P3 の追加仕様 §2)。画面の並びは Original / Stretch / Repitch
};

inline PlayMode playModeFromParameter (int value) noexcept
{
    return value == 0 ? PlayMode::stretch : (value == 1 ? PlayMode::repitch : PlayMode::original);
}

/** Stretch の安全な範囲 (P3 の測定で決めた。docs/DECISIONS.md D-005)。外は鳴らさず、画面に出す。 */
namespace stretchLimits
{
    inline constexpr std::int64_t minFrames = 64;         // 範囲と目標の長さの最小 (Rubber Band。FXtend と同じ)
    inline constexpr double minRatio = 0.25;              // 目標の長さ ÷ 範囲の長さ (縮める限度: 4 倍速)
    inline constexpr double maxRatio = 8.0;               // 伸ばす限度
    inline constexpr std::int64_t maxOutputSamples = 16ll * 1024 * 1024; // 処理済みデータのフレーム × チャンネル (float で 64 MiB)
    inline constexpr double provisionalSemitones = 0.5;   // 暫定の再生で許す速さの違い (半音。約 ±2.9 %)
}

enum class StretchRange
{
    ok,
    tooShort,        // 範囲か目標の長さが minFrames より短い
    tooFast,         // 縮めすぎ (ratio < minRatio)
    tooSlow,         // 伸ばしすぎ (ratio > maxRatio)
    tooLarge         // 処理済みデータが大きすぎる
};

/** ノートオンのときの設定と、今のテンポから、必要な Stretch の鍵。targetFrames は round(Length の秒数 × 元のサンプルレート)。 */
StretchKey makeStretchKey (const SampleData& sample, Selection region, bool reverse, int pitchSemitones, double lengthQn, double bpm) noexcept;
StretchRange checkStretch (const StretchKey& key, int channels) noexcept;

/** 画面のタイムラインと、テストが出力と比べる、モードごとの再生の配置 (秒。固定テンポの値)。 */
struct PlaybackPlan
{
    double frameSeconds = 0.0;     // Length の秒数 (再生枠)
    double selectionSeconds = 0.0; // 範囲の元の長さ
    double soundSeconds = 0.0;     // 枠の中で音が鳴る長さ
    double waitSeconds = 0.0;      // Original: 鳴り始めまでの待ち
    double trimmedSeconds = 0.0;   // Original: 切り詰めた先頭の長さ (元の時間)
    double ratio = 1.0;            // Stretch・Repitch: 枠 ÷ 範囲 (時間の倍率)。Original は 1
};
PlaybackPlan planPlayback (PlayMode mode, std::int64_t regionFrames, double sourceRate, double lengthQn, double bpm) noexcept;

/** Length の選択肢 (小節)。パラメーターの選択肢と同じ順。 */
inline constexpr std::array<double, 6> lengthChoicesInBars { 0.25, 0.5, 1.0, 2.0, 4.0, 8.0 };
inline constexpr int defaultLengthIndex = 2; // 1 Bar

/** Length (小節) を四分音符の数にする。1 小節 = 分子 × 4 / 分母。拍子が正しくなければ 4/4。
    移植元: FXtend FxEngine::lengthInQuarterNotes (406fcec)。FXfit は小節だけ。 */
double lengthInQuarterNotes (int lengthIndex, TimeSignature timeSig) noexcept;

/** ノートオンのときに確定する設定 (Gain を除く。仕様 §5.3「次のトリガーから」)。 */
struct TriggerSettings
{
    int lengthIndex = defaultLengthIndex;
    PlayMode mode = PlayMode::original;
    bool reverse = false;
    int pitchSemitones = 0; // Stretch だけ
    double fadeIn = 0.0;    // Original で先頭を切り詰めたときのフェードイン (鳴る長さに対する割合 0..1)
};

struct EngineEvent
{
    enum class Type : std::uint8_t { trigger, stop };
    int offset = 0; // ブロックの中の位置
    Type type = Type::trigger;
};

/** UI とテストへ知らせる状態。オーディオスレッドが書く (書き手は 1 つ)。 */
struct EngineStatus
{
    std::atomic<bool> playing { false };
    std::atomic<double> sourcePosition { 0.0 };   // 鳴っている音の、元の音声のフレーム位置 (表示の目安)
    // 鳴っている音の、トリガーで確定した範囲と向き (画面は、編集中の値でなくこれで再生位置を描く。仕様 §5.2)
    std::atomic<std::uint64_t> playingSerial { 0 }; // サンプルの番号 (鳴っていなければ 0)
    std::atomic<std::int64_t> playingStart { 0 }, playingEnd { 0 };
    std::atomic<bool> playingReverse { false };
    std::atomic<int> playingMode { 0 };            // 鳴っている音のモード (PlayMode の値)
    std::atomic<bool> waiting { false };           // Original の待機中 (まだ音を出していない)
    std::atomic<double> frameProgress { 0.0 };     // 再生枠の中の位置 (0..1、ブロックの終わり。タイムラインの再生位置)
    std::atomic<std::uint64_t> triggers { 0 };    // 鳴らし始めた数 (Original の待機を含む)
    std::atomic<std::uint64_t> emptyTriggers { 0 };              // サンプルがなく鳴らさなかった数
    std::atomic<std::uint64_t> stretchNotReadyTriggers { 0 };    // Stretch の処理済みデータがなく、鳴らさなかった数
    std::atomic<std::uint64_t> stretchProvisionalTriggers { 0 }; // 目標の長さの違う処理済みデータで、暫定で鳴らした数
    std::atomic<std::uint64_t> stretchOutOfRangeTriggers { 0 };  // Stretch の範囲の外で、鳴らさなかった数
    std::atomic<std::uint64_t> originalEndedEarly { 0 };         // Original が、テンポの変化で終点より前に鳴り終わった数
    std::atomic<std::uint64_t> abnormalOutputs { 0 };            // 出力が異常で、鳴っている音を終えた数 (maxOutput)
    std::atomic<double> bpm { 120.0 };
    std::atomic<int> numerator { 4 }, denominator { 4 };
    std::atomic<bool> tempoFromHost { false }, timeSigFromHost { false }, hostSynced { false };
};

/** テスト用の記録 (オーディオスレッドが書き、同じスレッドか、処理の後に読む)。最後に鳴らし始めたボイスのもの。 */
struct VoiceRecord
{
    std::int64_t startSample = -1;      // エンジンが処理した通しのサンプル番号で、ノートオン (トリガー) の位置
    std::int64_t soundStartSample = -1; // 最初に音を書いたサンプル (Original は待った後。ほかは startSample と同じ)
    std::int64_t endBoundary = -1;      // 最初の無音のサンプル (終点の境界)。鳴り終わったときに確定
    std::int64_t renderedSamples = 0;   // 書いたサンプルの数
    double firstSourceFrame = -1.0;     // 最初に読んだ元のフレーム位置 (補間の位置)
    double lastSourceFrame = -1.0;      // 最後に読んだ元のフレーム位置
    bool finishedAtEnd = false;         // 終点まで鳴った (フェードで消されていない)
};

class PlaybackEngine
{
public:
    static constexpr double edgeFadeSeconds = 0.001;  // 終点・始まりのフェード (暫定 1 ms。利用者の決定 2026-12-08)
    // 終わりのフェードは、素材を縮めて鳴らすとき (Repitch で速く、Stretch で短く)、素材の時間で 1 ms を越えないよう短くする。Detect Peak は
    // ピークの 1 ms 後 (素材の時間) に終わりの印を置くので、出力でもピークがフェードの外に残る。ただし下限は出力の 0.25 ms (クリックを抑える
    // ため。4 倍より強く縮めるときは、ピークが少し弱まる)。P4、D-006。
    static constexpr double minEndFadeSeconds = 0.00025;
    static constexpr double cutFadeSeconds = 0.002;   // 再トリガー・停止・不連続で古い音を消すフェード
    static constexpr double gainRampSeconds = 0.02;   // Gain の平滑化
    /** 最終の出力 (Gain の後) の異常の判定 (D-017): 有限でないか、絶対値が 64 (約 +36.12 dBFS) を超える。ちょうど 64 は通す。読み込める最大の素材 (16) に、
        Gain の最大 (約 2 倍) と補間・伸縮の行き過ぎ (2 倍まで見込む) を掛けた大きさ。ふつうの音では起きない。1 フレームでも左右のどちらかが
        異常なら、そのフレームから左右とも 0 にし、鳴っている音を終える (ホストに異常な値を 1 つも渡さない)。次のトリガーからは普通に鳴る。
        判定はサンプル単位で、ブロックの分け方によらない。切り詰め・リミッターではないので、ふつうの音は変わらない。 */
    static constexpr float maxOutput = 64.0f;

    void prepare (double sampleRate) noexcept;
    /** 全部の音を、フェードなしで止める (オーディオの処理が止まっているときに)。 */
    void reset() noexcept;

    /** 1 ブロックを描く。left・right に足す (呼ぶ側が先に消しておく)。events はオフセットの順。
        sample は今公開されているサンプル (なければ nullptr)、selection はその選択範囲。gainLinear は Gain の目標 (線形)。 */
    /** stretched は今公開されている Stretch の処理済みデータ (なければ nullptr。鍵は stretched->stretch)。 */
    void process (float* left, float* right, int numSamples, const BlockTiming& timing, const EngineEvent* events, int numEvents,
                  const SampleData* sample, Selection selection, const SampleData* stretched, const TriggerSettings& settings,
                  float gainLinear) noexcept;

    /** いま鳴っている (フェード中・待機中を含む) ボイスが使っているサンプルと、Stretch の処理済みデータ。ブロックの後に、
        それぞれの SampleHandoff へ知らせる。 */
    const SampleData* sampleInUse (int voiceIndex) const noexcept;
    const SampleData* stretchInUse (int voiceIndex) const noexcept;

    const EngineStatus& status() const noexcept { return engineStatus; }
    const VoiceRecord& lastRecord() const noexcept { return record; }
    std::int64_t samplesProcessed() const noexcept { return processed; }

private:
    struct Voice
    {
        bool active = false;
        PlayMode mode = PlayMode::repitch;
        const SampleData* data = nullptr;      // 元のサンプル (入れ替えの判定と、SampleHandoff)
        const SampleData* stretched = nullptr; // Stretch の処理済みデータ (Stretch のときだけ)
        const SampleData* buf = nullptr;       // 読むもの (data か stretched)
        std::int64_t regionStart = 0, regionLength = 0; // buf の中の読む区間
        bool reverse = false;                  // 区間を逆に読む (Stretch は処理済みデータが既に逆なので false)
        std::int64_t shownStart = 0, shownLength = 0; // 元の範囲 (画面の再生位置用)
        bool shownReverse = false;
        double step = 1.0;             // Original: 1 出力サンプルあたりの元フレーム (サンプルレートの補正だけ)
        bool sounding = true;          // Original: 待機が終わって音を出している
        double soundStart = 0.0;       // Original: 鳴り始めの区間の中の位置
        double fadeIn = 0.0;           // Original: トリガーで確定した Fade In の割合 (0..1)
        double fadeInSamples = 0.0;    // Original: 切り詰めて鳴り始めたときのフェードインの長さ (出力のサンプル)。0 ならなし
        double startPpq = 0.0, lengthQn = 1.0, endPpq = 1.0;
        double endRel = 0.0;           // 終点の、このブロックの先頭からの位置 (サンプル、小数)
        std::int64_t age = 0;          // 書いたサンプルの数
        double lastX = 0.0;            // 進み具合 (後ろへ戻さない)
        double lastSource = 0.0;       // 最後に読んだ範囲の中の位置 (0..regionLength)
        double sourceStep = 0.0;       // 最後のブロックの 1 サンプルあたりの進み (フェードの続き用)
        double edgeFade = 1.0;         // 始まりのフェードの長さ (サンプル)
        double endFade = 1.0;          // 終わりのフェードの長さ (サンプル)。素材の時間で 1 ms を越えない (縮めて鳴らすときは短く。P4)
        bool isRecorded = false;       // record に書くボイス
        // フェードで消している途中 (cut)
        bool cutting = false;
        double cutGain = 1.0, cutStep = 0.0;
        std::int64_t cutRemaining = 0;
    };

    void trigger (int offset, const BlockTiming& timing, const SampleData* sample, Selection selection, const SampleData* stretched,
                  const TriggerSettings& settings) noexcept;
    void cut (Voice& v, int offset) noexcept;
    /** 始まりの包絡 (始まりのフェードと、切り詰めたときの Fade In)。 */
    static double startEnvelope (const Voice& v) noexcept;
    void renderVoice (Voice& v, float* left, float* right, int from, int to, const BlockTiming& timing) noexcept;
    int renderPhased (Voice& v, float* left, float* right, int from, int stop, double boundary, const BlockTiming& timing) noexcept;
    int renderOriginal (Voice& v, float* left, float* right, int from, int stop, double boundary) noexcept;
    void renderCut (Voice& v, float* left, float* right, int from, int to) noexcept;
    /** [from, to) を描く: ボイス、Gain、出力の判定 (maxOutput)。 */
    void renderSegment (float* left, float* right, int from, int to, const BlockTiming& timing) noexcept;
    float readFrame (const Voice& v, int channel, double offset, double speed) const noexcept;
    void writeFrame (Voice& v, float* left, float* right, int n, double source, double envelope, double speed) noexcept;

    double sampleRate = 44100.0;
    double edgeFadeSamples = 44.1, cutFadeSamples = 88.2;
    Voice main, tail; // 鳴っているもの、フェードで消しているもの
    float gainCurrent = 1.0f, gainTarget = 1.0f, gainStep = 0.0f;
    int gainRampRemaining = 0, gainRampLength = 1;
    bool gainInitialised = false;
    int previousBlockSamples = 0;
    std::int64_t processed = 0;      // 処理したサンプルの通し番号 (ブロックの先頭)
    EngineStatus engineStatus;
    VoiceRecord record;
};
} // namespace fxfit
