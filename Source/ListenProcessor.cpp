// The Listen page's engine room: loading, recording, analysis jobs, and the two lanes.
#include "PluginProcessor.h"
using namespace vch;

// =====================================================================  recorder (opens its own audio input)
struct VegaChordsProcessor::Recorder : public juce::AudioIODeviceCallback
{
    static constexpr double kMaxSeconds = 45.0;
    ~Recorder() override { dm.removeAudioCallback (this); dm.closeAudioDevice(); }
    juce::String open (const juce::String& name)
    {
        juce::AudioDeviceManager::AudioDeviceSetup su; su.inputDeviceName = name; su.useDefaultInputChannels = true; su.useDefaultOutputChannels = false;
        auto err = dm.initialise (2, 0, nullptr, true, {}, name.isNotEmpty() ? &su : nullptr);
        auto* d = dm.getCurrentAudioDevice();
        if (err.isEmpty() && (d == nullptr || d->getActiveInputChannels().countNumberOfSetBits() == 0)) err = "No audio input was found.";
        if (err.isNotEmpty()) return err;
        rate = d->getCurrentSampleRate(); data.assign ((size_t) (kMaxSeconds * rate), 0.0f);
        dm.addAudioCallback (this); return {};
    }
    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n, const juce::AudioIODeviceCallbackContext&) override
    {
        for (int c = 0; c < numOut; ++c) if (out[c] != nullptr) juce::FloatVectorOperations::clear (out[c], n);
        int w = written.load(); float pk = level.load() * 0.85f; const int used = std::max (1, numIn);
        for (int i = 0; i < n && w < (int) data.size(); ++i, ++w)
        {   // a mic on input 1 only should not come out at half level: take the stronger channel
            float v = 0; for (int c = 0; c < used && c < numIn; ++c) if (in[c] != nullptr && std::abs (in[c][i]) > std::abs (v)) v = in[c][i];
            data[(size_t) w] = v; pk = std::max (pk, std::abs (v));
        }
        written.store (w); level.store (pk);
    }
    void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
    void audioDeviceStopped() override {}
    juce::AudioDeviceManager dm; std::vector<float> data; double rate = 48000; std::atomic<int> written { 0 }; std::atomic<float> level { 0 };
};

void VegaChordsProcessor::RecorderDelete::operator() (Recorder* r) const { delete r; }

juce::StringArray VegaChordsProcessor::inputNames()
{
    juce::AudioDeviceManager dm; juce::StringArray out; dm.initialise (0, 0, nullptr, false);
    if (auto* t = dm.getCurrentDeviceTypeObject()) { t->scanForDevices(); out = t->getDeviceNames (true); }
    return out;
}
bool VegaChordsProcessor::startRecording (juce::String& error)
{
    if (rec != nullptr) return true;
    std::unique_ptr<Recorder, RecorderDelete> r (new Recorder()); error = r->open (inputName());
    if (error.isNotEmpty()) return false;
    internalPlay.store (false); recBpm = juce::jlimit (50.0, 220.0, projectTempo());
    rec = std::move (r); clickRequest.store (1); listenVersion.fetch_add (1);
    return true;
}
double VegaChordsProcessor::recordedSeconds() const { return rec != nullptr ? rec->written.load() / rec->rate - 240.0 / recBpm : 0.0; }   // negative during the count-in
float VegaChordsProcessor::recordLevel() const { return rec != nullptr ? rec->level.load() : 0.0f; }
void VegaChordsProcessor::stopRecording()
{
    if (rec == nullptr) return;
    clickRequest.store (-1);
    auto r = std::move (rec); r->dm.removeAudioCallback (r.get());
    const int skip = (int) (240.0 / recBpm * r->rate), n = r->written.load();
    listenVersion.fetch_add (1);
    if (n - skip < (int) (0.7 * r->rate)) { listenMessage = "That take was too short. Wait for the 4-beat count-in, then sing or play at least one bar."; return; }
    auto c = std::make_shared<Clip>(); c->rate = r->rate; c->recorded = true; c->name = "Recorded take";
    c->mono.assign (r->data.begin() + skip, r->data.begin() + n);
    float pk = 0; for (float v : c->mono) pk = std::max (pk, std::abs (v)); if (pk > 0.002f && pk < 0.7f) for (auto& v : c->mono) v *= 0.7f / pk;
    listenToClip (c, 0, recBpm);
}

// =====================================================================  analysis jobs
void VegaChordsProcessor::listenToFile (const juce::File& f)
{
    const int job = ++listenJob; listenBusy = true; listenMessage = "Loading " + f.getFileName() + " ..."; listenVersion.fetch_add (1);
    juce::WeakReference<VegaChordsProcessor> weak (this);
    listenPool.addJob ([weak, f, job]
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats(); auto c = std::make_shared<Clip>(); juce::String err; double bpm = 0;
        if (std::unique_ptr<juce::AudioFormatReader> r { fm.createReaderFor (f) })
        {
            const int n = (int) std::min<juce::int64> (r->lengthInSamples, (juce::int64) (600.0 * r->sampleRate)), chs = juce::jlimit (1, 2, (int) r->numChannels);
            c->rate = r->sampleRate; c->name = f.getFileName(); c->mono.assign ((size_t) std::max (0, n), 0.0f);
            juce::AudioBuffer<float> b (chs, 65536);
            for (int at = 0; at < n; at += b.getNumSamples()) { const int m = std::min (b.getNumSamples(), n - at); r->read (&b, 0, m, at, true, true); for (int ch = 0; ch < chs; ++ch) for (int i = 0; i < m; ++i) c->mono[(size_t) (at + i)] += b.getSample (ch, i) / (float) chs; }
            bpm = listen::tempoFromName (c->name);
            if (bpm <= 0 && r->metadataValues[juce::WavAudioFormat::acidOneShot] != "1") { const double t = r->metadataValues[juce::WavAudioFormat::acidTempo].getDoubleValue(); if (t >= 60 && t <= 200) bpm = t; }
            if (n <= 0) err = "That file is empty.";
        }
        else err = "I couldn't open " + f.getFileName() + ". Use WAV, AIFF, FLAC, OGG or MP3.";
        juce::MessageManager::callAsync ([weak, c, err, bpm, job]
        {
            if (weak == nullptr || weak->listenJob != job) return;
            if (err.isNotEmpty()) { weak->listenBusy = false; weak->listenMessage = err; weak->listenVersion.fetch_add (1); return; }
            weak->listenToClip (c, 0, bpm);
        });
    });
}

void VegaChordsProcessor::listenToClip (std::shared_ptr<Clip> c, double sectionStart, double forcedBpm)
{
    const int job = ++listenJob; listenBusy = true; listenMessage = "Listening to " + c->name + " ..."; listenVersion.fetch_add (1);
    listen::Options o; o.bpm = forcedBpm; o.source = listenSource; o.recorded = c->recorded; o.wholeFile = c->seconds() <= listen::kMaxSection;
    o.extension = juce::roundToInt (p ("extension"));
    if (o.wholeFile) sectionStart = 0; else sectionStart = juce::jlimit (0.0, std::max (0.0, c->seconds() - 8.0), sectionStart);
    juce::WeakReference<VegaChordsProcessor> weak (this);
    const bool fresh = c != clip;
    listenPool.addJob ([weak, c, o, sectionStart, job, fresh]
    {
        const auto a0 = (size_t) (sectionStart * c->rate), a1 = std::min (c->mono.size(), a0 + (size_t) (listen::kMaxSection * c->rate));
        auto a = listen::analyse ({ c->mono.begin() + (long) a0, c->mono.begin() + (long) a1 }, c->rate, o);
        juce::MessageManager::callAsync ([weak, c, a = std::move (a), sectionStart, job, fresh]
        {
            if (weak == nullptr || weak->listenJob != job) return;
            auto& s = *weak; s.listenBusy = false;
            if (! a.ok) { s.listenMessage = a.error; if (fresh) { s.clip = c; s.analysis = {}; } s.listenVersion.fetch_add (1); return; }
            s.clip = c; s.analysis = a; s.listenSection = sectionStart;
            s.setParam ("tempo", (float) a.bpm);
            if (fresh)
            {   // sensible starting point: hear what was found, write the part that is missing
                if (a.single)
                { s.setParam (a.lineIsBass ? "bassLine" : "melLine", LaneHeard); s.setParam (a.lineIsBass ? "melLine" : "bassLine", LaneWritten); }
                else if (! a.single && s.laneMode (BassLane) == LaneOff && s.laneMode (MelodyLane) == LaneOff) { s.setParam ("bassLine", LaneHeard); s.setParam ("melLine", LaneWritten); }
                if (c->recorded) { if (s.heardChordsOn) s.useHeardChords (true); }       // a hummed idea goes over your own chords
                else s.useHeardChords (true);
            }
            else if (s.heardChordsOn) s.applyHeardChords();
            juce::String m; m << "Heard " << a.bars << (a.bars == 1 ? " bar" : " bars") << " in " << pcName (a.key, a.key, a.scale) << " " << scaleNames()[a.scale].toLowerCase() << " at " << juce::String (a.bpm, std::abs (a.bpm - std::round (a.bpm)) < 0.05 ? 0 : 1) << " BPM. ";
            m << (a.single ? "One clean line, so the notes should be close." : "A full mix: chords and bass are a good guess, the melody is rough. A stem works better.");
            s.listenMessage = m; s.lastLines = 0; s.updateLines(); s.listenVersion.fetch_add (1);
        });
    });
}
void VegaChordsProcessor::relisten (double sectionStart, double forcedBpm) { if (clip != nullptr) listenToClip (clip, sectionStart, forcedBpm); }

void VegaChordsProcessor::applyHeardChords()
{
    if (analysis.chords.empty()) return;
    setParam ("key", (float) analysis.key); setParam ("scale", (float) analysis.scale);
    for (int i = 0; i < kMaxSlots; ++i) slots[(size_t) i].root.store (-1);
    const int n = std::min ((int) analysis.chords.size(), kMaxSlots);
    for (int i = 0; i < n; ++i) setSlot (i, analysis.chords[(size_t) i], analysis.beats[(size_t) i]);
    numSlots.store (n); touch();
}
void VegaChordsProcessor::useHeardChords (bool on)
{
    if (on && analysis.ok) { if (! heardChordsOn) myChords = progressionTree(); heardChordsOn = true; applyHeardChords(); }
    else if (! on && heardChordsOn)
    {
        heardChordsOn = false;
        if (myChords.isValid()) { setParam ("key", (float) (int) myChords.getProperty ("key", key())); setParam ("scale", (float) (int) myChords.getProperty ("scale", scale())); restoreProgression (myChords); }
    }
    listenVersion.fetch_add (1);
}

// =====================================================================  the two lanes
void VegaChordsProcessor::newIdea (int lane)
{
    seeds[(size_t) lane] = 1 + rng.nextInt (1 << 20);
    setParam (lane == BassLane ? "bassLine" : "melLine", LaneWritten); lastLines = 0; updateLines();
}

juce::uint32 VegaChordsProcessor::linesHash() const
{
    juce::uint32 h = 2166136261u; auto add = [&] (int v) { h = (h ^ (juce::uint32) v) * 16777619u; };
    for (auto* id : { "bassLine", "melLine", "bassStyle", "melStyle", "bassBusy", "melBusy", "lineQuant", "lineSnap", "lineFollow", "key", "scale", "bassCh", "melodyCh" }) add (juce::roundToInt (p (id) * 10));
    const int n = numSlots.load(); add (n); for (int i = 0; i < n; ++i) { add (slots[(size_t) i].root.load()); add (slots[(size_t) i].quality.load()); add (slots[(size_t) i].beats.load()); }
    add ((int) seeds[0]); add ((int) seeds[1]); add (listenJob); add (analysis.ok); add (juce::roundToInt (analysis.bpm * 100)); add ((int) analysis.bass.size()); add ((int) analysis.melody.size());
    return h == 0 ? 1 : h;
}

void VegaChordsProcessor::updateLines()
{
    const auto h = linesHash(); if (h == lastLines) return; lastLines = h;
    lines::Settings s; s.key = key(); s.scale = scale();
    for (int i = 0; i < numSlots.load(); ++i) { s.chords.push_back (getSlot (i)); s.beats.push_back (juce::jlimit (1, 16, slots[(size_t) i].beats.load())); }
    if (analysis.ok && p ("lineFollow") > 0.5f) s.groove = &analysis.rhythm;
    const int chordBeats = std::max (1, s.totalBeats()), heardBeats = analysis.ok ? analysis.bars * 4 : 0; int len = chordBeats;
    for (int l = 0; l < 2; ++l) if (laneMode (l) == LaneHeard && analysis.ok) len = std::max (len, heardBeats);
    for (int l = 0; l < 2; ++l)
    {
        auto& out = lanes[(size_t) l]; out.clear(); const int m = laneMode (l); int own = chordBeats;
        if (m == LaneHeard && analysis.ok) { out = lines::fromHeard (analysis, l == BassLane, juce::roundToInt (p ("lineQuant")), p ("lineSnap") > 0.5f, s.key, s.scale); own = heardBeats; }
        else if (m == LaneWritten)
        {
            s.style = juce::roundToInt (p (l == BassLane ? "bassStyle" : "melStyle")); s.busy = p (l == BassLane ? "bassBusy" : "melBusy") * 0.01f; s.seed = seeds[(size_t) l];
            out = l == BassLane ? lines::writeBass (s) : lines::writeMelody (s);
        }
        const auto base = out; for (int at = own; at < len; at += own) for (auto n : base) { n.beat += at; if (n.beat < len) { n.len = std::min (n.len, len - n.beat); out.push_back (n); } }     // shorter part repeats
    }
    laneLen = len;
    Shared next; next.clip = clip; next.beats = len; next.bpm = analysis.ok ? analysis.bpm : 0; next.start = listenSection + analysis.offset; next.bass = laneMode (BassLane) != LaneOff && ! lanes[0].empty();
    for (int l = 0; l < 2; ++l) { const int ch = juce::roundToInt (p (l == BassLane ? "bassCh" : "melodyCh")); for (auto& n : lanes[(size_t) l]) next.events.push_back ({ n.beat, n.len, n.pitch, n.vel, ch }); }
    {
        const juce::SpinLock::ScopedLockType sl (sharedLock); next.version = shared.version + 1; std::swap (shared, next);
    }
    listenVersion.fetch_add (1);
}

// =====================================================================  saved with the project (notes and chords, not the audio)
juce::ValueTree VegaChordsProcessor::listenTree() const
{
    if (! analysis.ok) return {};
    juce::ValueTree t ("Listen"); const auto& a = analysis;
    t.setProperty ("bpm", a.bpm, nullptr); t.setProperty ("offset", a.offset, nullptr); t.setProperty ("seconds", a.seconds, nullptr); t.setProperty ("bars", a.bars, nullptr);
    t.setProperty ("key", a.key, nullptr); t.setProperty ("scale", a.scale, nullptr); t.setProperty ("single", a.single, nullptr); t.setProperty ("bassLine", a.lineIsBass, nullptr);
    juce::StringArray c, r; for (size_t i = 0; i < a.chords.size(); ++i) c.add (juce::String (a.chords[i].root) + "," + juce::String (a.chords[i].quality) + "," + juce::String (a.beats[i]));
    for (float v : a.rhythm) r.add (juce::String (v, 3));
    auto pack = [] (const std::vector<listen::Note>& v) { juce::StringArray s; for (auto& n : v) s.add (juce::String (n.start, 4) + "," + juce::String (n.len, 4) + "," + juce::String (n.pitch) + "," + juce::String (n.vel, 2)); return s.joinIntoString (";"); };
    t.setProperty ("chords", c.joinIntoString (";"), nullptr); t.setProperty ("rhythm", r.joinIntoString (";"), nullptr);
    t.setProperty ("bass", pack (a.bass), nullptr); t.setProperty ("melody", pack (a.melody), nullptr); t.setProperty ("name", clip != nullptr ? clip->name : juce::String(), nullptr);
    return t;
}
void VegaChordsProcessor::restoreListen (const juce::ValueTree& t)
{
    ++listenJob; listenBusy = false; analysis = {}; clip = nullptr; lastLines = 0; listenMessage = {};
    if (t.isValid())
    {
        auto& a = analysis; a.bpm = juce::jlimit (30.0, 300.0, (double) t.getProperty ("bpm", 120.0)); a.offset = t.getProperty ("offset", 0.0); a.seconds = t.getProperty ("seconds", 0.0);
        a.bars = juce::jlimit (1, listen::kMaxBars, (int) t.getProperty ("bars", 4)); a.key = juce::jlimit (0, 11, (int) t.getProperty ("key", 0)); a.scale = juce::jlimit (0, 7, (int) t.getProperty ("scale", 0)); a.single = t.getProperty ("single", false); a.lineIsBass = t.getProperty ("bassLine", false);
        auto split = [] (const juce::var& v, const char* d) { return juce::StringArray::fromTokens (v.toString(), d, ""); };
        for (auto& s : split (t["chords"], ";")) { auto f = split (s, ","); if (f.size() == 3) { a.chords.push_back ({ juce::jlimit (-1, 11, f[0].getIntValue()), juce::jlimit (0, (int) NumQualities - 1, f[1].getIntValue()), {} }); a.beats.push_back (juce::jlimit (1, 16, f[2].getIntValue())); } }
        auto r = split (t["rhythm"], ";"); for (int i = 0; i < 16 && i < r.size(); ++i) a.rhythm[(size_t) i] = r[i].getFloatValue();
        auto unpack = [&] (const juce::var& v) { std::vector<listen::Note> o; for (auto& s : split (v, ";")) { auto f = split (s, ","); if (f.size() == 4) o.push_back ({ f[0].getDoubleValue(), f[1].getDoubleValue(), juce::jlimit (0, 127, f[2].getIntValue()), f[3].getFloatValue() }); } return o; };
        a.bass = unpack (t["bass"]); a.melody = unpack (t["melody"]); a.ok = ! a.chords.empty();
        listenMessage = "Notes and chords restored from your project" + (t["name"].toString().isNotEmpty() ? " (" + t["name"].toString() + ")" : juce::String()) + ". Load the audio again to hear the original.";
    }
    listenVersion.fetch_add (1);
}
