// SPDX-License-Identifier: AGPL-3.0-or-later
// 異常に大きい値を持つ浮動小数点の素材 (D-017)。ファイルの読み込みと、状態に埋め込まれた素材の復元から、出力までを通して確かめる:
//   - 0 dBFS を超える通常の素材 (絶対値 16、約 +24 dBFS まで) は、切り詰めも正規化もせず、そのままの大きさで鳴る。出力の異常の判定にも掛からない
//   - 上限を超える素材は、読み込みでも状態の復元でも断る。復元では無音とエラー (前のサンプルも鳴らさない)
//   - 状態の復元で、大きさだけを理由に断った素材の原本は、状態の保存で同じバイト列のまま書き戻す。壊れた素材は書き戻さない
//   - エンジンの最終の出力の判定: 有限でない値・過大な値を 1 つも出さず、左右とも止め、次のトリガーから普通に鳴る。ブロックの分け方によらない
// 音声デバイスは使わない (メモリーの中で処理して、値を調べるだけ)。異常な素材はこのテストの一時フォルダーにだけ書き、最後に消す。
// ログの「level:」の行に、入力の値・出力のピーク・有限でないサンプルの数を出す。
#include "TestSupport.h"
#include "plugin/SampleLoader.h"
#include "plugin/StateContainer.h"
#include "ui/PluginEditor.h"

#include <limits>

namespace
{
using namespace cheebow::audio::test;
using namespace fxfit_test;
using fxfit::Processor;
namespace ids = fxfit::ids;
namespace pl = cheebow::audio::plugin;
namespace container = fxfit::container;

struct Measured
{
    double peak = 0.0;    // 有限なサンプルの絶対値の最大
    int nonFinite = 0;    // NaN・Inf の数
};

Measured measure (const juce::AudioBuffer<float>& b)
{
    Measured m;
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const float v = b.getSample (c, i);
            if (! std::isfinite (v)) ++m.nonFinite;
            else m.peak = std::max (m.peak, (double) std::abs (v));
        }
    return m;
}

/** 正負の大きな値が隣り合う素材 (half フレームごとに符号が変わる: 補間の差が最大になる)。 */
Generator square (float amplitude, int half = 2)
{
    return [amplitude, half] (int, std::int64_t f) { return (f / half) % 2 == 0 ? amplitude : -amplitude; };
}

struct Path
{
    const char* name;
    float mode;            // play.mode
    std::int64_t frames;
    double rate;
    int half = 2; // 素材の符号が変わる間隔 (速く読むときは、帯域の制限で消えない長さにする)
};

// ホストは 48 kHz、120 BPM、Length 1/4 Bar (24,000 サンプル)
constexpr Path paths[] {
    { "Original, integer positions", 2.0f, 24000, 48000.0 },
    { "Original 44.1 kHz, Hermite", 2.0f, 22050, 44100.0 },
    { "Repitch slower, Hermite", 1.0f, 16000, 48000.0 },
    { "Repitch faster, sinc", 1.0f, 60000, 48000.0, 10 },
    { "Stretch", 0.0f, 16000, 48000.0 },
};

juce::AudioBuffer<float> play (Processor& p, const Path& path, bool reverse, float gainDb)
{
    setParameter (p, ids::length, 0.0f);
    setParameter (p, ids::mode, path.mode);
    setParameter (p, ids::reverse, reverse ? 1.0f : 0.0f);
    setParameter (p, ids::gain, gainDb);
    p.setNonRealtime (true); // Stretch の処理済みデータを待つ (オフラインの書き出しと同じ)
    TestPlayHead head;
    Script s;
    s.total = 26000;
    return render (p, head, s, { noteOn (100) });
}

/** 状態に埋め込まれた素材を、同じ形 (フレーム数・チャンネル・レート) の別の素材に差し替えた状態。前の版が保存した状態と同じ形になる。 */
juce::MemoryBlock withSample (const juce::MemoryBlock& state, const std::string& bytes)
{
    const auto parsed = container::parse ({ static_cast<const char*> (state.getData()), state.getSize() });
    auto decoded = pl::decodeState (fxfit::stateFormat(), parsed.kitState.data(), static_cast<int> (parsed.kitState.size()));
    jassert (parsed.ok && decoded.ok);
    auto snapshot = decoded.snapshot;
    auto extra = juce::JSON::parse (juce::JSON::toString (snapshot.extra));
    if (auto* o = extra["sample"].getDynamicObject())
    {
        o->setProperty ("bytes", static_cast<juce::int64> (bytes.size()));
        o->setProperty ("sha256", juce::String (fxfit::sha256Of (bytes)));
    }
    snapshot.extra = extra;
    const auto kit = pl::encodeState (fxfit::stateFormat(), snapshot);
    juce::MemoryBlock out;
    out.setSize (static_cast<std::size_t> (container::sizeFor (kit.getSize(), bytes.size())));
    container::write (static_cast<char*> (out.getData()), { static_cast<const char*> (kit.getData()), kit.getSize() }, { bytes.data(), bytes.size() });
    return out;
}

std::string readBytes (const juce::File& f)
{
    juce::MemoryBlock m;
    f.loadFileAsData (m);
    return std::string (static_cast<const char*> (m.getData()), m.getSize());
}

/** 32 ビット浮動小数点の AIFF-C (fl32、ビッグエンディアン、48 kHz)。JUCE は書き出せないので、ここで組み立てる。 */
juce::File writeFloatAiff (const juce::String& name, int channels, int frames, const Generator& gen)
{
    juce::MemoryOutputStream body;
    body.write ("AIFC", 4);
    body.write ("FVER", 4); body.writeIntBigEndian (4); body.writeIntBigEndian ((int) 0xA2805140);
    body.write ("COMM", 4); body.writeIntBigEndian (24);
    body.writeShortBigEndian ((short) channels);
    body.writeIntBigEndian (frames);
    body.writeShortBigEndian (32);
    const unsigned char rate48k[10] { 0x40, 0x0e, 0xbb, 0x80, 0, 0, 0, 0, 0, 0 }; // 80 ビットの 48000
    body.write (rate48k, 10);
    body.write ("fl32", 4); body.writeShortBigEndian (0); // 名前は空
    body.write ("SSND", 4); body.writeIntBigEndian (8 + frames * channels * 4);
    body.writeIntBigEndian (0); body.writeIntBigEndian (0);
    for (int f = 0; f < frames; ++f)
        for (int c = 0; c < channels; ++c)
            body.writeFloatBigEndian (gen (c, f));
    juce::MemoryOutputStream file;
    file.write ("FORM", 4); file.writeIntBigEndian ((int) body.getDataSize());
    file.write (body.getData(), body.getDataSize());
    const auto target = scratch().getChildFile (name);
    target.replaceWithData (file.getData(), file.getDataSize());
    return target;
}

/** 状態の中の、サンプルの区画のバイト列。 */
std::string sampleOf (const juce::MemoryBlock& state)
{
    const auto parsed = container::parse ({ static_cast<const char*> (state.getData()), state.getSize() });
    return std::string (parsed.sample.begin(), parsed.sample.end());
}

/** 状態の EXTRA の "sample"。 */
juce::var infoOf (const juce::MemoryBlock& state)
{
    const auto parsed = container::parse ({ static_cast<const char*> (state.getData()), state.getSize() });
    return pl::decodeState (fxfit::stateFormat(), parsed.kitState.data(), static_cast<int> (parsed.kitState.size())).snapshot.extra["sample"];
}

/** EXTRA の "sample" の 1 つの値を変えた状態 (サンプルのバイト列は同じ)。 */
juce::MemoryBlock withInfo (const juce::MemoryBlock& state, const char* key, const juce::var& value)
{
    const auto parsed = container::parse ({ static_cast<const char*> (state.getData()), state.getSize() });
    auto snapshot = pl::decodeState (fxfit::stateFormat(), parsed.kitState.data(), static_cast<int> (parsed.kitState.size())).snapshot;
    auto extra = juce::JSON::parse (juce::JSON::toString (snapshot.extra));
    extra["sample"].getDynamicObject()->setProperty (key, value);
    snapshot.extra = extra;
    const auto kit = pl::encodeState (fxfit::stateFormat(), snapshot);
    juce::MemoryBlock out;
    out.setSize (static_cast<std::size_t> (container::sizeFor (kit.getSize(), parsed.sample.size())));
    container::write (static_cast<char*> (out.getData()), { static_cast<const char*> (kit.getData()), kit.getSize() }, parsed.sample);
    return out;
}

juce::MemoryBlock stateOf (Processor& p)
{
    juce::MemoryBlock m;
    p.getStateInformation (m);
    return m;
}

bool restores (Processor& p, const juce::MemoryBlock& m) { return p.restoreState (m.getData(), m.getSize()).isEmpty(); }

/** エンジンを直接動かす (120 BPM、48 kHz、Original、Length 1/4 Bar = 24,000 サンプル)。notes の位置は通し番号。process が受け取る素材は
    ブロックに 1 つなので、素材の違うノートを同じブロックに入れない。 */
struct EngineRun
{
    juce::AudioBuffer<float> out;
    std::uint64_t abnormal = 0;
    int allocations = 0;
};
EngineRun runEngine (const std::vector<int>& blocks, int total, const std::vector<std::pair<int, const fxfit::SampleData*>>& notes, float gain)
{
    fxfit::PlaybackEngine engine;
    fxfit::TransportClock clock;
    engine.prepare (48000.0);
    clock.prepare (48000.0);
    fxfit::TriggerSettings settings;
    settings.lengthIndex = 0;
    EngineRun r;
    r.out.setSize (2, total);
    r.out.clear();
    const fxfit::SampleData* current = notes.front().second;
    std::size_t index = 0;
    AllocationWatch watch;
    for (int pos = 0; pos < total;)
    {
        const int n = std::min (blocks[index++ % blocks.size()], total - pos);
        std::array<fxfit::EngineEvent, 8> events {};
        int count = 0;
        for (const auto& [at, data] : notes)
            if (at >= pos && at < pos + n)
            {
                events[(std::size_t) count++] = { at - pos, fxfit::EngineEvent::Type::trigger };
                current = data;
            }
        engine.process (r.out.getWritePointer (0, pos), r.out.getWritePointer (1, pos), n, clock.beginBlock ({}, n), events.data(), count,
                        current, { 0, current->frames }, nullptr, settings, gain);
        pos += n;
    }
    r.allocations = (int) watch.count();
    r.abnormal = engine.status().abnormalOutputs.load();
    return r;
}

struct SampleLevelTests final : juce::UnitTest
{
    SampleLevelTests() : juce::UnitTest ("FXfit sample level (D-017)", "fxfit") {}

    void logLine (const juce::String& how, float amplitude, const Path& path, bool reverse, float gain, const Measured& m)
    {
        logMessage ("level: " + how + " | input +-" + juce::String::formatted ("%.6g", (double) amplitude) + " | " + path.name
                    + (reverse ? " | reverse" : "") + " | gain " + juce::String (gain, 0) + " dB | peak "
                    + juce::String::formatted ("%.6g", m.peak) + " | non-finite " + juce::String (m.nonFinite));
    }

    void runTest() override
    {
        const float largest = std::numeric_limits<float>::max();
        constexpr float limit = fxfit::limits::maxAmplitude; // 16 (約 +24 dBFS)

        beginTest ("Float samples above 0 dBFS, up to 16 (about +24 dBFS), play at their own level: not clipped, not normalised, finite, never stopped as abnormal");
        for (const auto& path : paths)
        {
            // 同じ形の 0.5 の素材を基準にする: どの大きさでも、出力は入力に比例する
            for (const bool reverse : { false, true })
            {
                std::unique_ptr<juce::AudioBuffer<float>> reference;
                for (const float amplitude : { 0.5f, 1.0f, 4.0f, std::nextafter (limit, 0.0f), limit })
                {
                    const auto file = writeAudio ("level-ok.wav", false, 2, path.rate, path.frames, 32, square (amplitude, path.half));
                    for (const float gain : { 0.0f, 6.0f })
                    {
                        Processor p;
                        expect (load (p, file), "accepted: " + juce::String (amplitude));
                        if (p.sample() == nullptr) continue;
                        expectEquals (p.sample()->channel (0)[0], amplitude, "the decoded value is the file's value");
                        const auto out = play (p, path, reverse, gain);
                        const auto m = measure (out);
                        logLine ("file", amplitude, path, reverse, gain, m);
                        expectEquals (m.nonFinite, 0);
                        expect (m.peak > 0.1 * amplitude, "it sounds");
                        expect (m.peak <= fxfit::PlaybackEngine::maxOutput);
                        expectEquals ((int) p.engineStatus().abnormalOutputs.load(), 0);
                        if (gain > 0.0f) continue;
                        if (reference == nullptr)
                        {
                            reference = std::make_unique<juce::AudioBuffer<float>> (out);
                            continue;
                        }
                        if (path.mode < 0.5f) continue; // Stretch は、大きさに厳密には比例しない (Rubber Band の解析)
                        double worst = 0.0;
                        const double ratio = amplitude / 0.5;
                        for (int i = 0; i < out.getNumSamples(); ++i)
                            worst = std::max (worst, std::abs (out.getSample (0, i) / ratio - (double) reference->getSample (0, i)));
                        expect (worst < 1.0e-6, juce::String (path.name) + ": proportional to the input (" + juce::String (worst, 9) + ")");
                    }
                }
            }
        }

        beginTest ("Samples above the limit are refused when loading a file (WAV and AIFF); the sample in use stays");
        for (const bool aiff : { false, true })
        {
            const auto good = writeAudio ("level-good.wav", false, 1, 48000.0, 16000, 32, square (0.5f));
            if (aiff) // 浮動小数点の AIFF の、上限の中の値は通る (組み立てたファイルが正しいことの確認も兼ねる)
            {
                Processor p;
                expect (load (p, writeFloatAiff ("level-ok.aiff", 2, 16000, square (4.0f))), p.loadStatus().error);
                expect (p.sample() != nullptr && juce::exactlyEqual (p.sample()->channel (1)[2], -4.0f), "the decoded value is the file's value");
            }
            for (const float amplitude : { std::nextafter (limit, largest), 1000.0f, 32768.0f, 1.0e30f, 1.0e38f, largest })
                for (const bool onlyOneFrame : { false, true }) // 1 フレームだけでも見つける (右のチャンネルの負の値)
                {
                    const Generator values = [=] (int c, std::int64_t f) {
                        if (onlyOneFrame) return c == 1 && f == 7001 ? -amplitude : 0.25f;
                        return square (amplitude) (c, f);
                    };
                    const auto bad = aiff ? writeFloatAiff ("level-bad.aiff", 2, 16000, values)
                                          : writeAudio ("level-bad.wav", false, 2, 48000.0, 16000, 32, values);
                    Processor p;
                    expect (load (p, good));
                    const auto before = p.sample();
                    expect (! load (p, bad), "refused: " + juce::String::formatted ("%.9g", (double) amplitude));
                    expect (p.loadStatus().error.contains ("too loud"), p.loadStatus().error);
                    expect (p.sample() == before, "the previous sample is kept (as for any file that cannot be loaded)");
                    if (p.sample() != before) // 断れなかった: 何が出力されるかを測る (修正の前の記録)
                        for (const auto& path : { paths[0], paths[2], paths[4] })
                            logLine ("file, NOT refused", amplitude, path, false, 6.0f, measure (play (p, path, false, 6.0f)));
                }
        }

        beginTest ("Samples above the limit in a saved state: silent with an error, the old sample does not play; a good state recovers");
        for (const auto& path : paths)
        {
            const auto good = writeAudio ("level-good.wav", false, 2, path.rate, path.frames, 32, square (0.5f, path.half));
            Processor source;
            expect (load (source, good));
            setParameter (source, ids::length, 0.0f);
            setParameter (source, ids::mode, path.mode);
            juce::MemoryBlock goodState;
            source.getStateInformation (goodState);
            expect (withSample (goodState, readBytes (good)) == goodState, "the edited state has the form that the plug-in writes");

            for (const float amplitude : { std::nextafter (limit, largest), 1000.0f, 32768.0f, 1.0e38f, largest })
            {
                const auto bad = writeAudio ("level-bad.wav", false, 2, path.rate, path.frames, 32, square (amplitude, path.half));
                const auto badState = withSample (goodState, readBytes (bad));
                for (const bool reverse : { false, true })
                    for (const float gain : { 0.0f, 6.0f })
                    {
                        Processor p;
                        expect (load (p, good)); // 前のサンプル
                        const auto error = p.restoreState (badState.getData(), badState.getSize());
                        expect (error.contains ("too loud"), "error: " + error);
                        expectEquals (p.loadStatus().error, error);
                        expect (p.sample() == nullptr, "no sample");
                        const auto m = measure (play (p, path, reverse, gain));
                        logLine ("state", amplitude, path, reverse, gain, m);
                        expectEquals (m.nonFinite, 0);
                        expectEquals (m.peak, 0.0, "silent");
                        const auto again2 = stateOf (p); // 処理の後に保存しても、原本は同じ
                        expectEquals (juce::String (fxfit::sha256Of (sampleOf (again2))), juce::String (fxfit::sha256Of (readBytes (bad))));

                        if (reverse || gain > 0.0f) continue;
                        expectEquals (p.restoreState (goodState.getData(), goodState.getSize()), juce::String());
                        const auto again = measure (play (p, path, false, 0.0f));
                        expect (again.peak > 0.1 && again.peak < 2.0 && again.nonFinite == 0, "a good state plays again");
                    }
            }
        }

        beginTest ("Replacing a sounding sample with a refused state: the old sound ends with its short fade, then silence");
        {
            const auto good = writeAudio ("level-good.wav", false, 2, 48000.0, 24000, 32, square (0.5f));
            const auto bad = writeAudio ("level-bad.wav", false, 2, 48000.0, 24000, 32, square (1.0e38f));
            Processor p;
            expect (load (p, good));
            setParameter (p, ids::length, 0.0f);
            juce::MemoryBlock state;
            p.getStateInformation (state);
            const auto badState = withSample (state, readBytes (bad));
            TestPlayHead head;
            Script s;
            s.total = 24576;
            s.before = [&] (int at, int, TestPlayHead&) { if (at == 8192) p.restoreState (badState.getData(), badState.getSize()); };
            const auto out = render (p, head, s, { noteOn (100), noteOn (12000) });
            const auto m = measure (out);
            expectEquals (m.nonFinite, 0);
            expect (m.peak <= 1.0, "never louder than the old sample");
            expect (lastSound (out) > 8000 && lastSound (out) < 8192 + 480, "ends within 10 ms: " + juce::String (lastSound (out)));
        }

        // ---- 原本の保持 (D-017) ----
        const auto goodFile = writeAudio ("level-good.wav", false, 2, 48000.0, 24000, 32, square (0.5f));
        const auto loudFile = writeAudio ("level-loud.wav", false, 2, 48000.0, 24000, 32, square (32768.0f));
        const auto loudBytes = readBytes (loudFile);
        const auto loudHash = juce::String (fxfit::sha256Of (loudBytes));
        juce::MemoryBlock goodState, loudState; // loudState: 0.1.1 が、START/END とパラメーターを変えて保存した形
        {
            Processor p;
            expect (load (p, goodFile));
            p.setSelection ({ 1200, 20000 });
            setParameter (p, ids::length, 3.0f);
            setParameter (p, ids::gain, -7.5f);
            setParameter (p, ids::reverse, 1.0f);
            goodState = stateOf (p);
            loudState = withSample (goodState, loudBytes);
        }
        const auto keeps = [&] (Processor& p, const juce::String& what) {
            const auto s = stateOf (p);
            expect (p.loadStatus().withheld, what);
            expectEquals (juce::String (fxfit::sha256Of (sampleOf (s))), loudHash, what);
            expectEquals (infoOf (s)["sha256"].toString(), loudHash, what);
            expect (p.sample() == nullptr, what);
        };

        beginTest ("A refused sample of a saved state is written back unchanged, also without an editor and over several save/open cycles");
        {
            auto state = loudState;
            for (int cycle = 0; cycle < 3; ++cycle)
            {
                Processor p;
                expect (load (p, goodFile)); // 別のサンプルが入っていたインスタンス
                const auto error = p.restoreState (state.getData(), state.getSize());
                expect (error.contains ("too loud") && error.contains ("It is kept in the project."), error);
                keeps (p, "cycle " + juce::String (cycle));
                expect (p.loadStatus().fileName.isEmpty());
                state = stateOf (p);
                expect (state == loudState, "byte for byte the state that was opened (file name, START/END, parameters, audio)");
            }
            logMessage ("kept original: sha256 " + loudHash + ", " + juce::String ((juce::int64) loudBytes.size()) + " bytes, identical after 3 cycles");
        }

        beginTest ("Edited parameters are saved with the kept sample; they are not rolled back");
        {
            Processor p;
            p.restoreState (loudState.getData(), loudState.getSize());
            setParameter (p, ids::gain, 3.0f);
            setParameter (p, ids::mode, 0.0f);
            setParameter (p, ids::length, 5.0f);
            const auto saved = stateOf (p);
            keeps (p, "after editing");
            Processor q;
            q.restoreState (saved.getData(), saved.getSize());
            expectWithinAbsoluteError (parameterValue (q, ids::gain), 3.0f, 0.01f);
            expectEquals (parameterValue (q, ids::mode), 0.0f);
            expectEquals (parameterValue (q, ids::length), 5.0f);
            expectEquals (parameterValue (q, ids::reverse), 1.0f);
            expectEquals ((int) infoOf (stateOf (q))["start"], 1200);
            expectEquals ((int) infoOf (stateOf (q))["end"], 20000);
            keeps (q, "reopened");
        }

        beginTest ("Clear, a successful load and another state replace the kept sample; a failed load and an empty state do not");
        {
            Processor p;
            p.restoreState (loudState.getData(), loudState.getSize());
            // 失敗: 大きすぎるファイル、ファイルでないもの、複数のファイルのドロップ。どれも原本を失わない
            expect (! load (p, writeAudio ("level-other.wav", false, 1, 48000.0, 500, 32, square (1000.0f))));
            expect (p.loadStatus().error.contains ("still kept"), p.loadStatus().error);
            keeps (p, "another too loud file");
            const auto text = scratch().getChildFile ("not-audio.wav");
            text.replaceWithText ("text");
            expect (! load (p, text));
            keeps (p, "not an audio file");
            p.reportError ("Drop one file at a time.");
            keeps (p, "an error message");
            p.restoreState (nullptr, 0);
            keeps (p, "an empty state");
            // 読み込みの成功: 新しい素材に置き換わる
            expect (load (p, goodFile));
            expect (! p.loadStatus().withheld && p.sample() != nullptr);
            expect (sampleOf (stateOf (p)) == readBytes (goodFile));
            // 普通の素材を使っているときの、ファイルの読み込みの失敗では、その素材のまま (断ったファイルは持たない)
            expect (! load (p, loudFile));
            expect (! p.loadStatus().withheld && p.sample() != nullptr && ! p.loadStatus().error.contains ("kept"));
            expect (sampleOf (stateOf (p)) == readBytes (goodFile));

            p.restoreState (loudState.getData(), loudState.getSize());
            keeps (p, "again");
            p.clearSample();
            expect (! p.loadStatus().withheld && p.loadStatus().error.isEmpty());
            expect (sampleOf (stateOf (p)).empty() && infoOf (stateOf (p)).isVoid(), "Clear removes it from the state");

            p.restoreState (loudState.getData(), loudState.getSize());
            expect (restores (p, goodState));
            expect (! p.loadStatus().withheld && stateOf (p) == goodState, "a good state replaces it");

            // サンプルのない状態
            p.restoreState (loudState.getData(), loudState.getSize());
            Processor empty;
            expect (restores (p, stateOf (empty)));
            expect (! p.loadStatus().withheld && sampleOf (stateOf (p)).empty());

            // 読み込み中に復元したら、復元が勝つ
            p.loadSample (goodFile);
            p.restoreState (loudState.getData(), loudState.getSize());
            expect (p.waitForLoads (20000));
            keeps (p, "a restore wins over a pending load");
        }

        beginTest ("A damaged state is not kept, also when its sample is too loud");
        {
            auto flipped = loudState;
            static_cast<char*> (flipped.getData())[flipped.getSize() - 5] ^= 1; // 音声の中の 1 ビット
            auto shortened = loudState;
            shortened.setSize (loudState.getSize() - 16);
            const std::pair<const char*, juce::MemoryBlock> damaged[] {
                { "checksum", flipped }, { "length", shortened }, { "frames", withInfo (loudState, "frames", 23999) },
                { "channels", withInfo (loudState, "channels", 1) }, { "sample rate", withInfo (loudState, "sampleRate", 44100.0) },
                { "range", withInfo (loudState, "end", 24001) }, { "missing file name", withInfo (loudState, "fileName", juce::var()) } };
            for (const auto& [what, state] : damaged)
            {
                Processor p;
                p.restoreState (loudState.getData(), loudState.getSize()); // 前の原本も残さない
                expect (! restores (p, state), what);
                expect (! p.loadStatus().withheld && p.sample() == nullptr, what);
                expect (sampleOf (stateOf (p)).empty(), what);
                expect (! p.loadStatus().error.contains ("kept"), p.loadStatus().error);
            }
        }

        beginTest ("Saving on another thread while states are restored and cleared: always a whole state (never a mixture)");
        {
            Processor p;
            p.restoreState (loudState.getData(), loudState.getSize());
            std::atomic<bool> stop { false };
            std::atomic<int> wrong { 0 }, saves { 0 };
            std::thread saver ([&] {
                while (! stop)
                {
                    const auto s = stateOf (p);
                    const auto info = infoOf (s);
                    const auto bytes = sampleOf (s);
                    if (bytes.empty() != info.isVoid() || (! bytes.empty() && info["sha256"].toString().toStdString() != fxfit::sha256Of (bytes)))
                        ++wrong;
                    ++saves;
                }
            });
            for (int i = 0; i < 60; ++i)
            {
                p.restoreState (loudState.getData(), loudState.getSize());
                if (i % 3 == 0) p.clearSample();
                p.restoreState (goodState.getData(), goodState.getSize());
            }
            stop = true;
            saver.join();
            expectEquals (wrong.load(), 0);
            expect (saves > 5, juce::String (saves.load()));
        }

        beginTest ("Editor: the reason is shown, Clear can remove the kept sample");
        {
            Processor p;
            p.restoreState (loudState.getData(), loudState.getSize());
            std::unique_ptr<juce::AudioProcessorEditor> created (p.createEditor());
            auto* editor = dynamic_cast<fxfit::Editor*> (created.get());
            expect (editor != nullptr);
            if (editor != nullptr)
            {
                expect (editor->statusTextForTests().contains ("too loud"), editor->statusTextForTests());
                expect (editor->clearForTests().isEnabled());
                expect (! editor->previewForTests().isEnabled());
                if (const auto folder = juce::SystemStats::getEnvironmentVariable ("FXFIT_SNAPSHOT_DIR", {}); folder.isNotEmpty())
                {
                    juce::PNGImageFormat png;
                    const auto target = juce::File (folder).getChildFile ("kept-sample.png");
                    target.deleteFile();
                    juce::FileOutputStream stream (target);
                    png.writeImageToStream (editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f), stream);
                }
            }
        }

        beginTest ("The loudest accepted sample, +6 dB, retriggered quickly (two voices overlap): still below the output ceiling");
        for (const auto& path : paths)
        {
            Processor p;
            expect (load (p, writeAudio ("level-retrigger.wav", false, 1, path.rate, path.frames, 32, square (limit, path.half))));
            expect (play (p, path, false, 6.0f).getNumSamples() > 0);
            double peak = 0.0;
            for (const int gap : { 1, 20, 60, 97, 1003, 4007, 9001, 9005 })
            {
                TestPlayHead head;
                Script s;
                s.total = 12000;
                const auto m = measure (render (p, head, s, { noteOn (100), noteOn (100 + gap, 62), noteOn (100 + 2 * gap, 64) }));
                peak = std::max (peak, m.peak);
                expectEquals (m.nonFinite, 0);
            }
            logMessage ("retrigger: " + juce::String (path.name) + " | peak " + juce::String (peak));
            expect (peak > limit && peak <= fxfit::PlaybackEngine::maxOutput, juce::String (peak));
            expectEquals ((int) p.engineStatus().abnormalOutputs.load(), 0, path.name);
        }

        beginTest ("The engine never outputs an abnormal value: both channels stop from that very sample, for any block size; the next note plays");
        {
            const auto make = [] (const Generator& gen, std::uint64_t serial) {
                auto d = std::make_shared<fxfit::SampleData>();
                d->frames = 24000;
                d->sampleRate = 48000.0;
                d->serial = serial;
                d->channels.assign (2, std::vector<float> (24000));
                for (int c = 0; c < 2; ++c)
                    for (int f = 0; f < 24000; ++f)
                        d->channels[(std::size_t) c][(std::size_t) f] = gen (c, f);
                return d;
            };
            const auto plain = make ([] (int c, std::int64_t f) { return (c == 0 ? 0.5f : -0.25f) * (1.0f + 0.1f * (float) (f % 7)); }, 1);
            const std::vector<std::vector<int>> splits { { 9000, 21000 }, { 512 }, { 1 }, { 37, 480, 5 } };
            const auto clean = runEngine ({ 30000 }, 30000, { { 100, plain.get() }, { 9000, plain.get() } }, 1.0f);
            expectEquals ((int) clean.abnormal, 0);
            const float inf = std::numeric_limits<float>::infinity();
            const float ceiling = fxfit::PlaybackEngine::maxOutput;

            for (const float bad : { std::nextafter (ceiling, inf), -std::nextafter (ceiling, inf), 1.0e30f, inf, -inf, std::numeric_limits<float>::quiet_NaN() })
                for (const int channel : { 0, 1 })
                    for (const int frame : { 0, 4000 }) // 最初のサンプルと途中 (等速なので、補間は元の値そのまま)
                    {
                        // 最初のサンプルは始まりのフェードで小さくなるので、そこでは有限でない値と極端な値だけが異常になる
                        if (frame == 0 && std::isfinite (bad) && std::abs (bad) < 1.0e6f) continue;
                        auto broken = std::make_shared<fxfit::SampleData> (*plain);
                        broken->serial = 2;
                        broken->channels[(std::size_t) channel][(std::size_t) frame] = bad;
                        for (const auto& blocks : splits)
                        {
                            const auto r = runEngine (blocks, 30000, { { 100, broken.get() }, { 9000, plain.get() } }, 1.0f);
                            bool before = true, silent = true, after = true;
                            const int at = 100 + frame;
                            // 有限でない値は、補間の掛け算 (inf × 0 = NaN) で前の数サンプルにも及び、その分だけ早く止まる
                            const int untouched = std::isfinite (bad) ? at : at - 3;
                            for (int c = 0; c < 2; ++c)
                                for (int i = 0; i < 30000; ++i)
                                {
                                    const float v = r.out.getSample (c, i);
                                    if (i < untouched) before = before && juce::exactlyEqual (v, clean.out.getSample (c, i));
                                    else if (i >= at && i < 9000) silent = silent && juce::exactlyEqual (v, 0.0f);
                                    else if (i >= 9000 + 96) after = after && std::abs (v - clean.out.getSample (c, i)) < 1.0e-6f; // 前の音のフェードの後
                                }
                            const auto what = "value " + juce::String (bad) + ", channel " + juce::String (channel) + ", frame " + juce::String (frame)
                                            + ", block " + juce::String (blocks.front());
                            expect (before, "unchanged before: " + what);
                            expect (silent, "silent from that sample: " + what);
                            expect (after, "the next note plays: " + what);
                            expectEquals ((int) r.abnormal, 1, what);
                            expectEquals (measure (r.out).nonFinite, 0, what);
                            expectEquals (r.allocations, 0, what);
                        }
                    }

            // ちょうど上限の値は通る。Gain の後の値で判定する
            auto edge = std::make_shared<fxfit::SampleData> (*plain);
            edge->channels[0][4000] = ceiling;
            expectEquals ((int) runEngine ({ 512 }, 30000, { { 100, edge.get() } }, 1.0f).abnormal, 0);
            expectEquals ((int) runEngine ({ 512 }, 30000, { { 100, edge.get() } }, 1.01f).abnormal, 1);
            edge->channels[0][4000] = 2.0f * ceiling;
            expectEquals ((int) runEngine ({ 512 }, 30000, { { 100, edge.get() } }, 0.5f).abnormal, 0);
        }
        removeScratch();
    }
};

SampleLevelTests sampleLevelTests;
} // namespace
