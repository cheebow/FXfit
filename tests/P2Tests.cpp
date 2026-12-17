// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit の P2 のテスト (JUCE UnitTest。CTest の fxfit_tests):
//   - サンプルの受け渡しの寿命: オーディオスレッドが参照しているあいだ手放さない (ブロックの数でなく参照で決める)。スレッドの同時実行
//     (ThreadSanitizer・AddressSanitizer のビルドで実行する。docs/DEVELOPMENT.md)
//   - 状態 (T13・T14): サンプルの埋め込みの往復 (元のファイルを消しても)、サンプルなし、壊れた・切り詰めた・大きすぎる・食い違う状態
//     (古いサンプルを鳴らさず、無音とエラー)、大きさと時間
//   - 競合 (T15): 状態の復元と非同期の読み込み。Preview と MIDI。複数インスタンス (T17)。エディターの開閉 (T17)
//   - 画面: 共通 UI、Gain はヘッダーだけ、Length・Mode の SegmentedControl、波形 (列、印、ドロップ、空・読み込み中・エラー)、テンポ
// FXFIT_SNAPSHOT_DIR=<フォルダー>: 画面を PNG に書き出す。FXFIT_WRITE_FIXTURES=<フォルダー>: PluginLab の fixture の元にする
// 素の状態 (*.fxfitstate) を書き出す (tests/pluginlab/make_fixtures.py が、ホストの形式に包む)。
#include "TestSupport.h"
#include "plugin/StateContainer.h"
#include "ui/PluginEditor.h"

namespace
{
using namespace cheebow::audio::test;
using namespace fxfit_test;
using fxfit::Processor;
using fxfit::Selection;
namespace ids = fxfit::ids;
namespace pl = cheebow::audio::plugin;
namespace container = fxfit::container;

juce::MemoryBlock stateOf (Processor& p)
{
    juce::MemoryBlock m;
    p.getStateInformation (m);
    return m;
}

juce::String restore (Processor& p, const juce::MemoryBlock& m) { return p.restoreState (m.getData(), m.getSize()); }

std::string bytesOf (const juce::MemoryBlock& m) { return std::string (static_cast<const char*> (m.getData()), m.getSize()); }

juce::MemoryBlock blockOf (const std::string& s) { return juce::MemoryBlock (s.data(), s.size()); }

juce::MemoryBlock makeContainer (const juce::MemoryBlock& kit, const std::string& sample)
{
    juce::MemoryBlock out;
    out.setSize (static_cast<std::size_t> (container::sizeFor (kit.getSize(), sample.size())));
    container::write (static_cast<char*> (out.getData()), { static_cast<const char*> (kit.getData()), kit.getSize() },
                      { sample.data(), sample.size() });
    return out;
}

/** 状態の EXTRA の "sample" を書き換えた (または消した) 状態。sample を渡せば、サンプルの区画も差し替える。 */
juce::MemoryBlock editedState (const juce::MemoryBlock& state, const std::function<void (juce::var& extra)>& edit,
                               const std::string* sample = nullptr)
{
    const auto parsed = container::parse ({ static_cast<const char*> (state.getData()), state.getSize() });
    jassert (parsed.ok);
    auto decoded = pl::decodeState (fxfit::stateFormat(), parsed.kitState.data(), static_cast<int> (parsed.kitState.size()));
    jassert (decoded.ok);
    auto snapshot = decoded.snapshot;
    auto extra = juce::JSON::parse (juce::JSON::toString (snapshot.extra)); // 深い複製
    edit (extra);
    snapshot.extra = extra;
    const auto kit = pl::encodeState (fxfit::stateFormat(), snapshot);
    return makeContainer (kit, sample != nullptr ? *sample : std::string (parsed.sample.begin(), parsed.sample.end()));
}

void setInfo (juce::var& extra, const char* key, const juce::var& value)
{
    if (auto* o = extra["sample"].getDynamicObject())
        o->setProperty (key, value);
}

juce::var infoOf (const juce::MemoryBlock& state)
{
    juce::var extra;
    editedState (state, [&extra] (juce::var& e) { extra = e; });
    return extra["sample"];
}

void putU64 (std::string& s, std::size_t at, std::uint64_t v)
{
    for (int i = 0; i < 8; ++i)
        s[at + static_cast<std::size_t> (i)] = static_cast<char> ((v >> (8 * i)) & 0xff);
}

// PluginLab の fixture の素材: 前半が無音、後半が 0.5 (16 ビットで正確に表せる値)
Generator step (std::int64_t frames)
{
    return [frames] (int, std::int64_t f) { return f < frames / 2 ? 0.0f : 0.5f; };
}

/** 素の SampleData (スレッドの試験用)。全部のフレームが value。 */
std::shared_ptr<const fxfit::SampleData> constantSample (std::uint64_t serial, std::int64_t frames, float value)
{
    auto d = std::make_shared<fxfit::SampleData>();
    d->frames = frames;
    d->sampleRate = 48000.0;
    d->serial = serial;
    d->channels.assign (1, std::vector<float> (static_cast<std::size_t> (frames), value));
    return d;
}

struct P2Tests final : juce::UnitTest
{
    P2Tests() : juce::UnitTest ("FXfit P2", "fxfit") {}

    void expectSilentNote (Processor& p, const juce::String& what)
    {
        TestPlayHead head;
        Script s;
        s.total = 20000;
        const auto out = render (p, head, s, { noteOn (100) });
        expectEquals (peakLevel (out.getReadPointer (0), s.total), 0.0f, what + ": silent");
        expectEquals (peakLevel (out.getReadPointer (1), s.total), 0.0f, what + ": silent (right)");
    }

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

    void runTest() override
    {
        const auto rampFile = writeAudio ("ramp.wav", false, 1, 48000.0, 96000, 32, ramp (96000));
        const auto stereoFile = writeAudio ("stereo.aiff", true, 2, 44100.0, 88200, 24, [] (int c, std::int64_t f) {
            return (c == 0 ? 0.6f : 0.3f) * std::sin (static_cast<float> (f) * 0.002f) * std::exp (-static_cast<float> (f) / 30000.0f);
        });

        // ---------------------------------------------------------------------------------------------------------
        beginTest ("Handoff: a replaced sample is kept while a voice still refers to it, for any number of blocks");
        {
            fxfit::SampleHandoff h;
            auto a = constantSample (1, 1000, 0.1f);
            const std::weak_ptr<const fxfit::SampleData> weakA = a;
            h.publish (std::move (a), { 0, 1000 });
            const auto view = h.beginBlock();
            expect (view.sample != nullptr && view.selection == Selection { 0, 1000 });
            h.endBlock (view.sample, nullptr); // ボイスが A を持つ

            h.publish (constantSample (2, 500, 0.2f), { 0, 500 }); // A は退く
            for (int block = 0; block < 200; ++block)
            {
                const auto v = h.beginBlock();
                expect (v.sample != nullptr && v.sample->serial == 2);
                h.endBlock (weakA.lock().get(), nullptr); // まだ A を鳴らしている (フェードの途中など)
                h.collect();
            }
            expect (! weakA.expired(), "kept while referred to, after 200 blocks");
            expectEquals ((int) h.retiredCount(), 1);

            h.beginBlock();
            h.endBlock (nullptr, nullptr); // ボイスが手放した。前の組には A が残る
            h.collect();
            expect (! weakA.expired(), "kept until the previous pair is rewritten");
            h.beginBlock();
            h.endBlock (nullptr, nullptr);
            h.collect();
            expect (weakA.expired(), "released once no slot refers to it");
            expectEquals ((int) h.retiredCount(), 0);
        }

        beginTest ("Handoff: the sample checked at the start of a block is kept if it is replaced before the block ends");
        {
            fxfit::SampleHandoff h;
            auto b = constantSample (3, 100, 0.3f);
            const std::weak_ptr<const fxfit::SampleData> weakB = b;
            h.publish (std::move (b), { 10, 90 });
            const auto view = h.beginBlock(); // このブロックは B を使う
            h.publish (constantSample (4, 100, 0.4f), { 0, 100 });
            h.collect();
            expect (! weakB.expired(), "in use by the running block");
            expectEquals (view.sample->channel (0)[50], 0.3f); // まだ読める
            h.endBlock (nullptr, nullptr);
            const auto next = h.beginBlock();
            expect (next.sample != nullptr && next.sample->serial == 4 && next.selection == Selection { 0, 100 });
            h.collect();
            expect (weakB.expired(), "released after the block that used it");

            // 範囲は、その範囲を持つサンプルとだけ組になる
            h.setSelection ({ 20, 30 });
            const auto withSel = h.beginBlock();
            expect (withSel.selection == Selection { 20, 30 });
            h.endBlock (nullptr, nullptr);
            h.publish (nullptr, {});
            const auto empty = h.beginBlock();
            expect (empty.sample == nullptr);
            h.endBlock (nullptr, nullptr);
            h.audioIdle();
            expectEquals ((int) h.retiredCount(), 0);
        }

        beginTest ("Handoff (threads): replacing, clearing and re-selecting while the audio thread reads and holds samples");
        {
            // オーディオスレッドの代わりが、毎ブロック全部のフレームを読み、ときどき数ブロックのあいだ持ち続ける。
            // 書き手は入れ替え・空にする・範囲の変更を続ける。解放の後の読み取りは AddressSanitizer が、競合は ThreadSanitizer が見つける
            fxfit::SampleHandoff h;
            std::atomic<bool> running { true };
            std::atomic<int> mismatches { 0 }, blocks { 0 };
            std::thread audio ([&] {
                const fxfit::SampleData* held = nullptr;
                int holdFor = 0;
                while (running.load (std::memory_order_relaxed))
                {
                    const auto v = h.beginBlock();
                    if (v.sample != nullptr)
                    {
                        const float expected = static_cast<float> (v.sample->serial % 1000) / 1000.0f;
                        float sum = 0.0f;
                        for (std::int64_t i = 0; i < v.sample->frames; ++i)
                            sum += v.sample->channel (0)[i] - expected;
                        if (std::abs (sum) > 0.0f || v.selection.end > v.sample->frames || v.selection.start < 0)
                            mismatches.fetch_add (1);
                        if (held == nullptr && (v.sample->serial % 3) == 0)
                        {
                            held = v.sample;
                            holdFor = 5;
                        }
                    }
                    if (held != nullptr)
                    {
                        if (std::abs (held->channel (0)[0] - static_cast<float> (held->serial % 1000) / 1000.0f) > 0.0f)
                            mismatches.fetch_add (1);
                        if (--holdFor <= 0)
                            held = nullptr;
                    }
                    h.endBlock (held, nullptr);
                    blocks.fetch_add (1, std::memory_order_relaxed);
                }
                h.endBlock (nullptr, nullptr);
                h.endBlock (nullptr, nullptr);
            });
            std::uint64_t serial = 10;
            for (int i = 0; i < 4000; ++i)
            {
                ++serial;
                const auto frames = static_cast<std::int64_t> (64 + (i * 37) % 2000);
                if (i % 11 == 0)
                    h.publish (nullptr, {});
                else
                    h.publish (constantSample (serial, frames, static_cast<float> (serial % 1000) / 1000.0f), { 0, frames });
                if (i % 3 == 0)
                    h.setSelection ({ i % 50, 60 + i % 1000 });
                if (i % 5 == 0)
                    h.collect();
            }
            while (blocks.load() < 2000)
                std::this_thread::yield();
            running = false;
            audio.join();
            h.collect();
            expectEquals (mismatches.load(), 0);
            // 残ってよいのは、最後のブロックが確かめたもの (欄 1) だけ。処理が止まったと分かれば手放す
            expect (h.retiredCount() <= 1);
            h.audioIdle();
            expectEquals ((int) h.retiredCount(), 0);
            logMessage ("handoff: " + juce::String (blocks.load()) + " blocks, contention fallbacks " + juce::String ((juce::int64) h.contention()));
        }

        // ---------------------------------------------------------------------------------------------------------
        beginTest ("T13: the state embeds the sample: it restores after the file is deleted, with START/END and all parameters, bit-exact");
        {
            const auto file = writeAudio ("moved.wav", false, 2, 48000.0, 48000, 24, [] (int c, std::int64_t f) {
                return (c == 0 ? 0.4f : -0.2f) * std::sin (static_cast<float> (f) * 0.01f);
            });
            Processor a;
            setRepitch (a);
            expect (load (a, file));
            a.setSelection ({ 1234, 40000 });
            setParameter (a, ids::length, 1.0f);
            setParameter (a, ids::reverse, 1.0f);
            setParameter (a, ids::gain, -3.0f);
            setParameter (a, ids::pitch, 4.0f);
            const auto saved = stateOf (a);
            const auto original = a.sample();
            expect (file.deleteFile(), "the original file is deleted");

            Processor b;
            expectEquals (restore (b, saved), juce::String());
            const auto restored = b.sample();
            expect (restored != nullptr);
            if (restored == nullptr) return;
            expect (restored->originalBytes == original->originalBytes, "the same file bytes");
            expectEquals (juce::String (restored->sha256), juce::String (original->sha256));
            expect (restored->channels == original->channels, "the same decoded audio");
            expectEquals (juce::String::fromUTF8 (restored->fileName.c_str()), juce::String ("moved.wav"));
            expect (b.selection() == Selection { 1234, 40000 });
            for (const char* id : { ids::length, ids::mode, ids::reverse, ids::gain, ids::pitch })
                expectWithinAbsoluteError (parameterValue (b, id), parameterValue (a, id), 1.0e-4f);
            expectEquals (b.loadStatus().fileName, juce::String ("moved.wav"));
            expect (b.loadStatus().error.isEmpty());

            TestPlayHead h1, h2;
            Script s;
            s.total = 60000;
            const auto outA = render (a, h1, s, { noteOn (77) });
            const auto outB = render (b, h2, s, { noteOn (77) });
            expect (peakLevel (outA.getReadPointer (0), s.total) > 0.1f);
            expectEquals (firstDifference (outA.getReadPointer (0), outB.getReadPointer (0), s.total), -1ll);
            expectEquals (firstDifference (outA.getReadPointer (1), outB.getReadPointer (1), s.total), -1ll);

            // 保存し直しても同じバイト列
            expect (stateOf (b) == saved, "saving the restored state gives the same bytes");
        }

        beginTest ("T13: a state without a sample restores to no sample, and removes a loaded one");
        {
            Processor empty;
            setRepitch (empty);
            setParameter (empty, ids::length, 5.0f);
            const auto saved = stateOf (empty);
            const auto parsed = container::parse ({ static_cast<const char*> (saved.getData()), saved.getSize() });
            expect (parsed.ok && parsed.sample.empty());

            Processor p;
            expect (load (p, rampFile));
            expectEquals (restore (p, saved), juce::String());
            expect (p.sample() == nullptr);
            expect (p.loadStatus().error.isEmpty() && p.loadStatus().fileName.isEmpty());
            expectEquals (parameterValue (p, ids::length), 5.0f);
            expectSilentNote (p, "no sample");
        }

        beginTest ("T14 (state): damaged, truncated, too large or inconsistent states: the old sample is not played; silence and an error");
        {
            Processor source;
            setRepitch (source);
            setParameter (source, ids::reverse, 1.0f);
            expect (load (source, rampFile));
            source.setSelection ({ 100, 90000 });
            const auto good = stateOf (source);
            const auto goodBytes = bytesOf (good);
            const auto other = writeAudio ("other.wav", false, 1, 48000.0, 48000, 16, [] (int, std::int64_t) { return 0.7f; });

            std::vector<std::pair<juce::String, juce::MemoryBlock>> cases;
            cases.push_back ({ "garbage", blockOf ("this is not a state at all") });
            cases.push_back ({ "only the magic", blockOf ("FXFT") });
            cases.push_back ({ "truncated by one byte", blockOf (goodBytes.substr (0, goodBytes.size() - 1)) });
            cases.push_back ({ "one byte too many", blockOf (goodBytes + "x") });
            {
                auto v = goodBytes;
                v[4] = 2;
                cases.push_back ({ "a newer container version", blockOf (v) });
            }
            {
                auto v = goodBytes;
                putU64 (v, 8, 0xffffffffffffull);
                cases.push_back ({ "a huge parameter section claimed", blockOf (v) });
            }
            {
                // サンプルの区画の長さを上限 + 1 と申告する (中身は付けない): 確保せずに断る
                const auto parsed = container::parse ({ goodBytes.data(), goodBytes.size() });
                std::string v (goodBytes.data(), container::headerBytes + parsed.kitState.size() + container::sampleLengthBytes);
                putU64 (v, container::headerBytes + parsed.kitState.size(), container::maxSampleBytes + 1);
                cases.push_back ({ "a sample over the limit claimed", blockOf (v) });
            }
            {
                auto v = goodBytes;
                v[v.size() - 3] = static_cast<char> (v[v.size() - 3] ^ 0x55); // 音声のデータの中
                cases.push_back ({ "a changed audio byte (checksum)", blockOf (v) });
            }
            cases.push_back ({ "another checksum", editedState (good, [] (juce::var& e) { setInfo (e, "sha256", juce::String::repeatedString ("ab", 32)); }) });
            cases.push_back ({ "a wrong frame count", editedState (good, [] (juce::var& e) { setInfo (e, "frames", (juce::int64) 96001); }) });
            cases.push_back ({ "a wrong channel count", editedState (good, [] (juce::var& e) { setInfo (e, "channels", 2); }) });
            cases.push_back ({ "a wrong sample rate", editedState (good, [] (juce::var& e) { setInfo (e, "sampleRate", 44100.0); }) });
            cases.push_back ({ "a wrong byte count", editedState (good, [] (juce::var& e) { setInfo (e, "bytes", (juce::int64) 12); }) });
            cases.push_back ({ "END after the last frame", editedState (good, [] (juce::var& e) { setInfo (e, "end", (juce::int64) 96001); }) });
            cases.push_back ({ "START equal to END", editedState (good, [] (juce::var& e) { setInfo (e, "start", (juce::int64) 90000); }) });
            cases.push_back ({ "a negative START", editedState (good, [] (juce::var& e) { setInfo (e, "start", (juce::int64) -1); }) });
            cases.push_back ({ "a non-numeric field", editedState (good, [] (juce::var& e) { setInfo (e, "frames", "many"); }) });
            cases.push_back ({ "sample information that is not an object", editedState (good, [] (juce::var& e) {
                                   e.getDynamicObject()->setProperty ("sample", 5);
                               }) });
            cases.push_back ({ "audio data without its information", editedState (good, [] (juce::var& e) {
                                   e.getDynamicObject()->removeProperty ("sample");
                               }) });
            {
                const std::string none;
                cases.push_back ({ "information without audio data", editedState (good, [] (juce::var&) {}, &none) });
            }
            {
                const std::string notAudio = "RIFF....WAVEthis is not audio data at all";
                cases.push_back ({ "data that is not audio (with a matching checksum)", editedState (good, [&] (juce::var& e) {
                                       setInfo (e, "sha256", juce::String (fxfit::sha256Of (notAudio)));
                                       setInfo (e, "bytes", (juce::int64) notAudio.size());
                                   }, &notAudio) });
            }
            {
                // パラメーターの部分 (Kit の状態) が壊れている
                const auto parsed = container::parse ({ goodBytes.data(), goodBytes.size() });
                std::string kit (parsed.kitState.begin(), parsed.kitState.end());
                kit[kit.size() / 2] = '\x01';
                cases.push_back ({ "damaged parameters", makeContainer (blockOf (kit), std::string (parsed.sample.begin(), parsed.sample.end())) });
            }

            for (const auto& [what, state] : cases)
            {
                Processor p;
                setRepitch (p);
                expect (load (p, other)); // 古いサンプル: 鳴ってはいけない
                const auto error = restore (p, state);
                expect (error.isNotEmpty(), what + ": an error");
                expect (p.sample() == nullptr, what + ": the old sample is removed");
                expectEquals (p.loadStatus().error, error, what + ": the error is shown");
                expect (p.loadStatus().fileName.isEmpty(), what + ": no file name");
                expectSilentNote (p, what);
                logMessage ("state " + what + ": " + error);
            }

            // サンプルだけが壊れていれば、パラメーターは適用する (サンプルは無音)
            {
                Processor p;
                expect (load (p, other));
                auto v = goodBytes;
                v[v.size() - 3] = static_cast<char> (v[v.size() - 3] ^ 0x55);
                expect (restore (p, blockOf (v)).isNotEmpty());
                expectEquals (parameterValue (p, ids::reverse), 1.0f);
                expectEquals (parameterValue (p, ids::mode), 1.0f);
            }
            // 正しい状態なら直る
            {
                Processor p;
                expect (restore (p, blockOf ("garbage")).isNotEmpty());
                expectEquals (restore (p, good), juce::String());
                expect (p.sample() != nullptr && p.loadStatus().error.isEmpty());
            }
            // 空の状態 (0 バイト) は何も変えない
            {
                Processor p;
                expect (load (p, other));
                const auto before = p.sample();
                expectEquals (p.restoreState (nullptr, 0), juce::String());
                expect (p.sample() == before);
            }
        }

        beginTest ("T14 (state): START/END that cannot fit the saved frame count are refused before the audio is copied, hashed or decoded");
        {
            Processor source;
            expect (load (source, rampFile));
            source.setSelection ({ 100, 90000 });
            const auto good = stateOf (source);
            const auto frames = (juce::int64) infoOf (good)["frames"];
            expect (frames > 1000);
            const auto other = writeAudio ("other-range.wav", false, 1, 48000.0, 4800, 16, [] (int, std::int64_t) { return 0.7f; });
            // 音声のデータも壊れている (チェックサムが合わない)。範囲を先に見れば、その理由は START/END になる
            const std::string garbage (4096, 'x');
            const auto rangeOnly = [&] (juce::int64 start, juce::int64 end) {
                return editedState (good, [&] (juce::var& e) {
                    setInfo (e, "start", start);
                    setInfo (e, "end", end);
                    setInfo (e, "bytes", (juce::int64) garbage.size());
                }, &garbage);
            };
            const std::pair<juce::String, std::pair<juce::int64, juce::int64>> refused[] {
                { "a negative START", { -1, 1000 } },
                { "a negative END", { 0, -5 } },
                { "END before START", { 2000, 1000 } },
                { "END one past the last frame", { 0, frames + 1 } },
                { "a huge END", { 0, (juce::int64) 999999999999999999LL } },
                { "one frame (below the minimum width)", { 500, 501 } },
                { "START equal to END", { 500, 500 } },
            };
            for (const auto& [what, range] : refused)
            {
                Processor p;
                expect (load (p, other));
                const auto error = restore (p, rangeOnly (range.first, range.second));
                expect (error.contains ("START/END are out of range"), what + ": " + error);
                expect (p.sample() == nullptr, what + ": the old sample is removed");
                expectEquals (p.loadStatus().error, error);
                expectSilentNote (p, what);
            }

            // 範囲の端と最小の幅は受け付け、保存し直しても同じ (音声は正しいもの)
            for (const auto [start, end] : { std::pair<juce::int64, juce::int64> { 0, frames }, std::pair<juce::int64, juce::int64> { frames - 2, frames },
                                             std::pair<juce::int64, juce::int64> { 0, 2 }, std::pair<juce::int64, juce::int64> { 1000, 1002 } })
            {
                const auto what = juce::String (start) + ".." + juce::String (end);
                Processor p;
                expectEquals (restore (p, editedState (good, [&] (juce::var& e) { setInfo (e, "start", start); setInfo (e, "end", end); })), juce::String(), what);
                expect (p.sample() != nullptr && p.selection() == Selection { start, end }, what);
                Processor q;
                expectEquals (restore (q, stateOf (p)), juce::String(), what + " again");
                expect (q.selection() == Selection { start, end }, what + " again");
                expectEquals ((juce::int64) infoOf (stateOf (q))["start"], start);
                expectEquals ((juce::int64) infoOf (stateOf (q))["end"], end);
            }
        }

        beginTest ("State: size and time for a 60 s stereo 24-bit 48 kHz sample; the limits match the loading limits");
        {
            expect (container::maxSampleBytes == static_cast<std::uint64_t> (fxfit::limits::maxFileBytes),
                    "any file that can be loaded fits into the state");
            const auto big = writeAudio ("sixty.wav", false, 2, 48000.0, 48000 * 60, 24, [] (int c, std::int64_t f) {
                return 0.3f * std::sin (static_cast<float> (f) * (c == 0 ? 0.013f : 0.017f));
            });
            Processor a;
            setRepitch (a);
            expect (load (a, big));
            auto t0 = juce::Time::getMillisecondCounterHiRes();
            const auto saved = stateOf (a);
            const auto saveMs = juce::Time::getMillisecondCounterHiRes() - t0;
            Processor b;
            t0 = juce::Time::getMillisecondCounterHiRes();
            expectEquals (restore (b, saved), juce::String());
            const auto restoreMs = juce::Time::getMillisecondCounterHiRes() - t0;
            expect (b.sample() != nullptr && b.sample()->channels == a.sample()->channels);
            const auto fileBytes = big.getSize();
            expect ((juce::int64) saved.getSize() - fileBytes < 2048, "the state is the file plus a small header");
            logMessage ("state size: file " + juce::String (fileBytes) + " bytes, state " + juce::String ((juce::int64) saved.getSize())
                        + " bytes, save " + juce::String (saveMs, 1) + " ms, restore " + juce::String (restoreMs, 1) + " ms");
            big.deleteFile();
        }

        // ---------------------------------------------------------------------------------------------------------
        beginTest ("T15 (state and loading): a restore discards loads in flight; a load asked for after a restore wins");
        {
            const auto slow = writeAudio ("slow.wav", false, 2, 48000.0, 48000 * 20, 24, ramp (48000 * 20)); // 読むのに時間がかかる
            Processor source;
            setRepitch (source);
            expect (load (source, rampFile));
            const auto saved = stateOf (source);

            int restoredWins = 0;
            for (int i = 0; i < 12; ++i)
            {
                Processor p;
                p.loadSample (slow);
                if (i % 3 == 1) juce::Thread::sleep (i); // 読み込みが先に終わる場合も
                expectEquals (restore (p, saved), juce::String());
                expect (p.waitForLoads (60000));
                const auto s = p.sample();
                if (s != nullptr && juce::String::fromUTF8 (s->fileName.c_str()) == "ramp.wav" && p.loadStatus().fileName == "ramp.wav")
                    ++restoredWins;
                expect (! p.loadStatus().loading);
            }
            expectEquals (restoredWins, 12, "the restored sample is never replaced by an older load");

            Processor p;
            expectEquals (restore (p, saved), juce::String());
            expect (load (p, stereoFile));
            expectEquals (p.loadStatus().fileName, juce::String ("stereo.aiff"));
            slow.deleteFile();
        }

        beginTest ("Preview and MIDI: a Note On in the same block as Preview wins; Preview stops a sound started by MIDI");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            TestPlayHead head;
            Script s;
            s.total = 4096;
            s.blocks = { 512 };
            const auto before = p.engineStatus().triggers.load();
            s.before = [&] (int start, int, TestPlayHead&) { if (start == 0) p.togglePreview(); };
            render (p, head, s, { noteOn (100) });
            expectEquals ((long long) p.lastVoiceRecord().startSample, 100ll);
            expect (p.engineStatus().triggers.load() == before + 2);

            TestPlayHead h2;
            Script s2;
            s2.total = 40000;
            s2.before = [&] (int start, int, TestPlayHead&) { if (start == 10240) p.togglePreview(); };
            const auto out = render (p, h2, s2, { noteOn (0) });
            expect (lastSound (out) < 10240 + 96 + 1, "Preview stops the MIDI sound");
            expect (! p.engineStatus().playing.load());
        }

        beginTest ("T17: several instances keep their own samples and sound the same when processed at once on separate threads");
        {
            const auto dc = writeAudio ("dc.wav", false, 1, 48000.0, 48000, 16, [] (int, std::int64_t) { return 0.25f; });
            Processor a, b, c;
            setRepitch (a);
            setRepitch (b);
            expect (load (a, rampFile));
            expect (load (b, dc));
            expect (load (c, stereoFile));
            const auto stateC = stateOf (c);
            Script s;
            s.total = 120000;
            const std::vector<Midi> notes { noteOn (10), noteOn (50000) };
            TestPlayHead ra, rb;
            const auto refA = render (a, ra, s, notes);
            const auto refB = render (b, rb, s, notes);

            juce::AudioBuffer<float> outA, outB;
            std::atomic<bool> busy { true };
            std::thread ta ([&] { TestPlayHead h; outA = render (a, h, s, notes); });
            std::thread tb ([&] { TestPlayHead h; outB = render (b, h, s, notes); });
            std::thread tc ([&] { // 3 つ目は読み込み・復元・Clear を続ける
                for (int i = 0; busy.load() && i < 40; ++i)
                {
                    if (i % 3 == 0) c.restoreState (stateC.getData(), stateC.getSize());
                    else if (i % 3 == 1) { c.loadSample (rampFile); c.waitForLoads (20000); }
                    else c.clearSample();
                }
            });
            ta.join();
            tb.join();
            busy = false;
            tc.join();
            expectEquals (firstDifference (refA.getReadPointer (0), outA.getReadPointer (0), s.total), -1ll);
            expectEquals (firstDifference (refB.getReadPointer (0), outB.getReadPointer (0), s.total), -1ll);
            expectEquals (juce::String::fromUTF8 (a.sample()->fileName.c_str()), juce::String ("ramp.wav"));
            expectEquals (juce::String::fromUTF8 (b.sample()->fileName.c_str()), juce::String ("dc.wav"));
        }

        beginTest ("T17: opening and closing the editor while the audio thread plays and samples are loaded, restored and cleared");
        {
            Processor p;
            setRepitch (p);
            expect (load (p, rampFile));
            const auto saved = stateOf (p);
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
                    if (block % 25 == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 5);
                    p.processBlock (buffer, midi);
                    if (! allFinite (buffer.getReadPointer (0), 256)) nonFinite.fetch_add (1);
                    std::this_thread::sleep_for (std::chrono::microseconds (200));
                }
            });
            std::thread loader ([&] {
                for (int i = 0; running.load(); ++i)
                {
                    if (i % 3 == 0) p.restoreState (saved.getData(), saved.getSize());
                    else if (i % 3 == 1) { p.loadSample (stereoFile); p.waitForLoads (20000); }
                    else p.clearSample();
                    std::this_thread::sleep_for (std::chrono::milliseconds (2));
                }
            });
            for (int i = 0; i < 40; ++i)
            {
                std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
                auto* e = dynamic_cast<fxfit::Editor*> (editor.get());
                expect (e != nullptr);
                if (e == nullptr) break;
                e->refreshForTests();
                e->createComponentSnapshot (e->getLocalBounds(), false, 1.0f); // 描画 (サンプルを持つ)
                if (i % 2 == 0) e->setSize (fxfit::Editor::baseWidth * 3 / 2, fxfit::Editor::baseHeight * 3 / 2);
                e->refreshForTests();
                e->createComponentSnapshot (e->getLocalBounds(), false, 1.0f);
            }
            running = false;
            audio.join();
            loader.join();
            p.releaseResources();
            expectEquals (nonFinite.load(), 0);
            expectEquals ((int) p.retiredSampleCount(), 0);
        }

        // ---------------------------------------------------------------------------------------------------------
        beginTest ("Editor: Kit UI, no preset controls, Gain only in the header, Length and Mode as segmented controls (Mode: P3 order)");
        {
            Processor processor;
            std::unique_ptr<juce::AudioProcessorEditor> created (processor.createEditor());
            auto* editor = dynamic_cast<fxfit::Editor*> (created.get());
            expect (editor != nullptr);
            if (editor == nullptr) return;
            using fxfit::Editor;
            expectEquals (editor->getWidth(), Editor::baseWidth);
            expect (editor->isResizable());
            expect (cheebow::audio::ui::themeOf (editor->contentForTests()).accent == Editor::theme().accent);
            expect (editor->headerForTests().presetNameBounds().isEmpty());
            // 製品名が出る幅 (Kit は、マークと間の 44 px を除いた場所が 60 px を超えるときだけ描く)。製品版・Dev 版の両方
            expect (Editor::logoAreaWidth (false) - 44 > 60 && Editor::logoAreaWidth (true) - 44 > 60 + 40);
            expectEquals (editor->headerForTests().logoBounds().getWidth(), Editor::logoAreaWidth (CHEEBOW_DEV_IDENTITY != 0));
            expect (! editor->headerForTests().presetNameButton().isVisible());
            expect (editor->headerForTests().outputSlider() != nullptr, "Gain is the header's OUT");

            // 画面の中のスライダーは Fade In と Pitch だけ (Gain を重ねて置かない)
            int sliders = 0;
            std::function<void (juce::Component&)> count = [&] (juce::Component& c) {
                if (&c == &editor->headerForTests()) return;
                if (dynamic_cast<juce::Slider*> (&c) != nullptr) ++sliders;
                for (auto* child : c.getChildren()) count (*child);
            };
            count (editor->contentForTests());
            expectEquals (sliders, 2);

            // Length: 6 つを常に表示し、1 回で選ぶ。パラメーターと両方向につながる
            auto& length = editor->lengthForTests().control();
            expectEquals (length.size(), 6);
            expectEquals (length.getSelectedIndex(), 2);
            length.setSelectedIndex (4, juce::sendNotification);
            expectEquals (parameterValue (processor, ids::length), 4.0f);
            setParameter (processor, ids::length, 1.0f);
            expectEquals (length.getSelectedIndex(), 1);
            auto& mode = editor->modeForTests().control();
            expectEquals (mode.size(), 3);
            expectEquals (mode.getSelectedIndex(), 0); // 製品の既定は Original (画面の先頭。P3)
            expectEquals (parameterValue (processor, ids::mode), 2.0f);
            editor->refreshForTests();
            expect (editor->modeNoteForTests().isEmpty());

            // 空の状態
            expectEquals (editor->infoTextForTests(), juce::String ("No sample"));
            expectEquals (editor->waveformForTests().lanesForTests(), 0);
            expect (! editor->previewForTests().isEnabled());
            snapshot (*editor, "fxfit-p2-empty.png");

            // テンポの表示 (ホストの値)
            {
                TestPlayHead head;
                head.bpm = 128.0;
                head.numerator = 3;
                Script s;
                s.total = 512;
                render (processor, head, s);
                editor->refreshForTests();
                expectEquals (editor->tempoTextForTests(), juce::String ("128.0 BPM  3/4"));
            }

            mode.setSelectedIndex (2, juce::sendNotification); // 画面の 3 つ目 = Repitch (パラメーターの値 1)
            expectEquals (parameterValue (processor, ids::mode), 1.0f);
            expect (load (processor, rampFile));
            editor->refreshForTests();
            expectEquals (editor->statusTextForTests(), juce::String ("Loaded ramp.wav"));
            expect (editor->infoTextForTests().startsWith ("ramp.wav") && editor->infoTextForTests().contains ("Mono"));
            expect (editor->modeNoteForTests().isEmpty());
            auto& wave = editor->waveformForTests();
            expectEquals (wave.lanesForTests(), 1);

            // 印: 位置と取っ手、Reset (1 フレームずつのボタンは P3 で外した)
            processor.setSelection ({ 24000, 72000 });
            editor->refreshForTests();
            const float sx = wave.xForFrame (24000), ex = wave.xForFrame (72000), y = static_cast<float> (wave.getHeight()) * 0.5f;
            expect (wave.markerAt ({ sx, y }) == fxfit::WaveformView::Marker::start);
            expect (wave.markerAt ({ ex, y }) == fxfit::WaveformView::Marker::end);
            expect (wave.markerAt ({ (sx + ex) * 0.5f, y }) == fxfit::WaveformView::Marker::none);
            expect (std::abs (wave.frameForX (sx) - 24000) <= 96000 / (int) wave.waveArea().getWidth() + 1);
            editor->resetForTests().onClick();
            expect (processor.selection() == Selection { 0, 96000 });
            processor.setSelection ({ 12000, 80000 });
            editor->refreshForTests();
            snapshot (*editor, "fxfit-p2-mono.png");

            // ドロップ: 1 つだけ、WAV・AIFF だけ
            const auto before = processor.sample();
            wave.filesDropped ({ rampFile.getFullPathName(), stereoFile.getFullPathName() }, 10, 10);
            expect (processor.sample() == before && processor.loadStatus().error.contains ("one file"));
            const auto text = scratch().getChildFile ("notes.txt");
            text.replaceWithText ("x");
            wave.filesDropped ({ text.getFullPathName() }, 10, 10);
            expect (processor.sample() == before && processor.loadStatus().error.contains ("WAV and AIFF"));
            wave.filesDropped ({ stereoFile.getFullPathName() }, 10, 10);
            expect (processor.waitForLoads (20000));
            editor->refreshForTests();
            expectEquals (wave.lanesForTests(), 2);
            expect (processor.loadStatus().error.isEmpty());

            // Reverse と再生位置 (ステレオ)
            setParameter (processor, ids::reverse, 1.0f);
            setParameter (processor, ids::length, 3.0f);
            processor.setSelection ({ 8000, 70000 });
            {
                TestPlayHead head;
                Script s;
                s.total = 40000;
                render (processor, head, s, { noteOn (0) });
            }
            expect (processor.engineStatus().playing.load());
            editor->refreshForTests();
            snapshot (*editor, "fxfit-p2-stereo-reverse-playing.png");

            // 復元の失敗: 無音とエラーの表示
            expect (restore (processor, blockOf ("damaged")).isNotEmpty());
            editor->refreshForTests();
            expect (editor->statusTextForTests().startsWith ("The saved state could not be restored"));
            expectEquals (editor->infoTextForTests(), juce::String ("No sample"));
            snapshot (*editor, "fxfit-p2-error.png");

            // 大きさ: 200 % でも部品は中に収まる
            expect (load (processor, stereoFile));
            editor->refreshForTests();
            editor->setSize (Editor::baseWidth * 2, Editor::baseHeight * 2);
            for (auto* child : editor->contentForTests().getChildren())
                expect (editor->contentForTests().getLocalBounds().contains (child->getBounds()));
            snapshot (*editor, "fxfit-p2-200.png");
            editor->setSize (Editor::baseWidth * 7 / 10, Editor::baseHeight * 7 / 10);
            snapshot (*editor, "fxfit-p2-70.png");
            editor->setSize (Editor::baseWidth, Editor::baseHeight);

            // キーはホストへ (文字の入力欄はない)
            expect (cheebow::audio::ui::isFocusSink (editor->contentForTests()));
            std::function<void (juce::Component&)> check = [&] (juce::Component& c) {
                if (dynamic_cast<juce::Button*> (&c) != nullptr || dynamic_cast<juce::Slider*> (&c) != nullptr || dynamic_cast<juce::ComboBox*> (&c) != nullptr)
                    expect (! cheebow::audio::ui::mayHoldKeyboardFocus (c));
                for (auto* child : c.getChildren()) check (*child);
            };
            check (*editor);
            expect (! wave.getWantsKeyboardFocus());
        }

        // ---------------------------------------------------------------------------------------------------------
        const auto fixtureDir = juce::SystemStats::getEnvironmentVariable ("FXFIT_WRITE_FIXTURES", {});
        if (fixtureDir.isNotEmpty())
        {
            beginTest ("Fixtures: the plug-in states that tests/pluginlab/make_fixtures.py wraps for PluginLab");
            const juce::File dir (fixtureDir);
            dir.createDirectory();
            const auto stepFile = writeAudio ("step.wav", false, 1, 48000.0, 48000, 16, step (48000));
            const auto dcFile = writeAudio ("dc.wav", false, 1, 48000.0, 48000, 16, [] (int, std::int64_t) { return 0.25f; });
            const auto write = [&] (const juce::String& name, const juce::File* sample, Selection sel, bool repitch, bool reverse) {
                Processor p;
                setParameter (p, ids::mode, repitch ? 1.0f : 0.0f); // Repitch か Stretch (P2 の fixture の意味を保つ)
                setParameter (p, ids::reverse, reverse ? 1.0f : 0.0f);
                if (sample != nullptr)
                {
                    expect (load (p, *sample));
                    p.setSelection (sel);
                }
                const auto state = stateOf (p);
                expect (dir.getChildFile (name + ".fxfitstate").replaceWithData (state.getData(), state.getSize()));
                return bytesOf (state);
            };
            const auto full = write ("full-forward", &stepFile, { 0, 48000 }, true, false);
            write ("full-reverse", &stepFile, { 0, 48000 }, true, true);
            write ("start-second-half", &stepFile, { 24000, 48000 }, true, false);
            write ("end-first-half", &stepFile, { 0, 24000 }, true, false);
            write ("stretch", &stepFile, { 0, 48000 }, false, false);
            write ("no-sample", nullptr, {}, true, false);
            write ("dc", &dcFile, { 0, 48000 }, true, false);
            auto damaged = full;
            damaged[damaged.size() - 3] = static_cast<char> (damaged[damaged.size() - 3] ^ 0x55);
            expect (dir.getChildFile ("damaged-checksum.fxfitstate").replaceWithData (damaged.data(), damaged.size()));
            const auto truncated = full.substr (0, full.size() - 1);
            expect (dir.getChildFile ("damaged-truncated.fxfitstate").replaceWithData (truncated.data(), truncated.size()));
            logMessage ("fixtures written to " + dir.getFullPathName());
        }

        removeScratch();
    }
};

P2Tests p2Tests;
} // namespace
