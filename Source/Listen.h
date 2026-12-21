#pragma once
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "ChordTheory.h"

// =====================================================================
//  Vega Productions Chords — Listen
//  Audio in -> key, tempo, chords and the notes that were played/sung.
//  Everything here is offline analysis; it never runs on the audio thread.
// =====================================================================
namespace vch::listen
{
constexpr double kRate = 22050.0;          // analysis sample rate
constexpr double kMaxSection = 40.0;       // seconds analysed at a time
constexpr int kMaxBars = 16;

struct Note { double start = 0, len = 0; int pitch = 60; float vel = 0.8f; };    // seconds from the start of the section
enum Source { Auto = 0, SingleLine, FullMix };

struct Options { double bpm = 0; int source = Auto; bool recorded = false; bool wholeFile = true; int extension = Ninths; };

struct Analysis
{
    bool ok = false; juce::String error;
    double seconds = 0, bpm = 120, offset = 0;       // offset = time of bar 1, beat 1
    bool single = false, lineIsBass = false;
    int bars = 4, key = 9, scale = 1;
    std::vector<Chord> chords; std::vector<int> beats;
    std::vector<Note> bass, melody;
    std::array<float, 16> rhythm {};                 // how strongly each 16th of the bar is played, 0..1
    double beatOf (double sec) const { return (sec - offset) * bpm / 60.0; }
};

// ---------------------------------------------------------------- helpers
inline float hzToMidi (double hz) { return (float) (69.0 + 12.0 * std::log2 (hz / 440.0)); }
inline double midiToHz (double m) { return 440.0 * std::pow (2.0, (m - 69.0) / 12.0); }

inline std::vector<float> filtered (const std::vector<float>& x, double fs, double hz, bool high, int passes = 2)
{
    std::vector<float> y (x);
    auto c = high ? juce::IIRCoefficients::makeHighPass (fs, hz) : juce::IIRCoefficients::makeLowPass (fs, hz);
    for (int p = 0; p < passes; ++p) { juce::IIRFilter f; f.setCoefficients (c); f.processSamples (y.data(), (int) y.size()); }
    return y;
}

inline std::vector<float> resampleTo (const std::vector<float>& in, double from, double to)
{
    if (std::abs (from - to) < 0.5 || in.empty()) return in;
    auto src = from > to ? filtered (in, from, to * 0.42, false, 3) : in;
    const double step = from / to; const auto n = (size_t) ((double) in.size() / step);
    std::vector<float> out (n);
    const auto at = [&] (juce::int64 i) { return i < 0 || i >= (juce::int64) src.size() ? 0.0f : src[(size_t) i]; };
    for (size_t i = 0; i < n; ++i)
    {   // 4-point cubic
        const double p = (double) i * step; const auto k = (juce::int64) p; const float t = (float) (p - (double) k);
        const float a = at (k - 1), b = at (k), c = at (k + 1), d = at (k + 2);
        out[i] = b + 0.5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
    }
    return out;
}

/** Magnitude spectrogram, Hann window, frames centred on i * hop. */
struct Spectrogram
{
    int size = 0, hop = 0; std::vector<std::vector<float>> mag;
    Spectrogram (const std::vector<float>& x, int order, int windowLen, int hopLen) : size (1 << order), hop (hopLen)
    {
        juce::dsp::FFT fft (order); std::vector<float> buf ((size_t) size * 2), win ((size_t) windowLen);
        for (int i = 0; i < windowLen; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) windowLen);
        const float norm = 4.0f / (float) windowLen;
        for (int c = 0; c < (int) x.size(); c += hop)
        {
            std::fill (buf.begin(), buf.end(), 0.0f);
            for (int i = 0; i < windowLen; ++i) { const int k = c + i - windowLen / 2; if (k >= 0 && k < (int) x.size()) buf[(size_t) i] = x[(size_t) k] * win[(size_t) i]; }
            fft.performFrequencyOnlyForwardTransform (buf.data(), true);
            std::vector<float> m ((size_t) size / 2); for (size_t i = 0; i < m.size(); ++i) m[i] = buf[i] * norm;
            mag.push_back (std::move (m));
        }
    }
    double binHz() const { return kRate / size; }
};

struct Peak { float hz, mag; };
inline std::vector<Peak> peaksOf (const std::vector<float>& m, double binHz, double lo, double hi)
{
    std::vector<Peak> out; const int a = std::max (2, (int) (lo / binHz)), b = std::min ((int) m.size() - 2, (int) (hi / binHz));
    for (int i = a; i <= b; ++i)
        if (m[(size_t) i] > m[(size_t) i - 1] && m[(size_t) i] >= m[(size_t) i + 1] && m[(size_t) i] > 1.0e-5f)
        {
            const float l = std::log (m[(size_t) i - 1] + 1e-9f), c = std::log (m[(size_t) i]), r = std::log (m[(size_t) i + 1] + 1e-9f), den = l - 2 * c + r;
            const float d = std::abs (den) > 1e-9f ? juce::jlimit (-0.5f, 0.5f, 0.5f * (l - r) / den) : 0.0f;
            out.push_back ({ (float) ((i + d) * binHz), m[(size_t) i] });
        }
    return out;
}

// ---------------------------------------------------------------- pitch of a single line (YIN + Viterbi)
struct Frame { float midi = 0, clarity = 0, rms = 0; };      // midi 0 = no note
struct Track { double hop = 256.0 / kRate; std::vector<Frame> f; };

inline Track trackPitch (const std::vector<float>& x, double fmin, double fmax)
{
    constexpr int order = 12, N = 1 << order, hop = 256;
    const int tmin = std::max (2, (int) (kRate / fmax)), tmax = (int) (kRate / fmin), W = std::min (1200, N - tmax - 2);
    Track tr; juce::dsp::FFT fft (order);
    std::vector<float> A ((size_t) N * 2), B ((size_t) N * 2); std::vector<double> sq ((size_t) (W + tmax) + 1);
    std::vector<float> d ((size_t) tmax + 2);
    struct Cand { float midi, cost; };
    std::vector<std::vector<Cand>> cands;
    float peakRms = 0;
    for (int c = 0; c < (int) x.size(); c += hop)
    {
        std::fill (A.begin(), A.end(), 0.0f); std::fill (B.begin(), B.end(), 0.0f);
        const int span = W + tmax, s0 = c - span / 2;
        sq[0] = 0;
        for (int i = 0; i < span; ++i)
        {
            const int k = s0 + i; const float v = k >= 0 && k < (int) x.size() ? x[(size_t) k] : 0.0f;
            B[(size_t) i] = v; if (i < W) A[(size_t) i] = v; sq[(size_t) i + 1] = sq[(size_t) i] + (double) v * v;
        }
        double e = 0; int cnt = 0; for (int i = -512; i < 512; ++i) { const int k = c + i; if (k >= 0 && k < (int) x.size()) { e += (double) x[(size_t) k] * x[(size_t) k]; ++cnt; } }
        Frame fr; fr.rms = (float) std::sqrt (e / std::max (1, cnt)); peakRms = std::max (peakRms, fr.rms);
        std::vector<Cand> cs;
        if (sq[(size_t) span] > 1e-8 * span)
        {
            fft.performRealOnlyForwardTransform (A.data()); fft.performRealOnlyForwardTransform (B.data());
            auto* a = reinterpret_cast<std::complex<float>*> (A.data()); auto* b = reinterpret_cast<std::complex<float>*> (B.data());
            for (int i = 0; i < N; ++i) b[i] = std::conj (a[i]) * b[i];
            fft.performRealOnlyInverseTransform (B.data());
            double run = 0; d[0] = 1;
            for (int t = 1; t <= tmax; ++t)
            {
                const double diff = std::max (0.0, sq[(size_t) W] + (sq[(size_t) (t + W)] - sq[(size_t) t]) - 2.0 * B[(size_t) t]);
                run += diff; d[(size_t) t] = run > 0 ? (float) (diff * t / run) : 1.0f;
            }
            float best = 1;
            for (int t = tmin; t < tmax; ++t)
                if (d[(size_t) t] < 0.45f && d[(size_t) t] < d[(size_t) t - 1] && d[(size_t) t] <= d[(size_t) t + 1])
                {
                    const float a0 = d[(size_t) t - 1], b0 = d[(size_t) t], c0 = d[(size_t) t + 1], den = a0 - 2 * b0 + c0;
                    const double tt = t + (std::abs (den) > 1e-9f ? 0.5 * (a0 - c0) / den : 0.0);
                    cs.push_back ({ hzToMidi (kRate / tt), b0 + 0.05f * (float) std::log2 (tt / tmin) });
                    best = std::min (best, b0);
                }
            std::sort (cs.begin(), cs.end(), [] (const Cand& p, const Cand& q) { return p.cost < q.cost; });
            if (cs.size() > 6) cs.resize (6);
            fr.clarity = 1.0f - best;
        }
        tr.f.push_back (fr); cands.push_back (std::move (cs));
    }
    // Viterbi: smooth path through the candidates, index 0 = unvoiced
    const float gate = std::max (0.0012f, peakRms * 0.03f), unvoiced = 0.42f, flip = 0.10f;
    std::vector<std::vector<float>> cost (cands.size()); std::vector<std::vector<int>> from (cands.size());
    for (size_t i = 0; i < cands.size(); ++i)
    {
        if (tr.f[i].rms < gate) cands[i].clear();
        const size_t n = cands[i].size() + 1; cost[i].assign (n, 0); from[i].assign (n, 0);
        for (size_t s = 0; s < n; ++s)
        {
            const float local = s == 0 ? unvoiced : cands[i][s - 1].cost;
            if (i == 0) { cost[i][s] = local; continue; }
            float best = 1e9f;
            for (size_t q = 0; q < cost[i - 1].size(); ++q)
            {
                float t = 0;
                if ((q == 0) != (s == 0)) t = flip;
                else if (s > 0) t = std::min (0.35f, 0.035f * std::abs (cands[i][s - 1].midi - cands[i - 1][q - 1].midi));
                if (cost[i - 1][q] + t < best) { best = cost[i - 1][q] + t; from[i][s] = (int) q; }
            }
            cost[i][s] = best + local;
        }
    }
    if (! cands.empty())
    {
        int s = (int) (std::min_element (cost.back().begin(), cost.back().end()) - cost.back().begin());
        for (size_t i = cands.size(); i-- > 0;) { tr.f[i].midi = s == 0 ? 0.0f : cands[i][(size_t) s - 1].midi; s = from[i][(size_t) s]; }
    }
    return tr;
}

/** Turn a pitch curve into notes: tolerates vibrato, scoops and singers who are a bit sharp or flat. */
inline std::vector<Note> notesFrom (const Track& tr, double minLen = 0.07)
{
    std::vector<Note> out; const auto& f = tr.f; const int n = (int) f.size(); if (n < 4) return out;
    double sx = 0, sy = 0; float peak = 1e-6f;
    for (auto& a : f) if (a.midi > 0) { const double ph = juce::MathConstants<double>::twoPi * a.midi; sx += std::cos (ph) * a.clarity; sy += std::sin (ph) * a.clarity; peak = std::max (peak, a.rms); }
    const float tuning = (float) (std::atan2 (sy, sx) / juce::MathConstants<double>::twoPi);
    auto median = [] (std::vector<float> v) { std::nth_element (v.begin(), v.begin() + (long) v.size() / 2, v.end()); return v[v.size() / 2]; };
    // vibrato-smoothed curve
    std::vector<float> s ((size_t) n, 0.0f);
    for (int i = 0; i < n; ++i)
    {
        if (f[(size_t) i].midi <= 0) continue;
        std::vector<float> w; for (int k = std::max (0, i - 5); k <= std::min (n - 1, i + 5); ++k) if (f[(size_t) k].midi > 0) w.push_back (f[(size_t) k].midi);
        s[(size_t) i] = median (w) - tuning;
    }
    auto close = [&] (int a, int b)
    {
        if (b - a < 2) return;
        std::vector<float> w; float r = 0; for (int i = a + (b - a) / 4; i < b; ++i) w.push_back (s[(size_t) i]); for (int i = a; i < b; ++i) r = std::max (r, f[(size_t) i].rms);
        Note nt; nt.start = a * tr.hop; nt.len = (b - a) * tr.hop; nt.pitch = juce::roundToInt (median (w)); nt.vel = juce::jlimit (0.25f, 1.0f, 0.35f + 0.65f * std::sqrt (r / peak));
        out.push_back (nt);
    };
    const int hold = std::max (3, (int) (0.055 / tr.hop)), minSeg = std::max (3, (int) (0.06 / tr.hop));
    int start = -1; float centre = 0; int away = 0;
    for (int i = 0; i <= n; ++i)
    {
        const bool v = i < n && s[(size_t) i] > 0;
        if (! v) { if (start >= 0) close (start, i); start = -1; continue; }
        if (start < 0) { start = i; centre = s[(size_t) i]; away = 0; continue; }
        // same pitch struck again: level jumps back up
        if (i - start >= minSeg && i + 2 < n)
        {
            float lo = 1e9f; for (int k = std::max (start, i - 5); k < i; ++k) lo = std::min (lo, f[(size_t) k].rms);
            if (f[(size_t) i + 2].rms > lo * 1.7f && f[(size_t) i + 2].rms > peak * 0.18f && f[(size_t) i].rms <= f[(size_t) i + 2].rms) { close (start, i); start = i; centre = s[(size_t) i]; away = 0; continue; }
        }
        if (std::abs (s[(size_t) i] - centre) > 0.65f) { if (++away >= hold) { const int b = i - away + 1; close (start, b); start = b; centre = s[(size_t) i]; away = 0; } }
        else { away = 0; centre += 0.12f * (s[(size_t) i] - centre); }
    }
    // tidy: join slivers, drop blips
    std::vector<Note> t;
    for (size_t i = 0; i < out.size(); ++i)
    {
        auto x = out[i];
        const bool touch = ! t.empty() && x.start - (t.back().start + t.back().len) < 0.03;
        if (touch && x.pitch == t.back().pitch && (x.len < 0.09 || t.back().len < 0.06)) { t.back().len = x.start + x.len - t.back().start; continue; }
        if (x.len < minLen)
        {   // a scoop belongs to the note it leads into
            if (i + 1 < out.size() && out[i + 1].start - (x.start + x.len) < 0.02) { out[i + 1].len += out[i + 1].start - x.start; out[i + 1].start = x.start; }
            continue;
        }
        t.push_back (x);
    }
    return t;
}

// ---------------------------------------------------------------- top line of a full mix (harmonic salience + Viterbi)
inline Track trackMelody (const std::vector<float>& x)
{
    constexpr int lo = 55, hi = 88, per = 3, bins = (hi - lo) * per + 1, hop = 512;
    Spectrogram sp (x, 12, 2048, hop); Track tr; tr.hop = hop / kRate;
    std::vector<std::vector<float>> sal; std::vector<float> tops;
    for (auto& m : sp.mag)
    {
        std::vector<float> s ((size_t) bins, 0.0f);
        for (auto& p : peaksOf (m, sp.binHz(), 170, 5000))
            for (int h = 1; h <= 6; ++h)
            {
                const float b = (hzToMidi (p.hz / h) - lo) * per; const int c = juce::roundToInt (b);
                for (int k = c - 1; k <= c + 1; ++k) if (k >= 0 && k < bins) s[(size_t) k] += std::sqrt (p.mag) * std::pow (0.72f, (float) (h - 1)) * std::max (0.0f, 1.0f - std::abs (k - b) * 0.6f);
            }
        tops.push_back (*std::max_element (s.begin(), s.end())); sal.push_back (std::move (s));
    }
    if (sal.empty()) return tr;
    auto srt = tops; std::sort (srt.begin(), srt.end()); const float ref = std::max (1e-6f, srt[srt.size() * 9 / 10]);
    std::vector<float> cost ((size_t) bins + 1, 0.0f); std::vector<std::vector<short>> from;
    for (auto& s : sal)
    {
        std::vector<float> nc ((size_t) bins + 1); std::vector<short> fr ((size_t) bins + 1);
        const float bestV = *std::min_element (cost.begin(), cost.end() - 1); const int bestI = (int) (std::min_element (cost.begin(), cost.end() - 1) - cost.begin());
        for (int b = 0; b <= bins; ++b)
        {
            float best; int bi;
            if (b == bins) { best = cost[(size_t) bins]; bi = bins; if (bestV + 0.25f < best) { best = bestV + 0.25f; bi = bestI; } nc[(size_t) b] = best + 0.62f; }
            else
            {
                best = cost[(size_t) bins] + 0.25f; bi = bins;
                if (bestV + 0.40f < best) { best = bestV + 0.40f; bi = bestI; }
                for (int k = std::max (0, b - 9); k <= std::min (bins - 1, b + 9); ++k) { const float c = cost[(size_t) k] + 0.045f * (float) std::abs (k - b); if (c < best) { best = c; bi = k; } }
                nc[(size_t) b] = best + 1.0f - std::min (1.0f, s[(size_t) b] / ref) - 0.10f * (float) b / bins;
            }
            fr[(size_t) b] = (short) bi;
        }
        cost.swap (nc); from.push_back (std::move (fr));
    }
    int b = (int) (std::min_element (cost.begin(), cost.end()) - cost.begin()); tr.f.resize (sal.size());
    for (size_t i = sal.size(); i-- > 0;)
    {
        if (b < bins) { tr.f[i].midi = lo + (float) b / per; tr.f[i].clarity = 0.7f; tr.f[i].rms = sal[i][(size_t) b]; }
        b = from[i][(size_t) b];
    }
    return tr;
}

// ---------------------------------------------------------------- tempo + bar 1
struct Onsets { double hop = 256.0 / kRate; std::vector<float> all, low; };
inline Onsets onsetsOf (const std::vector<float>& x)
{
    Spectrogram sp (x, 10, 1024, 256); Onsets o; const size_t n = sp.mag.size(); o.all.assign (n, 0); o.low.assign (n, 0);
    auto lg = [] (float v) { return std::log1p (400.0f * v); };
    for (size_t i = 1; i < n; ++i)
        for (size_t b = 1; b < sp.mag[i].size(); ++b)
        { const float d = lg (sp.mag[i][b]) - lg (sp.mag[i - 1][b]); if (d > 0) { o.all[i] += d; if (b <= 7) o.low[i] += d; } }
    for (auto* v : { &o.all, &o.low })
    {   // remove the slow trend, normalise
        std::vector<float> y (n); double run = 0; const int w = 20; float mx = 1e-6f;
        for (int i = 0; i < (int) n + w; ++i) { if (i < (int) n) run += (*v)[(size_t) i]; if (i > 2 * w) run -= (*v)[(size_t) (i - 2 * w - 1)]; const int c = i - w; if (c >= 0) { y[(size_t) c] = std::max (0.0f, (*v)[(size_t) c] - (float) (run / (2 * w + 1))); mx = std::max (mx, y[(size_t) c]); } }
        for (auto& q : y) q /= mx; v->swap (y);
    }
    return o;
}
inline float lerpAt (const std::vector<float>& v, double p) { if (p < 0 || p >= (double) v.size() - 1) return 0; const auto i = (size_t) p; const float t = (float) (p - (double) i); return v[i] * (1 - t) + v[i + 1] * t; }

/** 'loopSeconds' > 0: the clip is a whole file, so prefer tempos that make it an exact number of bars. */
inline double findTempo (const Onsets& o, double loopSeconds, bool& exactLoop)
{
    exactLoop = false; const int n = (int) o.all.size(); if (n < 80) return 120;
    std::vector<float> e ((size_t) n); for (int i = 0; i < n; ++i) e[(size_t) i] = o.all[(size_t) i] + 0.6f * o.low[(size_t) i];
    const int maxLag = std::min (n - 2, (int) (16.0 / o.hop)); std::vector<float> ac ((size_t) maxLag + 1);
    for (int l = 0; l <= maxLag; ++l) { double s = 0; for (int i = 0; i + l < n; ++i) s += (double) e[(size_t) i] * e[(size_t) (i + l)]; ac[(size_t) l] = (float) (s / (n - l)); }
    for (size_t i = 1; i + 1 < ac.size(); ++i) ac[i] = std::max (ac[i], 0.7f * std::max (ac[i - 1], ac[i + 1]));
    auto score = [&] (double bpm)
    {
        const double beat = 60.0 / bpm / o.hop; double s = 0, w = 0;
        for (double k : { 0.5, 1.0, 2.0, 3.0, 4.0, 8.0, 16.0 }) { if (k * beat >= maxLag) break; const double g = k == 3.0 ? 0.4 : (k == 0.5 ? 0.5 : 1.0); s += g * lerpAt (ac, k * beat); w += g; }
        const double oct = std::log2 (bpm / 118.0); return s / std::max (1.0, w) * std::exp (-0.5 * oct * oct / (0.55 * 0.55));
    };
    double best = 120, bs = -1; for (double b = 62; b <= 190; b += 0.1) { const double s = score (b); if (s > bs) { bs = s; best = b; } }
    if (loopSeconds > 0.8)
    {
        double lb = 0, ls = -1;
        for (int bars : { 1, 2, 3, 4, 6, 8, 12, 16 })
        {
            const double b = bars * 240.0 / loopSeconds; if (b < 66 || b > 186) continue;
            const bool whole = std::abs (b - std::round (b)) < 0.06;                 // producers use whole-number tempos
            const double s = score (b) * (whole ? 1.45 : 1.0) * (bars == 3 || bars == 6 || bars == 12 ? 0.75 : 1.0); if (s > ls) { ls = s; lb = b; }
        }
        const bool whole = std::abs (lb - std::round (lb)) < 0.06;
        if (lb > 0 && ls > bs * (whole ? 0.55 : 0.92)) { exactLoop = true; return std::abs (lb - std::round (lb)) < 0.06 ? std::round (lb) : lb; }
    }
    return std::abs (best - std::round (best)) < 0.35 ? std::round (best) : best;
}

inline double findBeat (const Onsets& o, double bpm, double firstSound)
{
    const double beat = 60.0 / bpm / o.hop; double best = 0, bs = -1, zero = 0;
    for (double p = 0; p < beat; p += 0.5)
    {
        double s = 0; int c = 0; for (double t = p; t < (double) o.all.size(); t += beat, ++c) s += o.all[(size_t) t] + 1.5 * o.low[(size_t) t] + 0.25 * lerpAt (o.all, t + beat * 0.5);
        s /= std::max (1, c); if (p < 2.5 || p > beat - 2.5) zero = std::max (zero, s); if (s > bs) { bs = s; best = p; }
    }
    if (firstSound > 0.1)
    {   // silence first: the music most likely starts on beat 1
        const double p = firstSound / o.hop; double s = 0; int c = 0;
        for (double t = p; t < (double) o.all.size(); t += beat, ++c) { float v = 0; for (int k = -2; k <= 3; ++k) v = std::max (v, lerpAt (o.all, t + k) + 1.5f * lerpAt (o.low, t + k)); s += v; }
        if (s / std::max (1, c) > bs * 0.45) return firstSound;
        return best * o.hop;
    }
    if (zero > bs * 0.75 || best > beat - 3) best = 0;      // a clip that starts on the beat almost always starts on beat 1
    return best * o.hop;
}

// ---------------------------------------------------------------- chroma, key, chords
using Chroma = std::array<float, 12>;
inline std::vector<Chroma> chromaOf (const std::vector<float>& x, double& hopSec)
{
    Spectrogram sp (x, 13, 6144, 1024); hopSec = 1024 / kRate; std::vector<Chroma> out;
    for (auto& m : sp.mag)
    {
        Chroma c {}; auto pk = peaksOf (m, sp.binHz(), 60, 1900); float top = 0; for (auto& p : pk) top = std::max (top, p.mag);
        for (auto& p : pk)
        {
            if (p.mag < top * 0.02f) continue;
            float w = std::pow (p.mag, 0.6f) * std::min (1.0f, 900.0f / p.hz);
            for (auto& q : pk) if (q.hz < p.hz * 0.6f && q.mag > p.mag * 0.7f) for (float h : { 3.0f, 5.0f, 7.0f }) if (std::abs (p.hz / q.hz - h) < 0.02f * h) w *= 0.35f;    // likely just an overtone
            const float md = hzToMidi (p.hz); const int r = juce::roundToInt (md); w *= std::max (0.0f, 1.0f - 1.6f * std::abs (md - (float) r));
            c[(size_t) (((r % 12) + 12) % 12)] += w;
        }
        out.push_back (c);
    }
    return out;
}

inline float corr12 (const Chroma& a, const float* t)
{
    float ma = 0, mt = 0; for (int i = 0; i < 12; ++i) { ma += a[(size_t) i]; mt += t[i]; } ma /= 12; mt /= 12;
    float n = 0, x = 0, y = 0; for (int i = 0; i < 12; ++i) { const float p = a[(size_t) i] - ma, q = t[i] - mt; n += p * q; x += p * p; y += q * q; }
    return x < 1e-9f ? 0.0f : n / std::sqrt (x * y);
}

inline std::pair<int, bool> findKey (const Chroma& h, int firstRoot)
{
    static const float maj[12] { 6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f };
    static const float mnr[12] { 6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f };
    float best = -9; std::pair<int, bool> r { 0, false };
    for (int k = 0; k < 12; ++k) for (int m = 0; m < 2; ++m)
    {
        float t[12]; for (int i = 0; i < 12; ++i) t[(i + k) % 12] = (m ? mnr : maj)[i];
        const float s = corr12 (h, t) + (k == firstRoot ? 0.15f : 0.0f);
        if (s > best) { best = s; r = { k, m == 1 }; }
    }
    return r;
}

/** Chords of a full mix, one decision per half bar. 'bassPc' = bass pitch class per half bar, -1 if unknown. */
inline std::vector<Chord> findChords (const std::vector<Chroma>& seg, const std::vector<int>& bassPc)
{
    static const int quals[] { Maj, Min, Dom7, Maj7, Min7, Min9, Maj9, HalfDim7, Sus4, Dom7Sus4 };
    static const float prior[] { 0.05f, 0.05f, 0.0f, 0.03f, 0.05f, 0.0f, 0.0f, -0.05f, -0.07f, -0.05f };
    constexpr int Q = 10, S = 12 * Q; const size_t n = seg.size(); std::vector<Chord> out (n); if (n == 0) return out;
    std::vector<std::array<float, S>> c (n); std::vector<std::array<int, S>> from (n);
    for (size_t i = 0; i < n; ++i)
    {
        int prev = 0; if (i > 0) prev = (int) (std::max_element (c[i - 1].begin(), c[i - 1].end()) - c[i - 1].begin());
        float energy = 0; for (float v : seg[i]) energy += v;
        for (int s = 0; s < S; ++s)
        {
            const int root = s / Q, q = quals[s % Q]; float t[12] {}; int k = 0;
            for (int iv : intervals (q)) { static const float w[] { 1.0f, 1.0f, 0.75f, 0.75f, 0.55f, 0.5f }; t[(root + iv) % 12] = w[std::min (5, k++)]; }
            float e = energy < 1e-4f ? 0.0f : corr12 (seg[i], t) + prior[s % Q];
            if (bassPc[i] == root) e += 0.28f;
            const float stay = i > 0 ? c[i - 1][(size_t) s] + (i % 2 == 1 ? 0.14f : 0.06f) : 0.0f, move = i > 0 ? c[i - 1][(size_t) prev] : 0.0f;
            c[i][(size_t) s] = e + std::max (stay, move); from[i][(size_t) s] = stay >= move ? s : prev;
        }
    }
    int s = (int) (std::max_element (c[n - 1].begin(), c[n - 1].end()) - c[n - 1].begin());
    for (size_t i = n; i-- > 0;) { out[i] = { s / Q, quals[s % Q], {} }; s = from[i][(size_t) s]; }
    return out;
}

/** Chords that fit under a single line: one per bar, from the key. */
inline std::vector<Chord> harmonise (const Analysis& a, const std::vector<Note>& line, bool isBass, int extension)
{
    const auto dia = diatonic (a.key, a.scale, Triads), full = diatonic (a.key, a.scale, extension); const bool minor = scaleIsMinor (a.scale);
    std::vector<std::array<float, 7>> c ((size_t) a.bars); std::vector<std::array<int, 7>> from ((size_t) a.bars);
    for (int b = 0; b < a.bars; ++b)
    {
        Chroma h {}; int rootPc = -1; double bestRoot = 0;
        for (auto& n : line)
        {
            const double s = a.beatOf (n.start) - b * 4, e = s + n.len * a.bpm / 60.0, l = std::min (4.0, e) - std::max (0.0, s); if (l <= 0) continue;
            const double st = s - std::floor (s + 0.12); const double w = l * (std::abs (st) < 0.15 ? 1.5 : 1.0) * (s < 0.3 ? 1.6 : 1.0);
            h[(size_t) (n.pitch % 12)] += (float) w; if (w > bestRoot) { bestRoot = w; rootPc = n.pitch % 12; }
        }
        float tot = 1e-6f; for (float v : h) tot += v;
        for (int d = 0; d < 7; ++d)
        {
            float e = 0; int k = 0; for (int iv : intervals (dia[(size_t) d].quality)) { e += h[(size_t) ((dia[(size_t) d].root + iv) % 12)] * (k == 0 ? 1.1f : 1.0f); ++k; }
            e = 2.0f * e / tot; if (isBass && dia[(size_t) d].root == rootPc) e += 2.0f;
            if (isDim (dia[(size_t) d].quality)) e -= isBass ? 0.3f : 0.9f;
            if (b == 0 && d == 0) e += 0.5f;
            if (a.bars > 1 && b == a.bars - 1 && (d == 4 || d == 0)) e += 0.15f;
            float best = -1e9f; int bi = 0;
            for (int p = 0; p < 7 && b > 0; ++p)
            {
                float t = p == d ? (isBass ? 0.1f : -0.35f) : 0.0f; for (int r : nextRoots (((dia[(size_t) p].root - a.key) % 12 + 12) % 12, minor)) if ((a.key + r) % 12 == dia[(size_t) d].root) t += 0.3f;
                if (c[(size_t) b - 1][(size_t) p] + t > best) { best = c[(size_t) b - 1][(size_t) p] + t; bi = p; }
            }
            c[(size_t) b][(size_t) d] = e + (b > 0 ? best : 0.0f); from[(size_t) b][(size_t) d] = bi;
        }
    }
    std::vector<Chord> out ((size_t) a.bars); int s = (int) (std::max_element (c.back().begin(), c.back().end()) - c.back().begin());
    for (int b = a.bars; b-- > 0;) { out[(size_t) b] = full[(size_t) s]; s = from[(size_t) b][(size_t) s]; }
    return out;
}

/** How much of the sound belongs to the tracked line (1 = nothing else is playing)? */
inline double explained (const std::vector<float>& x, const Track& tr)
{
    Spectrogram sp (x, 13, 4096, 2048); double in = 0, all = 0;
    for (size_t i = 0; i < sp.mag.size(); ++i)
    {
        const auto k = (size_t) ((double) i * 2048 / kRate / tr.hop); if (k >= tr.f.size() || tr.f[k].midi <= 0 || k < 4 || k + 4 >= tr.f.size()) continue;
        if (std::abs (tr.f[k - 4].midi - tr.f[k].midi) > 0.5f || std::abs (tr.f[k + 4].midi - tr.f[k].midi) > 0.5f) continue;     // only steady moments
        const double f0 = midiToHz (tr.f[k].midi); float top = 0; auto pk = peaksOf (sp.mag[i], sp.binHz(), 40, 2500); for (auto& p : pk) top = std::max (top, p.mag);
        for (auto& p : pk) if (p.mag > top * 0.04f) { const double h = p.hz / f0, e = std::sqrt (p.mag); all += e; if (h > 0.9 && std::abs (h - std::round (h)) < 0.03 * h + 0.04) in += e; }
    }
    return all > 0 ? in / all : 1.0;
}

/** A top line picked out of a mix also catches chord notes in its gaps: keep what stands out. */
inline std::vector<Note> standouts (std::vector<Note> v)
{
    if (v.size() < 6) return v;
    std::vector<float> st; std::vector<int> pt; for (auto& n : v) { st.push_back (n.vel); pt.push_back (n.pitch); }
    std::sort (st.begin(), st.end()); std::sort (pt.begin(), pt.end());
    const float ref = 0.35f + (st[st.size() * 4 / 5] - 0.35f) * 0.72f; const int mid = pt[pt.size() * 3 / 5];
    v.erase (std::remove_if (v.begin(), v.end(), [&] (const Note& n) { return n.pitch < mid - 9 || n.vel < ref; }), v.end());
    return v;
}

// ---------------------------------------------------------------- the whole job
inline double loudness (const std::vector<float>& x) { double e = 0; for (float v : x) e += (double) v * v; return x.empty() ? 0 : std::sqrt (e / (double) x.size()); }

inline Analysis analyse (const std::vector<float>& input, double sampleRate, const Options& opt)
{
    Analysis a; auto x = resampleTo (input, sampleRate, kRate); if ((double) x.size() > kMaxSection * kRate) x.resize ((size_t) (kMaxSection * kRate));
    a.seconds = (double) x.size() / kRate;
    if (a.seconds < 0.7) { a.error = "That clip is too short. Use at least one bar of audio."; return a; }
    x = filtered (x, kRate, 28.0, true, 1);
    float peak = 0; for (float v : x) peak = std::max (peak, std::abs (v));
    if (peak < 0.002f || loudness (x) < 0.0002) { a.error = "I can't hear anything in that clip. Check the input level and try again."; return a; }
    for (auto& v : x) v *= 0.9f / peak;

    // ---- one line or a full mix?
    auto line = trackPitch (x, 36.0, 1100.0);
    double clear = 0, loud = 0; float top = 0; for (auto& f : line.f) top = std::max (top, f.rms);
    for (auto& f : line.f) if (f.rms > top * 0.12f) { loud += 1; if (f.midi > 0 && f.clarity > 0.80f) clear += 1; }
    a.single = opt.source == SingleLine || (opt.source == Auto && loud > 0 && clear / loud > 0.62 && explained (x, line) > 0.72);

    std::vector<Note> bassNotes, melNotes, lineNotes;
    if (a.single)
    {
        lineNotes = notesFrom (line);
        if (lineNotes.empty()) { a.error = "I couldn't find clear notes in that clip. Try a cleaner recording, or set HEARD AS to Full mix."; return a; }
        std::vector<int> p; for (auto& n : lineNotes) p.push_back (n.pitch); std::sort (p.begin(), p.end()); a.lineIsBass = p[p.size() / 2] < (opt.recorded ? 43 : 48);
        bassNotes = melNotes = lineNotes;        // one line can be used as either part, see fitRegister()
    }
    else
    {
        bassNotes = notesFrom (trackPitch (filtered (x, kRate, 210.0, false, 3), 36.0, 230.0), 0.10);
        melNotes = standouts (notesFrom (trackMelody (x), 0.10));
    }

    // ---- tempo and bar 1
    const auto on = onsetsOf (x); bool exact = false;
    a.bpm = opt.bpm > 0 ? opt.bpm : findTempo (on, opt.wholeFile && ! opt.recorded ? a.seconds : 0.0, exact);
    if (opt.bpm > 0 && opt.wholeFile && ! opt.recorded) { const double b = a.seconds * a.bpm / 240.0; exact = b > 0.9 && std::abs (b - std::round (b)) < 0.01; }
    const double beat = 60.0 / a.bpm;
    if (opt.recorded)
    {   // recorded to the click: only correct for the audio driver's delay
        double bd = 0, bs = 1e18;
        for (double d = -0.03; d <= 0.16; d += 0.005) { double s = 0; for (auto& n : lineNotes.empty() ? melNotes : lineNotes) { const double q = (n.start - d) / (beat / 4); s += std::min (0.12, std::abs (q - std::round (q)) * beat / 4) * n.vel; } s += std::abs (d - 0.04) * 0.25; if (s < bs) { bs = s; bd = d; } }
        a.offset = bd;
    }
    double firstSound = 0; for (size_t i = 0; i < x.size(); ++i) if (std::abs (x[i]) > 0.03f) { firstSound = (double) i / kRate; break; }
    if (! opt.recorded) a.offset = exact ? 0.0 : findBeat (on, a.bpm, opt.wholeFile ? firstSound : 0.0);
    const bool startsLate = opt.wholeFile && firstSound > 0.1 && std::abs (a.offset - firstSound) < 1e-6;

    double chHop = 0; const auto chroma = chromaOf (x, chHop);
    auto sum = [&] (double from, double to) { Chroma c {}; for (int i = std::max (0, (int) std::ceil (from / chHop)); i < std::min ((int) chroma.size(), (int) std::ceil (to / chHop)); ++i) for (int k = 0; k < 12; ++k) c[(size_t) k] += chroma[(size_t) i][(size_t) k]; return c; };
    if (! exact && ! opt.recorded && ! startsLate && ! a.single && (a.offset > 0.06 || ! opt.wholeFile))
    {   // which beat is beat 1? harmony changes on bar lines
        double best = -1; int bb = 0;
        for (int k = 0; k < 4; ++k)
        {
            double s = 0; int c = 0;
            for (double t = a.offset + k * beat; t + 4 * beat < a.seconds; t += 4 * beat, ++c) if (t > beat) { auto p = sum (t - 2 * beat, t), q = sum (t, t + 2 * beat); s += 1.0 - corr12 (p, q.data()); }
            s = c > 0 ? s / c : 0; if (s > best * 1.02) { best = s; bb = k; }
        }
        a.offset += bb * beat;
    }
    const double lenBars = (a.seconds - a.offset) / (4 * beat);
    a.bars = juce::jlimit (1, kMaxBars, exact || (! a.single && ! opt.wholeFile) ? juce::roundToInt (std::floor (lenBars + 0.02)) : (int) std::ceil (lenBars - 0.12));
    if (opt.recorded || a.single) if (! exact)
    {   // trailing silence is not music
        double end = 0; for (auto& n : lineNotes.empty() ? melNotes : lineNotes) end = std::max (end, a.beatOf (n.start) + 0.25);
        a.bars = juce::jlimit (1, a.bars, (int) std::ceil (end / 4 - 0.02));
        for (int p : { 2, 4, 8, 16 }) if (a.bars > p / 2 && a.bars < p && p - a.bars <= p / 4) { a.bars = p; break; }
    }

    // ---- key + chords
    auto noteHist = [&] (const std::vector<Note>& v) { Chroma h {}; for (auto& n : v) h[(size_t) (n.pitch % 12)] += (float) std::min (1.5, n.len) + 0.05f; return h; };
    if (a.single)
    {
        auto h = noteHist (lineNotes); int first = lineNotes.front().pitch % 12; const int last = lineNotes.back().pitch % 12;
        h[(size_t) last] *= 1.15f; if (! a.lineIsBass) first = -1;
        const auto [k, m] = findKey (h, first); a.key = k; a.scale = m ? 1 : 0;
        a.chords = harmonise (a, lineNotes, a.lineIsBass, opt.extension); a.beats.assign (a.chords.size(), 4);
    }
    else
    {
        std::vector<Chroma> seg; std::vector<int> pcs;
        for (int i = 0; i < a.bars * 2; ++i)
        {
            const double s = a.offset + i * 2 * beat, e = s + 2 * beat; seg.push_back (sum (s + 0.02, e - 0.02));
            Chroma h {}; for (auto& n : bassNotes) { const double l = std::min (e, n.start + n.len) - std::max (s, n.start); if (l > 0) h[(size_t) (n.pitch % 12)] += (float) (l * (std::abs (n.start - s) < beat * 0.3 ? 1.6 : 1.0)); }
            const int b = (int) (std::max_element (h.begin(), h.end()) - h.begin()); pcs.push_back (h[(size_t) b] > beat * 0.3 ? b : -1);
        }
        auto ch = findChords (seg, pcs);
        Chroma tot {}; for (auto& s : seg) { float m = 1e-6f; for (float v : s) m = std::max (m, v); for (int k = 0; k < 12; ++k) tot[(size_t) k] += s[(size_t) k] / m; }
        for (auto& c : ch) if (c.valid()) for (int iv : intervals (c.quality)) tot[(size_t) ((c.root + iv) % 12)] += 0.35f;      // the chords we settled on count too
        const auto [k, m] = findKey (tot, ch.empty() ? -1 : ch.front().root); a.key = k; a.scale = m ? 1 : 0;
        for (size_t i = 0; i < ch.size(); ++i)
        {
            const bool same = ! a.chords.empty() && a.chords.back().root == ch[i].root && a.chords.back().quality == ch[i].quality;
            if (same && a.beats.back() < 4) a.beats.back() += 2; else { a.chords.push_back (ch[i]); a.beats.push_back (2); }
        }
        while (a.chords.size() > 16) { a.bars = std::max (1, a.bars - 1); int t = 0; for (int b : a.beats) t += b; while (t > a.bars * 4) { t -= a.beats.back(); a.beats.pop_back(); a.chords.pop_back(); } if (t < a.bars * 4) a.beats.back() += a.bars * 4 - t; }
    }
    a.bass = std::move (bassNotes); a.melody = std::move (melNotes);

    // ---- groove: where in the bar do things happen?
    std::array<int, 16> cnt {}; float mx = 1e-6f;
    for (int b = 0; b < a.bars * 16; ++b)
    {
        const double p = (a.offset + b * beat / 4) / on.hop; float v = 0; for (int k = -2; k <= 3; ++k) v = std::max (v, lerpAt (on.all, p + k));
        a.rhythm[(size_t) (b % 16)] += v; ++cnt[(size_t) (b % 16)];
    }
    for (size_t i = 0; i < 16; ++i) { a.rhythm[i] /= (float) std::max (1, cnt[i]); mx = std::max (mx, a.rhythm[i]); }
    for (auto& v : a.rhythm) v /= mx;
    a.ok = true; return a;
}

/** Move a heard line by whole octaves into bass (E1..) or melody (C4..) range. */
inline std::vector<Note> fitRegister (std::vector<Note> v, bool bass)
{
    if (v.empty()) return v;
    std::vector<int> p; for (auto& n : v) p.push_back (n.pitch); std::sort (p.begin(), p.end()); int mid = p[p.size() / 2], sh = 0;
    while (mid + sh > (bass ? 47 : 86)) sh -= 12;
    while (mid + sh < (bass ? 29 : 57)) sh += 12;
    for (auto& n : v) n.pitch = juce::jlimit (0, 127, n.pitch + sh);
    return v;
}

/** "Rhodes_122bpm_Am.wav" -> 122; 0 when the name says nothing. */
inline double tempoFromName (const juce::String& name)
{
    const auto t = name.toLowerCase(); const int i = t.indexOf ("bpm"); if (i < 0) return 0;
    int e = i; while (e > 0 && (t[e - 1] == ' ' || t[e - 1] == '_' || t[e - 1] == '-')) --e;
    int s = e; while (s > 0 && (juce::CharacterFunctions::isDigit (t[s - 1]) || t[s - 1] == '.')) --s;
    double v = t.substring (s, e).getDoubleValue();
    if (v <= 0) v = t.substring (i + 3).trimCharactersAtStart (" _-").getDoubleValue();
    return v >= 60 && v <= 200 ? v : 0;
}
} // namespace vch::listen
