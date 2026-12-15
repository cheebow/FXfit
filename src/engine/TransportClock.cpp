// SPDX-License-Identifier: AGPL-3.0-or-later
// 移植元: FXtend src/engine/TransportClock.cpp (406fcec)。変更点は TransportClock.h。
#include "engine/TransportClock.h"

#include <algorithm>
#include <cmath>

namespace fxfit
{
void TransportClock::prepare (double newSampleRate) noexcept
{
    sampleRate = newSampleRate > 0.0 && std::isfinite (newSampleRate) ? newSampleRate : 44100.0;
    reset();
}

void TransportClock::reset() noexcept
{
    nextPpq = 0.0;
    lastBlockQn = 0.0;
    wasSynced = false;
    wasPlaying = false;
    firstBlock = true;
}

BlockTiming TransportClock::beginBlock (const TransportState& state, int numSamples) noexcept
{
    BlockTiming t;

    t.tempoFromHost = state.hasBpm && isValidBpm (state.bpm);
    if (t.tempoFromHost)
        lastValidBpm = state.bpm;
    t.bpm = t.tempoFromHost ? state.bpm : lastValidBpm;

    t.timeSigFromHost = state.hasTimeSig && isValidTimeSignature (state.timeSig);
    t.timeSig = t.timeSigFromHost ? state.timeSig : TimeSignature {};

    t.qnPerSample = t.bpm / (60.0 * sampleRate);
    t.hostSynced = state.isPlaying && state.hasPpq && std::isfinite (state.ppq);

    const double blockQn = numSamples * t.qnPerSample;

    if (t.hostSynced)
    {
        t.ppqStart = state.ppq;

        // ホストはブロックごとに 1 つのテンポしか知らせないので、テンポの変化の間は、予測とわずかにずれる。
        // この許容を越えたら、ずれではなくシークかループとみなす (前のブロックの長さも見る: テンポが下がった直後は、
        // 新しいブロックだけでは小さすぎて、段差をシークと取り違える)。
        const double tolerance = std::max (0.05, 0.5 * std::max (blockQn, lastBlockQn));
        t.discontinuity = ! wasSynced || std::abs (state.ppq - nextPpq) > tolerance;
    }
    else
    {
        t.ppqStart = nextPpq;
        t.discontinuity = wasSynced;
    }

    if (state.isPlaying != wasPlaying)
        t.discontinuity = true;

    if (firstBlock)
        t.discontinuity = false;

    nextPpq = t.ppqStart + blockQn;
    lastBlockQn = blockQn;
    wasSynced = t.hostSynced;
    wasPlaying = state.isPlaying;
    firstBlock = false;

    return t;
}
} // namespace fxfit
