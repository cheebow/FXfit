// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/StretchRenderer.h"

#include <rubberband/RubberBandStretcher.h>

#include <algorithm>
#include <cmath>

namespace fxfit
{
namespace
{
constexpr std::size_t chunkFrames = 2048;
}

std::shared_ptr<const SampleData> renderStretch (const SampleData& source, const StretchKey& key, std::uint64_t serial,
                                                 const std::function<bool()>& shouldAbort, StretchStats* stats)
{
    const auto started = juce::Time::getMillisecondCounterHiRes();
    const int channels = source.numChannels();
    if (! key.valid() || key.sourceSerial != source.serial || channels < 1 || key.start < 0 || key.end > source.frames
        || checkStretch (key, channels) != StretchRange::ok)
        return nullptr;

    const auto regionFrames = static_cast<std::size_t> (key.end - key.start);
    const auto target = static_cast<std::size_t> (key.targetFrames);

    // 範囲 (再生の向きに並べる。Reverse なら逆にしてから伸縮する)
    std::vector<std::vector<float>> input (static_cast<std::size_t> (channels), std::vector<float> (regionFrames));
    for (int c = 0; c < channels; ++c)
    {
        const float* from = source.channel (c) + key.start;
        auto& to = input[static_cast<std::size_t> (c)];
        std::copy (from, from + regionFrames, to.begin());
        if (key.reverse)
            std::reverse (to.begin(), to.end());
    }

    using RubberBand::RubberBandStretcher;
    const double timeRatio = static_cast<double> (target) / static_cast<double> (regionFrames);
    const double pitchScale = std::pow (2.0, key.pitchSemitones / 12.0);
    RubberBandStretcher stretcher (static_cast<std::size_t> (std::llround (source.sampleRate)), static_cast<std::size_t> (channels),
                                   RubberBandStretcher::OptionProcessOffline | RubberBandStretcher::OptionEngineFiner
                                       | RubberBandStretcher::OptionChannelsTogether,
                                   timeRatio, pitchScale);
    stretcher.setExpectedInputDuration (regionFrames);
    stretcher.setMaxProcessSize (chunkFrames);

    const auto aborted = [&shouldAbort] { return shouldAbort && shouldAbort(); };
    std::vector<const float*> in (static_cast<std::size_t> (channels));
    const auto point = [&] (std::size_t position) {
        for (int c = 0; c < channels; ++c)
            in[static_cast<std::size_t> (c)] = input[static_cast<std::size_t> (c)].data() + position;
    };

    // 1 回目: 範囲の全体を見せる
    for (std::size_t position = 0; position < regionFrames; position += chunkFrames)
    {
        if (aborted())
            return nullptr;
        const auto count = std::min (chunkFrames, regionFrames - position);
        point (position);
        stretcher.study (in.data(), count, position + count >= regionFrames);
    }

    // 2 回目: 伸縮して、出てきたものを集める (目標の長さまで)
    auto result = std::make_shared<SampleData>();
    result->sampleRate = source.sampleRate;
    result->serial = serial;
    result->stretch = key;
    result->channels.assign (static_cast<std::size_t> (channels), std::vector<float> (target));
    std::vector<std::vector<float>> scratch (static_cast<std::size_t> (channels), std::vector<float> (chunkFrames));
    std::vector<float*> out (static_cast<std::size_t> (channels));
    for (int c = 0; c < channels; ++c)
        out[static_cast<std::size_t> (c)] = scratch[static_cast<std::size_t> (c)].data();

    std::size_t written = 0;
    const auto drain = [&] {
        for (;;)
        {
            const int available = stretcher.available();
            if (available <= 0)
                break;
            const auto retrieved = stretcher.retrieve (out.data(), std::min (static_cast<std::size_t> (available), chunkFrames));
            if (retrieved == 0)
                break;
            const auto toCopy = std::min (retrieved, target - written);
            for (int c = 0; c < channels && toCopy > 0; ++c)
                std::copy (out[static_cast<std::size_t> (c)], out[static_cast<std::size_t> (c)] + toCopy,
                           result->channels[static_cast<std::size_t> (c)].begin() + static_cast<std::ptrdiff_t> (written));
            written += toCopy;
        }
    };
    for (std::size_t position = 0; position < regionFrames; position += chunkFrames)
    {
        if (aborted())
            return nullptr;
        const auto count = std::min (chunkFrames, regionFrames - position);
        point (position);
        stretcher.process (in.data(), count, position + count >= regionFrames);
        drain();
    }
    drain();

    // 実際に出力された長さを使う (足りない分を無音で埋めない。再生は、この長さを終点に合わせて読む)
    if (written < static_cast<std::size_t> (stretchLimits::minFrames))
        return nullptr;
    for (auto& c : result->channels)
        c.resize (written);
    result->frames = static_cast<std::int64_t> (written);
    if (stats != nullptr)
    {
        stats->outputFrames = result->frames;
        stats->milliseconds = juce::Time::getMillisecondCounterHiRes() - started;
    }
    return result;
}

// ---- StretchWorker ----
StretchWorker::StretchWorker (Callback onFinished) : juce::Thread ("FXfit stretch"), callback (std::move (onFinished))
{
    startThread (juce::Thread::Priority::low);
}

StretchWorker::~StretchWorker()
{
    cancel();
    signalThreadShouldExit();
    notify();
    stopThread (30000);
}

std::uint64_t StretchWorker::request (std::shared_ptr<const SampleData> source, const StretchKey& key, std::uint64_t serial)
{
    std::uint64_t g = 0;
    {
        const std::lock_guard<std::mutex> l (lock);
        pendingSource = std::move (source);
        pendingKey = key;
        pendingSerial = serial;
        hasPending = true;
        g = ++latest;
    }
    notify();
    return g;
}

void StretchWorker::cancel()
{
    std::shared_ptr<const SampleData> drop;
    {
        const std::lock_guard<std::mutex> l (lock);
        drop = std::move (pendingSource);
        hasPending = false;
        ++latest;
    }
}

std::uint64_t StretchWorker::generation() const
{
    const std::lock_guard<std::mutex> l (lock);
    return latest;
}

bool StretchWorker::busy() const
{
    const std::lock_guard<std::mutex> l (lock);
    return hasPending || running;
}

void StretchWorker::run()
{
    while (! threadShouldExit())
    {
        std::shared_ptr<const SampleData> source;
        StretchKey key;
        std::uint64_t serial = 0, started = 0;
        {
            const std::lock_guard<std::mutex> l (lock);
            if (hasPending)
            {
                source = std::move (pendingSource);
                key = pendingKey;
                serial = pendingSerial;
                hasPending = false;
                running = true;
                started = latest;
            }
        }
        if (source == nullptr)
        {
            wait (-1);
            continue;
        }

        const auto superseded = [&] {
            const std::lock_guard<std::mutex> l (lock);
            return latest != started;
        };
        std::shared_ptr<const SampleData> result;
        StretchStats stats;
        try
        {
            result = renderStretch (*source, key, serial, [&] { return threadShouldExit() || superseded(); }, &stats);
        }
        catch (const std::bad_alloc&)
        {
            result = nullptr; // 大きすぎて作れない: 失敗として渡す
        }
        source = nullptr;
        if (! threadShouldExit() && ! superseded())
            callback (started, key, std::move (result), stats);
        result = nullptr; // 渡さなかったものは、ここ (このスレッド) で手放す

        const std::lock_guard<std::mutex> l (lock);
        running = false;
    }
}
} // namespace fxfit
