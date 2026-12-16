// SPDX-License-Identifier: AGPL-3.0-or-later
// 移植元 (FXtend 406fcec32ae779c8388cad4f7aa24c8803292eca、AGPL-3.0、同じ作者):
//   - 終点を四分音符で持ち、毎ブロック出力の位置に直す: src/engine/FxVoice.cpp の start / render
//   - 3 次 Hermite の補間: src/engine/SampleLayer.cpp の hermite / readFrame
//   - 小節から四分音符へ: src/engine/FxEngine.cpp の lengthInQuarterNotes
// 主な変更点: 1 ボイス、終点の境界を丸め (ceil から round。仕様 §6.1 の N = round(T × fs))、範囲の中の位置を進み具合から
// 直接求める (FXtend は 2048 サンプルで追従)、補間の近傍を選択範囲の端で止める (範囲の外を読まない)、ベロシティ・ノート番号・
// ノートオフを使わない、フェードの長さ。docs/DECISIONS.md の P1。P3 (D-005): Original、Stretch の処理済みデータの読み出し、
// 速く読むときの帯域制限 (engine/Interpolation.h)。
#include "engine/PlaybackEngine.h"

#include "engine/Interpolation.h"

#include <algorithm>
#include <cmath>

namespace fxfit
{
namespace
{
// 終点の境界 (ブロックの先頭からのサンプル数、小数の位置を最も近い整数に)。遠すぎる値は int に収まる範囲で比べる
double boundaryOf (double endPosition) noexcept { return std::floor (endPosition + 0.5); }

int clampToBlock (double position, int numSamples) noexcept
{
    if (! (position > 0.0)) return 0; // NaN も 0
    if (position >= static_cast<double> (numSamples)) return numSamples;
    return static_cast<int> (position);
}
} // namespace

double lengthInQuarterNotes (int lengthIndex, TimeSignature timeSig) noexcept
{
    if (! TransportClock::isValidTimeSignature (timeSig))
        timeSig = {};
    const int index = std::clamp (lengthIndex, 0, static_cast<int> (lengthChoicesInBars.size()) - 1);
    const double qnPerBar = timeSig.numerator * 4.0 / timeSig.denominator;
    return lengthChoicesInBars[static_cast<std::size_t> (index)] * qnPerBar;
}

StretchKey makeStretchKey (const SampleData& sample, Selection region, bool reverse, int pitchSemitones, double lengthQn, double bpm) noexcept
{
    StretchKey k;
    region = clampSelection (region, sample.frames);
    k.sourceSerial = sample.serial;
    k.start = region.start;
    k.end = region.end;
    k.reverse = reverse;
    k.pitchSemitones = std::clamp (pitchSemitones, -12, 12);
    const double seconds = bpm > 0.0 && std::isfinite (bpm) ? lengthQn * 60.0 / bpm : 0.0;
    k.targetFrames = std::llround (seconds * sample.sampleRate);
    return k;
}

StretchRange checkStretch (const StretchKey& key, int channels) noexcept
{
    const auto region = key.end - key.start;
    if (region < stretchLimits::minFrames || key.targetFrames < stretchLimits::minFrames)
        return StretchRange::tooShort;
    const double ratio = static_cast<double> (key.targetFrames) / static_cast<double> (region);
    if (ratio < stretchLimits::minRatio)
        return StretchRange::tooFast;
    if (ratio > stretchLimits::maxRatio)
        return StretchRange::tooSlow;
    if (key.targetFrames * std::max (1, channels) > stretchLimits::maxOutputSamples)
        return StretchRange::tooLarge;
    return StretchRange::ok;
}

PlaybackPlan planPlayback (PlayMode mode, std::int64_t regionFrames, double sourceRate, double lengthQn, double bpm) noexcept
{
    PlaybackPlan p;
    p.frameSeconds = bpm > 0.0 ? lengthQn * 60.0 / bpm : 0.0;
    p.selectionSeconds = sourceRate > 0.0 ? static_cast<double> (std::max<std::int64_t> (0, regionFrames)) / sourceRate : 0.0;
    if (mode == PlayMode::original)
    {
        p.soundSeconds = std::min (p.selectionSeconds, p.frameSeconds);
        p.waitSeconds = std::max (0.0, p.frameSeconds - p.selectionSeconds);
        p.trimmedSeconds = std::max (0.0, p.selectionSeconds - p.frameSeconds);
    }
    else
    {
        p.soundSeconds = p.frameSeconds;
        p.ratio = p.selectionSeconds > 0.0 ? p.frameSeconds / p.selectionSeconds : 1.0;
    }
    return p;
}

void PlaybackEngine::prepare (double newSampleRate) noexcept
{
    sampleRate = newSampleRate > 0.0 && std::isfinite (newSampleRate) ? newSampleRate : 44100.0;
    edgeFadeSamples = std::max (1.0, edgeFadeSeconds * sampleRate);
    cutFadeSamples = std::max (1.0, cutFadeSeconds * sampleRate);
    gainRampLength = std::max (1, static_cast<int> (gainRampSeconds * sampleRate));
    reset();
}

void PlaybackEngine::reset() noexcept
{
    main = {};
    tail = {};
    gainInitialised = false;
    gainRampRemaining = 0;
    previousBlockSamples = 0;
    processed = 0;
    record = {};
    engineStatus.playing.store (false, std::memory_order_relaxed);
}

const SampleData* PlaybackEngine::sampleInUse (int voiceIndex) const noexcept
{
    const auto& v = voiceIndex == 0 ? main : tail;
    return v.active ? v.data : nullptr;
}

const SampleData* PlaybackEngine::stretchInUse (int voiceIndex) const noexcept
{
    const auto& v = voiceIndex == 0 ? main : tail;
    return v.active ? v.stretched : nullptr;
}

float PlaybackEngine::readFrame (const Voice& v, int channel, double offset, double speed) const noexcept
{
    const auto length = v.regionLength;
    const double clamped = std::clamp (offset, 0.0, static_cast<double> (length - 1));
    const double inRegion = v.reverse ? static_cast<double> (length - 1) - clamped : clamped;
    // 近傍は選択範囲の中に止める: 範囲の外の音を混ぜない (仕様 §5.2)
    return interp::read (v.buf->channel (channel) + v.regionStart, length, inRegion, speed);
}

void PlaybackEngine::writeFrame (Voice& v, float* left, float* right, int n, double source, double envelope, double speed) noexcept
{
    const float l = readFrame (v, 0, source, speed);
    const float r = v.buf->numChannels() < 2 ? l : readFrame (v, 1, source, speed);
    left[n] += static_cast<float> (envelope) * l;
    right[n] += static_cast<float> (envelope) * r;
    if (v.isRecorded)
    {
        if (record.renderedSamples == 0)
        {
            record.firstSourceFrame = source;
            record.soundStartSample = processed + n;
        }
        record.lastSourceFrame = source;
        ++record.renderedSamples;
    }
    v.lastSource = source;
    ++v.age;
}

void PlaybackEngine::trigger (int offset, const BlockTiming& timing, const SampleData* sample, Selection selection,
                              const SampleData* stretched, const TriggerSettings& settings) noexcept
{
    cut (main, offset); // 古い音を消す (待機中の予約も捨てる)。新しい音の終点は変えない

    if (sample == nullptr || sample->frames < minimumSelectionFrames)
    {
        engineStatus.emptyTriggers.fetch_add (1, std::memory_order_relaxed);
        return;
    }
    const auto region = clampSelection (selection, sample->frames);
    if (region.length() < minimumSelectionFrames)
    {
        engineStatus.emptyTriggers.fetch_add (1, std::memory_order_relaxed);
        return;
    }

    Voice v;
    v.active = true;
    v.mode = settings.mode;
    v.data = sample;
    v.buf = sample;
    v.regionStart = region.start;
    v.regionLength = region.length();
    v.reverse = settings.reverse;
    v.shownStart = region.start;
    v.shownLength = region.length();
    v.shownReverse = settings.reverse;
    v.startPpq = timing.ppqAt (offset);
    v.lengthQn = lengthInQuarterNotes (settings.lengthIndex, timing.timeSig);
    v.endPpq = v.startPpq + v.lengthQn;
    v.endRel = timing.positionOf (v.endPpq);
    const double samples = v.lengthQn / timing.qnPerSample;
    v.edgeFade = std::max (1.0, std::min (edgeFadeSamples, samples / 4.0));
    {
        // 縮める度合い = 素材の秒 ÷ 出力の秒 (Original は 1。Stretch も、伸縮の後に同じ時間に収まるので同じ式)
        const double compression = settings.mode == PlayMode::original
                                     ? 1.0 // 元の速さ (サンプルレートの違いは補正するので、素材の時間と出力の時間は同じ)
                                     : (static_cast<double> (region.length()) / sample->sampleRate) / (samples / sampleRate);
        const double shortened = compression > 1.0 ? edgeFadeSamples / compression : edgeFadeSamples;
        v.endFade = std::max (1.0, std::min (v.edgeFade, std::max (shortened, minEndFadeSeconds * sampleRate)));
    }

    if (settings.mode == PlayMode::stretch)
    {
        const auto key = makeStretchKey (*sample, region, settings.reverse, settings.pitchSemitones, v.lengthQn, timing.bpm);
        if (checkStretch (key, sample->numChannels()) != StretchRange::ok)
        {
            engineStatus.stretchOutOfRangeTriggers.fetch_add (1, std::memory_order_relaxed);
            return;
        }
        const bool exact = stretched != nullptr && stretched->stretch == key && stretched->frames >= stretchLimits::minFrames;
        bool provisional = false;
        if (! exact && stretched != nullptr && stretched->stretch.sameMaterial (key) && stretched->frames >= stretchLimits::minFrames)
        {
            const double semitones = 12.0 * std::log2 (static_cast<double> (stretched->frames) / static_cast<double> (key.targetFrames));
            provisional = std::abs (semitones) <= stretchLimits::provisionalSemitones;
        }
        if (! exact && ! provisional)
        {
            engineStatus.stretchNotReadyTriggers.fetch_add (1, std::memory_order_relaxed); // 準備中: 鳴らさない
            return;
        }
        if (provisional)
            engineStatus.stretchProvisionalTriggers.fetch_add (1, std::memory_order_relaxed);
        v.stretched = stretched;
        v.buf = stretched;
        v.regionStart = 0;
        v.regionLength = stretched->frames; // 実際に出力されたフレーム数
        v.reverse = false;                  // 処理済みデータは、既に再生の向き
    }
    else if (settings.mode == PlayMode::original)
    {
        v.step = sample->sampleRate > 0.0 ? sample->sampleRate / sampleRate : 1.0;
        v.sounding = false; // 終点から計算した鳴り始めまで待つ (切り詰めるなら、すぐ)
        v.fadeIn = std::clamp (settings.fadeIn, 0.0, 1.0);
    }
    v.sourceStep = settings.mode == PlayMode::original ? v.step : static_cast<double> (v.regionLength) / std::max (1.0, samples);
    v.isRecorded = true;
    main = v;

    record = {};
    record.startSample = processed + offset;
    engineStatus.triggers.fetch_add (1, std::memory_order_relaxed);
}

double PlaybackEngine::startEnvelope (const Voice& v) noexcept
{
    double e = std::min (1.0, (static_cast<double> (v.age) + 1.0) / v.edgeFade);
    if (v.fadeInSamples > 0.0)
    {
        const double x = std::min (1.0, (static_cast<double> (v.age) + 1.0) / v.fadeInSamples);
        e *= x * x; // 2 乗の曲線: 静かに始まり、ふくらむ
    }
    return e;
}

void PlaybackEngine::cut (Voice& v, int offset) noexcept
{
    if (! v.active)
        return;
    if (! v.sounding) // Original の待機中: まだ何も出していないので、予約を捨てるだけ
    {
        v.active = false;
        return;
    }

    // 終点を越えないフェード: 残りが短ければ、その長さで消す
    const double untilEnd = boundaryOf (v.endRel) - offset;
    const double length = std::min (cutFadeSamples, untilEnd);
    if (v.isRecorded)
        record.finishedAtEnd = false;

    if (length < 1.0)
    {
        v.active = false;
        return;
    }

    const double fromGain = startEnvelope (v) * std::min (1.0, untilEnd / v.endFade);
    Voice faded = v;
    faded.cutting = true;
    faded.cutRemaining = static_cast<std::int64_t> (length);
    faded.cutGain = fromGain;
    faded.cutStep = fromGain / static_cast<double> (faded.cutRemaining);
    faded.isRecorded = false;
    tail = faded; // フェードの途中のものがあれば、打ち切る
    v.active = false;
}

void PlaybackEngine::renderVoice (Voice& v, float* left, float* right, int from, int to, const BlockTiming& timing) noexcept
{
    if (! v.active || from >= to)
        return;

    const double boundary = boundaryOf (v.endRel);
    const int stop = std::max (from, clampToBlock (boundary, to));
    const int ended = v.mode == PlayMode::original ? renderOriginal (v, left, right, from, stop, boundary)
                                                   : renderPhased (v, left, right, from, stop, boundary, timing);
    if (ended >= 0)
    {
        // Original が、終点より前に区間の終わりに着いた (鳴っている間にテンポが下がった)
        if (v.isRecorded)
        {
            record.endBoundary = processed + ended;
            record.finishedAtEnd = false;
        }
        engineStatus.originalEndedEarly.fetch_add (1, std::memory_order_relaxed);
        v.active = false;
        return;
    }

    if (boundary <= static_cast<double> (to))
    {
        // 終点に着いた (または、テンポの飛びで既に過ぎていた)
        if (v.isRecorded)
        {
            record.endBoundary = processed + static_cast<std::int64_t> (std::max (boundary, static_cast<double> (from)));
            record.finishedAtEnd = stop == static_cast<int> (boundary) && v.sounding;
        }
        v.active = false;
    }
}

int PlaybackEngine::renderPhased (Voice& v, float* left, float* right, int from, int stop, double boundary, const BlockTiming& timing) noexcept
{
    const double region = static_cast<double> (v.regionLength);
    v.sourceStep = region * timing.qnPerSample / v.lengthQn; // このブロックの速さ (帯域の制限にも使う)
    for (int n = from; n < stop; ++n)
    {
        const double x = std::clamp ((timing.ppqAt (n) - v.startPpq) / v.lengthQn, v.lastX, 1.0);
        v.lastX = x;
        const double envelope = std::min (1.0, (static_cast<double> (v.age) + 1.0) / v.edgeFade)
                              * std::min (1.0, (boundary - n) / v.endFade);
        writeFrame (v, left, right, n, x * region, envelope, v.sourceStep);
    }
    return -1;
}

int PlaybackEngine::renderOriginal (Voice& v, float* left, float* right, int from, int stop, double boundary) noexcept
{
    const double region = static_cast<double> (v.regionLength);
    for (int n = from; n < stop; ++n)
    {
        double source;
        if (! v.sounding)
        {
            // 区間の終わりが終点に来る位置 (終点は毎ブロック四分音符から計算し直すので、待っている間のテンポの変化を追う)
            source = region - (boundary - n) * v.step;
            if (source < 0.0)
                continue; // まだ待つ
            v.sounding = true;
            v.soundStart = source;
            v.age = 0;
            // 先頭を切り詰めた (1 フレーム以上): Fade In があれば、鳴る長さ (出力のサンプル) の割合でフェードインする
            if (v.fadeIn > 0.0 && source >= 1.0)
                v.fadeInSamples = v.fadeIn * (region - source) / v.step;
        }
        else
        {
            source = v.soundStart + static_cast<double> (v.age) * v.step; // 元の速さを保つ
        }
        if (source >= region)
            return n; // 区間を鳴らし終えた (終点より前: テンポが下がった)
        const double envelope = startEnvelope (v)
                              * std::min (1.0, (boundary - n) / v.endFade)
                              * std::min (1.0, (region - source) / v.step / v.endFade);
        writeFrame (v, left, right, n, source, envelope, v.step);
    }
    return -1;
}

void PlaybackEngine::renderCut (Voice& v, float* left, float* right, int from, int to) noexcept
{
    if (! v.active || from >= to)
        return;

    const bool mono = v.buf->numChannels() < 2;
    const double region = static_cast<double> (v.regionLength);

    for (int n = from; n < to; ++n)
    {
        if (v.cutRemaining <= 0)
        {
            v.active = false;
            return;
        }
        const double source = std::min (v.lastSource + v.sourceStep, region);
        v.cutGain = std::max (0.0, v.cutGain - v.cutStep);
        const float l = readFrame (v, 0, source, v.sourceStep);
        const float r = mono ? l : readFrame (v, 1, source, v.sourceStep);
        left[n] += static_cast<float> (v.cutGain) * l;
        right[n] += static_cast<float> (v.cutGain) * r;
        v.lastSource = source;
        --v.cutRemaining;
    }
    if (v.cutRemaining <= 0)
        v.active = false;
}

void PlaybackEngine::renderSegment (float* left, float* right, int from, int to, const BlockTiming& timing) noexcept
{
    const bool wasActive = main.active, wasRecorded = main.isRecorded;
    renderVoice (main, left, right, from, to, timing);
    renderCut (tail, left, right, from, to);

    bool silenced = false;
    for (int n = from; n < to; ++n)
    {
        if (gainRampRemaining > 0)
            gainCurrent = --gainRampRemaining == 0 ? gainTarget : gainCurrent + gainStep;
        left[n] *= gainCurrent;
        right[n] *= gainCurrent;
        // NaN は比較が偽になるので、「範囲の中」でないものを異常とする
        if (! silenced && ! (std::abs (left[n]) <= maxOutput && std::abs (right[n]) <= maxOutput))
        {
            silenced = true;
            main.active = false;
            tail.active = false;
            if (wasActive && wasRecorded)
            {
                record.endBoundary = processed + n;
                record.finishedAtEnd = false;
            }
            engineStatus.abnormalOutputs.fetch_add (1, std::memory_order_relaxed);
        }
        if (silenced)
            left[n] = right[n] = 0.0f;
    }
}

void PlaybackEngine::process (float* left, float* right, int numSamples, const BlockTiming& timing, const EngineEvent* events,
                              int numEvents, const SampleData* sample, Selection selection, const SampleData* stretched,
                              const TriggerSettings& settings, float gainLinear) noexcept
{
    // 続いているボイスの終点を、このブロックの位置に直す。不連続 (シーク・ループ・再生/停止) では、四分音符の位置が使えないので、
    // 前のブロックの値をずらしたものを使い、すぐに消す
    if (main.active)
        main.endRel = timing.discontinuity ? main.endRel - previousBlockSamples : timing.positionOf (main.endPpq);
    if (tail.active)
        tail.endRel -= previousBlockSamples;

    if (timing.discontinuity)
        cut (main, 0);
    else if (main.active && main.data != sample)
        cut (main, 0); // サンプルが入れ替わった (仕様 §4.2)

    // Gain (仕様 §5.3: 再生中も短い平滑化で反映する)。掛けるのは renderSegment
    if (! std::isfinite (gainLinear))
        gainLinear = gainInitialised ? gainTarget : 1.0f; // 有限でない値を平滑化に残さない
    if (! gainInitialised)
    {
        gainCurrent = gainTarget = gainLinear;
        gainInitialised = true;
    }
    else if (gainLinear < gainTarget || gainLinear > gainTarget)
    {
        gainTarget = gainLinear;
        gainRampRemaining = gainRampLength;
        gainStep = (gainTarget - gainCurrent) / static_cast<float> (gainRampLength);
    }

    int position = 0;
    for (int i = 0; i < numEvents; ++i)
    {
        const int at = std::clamp (events[i].offset, position, numSamples);
        renderSegment (left, right, position, at, timing);
        position = at;

        if (events[i].type == EngineEvent::Type::trigger)
            trigger (at, timing, sample, selection, stretched, settings);
        else
            cut (main, at);
    }
    renderSegment (left, right, position, numSamples, timing);

    previousBlockSamples = numSamples;
    processed += numSamples;

    if (main.active)
    {
        // 元の範囲の中の位置 (画面の波形の再生位置)。Original の待機中は負 (まだ鳴っていない)
        double shown = -1.0;
        if (main.sounding)
        {
            const double fraction = std::clamp (main.lastSource / std::max (1.0, static_cast<double> (main.regionLength)), 0.0, 1.0);
            const double inRegion = (main.shownReverse ? 1.0 - fraction : fraction) * static_cast<double> (main.shownLength);
            shown = static_cast<double> (main.shownStart) + std::clamp (inRegion, 0.0, static_cast<double> (main.shownLength - 1));
        }
        engineStatus.sourcePosition.store (shown, std::memory_order_relaxed);
        engineStatus.playingStart.store (main.shownStart, std::memory_order_relaxed);
        engineStatus.playingEnd.store (main.shownStart + main.shownLength, std::memory_order_relaxed);
        engineStatus.playingReverse.store (main.shownReverse, std::memory_order_relaxed);
        engineStatus.playingMode.store (static_cast<int> (main.mode), std::memory_order_relaxed);
        engineStatus.frameProgress.store (std::clamp ((timing.ppqAt (numSamples) - main.startPpq) / main.lengthQn, 0.0, 1.0),
                                          std::memory_order_relaxed);
    }
    engineStatus.waiting.store (main.active && ! main.sounding, std::memory_order_relaxed);
    engineStatus.playingSerial.store (main.active ? main.data->serial : 0, std::memory_order_relaxed);
    engineStatus.playing.store (main.active, std::memory_order_release);
    engineStatus.bpm.store (timing.bpm, std::memory_order_relaxed);
    engineStatus.numerator.store (timing.timeSig.numerator, std::memory_order_relaxed);
    engineStatus.denominator.store (timing.timeSig.denominator, std::memory_order_relaxed);
    engineStatus.tempoFromHost.store (timing.tempoFromHost, std::memory_order_relaxed);
    engineStatus.timeSigFromHost.store (timing.timeSigFromHost, std::memory_order_relaxed);
    engineStatus.hostSynced.store (timing.hostSynced, std::memory_order_relaxed);
}
} // namespace fxfit
