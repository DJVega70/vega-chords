#pragma once
// Included by PluginEditor.cpp. The Listen page: drop or record audio, see what was heard, write new parts, drag MIDI out.
namespace
{
//==============================================================================
class ClipView : public juce::Component
{
public:
    explicit ClipView (VegaChordsProcessor& p) : proc (p) {}
    std::function<void()> onBrowse; bool dropHover = false;
    void refresh()
    {
        const auto c = proc.listenClip(); if (c.get() == last && ! peaks.empty() == (c != nullptr)) return;
        last = c.get(); peaks.clear(); if (c == nullptr || c->mono.empty()) return;
        const int n = 700; peaks.assign (n, 0.0f); float mx = 1e-6f;
        for (size_t i = 0; i < c->mono.size(); ++i) { auto& p = peaks[std::min<size_t> (n - 1, i * n / c->mono.size())]; p = std::max (p, std::abs (c->mono[i])); mx = std::max (mx, p); }
        for (auto& p : peaks) p /= mx;
    }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat(); vegaui::drawScreen (g, r);
        const auto c = proc.listenClip(); auto b = r.reduced (8, 8);
        if (proc.recording())
        {
            const double s = proc.recordedSeconds(); g.setFont (VegaFonts::ui (26.0f, true)); g.setColour (s < 0 ? VegaColours::gold : juce::Colour (0xffff6b5e));
            const int beat = 4 - (int) std::floor (-s / (60.0 / proc.projectTempo()));
            g.drawText (s < 0 ? "GET READY  " + juce::String (juce::jlimit (1, 4, beat)) : "RECORDING  " + juce::String (s, 1) + " s", b.withTrimmedBottom (26).toNearestInt(), juce::Justification::centred);
            auto m = b.removeFromBottom (12).reduced (120, 2); g.setColour (VegaColours::line); g.fillRoundedRectangle (m, 3); g.setColour (VegaColours::accent); g.fillRoundedRectangle (m.withWidth (m.getWidth() * std::sqrt (juce::jlimit (0.0f, 1.0f, proc.recordLevel()))), 3);
        }
        else if (c == nullptr || peaks.empty())
        {
            g.setColour (dropHover ? VegaColours::accent : VegaColours::textDim); g.setFont (VegaFonts::ui (17.0f, true));
            g.drawText ("DROP A LOOP, STEM OR VOCAL HERE", b.withTrimmedBottom (22).toNearestInt(), juce::Justification::centred);
            g.setFont (VegaFonts::ui (12.0f)); g.drawText ("or click to browse, or press RECORD and hum an idea", b.withTrimmedTop (34).toNearestInt(), juce::Justification::centred);
        }
        else
        {
            const double secs = c->seconds(), sel0 = proc.listenSection, sel1 = std::min (secs, sel0 + (secs > listen::kMaxSection ? listen::kMaxSection : secs));
            const float w = b.getWidth() / (float) peaks.size();
            for (size_t i = 0; i < peaks.size(); ++i)
            {
                const double t = secs * (double) i / (double) peaks.size(); const bool in = t >= sel0 && t <= sel1; const float h = std::max (1.0f, peaks[i] * (b.getHeight() - 14));
                g.setColour (in ? VegaColours::accent.withAlpha (0.85f) : VegaColours::textDim.withAlpha (0.35f)); g.fillRect (b.getX() + (float) i * w, b.getCentreY() + 6 - h / 2, std::max (1.0f, w - 0.4f), h);
            }
            g.setFont (VegaFonts::ui (11.0f, true)); g.setColour (VegaColours::text); g.drawText (c->name + "   " + juce::String (secs, 1) + " s", b.withHeight (14).toNearestInt(), juce::Justification::left);
            if (secs > listen::kMaxSection) { g.setColour (VegaColours::gold); g.drawText ("LONG FILE: CLICK THE PART TO LISTEN TO", b.withHeight (14).toNearestInt(), juce::Justification::right); }
        }
        if (dropHover) { g.setColour (VegaColours::accent); g.drawRoundedRectangle (r.reduced (1), 3, 2); }
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const auto c = proc.listenClip(); if (proc.recording() || proc.listening()) return;
        if (c != nullptr && c->seconds() > listen::kMaxSection) proc.relisten (juce::jlimit (0.0, 1.0, (e.position.x - 8.0) / (getWidth() - 16.0)) * c->seconds(), 0);
        else if (c == nullptr && onBrowse) onBrowse();
    }
private:
    VegaChordsProcessor& proc; std::vector<float> peaks; const void* last = nullptr;
};

//==============================================================================
class LineRoll : public juce::Component
{
public:
    explicit LineRoll (VegaChordsProcessor& p) : proc (p) { setInterceptsMouseClicks (false, false); }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat(); vegaui::drawScreen (g, r); r = r.reduced (6, 4); auto head = r.removeFromTop (20);
        const double beats = std::max (4.0, proc.laneBeats()); const float px = r.getWidth() / (float) beats;
        const auto bass = proc.laneNotes (0), mel = proc.laneNotes (1);
        // chords along the top
        double at = 0; int total = 0; for (int i = 0; i < proc.numSlots.load(); ++i) total += proc.slots[(size_t) i].beats.load(); total = std::max (1, total);
        for (int i = 0; at < beats - 1e-6; i = (i + 1) % std::max (1, proc.numSlots.load()))
        {
            const int b = std::max (1, proc.slots[(size_t) i].beats.load()); const auto c = proc.getSlot (i); auto cell = juce::Rectangle<float> (r.getX() + (float) at * px, head.getY(), (float) std::min ((double) b, beats - at) * px, head.getHeight()).reduced (1, 1);
            g.setColour (juce::Colour (0xff242424)); g.fillRoundedRectangle (cell, 3);
            if (c.valid()) { g.setColour (VegaColours::text); g.setFont (VegaFonts::ui (cell.getWidth() > 60 ? 12.5f : 10.0f, true)); g.drawFittedText (c.name (proc.key(), proc.scale()), cell.toNearestInt(), juce::Justification::centred, 1); }
            at += b;
        }
        for (int q = 0; q <= (int) beats; ++q) { g.setColour (VegaColours::line.withAlpha (q % 4 == 0 ? 0.9f : 0.3f)); g.drawVerticalLine ((int) (r.getX() + (float) q * px), r.getY() + 2, r.getBottom()); }
        if (bass.empty() && mel.empty())
        {
            g.setColour (VegaColours::textDim); g.setFont (VegaFonts::ui (14.0f)); g.drawText ("Your bass line and melody show up here", r.toNearestInt(), juce::Justification::centred); return;
        }
        // each part gets its own band, scaled to its range, so neither is squashed
        const bool both = ! bass.empty() && ! mel.empty(); auto top = both ? r.removeFromTop (r.getHeight() * 0.54f) : r;
        if (! mel.empty()) band (g, both ? top : r, mel, VegaColours::accent, "MELODY", px);
        if (both) { g.setColour (VegaColours::line); g.drawHorizontalLine ((int) r.getY(), r.getX(), r.getRight()); }
        if (! bass.empty()) band (g, r, bass, VegaColours::gold, "BASS", px);
        if (proc.playingSlot.load() >= 0)
        { const float x = r.getX() + (float) std::fmod (std::max (0.0, proc.uiBeat.load()), beats) * px; g.setColour (juce::Colours::white.withAlpha (0.8f)); g.fillRect (x, head.getBottom(), 1.5f, r.getBottom() - head.getBottom()); }
    }
private:
    void band (juce::Graphics& g, juce::Rectangle<float> r, const lines::Line& l, juce::Colour c, const char* name, float px)
    {
        int lo = 127, hi = 0; for (auto& n : l) { lo = std::min (lo, n.pitch); hi = std::max (hi, n.pitch); } while (hi - lo < 11) { --lo; ++hi; }
        r = r.reduced (0, 5); const float h = r.getHeight() / (float) (hi - lo + 1);
        g.setColour (c.withAlpha (0.10f)); for (int p = lo; p <= hi; ++p) if (((p - proc.key()) % 12 + 12) % 12 == 0) g.fillRect (r.getX(), r.getBottom() - (float) (p - lo + 1) * h, r.getWidth(), h);
        for (auto& n : l)
        {
            const auto b = juce::Rectangle<float> (r.getX() + (float) n.beat * px, r.getBottom() - (float) (n.pitch - lo + 1) * h, std::max (3.0f, (float) n.len * px - 1), std::max (3.0f, h - 1));
            g.setColour (c.withAlpha (0.35f + 0.6f * (float) n.vel / 127.0f)); g.fillRoundedRectangle (b, 1.5f);
        }
        g.setColour (c.withAlpha (0.75f)); g.setFont (VegaFonts::ui (9.5f, true)); g.drawText (name, (int) r.getX() + 4, (int) r.getY() - 3, 70, 11, juce::Justification::left);
    }
    VegaChordsProcessor& proc;
};

//==============================================================================
class LineDrag : public juce::Component
{
public:
    LineDrag (VegaChordsProcessor& p, int laneIndex, const juce::String& t, juce::Colour c) : proc (p), lane (laneIndex), text (t), colour (c) { setMouseCursor (juce::MouseCursor::DraggingHandCursor); }
    bool ready() const { return lane < 0 ? true : ! proc.laneNotes (lane).empty(); }
    void paint (juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat().reduced (1.0f); const float a = ready() ? 1.0f : 0.35f;
        g.setColour (colour.withAlpha ((isMouseOver() ? 0.35f : 0.2f) * a)); g.fillRoundedRectangle (b, 4.0f); g.setColour (colour.withAlpha (a)); g.drawRoundedRectangle (b, 4.0f, 1.2f);
        g.setFont (VegaFonts::ui (11.5f, true)); g.drawText (juce::String::fromUTF8 ("\xe2\x87\xb1  ") + text, b.toNearestInt(), juce::Justification::centred);
    }
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragging || ! ready() || e.getDistanceFromDragStart() < 6) return;
        dragging = true; const auto f = proc.exportLine (lane); juce::Component::SafePointer<LineDrag> safe (this);
        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this, [safe] { if (safe != nullptr) safe->dragging = false; });
    }
    void mouseUp (const juce::MouseEvent&) override { dragging = false; }
private:
    VegaChordsProcessor& proc; int lane; juce::String text; juce::Colour colour; bool dragging = false;
};

//==============================================================================
class ListenPage : public juce::Component, public juce::FileDragAndDropTarget
{
public:
    explicit ListenPage (VegaChordsProcessor& p) : proc (p), clip (p), roll (p),
        bassMode (p.apvts, "bassLine", "Bass Line"), bassStyle (p.apvts, "bassStyle", "Style"), melMode (p.apvts, "melLine", "Melody"), melStyle (p.apvts, "melStyle", "Style"),
        quant (p.apvts, "lineQuant", "Quantize Heard"), bassBusy (p.apvts, "bassBusy", "Busy"), melBusy (p.apvts, "melBusy", "Busy"), melCh (p.apvts, "melodyCh", "Melody Ch"), snap (p.apvts, "lineSnap", "Snap to Key"), follow (p.apvts, "lineFollow", "Follow Rhythm"),
        dragBass (p, 0, "DRAG BASS", VegaColours::gold), dragMel (p, 1, "DRAG MELODY", VegaColours::accent), dragAll (p, -1, "DRAG ALL", VegaColours::text)
    {
        clip.onBrowse = [this] { browse(); };
        for (auto* c : std::initializer_list<juce::Component*> { &clip, &roll, &bassMode, &bassStyle, &melMode, &melStyle, &quant, &bassBusy, &melBusy, &melCh, &snap, &follow, &dragBass, &dragMel, &dragAll }) addAndMakeVisible (c);
        auto btn = [&] (juce::TextButton& b, const char* t, std::function<void()> f) { b.setButtonText (t); b.onClick = std::move (f); addAndMakeVisible (b); };
        btn (load, "LOAD AUDIO", [this] { browse(); });
        btn (record, "RECORD", [this] { toggleRecord(); });
        btn (input, "INPUT", [this] { inputMenu(); });
        btn (click, "CLICK", [this] { proc.clickOn.store (click.getToggleState()); }); click.setClickingTogglesState (true); click.setToggleState (proc.clickOn.load(), juce::dontSendNotification); click.setColour (juce::TextButton::buttonOnColourId, VegaColours::accent);
        btn (half, juce::String::fromUTF8 ("\xc3\xb7" "2").toRawUTF8(), [this] { proc.relisten (proc.listenSection, juce::jlimit (40.0, 240.0, proc.heard().bpm / 2)); });
        half.setButtonText (juce::String::fromUTF8 ("\xc3\xb7" "2"));
        btn (twice, "x2", [this] { proc.relisten (proc.listenSection, juce::jlimit (40.0, 240.0, proc.heard().bpm * 2)); }); twice.setButtonText (juce::String::fromUTF8 ("\xc3\x97" "2"));
        btn (project, "PROJECT", [this] { proc.relisten (proc.listenSection, proc.projectTempo()); });
        btn (source, "AUTO", [this] { sourceMenu(); });
        btn (fromAudio, "FROM AUDIO", [this] { proc.useHeardChords (true); }); btn (mine, "MY CHORDS", [this] { proc.useHeardChords (false); });
        btn (ideaBass, "NEW BASS IDEA", [this] { proc.newIdea (0); }); btn (ideaMel, "NEW MELODY IDEA", [this] { proc.newIdea (1); });
        ideaBass.setColour (juce::TextButton::buttonColourId, VegaColours::gold.withAlpha (0.35f)); ideaMel.setColour (juce::TextButton::buttonColourId, VegaColours::accentDim);
        btn (play, "PLAY", [this] { proc.internalPlay.store (play.getToggleState()); }); play.setClickingTogglesState (true); play.setColour (juce::TextButton::buttonOnColourId, VegaColours::accent);
        btn (original, "ORIGINAL", [this] { proc.playOriginal.store (original.getToggleState()); }); original.setClickingTogglesState (true); original.setColour (juce::TextButton::buttonOnColourId, VegaColours::gold);
        btn (close, "BACK TO CHORDS", [this] { setVisible (false); });
        bpm.setJustificationType (juce::Justification::centred); bpm.setEditable (true); bpm.setFont (VegaFonts::ui (19.0f, true)); bpm.setColour (juce::Label::textColourId, VegaColours::accent);
        bpm.onTextChange = [this] { const double v = bpm.getText().getDoubleValue(); if (v >= 40 && v <= 240 && proc.heard().ok) proc.relisten (proc.listenSection, v); else update(); };
        addAndMakeVisible (bpm); original.setTooltip ("Hear the clip underneath while the plugin plays by itself");
        update();
    }

    void tick()
    {
        if (! isVisible()) return;
        const int v = proc.listenVersion.load(); if (v != seen) { seen = v; update(); }
        if (proc.recording()) { clip.repaint(); if (proc.recordedSeconds() > 32.0) proc.stopRecording(); }
        const bool playing = proc.playingSlot.load() >= 0; if (playing || wasPlaying) roll.repaint(); wasPlaying = playing;
        if (play.getToggleState() != proc.internalPlay.load()) play.setToggleState (proc.internalPlay.load(), juce::dontSendNotification);
        if (proc.listening()) repaint (statusArea);
        const int k = proc.key() * 16 + proc.scale() + proc.editVersion.load() * 512; if (k != lastKey) { lastKey = k; roll.repaint(); repaint(); }
    }

    void update()
    {
        const auto& a = proc.heard(); const bool ok = a.ok, haveClip = proc.listenClip() != nullptr, free = ! proc.listening() && ! proc.recording();
        bpm.setText (ok ? juce::String (a.bpm, std::abs (a.bpm - std::round (a.bpm)) < 0.05 ? 0 : 1) : "-", juce::dontSendNotification); bpm.setEnabled (ok && haveClip && free);
        for (auto* b : { &half, &twice, &project }) b->setEnabled (ok && haveClip && free);
        load.setEnabled (free); input.setEnabled (free); source.setEnabled (free); original.setEnabled (ok && haveClip); record.setEnabled (! proc.listening());
        record.setButtonText (proc.recording() ? "STOP" : "RECORD"); record.setToggleState (proc.recording(), juce::dontSendNotification);
        source.setButtonText (proc.listenSource == listen::SingleLine ? "SINGLE LINE" : proc.listenSource == listen::FullMix ? "FULL MIX" : ok ? (a.single ? "AUTO: SINGLE LINE" : "AUTO: FULL MIX") : "AUTO");
        input.setButtonText ("INPUT: " + (proc.inputName().isEmpty() ? juce::String ("DEFAULT") : proc.inputName().toUpperCase()));
        fromAudio.setEnabled (ok); const bool h = proc.usingHeardChords();
        fromAudio.setToggleState (h, juce::dontSendNotification); mine.setToggleState (! h, juce::dontSendNotification);
        clip.refresh(); repaint();
    }

    void paint (juce::Graphics& g) override
    {
        vegaui::drawBody (g, getLocalBounds()); const int W = getWidth();
        g.setColour (VegaColours::accent); g.setFont (VegaFonts::ui (15.0f, true)); g.drawText ("LISTEN", 14, 8, 80, 20, juce::Justification::left);
        g.setColour (VegaColours::textDim); g.setFont (VegaFonts::ui (11.5f)); g.drawText ("Turn a loop, a stem or your voice into a bass line and a melody", 78, 9, 500, 20, juce::Justification::left);
        auto tile = [&] (int x, int w, const char* t) { g.setColour (juce::Colour (0xff1b1b1b)); g.fillRoundedRectangle ((float) x, 158, (float) w, 58, 4); g.setColour (VegaColours::textDim); g.setFont (VegaFonts::ui (9.5f, true)); g.drawText (t, x, 162, w, 12, juce::Justification::centred); };
        tile (12, 170, "KEY"); tile (190, 330, "TEMPO"); tile (528, 210, "HEARD AS"); tile (746, 290, "CHORDS"); tile (1044, W - 1056, "GROOVE HEARD");
        g.setColour (VegaColours::accent); g.setFont (VegaFonts::ui (19.0f, true)); g.drawText (pcName (proc.key(), proc.key(), proc.scale()) + " " + scaleNames()[proc.scale()], 12, 178, 170, 30, juce::Justification::centred);
        const auto& a = proc.heard(); const float bw = (float) (W - 1056 - 24) / 16.0f;
        for (int i = 0; i < 16; ++i) { const float h = a.ok ? 3 + 27 * a.rhythm[(size_t) i] : 3; g.setColour ((i % 4 == 0 ? VegaColours::gold : VegaColours::accent).withAlpha (a.ok ? 0.85f : 0.25f)); g.fillRect (1056 + (float) i * bw, 211 - h, bw - 2, h); }
        for (int l = 0; l < 2; ++l)
        {
            const juce::Rectangle<float> r (l == 0 ? 12.0f : 470.0f, 458, 450, 128); g.setColour (juce::Colour (0xff232323)); g.fillRoundedRectangle (r, 5);
            g.setColour ((l == 0 ? VegaColours::gold : VegaColours::accent).withAlpha (proc.laneMode (l) != 0 ? 0.6f : 0.2f)); g.drawRoundedRectangle (r, 5, 1.2f);
        }
        g.setColour (juce::Colour (0xff232323)); g.fillRoundedRectangle (928, 458, (float) W - 940, 128, 5);
        const bool bad = ! proc.listening() && proc.listenMessage.isNotEmpty() && ! proc.heard().ok;
        g.setColour (bad ? VegaColours::gold : VegaColours::text.withAlpha (0.85f)); g.setFont (VegaFonts::ui (12.5f));
        g.drawFittedText (proc.listenMessage.isNotEmpty() ? proc.listenMessage : juce::String ("Start with a stem when you can: one instrument or voice on its own gives the cleanest notes. NEW IDEA writes parts over your chords, with or without audio."), statusArea, juce::Justification::centredLeft, 2);
    }

    void resized() override
    {
        const int W = getWidth(); clip.setBounds (12, 34, W - 236, 116); const int bx = W - 216;
        load.setBounds (bx, 34, 204, 26); record.setBounds (bx, 64, 134, 26); click.setBounds (bx + 138, 64, 66, 26); input.setBounds (bx, 94, 204, 24); close.setBounds (bx, 124, 204, 26);
        bpm.setBounds (196, 178, 96, 30); half.setBounds (296, 182, 40, 24); twice.setBounds (340, 182, 40, 24); project.setBounds (386, 182, 126, 24);
        source.setBounds (536, 182, 194, 24); fromAudio.setBounds (754, 182, 136, 24); mine.setBounds (894, 182, 134, 24);
        roll.setBounds (12, 224, W - 24, 226);
        auto lane = [] (int x, juce::Component& mode, juce::Component& style, juce::Component& busy, juce::Component& idea, juce::Component& drag)
        { mode.setBounds (x + 10, 466, 124, 46); style.setBounds (x + 138, 466, 140, 46); busy.setBounds (x + 290, 462, 76, 118); idea.setBounds (x + 14, 546, 128, 28); drag.setBounds (x + 148, 546, 128, 28); };
        lane (12, bassMode, bassStyle, bassBusy, ideaBass, dragBass); lane (470, melMode, melStyle, melBusy, ideaMel, dragMel);
        melCh.setBounds (470 + 366, 462, 78, 118);
        quant.setBounds (936, 464, 150, 46); snap.setBounds (934, 514, 76, 72); follow.setBounds (1012, 514, 84, 72); play.setBounds (1152, 474, 62, 28); original.setBounds (1218, 474, 66, 28); dragAll.setBounds (1152, 546, 132, 28);
        statusArea = { 16, 592, W - 32, 38 };
    }

    bool isInterestedInFileDrag (const juce::StringArray& f) override { return f.size() > 0 && juce::File (f[0]).hasFileExtension ("wav;aif;aiff;flac;ogg;mp3;m4a;wma"); }
    void fileDragEnter (const juce::StringArray&, int, int) override { clip.dropHover = true; clip.repaint(); }
    void fileDragExit (const juce::StringArray&) override { clip.dropHover = false; clip.repaint(); }
    void filesDropped (const juce::StringArray& f, int, int) override { clip.dropHover = false; if (! proc.recording()) proc.listenToFile (juce::File (f[0])); }

private:
    void browse()
    {
        if (proc.recording()) return;
        chooser = std::make_unique<juce::FileChooser> ("Choose a loop, stem or vocal", juce::File (proc.apvts.state.getProperty ("listenFolder", juce::File::getSpecialLocation (juce::File::userMusicDirectory).getFullPathName()).toString()), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        { const auto f = fc.getResult(); if (f == juce::File()) return; proc.apvts.state.setProperty ("listenFolder", f.getParentDirectory().getFullPathName(), nullptr); proc.listenToFile (f); });
    }
    void toggleRecord()
    {
        if (proc.recording()) { proc.stopRecording(); update(); return; }
        juce::Component::SafePointer<ListenPage> safe (this);
        juce::RuntimePermissions::request (juce::RuntimePermissions::recordAudio, [safe] (bool granted)
        {
            if (safe == nullptr) return;
            juce::String err; auto& pr = safe->proc;
            if (! granted) err = "This app isn't allowed to use the microphone."; else pr.startRecording (err);
            pr.listenMessage = err.isEmpty() ? "One bar of count-in, then sing, hum or play along to the click. Press STOP when you're done. Headphones keep the click out of the take."
                                             : "Couldn't open the audio input (" + err + "). Pick another INPUT. If the interface is busy in FL Studio's ASIO mode, record in FL and drop the file here.";
            safe->update();
        });
    }
    void inputMenu()
    {
        juce::PopupMenu m; const auto names = proc.inputNames(); m.addItem (1, "Windows / Mac default input", true, proc.inputName().isEmpty()); m.addSeparator();
        for (int i = 0; i < names.size(); ++i) m.addItem (10 + i, names[i], true, names[i] == proc.inputName());
        if (names.isEmpty()) m.addItem (-1, "No inputs found", false);
        juce::Component::SafePointer<ListenPage> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&input), [safe, names] (int r) { if (safe == nullptr || r < 1) return; safe->proc.setInputName (r == 1 ? juce::String() : names[r - 10]); safe->update(); });
    }
    void sourceMenu()
    {
        juce::PopupMenu m; const char* t[] { "Auto", "Single line (bass, vocal, lead, humming)", "Full mix or chords" }; for (int i = 0; i < 3; ++i) m.addItem (1 + i, t[i], true, proc.listenSource == i);
        juce::Component::SafePointer<ListenPage> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&source), [safe] (int r) { if (safe == nullptr || r < 1) return; auto& p = safe->proc; p.listenSource = r - 1; if (p.listenClip() != nullptr) p.relisten (p.listenSection, p.heard().ok ? p.heard().bpm : 0); safe->update(); });
    }

    VegaChordsProcessor& proc; ClipView clip; LineRoll roll;
    vegaui::Choice bassMode, bassStyle, melMode, melStyle, quant; vegaui::Knob bassBusy, melBusy, melCh; vegaui::Toggle snap, follow;
    LineDrag dragBass, dragMel, dragAll; juce::Label bpm;
    juce::TextButton load, record, input, click, half, twice, project, source, fromAudio, mine, ideaBass, ideaMel, play, original, close;
    std::unique_ptr<juce::FileChooser> chooser; juce::Rectangle<int> statusArea; int seen = -1, lastKey = -1; bool wasPlaying = false;
};
} // namespace
