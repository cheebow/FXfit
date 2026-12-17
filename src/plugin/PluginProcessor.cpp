// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/PluginProcessor.h"

#include "engine/Detection.h"
#include "engine/Interpolation.h"
#include "plugin/StateContainer.h"
#include "ui/PluginEditor.h"

#include <cheebow/audio/plugin/MidiInput.h>

#include <cmath>
#include <tuple>

namespace fxfit
{
namespace
{
namespace pl = cheebow::audio::plugin;

// ---- 状態の EXTRA の "sample" (サンプルの情報と START/END) ----
// キーと意味は、公開した後は変えない (AGENTS.md「互換性の規則」)。
// 鳴らしているサンプルと、大きすぎて鳴らさずに持っている原本 (WithheldSample。D-017) で、同じ形に書く。
template <typename Sample>
juce::var sampleInfo (const Sample& s, int channels, Selection sel)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("fileName", juce::String::fromUTF8 (s.fileName.c_str()));
    o->setProperty ("bytes", static_cast<juce::int64> (s.originalBytes.size()));
    o->setProperty ("sha256", juce::String (s.sha256));
    o->setProperty ("frames", static_cast<juce::int64> (s.frames));
    o->setProperty ("channels", channels);
    o->setProperty ("sampleRate", s.sampleRate);
    o->setProperty ("start", static_cast<juce::int64> (sel.start));
    o->setProperty ("end", static_cast<juce::int64> (sel.end));
    return juce::var (o);
}

bool readInteger (const juce::var& v, juce::int64& out)
{
    if (! (v.isInt() || v.isInt64()))
        return false;
    out = static_cast<juce::int64> (v);
    return true;
}

bool isLowerHex64 (const juce::String& s)
{
    return s.length() == 64 && s.containsOnly ("0123456789abcdef");
}

/** EXTRA の情報とサンプルの区画を確かめ、デコードする。失敗なら理由 (英文)。大きすぎる値だけが理由なら、withheld に原本を入れる
    (情報・大きさ・ハッシュ・形式・START/END の検査に通ったものだけ。壊れた状態は入れない)。 */
juce::String restoreSample (const juce::var& info, std::span<const char> bytes, std::uint64_t serial,
                            std::shared_ptr<const SampleData>& out, Selection& selection,
                            std::shared_ptr<const WithheldSample>& withheld)
{
    if (info.getDynamicObject() == nullptr)
        return "its information is damaged";

    const juce::var name = info["fileName"], hash = info["sha256"], rate = info["sampleRate"];
    juce::int64 size = 0, frames = 0, channels = 0, start = 0, end = 0;
    if (! name.isString() || name.toString().length() > 1024 || ! hash.isString() || ! isLowerHex64 (hash.toString())
        || ! (rate.isDouble() || rate.isInt() || rate.isInt64()) || ! readInteger (info["bytes"], size)
        || ! readInteger (info["frames"], frames) || ! readInteger (info["channels"], channels)
        || ! readInteger (info["start"], start) || ! readInteger (info["end"], end))
        return "its information is damaged";
    // START/END が保存したフレーム数に収まらなければ、音声のコピー・ハッシュ・デコードの前に断る。フレーム数そのものが
    // 音声と合っているかは、デコードの後で確かめる (合わなければ断るので、ここで収まった START/END は実際の音声にも収まる)
    if (start < 0 || end > frames || end - start < minimumSelectionFrames)
        return "the saved START/END are out of range";
    if (bytes.empty() || size != static_cast<juce::int64> (bytes.size()))
        return "the audio data is missing or has the wrong size";

    std::string data (bytes.begin(), bytes.end());
    const auto actualHash = sha256Of (data);
    if (actualHash != hash.toString().toStdString())
        return "the audio data is damaged (its checksum does not match)";

    auto decoded = decodeSample (std::move (data), name.toString(), serial, actualHash);
    if (! decoded.ok() && decoded.withheld == nullptr)
        return "the audio could not be decoded (" + decoded.error + ")";
    const bool kept = decoded.withheld != nullptr;
    const auto actualFrames = kept ? decoded.withheld->frames : decoded.data->frames;
    const auto actualChannels = kept ? decoded.withheld->channels : decoded.data->numChannels();
    const auto actualRate = kept ? decoded.withheld->sampleRate : decoded.data->sampleRate;
    if (actualFrames != frames || actualChannels != channels || std::abs (actualRate - static_cast<double> (rate)) > 1.0e-6)
        return "the decoded audio does not match the saved information";
    if (kept)
    {
        decoded.withheld->selection = { start, end };
        withheld = std::move (decoded.withheld);
        return decoded.error;
    }

    out = std::move (decoded.data);
    selection = { start, end };
    return {};
}
} // namespace

Processor::Processor()
    : juce::AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMETERS", pl::createParameterLayout (parameterTable()))
{
    juce::AudioProcessor::addListener (&hostNotifier); // JUCE 自身が知るリスナーは、これだけ
    lengthChoice = apvts.getRawParameterValue (ids::length);
    modeChoice = apvts.getRawParameterValue (ids::mode);
    reverseToggle = apvts.getRawParameterValue (ids::reverse);
    gainDb = apvts.getRawParameterValue (ids::gain);
    pitchValue = apvts.getRawParameterValue (ids::pitch);
    fadeInValue = apvts.getRawParameterValue (ids::fadeIn);
    [[maybe_unused]] const bool tables = interp::tablesReady(); // 補間の表を、オーディオスレッドより前に (ここで) 確実に作る
    jassert (tables);
    stretchWorker = std::make_unique<StretchWorker> (
        [this] (std::uint64_t generation, const StretchKey& key, std::shared_ptr<const SampleData> result, StretchStats stats) {
            stretchFinished (generation, key, std::move (result), stats);
        });
    startTimerHz (20); // Stretch の依頼と、使われなくなった古いサンプルの解放
}

Processor::~Processor()
{
    stopTimer();
    stretchWorker.reset(); // 処理中の Stretch を中止して待つ (結果を渡す先より先に)
    loadPool.removeAllJobs (true, 30000); // 実行中の読み込みを待つ (ほかのメンバーより先に)
    juce::AudioProcessor::removeListener (&hostNotifier);
}

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }

void Processor::prepareToPlay (double sampleRate, int)
{
    // JUCE は prepareToPlay と processBlock を同時に呼ばない: ボイスを止めてから、古いサンプルを全部手放してよい
    engine.prepare (sampleRate);
    clock.prepare (sampleRate);
    handoff.audioIdle();
    stretchHandoff.audioIdle();
}

void Processor::releaseResources()
{
    engine.reset();
    handoff.audioIdle();
    stretchHandoff.audioIdle();
}

bool Processor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    const int numSamples = buffer.getNumSamples();

    // ---- ホストのトランスポート (なければ自分で進む) ----
    TransportState transport;
    if (auto* playHead = getPlayHead())
    {
        if (const auto position = playHead->getPosition())
        {
            transport.isPlaying = position->getIsPlaying();
            if (const auto ppq = position->getPpqPosition()) { transport.hasPpq = true; transport.ppq = *ppq; }
            if (const auto bpm = position->getBpm()) { transport.hasBpm = true; transport.bpm = *bpm; }
            if (const auto sig = position->getTimeSignature())
            {
                transport.hasTimeSig = true;
                transport.timeSig = { sig->numerator, sig->denominator };
            }
        }
    }
    const auto timing = clock.beginBlock (transport, numSamples);

    // ---- 出来事 (オフセットの順) ----
    int count = 0;
    const auto push = [&] (EngineEvent e) {
        if (count < maxEventsPerBlock)
            events[static_cast<std::size_t> (count++)] = e;
        else
            events[maxEventsPerBlock - 1] = e; // あふれたら最後のものを残す (最後のノートオンが鳴る)
    };

    // 試聴: 押した回数が奇数なら、1 回の切り替え。鳴っていれば止め、止まっていれば鳴らす (仕様 §6.4)。ブロックの先頭に置くので、
    // 同じブロックの MIDI のノートオンは、その後で鳴らし直す (MIDI が優先)
    if ((previewRequests.exchange (0, std::memory_order_acq_rel) & 1) != 0)
        push ({ 0, engine.status().playing.load (std::memory_order_relaxed) ? EngineEvent::Type::stop : EngineEvent::Type::trigger });

    const int lastOffset = juce::jmax (0, numSamples - 1);
    pl::forEachShortMessage (midi, [&] (int samplePosition, const cheebow::audio::midi::ShortMessage& message)
    {
        const int offset = juce::jlimit (0, lastOffset, samplePosition);
        if (message.isNoteOn()) // velocity 0 は含まない。ノート番号・ベロシティは使わない (仕様 §6.4)
        {
            // 同じ位置の複数のノートオンは 1 回のトリガー
            if (count > 0 && events[static_cast<std::size_t> (count - 1)].type == EngineEvent::Type::trigger
                && events[static_cast<std::size_t> (count - 1)].offset == offset)
                return;
            push ({ offset, EngineEvent::Type::trigger });
        }
        else if (message.isAllSoundOff() || message.isAllNotesOff())
        {
            push ({ offset, EngineEvent::Type::stop });
        }
        // ノートオフは使わない (ワンショットは Length で終わる)
    });

    TriggerSettings settings;
    settings.lengthIndex = juce::roundToInt (lengthChoice->load (std::memory_order_relaxed));
    settings.mode = playModeFromParameter (juce::roundToInt (modeChoice->load (std::memory_order_relaxed)));
    settings.reverse = reverseToggle->load (std::memory_order_relaxed) > 0.5f;
    settings.pitchSemitones = juce::roundToInt (pitchValue->load (std::memory_order_relaxed));
    settings.fadeIn = fadeInValue->load (std::memory_order_relaxed) / 100.0;
    const float gain = juce::Decibels::decibelsToGain (gainDb->load (std::memory_order_relaxed));

    // オフラインの処理だけ: Stretch のノートオンがあれば、必要な処理済みデータができるまで待つ (ファイルが再生と同じ音になるように)
    if (settings.mode == PlayMode::stretch && isNonRealtime())
    {
        for (int i = 0; i < count; ++i)
        {
            if (events[static_cast<std::size_t> (i)].type == EngineEvent::Type::trigger)
            {
                waitForOfflineStretch (timing, settings);
                break;
            }
        }
    }

    const auto view = handoff.beginBlock(); // ここから endBlock まで、view.sample は手放されない
    const auto stretched = stretchHandoff.beginBlock();
    engine.process (buffer.getWritePointer (0), buffer.getWritePointer (1), numSamples, timing, events.data(), count,
                    view.sample, view.selection, stretched.sample, settings, gain);
    handoff.endBlock (engine.sampleInUse (0), engine.sampleInUse (1));
    stretchHandoff.endBlock (engine.stretchInUse (0), engine.stretchInUse (1));

    midi.clear();

    for (int ch = 0; ch < 2; ++ch)
        peaks[static_cast<std::size_t> (ch)].store (buffer.getMagnitude (ch, 0, numSamples), std::memory_order_relaxed);
}

// ---- サンプル ----
void Processor::loadSample (const juce::File& file)
{
    std::uint64_t request = 0, serial = 0;
    {
        const std::lock_guard<std::mutex> lock (loadMutex);
        request = ++latestRequest;
        serial = nextSerial++;
        ++pendingLoads;
        loadingName = file.getFileName();
    }
    sendChangeMessage();
    loadPool.addJob ([this, file, request, serial] { finishLoad (request, loadSampleFile (file, serial)); });
}

juce::String Processor::describeFailureLocked (const juce::String& message) const
{
    // 文の形にそろえ、原本を持っているなら、失くなっていないことを添える (この後も、鳴らないことの理由が分かるように)
    auto text = message.substring (0, 1).toUpperCase() + message.substring (1);
    if (! text.endsWithChar ('.'))
        text << ".";
    if (withheld != nullptr)
        text << " The sample saved in this project is too loud to play, but is still kept.";
    return text;
}

void Processor::finishLoad (std::uint64_t request, LoadResult result)
{
    std::shared_ptr<const WithheldSample> released; // ロックの外で手放す (大きいことがある)
    {
        const std::lock_guard<std::mutex> lock (loadMutex);
        --pendingLoads;
        if (request == latestRequest) // 後から頼んだもの (または Clear・状態の復元) があれば、この結果は捨てる
        {
            if (result.ok())
            {
                loadedFileName = juce::String::fromUTF8 (result.data->fileName.c_str());
                lastError.clear();
                // START/END は新しいファイルの全体 (仕様 §4.2)。ほかの設定はパラメーターなので、そのまま
                handoff.publish (result.data, { 0, result.data->frames });
                released = std::move (withheld); // 置き換えが成功した: 持っていた原本は要らない
                dropStretchLocked();
            }
            else
            {
                lastError = describeFailureLocked (result.error); // 前のサンプルと設定 (と、持っている原本) を保つ
            }
        }
    }
    result = {}; // 捨てた結果は、ここ (ワーカー) で解放する
    released = nullptr;
    loadsDone.notify_all();
    sendChangeMessage();
}

void Processor::clearSample()
{
    std::shared_ptr<const WithheldSample> released;
    {
        const std::lock_guard<std::mutex> lock (loadMutex);
        ++latestRequest; // 読み込み中のものの結果を捨てる
        loadedFileName.clear();
        lastError.clear();
        handoff.publish (nullptr, {});
        released = std::move (withheld); // 利用者が外した: 原本も持たない
        dropStretchLocked();
    }
    sendChangeMessage();
}

void Processor::reportError (const juce::String& message)
{
    {
        const std::lock_guard<std::mutex> lock (loadMutex);
        lastError = describeFailureLocked (message);
    }
    sendChangeMessage();
}

bool Processor::waitForLoads (int timeoutMilliseconds)
{
    std::unique_lock<std::mutex> lock (loadMutex);
    return loadsDone.wait_for (lock, std::chrono::milliseconds (timeoutMilliseconds), [this] { return pendingLoads == 0; });
}

Processor::LoadStatus Processor::loadStatus() const
{
    const std::lock_guard<std::mutex> lock (loadMutex);
    return { pendingLoads > 0, loadingName, loadedFileName, lastError, notice, noticeSerial, withheld != nullptr };
}

Selection Processor::setSelection (Selection s)
{
    const auto applied = handoff.setSelection (s);
    sendChangeMessage();
    return applied;
}

void Processor::timerCallback()
{
    handoff.collect();
    stretchHandoff.collect();
    updateStretchRequests();
}

// ---- Detect Onset・Detect Peak ----
void Processor::detect (Detect kind)
{
    auto snapshot = handoff.snapshot();
    if (snapshot.first == nullptr)
        return;
    const bool reverse = reverseToggle->load() > 0.5f;
    {
        const std::lock_guard<std::mutex> lock (loadMutex);
        ++pendingLoads;
    }
    loadPool.addJob ([this, s = std::move (snapshot.first), sel = snapshot.second, reverse, kind] {
        const auto found = kind == Detect::onset ? fxfit::detect::onset (*s, sel, reverse) : fxfit::detect::peak (*s, sel, reverse);
        {
            const std::lock_guard<std::mutex> lock (loadMutex);
            --pendingLoads;
            const auto [current, currentSel] = handoff.snapshot();
            if (current == s) // 検出の間にサンプルが変わっていれば、何もしない
            {
                const auto rate = s->sampleRate;
                const char* marker = (kind == Detect::onset) != reverse ? "START" : "END";
                if (found.has_value())
                {
                    const auto applied = kind == Detect::onset ? fxfit::detect::applyOnset (currentSel, *found, s->frames, reverse)
                                                               : fxfit::detect::applyPeak (currentSel, *found, s->frames, reverse);
                    handoff.setSelection (applied);
                    const auto at = std::string (marker) == "START" ? applied.start : applied.end;
                    notice = juce::String (marker) + (kind == Detect::onset ? " moved to the onset (" : " moved to the peak (")
                           + juce::String (static_cast<double> (at) / rate, 3) + " s)";
                }
                else
                {
                    notice = kind == Detect::onset ? "No onset found: START/END not changed" : "No peak found (silent): START/END not changed";
                }
                ++noticeSerial;
            }
        }
        loadsDone.notify_all();
        sendChangeMessage();
    });
}

// ---- Stretch ----
void Processor::dropStretchLocked()
{
    // サンプルが変わった: 古いサンプルの処理済みデータを使わない (鍵の番号でも区別されるが、メモリーを早く返す)
    stretchHandoff.publish (nullptr, {});
    stretchWorker->cancel();
    requestedKey = {};
    failedKey = {};
    stretchDone.notify_all();
}

StretchKey Processor::wantedStretchKey (std::shared_ptr<const SampleData>& source) const
{
    auto [s, sel] = handoff.snapshot();
    source = s;
    if (s == nullptr || playModeFromParameter (juce::roundToInt (modeChoice->load())) != PlayMode::stretch)
        return {};
    const auto& es = engine.status();
    const TimeSignature sig { es.numerator.load(), es.denominator.load() };
    const auto lengthQn = lengthInQuarterNotes (juce::roundToInt (lengthChoice->load()), sig);
    return makeStretchKey (*s, sel, reverseToggle->load() > 0.5f, juce::roundToInt (pitchValue->load()), lengthQn, es.bpm.load());
}

bool Processor::requestStretchLocked (const StretchKey& key, const std::shared_ptr<const SampleData>& source)
{
    if (! key.valid() || source == nullptr || source->serial != key.sourceSerial || checkStretch (key, source->numChannels()) != StretchRange::ok)
        return false;
    const auto current = stretchHandoff.current();
    if ((current != nullptr && current->stretch == key) || key == failedKey)
        return false; // できている、または失敗した (同じものを繰り返さない)
    if (key == requestedKey && stretchWorker->busy())
        return true; // 作っている
    requestedKey = key;
    requestedGeneration = stretchWorker->request (source, key, nextSerial++);
    return true;
}

void Processor::updateStretchRequests (bool immediate)
{
    std::shared_ptr<const SampleData> source;
    const auto key = wantedStretchKey (source);
    if (! key.valid())
        return; // Stretch でない: 今の処理済みデータは残す (戻したときにすぐ使える)

    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (! (key == lastWanted))
    {
        lastWanted = key;
        lastWantedSince = now;
    }
    if (! immediate && now - lastWantedSince < 120.0)
        return; // 変更が続いている (印のドラッグ、つまみの操作): 落ち着くまで依頼しない

    const std::lock_guard<std::mutex> lock (loadMutex);
    requestStretchLocked (key, source);
}

void Processor::stretchFinished (std::uint64_t generation, const StretchKey& key, std::shared_ptr<const SampleData> result, StretchStats stats)
{
    {
        const std::lock_guard<std::mutex> lock (loadMutex);
        const auto current = handoff.current();
        if (generation == requestedGeneration && current != nullptr && current->serial == key.sourceSerial)
        {
            if (result != nullptr)
            {
                stretchHandoff.publish (result, { 0, result->frames });
                lastStretchStats = stats;
            }
            else
            {
                failedKey = key; // 作れなかった (範囲の外、確保の失敗)。同じ鍵を繰り返し依頼しない
            }
        }
    }
    result = nullptr; // 公開しなかったものは、ここ (ワーカー) で手放す
    stretchDone.notify_all();
    sendChangeMessage();
}

bool Processor::waitForStretch (int timeoutMilliseconds)
{
    updateStretchRequests (true);
    std::unique_lock<std::mutex> lock (loadMutex);
    return stretchDone.wait_for (lock, std::chrono::milliseconds (timeoutMilliseconds), [this] {
        const auto current = stretchHandoff.current();
        return (current != nullptr && current->stretch == requestedKey) || requestedKey == failedKey || ! requestedKey.valid();
    });
}

void Processor::waitForOfflineStretch (const BlockTiming& timing, const TriggerSettings& settings)
{
    // オフラインの処理 (オーディオスレッドの規則の例外。isNonRealtime のときだけ): ロックを取り、待つ
    const auto [s, sel] = handoff.snapshot();
    if (s == nullptr)
        return;
    const auto key = makeStretchKey (*s, sel, settings.reverse, settings.pitchSemitones,
                                     lengthInQuarterNotes (settings.lengthIndex, timing.timeSig), timing.bpm);
    std::unique_lock<std::mutex> lock (loadMutex);
    if (! requestStretchLocked (key, s))
        return; // できている、範囲の外、失敗した
    const bool done = stretchDone.wait_for (lock, std::chrono::milliseconds (offlineStretchTimeoutMs), [this, &key] {
        const auto current = stretchHandoff.current();
        return (current != nullptr && current->stretch == key) || key == failedKey || ! (requestedKey == key);
    });
    const auto current = stretchHandoff.current();
    if (! done || current == nullptr || ! (current->stretch == key))
        ++stretchOfflineFailures; // 鳴らさない (エンジンが準備中として数える)
}

Processor::StretchStatus Processor::stretchStatus() const
{
    StretchStatus st;
    std::shared_ptr<const SampleData> source;
    const auto key = wantedStretchKey (source);
    const std::lock_guard<std::mutex> lock (loadMutex);
    st.offlineFailures = stretchOfflineFailures;
    st.lastRender = lastStretchStats;
    if (! key.valid() || source == nullptr)
        return st;
    st.wanted = true;
    st.range = checkStretch (key, source->numChannels());
    st.ratio = static_cast<double> (key.targetFrames) / static_cast<double> (std::max<std::int64_t> (1, key.end - key.start));
    if (st.range != StretchRange::ok)
        return st;
    const auto current = stretchHandoff.current();
    st.ready = current != nullptr && current->stretch == key;
    if (! st.ready && current != nullptr && current->stretch.sameMaterial (key))
        st.provisional = std::abs (12.0 * std::log2 (static_cast<double> (current->frames) / static_cast<double> (key.targetFrames)))
                      <= stretchLimits::provisionalSemitones;
    st.failed = key == failedKey;
    st.preparing = ! st.ready && ! st.failed;
    return st;
}

// ---- 状態 ----
void Processor::getStateInformation (juce::MemoryBlock& destData)
{
    const juce::ScopedLock lock (stateLock);
    std::shared_ptr<const SampleData> s;
    Selection sel;
    std::shared_ptr<const WithheldSample> kept;
    {
        const std::lock_guard<std::mutex> loadLock (loadMutex); // サンプルと原本の入れ替えは、どちらもこのロックの下 (片方だけ新しいものを見ない)
        std::tie (s, sel) = handoff.snapshot(); // サンプルと選択範囲の組 (パラメーターと同じ時点)
        kept = withheld;
    }

    auto* extra = new juce::DynamicObject();
    const juce::var extraVar (extra);
    const std::string* original = nullptr;
    if (s != nullptr)
    {
        extra->setProperty ("sample", sampleInfo (*s, s->numChannels(), sel));
        original = &s->originalBytes;
    }
    else if (kept != nullptr)
    {
        // 大きすぎて鳴らさなかった素材 (D-017): 原本を、読んだときと同じ情報で書き戻す。保存しても失われない
        extra->setProperty ("sample", sampleInfo (*kept, kept->channels, kept->selection));
        original = &kept->originalBytes;
    }

    juce::MemoryBlock kit;
    pl::saveState (stateFormat(), apvts, kit, extraVar);

    const std::span<const char> kitBytes (static_cast<const char*> (kit.getData()), kit.getSize());
    const std::span<const char> sampleBytes = original != nullptr ? std::span<const char> (original->data(), original->size())
                                                                  : std::span<const char>();
    destData.setSize (static_cast<std::size_t> (container::sizeFor (kitBytes.size(), sampleBytes.size())));
    container::write (static_cast<char*> (destData.getData()), kitBytes, sampleBytes);
}

void Processor::setStateInformation (const void* data, int sizeInBytes)
{
    restoreState (data, sizeInBytes > 0 ? static_cast<std::size_t> (sizeInBytes) : 0);
}

juce::String Processor::restoreState (const void* data, std::size_t sizeInBytes)
{
    if (data == nullptr || sizeInBytes == 0)
        return {}; // 空の状態: 何も変えない (ホストが「状態なし」を渡すことがある)

    std::uint64_t serial = 0;
    {
        const std::lock_guard<std::mutex> lock (loadMutex);
        serial = nextSerial++;
    }

    // ---- 全部を確かめる (ロックの外。デコードとハッシュは時間がかかる) ----
    juce::String error;
    bool haveParameters = false;
    pl::StateSnapshot snapshot;
    std::shared_ptr<const SampleData> restored;
    std::shared_ptr<const WithheldSample> kept; // 大きすぎる値だけが理由で鳴らさない素材の原本 (適用の後は、前に持っていたもの)
    Selection selection;

    const auto parsed = container::parse ({ static_cast<const char*> (data), sizeInBytes });
    if (! parsed.ok)
    {
        error = "The saved state could not be restored: " + juce::String (parsed.error);
    }
    else
    {
        auto decoded = pl::decodeState (stateFormat(), parsed.kitState.data(), static_cast<int> (parsed.kitState.size()));
        if (! decoded.ok)
        {
            error = "The saved state could not be restored: " + decoded.error;
        }
        else
        {
            haveParameters = true;
            snapshot = std::move (decoded.snapshot);
            const auto info = snapshot.extra["sample"];
            if (info.isVoid())
            {
                if (! parsed.sample.empty())
                    error = "The saved sample could not be restored: its information is missing.";
            }
            else
            {
                const auto why = restoreSample (info, parsed.sample, serial, restored, selection, kept);
                if (kept != nullptr)
                    error = "The saved sample \"" + info["fileName"].toString().substring (0, 80) + "\" is not played: " + why
                          + ". It is kept in the project.";
                else if (why.isNotEmpty())
                    error = "The saved sample \"" + info["fileName"].toString().substring (0, 80) + "\" could not be restored: " + why + ".";
            }
        }
    }
    if (error.isNotEmpty())
        restored = nullptr; // 古いサンプルも、壊れたものも鳴らさない

    // ---- 適用: パラメーター (読めたら)、サンプル (なければ外す)。読み込み中のものの結果は捨てる ----
    {
        const pl::ApplyScope scope (hostNotifier, stateLock, applySerial);
        if (haveParameters)
        {
            const auto applied = pl::applyState (stateFormat(), apvts, std::move (snapshot));
            if (! applied.ok)
            {
                error = "The saved state could not be restored: " + applied.error;
                restored = nullptr;
                kept = nullptr;
            }
        }
        const std::lock_guard<std::mutex> lock (loadMutex);
        ++latestRequest;
        loadedFileName = restored != nullptr ? juce::String::fromUTF8 (restored->fileName.c_str()) : juce::String();
        lastError = error;
        handoff.publish (restored, selection);
        std::swap (withheld, kept); // 前の原本は、関数の終わりに (ロックの外で) 手放す
        dropStretchLocked();
    }
    sendChangeMessage();
    return error;
}
} // namespace fxfit

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new fxfit::Processor();
}
