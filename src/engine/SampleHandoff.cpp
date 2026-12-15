// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/SampleHandoff.h"

#include <algorithm>

namespace fxfit
{
SampleHandoff::SampleHandoff()
{
    for (auto& slot : hazards)
        slot.store (nullptr);
}

void SampleHandoff::publish (std::shared_ptr<const SampleData> data, Selection sel)
{
    std::lock_guard<std::mutex> lock (mutex);
    if (data != nullptr && (data->frames > maxFrames || data->frames < 0))
        data = nullptr; // 読み込みと復元が断るので来ないが、選択範囲の受け渡しの範囲を守る

    const auto selection = data != nullptr ? clampSelection (sel, data->frames) : Selection {};
    if (owned != nullptr)
        retired.push_back (std::move (owned));

    owned = std::move (data);
    ownedSelection = selection;
    // 範囲を先に、ポインターを後に (読み手は番号の合う組だけを使う)
    storeSelectionLocked (selection, serialOf (owned.get()));
    published.store (owned.get(), std::memory_order_seq_cst);
    collectLocked (false);
}

std::shared_ptr<const SampleData> SampleHandoff::current() const
{
    std::lock_guard<std::mutex> lock (mutex);
    return owned;
}

Selection SampleHandoff::selection() const
{
    std::lock_guard<std::mutex> lock (mutex);
    return ownedSelection;
}

std::pair<std::shared_ptr<const SampleData>, Selection> SampleHandoff::snapshot() const
{
    std::lock_guard<std::mutex> lock (mutex);
    return { owned, ownedSelection };
}

Selection SampleHandoff::setSelection (Selection sel)
{
    std::lock_guard<std::mutex> lock (mutex);
    if (owned == nullptr)
        return {};
    ownedSelection = clampSelection (sel, owned->frames);
    storeSelectionLocked (ownedSelection, serialOf (owned.get()));
    return ownedSelection;
}

void SampleHandoff::storeSelectionLocked (Selection s, std::uint64_t serial) noexcept
{
    const auto v = selectionVersion.load (std::memory_order_relaxed); // 書き手は mutex で 1 つだけ
    selectionVersion.store (v + 1, std::memory_order_seq_cst);        // 奇数: 書いている途中
    packedSelection.store (pack (s), std::memory_order_seq_cst);
    selectionSerial.store (serial, std::memory_order_seq_cst);
    selectionVersion.store (v + 2, std::memory_order_seq_cst);
}

void SampleHandoff::collect()
{
    std::lock_guard<std::mutex> lock (mutex);
    collectLocked (false);
}

void SampleHandoff::audioIdle()
{
    std::lock_guard<std::mutex> lock (mutex);
    for (auto& slot : hazards)
        slot.store (nullptr, std::memory_order_seq_cst);
    lastView = {};
    collectLocked (true);
}

std::size_t SampleHandoff::retiredCount() const
{
    std::lock_guard<std::mutex> lock (mutex);
    return retired.size();
}

void SampleHandoff::collectLocked (bool all)
{
    // 退いたものは、どれも公開を外した後 (publish の seq_cst の書き込みの後) にここへ来る。欄を seq_cst で読み、どの欄にもないものだけを
    // 手放す。shared_ptr の最後の参照なら、ここ (オーディオスレッド以外) で解放される。
    std::array<const SampleData*, numSlots> inUse {};
    for (std::size_t i = 0; i < numSlots; ++i)
        inUse[i] = hazards[i].load (std::memory_order_seq_cst);

    retired.erase (std::remove_if (retired.begin(), retired.end(),
                                   [&] (const std::shared_ptr<const SampleData>& r) {
                                       return all || std::find (inUse.begin(), inUse.end(), r.get()) == inUse.end();
                                   }),
                   retired.end());
}

AudioView SampleHandoff::beginBlock() noexcept
{
    for (int attempt = 0; attempt < 8; ++attempt)
    {
        const auto* p = published.load (std::memory_order_seq_cst);
        hazards[0].store (p, std::memory_order_seq_cst);
        const auto v1 = selectionVersion.load (std::memory_order_seq_cst);
        const auto packed = packedSelection.load (std::memory_order_seq_cst);
        const auto serial = selectionSerial.load (std::memory_order_seq_cst);
        const auto v2 = selectionVersion.load (std::memory_order_seq_cst);
        if (published.load (std::memory_order_seq_cst) != p)
            continue; // 公開が変わった: 退いたかもしれないものは使わない
        // ここから p は守られている (欄 0)。範囲が一組として読めたか、p のものか (公開の途中でないか) を確かめる
        if ((v1 & 1) != 0 || v1 != v2 || serial != serialOf (p))
            continue;
        hazards[1].store (p, std::memory_order_seq_cst);
        lastView = { p, p != nullptr ? unpack (packed) : Selection {} };
        return lastView;
    }
    // 前のブロックで確かめたもの: 欄 1 にまだあるので、手放されていない
    contended.fetch_add (1, std::memory_order_relaxed);
    return lastView;
}

void SampleHandoff::endBlock (const SampleData* first, const SampleData* second) noexcept
{
    // 前の組は、次のブロックまで残す (持ち続けているものが、書き換えの途中で欄から消えないように)
    const std::size_t base = 2 + 2 * static_cast<std::size_t> (voicePair & 1);
    hazards[base].store (first, std::memory_order_seq_cst);
    hazards[base + 1].store (second, std::memory_order_seq_cst);
    ++voicePair;
}
} // namespace fxfit
