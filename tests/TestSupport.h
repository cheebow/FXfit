// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit のテストの共通の補助: パラメーター、テスト用の素材 (WAV・AIFF を書く)、ホストの代わり (プレイヘッド、ブロックごとの処理)、
// 出力の最初・最後の音。ProductTests.cpp (P1 の再生) と P2Tests.cpp (状態・受け渡し・画面) が使う。
#pragma once

#include "plugin/PluginProcessor.h"

#include <cheebow/testing/AllocationWatch.h>
#include <cheebow/testing/ParameterDump.h>
#include <cheebow/testing/SignalAnalysis.h>

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <cstdlib>
#include <functional>
#include <thread>

namespace fxfit_test
{
using namespace cheebow::audio::test;
using fxfit::Processor;
namespace ids = fxfit::ids;

// ---- パラメーター ----
inline void setParameter (Processor& processor, const char* id, float value)
{
    auto* p = processor.apvts.getParameter (id);
    jassert (p != nullptr);
    p->setValueNotifyingHost (p->convertTo0to1 (value));
}

inline float parameterValue (Processor& processor, const char* id)
{
    auto* p = processor.apvts.getParameter (id);
    return p->convertFrom0to1 (p->getValue());
}

inline void setRepitch (Processor& p) { setParameter (p, ids::mode, 1.0f); }

inline juce::String fourCC (int code)
{
    juce::String s;
    for (int shift = 24; shift >= 0; shift -= 8) s << juce::String::charToString ((juce::juce_wchar) ((code >> shift) & 0xff));
    return s;
}

// ---- テスト用の素材 ----
/** このテストの実行だけのフォルダー (TMPDIR の下)。最後に removeScratch で消す。 */
inline juce::File scratch()
{
    static const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("fxfit-tests-" + juce::Uuid().toString());
    dir.createDirectory(); // 前のテストの節が消していても作り直す
    return dir;
}

using Generator = std::function<float (int channel, std::int64_t frame)>;

inline juce::File writeAudio (const juce::String& name, bool aiff, int channels, double rate, std::int64_t frames, int bits, const Generator& gen)
{
    const auto file = scratch().getChildFile (name);
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    std::unique_ptr<juce::AudioFormat> format;
    if (aiff) format = std::make_unique<juce::AiffAudioFormat>();
    else format = std::make_unique<juce::WavAudioFormat>();
    auto options = juce::AudioFormatWriterOptions{}.withSampleRate (rate).withNumChannels (channels).withBitsPerSample (bits);
    if (bits == 32)
        options = options.withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
    auto writer = format->createWriterFor (stream, options);
    jassert (writer != nullptr);
    juce::AudioBuffer<float> buffer (channels, (int) frames);
    for (int c = 0; c < channels; ++c)
        for (std::int64_t f = 0; f < frames; ++f)
            buffer.setSample (c, (int) f, gen (c, f));
    writer->writeFromAudioSampleBuffer (buffer, 0, (int) frames);
    writer.reset();
    return file;
}

// 末尾が分かる素材: 0.25 から 1.0 へ上がる直線 (右は符号を反転)。float で書くので値はそのまま
inline Generator ramp (std::int64_t frames)
{
    return [frames] (int channel, std::int64_t f) {
        const float v = 0.25f + 0.75f * (float) f / (float) (frames - 1);
        return channel == 0 ? v : -v;
    };
}

inline bool load (Processor& p, const juce::File& file)
{
    p.loadSample (file);
    return p.waitForLoads (20000) && p.loadStatus().error.isEmpty();
}

// ---- ホストの代わり ----
struct TestPlayHead final : juce::AudioPlayHead
{
    juce::Optional<PositionInfo> getPosition() const override
    {
        if (! available)
            return {};
        PositionInfo info;
        info.setIsPlaying (playing);
        if (hasBpm) info.setBpm (bpm);
        if (hasPpq) info.setPpqPosition (ppq);
        if (hasTimeSig) info.setTimeSignature (TimeSignature { numerator, denominator });
        info.setTimeInSamples (time);
        return info;
    }
    void restart()
    {
        available = playing = hasBpm = hasPpq = hasTimeSig = true;
        bpm = 120.0;
        ppq = 0.0;
        numerator = denominator = 4;
        time = 0;
    }
    bool available = true, playing = true, hasBpm = true, hasPpq = true, hasTimeSig = true;
    double bpm = 120.0, ppq = 0.0;
    int numerator = 4, denominator = 4;
    juce::int64 time = 0;
};

struct Midi
{
    int at;
    juce::MidiMessage message;
};

struct Script
{
    double sampleRate = 48000.0;
    std::vector<int> blocks { 512 };
    int total = 48000;
    std::function<void (int blockStart, int blockSize, TestPlayHead&)> before; // ブロックの前に、ホストを変える
    bool prepare = true;
};

/** ホストのようにブロックごとに処理する。プレイヘッドは、再生中ならブロックの長さ × そのときの BPM で進む (FakePlayHead と同じ)。 */
inline juce::AudioBuffer<float> render (Processor& p, TestPlayHead& head, const Script& s, const std::vector<Midi>& midi = {})
{
    const int maxBlock = *std::max_element (s.blocks.begin(), s.blocks.end());
    p.setPlayHead (&head);
    if (s.prepare)
    {
        p.setRateAndBufferSizeDetails (s.sampleRate, maxBlock);
        p.prepareToPlay (s.sampleRate, maxBlock);
    }
    juce::AudioBuffer<float> out (2, s.total), block (2, maxBlock);
    out.clear();
    int pos = 0;
    std::size_t index = 0;
    while (pos < s.total)
    {
        const int n = std::min (s.blocks[index++ % s.blocks.size()], s.total - pos);
        if (s.before) s.before (pos, n, head);
        juce::MidiBuffer buffer;
        for (const auto& m : midi)
            if (m.at >= pos && m.at < pos + n)
                buffer.addEvent (m.message, m.at - pos);
        juce::AudioBuffer<float> view (block.getArrayOfWritePointers(), 2, n);
        p.processBlock (view, buffer);
        for (int c = 0; c < 2; ++c)
            out.copyFrom (c, pos, view, c, 0, n);
        if (head.playing)
            head.ppq += n * head.bpm / (60.0 * s.sampleRate);
        head.time += n;
        pos += n;
    }
    p.setPlayHead (nullptr);
    return out;
}

inline Midi noteOn (int at, int note = 60, float velocity = 0.8f) { return { at, juce::MidiMessage::noteOn (1, note, velocity) }; }
inline Midi noteOff (int at, int note = 60) { return { at, juce::MidiMessage::noteOff (1, note) }; }

/** 出力の最後の 0 でないサンプル (どちらかのチャンネル)。なければ -1。 */
inline int lastSound (const juce::AudioBuffer<float>& b)
{
    for (int i = b.getNumSamples() - 1; i >= 0; --i)
        if (b.getSample (0, i) != 0.0f || b.getSample (1, i) != 0.0f)
            return i;
    return -1;
}

inline int firstSound (const juce::AudioBuffer<float>& b)
{
    for (int i = 0; i < b.getNumSamples(); ++i)
        if (b.getSample (0, i) != 0.0f || b.getSample (1, i) != 0.0f)
            return i;
    return -1;
}

inline long long expectedLength (double quarterNotes, double bpm, double rate) { return std::llround (quarterNotes * 60.0 / bpm * rate); }


/** scratch() と、JUCE が TMPDIR の下に作るこのテストのフォルダー (空なら) を消す。 */
inline void removeScratch()
{
    const auto dir = scratch();
    dir.deleteRecursively();
    const auto parent = dir.getParentDirectory();
    if (parent.getFileName() == "fxfit_tests" && parent.getNumberOfChildFiles (juce::File::findFilesAndDirectories | juce::File::ignoreHiddenFiles) == 0)
        parent.deleteFile();
}
} // namespace fxfit_test
