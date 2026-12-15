// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit の P4 のテスト (公開前の残課題。利用者の P4 の指示 §1):
//   - Detect Peak と終点のフェード: Original・Repitch (縮める・伸ばす)・Stretch・Reverse・高いサンプルレートの素材で、検出したピークが
//     終点のフェードで弱まらない (測定値をログに出す)
//   - 選択範囲とサンプルの対応: 番号の下位 12 ビットが同じサンプルを入れ替え続けても、別のサンプルの範囲を使わない
//   - 複数のインスタンスで Stretch を同時に: 依頼・処理・再生が互いに影響しない (1 つだけのときと同じ音)
//   - 補間の表は、プロセッサーの構築の前にできている (オーディオスレッドで初めて作られない)
// ほかの検証 (サニタイザーで見る競合など) は P2・P3 のテストのまま。重ねない。
#include "TestSupport.h"
#include "engine/Detection.h"
#include "engine/Interpolation.h"
#include "engine/SampleHandoff.h"

namespace
{
using namespace cheebow::audio::test;
using namespace fxfit_test;
using fxfit::Processor;
using fxfit::Selection;
namespace ids = fxfit::ids;

constexpr float kOriginal = 2.0f, kStretch = 0.0f, kRepitch = 1.0f;

/** なだらかなピーク (ガウス形、幅 sigma 秒) が 1 つだけの素材。帯域を制限した読み出しでも高さがほとんど変わらない。 */
Generator bump (double peakSeconds, double rate, double sigmaSeconds = 0.0005)
{
    return [=] (int, std::int64_t f) {
        const double t = (static_cast<double> (f) / rate - peakSeconds) / sigmaSeconds;
        return static_cast<float> (std::exp (-0.5 * t * t));
    };
}

float maxAbs (const juce::AudioBuffer<float>& b)
{
    float m = 0.0f;
    for (int c = 0; c < b.getNumChannels(); ++c)
        m = std::max (m, b.getMagnitude (c, 0, b.getNumSamples()));
    return m;
}

struct P4Tests final : juce::UnitTest
{
    P4Tests() : juce::UnitTest ("FXfit P4", "fxfit") {}

    /** Length 1/4 Bar (120 BPM: 0.5 秒 = 24000 出力サンプル、48 kHz) で 1 回鳴らす。 */
    juce::AudioBuffer<float> playQuarter (Processor& p, double hostRate = 48000.0)
    {
        TestPlayHead head;
        Script s;
        s.sampleRate = hostRate;
        s.total = static_cast<int> (hostRate * 0.6);
        return render (p, head, s, { noteOn (0) });
    }

    void runTest() override
    {
        beginTest ("Detect Peak and the end fade: the detected peak keeps its level in every mode, with Reverse and other sample rates");
        {
            struct Case
            {
                const char* name;
                float mode;
                double sourceRate;
                double regionSeconds; // 範囲の長さ (1/4 Bar = 0.5 秒に収める: Repitch・Stretch の倍率が決まる)
                bool reverse;
            };
            const Case cases[] {
                { "Original 48k", kOriginal, 48000.0, 0.3, false },
                { "Original 96k source", kOriginal, 96000.0, 0.3, false },
                { "Original 44.1k source", kOriginal, 44100.0, 0.3, false },
                { "Original reverse", kOriginal, 48000.0, 0.3, true },
                { "Repitch x0.5 speed (stretch)", kRepitch, 48000.0, 0.25, false },
                { "Repitch x1", kRepitch, 48000.0, 0.5, false },
                { "Repitch x2 speed", kRepitch, 48000.0, 1.0, false },
                { "Repitch x4 speed", kRepitch, 48000.0, 2.0, false },
                { "Repitch x2 speed reverse", kRepitch, 48000.0, 1.0, true },
                { "Repitch x2 speed 96k source", kRepitch, 96000.0, 1.0, false },
                { "Stretch x2 shorter", kStretch, 48000.0, 1.0, false },
                { "Stretch x4 shorter", kStretch, 48000.0, 2.0, false },
                { "Stretch x2 longer", kStretch, 48000.0, 0.25, false },
                { "Stretch x2 shorter reverse", kStretch, 48000.0, 1.0, true },
            };
            for (const auto& c : cases)
            {
                // ピークは 2.5 秒の位置 (Reverse では 0.5 秒)。範囲は、動かさない側の印から regionSeconds
                const double total = 3.0, peakAt = c.reverse ? 0.5 : 2.5;
                const auto file = writeAudio (juce::String ("bump") + juce::String (juce::roundToInt (c.sourceRate)) + (c.reverse ? "r" : "") + ".wav",
                                              false, 1, c.sourceRate, static_cast<std::int64_t> (total * c.sourceRate), 32, bump (peakAt, c.sourceRate));
                Processor p;
                setParameter (p, ids::mode, c.mode);
                setParameter (p, ids::length, 0.0f); // 1/4 Bar
                setParameter (p, ids::reverse, c.reverse ? 1.0f : 0.0f);
                expect (load (p, file));
                const auto frames = p.sample()->frames;
                const auto region = static_cast<std::int64_t> (c.regionSeconds * c.sourceRate);
                // 動かさない側の印を置いてから、Detect Peak で終わりの印を動かす (利用者の操作と同じ)
                if (c.reverse) p.setSelection ({ 0, std::min (frames, static_cast<std::int64_t> (peakAt * c.sourceRate) + region) });
                else p.setSelection ({ static_cast<std::int64_t> (peakAt * c.sourceRate) - region + 100, frames });
                p.detect (Processor::Detect::peak);
                expect (p.waitForLoads (20000));
                const auto sel = p.selection();
                const auto peakFrame = static_cast<std::int64_t> (std::llround (peakAt * c.sourceRate));
                expect (sel.start <= peakFrame && peakFrame < sel.end, juce::String (c.name) + ": the peak is in the range");

                // 基準: Original・Repitch は元の素材のピーク (1.0)。Stretch は、処理済みデータのうち終わりのフェードがかからない部分の最大
                // (Rubber Band はピークの時刻を数 ms ずらすので、元の位置は保たれない。ずれはログに出す)
                float reference = 1.0f;
                if (c.mode < 0.5f) // Stretch
                {
                    expect (p.waitForStretch (60000));
                    const auto st = p.stretchedSample();
                    reference = 0.0f;
                    std::int64_t at = -1;
                    const auto fadeFrames = static_cast<std::int64_t> (std::ceil (0.001 * 48000.0)); // 終わりのフェードは長くても 1 ms
                    if (st != nullptr)
                    {
                        for (std::int64_t i = 0; i < st->frames - fadeFrames; ++i)
                            if (std::abs (st->channel (0)[i]) > reference)
                            {
                                reference = std::abs (st->channel (0)[i]);
                                at = i;
                            }
                        float overall = 0.0f;
                        std::int64_t overallAt = -1;
                        for (std::int64_t i = 0; i < st->frames; ++i)
                            if (std::abs (st->channel (0)[i]) > overall) { overall = std::abs (st->channel (0)[i]); overallAt = i; }
                        const double expectedBeforeEnd = (c.reverse ? 0.001 * c.sourceRate : static_cast<double> (sel.end - peakFrame))
                                                       * static_cast<double> (st->frames) / static_cast<double> (sel.length());
                        logMessage (juce::String (c.name) + ": Rubber Band puts the peak " + juce::String (st->frames - overallAt)
                                    + " frames before the end (the source position scales to " + juce::String (expectedBeforeEnd, 1)
                                    + "); its level there " + juce::String (overall, 4) + ", outside the last 1 ms " + juce::String (reference, 4)
                                    + " (at " + juce::String (at) + ")");
                    }
                }
                const auto out = playQuarter (p);
                const float level = maxAbs (out);
                const float ratio = reference > 0.0f ? level / reference : 0.0f;
                logMessage ("peak vs end fade: " + juce::String (c.name) + ": output peak " + juce::String (level, 4) + " / reference "
                            + juce::String (reference, 4) + " = " + juce::String (ratio, 4));
                expect (ratio > 0.97f, juce::String (c.name) + ": the peak is not weakened by the end fade (" + juce::String (ratio, 4) + ")");
                expect (lastSound (out) == 23999, juce::String (c.name) + ": the end stays exact");
            }
        }

        beginTest ("Selection and sample stay paired when the low 12 bits of the serial repeat (serials 1 and 4097, 8193, ...)");
        {
            fxfit::SampleHandoff handoff;
            const auto make = [] (std::uint64_t serial, std::int64_t frames) {
                auto d = std::make_shared<fxfit::SampleData>();
                d->frames = frames;
                d->sampleRate = 48000.0;
                d->serial = serial;
                d->channels.assign (1, std::vector<float> (static_cast<std::size_t> (frames)));
                return std::shared_ptr<const fxfit::SampleData> (d);
            };
            // 番号の下位 12 ビットが同じ 2 つ。範囲は、サンプルごとに決まった値 (長さで見分ける)
            const auto a = make (1, 10000), b = make (1 + 4096, 20000);
            const auto selectionFor = [] (const fxfit::SampleData* d) {
                return d->frames == 10000 ? Selection { 100, 200 } : Selection { 5000, 15000 };
            };
            std::atomic<bool> running { true };
            std::atomic<long long> wrong { 0 }, views { 0 };
            std::thread audio ([&] {
                while (running.load())
                {
                    const auto view = handoff.beginBlock();
                    if (view.sample != nullptr)
                    {
                        views.fetch_add (1);
                        if (! (view.selection == selectionFor (view.sample)))
                            wrong.fetch_add (1);
                    }
                    handoff.endBlock (view.sample, nullptr);
                }
            });
            for (int i = 0; i < 200000; ++i)
            {
                const auto& s = (i & 1) != 0 ? b : a;
                handoff.publish (s, selectionFor (s.get()));
                if ((i & 63) == 0) handoff.collect();
            }
            running = false;
            audio.join();
            handoff.audioIdle();
            logMessage ("serial wrap: " + juce::String (views.load()) + " blocks read while swapping, " + juce::String (wrong.load())
                        + " with a selection of the other sample, " + juce::String ((juce::int64) handoff.contention()) + " fell back");
            expectEquals ((int) wrong.load(), 0);
            expect (views.load() > 0);
        }

        beginTest ("Several instances stretch at the same time: each sounds the same as one instance alone");
        {
            const auto file = writeAudio ("chord.wav", false, 2, 48000.0, 96000, 24, [] (int c, std::int64_t f) {
                const double t = static_cast<double> (f) / 48000.0;
                return static_cast<float> (0.3 * std::sin (2.0 * juce::MathConstants<double>::pi * (c == 0 ? 330.0 : 440.0) * t)
                                           * std::exp (-t));
            });
            const auto configure = [&] (Processor& p, int i) {
                setParameter (p, ids::mode, kStretch);
                setParameter (p, ids::length, static_cast<float> (1 + i % 3));
                setParameter (p, ids::pitch, static_cast<float> (i * 2 - 3));
                setParameter (p, ids::reverse, (i & 1) != 0 ? 1.0f : 0.0f);
            };
            constexpr int count = 4;
            constexpr int total = 48000 * 5;
            std::vector<juce::AudioBuffer<float>> alone;
            for (int i = 0; i < count; ++i) // 1 つずつ (基準)
            {
                Processor p;
                configure (p, i);
                expect (load (p, file));
                expect (p.waitForStretch (60000));
                TestPlayHead head;
                Script s;
                s.total = total;
                alone.push_back (render (p, head, s, { noteOn (100) }));
                expect (lastSound (alone.back()) > 0);
            }
            // 同時に: 4 つが同時に依頼し (ワーカーが 4 本同時に処理)、それぞれのオーディオのスレッドが同時に鳴らす
            std::vector<std::unique_ptr<Processor>> ps;
            for (int i = 0; i < count; ++i)
            {
                ps.push_back (std::make_unique<Processor>());
                configure (*ps.back(), i);
                ps.back()->loadSample (file);
            }
            std::vector<std::thread> threads;
            std::vector<juce::AudioBuffer<float>> together (count);
            std::atomic<int> ready { 0 };
            for (int i = 0; i < count; ++i)
                threads.emplace_back ([&, i] {
                    auto& p = *ps[static_cast<std::size_t> (i)];
                    p.waitForLoads (20000);
                    ready.fetch_add (1);
                    while (ready.load() < count) std::this_thread::yield();
                    p.waitForStretch (60000); // 4 つのワーカーが同時に処理する
                    TestPlayHead head;
                    Script s;
                    s.total = total;
                    together[static_cast<std::size_t> (i)] = render (p, head, s, { noteOn (100) });
                });
            for (auto& t : threads) t.join();
            for (int i = 0; i < count; ++i)
            {
                const auto diff = firstDifference (alone[static_cast<std::size_t> (i)].getReadPointer (0),
                                                   together[static_cast<std::size_t> (i)].getReadPointer (0), total);
                expectEquals (diff, -1ll, "instance " + juce::String (i) + " sounds the same as alone");
            }
        }

        beginTest ("The interpolation table is built before any processor exists (never first on the audio thread)");
        {
            // このテストの前に、どの Processor の processBlock もこの表を作っていないとは言えないので、作り方 (名前空間の静的な初期化と
            // 構築のときの確認) を確かめる: 表は中心が 1 で、構築の後に変わらない
            expect (fxfit::interp::tablesReady());
            const auto before = fxfit::interp::sincTable.values;
            Processor p;
            expect (fxfit::interp::sincTable.values == before);
        }

        removeScratch();
    }
};

P4Tests p4Tests;
} // namespace
