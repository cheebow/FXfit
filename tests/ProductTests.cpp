// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit のテスト (JUCE UnitTest。CTest の fxfit_tests)。Kit のテスト補助 (cheebow/testing/...) を使う。
// 節 (仕様 §10.1 の ID。P1 で書いたもの):
//   - 識別子、パラメーターの表 (tests/expected_parameters.txt)、プリセット機能を持たないこと
//   - 読み込み (T02、T14 の読み込みの部分): WAV・AIFF、モノラル・ステレオ、失敗で前を保つ
//   - 終点 (T03〜T08、T10、T11、T18、T20): 内部の記録 (VoiceRecord) と、出力 (最後の音のサンプルと、その後の完全な無音、
//     末尾の既知の信号) の両方で確かめる (仕様 §10.1「末尾の無音やフェードだけから推定しない」)
//   - テンポの変化・停止・シーク (T12 の P1 の範囲)、試聴 (T19)、Stretch を鳴らさないこと (T09 の P1 の範囲)
//   - リアルタイム (確保なし。読み込み・状態の復元・Clear による入れ替えを含む)、読み込みと再生の同時実行 (T15 の P1 の範囲)
// 状態 (サンプルの埋め込み)、サンプルの受け渡しの寿命、画面は P2Tests.cpp。
// 終点の測定の結果は、ログ ("endpoint:" の行) に出す。
#include "TestSupport.h"
#include "ui/PluginEditor.h"

namespace
{
using namespace cheebow::audio::test;
using namespace fxfit_test;
using fxfit::Processor;
namespace ids = fxfit::ids;

struct ProductTests final : juce::UnitTest
{
    ProductTests() : juce::UnitTest ("FXfit", "fxfit") {}

    // 1 つのノートの終点を、内部の記録と出力の両方で確かめる。誤差 (サンプル) を返す
    long long checkEndpoint (Processor& p, double bpm, double rate, int lengthIndex, int num, int den, int noteAt,
                             std::vector<int> blocks, const juce::String& label)
    {
        setParameter (p, ids::length, (float) lengthIndex);
        const double qn = fxfit::lengthInQuarterNotes (lengthIndex, { num, den });
        const auto n = expectedLength (qn, bpm, rate);
        TestPlayHead head;
        head.bpm = bpm;
        head.numerator = num;
        head.denominator = den;
        Script s;
        s.sampleRate = rate;
        s.blocks = std::move (blocks);
        s.total = (int) (noteAt + n + 2048);
        const auto out = render (p, head, s, { noteOn (noteAt) });
        const auto& r = p.lastVoiceRecord();

        const long long internalError = (r.endBoundary - r.startSample) - n;
        const long long outputError = (lastSound (out) + 1 - noteAt) - n;
        expectEquals (r.startSample, (std::int64_t) noteAt, label + " start");
        expectEquals ((long long) firstSound (out), (long long) noteAt, label + " first sound");
        expect (std::abs (internalError) <= 1, label + " internal end error " + juce::String (internalError));
        expect (std::abs (outputError) <= 1, label + " output end error " + juce::String (outputError));
        expect (r.finishedAtEnd, label + " finished at its end");
        // 終点の後は完全な無音
        expectEquals (peakLevel (out.getReadPointer (0) + lastSound (out) + 1, s.total - lastSound (out) - 1), 0.0f, label + " silent after");
        return std::max (std::abs (internalError), std::abs (outputError));
    }

    void runTest() override
    {
        // 素材: 2 秒、48 kHz、モノラルの直線
        const auto rampFile = writeAudio ("ramp.wav", false, 1, 48000.0, 96000, 32, ramp (96000));

        beginTest ("Identifiers: as generated from plugin.json (never change them after a release)");
        {
            const bool dev = CHEEBOW_DEV_IDENTITY != 0;
            expectEquals (juce::String (JucePlugin_Name), juce::String (dev ? "FXfit Dev" : "FXfit"));
            expectEquals (fourCC (JucePlugin_PluginCode), juce::String (dev ? "Fxfd" : "Fxft"));
            expectEquals (fourCC (JucePlugin_ManufacturerCode), juce::String ("Chbw"));
            expectEquals (juce::String (JucePlugin_Manufacturer), juce::String ("CHEEBOW"));
            expectEquals (juce::String (fxfit::stateRoot), juce::String ("FXFIT_STATE"));
            expect (JucePlugin_IsSynth != 0 && JucePlugin_WantsMidiInput != 0);
        }

        beginTest ("Parameters: IDs, order, ranges, versionHint and choices are as recorded");
        {
            Processor processor;
            const auto dump = dumpParameters (processor);
            const juce::File expectedFile (FXFIT_EXPECTED_PARAMS);
            if (std::getenv ("FXFIT_UPDATE_EXPECTED") != nullptr)
            {
                expect (expectedFile.replaceWithText (dump, false, false, "\n"));
                logMessage ("wrote " + expectedFile.getFullPathName());
            }
            expect (expectedFile.existsAsFile(), "expected_parameters.txt is missing (run once with FXFIT_UPDATE_EXPECTED=1)");
            // 既定値 (default=) は、正規化した値から戻した float なので、末尾の桁がアーキテクチャーで違う (x86_64 で Gain の 0 dB が
            // 0.000000358)。正規化した値 (保存される値) は同じ。既定値だけを 5 桁に丸めて比べる (ほかの欄は文字どおり)
            const auto roundDefaults = [] (const juce::String& text)
            {
                juce::StringArray lines;
                lines.addLines (text);
                for (auto& line : lines)
                {
                    juce::StringArray fields;
                    fields.addTokens (line, "\t", "");
                    for (auto& f : fields)
                        if (f.startsWith ("default="))
                            f = "default=" + juce::String (f.fromFirstOccurrenceOf ("=", false, false).getDoubleValue(), 5);
                    line = fields.joinIntoString ("\t");
                }
                return lines.joinIntoString ("\n");
            };
            expectEquals (roundDefaults (dump), roundDefaults (expectedFile.loadFileAsString()));
            // 仕様 §5.3 の既定値
            expectEquals (parameterValue (processor, ids::length), 2.0f);  // 1 Bar
            expectEquals (parameterValue (processor, ids::mode), 2.0f);    // Original (P3 から。値 0 = Stretch、1 = Repitch は変えない)
            expectEquals (parameterValue (processor, ids::reverse), 0.0f);
            expectWithinAbsoluteError (parameterValue (processor, ids::gain), 0.0f, 1.0e-5f);
            expectWithinAbsoluteError (parameterValue (processor, ids::pitch), 0.0f, 1.0e-5f);
        }

        beginTest ("T01: without a sample (and after Clear) a Note On is silent");
        {
            Processor p;
            setRepitch (p);
            TestPlayHead head;
            Script s;
            auto out = render (p, head, s, { noteOn (100) });
            expectEquals (peakLevel (out.getReadPointer (0), s.total), 0.0f);
            expect (p.engineStatus().emptyTriggers.load() == 1);

            expect (load (p, rampFile));
            p.clearSample();
            head.restart();
            out = render (p, head, s, { noteOn (100) });
            expectEquals (peakLevel (out.getReadPointer (0), s.total), 0.0f);
            expectEquals (peakLevel (out.getReadPointer (1), s.total), 0.0f);
        }

        beginTest ("T02: WAV mono 16-bit and AIFF stereo 24-bit load and play; mono goes to both sides, stereo keeps its sides");
        {
            const auto wav = writeAudio ("mono16.wav", false, 1, 44100.0, 44100, 16, [] (int, std::int64_t f) { return 0.5f * std::sin ((float) f * 0.05f); });
            const auto aif = writeAudio ("stereo24.aiff", true, 2, 96000.0, 48000, 24, [] (int c, std::int64_t) { return c == 0 ? 0.5f : -0.25f; });
            Processor p;
            setRepitch (p);
            expect (load (p, wav));
            auto data = p.sample();
            expect (data != nullptr && data->numChannels() == 1 && data->frames == 44100 && data->sampleRate == 44100.0);
            expectEquals (p.loadStatus().fileName, juce::String ("mono16.wav"));
            TestPlayHead head;
            Script s;
            auto out = render (p, head, s, { noteOn (0) });
            expect (peakLevel (out.getReadPointer (0), s.total) > 0.3f);
            expectEquals (firstDifference (out.getReadPointer (0), out.getReadPointer (1), s.total), -1ll);

            expect (load (p, aif));
            data = p.sample();
            expect (data != nullptr && data->numChannels() == 2 && data->frames == 48000 && data->sampleRate == 96000.0);
            expect (p.selection() == fxfit::Selection { 0, 48000 }); // 新しいファイルの全体 (仕様 §4.2)
            head.restart();
            out = render (p, head, s, { noteOn (0) });
            expectWithinAbsoluteError (out.getSample (0, 10000), 0.5f, 1.0e-4f);
            expectWithinAbsoluteError (out.getSample (1, 10000), -0.25f, 1.0e-4f);
        }

        beginTest ("T14 (loading): broken, empty, unsupported and too long files are refused and the previous sample is kept");
        {
            Processor p;
            expect (load (p, rampFile));
            const auto before = p.sample();
            const auto check = [&] (const juce::File& f, const juce::String& what) {
                p.loadSample (f);
                expect (p.waitForLoads (20000));
                expect (p.loadStatus().error.isNotEmpty(), what + " gives an error");
                expect (p.sample() == before, what + " keeps the previous sample");
                expectEquals (p.loadStatus().fileName, juce::String ("ramp.wav"));
                logMessage (what + ": " + p.loadStatus().error);
            };
            const auto empty = scratch().getChildFile ("empty.wav");
            empty.replaceWithText ({});
            check (empty, "empty file");
            const auto garbage = scratch().getChildFile ("garbage.wav");
            garbage.replaceWithText ("RIFF this is not audio");
            check (garbage, "garbage");
            check (scratch().getChildFile ("missing.wav"), "missing file");
            check (writeAudio ("three.wav", false, 3, 48000.0, 4800, 16, [] (int, std::int64_t) { return 0.1f; }), "3 channels");
            check (writeAudio ("long.wav", false, 1, 4000.0, 4000 * 61, 16, [] (int, std::int64_t) { return 0.1f; }), "61 s");
            check (writeAudio ("big.wav", false, 2, 192000.0, 192000 * 45, 16, [] (int, std::int64_t) { return 0.0f; }), "over 64 MiB decoded");
            check (scratch(), "a folder");
        }

        beginTest ("T03: 120 BPM, 4/4, 2 Bars, 48 kHz ends 192,000 samples after the note (internal record and output)");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            setParameter (p, ids::length, 3.0f);
            TestPlayHead head;
            Script s;
            s.total = 200000;
            const auto out = render (p, head, s, { noteOn (0) });
            const auto& r = p.lastVoiceRecord();
            expectEquals (r.endBoundary - r.startSample, (std::int64_t) 192000);
            expectEquals (lastSound (out), 191999);
            expect (out.getSample (0, 191999) != 0.0f && out.getSample (0, 192000) == 0.0f);
            // 末尾の既知の信号: 終点の直前は、直線の終わり (1.0) を読んでいる (フェード 1 ms の手前で)
            expectWithinAbsoluteError (out.getSample (0, 191999 - 48), 1.0f, 0.002f);
            expectWithinAbsoluteError (r.lastSourceFrame, 96000.0 - 0.5, 0.5); // 範囲の最後のフレームを読んだ
            logMessage ("endpoint: T03 internal " + juce::String (r.endBoundary - r.startSample) + ", output last sound " + juce::String (lastSound (out)));
        }

        beginTest ("T04: BPM 60/90/120/180 x 44.1/48/96 kHz x every Length: the end is within 1 sample");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            long long worst = 0;
            int cases = 0;
            for (const double bpm : { 60.0, 90.0, 120.0, 180.0 })
                for (const double rate : { 44100.0, 48000.0, 96000.0 })
                    for (int length = 0; length < 6; ++length)
                    {
                        worst = std::max (worst, checkEndpoint (p, bpm, rate, length, 4, 4, 37, { 512 },
                                                                juce::String (bpm) + " BPM " + juce::String (rate) + " Hz L" + juce::String (length)));
                        ++cases;
                    }
            logMessage ("endpoint: T04 " + juce::String (cases) + " cases, worst error " + juce::String (worst) + " samples");
        }

        beginTest ("T05: note offset 0, 1 and the last sample of a block, with fixed and varying block sizes");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            long long worst = 0;
            for (const auto& blocks : std::vector<std::vector<int>> { { 512 }, { 1, 7, 64, 333, 1024 }, { 4096 }, { 32 } })
                for (const int at : { 0, 1, blocks[0] - 1, 511, 1023 })
                    for (const double bpm : { 97.0, 120.0, 143.7 })
                        worst = std::max (worst, checkEndpoint (p, bpm, 48000.0, 1, 4, 4, at, blocks,
                                                                "offset " + juce::String (at) + " blocks " + juce::String (blocks[0]) + " bpm " + juce::String (bpm)));
            logMessage ("endpoint: T05 worst error " + juce::String (worst) + " samples");

            // ブロックの切り方に関係なく、同じ音 (誤差は浮動小数の範囲)
            setParameter (p, ids::length, 1.0f);
            TestPlayHead h1, h2;
            Script a, b;
            a.total = b.total = 60000;
            a.blocks = { 512 };
            b.blocks = { 1, 7, 64, 333, 1024 };
            const auto o1 = render (p, h1, a, { noteOn (100) });
            const auto o2 = render (p, h2, b, { noteOn (100) });
            float diff = 0.0f;
            for (int i = 0; i < a.total; ++i)
                diff = std::max (diff, std::abs (o1.getSample (0, i) - o2.getSample (0, i)));
            expect (diff < 1.0e-5f, "block-size difference " + juce::String (diff));
            expectEquals (lastSound (o1), lastSound (o2));
        }

        beginTest ("T06: the length follows the time signature (3/4, 6/8, 4/4, 7/8)");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            expectEquals (fxfit::lengthInQuarterNotes (2, { 3, 4 }), 3.0);
            expectEquals (fxfit::lengthInQuarterNotes (2, { 6, 8 }), 3.0);
            expectEquals (fxfit::lengthInQuarterNotes (0, { 4, 4 }), 1.0); // 1/4 Bar = 1 拍 (4/4)
            expectEquals (fxfit::lengthInQuarterNotes (3, { 7, 8 }), 7.0);
            for (const auto sig : std::vector<std::pair<int, int>> { { 3, 4 }, { 6, 8 }, { 4, 4 }, { 7, 8 } })
                for (int length = 0; length < 6; ++length)
                    checkEndpoint (p, 120.0, 48000.0, length, sig.first, sig.second, 10, { 512 },
                                   juce::String (sig.first) + "/" + juce::String (sig.second) + " L" + juce::String (length));
        }

        beginTest ("T07: START/END: nothing outside the range is played, the length stays the same");
        {
            // 範囲の外は 0.9、中は 0.1 から 0.5 の直線
            const auto file = writeAudio ("regions.wav", false, 1, 48000.0, 48000, 32, [] (int, std::int64_t f) {
                return f < 10000 || f >= 30000 ? 0.9f : 0.1f + 0.4f * (float) (f - 10000) / 19999.0f;
            });
            Processor p;
            setRepitch (p);
            expect (load (p, file));
            expect (p.setSelection ({ 10000, 30000 }) == fxfit::Selection { 10000, 30000 });
            setParameter (p, ids::length, 0.0f); // 1/4 Bar = 0.5 s
            TestPlayHead head;
            Script s;
            s.total = 30000;
            const auto out = render (p, head, s, { noteOn (0) });
            expect (peakLevel (out.getReadPointer (0), s.total) <= 0.5f + 1.0e-4f, "nothing outside the range");
            expectEquals (lastSound (out), 23999);
            expectWithinAbsoluteError (out.getSample (0, 48), 0.1f, 0.001f);           // 始まり (フェードの後) は START
            expectWithinAbsoluteError (out.getSample (0, 23999 - 48), 0.5f, 0.002f);   // 終わりは END の直前

            // 選択範囲は直される: 逆転、範囲外、短すぎ
            expect (p.setSelection ({ 30000, 10000 }).length() >= 2);
            expect (p.setSelection ({ -5, 999999 }) == fxfit::Selection { 0, 48000 });
            expect (p.setSelection ({ 47999, 48000 }) == fxfit::Selection { 47998, 48000 });
        }

        beginTest ("T08: Reverse plays the range backwards and keeps the end");
        {
            const auto file = writeAudio ("rev.wav", false, 1, 48000.0, 48000, 32, [] (int, std::int64_t f) {
                return f < 10000 || f >= 30000 ? 0.9f : 0.1f + 0.4f * (float) (f - 10000) / 19999.0f;
            });
            Processor p;
            setRepitch (p);
            expect (load (p, file));
            p.setSelection ({ 10000, 30000 });
            setParameter (p, ids::reverse, 1.0f);
            setParameter (p, ids::length, 0.0f);
            TestPlayHead head;
            Script s;
            s.total = 30000;
            const auto out = render (p, head, s, { noteOn (0) });
            expect (peakLevel (out.getReadPointer (0), s.total) <= 0.5f + 1.0e-4f, "nothing outside the range");
            expectEquals (lastSound (out), 23999);
            expectWithinAbsoluteError (out.getSample (0, 48), 0.5f, 0.001f);           // 始まりは END の側
            expectWithinAbsoluteError (out.getSample (0, 23999 - 48), 0.1f, 0.002f);   // 終わりは START の側
            long long worst = 0;
            for (const double bpm : { 60.0, 120.0, 180.0 })
                for (int length = 0; length < 6; ++length)
                    worst = std::max (worst, checkEndpoint (p, bpm, 44100.0, length, 4, 4, 5, { 256 }, "reverse " + juce::String (bpm)));
            logMessage ("endpoint: T08 reverse worst error " + juce::String (worst) + " samples");
        }

        beginTest ("T09: Pitch changes neither Repitch nor Original (Pitch is for Stretch only; Stretch itself: P3 tests)");
        {
            Processor p;
            expect (load (p, rampFile));
            for (const float mode : { 1.0f, 2.0f })
            {
                setParameter (p, ids::mode, mode);
                setParameter (p, ids::pitch, 0.0f);
                TestPlayHead head;
                Script s;
                const auto plain = render (p, head, s, { noteOn (0) });
                setParameter (p, ids::pitch, 7.0f);
                head.restart();
                const auto pitched = render (p, head, s, { noteOn (0) });
                expect (peakLevel (plain.getReadPointer (0), s.total) > 0.1f);
                expectEquals (firstDifference (plain.getReadPointer (0), pitched.getReadPointer (0), s.total), -1ll);
            }
        }

        beginTest ("T10: Note Off (short or long) does not change the one-shot");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            TestPlayHead h0, h1, h2;
            Script s;
            s.total = 100000;
            const auto none = render (p, h0, s, { noteOn (10) });
            const auto shortOff = render (p, h1, s, { noteOn (10), noteOff (11) });
            const auto zeroVelocity = render (p, h2, s, { noteOn (10), { 20, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 0) } });
            expectEquals (firstDifference (none.getReadPointer (0), shortOff.getReadPointer (0), s.total), -1ll);
            expectEquals (firstDifference (none.getReadPointer (0), zeroVelocity.getReadPointer (0), s.total), -1ll);
            // ノート番号とベロシティは音を変えない
            TestPlayHead h3;
            const auto other = render (p, h3, s, { noteOn (10, 12, 0.1f) });
            expectEquals (firstDifference (none.getReadPointer (0), other.getReadPointer (0), s.total), -1ll);
        }

        beginTest ("T11: a new Note On retriggers (the old sound fades within 2 ms); several at one offset are one trigger");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            setParameter (p, ids::length, 1.0f); // 1/2 Bar = 1 s
            TestPlayHead h1, h2;
            Script s;
            s.total = 100000;
            const auto re = render (p, h1, s, { noteOn (0), noteOn (20000) });
            const auto& r = p.lastVoiceRecord();
            expectEquals (r.startSample, (std::int64_t) 20000);
            expectEquals (r.endBoundary, (std::int64_t) 68000);
            expectEquals (lastSound (re), 67999);
            const auto single = render (p, h2, s, { noteOn (20000) });
            float diff = 0.0f;
            for (int i = 20000 + 96 + 1; i < 68000; ++i) // 2 ms のフェードの後は、新しい音だけ
                diff = std::max (diff, std::abs (re.getSample (0, i) - single.getSample (0, i)));
            expect (diff < 1.0e-5f, "after the fade only the new sound: " + juce::String (diff));

            const auto before = p.engineStatus().triggers.load();
            TestPlayHead h3;
            render (p, h3, s, { noteOn (300, 60), noteOn (300, 64), noteOn (300, 67) });
            expect (p.engineStatus().triggers.load() == before + 1);
        }

        beginTest ("T12 (P1): tempo changes during a note: the end follows the host's position; stop, seek and loop end the sound");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            setParameter (p, ids::length, 3.0f); // 2 Bars = 8 拍
            // 1 秒ごとに 120 -> 150 -> 100 BPM。期待する終点: ホストの PPQ が 8 拍に届くサンプル (ブロックの PPQ から)
            TestPlayHead head;
            Script s;
            s.total = 300000;
            long long expected = -1;
            s.before = [&] (int start, int n, TestPlayHead& h) {
                if (start >= 48000) h.bpm = 150.0;
                if (start >= 96000) h.bpm = 100.0;
                const double qn = h.bpm / (60.0 * 48000.0);
                const double end = std::floor ((8.0 - h.ppq) / qn + 0.5);
                if (expected < 0 && end < n)
                    expected = start + (long long) end;
            };
            const auto out = render (p, head, s, { noteOn (0) });
            expectEquals ((long long) p.lastVoiceRecord().endBoundary, expected);
            expectEquals ((long long) lastSound (out) + 1, expected);
            expect (allFinite (out.getReadPointer (0), s.total));
            logMessage ("endpoint: T12 tempo change end at " + juce::String (expected));

            // シーク: 鳴っている途中で位置が飛ぶと、2 ms 以内に消える
            TestPlayHead seek;
            Script s2;
            s2.total = 100000;
            s2.before = [] (int start, int, TestPlayHead& h) { if (start == 20480) h.ppq = 100.0; };
            const auto cut = render (p, seek, s2, { noteOn (0) });
            expect (lastSound (cut) < 20480 + 96 + 1, "seek ends the sound");
            expect (! p.lastVoiceRecord().finishedAtEnd);

            // 停止
            TestPlayHead stop;
            s2.before = [] (int start, int, TestPlayHead& h) { if (start == 20480) h.playing = false; };
            const auto stopped = render (p, stop, s2, { noteOn (0) });
            expect (lastSound (stopped) < 20480 + 96 + 1, "stop ends the sound");

            // CC120 (All Sound Off) と CC123 (All Notes Off)
            for (const int cc : { 120, 123 })
            {
                TestPlayHead h;
                Script s3;
                s3.total = 60000;
                const auto o = render (p, h, s3, { noteOn (0), { 10000, juce::MidiMessage::controllerEvent (1, cc, 0) } });
                expect (lastSound (o) < 10000 + 96 + 1, "CC" + juce::String (cc));
            }
        }

        beginTest ("T18: material at another sample rate than the host plays its whole range in the set length");
        {
            for (const double sourceRate : { 22050.0, 44100.0, 96000.0, 192000.0 })
            {
                const auto frames = (std::int64_t) sourceRate; // 1 秒
                const auto file = writeAudio ("rate" + juce::String ((int) sourceRate) + ".wav", false, 1, sourceRate, frames, 32, ramp (frames));
                Processor p;
                setRepitch (p);
                expect (load (p, file));
                for (const double hostRate : { 44100.0, 48000.0, 96000.0 })
                {
                    checkEndpoint (p, 120.0, hostRate, 2, 4, 4, 3, { 512 }, "source " + juce::String (sourceRate) + " host " + juce::String (hostRate));
                    expectWithinAbsoluteError (p.lastVoiceRecord().lastSourceFrame, (double) frames, (double) frames / (2.0 * hostRate) + 1.0);
                }
            }
        }

        beginTest ("T19: Preview plays once at the host's tempo (or the last valid / 120 BPM) and a second press stops it");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            TestPlayHead none;
            none.available = false; // ホストの情報なし -> 120 BPM、4/4
            Script s;
            s.total = 100000;
            p.togglePreview();
            const auto out = render (p, none, s);
            expectEquals (lastSound (out), 95999); // 1 Bar at 120 BPM
            expect (! p.engineStatus().tempoFromHost.load());

            // ホストが 90 BPM を知らせた後で、情報がなくなる -> 90 BPM
            TestPlayHead host;
            host.bpm = 90.0;
            host.playing = false;
            Script s2;
            s2.total = 1024;
            render (p, host, s2);
            host.available = false;
            Script s3;
            s3.total = 200000;
            s3.prepare = false;
            p.togglePreview();
            const auto later = render (p, host, s3);
            expectEquals ((long long) lastSound (later) + 1, expectedLength (4.0, 90.0, 48000.0));

            // 2 回目で止まる
            TestPlayHead h;
            Script s4;
            s4.total = 40000;
            s4.before = [&] (int start, int, TestPlayHead&) { if (start == 0 || start == 10240) p.togglePreview(); };
            const auto stopped = render (p, h, s4);
            expect (lastSound (stopped) < 10240 + 96 + 1);
        }

        beginTest ("T20: invalid BPM and no time signature fall back to the last valid BPM / 120 and 4/4, without bad output");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            for (const double bad : { 0.0, -10.0, 5000.0, std::nan ("") })
            {
                TestPlayHead h;
                h.bpm = bad;
                h.hasTimeSig = false;
                h.playing = false; // 位置は自分で進める (NaN のテンポで PPQ を進めない)
                Script s;
                s.total = 100000;
                const auto out = render (p, h, s, { noteOn (0) });
                expect (allFinite (out.getReadPointer (0), s.total));
                expectEquals (lastSound (out), 95999, "BPM " + juce::String (bad));
                expect (! p.engineStatus().tempoFromHost.load() && ! p.engineStatus().timeSigFromHost.load());
            }
        }

        beginTest ("Gain: changes are smoothed while playing; -6 dB halves the output");
        {
            const auto file = writeAudio ("dc.wav", false, 1, 48000.0, 48000, 32, [] (int, std::int64_t) { return 0.5f; });
            Processor p;
            setRepitch (p);
            expect (load (p, file));
            setParameter (p, ids::length, 2.0f);
            TestPlayHead h;
            Script s;
            s.total = 90000;
            s.before = [&] (int start, int, TestPlayHead&) { if (start == 20480) setParameter (p, ids::gain, -6.0206f); };
            const auto out = render (p, h, s, { noteOn (0) });
            expectWithinAbsoluteError (out.getSample (0, 10000), 0.5f, 1.0e-5f);
            const float halved = 0.5f * juce::Decibels::decibelsToGain (parameterValue (p, ids::gain)); // -6.0 dB (刻み 0.1)
            expectWithinAbsoluteError (parameterValue (p, ids::gain), -6.0f, 1.0e-4f);
            expectWithinAbsoluteError (out.getSample (0, 20480 + 960 + 10), halved, 1.0e-5f);
            expect (maxAbsDelta (out.getReadPointer (0) + 20000, 3000) < 0.001f, "no step in the gain change");
        }

        beginTest ("Real time: the allocation measurement works (positive control); otherwise the next test is unchecked");
        expect (AllocationWatch::seesDirectHeapCalls(), "UNCHECKED: malloc_logger is not called - a direct malloc would not be seen");

        beginTest ("Real time: processBlock does not allocate (notes, retriggers, preview, CC, long SysEx, host tempo, sample swap by load, restore and Clear)");
        {
            Processor processor;
            setRepitch (processor);
            expect (load (processor, rampFile));
            TestPlayHead head;
            processor.setPlayHead (&head);
            processor.setRateAndBufferSizeDetails (48000.0, 256);
            processor.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            midi.ensureSize (4096);
            std::vector<juce::uint8> sysexBody (512, 0x22);
            const auto longSysEx = juce::MidiMessage::createSysExMessage (sysexBody.data(), (int) sysexBody.size());
            const auto other = writeAudio ("other.wav", false, 2, 44100.0, 20000, 16, ramp (20000));
            juce::MemoryBlock rampState;
            {
                Processor source;
                setRepitch (source);
                expect (load (source, rampFile));
                source.getStateInformation (rampState);
            }
            int allocations = 0;

            for (int block = 0; block < 600; ++block)
            {
                midi.clear();
                if (block % 10 == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 48 + block % 24, 0.7f), 3);
                if (block % 10 == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 50, 0.7f), 3);
                if (block % 10 == 5) midi.addEvent (juce::MidiMessage::noteOff (1, 48), 100);
                if (block % 37 == 0) midi.addEvent (juce::MidiMessage::controllerEvent (1, 120, 0), 200);
                if (block % 4 == 0) midi.addEvent (longSysEx, 3);
                if (block % 50 == 25) processor.togglePreview();
                if (block == 200) setParameter (processor, ids::reverse, 1.0f);
                if (block == 300) head.bpm = 173.0;
                if (block == 400) { processor.loadSample (other); processor.waitForLoads (20000); } // 入れ替え (ワーカー側は数えない)
                if (block == 450) processor.restoreState (rampState.getData(), rampState.getSize()); // 状態の復元による入れ替え
                if (block == 500) processor.setSelection ({ 100, 5000 });
                if (block == 550) processor.clearSample();
                if (block == 560) { processor.loadSample (rampFile); processor.waitForLoads (20000); }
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

        beginTest ("T15 (P1): loading while playing: the playing sound fades, the old sample is freed only after the audio thread let go");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            TestPlayHead head;
            p.setPlayHead (&head);
            p.prepareToPlay (48000.0, 512);
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
            p.processBlock (buffer, midi);
            midi.clear();
            expect (p.engineStatus().playing.load());

            const auto second = writeAudio ("second.wav", false, 1, 48000.0, 48000, 16, ramp (48000));
            expect (load (p, second));
            expect (p.retiredSampleCount() == 1); // 鳴っているボイスが持っている
            p.processBlock (buffer, midi);        // 入れ替わりを見てフェードする
            expect (! p.engineStatus().playing.load());
            for (int i = 0; i < 3; ++i) p.processBlock (buffer, midi);
            p.clearSample();                      // collect も走る
            expect (p.retiredSampleCount() <= 1); // ramp は解放され、second が退いたもの
            for (int i = 0; i < 3; ++i) p.processBlock (buffer, midi);
            p.prepareToPlay (48000.0, 512);       // 処理が止まっている間は全部解放
            expect (p.retiredSampleCount() == 0);

            // 読み込み・選択範囲の変更と、オーディオの処理を同時に (壊れない・止まらない。TSan は未実施)
            std::atomic<bool> running { true };
            std::thread loader ([&] {
                for (int i = 0; running.load() && i < 30; ++i)
                {
                    p.loadSample (i % 2 == 0 ? rampFile : second);
                    p.waitForLoads (20000);
                    p.setSelection ({ i * 100, 40000 - i * 100 });
                }
            });
            for (int i = 0; i < 3000; ++i)
            {
                if (i % 20 == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 7);
                p.processBlock (buffer, midi);
                midi.clear();
                expect (allFinite (buffer.getReadPointer (0), 512));
            }
            running = false;
            loader.join();
            p.setPlayHead (nullptr);
        }

        beginTest ("About: the logo opens it inside the editor; the version comes from the build; nothing is fetched until the button is pressed");
        {
            Processor processor;
            const auto before = [&processor] { juce::MemoryBlock b; processor.getStateInformation (b); return b; }();
            std::unique_ptr<juce::AudioProcessorEditor> created (processor.createEditor());
            auto* editor = dynamic_cast<fxfit::Editor*> (created.get());
            expect (editor != nullptr);
            if (editor == nullptr) return;
            namespace ui = cheebow::audio::ui;
            const auto info = fxfit::Editor::productInfo (juce::AudioProcessor::wrapperType_VST3);
            expect (info.id == "fxfit" && info.name == "FXfit" && info.format == "VST3");
            expectEquals (info.version, juce::String (JucePlugin_VersionString), "the version is the CMake project version");
            expect (info.kind != ui::BuildKind::release, "a development build never calls itself a release");
            expect (info.commit.isNotEmpty() && info.thirdParty.size() >= 3);
            // 製品ページとユーザーガイド (D-015。シリーズと同じ形の URL。許された場所の https だけ)
            expectEquals (info.productUrl, juce::String ("https://cheebow.info/AudioPlugins/fxfit/"));
            expectEquals (info.guideUrl, juce::String ("https://cheebow.info/AudioPlugins/fxfit/guide.html"));
            expect (ui::isAllowedLink (info.productUrl) && ui::isAllowedLink (info.guideUrl));
            expect (editor->headerForTests().logoButton().isVisible() && editor->headerForTests().logoButton().getTooltip() == "About FXfit");
            expect (! editor->aboutForTests().isOpen());

            auto fetches = std::make_shared<std::atomic<int>> (0);
            const auto slow = [fetches] (const juce::String&, int, int, ui::FetchCancel& cancel)
            {
                ++*fetches;
                for (int i = 0; i < 100 && ! cancel.cancelled(); ++i) juce::Thread::sleep (10);
                return ui::FetchResponse {};
            };
            editor->showAbout (slow);
            auto* panel = editor->aboutForTests().get();
            expect (panel != nullptr && fetches->load() == 0);
            if (panel == nullptr) return;
            expect (panel->updateResult().state == ui::UpdateState::notChecked);
            expect (panel->siteButton().isVisible() && panel->guideButton().isVisible(), "Product Site and User Guide are shown");
            const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), false, 2.0f);
            expect (fetches->load() == 0, "opening and drawing fetch nothing");
            if (const auto dir = juce::SystemStats::getEnvironmentVariable ("FXFIT_SNAPSHOT_DIR", {}); dir.isNotEmpty())
            {
                const auto file = juce::File (dir).getChildFile ("fxfit-about.png");
                file.deleteFile();
                juce::FileOutputStream stream (file);
                if (stream.openedOk()) juce::PNGImageFormat().writeImageToStream (image, stream);
            }

            // 公開情報の判定 (この製品の ID で)。公開情報にこの製品がなければ「情報がない」と答える
            const auto json = [] (const juce::String& version)
            {
                return juce::String (R"({"schemaVersion":1,"products":{"fxfit":{"name":"FXfit","version":")") + version
                     + R"(","releaseDate":"2027-01-01","minimumMacOS":"12.0","architectures":["arm64","x86_64"],)"
                       R"("productUrl":"https://cheebow.info/AudioPlugins/fxfit/","downloadUrl":"https://cheebow.info/AudioPlugins/fxfit/",)"
                       R"("releaseNotesUrl":"https://cheebow.info/AudioPlugins/fxfit/"}}})";
            };
            const ui::SystemInfo system { "14.0", "arm64" };
            expect (ui::evaluateVersions (json ("9.0.0"), info, system).state == ui::UpdateState::updateAvailable);
            expect (ui::evaluateVersions (json (info.version), info, system).state == ui::UpdateState::releaseOfThisVersion);
            expect (ui::evaluateVersions (R"({"schemaVersion":1,"products":{"other":{}}})", info, system).state == ui::UpdateState::productMissing);

            // 確認中に閉じても安全 (Escape、エディターを閉じる)。状態には触れない
            panel->checkNow();
            expect (panel->updateResult().state == ui::UpdateState::checking);
            expect (panel->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)) && ! editor->aboutForTests().isOpen());
            editor->showAbout (slow);
            if (auto* again = editor->aboutForTests().get()) again->checkNow();
            created.reset();
            const auto after = [&processor] { juce::MemoryBlock b; processor.getStateInformation (b); return b; }();
            expect (before == after, "About and the update check do not touch the state");
        }

        removeScratch();
    }
};

ProductTests productTests;
} // namespace
