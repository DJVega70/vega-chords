#pragma once
#include "ChordTheory.h"
#include "Listen.h"

// =====================================================================
//  Vega Productions Chords — bass line + melody writer
//  Writes parts over a progression from house / soul grooves. Same seed +
//  new chords = the same idea, re-fitted to the new harmony.
// =====================================================================
namespace vch::lines
{
struct LineNote { double beat = 0, len = 0.25; int pitch = 60, vel = 96; };
using Line = std::vector<LineNote>;

inline const juce::StringArray& lineStyles() { static juce::StringArray a { "Soulful House", "Deep House", "Afro House", "NY Garage", "Neo-Soul", "Gospel" }; return a; }

struct Settings
{
    std::vector<Chord> chords; std::vector<int> beats; int key = 9, scale = 1;
    int style = 0; float busy = 0.5f; juce::int64 seed = 1;
    const std::array<float, 16>* groove = nullptr;      // follow the rhythm that was heard
    int totalBeats() const { int t = 0; for (int b : beats) t += b; return t; }
    int chordAt (double beat) const { double t = 0; for (size_t i = 0; i < beats.size(); ++i) { t += beats[i]; if (beat < t - 1e-6) return (int) i; } return (int) beats.size() - 1; }
};

inline int pc (int n) { return ((n % 12) + 12) % 12; }

/** The key's scale, bent where the chord needs it (so borrowed chords never clash). */
inline std::array<bool, 12> scaleFor (const Chord& c, int key, int scale)
{
    std::array<bool, 12> in {}; for (int s : scaleSteps (scale)) in[(size_t) pc (key + s)] = true;
    if (c.valid()) for (int iv : intervals (c.quality)) { const int t = pc (c.root + iv); if (! in[(size_t) t]) { in[(size_t) pc (t + 1)] = false; in[(size_t) pc (t - 1)] = false; } in[(size_t) t] = true; }
    if (c.valid()) for (int iv : intervals (c.quality)) in[(size_t) pc (c.root + iv)] = true;
    return in;
}

// ---------------------------------------------------------------- bass
/*  16 steps per bar: R root, O octave, 5 fifth, 3 third, 7 seventh/sixth, A approach to the next chord, g ghost, - hold, . rest  */
inline const std::vector<const char*>& bassGrooves (int style)
{
    static const std::vector<const char*> t[6] {
        { "R--R..R-..5-7-O-", "R-----R-O-..7-5-", "..R-..R-..R-5-7-", "R--R--5-.R-.O-7-", "R-.R.-O-..R-7-A-", "R---..O-.7-.5-R-" },
        { "R--...R--...7-R-", "R-----..R--.5---", "..R-..R-..R-..R-", "R--R--R-....5-7-", "R-----7-..5-..R-", "..R---..R-.R..5-" },
        { "R..R..R...R.5...", "R--..R..R-..R.5.", "..R..R..R.R..5.7", "R..O..R...5.R..O", "R-.R.-R-..R.O.7.", "R..R..5..5..R.A." },
        { "R.O..R.O.R..O.7.", "..R.O.R...R.O.5.", "R..O..R.7.O.R.5.", "R.R..O..R..7.O..", "R.g.O.R.g.R.O.A.", "R-..R.O..7.5.R.O" },
        { "R-----..R-5-7---", "R---..3-5---..A-", "R-----5-..R-..A-", "R--.R-7-..5-..A-", "R-----..7-5-R-A-", "R-..O---7-5-..A-" },
        { "R---3---5---A---", "R--.5-3-R---5-A-", "R---R-5-O---7-A-", "R-3-5---7-5-3-A-", "R---5---7---A-A-", "R--R..5-O-7-5-A-" } };
    return t[juce::jlimit (0, 5, style)];
}

inline Line writeBass (const Settings& s, int lowest = 28)
{
    Line out; const int total = s.totalBeats(); if (total <= 0 || s.chords.empty()) return out;
    juce::Random rng (s.seed * 7919 + 17); const auto& g = bassGrooves (s.style);
    const int a = rng.nextInt ((int) g.size()); int b = rng.nextInt ((int) g.size() - 1); if (b >= a) ++b; const int turn = rng.nextInt ((int) g.size());
    const bool pair = rng.nextFloat() < 0.6f;                 // two-bar groove or one bar repeated
    const int steps = total * 4, bars = (total + 3) / 4;
    auto rootOf = [&] (int ci) { const int r = s.chords[(size_t) ci].root; if (r < 0) return -1; int n = lowest + pc (r - lowest); return n; };
    // which steps survive at this "busy" setting: one fixed draw per step so the knob adds/removes smoothly
    std::array<float, 32> draw {}; for (auto& d : draw) d = rng.nextFloat();
    int prev = -1;
    for (int st = 0; st < steps; ++st)
    {
        const int bar = st / 16, in = st % 16; const bool last = bar == bars - 1 && bars >= 4;
        const char* pat = g[(size_t) (last && bars > 3 ? turn : (pair && bar % 2 == 1 ? b : a))];
        char c = pat[in]; const int ci = s.chordAt (st * 0.25), pi = st > 0 ? s.chordAt ((st - 1) * 0.25) : -1; const auto& ch = s.chords[(size_t) ci];
        const int root = rootOf (ci); if (root < 0) continue;
        const bool change = ci != pi; const float d = draw[(size_t) (st % 32)];
        if (change && ! (in == 0 && c == '.')) c = 'R';                        // land on the new chord
        const float heard = s.groove ? (*s.groove)[(size_t) in] : -1.0f;
        if (c != '.' && c != '-' && ! change && in != 0)
        {
            const float weight = in % 4 == 0 ? 0.75f : (in % 2 == 0 ? 0.6f : 0.45f);
            if (d > weight * 0.55f + s.busy * 1.3f + (heard > 0.4f ? 0.3f : 0.0f)) c = '.';
            if (heard >= 0 && heard < 0.12f && d > 0.35f) c = '.';
        }
        else if (c == '.' || c == '-')
        {
            const bool add = (s.busy > 0.55f && d < (s.busy - 0.55f) * 0.9f) || (heard > 0.6f && in != 0 && d < 0.7f);
            if (add) c = in % 2 == 1 ? 'g' : (d < 0.12f ? 'O' : 'R');
        }
        if (c == '.' || c == '-') continue;
        const auto& iv = intervals (ch.quality); const int third = iv[1], fifth = iv[2];
        const int sev = iv.size() > 3 ? iv[3] : (isMinorish (ch.quality) ? 10 : 9);
        int n = root;
        switch (c)
        {
            case 'O': n = root + 12; break; case '5': n = root + (prev >= 0 && prev > root + 9 ? fifth : (root + fifth - 12 >= lowest && d < 0.35f ? fifth - 12 : fifth)); break;
            case '3': n = root + third; break; case '7': n = root + (sev >= 12 ? sev - 12 : sev); break;
            case 'A':
            {
                const int nx = s.chordAt (std::fmod (st * 0.25 + 1.0, (double) total)), nr = rootOf (nx); if (nr < 0) break;
                if (nx == ci && pc (nr - root) == 0) { n = root + fifth; break; }
                const auto sc = scaleFor (ch, s.key, s.scale); int up = nr - 1, dn = nr + 1; if (! sc[(size_t) pc (up)] && sc[(size_t) pc (nr - 2)] && d < 0.6f) up = nr - 2; if (! sc[(size_t) pc (dn)] && sc[(size_t) pc (nr + 2)]) dn = nr + 2;
                const int ref = prev >= 0 ? prev : root; n = std::abs (up - ref) <= std::abs (dn - ref) && up >= lowest - 1 ? up : dn; break;
            }
            default: break;
        }
        if (n < lowest - 1) n += 12;
        // length: up to the next event in the pattern
        int len = 1; while (in + len < 16 && pat[in + len] == '-') ++len;
        const int vel = c == 'g' ? 52 : juce::jlimit (1, 127, (in == 0 ? 108 : (in % 4 == 0 ? 100 : 92)) + (int) (d * 10) - 5);
        const double end = st * 0.25 + (c == 'g' ? 0.16 : len * 0.25 * 0.92);
        if (! out.empty() && out.back().beat + out.back().len > st * 0.25) out.back().len = st * 0.25 - out.back().beat - 0.01;
        out.push_back ({ st * 0.25, std::min (end, (double) total) - st * 0.25, n, vel }); if (c != 'g') prev = n;
    }
    if (out.empty() && s.busy < 1.0f && std::any_of (s.chords.begin(), s.chords.end(), [] (const Chord& c) { return c.valid(); })) { auto t = s; t.busy = std::min (1.0f, s.busy + 0.25f); return writeBass (t, lowest); }   // never thin a line down to nothing
    return out;
}

// ---------------------------------------------------------------- melody
/*  32 steps = a two-bar phrase: x note, - hold, . rest  */
inline const std::vector<const char*>& phrases (int style)
{
    static const std::vector<const char*> t[6] {
        { "..x-x-x--.x-x---..x-x-x-----....", "x--x--x-....x-x-x-----..x-x-....", "..x--x--x-x-....x--x--x-------..", "....x-x-x--x----..x-x--x--------", "x-x-..x--x--x-....x-x-..x-------" },
        { "..x---..x-----....x-..x---------", "x-----..x---......x-..x-x-------", "....x---x-----....x---x---------", "..x-x-------....x---..x---------", "x---....x-x-----..x-----........" },
        { "x.x..x..x.x..x..x.x..x..x-------", "..x..x..x.....x...x..x..x.x.x---", "x..x..x...x.x...x..x..x...x-----", "..x.x..x..x.x.....x.x..x..x-----", "x..x.x..x..x.x..x..x.x--........" },
        { "x.x...x.x..x....x.x...x.x-------", "..x.x..x..x.x.....x.x..x..x-....", "x..x..x.x.......x..x..x.x---....", "....x.x.x..x.x......x.x.x..x-...", "x.x.x...x..x..x.x.x.x...x---...." },
        { "..x-xxx--.x-----..x-x--xx-------", "x--xx-------x-x-x--xx-----------", "....x-xx--x-x---....x-xx--x-----", "..xxx---x-----..x-x---x-x-------", "x-----xxx-x---......x-xxx-------" },
        { "x---x-x-x-------x---x-x-x-------", "..x-x-x-x--x----..x-x-x-x-------", "x-x-x---x-x-x---x-x-x-x-x-------", "x-----x-x---x---x-x-x---x-------", "....x-x-x-x-x-------x-x-x-------" } };
    return t[juce::jlimit (0, 5, style)];
}

inline Line writeMelody (const Settings& s, int centre = 72)
{
    Line out; const int total = s.totalBeats(); if (total <= 0 || s.chords.empty()) return out;
    juce::Random rng (s.seed * 104729 + 5); const auto& ph = phrases (s.style);
    const int A = rng.nextInt ((int) ph.size()); int B = rng.nextInt ((int) ph.size() - 1); if (B >= A) ++B;
    std::array<float, 32> draw {}; for (auto& d : draw) d = rng.nextFloat();
    // the motif's shape, in scale steps, shared by every A phrase so the ear recognises it
    auto shape = [&] { std::array<int, 32> v {}; int dir = rng.nextBool() ? 1 : -1; for (auto& x : v) { const float r = rng.nextFloat(); x = r < 0.16f ? 0 : dir * (r < 0.72f ? 1 : (r < 0.93f ? 2 : 3)); if (rng.nextFloat() < 0.36f) dir = -dir; } return v; };
    const auto shA = shape(), shB = shape(); const int startOff = rng.nextInt (5) - 2;
    const int units = (total + 7) / 8, pentaMin[] { 0, 3, 5, 7, 10 }, pentaMaj[] { 0, 2, 4, 7, 9 };
    const bool minor = scaleIsMinor (s.scale), bluesy = s.style == 0 || s.style == 2 || s.style == 3 || s.style == 5;
    int prev = -1;
    for (int u = 0; u < units; ++u)
    {
        const bool isB = units >= 3 && u % 4 == 2, ending = u == units - 1; const char* pat = ph[(size_t) (isB ? B : A)]; const auto& sh = isB ? shB : shA;
        int idx = 0, pitch = juce::jlimit (centre - 9, centre + 10, centre + startOff + (isB ? 4 : 0));
        for (int st = 0; st < 32; ++st)
        {
            const int abs = u * 32 + st; if (abs >= total * 4) break;
            bool on = pat[st] == 'x'; const float d = draw[(size_t) st], heard = s.groove ? (*s.groove)[(size_t) (st % 16)] : -1.0f;
            if (on && st > 0) { if (d > 0.42f + s.busy * 1.25f) on = false; if (heard >= 0 && heard < 0.12f && d > 0.4f) on = false; }
            else if (! on && s.busy > 0.6f && st < 26 && st % 2 == 0 && d < (s.busy - 0.6f) * 1.1f) on = true;
            else if (! on && heard > 0.7f && st < 26 && d < 0.35f) on = true;
            if (! on) continue;
            int len = 1; while (st + len < 32 && pat[st + len] == '-') ++len;
            const auto& ch = s.chords[(size_t) s.chordAt (abs * 0.25)]; const auto sc = scaleFor (ch, s.key, s.scale);
            const bool strong = st % 8 == 0 || len >= 3;
            auto chordTone = [&] (int n) { if (! ch.valid()) return sc[(size_t) pc (n)]; for (int iv : intervals (ch.quality)) if (pc (ch.root + iv) == pc (n)) return true; return false; };
            auto penta = [&] (int n) { const int q = pc (n - s.key); for (int k = 0; k < 5; ++k) if ((minor ? pentaMin : pentaMaj)[k] == q) return true; return false; };
            auto step = [&] (int from, int by) { int n = from, k = std::abs (by); const int dir = by < 0 ? -1 : 1; while (k > 0) { n += dir; if (sc[(size_t) pc (n)]) --k; } return n; };
            int want = idx == 0 ? pitch : step (pitch, sh[(size_t) (idx % 32)]);
            if (want > centre + 12) want = step (pitch, -std::abs (sh[(size_t) (idx % 32)]) - 1);
            if (want < centre - 10) want = step (pitch, std::abs (sh[(size_t) (idx % 32)]) + 1);
            const bool lastNote = [&] { for (int k = st + 1; k < 32; ++k) if (pat[k] == 'x') return false; return true; }();
            // settle on the best note near where the line wants to go
            int best = want; float bs = -1e9f;
            for (int n = want - 4; n <= want + 4; ++n)
            {
                if (! sc[(size_t) pc (n)]) continue;
                float q = -0.55f * (float) std::abs (n - want);
                if (strong) q += chordTone (n) ? 2.2f : -1.0f; else if (chordTone (n)) q += 0.4f;
                if (bluesy && penta (n)) q += 0.5f;
                if (strong && ch.valid() && pc (n - ch.root) == 0 && ! lastNote) q -= 0.4f;             // 3rds, 5ths, 7ths sing more than roots
                if (ending && lastNote && (pc (n - s.key) == 0 || pc (n - s.key) == 7 || pc (n - s.key) == (minor ? 3 : 4))) q += 1.2f;
                if (prev >= 0 && n == prev) q -= strong ? 0.2f : 0.5f;
                if (prev >= 0 && std::abs (n - prev) > 9) q -= 2.0f;
                if (q > bs) { bs = q; best = n; }
            }
            pitch = best; ++idx;
            const int vel = juce::jlimit (1, 127, (st % 8 == 0 ? 102 : (st % 2 == 0 ? 94 : 84)) + (int) (d * 12) - 6);
            if (! out.empty() && out.back().beat + out.back().len > abs * 0.25) out.back().len = abs * 0.25 - out.back().beat - 0.01;
            out.push_back ({ abs * 0.25, std::min (abs * 0.25 + len * 0.25 * 0.94, (double) total) - abs * 0.25, best, vel }); prev = best;
        }
    }
    if (out.empty() && s.busy < 1.0f) { auto t = s; t.busy = std::min (1.0f, s.busy + 0.25f); return writeMelody (t, centre); }
    return out;
}

// ---------------------------------------------------------------- heard notes -> a playable line
inline const juce::StringArray& quantNames() { static juce::StringArray a { "Off", "1/8", "1/16", "1/8 Triplet" }; return a; }
inline Line fromHeard (const listen::Analysis& a, bool bass, int quant, bool snapToKey, int key, int scale)
{
    Line out; const double total = a.bars * 4.0, grid = quant == 1 ? 0.5 : quant == 2 ? 0.25 : quant == 3 ? 1.0 / 3.0 : 0.0;
    auto src = a.single ? listen::fitRegister (a.melody, bass) : (bass ? a.bass : a.melody);
    std::array<bool, 12> in {}; for (int s : scaleSteps (scale)) in[(size_t) pc (key + s)] = true;
    for (auto& n : src)
    {
        double b = a.beatOf (n.start), l = n.len * a.bpm / 60.0; if (b < -0.25) continue;
        if (grid > 0) { b = std::round (b / grid) * grid; l = std::max (grid * 0.9, l); }
        b = std::max (0.0, b); if (b >= total - 0.02) continue;
        int p = n.pitch; if (snapToKey && ! in[(size_t) pc (p)]) p += in[(size_t) pc (p - 1)] ? -1 : 1;
        if (! out.empty() && b < out.back().beat + 0.02) { if (l > out.back().len) out.back() = { b, l, p, juce::roundToInt (n.vel * 115) }; continue; }   // two notes on one step: keep the longer
        if (! out.empty() && out.back().beat + out.back().len > b) out.back().len = std::max (0.05, b - out.back().beat - 0.01);
        out.push_back ({ b, std::min (l, total - b), p, juce::jlimit (1, 127, juce::roundToInt (n.vel * 115)) });
    }
    return out;
}
} // namespace vch::lines
