#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include <iostream>
using namespace vch;
static int fails = 0;
static void check (bool ok, const juce::String& m) { std::cout << (ok ? "PASS " : "FAIL ") << m << "\n"; if (! ok) ++fails; }
static juce::String names (const std::vector<Chord>& cs, int key, int scale) { juce::StringArray a; for (auto& c : cs) a.add (c.name (key, scale)); return a.joinIntoString (" "); }

// ---------------------------------------------------------------- made-up audio with known notes
struct Ev { double beat, len; int pitch; };
static void addTone (std::vector<float>& b, double fs, double bpm, const Ev& e, float gain, bool voice)
{
    const double f = 440.0 * std::pow (2.0, (e.pitch - 69) / 12.0), t0 = e.beat * 60 / bpm, len = e.len * 60 / bpm * 0.95; double ph = 0;
    for (int i = 0; i < (int) (len * fs); ++i)
    {
        const size_t k = (size_t) (t0 * fs) + (size_t) i; if (k >= b.size()) break; const double t = i / fs;
        ph += juce::MathConstants<double>::twoPi * f * std::pow (2.0, voice ? (0.25 * std::sin (34.5 * t) * std::min (1.0, 4 * t) + 0.15) / 12.0 : 0.0) / fs;
        const double a = std::min (1.0, t / 0.006) * std::min (1.0, (len - t) / 0.02) * (voice ? 1.0 : std::exp (-t * 1.2));
        b[k] += gain * (float) (a * (std::sin (ph) + 0.5 * std::sin (2 * ph) + 0.25 * std::sin (3 * ph)));
    }
}
static int matched (const vch::lines::Line& l, const std::vector<Ev>& want) { int h = 0; for (auto& w : want) for (auto& n : l) if (n.pitch == w.pitch && std::abs (n.beat - w.beat) < 0.13) { ++h; break; } return h; }

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    // ---- theory
    check (names (diatonic (0, 0, Triads), 0, 0) == "C Dm Em F G Am Bdim", "C major triads: " + names (diatonic (0, 0, Triads), 0, 0));
    check (names (diatonic (9, 1, Sevenths), 9, 1) == "Am7 Bm7b5 Cmaj7 Dm7 Em7 Fmaj7 G7", "A minor 7ths: " + names (diatonic (9, 1, Sevenths), 9, 1));
    check (names (diatonic (5, 0, Ninths), 5, 0).startsWith ("Fmaj9 Gm9 Am7 Bbmaj9 C9"), "F major 9ths (flats, iii stays m7): " + names (diatonic (5, 0, Ninths), 5, 0));
    { auto b = borrowed (0, 0, Sevenths); check (numeral (b[4], 0) == "V/V" && b[3].name (0, 0) == "Bb7" && numeral (b[1], 0) == "iv7", "C major colour chords: " + names (b, 0, 0)); }
    { auto c = parseNumeral ("ii9", 0); check (c.name (0, 0) == "Dm9" && numeral (c, 0) == "ii9", "parse ii9 in C -> " + c.name (0, 0)); }
    { auto c = parseNumeral ("bVImaj7", 9); check (c.name (9, 1) == "Fmaj7", "parse bVImaj7 in A -> " + c.name (9, 1)); }
    { auto c = detectChord ({ 57, 60, 64, 67 }); check (c.name (0, 0) == "Am7", "detect A C E G -> " + c.name (0, 0)); }
    { auto c = detectChord ({ 50, 53, 57, 60, 64 }); check (c.name (0, 0) == "Dm9", "detect D F A C E -> " + c.name (0, 0)); }
    {
        std::array<float, 12> h {}; for (int pc : { 0, 2, 4, 5, 7, 9, 11, 0, 4, 7, 0, 7 }) h[(size_t) pc] += 1;
        auto [k, minor] = detectKey (h); check (k == 0 && ! minor, "key from C major melody -> " + keyNames()[k] + (minor ? " minor" : " major"));
    }
    {   // voice leading keeps voices close
        VoicingSettings vs; vs.registerNote = 60; vs.voiceLeading = true;
        std::vector<int> prev; int maxMove = 0;
        for (const char* r : { "I", "IV", "V", "vi", "IV", "I" })
        {
            auto v = voice (parseNumeral (r, 0), vs, prev);
            if (! prev.empty()) for (size_t i = 0; i < std::min (v.size(), prev.size()); ++i) maxMove = std::max (maxMove, std::abs (v[i] - prev[i]));
            prev = v;
        }
        check (maxMove <= 5, "voice leading: largest voice move " + juce::String (maxMove) + " semitones");
    }
    { auto v = voiceRaw ({ 0, Maj7, {} }, 60, 0, Drop2); check (v == std::vector<int> { 55, 60, 64, 71 }, "Cmaj7 drop-2 voicing G3 C4 E4 B4"); }

    // ---- AI ideas: reading chord symbols and model answers
    {
        auto nm = [] (const char* s) { return ai::parseChordSymbol (s).name (0, 0); };
        check (nm ("Am9") == "Am9" && nm ("Dm7") == "Dm7" && nm ("G13") == "G13" && nm ("Cmaj9") == "Cmaj9", "AI symbols: Am9 Dm7 G13 Cmaj9");
        check (nm ("F#m7b5") == "F#m7b5" && nm ("Bbmaj7/D") == "Bbmaj7" && nm ("C-7") == "Cm7" && nm ("EM7") == "Emaj7", "AI symbols: F#m7b5, slash chord, C-7, EM7");
        check (nm ("Am(add9)") == "Am(add9)" && nm ("G7sus4") == "G7sus4" && nm ("E7#9") == "E7" && nm ("Fmaj13") == "Fmaj9", "AI symbols: add9, 7sus4, nearest for E7#9 / Fmaj13");
        check (! ai::parseChordSymbol ("H7").valid() && ! ai::parseChordSymbol ("").valid(), "AI symbols: junk rejected");
        auto [k, sc] = ai::parseKey ("F# minor"); check (k == 6 && sc == 1, "AI key: F# minor");
        auto [k2, sc2] = ai::parseKey ("Eb Dorian"); check (k2 == 3 && sc2 == 2, "AI key: Eb Dorian");
        const juce::String body = R"({"choices":[{"message":{"role":"assistant","content":"<think>{maybe}</think>```json\n{\"progressions\":[{\"name\":\"Sunday Glow\",\"key\":\"A minor\",\"chords\":[\"Am9\",\"Dm9\",\"G13\",\"Cmaj9\"]},{\"name\":\"Too short\",\"key\":\"C major\",\"chords\":[\"C\"]}]}\n```"}}]})";
        auto ideas = ai::parseIdeas (ai::extractContent (body));
        check (ideas.size() == 1 && ideas[0].name == "Sunday Glow" && ideas[0].chords.size() == 4 && ideas[0].key == 9 && ideas[0].scale == 1,
               "AI answer parsed: " + juce::String ((int) ideas.size()) + " idea(s)");
        check (ai::normaliseServer ("100.73.136.115:1234/v1/") == "http://100.73.136.115:1234", "AI server address cleaned up");
        check (ai::buildRequest ("gemma", "deep house", 9, 1, true).contains ("json_schema"), "AI request uses structured output");
        {   // model ignored the JSON format and wrote a markdown list (seen with gemma-4-e4b)
            const juce::String text = "Here are some soulful ideas in A major:\n\n*   **P1 Sunday Glow:** F#m9, Dmaj9, A9, Emaj7\n*   P2: Dmaj9, A9, Emaj7, F#m9\n"
                                      "*   P3: F#m9, Dmaj9, Bm7, E9\n*   P4: A9, Dsus4, Dmaj9, E9\n\nA warm Rhodes and a Bass line in E would sound great.";
            auto t2 = ai::parseIdeas (text);
            check (t2.size() == 4 && t2[0].name == "P1 Sunday Glow" && t2[1].name == "Idea 2" && t2[3].symbols.joinIntoString (" ") == "A9 Dsus4 Dmaj9 E9",
                   "AI plain-text list parsed: " + juce::String ((int) t2.size()) + " ideas");
            check (ai::looksLikeChord ("C#m7b5") && ai::looksLikeChord ("Bbmaj7/D") && ! ai::looksLikeChord ("Bass") && ! ai::looksLikeChord ("Emotional"), "AI strict chord tokens");
        }
        {   // rhythm
            check (ai::parsePattern ("Syncopated 3-3-2") == 4 && ai::parsePattern ("House Offbeats") == 3 && ai::parsePattern ("arp down") == 6 && ai::parsePattern ("") == -1, "AI rhythm names");
            auto [rp, rg] = ai::rhythmFromRequest ("Deep house, syncopated stabs"); check (rp == 4 && rg == 40.0f, "AI rhythm from request: syncopated stabs");
            auto [rp2, rg2] = ai::rhythmFromRequest ("neo-soul, jazzy"); check (rp2 == -1 && rg2 < 0, "AI rhythm: none asked");
            auto ideas2 = ai::parseIdeas (R"({"progressions":[{"name":"Push","key":"A minor","chords":["Am9","Dm9","G13"],"rhythm":"House Offbeats","gate":45}]})");
            check (ideas2.size() == 1 && ideas2[0].pattern == 3 && ideas2[0].gate == 45.0f, "AI JSON rhythm + gate read");
            const auto req = juce::JSON::parse (ai::buildRequest ("gemma", "x", 0, 0, true));
            check (req["response_format"]["json_schema"]["schema"]["properties"]["progressions"]["items"]["properties"]["rhythm"]["enum"].size() == 8, "AI schema lists the 8 rhythm patterns");
        }
    }

    // ---- processor: transport playback
    std::unique_ptr<juce::AudioProcessor> base (createPluginFilter());
    auto& p = dynamic_cast<VegaChordsProcessor&> (*base);
    const double fs = 48000; const int blk = 512;
    p.setPlayConfigDetails (0, 2, fs, blk); p.prepareToPlay (fs, blk);
    auto set = [&] (const char* id, float v) { auto* q = p.apvts.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); };
    set ("key", 0); set ("scale", 0); set ("extension", 0); set ("pattern", 0); set ("bass", 0); set ("humanTime", 0); set ("strum", 0);
    p.numSlots.store (4);
    const char* prog[] { "I", "V", "vi", "IV" };
    for (int i = 0; i < 4; ++i) p.setSlot (i, parseNumeral (prog[i], 0), 4);

    struct Head : juce::AudioPlayHead
    {
        double ppq = 0; bool playing = true;
        juce::Optional<PositionInfo> getPosition() const override { PositionInfo i; i.setBpm (120); i.setPpqPosition (ppq); i.setIsPlaying (playing); return i; }
    } head;
    p.setPlayHead (&head);
    const double spb = fs * 60.0 / 120.0;
    int ons = 0, offs = 0; bool sawFirstChordOnBeat1 = false; std::vector<int> firstChord;
    juce::AudioBuffer<float> buf (2, blk); bool finite = true; float peak = 0;
    for (int b = 0; b < (int) (32 * spb / blk); ++b)          // 2 loops of 16 beats
    {
        head.ppq = b * blk / spb;
        juce::MidiBuffer m; p.processBlock (buf, m);
        for (const auto meta : m)
        {
            const auto msg = meta.getMessage();
            if (msg.isNoteOn()) { ++ons; if (b == 0) { firstChord.push_back (msg.getNoteNumber()); sawFirstChordOnBeat1 = meta.samplePosition == 0; } }
            if (msg.isNoteOff()) ++offs;
        }
        for (int i = 0; i < blk; ++i) { const float v = buf.getSample (0, i); finite &= std::isfinite (v); peak = std::max (peak, std::abs (v)); }
    }
    head.playing = false; { juce::MidiBuffer m; p.processBlock (buf, m); for (const auto meta : m) if (meta.getMessage().isNoteOff()) ++offs; }
    std::sort (firstChord.begin(), firstChord.end());
    juce::String fc; for (int n : firstChord) fc << n << " ";
    check (ons == 24, "2 loops of I-V-vi-IV (triads, sustain) -> " + juce::String (ons) + " note-ons (want 24)");
    check (offs == ons, "every note-on gets a note-off (" + juce::String (offs) + ")");
    check (sawFirstChordOnBeat1 && detectChord (firstChord).name (0, 0) == "C", "first chord on beat 1 is C (" + fc + ")");
    check (finite && peak > 0.01f && peak < 1.5f, "built-in sound plays (peak " + juce::String (peak, 2) + ")");

    // ---- one-finger chord: press D (white key 2) -> ii chord
    set ("trigger", 1);
    {
        juce::MidiBuffer m; m.addEvent (juce::MidiMessage::noteOn (1, 62, (juce::uint8) 100), 0);
        p.processBlock (buf, m);
        std::vector<int> got; for (const auto meta : m) if (meta.getMessage().isNoteOn()) got.push_back (meta.getMessage().getNoteNumber());
        check (detectChord (got).name (0, 0) == "Dm", "one-finger: key D plays " + detectChord (got).name (0, 0));
    }
    // ---- MIDI export
    {
        auto f = p.exportMidi (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vega_test.mid"));
        juce::MidiFile mf; juce::FileInputStream in (f); const bool ok = mf.readFrom (in);
        int n = 0; for (int t = 0; t < mf.getNumTracks(); ++t) for (auto* e : *mf.getTrack (t)) if (e->message.isNoteOn()) ++n;
        check (ok && n == 12, "MIDI export: " + juce::String (n) + " notes for one loop (want 12)");
    }
    // ---- AI idea loads into the progression
    {
        ai::Idea idea; idea.name = "t"; idea.key = 9; idea.scale = 1; idea.pattern = 4; idea.gate = 50.0f;
        for (auto* c : { "Am9", "Dm9", "G13", "Cmaj9", "Fmaj7" }) idea.chords.push_back (ai::parseChordSymbol (c));
        p.applyIdea (idea);
        check (p.numSlots.load() == 5 && p.getSlot (2).name (9, 1) == "G13" && p.key() == 9 && p.scale() == 1
               && juce::roundToInt (p.apvts.getRawParameterValue ("pattern")->load()) == 4 && std::abs (p.apvts.getRawParameterValue ("gate")->load() - 50.0f) < 0.5f,
               "AI idea loaded: 5 slots, key A minor, syncopated, 50% gate");
    }
    p.setPlayHead (nullptr);

    // ---- Listen: known audio in, right notes out
    {
        const double sr = 44100, bpm = 122; std::vector<Ev> bassN, melN; const int roots[] { 33, 38, 29, 28 };
        for (int b = 0; b < 4; ++b) for (auto [at, len, iv] : { std::tuple { 0.0, 0.7, 0 }, { 0.75, 0.5, 0 }, { 1.5, 0.5, 12 }, { 2.5, 0.5, 7 }, { 3.0, 0.5, 10 } }) bassN.push_back ({ b * 4 + at, len, roots[b] + iv });
        for (auto e : { Ev { 0.5, 0.5, 64 }, { 1, 0.5, 67 }, { 1.5, 1, 69 }, { 3, 0.5, 67 }, { 4, 1, 62 }, { 5.5, 0.5, 60 }, { 6, 1.5, 57 }, { 8.5, 0.5, 60 }, { 9, 0.5, 62 }, { 9.5, 1.5, 64 }, { 12, 0.5, 60 }, { 12.5, 0.5, 59 }, { 13, 2, 57 } }) melN.push_back (e);
        const std::vector<float> blank ((size_t) (16 * 60 / bpm * sr), 0.0f);
        auto bassClip = blank; for (auto& e : bassN) addTone (bassClip, sr, bpm, e, 0.5f, false);
        auto a = listen::analyse (bassClip, sr, {}); auto l = lines::fromHeard (a, true, 2, false, a.key, a.scale);
        check (a.ok && a.single && a.lineIsBass && std::abs (a.bpm - 122) < 0.1 && a.bars == 4, "listen: bass stem -> single line, " + juce::String (a.bpm, 1) + " BPM, " + juce::String (a.bars) + " bars");
        check (matched (l, bassN) == (int) bassN.size() && l.size() == bassN.size(), "listen: bass notes " + juce::String (matched (l, bassN)) + " of " + juce::String ((int) bassN.size()) + " (" + juce::String ((int) l.size()) + " found)");
        check (a.chords.size() == 4 && a.chords[0].root == 9 && a.chords[1].root == 2 && a.chords[2].root == 5 && a.chords[3].root == 4, "listen: chords under the bass " + names (a.chords, a.key, a.scale));

        auto voice = blank; for (auto& e : melN) addTone (voice, sr, bpm, e, 0.5f, true);
        listen::Options o; o.recorded = true; o.bpm = bpm; a = listen::analyse (voice, sr, o); l = lines::fromHeard (a, false, 2, false, a.key, a.scale);
        check (a.ok && a.single && a.key == 9 && a.scale == 1 && matched (l, melN) >= (int) melN.size() - 1, "listen: hummed melody " + juce::String (matched (l, melN)) + " of " + juce::String ((int) melN.size()) + ", key " + keyNames()[a.key] + " " + scaleNames()[a.scale]);

        auto mix = blank; for (auto& e : bassN) addTone (mix, sr, bpm, e, 0.45f, false);
        const std::vector<int> voicings[] { { 57, 60, 64, 67 }, { 57, 60, 62, 65 }, { 57, 60, 64, 65 }, { 55, 59, 62, 64 } };
        for (int b = 0; b < 4; ++b) for (double at : { 0.0, 1.5, 2.5 }) for (int n : voicings[b]) addTone (mix, sr, bpm, { b * 4 + at, 1.0, n }, 0.16f, false);
        juce::Random nz (4); for (int q = 0; q < 16; ++q) for (int i = 0; i < 4000; ++i) { const size_t k = (size_t) ((q + 0.5) * 60 / bpm * sr) + (size_t) i; if (k < mix.size()) mix[k] += 0.12f * (nz.nextFloat() - 0.5f) * std::exp (-(float) i / 900.0f); }
        o = {}; o.source = listen::FullMix; a = listen::analyse (mix, sr, o); l = lines::fromHeard (a, true, 2, false, a.key, a.scale);
        bool right = a.ok && a.key == 9 && a.scale == 1; int at = 0; for (size_t i = 0; i < a.chords.size(); ++i) { static const int want[] { 9, 2, 5, 4 }; if (at % 4 == 0 && at < 16) right &= a.chords[i].root == want[at / 4]; at += a.beats[i]; }
        check (right, "listen: full mix chords " + names (a.chords, a.key, a.scale)); check (matched (l, bassN) >= (int) bassN.size() - 2, "listen: bass inside the mix " + juce::String (matched (l, bassN)) + " of " + juce::String ((int) bassN.size()));
        check (! listen::analyse (blank, sr, {}).ok && listen::analyse (blank, sr, {}).error.isNotEmpty() && ! listen::analyse ({}, sr, {}).ok, "listen: silence and empty clips give a message, not notes");
        check (listen::tempoFromName ("Rhodes_124bpm_Am.wav") == 124 && listen::tempoFromName ("bass 122.5 BPM.wav") == 122.5 && listen::tempoFromName ("take 3.wav") == 0, "listen: tempo from file name");

        // ---- through the plugin: file in, lanes on, playback, export, save
        { juce::MidiBuffer m; m.addEvent (juce::MidiMessage::noteOff (1, 62), 0); p.processBlock (buf, m); } set ("trigger", 0);
        const auto wav = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vega_listen_test.wav"); wav.deleteFile();
        { std::unique_ptr<juce::AudioFormatWriter> w (juce::WavAudioFormat().createWriterFor (new juce::FileOutputStream (wav), sr, 1, 16, {}, 0)); juce::AudioBuffer<float> bb (1, (int) bassClip.size()); bb.copyFrom (0, 0, bassClip.data(), (int) bassClip.size()); w->writeFromAudioSampleBuffer (bb, 0, bb.getNumSamples()); }
        auto pump = [&] { for (int i = 0; i < 400 && p.listening(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil (25); };
        const auto before = p.getSlot (2).name (p.key(), p.scale()); p.listenToFile (wav); pump(); p.updateLines();
        check (p.heard().ok && p.usingHeardChords() && p.getSlot (0).root == 9 && p.laneMode (0) == 1 && p.laneMode (1) == 2, "listen in plugin: " + p.listenMessage);
        check (matched (p.laneNotes (0), bassN) == (int) bassN.size() && ! p.laneNotes (1).empty(), "lanes: heard bass " + juce::String ((int) p.laneNotes (0).size()) + " notes, written melody " + juce::String ((int) p.laneNotes (1).size()) + " notes");
        p.internalPlay.store (true); int onB = 0, onM = 0, offAll = 0, onAll = 0; const int loops = (int) (2 * 16 * 60 / bpm * fs / blk);
        for (int i = 0; i <= loops; ++i) { if (i == loops) p.internalPlay.store (false); juce::MidiBuffer m; p.processBlock (buf, m); for (const auto meta : m) { const auto msg = meta.getMessage(); if (msg.isNoteOn()) { ++onAll; if (msg.getChannel() == 2) ++onB; if (msg.getChannel() == 3) ++onM; } if (msg.isNoteOff()) ++offAll; } for (int k = 0; k < blk; ++k) finite &= std::isfinite (buf.getSample (0, k)); }
        check (onB == 2 * (int) p.laneNotes (0).size() && onM == 2 * (int) p.laneNotes (1).size() && onAll == offAll && finite, "lanes play twice in 2 loops: bass " + juce::String (onB) + ", melody " + juce::String (onM) + ", every note released");
        for (int ln : { 0, 1, -1 })
        {
            auto f = p.exportLine (ln, juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vega_line_test.mid")); juce::MidiFile mf; juce::FileInputStream in (f); const bool rd = mf.readFrom (in); std::map<int, int> per;
            for (int t = 0; t < mf.getNumTracks(); ++t) for (auto* e : *mf.getTrack (t)) if (e->message.isNoteOn()) ++per[e->message.getChannel()];
            const int nb = (int) p.laneNotes (0).size(), nm = (int) p.laneNotes (1).size();
            check (rd && (ln == 0 ? per[2] == nb && per[3] == 0 : ln == 1 ? per[3] == nm && per[2] == 0 : per[2] == nb && per[3] == nm && per[1] > 0), juce::String ("line MIDI export ") + (ln == 0 ? "bass" : ln == 1 ? "melody" : "all parts"));
        }
        juce::MemoryBlock st; p.getStateInformation (st); std::unique_ptr<juce::AudioProcessor> b2 (createPluginFilter()); auto& p2 = dynamic_cast<VegaChordsProcessor&> (*b2); p2.setStateInformation (st.getData(), (int) st.getSize()); p2.updateLines();
        auto same = [] (const lines::Line& x, const lines::Line& y) { if (x.size() != y.size()) return false; for (size_t i = 0; i < x.size(); ++i) if (x[i].pitch != y[i].pitch || std::abs (x[i].beat - y[i].beat) > 0.01) return false; return true; };
        check (same (p.laneNotes (0), p2.laneNotes (0)) && same (p.laneNotes (1), p2.laneNotes (1)), "both lines come back with the project");
        p2.useHeardChords (false); check (p2.numSlots.load() == 5 && p2.getSlot (2).name (p2.key(), p2.scale()) == before, "MY CHORDS brings back " + before);
        if (argc > 1)
        {   // screenshots: main page, empty Listen page, Listen page with a clip
            auto shot = [&] (VegaChordsProcessor& pr, const char* name, bool page) { pr.uiScale.store (1.0f); std::unique_ptr<juce::AudioProcessorEditor> ed (pr.createEditor()); if (page) dynamic_cast<VegaChordsEditor*> (ed.get())->showListenPage(); ed->setVisible (true); juce::MessageManager::getInstance()->runDispatchLoopUntil (200); auto img = ed->createComponentSnapshot (ed->getLocalBounds()); auto f = juce::File (argv[1]).getChildFile (name); f.deleteFile(); juce::FileOutputStream os (f); juce::PNGImageFormat().writeImageToStream (img, os); };
            shot (p, "main.png", false); shot (p, "listen.png", true); std::unique_ptr<juce::AudioProcessor> b3 (createPluginFilter()); shot (dynamic_cast<VegaChordsProcessor&> (*b3), "listen_empty.png", true);
        }
        wav.deleteFile();
    }
    // ---- the writer stays in range, in time, and lands on the chords
    {
        int badRange = 0, overlaps = 0, off = 0, strong = 0, empty = 0;
        for (int st = 0; st < lines::lineStyles().size(); ++st) for (int seed = 1; seed <= 60; ++seed)
        {
            lines::Settings s; s.style = st; s.seed = seed; s.key = seed % 12; s.scale = seed % 8; s.busy = (seed % 5) * 0.25f; for (auto& c : templates (seed % 6)[0]) { s.chords.push_back (parseNumeral (c, s.key)); s.beats.push_back (seed % 3 == 0 ? 2 : 4); }
            for (int m = 0; m < 2; ++m)
            {
                const auto l = m ? lines::writeMelody (s) : lines::writeBass (s); if (l.empty()) ++empty;
                for (size_t i = 0; i < l.size(); ++i)
                {
                    if (m ? (l[i].pitch < 55 || l[i].pitch > 90) : (l[i].pitch < 26 || l[i].pitch > 53)) ++badRange;
                    if (l[i].len <= 0 || l[i].beat + l[i].len > s.totalBeats() + 1e-6 || (i + 1 < l.size() && l[i].beat + l[i].len > l[i + 1].beat + 1e-6)) ++overlaps;
                    if (m && l[i].len > 0.7) { ++strong; const auto& c = s.chords[(size_t) s.chordAt (l[i].beat)]; bool in = false; for (int iv : intervals (c.quality)) in |= lines::pc (c.root + iv) == lines::pc (l[i].pitch); if (! in) ++off; }
                }
            }
        }
        check (badRange == 0 && overlaps == 0 && empty == 0, "writer: 720 lines, out of range " + juce::String (badRange) + ", overlaps " + juce::String (overlaps) + ", empty " + juce::String (empty));
        check (off * 10 < strong, "writer: long melody notes on chord tones, " + juce::String (strong - off) + " of " + juce::String (strong));
    }
    std::cout << (fails == 0 ? "ALL PASSED" : "FAILURES: " + std::to_string (fails)) << std::endl;
    return fails;
}
