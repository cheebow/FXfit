// SPDX-License-Identifier: AGPL-3.0-or-later
// 移植元と変更点は SampleLoader.h。
#include "plugin/SampleLoader.h"

#include "engine/SampleHandoff.h"

#include <cheebow/audio/SafeFile.h>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>

#include <cmath>

namespace fxfit
{
namespace
{
LoadResult failure (const juce::String& message) { return { nullptr, message, nullptr }; }

std::unique_ptr<juce::AudioFormatReader> openReader (const std::string& bytes)
{
    // 中身で判定する (拡張子に頼らない)。WAV と AIFF だけ
    juce::WavAudioFormat wav;
    juce::AiffAudioFormat aiff;
    for (juce::AudioFormat* format : { static_cast<juce::AudioFormat*> (&wav), static_cast<juce::AudioFormat*> (&aiff) })
    {
        auto stream = std::make_unique<juce::MemoryInputStream> (bytes.data(), bytes.size(), false);
        if (auto* reader = format->createReaderFor (stream.get(), false))
        {
            stream.release(); // 開けたら reader が持つ (開けなければ、ここの unique_ptr が消す)
            return std::unique_ptr<juce::AudioFormatReader> (reader);
        }
    }
    return {};
}
} // namespace

std::string sha256Of (const std::string& bytes)
{
    return juce::SHA256 (bytes.data(), bytes.size()).toHexString().toLowerCase().toStdString();
}

LoadResult decodeSample (std::string bytes, const juce::String& fileName, std::uint64_t serial, std::string sha256)
{
    if (bytes.empty())
        return failure ("The file is empty.");
    if (static_cast<std::int64_t> (bytes.size()) > limits::maxFileBytes)
        return failure ("The file is too large (the limit is 128 MB).");

    const auto reader = openReader (bytes);
    if (reader == nullptr)
        return failure ("Only WAV and AIFF files can be loaded (the file could not be read as either).");

    const double rate = reader->sampleRate;
    const auto channels = static_cast<int> (reader->numChannels);
    const auto frames = static_cast<std::int64_t> (reader->lengthInSamples);

    if (! (rate >= limits::minSampleRate && rate <= limits::maxSampleRate))
        return failure ("The sample rate is not supported (" + juce::String (rate, 0) + " Hz).");
    if (channels < 1 || channels > 2)
        return failure ("Only mono and stereo files can be loaded (this file has " + juce::String (channels) + " channels).");
    if (frames < minimumSelectionFrames)
        return failure ("The file has no audio.");
    if (static_cast<double> (frames) / rate > limits::maxSeconds + 1.0e-9)
        return failure ("The file is " + juce::String (static_cast<double> (frames) / rate, 1) + " s long (the limit is 60 s).");
    if (frames * channels * static_cast<std::int64_t> (sizeof (float)) > limits::maxDecodedBytes || frames > SampleHandoff::maxFrames)
        return failure ("The file is too large once decoded (the limit is 64 MB of audio).");

    auto data = std::make_shared<SampleData>();
    data->sampleRate = rate;
    data->bitsPerSample = static_cast<int> (reader->bitsPerSample);
    data->frames = frames;
    data->fileName = fileName.toStdString();
    data->serial = serial;
    data->channels.assign (static_cast<std::size_t> (channels), std::vector<float> (static_cast<std::size_t> (frames)));

    std::vector<float*> pointers;
    for (auto& c : data->channels)
        pointers.push_back (c.data());

    // 最大のブロックごとに読む (reader の read は int の長さ)
    constexpr std::int64_t chunk = 1 << 20;
    for (std::int64_t start = 0; start < frames; start += chunk)
    {
        const auto count = static_cast<int> (std::min (chunk, frames - start));
        std::vector<float*> at;
        for (auto* p : pointers)
            at.push_back (p + start);
        if (! reader->read (at.data(), channels, start, count))
            return failure ("The file is damaged (its audio could not be read).");
    }

    // 有限でない値・非正規化数を 0 に (仕様 §7.3)。有限でも大きすぎる値があれば断る (limits::maxAmplitude)。
    // 読み込みと状態の復元の両方がここを通る。切り詰めも正規化もしない
    float peak = 0.0f;
    for (auto& c : data->channels)
        for (auto& v : c)
        {
            const float magnitude = std::abs (v);
            if (! std::isfinite (v) || magnitude < 1.0e-30f)
                v = 0.0f;
            else if (magnitude > peak)
                peak = magnitude;
        }
    if (peak > limits::maxAmplitude)
    {
        auto result = failure ("the audio is too loud to be valid (peak about +" + juce::String (juce::roundToInt (std::ceil (20.0 * std::log10 (static_cast<double> (peak)))))
                                + " dBFS; the limit is about +24 dBFS)");
        result.withheld = std::make_shared<WithheldSample>();
        auto& w = *result.withheld;
        w.fileName = data->fileName;
        w.sha256 = sha256.empty() ? sha256Of (bytes) : std::move (sha256);
        w.originalBytes = std::move (bytes);
        w.frames = frames;
        w.channels = channels;
        w.sampleRate = rate;
        return result; // デコードした音声は、ここで手放す
    }

    data->peaks = makePeaks (data->channels, frames);
    data->sha256 = sha256.empty() ? sha256Of (bytes) : std::move (sha256);
    data->originalBytes = std::move (bytes);
    return { std::move (data), {}, nullptr };
}

LoadResult loadSampleFile (const juce::File& file, std::uint64_t serial)
{
    namespace files = cheebow::audio::files;
    std::string bytes;
    // 利用者が選んだファイルなので、シンボリックリンクはたどる。FIFO・デバイス・上限を超えるものは読まない
    const auto status = files::readRegularFile (file.getFullPathName().toStdString(), limits::maxFileBytes, files::LinkPolicy::follow, bytes);
    switch (status)
    {
        case files::ReadStatus::ok: break;
        case files::ReadStatus::missing: return failure ("The file was not found.");
        case files::ReadStatus::notRegularFile: return failure ("This is not an audio file.");
        case files::ReadStatus::tooLarge: return failure ("The file is too large (the limit is 128 MB).");
        case files::ReadStatus::changed: return failure ("The file changed while it was being read.");
        case files::ReadStatus::ioError: return failure ("The file could not be read.");
    }
    return decodeSample (std::move (bytes), file.getFileName(), serial);
}
} // namespace fxfit
