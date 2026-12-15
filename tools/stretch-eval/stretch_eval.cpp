// SPDX-License-Identifier: AGPL-3.0-or-later
// FXfit P5: タイムストレッチの DSP の比較 (Rubber Band v4.0.0、Signalsmith Stretch 1.4.0、Bungee v2.4.39)。製品とは別の検証プログラム。
// FXfit の StretchRenderer と同じ使い方で、範囲を目標の長さに伸縮し、終点・ピーク・音程・トランジェント・ステレオを測る。
//
//   stretch_eval matrix                 全条件の測定 (CSV を標準出力へ)
//   stretch_eval listen <フォルダー>     聴取用の WAV (元の素材と、各ライブラリーの結果。正規化・リミッティングなし)
//   stretch_eval perf <lib> <秒> <倍率> <半音>   処理時間とメモリ (1 回。別のプロセスで呼ぶ)
//   stretch_eval render <lib> <素材> <倍率> <半音> <出力.wav>   1 つの条件を WAV に
//   stretch_eval threads                同時に 4 インスタンスで処理し、1 つのときと同じかを確かめる
//
// 倍率 (ratio) = 目標の長さ ÷ 範囲の長さ (FXfit の stretchLimits と同じ。0.25 = 4 倍速、8 = 8 倍に伸ばす)。
// 素材はこのプログラムが合成する (第三者の音声を使わない)。48 kHz、ステレオ。
#include <rubberband/RubberBandStretcher.h>
#include "signalsmith-stretch.h"
#include <bungee/Bungee.h>

#include <sys/resource.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace
{
constexpr double sr = 48000.0;
constexpr double pi = 3.14159265358979323846;
using Audio = std::vector<std::vector<float>>; // [channel][frame]

std::size_t framesOf (const Audio& a) { return a.empty() ? 0 : a[0].size(); }

// ---------------------------------------------------------------- 素材
Audio stereo (std::size_t n) { return Audio (2, std::vector<float> (n, 0.0f)); }

Audio sine (double seconds, double fl, double fr, float amp = 0.5f)
{
    auto a = stereo (static_cast<std::size_t> (seconds * sr));
    for (std::size_t i = 0; i < framesOf (a); ++i)
    {
        a[0][i] = amp * static_cast<float> (std::sin (2 * pi * fl * i / sr));
        a[1][i] = amp * static_cast<float> (std::sin (2 * pi * fr * i / sr));
    }
    return a;
}

// 短い打撃 (3 kHz、減衰 1 ms) を 250 ms ごとに。最初は 12.5 ms
std::vector<std::size_t> clickPositions (std::size_t n)
{
    std::vector<std::size_t> p;
    for (std::size_t i = 600; i + 2400 < n; i += 12000)
        p.push_back (i);
    return p;
}
Audio clicks (double seconds)
{
    auto a = stereo (static_cast<std::size_t> (seconds * sr));
    for (auto p : clickPositions (framesOf (a)))
        for (std::size_t k = 0; k < 480 && p + k < framesOf (a); ++k)
        {
            const float v = 0.8f * static_cast<float> (std::exp (-static_cast<double> (k) / 48.0) * std::sin (2 * pi * 3000.0 * k / sr));
            a[0][p + k] = a[1][p + k] = v;
        }
    return a;
}

Audio noise (double seconds, unsigned seed)
{
    auto a = stereo (static_cast<std::size_t> (seconds * sr));
    std::mt19937 rng (seed);
    std::normal_distribution<float> d (0.0f, 0.15f);
    for (auto& c : a)
        for (auto& v : c)
            v = d (rng);
    return a;
}

// Riser: 上がるスイープ (150 Hz → 5 kHz) とノイズ。音量は終わりへ向かって上がり、最後で切れる (最大は終わりの近く)
Audio riser (double seconds, unsigned seed)
{
    auto a = stereo (static_cast<std::size_t> (seconds * sr));
    std::mt19937 rng (seed);
    std::normal_distribution<float> d (0.0f, 1.0f);
    double phase = 0, lpL = 0, lpR = 0;
    const auto n = framesOf (a);
    for (std::size_t i = 0; i < n; ++i)
    {
        const double t = static_cast<double> (i) / static_cast<double> (n);
        const double f = 150.0 * std::pow (5000.0 / 150.0, t);
        phase += 2 * pi * f / sr;
        const double env = std::pow (t, 3.0);
        lpL += 0.3 * (d (rng) - lpL);
        lpR += 0.3 * (d (rng) - lpR);
        const double tone = std::sin (phase) + 0.3 * std::sin (2 * phase + 0.5);
        a[0][i] = static_cast<float> (0.6 * env * (0.7 * tone + 0.3 * lpL));
        a[1][i] = static_cast<float> (0.6 * env * (0.7 * std::sin (phase + 0.3) + 0.21 * std::sin (2 * phase) + 0.3 * lpR));
    }
    return a;
}

// Reverse Cymbal: 高い成分のノイズ (シンバル風) を逆にしたもの。小さく始まり、最後で最大になって切れる
Audio reverseCymbal (double seconds, unsigned seed)
{
    auto a = stereo (static_cast<std::size_t> (seconds * sr));
    std::mt19937 rng (seed);
    std::normal_distribution<float> d (0.0f, 1.0f);
    const auto n = framesOf (a);
    for (int c = 0; c < 2; ++c)
    {
        double hp = 0, prev = 0;
        for (std::size_t i = 0; i < n; ++i)
        {
            const double x = d (rng);
            hp = 0.85 * (hp + x - prev); // 高域だけ
            prev = x;
            const double fromEnd = static_cast<double> (n - 1 - i) / sr; // 元のシンバルの、打ってからの時間
            const double env = std::exp (-fromEnd / 0.45);
            a[static_cast<std::size_t> (c)][i] = static_cast<float> (0.5 * env * hp);
        }
    }
    return a;
}

// Impact: 鋭い立ち上がり (10 ms の位置) の低いドンとノイズの破裂、長い減衰
Audio impact (double seconds, unsigned seed)
{
    auto a = stereo (static_cast<std::size_t> (seconds * sr));
    std::mt19937 rng (seed);
    std::normal_distribution<float> d (0.0f, 1.0f);
    const std::size_t hit = 480;
    for (std::size_t i = hit; i < framesOf (a); ++i)
    {
        const double t = static_cast<double> (i - hit) / sr;
        const double f = 45.0 + 120.0 * std::exp (-t / 0.03); // 落ちる音程のドン
        const double body = std::sin (2 * pi * (45.0 * t + 120.0 * 0.03 * (1 - std::exp (-t / 0.03)))) * std::exp (-t / 0.35);
        (void) f;
        const double burstL = d (rng) * std::exp (-t / 0.02), burstR = d (rng) * std::exp (-t / 0.02);
        const double tailL = d (rng) * 0.08 * std::exp (-t / 0.6), tailR = d (rng) * 0.08 * std::exp (-t / 0.6);
        a[0][i] = static_cast<float> (0.7 * body + 0.35 * burstL + tailL);
        a[1][i] = static_cast<float> (0.7 * body + 0.35 * burstR + tailR);
    }
    return a;
}

Audio reversed (Audio a)
{
    for (auto& c : a)
        std::reverse (c.begin(), c.end());
    return a;
}

// Riser の後に打撃。範囲の END = 打撃のピーク + 1 ms (FXfit の Detect Peak と同じ置き方)
Audio riserHit (unsigned seed)
{
    auto r = riser (1.5, seed);
    auto h = impact (0.5, seed + 1);
    Audio a = stereo (framesOf (r) + framesOf (h));
    for (int c = 0; c < 2; ++c)
    {
        std::copy (r[static_cast<std::size_t> (c)].begin(), r[static_cast<std::size_t> (c)].end(), a[static_cast<std::size_t> (c)].begin());
        for (std::size_t i = 0; i < framesOf (h); ++i)
            a[static_cast<std::size_t> (c)][framesOf (r) + i] += h[static_cast<std::size_t> (c)][i];
    }
    std::size_t peak = 0;
    float best = 0;
    for (std::size_t i = 0; i < framesOf (a); ++i)
        for (auto& c : a)
            if (std::abs (c[i]) > best)
                best = std::abs (c[i]), peak = i;
    for (auto& c : a)
        c.resize (peak + 1 + 48);
    return a;
}

std::map<std::string, Audio> materials()
{
    std::map<std::string, Audio> m;
    m["sine440"] = sine (2.0, 440.0, 440.0);
    m["stereo440_660"] = sine (2.0, 440.0, 660.0);
    m["clicks"] = clicks (2.0);
    m["noise"] = noise (2.0, 7);
    m["riser"] = riser (2.0, 11);
    m["revcym"] = reverseCymbal (2.0, 13);
    m["impact"] = impact (1.5, 17);
    m["impact_rev"] = reversed (impact (1.5, 17)); // FXfit の Reverse: 打撃が終わりに来る
    m["riser_hit"] = riserHit (19);
    {
        auto s = impact (0.03, 23); // 30 ms の短い打撃
        m["short30ms"] = s;
        m["short100ms"] = impact (0.1, 29);
    }
    // 素材の定義として、元の素材のピークを -6 dBFS (0.5) にそろえる (処理の前に 1 回だけ。どのライブラリーにも同じ入力。
    // 処理の結果は正規化しない。聴取用の WAV が 0 dBFS を大きく超えないように)
    for (auto& [name, a] : m)
    {
        float peak = 0;
        for (auto& c : a)
            for (auto v : c)
                peak = std::max (peak, std::abs (v));
        if (peak > 0)
            for (auto& c : a)
                for (auto& v : c)
                    v *= 0.5f / peak;
    }
    return m;
}

// ---------------------------------------------------------------- 伸縮
struct Result
{
    Audio out;
    bool ok = true;
    std::string note;
    double initMs = 0, processMs = 0;
};

double nowMs() { return std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now().time_since_epoch()).count(); }

// FXfit の StretchRenderer と同じ (オフライン、EngineFiner、ChannelsTogether、study → process、2048 フレームずつ、目標で打ち切り、実際の長さ)
Result rubberBand (const Audio& in, std::size_t target, double semitones)
{
    Result r;
    const auto channels = in.size();
    const auto regionFrames = framesOf (in);
    constexpr std::size_t chunk = 2048;
    const double t0 = nowMs();
    using RubberBand::RubberBandStretcher;
    RubberBandStretcher s (static_cast<std::size_t> (sr), channels,
                           RubberBandStretcher::OptionProcessOffline | RubberBandStretcher::OptionEngineFiner | RubberBandStretcher::OptionChannelsTogether,
                           static_cast<double> (target) / static_cast<double> (regionFrames), std::pow (2.0, semitones / 12.0));
    s.setExpectedInputDuration (regionFrames);
    s.setMaxProcessSize (chunk);
    const double t1 = nowMs();
    std::vector<const float*> ip (channels);
    const auto point = [&] (std::size_t pos) { for (std::size_t c = 0; c < channels; ++c) ip[c] = in[c].data() + pos; };
    for (std::size_t pos = 0; pos < regionFrames; pos += chunk)
    {
        const auto count = std::min (chunk, regionFrames - pos);
        point (pos);
        s.study (ip.data(), count, pos + count >= regionFrames);
    }
    r.out.assign (channels, std::vector<float> (target));
    Audio scratch (channels, std::vector<float> (chunk));
    std::vector<float*> op (channels);
    for (std::size_t c = 0; c < channels; ++c)
        op[c] = scratch[c].data();
    std::size_t written = 0;
    const auto drain = [&] {
        for (;;)
        {
            const int available = s.available();
            if (available <= 0)
                break;
            const auto got = s.retrieve (op.data(), std::min (static_cast<std::size_t> (available), chunk));
            if (got == 0)
                break;
            const auto n = std::min (got, target - written);
            for (std::size_t c = 0; c < channels && n > 0; ++c)
                std::copy (op[c], op[c] + n, r.out[c].begin() + static_cast<std::ptrdiff_t> (written));
            written += n;
        }
    };
    for (std::size_t pos = 0; pos < regionFrames; pos += chunk)
    {
        const auto count = std::min (chunk, regionFrames - pos);
        point (pos);
        s.process (ip.data(), count, pos + count >= regionFrames);
        drain();
    }
    drain();
    for (auto& c : r.out)
        c.resize (written); // 無音で埋めない (FXfit と同じ)
    r.initMs = t1 - t0;
    r.processMs = nowMs() - t1;
    if (written < 64)
        r.ok = false, r.note = "too short output";
    return r;
}

// Signalsmith Stretch: 種を固定 (同じ入力から同じ出力)。exact() = 前後の遅延を内部で処理し、ちょうど target フレームを出す。
// block・interval は既定の preset (120 ms・30 ms)、small は短い素材とトランジェント用 (40 ms・10 ms)
Result signalsmith (const Audio& in, std::size_t target, double semitones, bool small)
{
    Result r;
    const auto channels = static_cast<int> (in.size());
    const double t0 = nowMs();
    signalsmith::stretch::SignalsmithStretch<float> s (12345);
    if (small)
        s.configure (channels, static_cast<int> (sr * 0.04), static_cast<int> (sr * 0.01));
    else
        s.presetDefault (channels, static_cast<float> (sr));
    s.setTransposeSemitones (static_cast<float> (semitones));
    const double t1 = nowMs();
    r.out.assign (in.size(), std::vector<float> (target));
    Audio input = in; // exact() は const でない入力を取る
    r.ok = s.exact (input, static_cast<int> (framesOf (in)), r.out, static_cast<int> (target));
    if (! r.ok)
        r.note = "input shorter than seekLength " + std::to_string (s.outputSeekLength (static_cast<float> (framesOf (in)) / static_cast<float> (target)));
    r.initMs = t1 - t0;
    r.processMs = nowMs() - t1;
    return r;
}

// Bungee (Basic、粒の API): speed = 入力 ÷ 目標。preroll で入力の 0 より前から始め、入力の位置 0 より前に当たる出力を捨て、
// 目標のフレーム数まで集める (入力の終わりより後の粒は、範囲の外を無音として読む。コマンドの例と同じ方式)
Result bungee (const Audio& in, std::size_t target, double semitones)
{
    Result r;
    const int channels = static_cast<int> (in.size());
    const int inN = static_cast<int> (framesOf (in));
    const double t0 = nowMs();
    Bungee::Stretcher<Bungee::Basic> s ({ static_cast<int> (sr), static_cast<int> (sr) }, channels);
    const double t1 = nowMs();
    const int pad = s.maxInputFrameCount() + 16;
    // 前後を無音で埋めた入力 (範囲の外を読む粒のため。外は analyseGrain の mute でも消す)
    const int stride = inN + 2 * pad;
    std::vector<float> padded (static_cast<std::size_t> (stride * channels), 0.0f);
    for (int c = 0; c < channels; ++c)
        std::copy (in[static_cast<std::size_t> (c)].begin(), in[static_cast<std::size_t> (c)].end(), padded.begin() + c * stride + pad);
    Bungee::Request q {};
    q.position = 0;
    q.speed = static_cast<double> (inN) / static_cast<double> (target);
    q.pitch = std::pow (2.0, semitones / 12.0);
    q.reset = true;
    q.resampleMode = resampleMode_autoOut;
    s.preroll (q);
    r.out.assign (in.size(), std::vector<float> (target, 0.0f));
    std::size_t written = 0;
    for (int guard = 0; written < target && guard < 10000000; ++guard)
    {
        const auto chunk = s.specifyGrain (q);
        if (chunk.begin < -pad || chunk.end > inN + pad)
        {
            r.ok = false, r.note = "grain outside padding";
            break;
        }
        s.analyseGrain (padded.data() + pad + chunk.begin, stride, std::max (0, -chunk.begin), std::max (0, chunk.end - inN));
        Bungee::OutputChunk o {};
        s.synthesiseGrain (o);
        s.next (q);
        const double b = o.request[Bungee::OutputChunk::begin]->position, e = o.request[Bungee::OutputChunk::end]->position;
        if (std::isnan (b) || b == e || o.frameCount <= 0)
            continue;
        int skip = 0; // 入力の位置 0 より前 (preroll) に当たる出力を捨てる
        if (b < 0)
            skip = std::min (o.frameCount, static_cast<int> (std::lround (-b * o.frameCount / (e - b))));
        for (int f = skip; f < o.frameCount && written < target; ++f, ++written)
            for (int c = 0; c < channels; ++c)
                r.out[static_cast<std::size_t> (c)][written] = o.data[f + c * o.channelStride];
    }
    if (written < target)
        r.ok = false, r.note += " short output " + std::to_string (written);
    r.initMs = t1 - t0;
    r.processMs = nowMs() - t1;
    return r;
}

Result run (const std::string& lib, const Audio& in, std::size_t target, double st)
{
    if (lib == "bg")
        return bungee (in, target, st);
    if (lib == "rb")
        return rubberBand (in, target, st);
    if (lib == "ss")
        return signalsmith (in, target, st, false);
    return signalsmith (in, target, st, true);
}

// ---------------------------------------------------------------- 測定
float absAt (const Audio& a, std::size_t i)
{
    float m = 0;
    for (auto& c : a)
        m = std::max (m, std::abs (c[i]));
    return m;
}
std::size_t peakIndex (const Audio& a, float* level = nullptr)
{
    std::size_t p = 0;
    float best = 0;
    for (std::size_t i = 0; i < framesOf (a); ++i)
        if (absAt (a, i) > best)
            best = absAt (a, i), p = i;
    if (level)
        *level = best;
    return p;
}
long lastAbove (const Audio& a, float thr)
{
    for (long i = static_cast<long> (framesOf (a)) - 1; i >= 0; --i)
        if (absAt (a, static_cast<std::size_t> (i)) > thr)
            return i;
    return -1;
}

// 中央の半分で、周波数 f の正弦波を最小二乗で当てはめる。戻り値: 当てはめた成分のエネルギー、残りのエネルギー
std::pair<double, double> fitSine (const std::vector<float>& x, double f)
{
    const auto n = x.size(), a0 = n / 4, a1 = n - n / 4;
    double cc = 0, ss = 0, cs = 0, xc = 0, xs = 0, xx = 0;
    for (auto i = a0; i < a1; ++i)
    {
        const double c = std::cos (2 * pi * f * i / sr), s = std::sin (2 * pi * f * i / sr);
        cc += c * c, ss += s * s, cs += c * s, xc += x[i] * c, xs += x[i] * s, xx += static_cast<double> (x[i]) * x[i];
    }
    const double det = cc * ss - cs * cs;
    const double A = (xc * ss - xs * cs) / det, B = (xs * cc - xc * cs) / det;
    double fit = 0, res = 0;
    for (auto i = a0; i < a1; ++i)
    {
        const double y = A * std::cos (2 * pi * f * i / sr) + B * std::sin (2 * pi * f * i / sr);
        fit += y * y, res += (x[i] - y) * (x[i] - y);
    }
    (void) xx;
    return { fit, res };
}

// 中央の半分の、上向きのゼロ交差 (線形補間) から周波数
double estimateFrequency (const std::vector<float>& x)
{
    const auto n = x.size();
    double first = -1, last = -1;
    int count = 0;
    for (auto i = n / 4; i + 1 < n - n / 4; ++i)
        if (x[i] <= 0 && x[i + 1] > 0)
        {
            const double t = i + x[i] / (x[i] - x[i + 1]);
            if (first < 0)
                first = t;
            last = t;
            ++count;
        }
    return count > 1 ? (count - 1) * sr / (last - first) : 0;
}

double db (double v) { return 10 * std::log10 (std::max (v, 1e-30)); }

struct Row
{
    std::string material, lib;
    double ratio = 1, st = 0;
};

void measure (const Row& row, const Audio& in, const Result& r)
{
    const auto inN = framesOf (in);
    const auto target = static_cast<std::size_t> (std::llround (static_cast<double> (inN) * row.ratio));
    const auto outN = framesOf (r.out);
    float inPeakLevel = 0, outPeakLevel = 0;
    const auto inPeak = peakIndex (in, &inPeakLevel);
    const auto outPeak = r.ok ? peakIndex (r.out, &outPeakLevel) : 0;
    const long last = r.ok ? lastAbove (r.out, outPeakLevel * 1e-3f) : -1; // 出力の最大から -60 dB
    const long inLast = lastAbove (in, inPeakLevel * 1e-3f);
    const double expectedPeak = static_cast<double> (inPeak) * static_cast<double> (target) / static_cast<double> (inN);
    const double expectedLast = static_cast<double> (inLast) * static_cast<double> (target) / static_cast<double> (inN);
    std::printf ("%s,%s,%.2f,%+.0f,%d,%zu,%zu,%ld,%.2f,%.2f,%.3f,%.2f,%.3f",
                 row.material.c_str(), row.lib.c_str(), row.ratio, row.st, r.ok ? 1 : 0, target, outN,
                 static_cast<long> (outN) - static_cast<long> (target),
                 r.ok ? (static_cast<double> (outN) - 1 - static_cast<double> (last)) * 1000 / sr : -1.0, // 末尾の無音 (ms)
                 r.ok ? (static_cast<double> (last) - expectedLast) * 1000 / sr : 0.0,                     // 音の終わりのずれ (ms)
                 inPeakLevel > 0 ? outPeakLevel / inPeakLevel : 0.0,                                       // ピークの大きさ (出力 ÷ 元)
                 r.ok ? (static_cast<double> (outPeak) - expectedPeak) * 1000 / sr : 0.0,                  // ピークの位置のずれ (ms)
                 r.ok ? (static_cast<double> (outN) - 1 - static_cast<double> (outPeak)) * 1000 / sr : 0.0); // ピークから終点まで (ms)

    // 素材ごとの測定
    std::string extra;
    char buf[256];
    const double p = std::pow (2.0, row.st / 12.0);
    if (r.ok && (row.material == "sine440" || row.material == "stereo440_660"))
    {
        const double f = estimateFrequency (r.out[0]);
        const double want = 440.0 * p;
        // 純度: 測った周波数で当てはめた正弦波と、残り (振幅のゆれ、ほかの成分、ノイズ) の比。音程の誤差は cents で別に出す
        const auto own = fitSine (r.out[0], f > 0 ? f : want);
        std::snprintf (buf, sizeof buf, ",freq=%.2f,cents=%+.2f,sineSNRdB=%.1f", f, 1200 * std::log2 (f / want), db (own.first / own.second));
        extra += buf;
        if (row.material == "stereo440_660")
        {
            const double fr = estimateFrequency (r.out[1]);
            const auto leakL = fitSine (r.out[0], f * 1.5), leakR = fitSine (r.out[1], fr / 1.5), ownR = fitSine (r.out[1], fr > 0 ? fr : 660.0 * p);
            std::snprintf (buf, sizeof buf, ",leakL_dB=%.1f,leakR_dB=%.1f", db (leakL.first / own.first), db (leakR.first / ownR.first));
            extra += buf;
        }
        else
        {
            double diff = 0, sum = 0;
            for (std::size_t i = 0; i < outN; ++i)
                diff += std::pow (r.out[0][i] - r.out[1][i], 2), sum += std::pow (r.out[0][i], 2);
            std::snprintf (buf, sizeof buf, ",LminusR_dB=%.1f", db (diff / std::max (sum, 1e-30)));
            extra += buf;
        }
    }
    if (r.ok && row.material == "noise")
    {
        double l = 0, rr = 0, lr = 0, il = 0;
        for (std::size_t i = 0; i < outN; ++i)
            l += r.out[0][i] * r.out[0][i], rr += r.out[1][i] * r.out[1][i], lr += r.out[0][i] * r.out[1][i];
        for (std::size_t i = 0; i < inN; ++i)
            il += in[0][i] * in[0][i];
        std::snprintf (buf, sizeof buf, ",levelChange_dB=%.2f,LRcorr=%.3f", db ((l / outN) / (il / inN)), lr / std::sqrt (l * rr));
        extra += buf;
    }
    if (r.ok && row.material == "clicks")
    {
        // 打撃ごとに: 立ち上がり (局所の最大の半分を超えた最初) の時刻のずれ、-20 dB を超える幅 (にじみ)、前に漏れた音 (プリエコー)
        double errSum = 0, errMax = 0, widthSum = 0, preSum = 0, levelSum = 0;
        int n = 0;
        const double ratio = static_cast<double> (target) / static_cast<double> (inN);
        for (auto pos : clickPositions (inN))
        {
            const double e = pos * ratio;
            const double w = 0.45 * 12000 * ratio;
            const auto a0 = static_cast<long> (std::max (0.0, e - w)), a1 = static_cast<long> (std::min (static_cast<double> (outN) - 1, e + w));
            if (a1 <= a0)
                continue;
            float local = 0;
            for (long i = a0; i <= a1; ++i)
                local = std::max (local, absAt (r.out, static_cast<std::size_t> (i)));
            long onset = -1, first = -1, lastW = -1;
            for (long i = a0; i <= a1; ++i)
            {
                const float v = absAt (r.out, static_cast<std::size_t> (i));
                if (onset < 0 && v >= 0.5f * local)
                    onset = i;
                if (v >= 0.1f * local)
                {
                    if (first < 0)
                        first = i;
                    lastW = i;
                }
            }
            const double err = (onset - e) * 1000 / sr;
            errSum += err, errMax = std::max (errMax, std::abs (err));
            widthSum += (lastW - first) * 1000 / sr;
            double pre = 0, post = 0;
            for (long i = a0; i <= a1; ++i)
            {
                const double v = absAt (r.out, static_cast<std::size_t> (i));
                (i < static_cast<long> (e) - 48 ? pre : post) += v * v; // 1 ms より前に出た音
            }
            preSum += db (pre / std::max (post, 1e-30));
            levelSum += local / inPeakLevel;
            ++n;
        }
        if (n > 0)
        {
            std::snprintf (buf, sizeof buf, ",clickOnsetErrMeanMs=%.2f,clickOnsetErrMaxMs=%.2f,clickWidthMs=%.2f,preEchoDb=%.1f,clickLevel=%.3f",
                           errSum / n, errMax, widthSum / n, preSum / n, levelSum / n);
            extra += buf;
        }
    }
    std::printf ("%s,%s\n", extra.c_str(), r.note.c_str());
}

void header()
{
    std::printf ("material,lib,ratio,semitones,ok,targetFrames,outFrames,lengthDiff,tailSilenceMs,soundEndErrMs,peakLevel,peakPosErrMs,peakToEndMs,details,note\n");
}

void writeWav (const std::string& path, const Audio& a)
{
    FILE* f = std::fopen (path.c_str(), "wb");
    if (! f)
        return;
    const auto n = static_cast<std::uint32_t> (framesOf (a));
    const std::uint16_t ch = static_cast<std::uint16_t> (a.size()), fmt = 3, bits = 32;
    const std::uint32_t rate = static_cast<std::uint32_t> (sr), bytes = n * ch * 4, byteRate = rate * ch * 4, riff = 36 + bytes, sixteen = 16;
    const std::uint16_t align = static_cast<std::uint16_t> (ch * 4);
    std::fwrite ("RIFF", 1, 4, f), std::fwrite (&riff, 4, 1, f), std::fwrite ("WAVEfmt ", 1, 8, f), std::fwrite (&sixteen, 4, 1, f);
    std::fwrite (&fmt, 2, 1, f), std::fwrite (&ch, 2, 1, f), std::fwrite (&rate, 4, 1, f), std::fwrite (&byteRate, 4, 1, f);
    std::fwrite (&align, 2, 1, f), std::fwrite (&bits, 2, 1, f), std::fwrite ("data", 1, 4, f), std::fwrite (&bytes, 4, 1, f);
    for (std::uint32_t i = 0; i < n; ++i)
        for (auto& c : a)
            std::fwrite (&c[i], 4, 1, f);
    std::fclose (f);
}

long maxRssBytes()
{
    rusage u {};
    getrusage (RUSAGE_SELF, &u);
    return u.ru_maxrss; // macOS はバイト
}

const double ratios[] = { 0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 4.0, 8.0 };
const double pitches[] = { -12, -5, 0, 7, 12 };
} // namespace

int main (int argc, char** argv)
{
    const std::string mode = argc > 1 ? argv[1] : "matrix";
    if (mode == "matrix")
    {
        auto m = materials();
        header();
        const auto one = [&] (const std::string& mat, const std::string& lib, double ratio, double st) {
            const auto& in = m.at (mat);
            const auto target = static_cast<std::size_t> (std::llround (static_cast<double> (framesOf (in)) * ratio));
            measure ({ mat, lib, ratio, st }, in, run (lib, in, target, st));
            std::fflush (stdout);
        };
        // タイムストレッチ
        for (const char* mat : { "sine440", "stereo440_660", "clicks", "noise", "riser", "revcym", "impact", "impact_rev", "riser_hit" })
            for (double ratio : ratios)
                for (const char* lib : { "rb", "ss", "bg" })
                    one (mat, lib, ratio, 0);
        // ピッチシフト (長さはそのまま)
        for (const char* mat : { "sine440", "stereo440_660", "clicks", "riser_hit" })
            for (double st : pitches)
                for (const char* lib : { "rb", "ss", "bg" })
                    one (mat, lib, 1.0, st);
        // 組み合わせ
        for (const char* mat : { "sine440", "clicks", "riser_hit" })
            for (auto [ratio, st] : { std::pair { 2.0, 7.0 }, { 0.5, -5.0 }, { 4.0, -12.0 }, { 0.25, 12.0 } })
                for (const char* lib : { "rb", "ss", "bg" })
                    one (mat, lib, ratio, st);
        // 短い素材 (既定と、小さい block の Signalsmith)
        for (const char* mat : { "short30ms", "short100ms" })
            for (double ratio : ratios)
                for (const char* lib : { "rb", "ss", "ss-small", "bg" })
                    one (mat, lib, ratio, 0);
        // 小さい block の Signalsmith: トランジェントと大きな倍率
        for (const char* mat : { "clicks", "sine440", "riser_hit" })
            for (double ratio : { 0.25, 2.0, 4.0, 8.0 })
                one (mat, "ss-small", ratio, 0);
        return 0;
    }
    if (mode == "listen" && argc > 2)
    {
        const std::string dir = argv[2];
        auto m = materials();
        struct L { const char* mat; double ratio, st; };
        const L list[] = { { "riser", 0.5, 0 }, { "riser", 2, 0 }, { "riser", 4, 0 }, { "riser", 8, 0 },
                           { "revcym", 0.25, 0 }, { "revcym", 2, 0 }, { "revcym", 8, 0 },
                           { "impact", 2, 0 }, { "impact", 4, 0 }, { "impact", 1, -12 }, { "impact", 1, 7 }, { "impact", 1, 12 },
                           { "riser_hit", 0.25, 0 }, { "riser_hit", 2, 0 }, { "riser_hit", 2, 7 }, { "revcym", 0.5, -5 },
                           { "clicks", 4, 0 }, { "sine440", 8, 0 } };
        std::map<std::string, bool> originals;
        for (const auto& l : list)
        {
            const auto& in = m.at (l.mat);
            if (! originals[l.mat])
                writeWav (dir + "/" + l.mat + "__original.wav", in), originals[l.mat] = true;
            const auto target = static_cast<std::size_t> (std::llround (static_cast<double> (framesOf (in)) * l.ratio));
            char cond[64];
            std::snprintf (cond, sizeof cond, "x%g_%+gst", l.ratio, l.st);
            for (const char* lib : { "rb", "ss", "bg" })
            {
                const auto r = run (lib, in, target, l.st);
                const std::string name = std::string (lib) == "rb" ? "rubberband" : std::string (lib) == "ss" ? "signalsmith" : "bungee";
                if (r.ok)
                    writeWav (dir + "/" + l.mat + "__" + cond + "__" + name + ".wav", r.out);
            }
        }
        return 0;
    }
    if (mode == "render" && argc > 6)
    {
        // 1 つの条件を WAV に (確かめる用): render <lib> <素材> <倍率> <半音> <出力.wav>
        auto m = materials();
        const auto& in = m.at (argv[3]);
        const auto target = static_cast<std::size_t> (std::llround (static_cast<double> (framesOf (in)) * std::atof (argv[4])));
        const auto r = run (argv[2], in, target, std::atof (argv[5]));
        writeWav (argv[6], r.out);
        return r.ok ? 0 : 1;
    }
    if (mode == "perf" && argc > 5)
    {
        const std::string lib = argv[2];
        const double seconds = std::atof (argv[3]), ratio = std::atof (argv[4]), st = std::atof (argv[5]);
        auto in = riser (seconds, 3);
        const long base = maxRssBytes();
        const auto target = static_cast<std::size_t> (std::llround (static_cast<double> (framesOf (in)) * ratio));
        const auto r = run (lib, in, target, st);
        const long peak = maxRssBytes();
        const double outBytes = static_cast<double> (framesOf (r.out)) * 2 * 4;
        std::printf ("%s,%g,%g,%+g,initMs=%.2f,processMs=%.1f,realtimeFactor=%.1f,peakRssDeltaMB=%.1f,outputMB=%.1f,ok=%d\n", lib.c_str(), seconds, ratio, st,
                     r.initMs, r.processMs, (seconds * ratio * 1000) / std::max (r.processMs, 1e-6), (peak - base) / 1048576.0, outBytes / 1048576.0, r.ok ? 1 : 0);
        return 0;
    }
    if (mode == "threads")
    {
        // 4 インスタンスを同時に (別々のスレッド)。それぞれ 1 つのときとビット単位で同じか
        auto in = riser (2.0, 5);
        for (const char* lib : { "rb", "ss", "bg" })
        {
            const auto target = static_cast<std::size_t> (framesOf (in) * 2);
            const auto alone = run (lib, in, target, 3);
            std::vector<Result> res (4);
            std::vector<std::thread> th;
            for (int k = 0; k < 4; ++k)
                th.emplace_back ([&, k] { res[static_cast<std::size_t> (k)] = run (lib, in, target, 3); });
            for (auto& t : th)
                t.join();
            int same = 0;
            for (auto& r : res)
                same += r.out == alone.out ? 1 : 0;
            // 同じ設定で 2 回 (順に): 同じか (再現性)
            const auto again = run (lib, in, target, 3);
            std::printf ("%s: concurrent identical to alone %d/4, repeat identical %d\n", lib, same, again.out == alone.out ? 1 : 0);
        }
        return 0;
    }
    std::fprintf (stderr, "usage: stretch_eval matrix | listen <dir> | perf <rb|ss|ss-small|bg> <seconds> <ratio> <semitones> | threads\n");
    return 2;
}
