// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit の P3 のテスト (JUCE UnitTest。CTest の fxfit_tests。利用者の P3 の指示 §10):
//   - 評価 (数値をログに出す。docs/DECISIONS.md D-005 の測定値の根拠): Stretch の時間・出力の長さ・ピッチの維持・移調・Reverse・ステレオ・短い素材・
//     極端な倍率・メモリー、Repitch の折り返し (Hermite と sinc)、終点のフェードとピーク
//   - Original: 短い・長い・同じ長さ、鳴り始めと終点、Reverse、ブロックの中の位置、待機中のノートオフ・再トリガー・停止・シーク・ループ、
//     待機中と鳴った後のテンポの変化、サンプルレートの違い、状態、タイムラインと出力の一致
//   - Detect Onset・Detect Peak: 無音・Riser・クリック・雑音・モノラル/ステレオ・Reverse・無音のファイル・短い素材・交差の防止・ピークの包含
//   - Stretch: 終点・Pitch・Reverse・準備中・暫定・合わないデータ・テンポの変化・オフライン・状態の後・古い依頼・番号
//   - 安全: オーディオスレッドの確保なし (全モード)、依頼と再生の同時実行 (ThreadSanitizer・AddressSanitizer のビルドでも実行)
//   - 画面: 印の行、Detect、Mode の並び、Pitch、タイムライン、Preview/Stop、大きさ、つかめる幅、画像 (FXFIT_SNAPSHOT_DIR)
// FXFIT_WRITE_FIXTURES=<フォルダー>: PluginLab の P3 の fixture の素の状態 (p3-*.fxfitstate) も書く。
#include "TestSupport.h"
#include "engine/Detection.h"
#include "engine/Interpolation.h"
#include "ui/PluginEditor.h"

#include <sys/resource.h>

namespace
{
using namespace cheebow::audio::test;
using namespace fxfit_test;
using fxfit::PlayMode;
using fxfit::Processor;
using fxfit::Selection;
namespace ids = fxfit::ids;
namespace detect = fxfit::detect;

constexpr float kOriginal = 2.0f, kStretch = 0.0f, kRepitch = 1.0f;

void setMode (Processor& p, float mode) { setParameter (p, ids::mode, mode); }

/** 素の SampleData (検出・伸縮の試験用)。 */
std::shared_ptr<fxfit::SampleData> makeSample (int channels, std::int64_t frames, double rate, const Generator& gen)
{
    auto d = std::make_shared<fxfit::SampleData>();
    d->frames = frames;
    d->sampleRate = rate;
    d->serial = 1;
    d->channels.assign (static_cast<std::size_t> (channels), std::vector<float> (static_cast<std::size_t> (frames)));
    for (int c = 0; c < channels; ++c)
        for (std::int64_t f = 0; f < frames; ++f)
            d->channels[static_cast<std::size_t> (c)][static_cast<std::size_t> (f)] = gen (c, f);
    return d;
}

Generator sine (double hz, double rate, float amplitude = 0.5f)
{
    return [=] (int, std::int64_t f) {
        return amplitude * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * hz * static_cast<double> (f) / rate));
    };
}

/** 上向きの零交差から求めた周波数 (区間 [from, to))。 */
double frequencyOf (const float* x, int from, int to, double rate)
{
    int first = -1, last = -1, crossings = 0;
    for (int i = from + 1; i < to; ++i)
        if (x[i - 1] <= 0.0f && x[i] > 0.0f)
        {
            if (first < 0) first = i;
            last = i;
            ++crossings;
        }
    return crossings > 1 ? (crossings - 1) * rate / (last - first) : 0.0;
}

double rmsOf (const float* x, int from, int to)
{
    double s = 0.0;
    for (int i = from; i < to; ++i) s += static_cast<double> (x[i]) * x[i];
    return to > from ? std::sqrt (s / (to - from)) : 0.0;
}

double maxRssMiB()
{
    rusage u {};
    getrusage (RUSAGE_SELF, &u);
    return static_cast<double> (u.ru_maxrss) / (1024.0 * 1024.0); // macOS: バイト
}

struct P3Tests final : juce::UnitTest
{
    P3Tests() : juce::UnitTest ("FXfit P3", "fxfit") {}

    void snapshot (fxfit::Editor& editor, const juce::String& name)
    {
        const auto dir = juce::SystemStats::getEnvironmentVariable ("FXFIT_SNAPSHOT_DIR", {});
        if (dir.isEmpty())
            return;
        juce::FileOutputStream stream (juce::File (dir).getChildFile (name));
        if (stream.openedOk())
        {
            stream.setPosition (0);
            stream.truncate();
            juce::PNGImageFormat().writeImageToStream (editor.createComponentSnapshot (editor.getLocalBounds(), false, 1.0f), stream);
        }
    }

    /** 1 小節 (120 BPM、4/4、48 kHz = 96000 サンプル) の枠で、note にノートオンして total サンプル描く。 */
    juce::AudioBuffer<float> play (Processor& p, int note, int total, std::vector<int> blocks = { 512 }, double rate = 48000.0,
                                   std::function<void (int, int, TestPlayHead&)> before = {}, std::vector<Midi> extra = {})
    {
        TestPlayHead head;
        Script s;
        s.total = total;
        s.blocks = std::move (blocks);
        s.sampleRate = rate;
        s.before = std::move (before);
        std::vector<Midi> midi { noteOn (note) };
        for (auto& m : extra) midi.push_back (m);
        std::stable_sort (midi.begin(), midi.end(), [] (const Midi& a, const Midi& b) { return a.at < b.at; });
        return render (p, head, s, midi);
    }

    void runTest() override
    {
        const auto rampShort = writeAudio ("ramp1s.wav", false, 1, 48000.0, 48000, 32, ramp (48000));
        const auto rampEqual = writeAudio ("ramp2s.wav", false, 1, 48000.0, 96000, 32, ramp (96000));
        const auto rampLong = writeAudio ("ramp3s.wav", false, 1, 48000.0, 144000, 32, ramp (144000));
        const auto ramp441 = writeAudio ("ramp441.wav", false, 1, 44100.0, 44100, 32, ramp (44100));
        const auto ramp96 = writeAudio ("ramp96.wav", false, 1, 96000.0, 96000, 32, ramp (96000));
        const auto sineStereo = writeAudio ("sine2s.wav", false, 2, 48000.0, 96000, 24, [] (int c, std::int64_t f) {
            return (c == 0 ? 0.5f : 0.25f) * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * static_cast<double> (f) / 48000.0));
        });
        const double pi = juce::MathConstants<double>::pi;

        // =========================================================================================================
        beginTest ("Original: shorter than Length: waits, then plays at the original speed; the sound ends exactly at the end");
        {
            Processor p;
            setMode (p, kOriginal);
            expect (load (p, rampShort));
            const auto out = play (p, 100, 110000);
            const int expectedFirst = 100 + 96000 - 48000, expectedLast = 100 + 96000 - 1;
            expectEquals (firstSound (out), expectedFirst);
            expectEquals (lastSound (out), expectedLast);
            const auto r = ramp (48000);
            float worst = 0.0f;
            for (int k = 48; k < 48000 - 48; ++k)
                worst = std::max (worst, std::abs (out.getSample (0, expectedFirst + k) - r (0, k)));
            expect (worst <= 1.0e-6f, "the original audio, unchanged: " + juce::String (worst));
            expect (p.lastVoiceRecord().soundStartSample == expectedFirst);
            logMessage ("original: wait 48000 samples, first sound " + juce::String (firstSound (out)) + ", last " + juce::String (lastSound (out)));
        }

        beginTest ("Original: longer than Length: the start (in playback order) is cut, START/END are not changed; equal: plays from the note");
        {
            Processor p;
            setMode (p, kOriginal);
            expect (load (p, rampLong));
            const auto out = play (p, 100, 110000);
            expectEquals (firstSound (out), 100);
            expectEquals (lastSound (out), 100 + 95999);
            const auto r = ramp (144000);
            expectWithinAbsoluteError (out.getSample (0, 100 + 1000), r (0, 48000 + 1000), 1.0e-6f); // 最初の 1 秒を切り詰めた
            expectWithinAbsoluteError (out.getSample (0, 100 + 95999 - 100), r (0, 143999 - 100), 1.0e-6f);
            expect (p.selection() == Selection { 0, 144000 });

            Processor q;
            setMode (q, kOriginal);
            expect (load (q, rampEqual));
            const auto eq = play (q, 100, 110000);
            expectEquals (firstSound (eq), 100);
            expectEquals (lastSound (eq), 100 + 95999);
            expectWithinAbsoluteError (eq.getSample (0, 100 + 500), ramp (96000) (0, 500), 1.0e-6f);
        }

        beginTest ("Original: Fade In (D-011): fades in only when the start is cut (x^2 over its share of the sound); 0 % and no cut are unchanged");
        {
            const auto render = [&] (const juce::File& file, float fadeIn, bool reverse = false) {
                Processor p;
                setMode (p, kOriginal);
                setParameter (p, ids::fadeIn, fadeIn);
                setParameter (p, ids::reverse, reverse ? 1.0f : 0.0f);
                expect (load (p, file));
                return play (p, 100, 110000);
            };
            const auto cut = render (rampLong, 0.0f), faded = render (rampLong, 50.0f);
            const auto r = ramp (144000);
            // 鳴る長さ 96000 の 50 % = 48000 サンプルで、(age + 1) / 48000 の 2 乗。始まりと終わりは同じ位置
            expectEquals (firstSound (faded), 100);
            expectEquals (lastSound (faded), 100 + 95999);
            for (const int age : { 2000, 11999, 23999, 47998 })
            {
                const double x = (age + 1) / 48000.0;
                expectWithinAbsoluteError (faded.getSample (0, 100 + age), (float) (r (0, 48000 + age) * x * x), 1.0e-5f,
                                           "the curve at " + juce::String (age));
            }
            expect (faded.getSample (0, 100 + 1000) < 0.01f * cut.getSample (0, 100 + 1000), "quiet at the start, not cut");
            float diff = 0.0f; // フェードの後は、切り詰めと同じ
            for (int n = 100 + 48000; n < 100 + 96000; ++n)
                diff = std::max (diff, std::abs (faded.getSample (0, n) - cut.getSample (0, n)));
            expectEquals (diff, 0.0f);

            // 100 %: 鳴る長さの全体で
            const auto whole = render (rampLong, 100.0f);
            expectWithinAbsoluteError (whole.getSample (0, 100 + 47999), (float) (r (0, 95999) * 0.25), 1.0e-5f);

            // Reverse でも同じ (再生の向きの先頭 = END の側を切り詰めた)
            const auto rev = render (rampLong, 50.0f, true);
            const double xr = 24000.0 / 48000.0;
            expectWithinAbsoluteError (rev.getSample (0, 100 + 23999), (float) (r (0, 95999 - 23999) * xr * xr), 1.0e-5f);

            // 切り詰めない (待つ・ちょうど同じ長さ) なら、Fade In は効かない: ビット単位で同じ
            for (const auto* file : { &rampShort, &rampEqual })
            {
                const auto a = render (*file, 0.0f), b = render (*file, 100.0f);
                float d = 0.0f;
                for (int n = 0; n < a.getNumSamples(); ++n)
                    d = std::max (d, std::abs (a.getSample (0, n) - b.getSample (0, n)));
                expectEquals (d, 0.0f);
            }
        }

        beginTest ("Original: Reverse: the sound ends at START; waiting and cutting work the same way");
        {
            Processor p;
            setMode (p, kOriginal);
            setParameter (p, ids::reverse, 1.0f);
            expect (load (p, rampShort));
            const auto out = play (p, 100, 110000);
            const int last = 100 + 95999;
            expectEquals (lastSound (out), last);
            expectEquals (firstSound (out), 100 + 48000);
            const auto r = ramp (48000);
            expectWithinAbsoluteError (out.getSample (0, last - 1000), r (0, 1000), 1.0e-6f); // 終点の手前は START の側
            expectWithinAbsoluteError (out.getSample (0, 100 + 48000 + 1000), r (0, 47999 - 1000), 1.0e-6f);

            Processor q;
            setMode (q, kOriginal);
            setParameter (q, ids::reverse, 1.0f);
            expect (load (q, rampLong));
            const auto cut = play (q, 100, 110000);
            expectEquals (firstSound (cut), 100);
            expectWithinAbsoluteError (cut.getSample (0, 100 + 1000), ramp (144000) (0, 95999 - 1000), 1.0e-6f); // 逆の先頭 (END の側) を切り詰めた
        }

        beginTest ("Original: note offsets inside blocks, block sizes, other sample rates (44.1k and 96k sources, 44.1k host)");
        {
            Processor p;
            setMode (p, kOriginal);
            expect (load (p, rampShort));
            for (const auto& blocks : std::vector<std::vector<int>> { { 64, 300, 1, 2048, 7 }, { 7, 2048, 1, 300, 64 }, { 1 }, { 4096 } })
            {
                const auto out = play (p, 4801, 110000, blocks);
                expectEquals (firstSound (out), 4801 + 48000);
                expectEquals (lastSound (out), 4801 + 95999);
            }
            Processor q; // 元 44.1 kHz、ホスト 48 kHz: 1 秒 = 48000 出力サンプル
            setMode (q, kOriginal);
            expect (load (q, ramp441));
            auto out = play (q, 100, 110000);
            expectEquals (lastSound (out), 100 + 95999);
            expect (std::abs (firstSound (out) - (100 + 48000)) <= 1, "44.1k source: " + juce::String (firstSound (out)));
            Processor r; // 元 96 kHz (速く読む)、ホスト 48 kHz
            setMode (r, kOriginal);
            expect (load (r, ramp96));
            out = play (r, 100, 110000);
            expectEquals (lastSound (out), 100 + 95999);
            expect (std::abs (firstSound (out) - (100 + 48000)) <= 1, "96k source: " + juce::String (firstSound (out)));
            Processor h; // ホスト 44.1 kHz、元 48 kHz: 1 小節 = 88200、音 = 44100
            setMode (h, kOriginal);
            expect (load (h, rampShort));
            out = play (h, 100, 100000, { 512 }, 44100.0);
            expectEquals (lastSound (out), 100 + 88199);
            expect (std::abs (firstSound (out) - (100 + 44100)) <= 1, "44.1k host: " + juce::String (firstSound (out)));
        }

        beginTest ("Original while waiting: Note Off is ignored; a new note, a stop, a seek and a loop discard the waiting note");
        {
            Processor p;
            setMode (p, kOriginal);
            expect (load (p, rampShort));
            const auto plain = play (p, 100, 110000);
            const auto withOff = play (p, 100, 110000, { 512 }, 48000.0, {}, { noteOff (1000), noteOff (30000) });
            expectEquals (firstDifference (plain.getReadPointer (0), withOff.getReadPointer (0), 110000), -1ll);

            const auto retrig = play (p, 100, 130000, { 512 }, 48000.0, {}, { noteOn (20000) });
            expectEquals (firstSound (retrig), 20000 + 48000);
            expectEquals (lastSound (retrig), 20000 + 95999);

            const auto stopped = play (p, 100, 110000, { 512 }, 48000.0, {}, { { 30000, juce::MidiMessage::allNotesOff (1) } });
            expectEquals (lastSound (stopped), -1);

            for (const double jump : { 8.0, -0.5 }) // シーク (先へ)、ループ (戻る)
            {
                const auto seek = play (p, 100, 110000, { 512 }, 48000.0, [jump] (int start, int, TestPlayHead& h) {
                    if (start == 512 * 40) h.ppq += jump;
                });
                expectEquals (lastSound (seek), -1, "the waiting note is discarded (" + juce::String (jump) + ")");
            }
            expect (! p.engineStatus().waiting.load());
        }

        beginTest ("Original: a tempo change while waiting moves the start (host PPQ); after the start the speed is kept and nothing sounds after the end");
        {
            Processor p;
            setMode (p, kOriginal);
            expect (load (p, rampShort));
            constexpr int change = 512 * 47; // 0.5 秒あたり (待っている間)
            const auto out = play (p, 0, 200000, { 512 }, 48000.0, [] (int start, int, TestPlayHead& h) {
                if (start == change) h.bpm = 60.0;
            });
            const double ppqAtChange = change * 120.0 / (60.0 * 48000.0);
            const auto boundary = change + std::llround ((4.0 - ppqAtChange) * 60.0 / 60.0 * 48000.0);
            expectEquals ((long long) lastSound (out), boundary - 1);
            expect (std::abs ((long long) firstSound (out) - (boundary - 48000)) <= 1, "start moved: " + juce::String (firstSound (out)));

            constexpr int faster = 512 * 120; // 鳴り始め (48000) の後に速くなる: 終点が早まる。元の速さのまま、新しい終点で切る
            const auto cut = play (p, 0, 120000, { 512 }, 48000.0, [] (int start, int, TestPlayHead& h) {
                if (start == faster) h.bpm = 240.0;
            });
            const double ppqF = faster * 120.0 / (60.0 * 48000.0);
            const auto newBoundary = faster + std::llround ((4.0 - ppqF) * 60.0 / 240.0 * 48000.0);
            expect ((long long) lastSound (cut) <= newBoundary - 1, "not after the (new) end: " + juce::String (lastSound (cut)));
            expectWithinAbsoluteError (cut.getSample (0, faster + 100), ramp (48000) (0, faster + 100 - 48000), 1.0e-6f); // 速さは同じ

            const auto before = p.engineStatus().originalEndedEarly.load(); // 鳴った後に遅くなる: 元の速さのまま鳴り終わる
            const auto slow = play (p, 0, 200000, { 512 }, 48000.0, [] (int start, int, TestPlayHead& h) {
                if (start == faster) h.bpm = 60.0;
            });
            expectEquals (lastSound (slow), 48000 + 47999);
            expect (p.engineStatus().originalEndedEarly.load() == before + 1);
        }

        beginTest ("Original: state save/restore keeps the mode; the timeline's plan matches the output");
        {
            Processor a;
            setMode (a, kOriginal);
            setParameter (a, ids::length, 3.0f); // 2 Bars = 4 秒
            expect (load (a, rampShort));
            juce::MemoryBlock m;
            a.getStateInformation (m);
            Processor b;
            expectEquals (b.restoreState (m.getData(), m.getSize()), juce::String());
            expectEquals (parameterValue (b, ids::mode), kOriginal);
            const auto out = play (b, 100, 200000);
            const auto plan = fxfit::planPlayback (PlayMode::original, 48000, 48000.0, 8.0, 120.0);
            expectWithinAbsoluteError (plan.waitSeconds, 3.0, 1.0e-9);
            expectEquals ((long long) firstSound (out) - 100, std::llround (plan.waitSeconds * 48000.0));
            expectEquals ((long long) lastSound (out) - 100 + 1, std::llround (plan.frameSeconds * 48000.0));
            expectWithinAbsoluteError (fxfit::planPlayback (PlayMode::original, 144000, 48000.0, 4.0, 120.0).trimmedSeconds, 1.0, 1.0e-9);
            expectWithinAbsoluteError (fxfit::planPlayback (PlayMode::stretch, 48000, 48000.0, 4.0, 120.0).ratio, 2.0, 1.0e-9);
        }

        // =========================================================================================================
        beginTest ("Detect Onset: silence, a click before the sound, a riser, a noise floor, Reverse, silence only, a short sample");
        {
            const double rate = 48000.0;
            auto burst = makeSample (1, 48000, rate, [] (int, std::int64_t f) { return f < 24000 ? 0.0f : 0.5f * std::sin (static_cast<float> (f) * 0.05f); });
            auto found = detect::onset (*burst, { 0, 48000 }, false);
            expect (found.has_value() && *found >= 24000 - 96 && *found <= 24000, "after silence: " + juce::String (found.value_or (-1)));

            auto click = makeSample (1, 48000, rate, [] (int, std::int64_t f) {
                return f == 5000 ? 0.9f : (f < 24000 ? 0.0f : 0.5f * std::sin (static_cast<float> (f) * 0.05f));
            });
            found = detect::onset (*click, { 0, 48000 }, false);
            expect (found.has_value() && *found >= 24000 - 96 && *found <= 24000, "a single click is not the onset: " + juce::String (found.value_or (-1)));

            auto riser = makeSample (1, 96000, rate, [] (int, std::int64_t f) {
                if (f < 12000) return 0.0f;
                const double db = -80.0 + 80.0 * static_cast<double> (f - 12000) / 84000.0;
                return static_cast<float> (std::pow (10.0, db / 20.0) * std::sin (static_cast<double> (f) * 0.07));
            });
            found = detect::onset (*riser, { 0, 96000 }, false);
            expect (found.has_value() && *found >= 12000 - 96 && *found <= 12000 + 4800, "a riser keeps its quiet start: " + juce::String (found.value_or (-1)));
            logMessage ("onset: riser from -80 dB at 12000: detected " + juce::String (found.value_or (-1)));

            juce::Random rnd (7);
            std::vector<float> noise (48000);
            for (auto& v : noise) v = 0.001f * (rnd.nextFloat() * 2.0f - 1.0f); // 約 -65 dBFS
            auto noisy = makeSample (2, 48000, rate, [&] (int, std::int64_t f) {
                return noise[static_cast<std::size_t> (f)] + (f < 24000 ? 0.0f : 0.5f * std::sin (static_cast<float> (f) * 0.05f));
            });
            found = detect::onset (*noisy, { 0, 48000 }, false);
            expect (found.has_value() && *found >= 24000 - 144 && *found <= 24000 + 48, "over a noise floor: " + juce::String (found.value_or (-1)));

            auto tailSilence = makeSample (1, 48000, rate, [] (int, std::int64_t f) { return f < 24000 ? 0.5f * std::sin (static_cast<float> (f) * 0.05f) : 0.0f; });
            found = detect::onset (*tailSilence, { 0, 48000 }, true); // Reverse: 再生は後ろから。END を動かす
            expect (found.has_value() && *found >= 24000 && *found <= 24000 + 96, "Reverse moves END: " + juce::String (found.value_or (-1)));

            auto silent = makeSample (2, 48000, rate, [] (int, std::int64_t) { return 0.0f; });
            expect (! detect::onset (*silent, { 0, 48000 }, false).has_value());
            expect (! detect::peak (*silent, { 0, 48000 }, false).has_value());

            auto tiny = makeSample (1, 100, rate, [] (int, std::int64_t f) { return f < 50 ? 0.0f : 0.5f; });
            found = detect::onset (*tiny, { 0, 100 }, false);
            expect (found.has_value() && *found <= 50, "short sample: " + juce::String (found.value_or (-1)));

            const auto applied = detect::applyOnset ({ 0, 30000 }, 29999, 48000, false); // もう片方の印は動かさない。交差しない
            expect (applied.end == 30000 && applied.start == 30000 - fxfit::minimumSelectionFrames);
            const auto appliedRev = detect::applyOnset ({ 20000, 30000 }, 10, 48000, true);
            expect (appliedRev.start == 20000 && appliedRev.end == 20000 + fxfit::minimumSelectionFrames);
        }

        beginTest ("Detect Peak: the loudest peak is inside the selection (half-open), mono and stereo, Reverse, the 1 ms margin for the end fade");
        {
            const double rate = 48000.0;
            const auto impact = [] (std::int64_t at) {
                return [at] (int, std::int64_t f) {
                    const float hump = f > 5000 && f < 8000 ? 0.3f * std::sin (static_cast<float> (f) * 0.02f) : 0.0f;
                    const float body = f >= at ? std::exp (-static_cast<float> (f - at) / 3000.0f) * std::cos (static_cast<float> (f - at) * 0.01f) : 0.0f;
                    return hump + body;
                };
            };
            auto mono = makeSample (1, 48000, rate, impact (20000));
            auto end = detect::peak (*mono, { 0, 48000 }, false);
            expect (end.has_value() && *end == 20000 + 1 + 48, "END just after the peak: " + juce::String (end.value_or (-1)));
            const auto sel = detect::applyPeak ({ 1000, 48000 }, end.value_or (0), 48000, false);
            expect (sel.start == 1000 && sel.end > 20000, "the peak frame stays inside [START, END)");

            auto stereo = makeSample (2, 48000, rate, [&] (int c, std::int64_t f) {
                return c == 1 ? impact (30000) (c, f) : 0.05f * std::sin (static_cast<float> (f) * 0.01f);
            });
            end = detect::peak (*stereo, { 0, 48000 }, false);
            expect (end.has_value() && *end == 30000 + 1 + 48, "a peak in the right channel: " + juce::String (end.value_or (-1)));

            auto start = detect::peak (*mono, { 0, 48000 }, true); // Reverse: START を動かす
            expect (start.has_value() && *start == 20000 - 48, "Reverse: START just before the peak: " + juce::String (start.value_or (-1)));
            const auto selRev = detect::applyPeak ({ 0, 30000 }, start.value_or (0), 48000, true);
            expect (selRev.start <= 20000 && selRev.end == 30000);

            end = detect::peak (*mono, { 25000, 48000 }, false); // 探すのは、動かさない側の印から先
            expect (end.has_value() && *end > 25000);
            auto edge = makeSample (1, 1000, rate, [] (int, std::int64_t f) { return f == 999 ? 1.0f : 0.0f; });
            end = detect::peak (*edge, { 0, 1000 }, false); // 最後のフレームのピーク (余白を取れない) でも、範囲に含める
            expect (end.has_value() && *end == 1000);

            // 終点のフェードとピーク (Original で END をピークの直後に置いたとき、出力でのピークの大きさ)
            const auto file = writeAudio ("impact.wav", false, 1, 48000.0, 48000, 32, impact (20000));
            for (const bool margin : { true, false })
            {
                Processor p;
                setMode (p, kOriginal);
                expect (load (p, file));
                p.setSelection ({ 0, margin ? 20000 + 1 + 48 : 20000 + 1 });
                const auto out = play (p, 0, 100000);
                const int last = lastSound (out);
                const int peakAt = margin ? last - 48 : last;
                const float level = std::abs (out.getSample (0, peakAt));
                logMessage ("fade vs peak: END " + juce::String (margin ? "peak + 1 ms" : "right after the peak") + ": the peak plays at "
                            + juce::String (level, 4) + " (source 1.0)");
                if (margin) expectWithinAbsoluteError (level, 1.0f, 1.0e-5f);
                else expect (level < 0.05f);
            }
        }

        beginTest ("Detect (processor): runs off the message thread, moves only one marker, keeps the marker when nothing is found");
        {
            const auto file = writeAudio ("burst.wav", false, 2, 48000.0, 48000, 24, [] (int, std::int64_t f) {
                return f < 12000 ? 0.0f : 0.5f * std::exp (-static_cast<float> (f - 12000) / 8000.0f) * std::sin (static_cast<float> (f) * 0.05f);
            });
            Processor p;
            expect (load (p, file));
            p.setSelection ({ 0, 40000 });
            p.detect (Processor::Detect::onset);
            expect (p.waitForLoads (20000));
            expect (p.selection().start >= 12000 - 96 && p.selection().start <= 12000 && p.selection().end == 40000,
                    "onset: " + juce::String (p.selection().start));
            expect (p.loadStatus().notice.startsWith ("START moved to the onset"));
            p.detect (Processor::Detect::peak);
            expect (p.waitForLoads (20000));
            expect (p.selection().end > 12000 && p.selection().end < 12000 + 400 && p.selection().start >= 12000 - 96,
                    "peak: " + juce::String (p.selection().end));

            setParameter (p, ids::reverse, 1.0f);
            p.setSelection ({ 0, 48000 });
            p.detect (Processor::Detect::peak); // Reverse: START を動かす
            expect (p.waitForLoads (20000));
            expect (p.selection().start > 11000 && p.selection().start <= 12100 && p.selection().end == 48000,
                    "reverse peak: " + juce::String (p.selection().start));

            const auto silentFile = writeAudio ("silent.wav", false, 1, 48000.0, 4800, 16, [] (int, std::int64_t) { return 0.0f; });
            expect (load (p, silentFile));
            p.setSelection ({ 100, 4000 });
            const auto serial = p.loadStatus().noticeSerial;
            p.detect (Processor::Detect::onset);
            expect (p.waitForLoads (20000));
            expect (p.selection() == Selection { 100, 4000 });
            expect (p.loadStatus().noticeSerial == serial + 1 && p.loadStatus().notice.startsWith ("No onset"));
        }

        // =========================================================================================================
        beginTest ("Evaluation: Rubber Band output length, time and pitch at each ratio; Pitch; stereo; Reverse; transients; short samples");
        {
            const auto source = makeSample (2, 96000, 48000.0, [] (int c, std::int64_t f) {
                return (c == 0 ? 0.5f : 0.0f) * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * static_cast<double> (f) / 48000.0));
            });
            source->serial = 77;
            for (const double ratio : { 0.25, 0.5, 1.0, 1.5, 2.0, 4.0, 8.0 })
            {
                fxfit::StretchKey key { 77, 0, 96000, false, 0, std::llround (96000 * ratio) };
                fxfit::StretchStats stats;
                const auto out = fxfit::renderStretch (*source, key, 1000, {}, &stats);
                expect (out != nullptr);
                if (out == nullptr) continue;
                const auto n = static_cast<int> (out->frames);
                const double hz = frequencyOf (out->channel (0), n / 4, 3 * n / 4, 48000.0);
                const double rightRms = rmsOf (out->channel (1), 0, n);
                logMessage ("stretch ratio " + juce::String (ratio, 2) + ": target " + juce::String (key.targetFrames) + ", output "
                            + juce::String (out->frames) + " (short by " + juce::String (key.targetFrames - out->frames) + "), "
                            + juce::String (stats.milliseconds, 1) + " ms, 440 Hz -> " + juce::String (hz, 2) + " Hz, silent right channel rms "
                            + juce::String (rightRms, 6));
                expect (std::abs (hz - 440.0) < 440.0 * 0.005, "pitch kept at ratio " + juce::String (ratio));
                expect (out->frames <= key.targetFrames && key.targetFrames - out->frames < 2048);
                expect (rightRms < 1.0e-3, "stereo kept (the silent channel stays silent)");
            }
            for (const int st : { -12, -5, 7, 12 })
            {
                const auto out = fxfit::renderStretch (*source, { 77, 0, 96000, false, st, 192000 }, 1001);
                expect (out != nullptr);
                if (out == nullptr) continue;
                const double hz = frequencyOf (out->channel (0), 48000, 144000, 48000.0);
                const double want = 440.0 * std::pow (2.0, st / 12.0);
                logMessage ("stretch x2 pitch " + juce::String (st) + " st: " + juce::String (hz, 2) + " Hz (want " + juce::String (want, 2) + ")");
                expect (std::abs (hz - want) < want * 0.01);
            }
            const auto decay = makeSample (1, 48000, 48000.0, [] (int, std::int64_t f) {
                return std::exp (-static_cast<float> (f) / 8000.0f) * std::sin (static_cast<float> (f) * 0.06f);
            });
            decay->serial = 78;
            const auto rev = fxfit::renderStretch (*decay, { 78, 0, 48000, true, 0, 96000 }, 1002);
            expect (rev != nullptr && rmsOf (rev->channel (0), 72000, (int) rev->frames) > 4.0 * rmsOf (rev->channel (0), 0, 24000), "Reverse");

            const auto clicks = makeSample (1, 48000, 48000.0, [] (int, std::int64_t f) { return f % 12000 < 24 ? 0.8f : 0.0f; });
            clicks->serial = 79;
            const auto tr = fxfit::renderStretch (*clicks, { 79, 0, 48000, false, 0, 96000 }, 1003);
            int attacks = 0, wide = 0;
            float maxAbs = 0.0f;
            for (std::int64_t i = 0; tr != nullptr && i < tr->frames; ++i)
            {
                const float v = std::abs (tr->channel (0)[i]);
                maxAbs = std::max (maxAbs, v);
                if (v > 0.2f && (i == 0 || std::abs (tr->channel (0)[i - 1]) <= 0.2f)) ++attacks;
                if (v > 0.1f) ++wide;
            }
            logMessage ("transients x2: max " + juce::String (maxAbs, 3) + " (source 0.8), " + juce::String (attacks)
                        + " rises above 0.2 (source 4), " + juce::String (wide) + " frames above 0.1 (source 96)");
            expect (maxAbs > 0.2f);

            for (const std::int64_t frames : { 64ll, 200ll, 1000ll })
            {
                const auto shortOut = fxfit::renderStretch (*source, { 77, 0, frames, false, 0, frames * 2 }, 1004);
                logMessage ("short region " + juce::String (frames) + " frames x2: output " + juce::String (shortOut != nullptr ? shortOut->frames : 0));
                expect (shortOut != nullptr, "short region " + juce::String (frames));
            }
            expect (fxfit::checkStretch ({ 77, 0, 63, false, 0, 126 }, 2) == fxfit::StretchRange::tooShort);
            expect (fxfit::checkStretch ({ 77, 0, 96000, false, 0, 96000 / 5 }, 2) == fxfit::StretchRange::tooFast);
            expect (fxfit::checkStretch ({ 77, 0, 96000, false, 0, 96000 * 9 }, 2) == fxfit::StretchRange::tooSlow);
            expect (fxfit::checkStretch ({ 77, 0, 2880000, false, 0, 2880000 * 4 }, 2) == fxfit::StretchRange::tooLarge);
            for (const double ratio : { 0.125, 16.0 }) // 範囲の外は作らない
            {
                const auto edgeSource = makeSample (1, 96000, 48000.0, sine (440.0, 48000.0));
                edgeSource->serial = 80;
                expect (fxfit::renderStretch (*edgeSource, { 80, 0, 96000, false, 0, std::llround (96000 * ratio) }, 1005) == nullptr,
                        "refused outside the range");
            }
        }

        beginTest ("Evaluation: time and memory for a 60 s stereo sample (x1, x2), and a 44.1 kHz source");
        {
            const auto big = makeSample (2, 48000 * 60, 48000.0, [] (int c, std::int64_t f) {
                return 0.3f * static_cast<float> (std::sin (static_cast<double> (f) * (c == 0 ? 0.013 : 0.017)));
            });
            big->serial = 90;
            for (const double ratio : { 1.0, 2.0 })
            {
                const double rssBefore = maxRssMiB();
                fxfit::StretchStats stats;
                const auto out = fxfit::renderStretch (*big, { 90, 0, big->frames, false, 0, std::llround (static_cast<double> (big->frames) * ratio) },
                                                       1100, {}, &stats);
                expect (out != nullptr);
                const double outMiB = out != nullptr ? static_cast<double> (out->frames) * 2 * 4 / (1024.0 * 1024.0) : 0.0;
                logMessage ("stretch 60 s stereo x" + juce::String (ratio, 1) + ": " + juce::String (stats.milliseconds / 1000.0, 2) + " s, output "
                            + juce::String (outMiB, 1) + " MiB, process peak memory +" + juce::String (maxRssMiB() - rssBefore, 1) + " MiB");
            }
            const auto s441 = makeSample (1, 44100, 44100.0, sine (440.0, 44100.0));
            s441->serial = 91;
            const auto out = fxfit::renderStretch (*s441, { 91, 0, 44100, false, 0, 88200 }, 1101);
            expect (out != nullptr && std::abs (frequencyOf (out->channel (0), 20000, 60000, 44100.0) - 440.0) < 2.2);
        }

        beginTest ("Evaluation: Repitch reading faster than real time: aliasing with Hermite and with the band-limited reading");
        {
            // 20 kHz: 1.5 倍以上で読むと、出力のナイキスト (24 kHz) を越える (折り返す)。3 kHz: 4 倍でも越えない (通るべき音)
            std::vector<float> high (20000), low (20000);
            for (int i = 0; i < 20000; ++i)
            {
                high[static_cast<std::size_t> (i)] = 0.5f * static_cast<float> (std::sin (2.0 * pi * 20000.0 * i / 48000.0));
                low[static_cast<std::size_t> (i)] = 0.5f * static_cast<float> (std::sin (2.0 * pi * 3000.0 * i / 48000.0));
            }
            for (const double speed : { 1.5, 2.0, 4.0 })
            {
                std::vector<float> hermiteHigh (4000), sincHigh (4000), sincLow (4000), hermiteLow (4000);
                for (int n = 0; n < 4000; ++n)
                {
                    const double pos = 100.0 + n * speed;
                    hermiteHigh[static_cast<std::size_t> (n)] = fxfit::interp::read (high.data(), 20000, pos, 1.0); // 1.0 = Hermite
                    sincHigh[static_cast<std::size_t> (n)] = fxfit::interp::read (high.data(), 20000, pos, speed);
                    hermiteLow[static_cast<std::size_t> (n)] = fxfit::interp::read (low.data(), 20000, pos, 1.0);
                    sincLow[static_cast<std::size_t> (n)] = fxfit::interp::read (low.data(), 20000, pos, speed);
                }
                const auto db = [] (double rms) { return 20.0 * std::log10 (std::max (1.0e-9, rms / (0.5 / std::sqrt (2.0)))); };
                const double aliasH = db (rmsOf (hermiteHigh.data(), 200, 3800)), aliasS = db (rmsOf (sincHigh.data(), 200, 3800));
                const double passH = db (rmsOf (hermiteLow.data(), 200, 3800)), passS = db (rmsOf (sincLow.data(), 200, 3800));
                logMessage ("repitch x" + juce::String (speed, 1) + ": 20 kHz (folds above 24 kHz) aliases at " + juce::String (aliasH, 1)
                            + " dB with Hermite, " + juce::String (aliasS, 1) + " dB band-limited; 3 kHz passes at " + juce::String (passH, 2)
                            + " / " + juce::String (passS, 2) + " dB");
                expect (aliasS < -30.0 && aliasS < aliasH - 20.0);
                expect (std::abs (passS) < 0.5);
            }
            for (const double pos : { 100.25, 333.5, 4000.75 }) // 等速・遅く読むときは、前と同じ (Hermite のまま)
                expectEquals (fxfit::interp::read (high.data(), 20000, pos, 0.5), fxfit::interp::read (high.data(), 20000, pos, 1.0));
        }

        // =========================================================================================================
        beginTest ("Stretch: exact end with Pitch and Reverse; pitch kept; a 44.1 kHz host");
        {
            for (const auto& [pitch, reverse] : std::vector<std::pair<float, bool>> { { 0.0f, false }, { 7.0f, false }, { 0.0f, true }, { -12.0f, true } })
            {
                Processor p;
                setMode (p, kStretch);
                setParameter (p, ids::length, 3.0f); // 2 Bars = 4 秒 (x2)
                setParameter (p, ids::pitch, pitch);
                setParameter (p, ids::reverse, reverse ? 1.0f : 0.0f);
                expect (load (p, sineStereo));
                expect (p.waitForStretch (60000));
                expect (p.stretchStatus().ready);
                const auto out = play (p, 100, 200000);
                expectEquals (lastSound (out), 100 + 191999);
                const double hz = frequencyOf (out.getReadPointer (0), 40000, 160000, 48000.0);
                const double want = 440.0 * std::pow (2.0, pitch / 12.0);
                expect (std::abs (hz - want) < want * 0.01, "pitch " + juce::String (pitch) + ": " + juce::String (hz, 2));
                expect (rmsOf (out.getReadPointer (1), 40000, 160000) < rmsOf (out.getReadPointer (0), 40000, 160000), "stereo kept");
                expect (p.lastVoiceRecord().finishedAtEnd);
            }
            Processor h;
            setMode (h, kStretch);
            expect (load (h, sineStereo));
            expect (h.waitForStretch (60000));
            const auto out = play (h, 100, 100000, { 512 }, 44100.0);
            expectEquals (lastSound (out), 100 + 88199);
            expect (std::abs (frequencyOf (out.getReadPointer (0), 20000, 80000, 44100.0) - 440.0) < 4.4);
        }

        beginTest ("Stretch preparing: silent until ready (counted); same material with another length plays provisionally; other material never plays");
        {
            Processor p;
            setMode (p, kStretch);
            expect (load (p, sineStereo));
            auto out = play (p, 100, 20000); // まだない
            expectEquals (lastSound (out), -1);
            expect (p.engineStatus().stretchNotReadyTriggers.load() == 1);
            expect (p.stretchStatus().preparing);
            expect (p.waitForStretch (60000));
            out = play (p, 100, 100000);
            expectEquals (lastSound (out), 100 + 95999);

            const auto provisionalBefore = p.engineStatus().stretchProvisionalTriggers.load(); // テンポだけが違う → 暫定で鳴る
            TestPlayHead head;
            head.bpm = 121.0;
            Script s;
            s.total = 100000;
            out = render (p, head, s, { noteOn (100) });
            expect (p.engineStatus().stretchProvisionalTriggers.load() == provisionalBefore + 1);
            expectEquals ((long long) lastSound (out), 100 + expectedLength (4.0, 121.0, 48000.0) - 1);

            setParameter (p, ids::pitch, 3.0f); // Pitch が違う → 使わない (鳴らさない)
            const auto notReady = p.engineStatus().stretchNotReadyTriggers.load();
            out = play (p, 100, 20000);
            expectEquals (lastSound (out), -1);
            expect (p.engineStatus().stretchNotReadyTriggers.load() == notReady + 1);

            setParameter (p, ids::pitch, 0.0f); // 範囲の外 (x8 を越える): 鳴らさず、状態に出す
            setParameter (p, ids::length, 5.0f); // 8 Bars = 16 秒、範囲 1 秒 → x16
            p.setSelection ({ 0, 48000 });
            expect (p.stretchStatus().range == fxfit::StretchRange::tooSlow);
            const auto outBefore = p.engineStatus().stretchOutOfRangeTriggers.load();
            out = play (p, 100, 20000);
            expectEquals (lastSound (out), -1);
            expect (p.engineStatus().stretchOutOfRangeTriggers.load() == outBefore + 1);
        }

        beginTest ("Stretch: a tempo change while playing keeps the end on the host's PPQ; stale requests and old samples are never used");
        {
            Processor p;
            setMode (p, kStretch);
            expect (load (p, sineStereo));
            expect (p.waitForStretch (60000));
            constexpr int change = 512 * 40;
            const auto out = play (p, 0, 200000, { 512 }, 48000.0, [] (int start, int, TestPlayHead& h) { if (start == change) h.bpm = 90.0; });
            const double ppqAtChange = change * 120.0 / (60.0 * 48000.0);
            expectEquals ((long long) lastSound (out), change + std::llround ((4.0 - ppqAtChange) * 60.0 / 90.0 * 48000.0) - 1);

            for (int i = 0; i < 6; ++i) // 依頼を続けて出す: 最後のものだけが残る
            {
                setParameter (p, ids::pitch, static_cast<float> (i));
                p.updateStretchRequests (true);
            }
            expect (p.waitForStretch (60000));
            expect (p.stretchedSample() != nullptr && p.stretchedSample()->stretch.pitchSemitones == 5);

            const auto oldSerial = p.sample()->serial; // 同じファイルを読み直す: 番号が違うので、古い処理済みデータは使わない
            expect (load (p, sineStereo));
            expect (p.sample()->serial != oldSerial);
            expect (p.stretchedSample() == nullptr);
            expectEquals (lastSound (play (p, 100, 20000)), -1);
        }

        beginTest ("Stretch offline: the render waits for the stretch and sounds like playback; after a state restore too");
        {
            Processor ref;
            setMode (ref, kStretch);
            setParameter (ref, ids::pitch, 4.0f);
            expect (load (ref, sineStereo));
            expect (ref.waitForStretch (60000));
            const auto wanted = play (ref, 100, 200000);

            Processor p;
            setMode (p, kStretch);
            setParameter (p, ids::pitch, 4.0f);
            expect (load (p, sineStereo));
            p.setNonRealtime (true);
            const auto out = play (p, 100, 200000); // 待たずにすぐ描く
            expectEquals (firstDifference (wanted.getReadPointer (0), out.getReadPointer (0), 200000), -1ll);
            expect (p.stretchStatus().offlineFailures == 0);

            juce::MemoryBlock m;
            ref.getStateInformation (m);
            Processor restored;
            expectEquals (restored.restoreState (m.getData(), m.getSize()), juce::String());
            restored.setNonRealtime (true);
            const auto again = play (restored, 100, 200000);
            expectEquals (firstDifference (wanted.getReadPointer (0), again.getReadPointer (0), 200000), -1ll);

            Processor bad; // オフラインで範囲の外 (1 秒 → 16 秒 = x16): 待たずに無音
            setMode (bad, kStretch);
            setParameter (bad, ids::length, 5.0f);
            expect (load (bad, sineStereo));
            bad.setSelection ({ 0, 48000 });
            bad.setNonRealtime (true);
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            expectEquals (lastSound (play (bad, 100, 20000)), -1);
            expect (juce::Time::getMillisecondCounterHiRes() - t0 < 5000.0);
        }

        // =========================================================================================================
        beginTest ("Real time: no allocation in processBlock in every mode (Original waiting, retriggers, Stretch, swaps of the stretch)");
        {
            Processor processor;
            expect (load (processor, sineStereo));
            setMode (processor, kStretch);
            expect (processor.waitForStretch (60000));
            TestPlayHead head;
            processor.setPlayHead (&head);
            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            midi.ensureSize (1024);
            int allocations = 0;
            for (int block = 0; block < 900; ++block)
            {
                midi.clear();
                if (block % 30 == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.7f), 17);
                if (block % 30 == 7) midi.addEvent (juce::MidiMessage::noteOff (1, 60), 3);
                if (block == 100) setMode (processor, kOriginal);
                if (block == 200) setParameter (processor, ids::length, 4.0f); // 4 Bars: Original は待つ
                if (block == 215) midi.addEvent (juce::MidiMessage::noteOn (1, 62, 0.7f), 100); // 待機中の再トリガー
                if (block == 300) setMode (processor, kRepitch);
                if (block == 400) { setMode (processor, kStretch); setParameter (processor, ids::length, 2.0f); }
                if (block == 500) { setParameter (processor, ids::pitch, 2.0f); processor.waitForStretch (60000); } // 処理済みデータの入れ替え
                if (block == 600) setParameter (processor, ids::reverse, 1.0f);
                if (block == 700) head.bpm = 97.0;
                if (block == 800) processor.clearSample();
                {
                    const AllocationWatch watch;
                    processor.processBlock (buffer, midi);
                }
                allocations += AllocationWatch::count();
                head.ppq += 256 * head.bpm / (60.0 * 48000.0);
            }
            expectEquals (allocations, 0);
            processor.setPlayHead (nullptr);
        }

        beginTest ("Threads: stretch requests, loads, Clear and restores while the audio thread plays Stretch and Original notes");
        {
            Processor p;
            expect (load (p, sineStereo));
            setMode (p, kStretch);
            expect (p.waitForStretch (60000));
            juce::MemoryBlock state;
            p.getStateInformation (state);
            p.setRateAndBufferSizeDetails (48000.0, 256);
            p.prepareToPlay (48000.0, 256);
            std::atomic<bool> running { true };
            std::atomic<int> nonFinite { 0 };
            std::thread audio ([&] {
                juce::AudioBuffer<float> buffer (2, 256);
                juce::MidiBuffer midi;
                for (int block = 0; running.load(); ++block)
                {
                    midi.clear();
                    if (block % 20 == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 9);
                    p.processBlock (buffer, midi);
                    if (! allFinite (buffer.getReadPointer (0), 256)) nonFinite.fetch_add (1);
                    std::this_thread::sleep_for (std::chrono::microseconds (150));
                }
            });
            juce::Random rnd (3);
            for (int i = 0; i < 120; ++i)
            {
                switch (rnd.nextInt (7))
                {
                    case 0: setParameter (p, ids::pitch, static_cast<float> (rnd.nextInt (25) - 12)); break;
                    case 1: setParameter (p, ids::length, static_cast<float> (rnd.nextInt (4))); break;
                    case 2: setMode (p, rnd.nextBool() ? kStretch : kOriginal); break;
                    case 3: p.setSelection ({ rnd.nextInt (20000), 40000 + rnd.nextInt (56000) }); break;
                    case 4: p.restoreState (state.getData(), state.getSize()); break;
                    case 5: p.clearSample(); break;
                    default: p.loadSample (sineStereo); break;
                }
                p.updateStretchRequests (rnd.nextBool());
                std::this_thread::sleep_for (std::chrono::milliseconds (rnd.nextInt (15)));
            }
            p.waitForLoads (20000);
            setMode (p, kStretch);
            p.waitForStretch (60000);
            running = false;
            audio.join();
            p.releaseResources();
            expectEquals (nonFinite.load(), 0);
            p.collectRetiredSamples();
            expectEquals ((int) p.retiredSampleCount(), 0);
        }

        // =========================================================================================================
        beginTest ("Editor (P3): marker row in seconds, Detect buttons, Mode order, Pitch for Stretch only, timeline, Preview/Stop, sizes; screenshots");
        {
            Processor processor;
            std::unique_ptr<juce::AudioProcessorEditor> created (processor.createEditor());
            auto* editor = dynamic_cast<fxfit::Editor*> (created.get());
            expect (editor != nullptr);
            if (editor == nullptr) return;
            using fxfit::Editor;
            editor->refreshForTests();
            expect (! editor->pitchForTests().isEnabled(), "Pitch is off in Original (the default)");
            expect (editor->fadeInForTests().isEnabled(), "Fade In is on in Original");
            expectEquals (editor->knobNoteForTests(), juce::String (" | Stretch only"));
            {
                // 説明はそのノブの真下 (Reverse の下ではない)、パネルの中
                const auto fn = editor->fadeInNoteBoundsForTests(), pn = editor->pitchNoteBoundsForTests();
                const auto fk = editor->fadeInForTests().getBounds(), pk = editor->pitchForTests().getBounds();
                expect (fn.getY() >= fk.getBottom() - 2 && std::abs (fn.getCentreX() - fk.getCentreX()) <= 1, "Fade In note under Fade In");
                expect (pn.getY() >= pk.getBottom() - 2 && std::abs (pn.getCentreX() - pk.getCentreX()) <= 1, "Pitch note under Pitch");
                expect (! fn.intersects (pn) && fn.getHeight() >= 12, "notes do not overlap and are readable");
                expect (pn.getBottom() <= editor->contentForTests().getHeight() - 22, "note stays above the status line");
            }
            {
                const auto fb = editor->fadeInForTests().getBounds(), pb = editor->pitchForTests().getBounds();
                const auto rb = editor->reverseForTests().getBounds();
                expect (! fb.intersects (pb) && ! fb.intersects (rb) && fb.getRight() <= pb.getX(), "Fade In sits between Reverse and Pitch");
            }
            expect (! editor->detectOnsetForTests().isEnabled() && ! editor->detectPeakForTests().isEnabled());
            snapshot (*editor, "fxfit-p3-empty.png");

            int plusMinus = 0; // ± のボタン (P2 の 1 フレームずつ) はない
            std::function<void (juce::Component&)> count = [&] (juce::Component& c) {
                if (auto* b = dynamic_cast<juce::Button*> (&c))
                    if (b->getButtonText() == "-" || b->getButtonText() == "+" || b->getButtonText().containsChar (0x2212)) ++plusMinus;
                for (auto* child : c.getChildren()) count (*child);
            };
            count (editor->contentForTests());
            expectEquals (plusMinus, 0);

            expect (load (processor, rampShort)); // Original で待つ: 1 秒の素材、2 Bars (4 秒)
            setParameter (processor, ids::length, 3.0f);
            editor->refreshForTests();
            const auto markers = editor->markerTextForTests();
            expectEquals (markers, juce::String ("START  0.000 s | END  1.000 s | Selection  1.000 s"));
            expect (! markers.contains ("48000"), "no frame counts");
            auto& tl = editor->timelineForTests();
            expect (tl.modelForTests().mode == PlayMode::original);
            expectWithinAbsoluteError (tl.soundRange().getStart(), 0.75, 1.0e-9);
            expect (tl.summaryText().contains ("waits 3.000 s"));
            // 終点の後ろ: 範囲がファイルの終わりまでなら、描く素材はない
            expect (tl.tailRange().isEmpty());
            expectWithinAbsoluteError (tl.modelForTests().tailSeconds, 0.0, 1.0e-12);
            // END を 0.5 秒に: 後ろに 0.5 秒。枠 4 秒が幅の 0.8、終点の後ろの 0.2 は 1 秒を表す → 0.8..0.9
            processor.setSelection ({ 0, 24000 });
            editor->refreshForTests();
            expectWithinAbsoluteError (tl.modelForTests().tailSeconds, 0.5, 1.0e-9);
            expectWithinAbsoluteError (tl.tailRange().getStart(), 0.8, 1.0e-9);
            expectWithinAbsoluteError (tl.tailRange().getEnd(), 0.9, 1.0e-9);
            snapshot (*editor, "fxfit-timeline-tail.png");
            // Reverse: START の前 (再生の向きの後ろ)。0.25 秒
            processor.setSelection ({ 12000, 48000 });
            setParameter (processor, ids::reverse, 1.0f);
            editor->refreshForTests();
            expectWithinAbsoluteError (tl.modelForTests().tailSeconds, 0.25, 1.0e-9);
            expectWithinAbsoluteError (tl.tailRange().getEnd(), 0.85, 1.0e-9);
            // 長い後ろ (枠 0.5 秒 = 1/4 Bar、後ろ 0.75 秒 > 表せる 0.125 秒): 右端まで
            processor.setSelection ({ 0, 12000 });
            setParameter (processor, ids::reverse, 0.0f);
            setParameter (processor, ids::length, 0.0f);
            editor->refreshForTests();
            expectWithinAbsoluteError (tl.tailRange().getEnd(), 1.0, 1.0e-9);
            processor.setSelection ({ 0, 48000 });
            setParameter (processor, ids::length, 3.0f);
            editor->refreshForTests();
            expect (tl.tailRange().isEmpty());
            {
                TestPlayHead head;
                Script s;
                s.total = 48000 * 3 + 24000;
                render (processor, head, s, { noteOn (0) });
            }
            editor->refreshForTests();
            expect (std::abs (tl.modelForTests().progress - 3.5 / 4.0) < 0.01, "the timeline's position (3.5 s of 4 s): " + juce::String (tl.modelForTests().progress));
            expectEquals (editor->previewForTests().getButtonText(), juce::String ("Stop"));
            snapshot (*editor, "fxfit-p3-original-wait.png");

            processor.clearSample(); // Clear・復元の失敗の後は、オーディオが止まっていなくても Preview に戻る
            editor->refreshForTests();
            expectEquals (editor->previewForTests().getButtonText(), juce::String ("Preview"));
            expect (load (processor, rampLong));
            setParameter (processor, ids::length, 2.0f); // 1 Bar = 2 秒 < 3 秒
            {
                TestPlayHead head;
                Script s;
                s.total = 48000;
                render (processor, head, s, { noteOn (0) });
            }
            expect (processor.restoreState ("bad", 3).isNotEmpty());
            editor->refreshForTests();
            expectEquals (editor->previewForTests().getButtonText(), juce::String ("Preview"));

            expect (load (processor, rampLong)); // Original で切り詰める
            editor->refreshForTests();
            expect (tl.summaryText().contains ("first 1.000 s of the selection cut"), tl.summaryText());
            expectWithinAbsoluteError (tl.fadeInSeconds(), 0.0, 1.0e-12);
            setParameter (processor, ids::fadeIn, 50.0f); // 切り詰めた 2 秒の音の 50 %
            editor->refreshForTests();
            expectWithinAbsoluteError (tl.fadeInSeconds(), 1.0, 1.0e-9);
            expect (tl.summaryText().contains ("first 1.000 s cut, fades in over 1.000 s"), tl.summaryText());
            snapshot (*editor, "fxfit-original-cut-fade.png");
            setParameter (processor, ids::fadeIn, 0.0f);
            editor->refreshForTests();
            expectWithinAbsoluteError (tl.soundRange().getStart(), 0.0, 1.0e-9);
            snapshot (*editor, "fxfit-p3-original-cut.png");

            const auto hit = writeAudio ("hit.wav", false, 2, 48000.0, 96000, 24, [] (int c, std::int64_t f) {
                if (f < 20000) return 0.0f;
                const float riser = f < 60000 ? 0.6f * static_cast<float> (f - 20000) / 40000.0f : 0.0f;
                const float body = f >= 60000 ? std::exp (-static_cast<float> (f - 60000) / 6000.0f) : 0.0f;
                return (riser + body) * std::sin (static_cast<float> (f) * (c == 0 ? 0.03f : 0.031f));
            });
            expect (load (processor, hit)); // Detect: 頭に無音、Riser、打撃
            setParameter (processor, ids::length, 3.0f);
            editor->refreshForTests();
            expect (editor->detectOnsetForTests().isEnabled());
            editor->detectOnsetForTests().onClick();
            expect (processor.waitForLoads (20000));
            editor->detectPeakForTests().onClick();
            expect (processor.waitForLoads (20000));
            editor->refreshForTests();
            const auto sel = processor.selection();
            expect (sel.start > 19000 && sel.start <= 20000 && sel.end > 60000 && sel.end < 62000,
                    "onset and peak: " + juce::String (sel.start) + ".." + juce::String (sel.end));
            expect (editor->statusTextForTests().contains ("moved to the peak"), editor->statusTextForTests());
            snapshot (*editor, "fxfit-p3-detect.png");

            auto& mode = editor->modeForTests().control(); // Mode の並び: Original / Stretch / Repitch。Pitch は Stretch だけ
            expectEquals (mode.size(), 3);
            mode.setSelectedIndex (1, juce::sendNotification);
            expectEquals (parameterValue (processor, ids::mode), kStretch);
            editor->refreshForTests();
            expect (editor->pitchForTests().isEnabled());
            expect (! editor->fadeInForTests().isEnabled());
            expectEquals (editor->knobNoteForTests(), juce::String ("Original only | "));
            expect (editor->modeNoteForTests().startsWith ("Preparing stretch"), editor->modeNoteForTests());
            expect (processor.waitForStretch (60000));
            editor->refreshForTests();
            expect (editor->modeNoteForTests().startsWith ("Stretch ready"), editor->modeNoteForTests());
            expect (tl.summaryText().startsWith ("Stretch  x"));
            {
                TestPlayHead head;
                Script s;
                s.total = 96000;
                render (processor, head, s, { noteOn (0) });
            }
            editor->refreshForTests();
            snapshot (*editor, "fxfit-p3-stretch.png");

            mode.setSelectedIndex (2, juce::sendNotification);
            expectEquals (parameterValue (processor, ids::mode), kRepitch);
            editor->refreshForTests();
            expect (! editor->pitchForTests().isEnabled());
            expectEquals (editor->knobNoteForTests(), juce::String ("Original only | Stretch only"));
            expect (editor->modeNoteForTests().isEmpty());
            expect (tl.summaryText().startsWith ("Repitch  x") && tl.summaryText().contains (" st"), tl.summaryText());
            snapshot (*editor, "fxfit-p3-repitch.png");

            setParameter (processor, ids::reverse, 1.0f);
            mode.setSelectedIndex (0, juce::sendNotification);
            expect (load (processor, rampShort));
            setParameter (processor, ids::length, 2.0f);
            {
                TestPlayHead head;
                Script s;
                s.total = 48000 + 24000;
                render (processor, head, s, { noteOn (0) });
            }
            editor->refreshForTests();
            expect (tl.modelForTests().reverse);
            snapshot (*editor, "fxfit-p3-reverse.png");

            mode.setSelectedIndex (1, juce::sendNotification); // 範囲の外の表示
            setParameter (processor, ids::length, 5.0f);
            editor->refreshForTests();
            expect (editor->modeNoteForTests().contains ("out of range"), editor->modeNoteForTests());

            for (const float scale : { 0.7f, 1.0f, 2.0f }) // 大きさ: 70〜200 %。70 % でも印は画面の上で 8 px 以上の幅でつかめる
            {
                editor->setSize (juce::roundToInt (Editor::baseWidth * scale), juce::roundToInt (Editor::baseHeight * scale));
                for (auto* child : editor->contentForTests().getChildren())
                    expect (editor->contentForTests().getLocalBounds().contains (child->getBounds()));
                editor->refreshForTests();
                auto& wave = editor->waveformForTests();
                const float sx = wave.xForFrame (processor.selection().start), y = static_cast<float> (wave.getHeight()) * 0.5f;
                const float local = 8.0f / juce::Component::getApproximateScaleFactorForComponent (&wave);
                expect (wave.markerAt ({ sx + local - 0.5f, y }) == fxfit::WaveformView::Marker::start, "grab width at " + juce::String (scale));
            }
            editor->setSize (Editor::baseWidth, Editor::baseHeight);
        }

        // =========================================================================================================
        const auto fixtureDir = juce::SystemStats::getEnvironmentVariable ("FXFIT_WRITE_FIXTURES", {});
        if (fixtureDir.isNotEmpty())
        {
            beginTest ("Fixtures (P3): Original, Stretch, Pitch, Reverse states for PluginLab");
            const juce::File dir (fixtureDir);
            dir.createDirectory();
            // 1 秒・48 kHz・モノラル・16 ビット: 前半 0.5、後半 0.25 (16 ビットで正確な値)
            const auto twoLevels = writeAudio ("levels.wav", false, 1, 48000.0, 48000, 16, [] (int, std::int64_t f) { return f < 24000 ? 0.5f : 0.25f; });
            // 3 秒: 最初の 1 秒 0.5、残り 0.25 (Original で 1 Bar = 2 秒に入れると、0.5 の部分が切り詰められる)
            const auto longLevels = writeAudio ("levels3.wav", false, 1, 48000.0, 144000, 16, [] (int, std::int64_t f) { return f < 48000 ? 0.5f : 0.25f; });
            const auto tone = writeAudio ("tone.wav", false, 1, 48000.0, 48000, 16, sine (440.0, 48000.0, 0.5f));
            const auto write = [&] (const juce::String& name, const juce::File& sample, float mode, float lengthIndex, float pitch, bool reverse) {
                Processor p;
                setMode (p, mode);
                setParameter (p, ids::length, lengthIndex);
                setParameter (p, ids::pitch, pitch);
                setParameter (p, ids::reverse, reverse ? 1.0f : 0.0f);
                expect (load (p, sample));
                juce::MemoryBlock m;
                p.getStateInformation (m);
                expect (dir.getChildFile (name + ".fxfitstate").replaceWithData (m.getData(), m.getSize()));
            };
            write ("p3-original-wait", twoLevels, kOriginal, 2.0f, 0.0f, false);
            write ("p3-original-wait-reverse", twoLevels, kOriginal, 2.0f, 0.0f, true);
            write ("p3-original-cut", longLevels, kOriginal, 2.0f, 0.0f, false);
            write ("p3-stretch", tone, kStretch, 2.0f, 0.0f, false);
            write ("p3-stretch-pitch", tone, kStretch, 2.0f, 12.0f, false);
            write ("p3-stretch-reverse", twoLevels, kStretch, 2.0f, 0.0f, true);
            logMessage ("P3 fixtures written to " + dir.getFullPathName());
        }

        removeScratch();
    }
};

P3Tests p3Tests;
} // namespace
