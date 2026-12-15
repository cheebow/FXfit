// SPDX-License-Identifier: AGPL-3.0-or-later
// 読み込んだサンプルと選択範囲を、オーディオスレッドへ渡す。JUCE に依存しない。
//
// スレッドの約束:
//   - 書き手: publish・setSelection・collect・audioIdle は、オーディオスレッド以外 (メッセージスレッド、読み込みのワーカー、
//     ホストの状態のスレッド)。内部の mutex で互いに排他する (オーディオスレッドはこの mutex を取らない)。
//   - 読み手 (オーディオスレッド、1 つだけ): ブロックの初めに beginBlock、終わりに endBlock。atomic の読み書きだけで、待たない・
//     確保しない・解放しない。
//   - 所有と寿命: サンプルは shared_ptr で持つ (このクラス、画面、状態の保存)。入れ替えた古いサンプルは「退いたもの」として残し、
//     **オーディオスレッドがそれを参照していないことを確かめてから** collect が手放す。ブロックの数は数えない (参照の有無だけで決める)。
//
// 参照の確かめ方 (ハザードポインター。オーディオスレッドが、使っているポインターを自分で公表する):
//   - beginBlock: 公開中のポインター p を読み、候補の欄 (0) に書き、もう一度公開中のものを読んで p のままか確かめる (変わっていたら
//     やり直す)。確かめたら「このブロックのサンプル」の欄 (1) にも書く。確かめた後は、書き手が p を退かせても、collect は欄の中に p を
//     見つけるので手放さない (書き手は公開を外してから欄を読み、読み手は欄に書いてから公開を読み直す。どちらも seq_cst)。
//   - endBlock: ボイスがまだ持っているサンプル (最大 2 つ) を、2 組の欄 (2..5) に交互に書く。前のブロックで書いた組は、次のブロックで
//     書き直すまで残るので、ボイスが持ち続けているサンプルは、書き換えの途中でもどちらかの組に必ずある。ボイスが新しく持った
//     サンプルは、このブロックの欄 1 で守られていて、次の beginBlock でその欄を書き換える前に、endBlock で組に入る。
//   - やり直しは、書き手が同じ瞬間に公開し続けない限り 1 回で終わる。上限 (8 回) を超えたら、前のブロックで確かめたもの
//     (欄 1 にまだあり守られている) を使う。その数は contention() で分かる。
//   - オーディオの処理が動いていないと分かっているとき (prepareToPlay・releaseResources・破棄。JUCE は processBlock と同時に呼ばない)
//     だけ、audioIdle で欄を空にし、退いたものを全部手放してよい。そのとき、ボイスはサンプルを持っていないこと (エンジンを先に止める)。
//
// 選択範囲 (P4 で変更。D-006): 開始・終了 (各 26 ビット) を 1 つの 64 ビットの atomic に、その範囲が属するサンプルの番号 (64 ビット
// 全体) を別の atomic に書き、版番号 (seqlock: 書いている間は奇数) で 2 つを一組として読む。書き手は範囲を先に、ポインターを後に
// 書く。読み手は、組が一貫していて (版が偶数で、読む前後で同じ)、その番号がポインターのサンプルの番号と一致するものだけを使う
// (公開の途中なら、やり直す)。番号は 64 ビットで一巡しないので、別のサンプルの範囲を組み合わせることはない (P3 までの 12 ビットの札は、
// 4096 回の公開で一巡しえた)。読み手は書かない・待たない (やり直しの上限は 8 回で、だめなら前のブロックのもの)。
#pragma once

#include "engine/SampleData.h"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace fxfit
{
/** オーディオスレッドが 1 ブロックの間に使う、公開中のサンプルと、その選択範囲。 */
struct AudioView
{
    const SampleData* sample = nullptr;
    Selection selection;
};

class SampleHandoff
{
public:
    SampleHandoff();

    // ---- オーディオスレッド以外 ----
    /** サンプルを入れ替える (nullptr で空にする)。選択範囲は sel (サンプルに合わせて直す)。前のものは「退いたもの」になる。 */
    void publish (std::shared_ptr<const SampleData> data, Selection sel);
    std::shared_ptr<const SampleData> current() const;
    Selection selection() const;
    /** サンプルと選択範囲を、同時に (状態の保存用)。 */
    std::pair<std::shared_ptr<const SampleData>, Selection> snapshot() const;
    /** 今のサンプルの選択範囲を変える (サンプルに合わせて直す)。サンプルがなければ何もしない。直した後の値を返す。 */
    Selection setSelection (Selection sel);
    /** オーディオスレッドが参照していない、退いたサンプルを手放す。 */
    void collect();
    /** オーディオの処理が止まっているとき (prepareToPlay・releaseResources・破棄) だけ: 欄を空にし、退いたものを全部手放す。 */
    void audioIdle();
    std::size_t retiredCount() const;
    std::uint64_t contention() const noexcept { return contended.load (std::memory_order_relaxed); }

    // ---- オーディオスレッド ----
    AudioView beginBlock() noexcept;
    /** ブロックの終わりに: ボイスがまだ持っているサンプル (なければ nullptr)。 */
    void endBlock (const SampleData* first, const SampleData* second) noexcept;

    /** 受け付ける最大のフレーム数 (選択範囲を 26 ビットずつで渡すため)。製品の上限 (60 秒 × 768 kHz = 4608 万) より大きい。 */
    static constexpr std::int64_t maxFrames = (std::int64_t { 1 } << 26) - 1;

private:
    static std::uint64_t serialOf (const SampleData* d) noexcept { return d != nullptr ? d->serial : 0; }
    static std::uint64_t pack (Selection s) noexcept
    {
        return (static_cast<std::uint64_t> (s.start) << 38) | (static_cast<std::uint64_t> (s.end) << 12);
    }
    /** 書き手だけ (mutex の下)。範囲と、それが属するサンプルの番号を一組として書く。 */
    void storeSelectionLocked (Selection s, std::uint64_t serial) noexcept;
    static Selection unpack (std::uint64_t v) noexcept
    {
        return { static_cast<std::int64_t> (v >> 38), static_cast<std::int64_t> ((v >> 12) & ((std::uint64_t { 1 } << 26) - 1)) };
    }
    void collectLocked (bool all);

    // 欄: 0 = 候補、1 = このブロックのサンプル、2..5 = ボイスの 2 組 (交互)
    static constexpr std::size_t numSlots = 6;
    std::array<std::atomic<const SampleData*>, numSlots> hazards {};
    std::atomic<const SampleData*> published { nullptr };
    std::atomic<std::uint64_t> packedSelection { 0 };
    std::atomic<std::uint64_t> selectionSerial { 0 };  // packedSelection が属するサンプルの番号 (なければ 0)
    std::atomic<std::uint64_t> selectionVersion { 0 }; // 奇数 = 書いている途中
    std::atomic<std::uint64_t> contended { 0 };
    AudioView lastView;          // オーディオスレッドだけ (audioIdle を除く)
    std::uint64_t voicePair = 0; // オーディオスレッドだけ

    static_assert (std::atomic<const SampleData*>::is_always_lock_free && std::atomic<std::uint64_t>::is_always_lock_free);

    mutable std::mutex mutex; // オーディオスレッドは取らない
    std::shared_ptr<const SampleData> owned;
    Selection ownedSelection;
    std::vector<std::shared_ptr<const SampleData>> retired;
};
} // namespace fxfit
