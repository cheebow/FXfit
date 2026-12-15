// SPDX-License-Identifier: AGPL-3.0-or-later
// 旧ステートの互換 (D-011。Fade In を足す前の状態): 0.1.0 (公開の前に保守者が使っていた版。製品版の識別子) で保存した DAW のプロジェクトを、今の版で開けること。
// 旧ステートは、Fade In を足す前のコードが作り、リポジトリーに入っている PluginLab の VST3 の fixture (tests/pluginlab/fixtures/vst3) から
// 素の状態を取り出して使う (作り直さない。状態の形式は、その時期から 0.1.0 まで変わっていない)。
//   - パラメーター (Length・Mode・Reverse・Gain・Pitch)、サンプル、START・END が、保存した値のまま戻る
//   - 状態にない Fade In は 0 % になる (新しいインスタンスでも、Fade In を変えた後のインスタンスでも)
//   - 利用者に見せるエラーは出ない
// Fade In が 0 % の音が従来と同じことは、P3 の Fade In のテスト (0 % と切り詰めない場合はビット単位で同じ) と、0.1.0 との
// PluginLab の比較 (同じシナリオの出力) で確かめる。
#include "TestSupport.h"
#include "plugin/StateContainer.h"

namespace
{
using namespace cheebow::audio::test;
using namespace fxfit_test;
using fxfit::Processor;
using fxfit::Selection;
namespace ids = fxfit::ids;

/** PluginLab の VST3 の fixture (JUCE の VST3 の包み) から、素の状態 (FXFT の入れ物) を取り出す。tests/pluginlab/make_fixtures.py の逆。 */
juce::MemoryBlock rawFromVst3Fixture (const juce::File& file)
{
    juce::MemoryBlock blob;
    if (! file.loadFileAsData (blob) || blob.getSize() < 8)
        return {};
    const auto* bytes = static_cast<const std::uint8_t*> (blob.getData());
    const auto u32 = [&] (std::size_t at) { return (std::uint32_t) bytes[at] | ((std::uint32_t) bytes[at + 1] << 8) | ((std::uint32_t) bytes[at + 2] << 16) | ((std::uint32_t) bytes[at + 3] << 24); };
    if (u32 (0) != 0x21324356u || 8 + (std::size_t) u32 (4) > blob.getSize())
        return {};
    const auto xml = juce::parseXML (juce::String::fromUTF8 ((const char*) bytes + 8, (int) u32 (4)));
    if (xml == nullptr)
        return {};
    juce::String encoded;
    std::function<void (const juce::XmlElement&)> find = [&] (const juce::XmlElement& e) {
        if (e.hasTagName ("IComponent")) encoded = e.getAllSubText().trim();
        for (auto* c : e.getChildIterator()) find (*c);
    };
    find (*xml);
    juce::MemoryBlock component;
    if (encoded.isEmpty() || ! component.fromBase64Encoding (encoded))
        return {};
    // JUCE の VST3 の包みが後ろに足す部分 (… <8 バイトの大きさ> "JUCEPrivateData") を外す
    const juce::String id ("JUCEPrivateData");
    auto size = component.getSize();
    const auto* c = static_cast<const char*> (component.getData());
    if (size > 23 && juce::String (c + size - 15, 15) == id)
    {
        std::uint64_t privateSize = 0;
        std::memcpy (&privateSize, c + size - 15 - 8, 8);
        size -= (std::size_t) (8 + privateSize + 8 + 15);
    }
    return juce::MemoryBlock (c, size);
}

/** 素の状態の、Kit の部分の XML。 */
std::unique_ptr<juce::XmlElement> kitXml (const juce::MemoryBlock& raw)
{
    const auto parsed = fxfit::container::parse ({ static_cast<const char*> (raw.getData()), raw.getSize() });
    if (! parsed.ok)
        return {};
    // Kit の部分は JUCE のバイナリーの XML (copyXmlToBinary の形)
    return juce::AudioProcessor::getXmlFromBinary (parsed.kitState.data(), (int) parsed.kitState.size());
}

struct StateCompatTests final : juce::UnitTest
{
    StateCompatTests() : juce::UnitTest ("FXfit state compatibility (D-011)", "fxfit") {}

    void runTest() override
    {
        const juce::File folder (FXFIT_PLUGINLAB_FIXTURES);
        const juce::StringArray names { "p3-original-cut", "p3-original-wait", "p3-original-wait-reverse", "p3-stretch-pitch",
                                        "p3-stretch-reverse", "end-first-half", "start-second-half", "full-reverse", "no-sample" };

        beginTest ("Old states (before Fade In) restore parameters, sample, START and END as saved; Fade In becomes 0 %");
        for (const auto& name : names)
        {
            const auto raw = rawFromVst3Fixture (folder.getChildFile ("vst3/" + name + ".state"));
            expect (raw.getSize() > 0, name + ": the fixture unwraps");
            const auto xml = kitXml (raw);
            expect (xml != nullptr, name + ": the state parses");
            if (raw.getSize() == 0 || xml == nullptr)
                continue;

            // 旧ステートであること: Fade In がなく、ほかの 5 つがある
            auto* params = xml->getChildByName ("PARAMS");
            expect (params != nullptr);
            if (params == nullptr) continue;
            std::map<juce::String, float> saved;
            for (auto* p : params->getChildWithTagNameIterator ("PARAM"))
                saved[p->getStringAttribute ("id")] = (float) p->getDoubleAttribute ("value");
            expect (saved.count (ids::fadeIn) == 0, name + ": made before Fade In");
            expectEquals ((int) saved.size(), 5, name);

            const auto extra = juce::JSON::parse (xml->getChildElementAllSubText ("EXTRA", {}));
            const auto sampleInfo = extra.getProperty ("sample", {});

            for (const float before : { 0.0f, 50.0f, 100.0f }) // 新しいインスタンスと、Fade In を変えた後のインスタンス
            {
                Processor p;
                setParameter (p, ids::fadeIn, before);
                setParameter (p, ids::length, 5.0f); // ほかの値も変えておく (状態の値に戻ること)
                setParameter (p, ids::reverse, 1.0f - (saved[ids::reverse] > 0.5f ? 1.0f : 0.0f));
                const auto error = p.restoreState (raw.getData(), raw.getSize());
                expectEquals (error, juce::String(), name + ": no error");
                expect (p.waitForLoads (20000));
                expectEquals (parameterValue (p, ids::fadeIn), 0.0f, name + ": Fade In 0 % (was " + juce::String (before) + ")");
                for (const auto& [id, value] : saved)
                    expectWithinAbsoluteError (parameterValue (p, id.toRawUTF8()), value, 1.0e-6f, name + ": " + id);
                expectEquals (p.loadStatus().error, juce::String(), name);

                if (sampleInfo.isObject())
                {
                    expect (p.sample() != nullptr, name + ": the sample is back");
                    expectEquals (p.loadStatus().fileName, sampleInfo.getProperty ("fileName", {}).toString(), name);
                    expect (p.selection() == Selection { (std::int64_t) sampleInfo.getProperty ("start", 0), (std::int64_t) sampleInfo.getProperty ("end", 0) },
                            name + ": START and END");
                    if (p.sample() != nullptr)
                        expectEquals ((juce::int64) p.sample()->frames, (juce::int64) sampleInfo.getProperty ("frames", 0), name);
                }
                else
                {
                    expect (p.sample() == nullptr, name + ": no sample");
                }

                // 保存し直すと Fade In が足され (0)、ほかは同じ
                juce::MemoryBlock again;
                p.getStateInformation (again);
                const auto x2 = kitXml (again);
                expect (x2 != nullptr);
                if (x2 != nullptr)
                {
                    bool hasFade = false;
                    for (auto* q : x2->getChildByName ("PARAMS")->getChildWithTagNameIterator ("PARAM"))
                        if (q->getStringAttribute ("id") == ids::fadeIn)
                            hasFade = q->getDoubleAttribute ("value") == 0.0;
                    expect (hasFade, name + ": saved again with Fade In 0");
                }
            }
        }

        beginTest ("Old state, Original cut (p3-original-cut): Fade In 0 % sounds the same as a state saved with Fade In 0 %");
        {
            // 旧ステートを読んだインスタンスと、今の版で 0 % を明示して保存した状態を読んだインスタンスの出力が、ビット単位で同じ
            const auto raw = rawFromVst3Fixture (folder.getChildFile ("vst3/p3-original-cut.state"));
            Processor a;
            expectEquals (a.restoreState (raw.getData(), raw.getSize()), juce::String());
            expect (a.waitForLoads (20000));
            juce::MemoryBlock current;
            a.getStateInformation (current);
            Processor b;
            setParameter (b, ids::fadeIn, 70.0f);
            expectEquals (b.restoreState (current.getData(), current.getSize()), juce::String());
            expect (b.waitForLoads (20000));
            const auto renderOnce = [] (Processor& p) {
                TestPlayHead head;
                Script s;
                s.total = 48000 * 3;
                return render (p, head, s, { noteOn (100) });
            };
            const auto oa = renderOnce (a), ob = renderOnce (b);
            float diff = 0.0f;
            for (int ch = 0; ch < oa.getNumChannels(); ++ch)
                for (int n = 0; n < oa.getNumSamples(); ++n)
                    diff = std::max (diff, std::abs (oa.getSample (ch, n) - ob.getSample (ch, n)));
            expectEquals (diff, 0.0f);
            expect (firstSound (oa) == 100, "cut, not faded: sounds from the note");
        }
    }
};

StateCompatTests stateCompatTests;
} // namespace
