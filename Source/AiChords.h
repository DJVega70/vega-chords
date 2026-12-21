#pragma once
#include <juce_core/juce_core.h>
#include "ChordTheory.h"

// =====================================================================
//  Vega Productions Chords — AI Ideas
//  Asks a local LLM server (LM Studio, OpenAI-compatible API) for chord
//  progressions and turns its answer into Vega Chord slots.
// =====================================================================
namespace vch::ai
{
constexpr int kMaxSlotsAi = 16;
struct Idea
{
    juce::String name;
    std::vector<Chord> chords;
    juce::StringArray symbols;       // what the model wrote, for display
    int key = -1, scale = -1;        // optional key suggestion
    int pattern = -1;                // optional rhythm (index into patternNames)
    float gate = -1.0f;              // optional note length, 10..100 %
};

// ---------------------------------------------------------------- rhythm
/** "Syncopated 3-3-2", "syncopated stabs", "arp down" ... -> pattern index, or -1. */
inline int parsePattern (const juce::String& text)
{
    const auto t = text.toLowerCase();
    if (t.isEmpty()) return -1;
    for (int i = 0; i < patternNames().size(); ++i) if (t.trim() == patternNames()[i].toLowerCase()) return i;
    if (t.contains ("sync") || t.contains ("3-3-2") || t.contains ("332") || t.contains ("tresillo")) return 4;
    if (t.contains ("offbeat") || t.contains ("off-beat") || t.contains ("off beat")) return 3;
    if (t.contains ("arp")) return t.contains ("up/down") || t.contains ("up-down") || t.contains ("updown") ? 7 : (t.contains ("down") ? 6 : 5);
    if (t.contains ("eighth") || t.contains ("8th")) return 2;
    if (t.contains ("quarter") || t.contains ("four on the floor") || t.contains ("4/4 stab")) return 1;
    if (t.contains ("sustain") || t.contains ("pad") || t.contains ("held") || t.contains ("whole note")) return 0;
    return -1;
}

/** What the user's own words ask for ("deep house, syncopated stabs"): pattern + gate, -1 where they say nothing. */
inline std::pair<int, float> rhythmFromRequest (const juce::String& request)
{
    const auto t = request.toLowerCase();
    int pattern = parsePattern (t);
    float gate = -1.0f;
    const bool stabs = t.contains ("stab") || t.contains ("chop") || t.contains ("staccato") || t.contains ("punchy") || t.contains ("plucky");
    if (stabs) { gate = 40.0f; if (pattern < 0) pattern = 4; }
    else if (pattern == 4 || pattern == 3) gate = 55.0f;
    else if (pattern == 0) gate = 95.0f;
    else if (pattern >= 5) gate = 75.0f;
    return { pattern, gate };
}
struct Result { std::vector<Idea> ideas; juce::String error; };

inline juce::String defaultServer() { return "http://localhost:1234"; }

// ---------------------------------------------------------------- chord symbols
/** "Am9", "F#m7b5", "Bbmaj7/D", "C-7", "Gø" ... -> Chord (root pitch class + quality). Invalid -> root -1. */
inline Chord parseChordSymbol (juce::String s)
{
    s = s.trim().replace (juce::String::fromUTF8 ("\xe2\x99\xaf"), "#").replace (juce::String::fromUTF8 ("\xe2\x99\xad"), "b");
    s = s.upToFirstOccurrenceOf ("/", false, false).removeCharacters (" ()[]");
    if (s.isEmpty()) return {};
    static const juce::String letters ("CDEFGAB");
    static const int pcs[] { 0, 2, 4, 5, 7, 9, 11 };
    const int li = letters.indexOfChar (juce::CharacterFunctions::toUpperCase (s[0]));
    if (li < 0) return {};
    int root = pcs[li], pos = 1;
    while (pos < s.length() && (s[pos] == '#' || s[pos] == 'b'))
        root += s[pos++] == '#' ? 1 : -1;
    root = (root % 12 + 12) % 12;
    juce::String suf = s.substring (pos);

    // case-sensitive aliases first ("M7" is major, "m7" is minor)
    static const std::vector<std::pair<juce::String, juce::String>> alias {
        { "maj", "" }, { "M", "" }, { "Maj", "" }, { "min", "m" }, { "mi", "m" }, { "-", "m" },
        { "M7", "maj7" }, { "Maj7", "maj7" }, { "ma7", "maj7" }, { juce::String::fromUTF8 ("\xce\x94"), "maj7" }, { juce::String::fromUTF8 ("\xce\x94") + "7", "maj7" },
        { "M9", "maj9" }, { "Maj9", "maj9" }, { "ma9", "maj9" }, { juce::String::fromUTF8 ("\xce\x94") + "9", "maj9" },
        { "min7", "m7" }, { "mi7", "m7" }, { "-7", "m7" }, { "min9", "m9" }, { "-9", "m9" }, { "min11", "m11" }, { "-11", "m11" },
        { juce::String::fromUTF8 ("\xc3\xb8"), "m7b5" }, { juce::String::fromUTF8 ("\xc3\xb8") + "7", "m7b5" }, { "min7b5", "m7b5" }, { "m7-5", "m7b5" }, { "-7b5", "m7b5" },
        { juce::String::fromUTF8 ("\xc2\xb0"), "dim" }, { "o", "dim" }, { juce::String::fromUTF8 ("\xc2\xb0") + "7", "dim7" }, { "o7", "dim7" },
        { "+", "aug" }, { "sus", "sus4" }, { "7sus", "7sus4" }, { "dom7", "7" }, { "min6", "m6" }, { "-6", "m6" },
        { "mM7", "mmaj7" }, { "minmaj7", "mmaj7" }, { "-maj7", "mmaj7" }, { "madd9", "madd9" }, { "2", "sus2" }, { "add2", "add9" } };
    for (auto& [from, to] : alias) if (suf == from) { suf = to; break; }

    for (int q = 0; q < NumQualities; ++q)
        if (juce::String (suffix (q)).removeCharacters ("()") == suf) return { root, q, {} };

    // anything else (7#9, maj13, 9sus4, m13 ...): closest chord the engine knows
    // altered tensions (7#9, 7b9, 7#11, 7b13 ...) are still dominant 7ths, not 9ths/11ths/13ths
    juce::String l = suf.toLowerCase();
    for (auto* alt : { "#9", "b9", "#11", "b13", "#5", "alt" }) l = l.replace (alt, "");
    const bool minor = (suf.startsWith ("m") && ! l.startsWith ("maj")) || suf.startsWith ("-") || l.startsWith ("min");
    const bool majorSeventh = l.contains ("maj") || suf.contains ("M7") || suf.contains ("M9");
    int q;
    if (l.contains ("dim")) q = l.contains ("7") ? Dim7 : Dim;
    else if (l.contains ("b5") && minor) q = HalfDim7;
    else if (l.contains ("aug") || suf.contains ("+")) q = Aug;
    else if (l.contains ("sus")) q = l.contains ("7") || l.contains ("9") || l.contains ("13") ? Dom7Sus4 : (l.contains ("2") ? Sus2 : Sus4);
    else if (l.contains ("13")) q = minor ? Min11 : (majorSeventh ? Maj9 : Dom13);
    else if (l.contains ("11")) q = minor ? Min11 : (majorSeventh ? Maj9 : Dom9);
    else if (l.contains ("9")) q = minor ? Min9 : (majorSeventh ? Maj9 : Dom9);
    else if (l.contains ("7")) q = minor ? Min7 : (majorSeventh ? Maj7 : Dom7);
    else if (l.contains ("6")) q = minor ? Min6 : Maj6;
    else q = minor ? Min : Maj;
    return { root, q, {} };
}

/** "A minor", "F# Dorian", "Eb major", "Cm" -> (root, scale index). -1 if unknown. */
inline std::pair<int, int> parseKey (const juce::String& text)
{
    const auto t = text.trim();
    if (t.isEmpty()) return { -1, -1 };
    const auto rootPart = t.upToFirstOccurrenceOf (" ", false, false);
    const auto c = parseChordSymbol (rootPart);
    if (! c.valid()) return { -1, -1 };
    const auto rest = t.fromFirstOccurrenceOf (" ", false, false).trim().toLowerCase();
    int scale = isMinorish (c.quality) ? 1 : 0;
    for (int i = 0; i < scaleNames().size(); ++i) if (rest.startsWith (scaleNames()[i].toLowerCase())) scale = i;
    if (rest.startsWith ("min")) scale = 1;
    if (rest.startsWith ("maj")) scale = 0;
    return { c.root, scale };
}

/** Strict check for free text: is this whole token a chord symbol (so words like "Bass" or "A" in a sentence don't count)? */
inline bool looksLikeChord (const juce::String& token)
{
    auto t = token.trim().trimCharactersAtStart ("*_`\"'([").trimCharactersAtEnd ("*_`\"'.,;:)]!?");
    if (t.isEmpty() || juce::String ("ABCDEFG").indexOfChar (t[0]) < 0) return false;
    int i = 1;
    if (i < t.length() && (t[i] == '#' || t[i] == 'b' || t[i] == 0x266f || t[i] == 0x266d)) ++i;
    static const juce::StringArray parts { "maj", "Maj", "min", "dim", "aug", "sus", "add", "alt", "M", "m", "#", "b", "+", "-", "(", ")",
                                           juce::String::fromUTF8 ("\xc2\xb0"), juce::String::fromUTF8 ("\xc3\xb8"), juce::String::fromUTF8 ("\xce\x94"),
                                           "0", "1", "2", "3", "4", "5", "6", "7", "8", "9" };
    while (i < t.length())
    {
        if (t[i] == '/')   // slash bass note
        {
            if (i + 1 >= t.length() || juce::String ("ABCDEFG").indexOfChar (t[i + 1]) < 0) return false;
            i += 2; if (i < t.length() && (t[i] == '#' || t[i] == 'b')) ++i;
            continue;
        }
        bool matched = false;
        for (auto& part : parts) if (t.substring (i).startsWith (part)) { i += part.length(); matched = true; break; }
        if (! matched) return false;
    }
    return true;
}

/** Fallback when the model ignores the JSON format and writes a list like
    "* P1 Sunday Glow: Am9, Dm9, G13, Cmaj9" or "1. Am9 - Dm9 - G13 - Cmaj9". */
inline std::vector<Idea> parseIdeasFromText (juce::String content)
{
    if (content.contains ("</think>")) content = content.fromLastOccurrenceOf ("</think>", false, false);
    std::vector<Idea> out;
    for (auto line : juce::StringArray::fromLines (content.replace ("\\n", "\n")))
    {
        line = line.replace (juce::String::fromUTF8 ("\xe2\x80\xa2"), " ").trim().trimCharactersAtStart ("*-#> \t0123456789.)").trim();
        if (line.isEmpty()) continue;
        juce::String name, chordsPart = line;
        if (line.containsChar (':')) { name = line.upToFirstOccurrenceOf (":", false, false); chordsPart = line.fromFirstOccurrenceOf (":", false, false); }
        juce::StringArray tokens;
        tokens.addTokens (chordsPart.replace (juce::String::fromUTF8 ("\xe2\x86\x92"), " ").replace (juce::String::fromUTF8 ("\xe2\x80\x93"), " ")
                                    .replace (" - ", " ").replace ("|", " ").replace (",", " "), " \t", "");
        tokens.removeEmptyStrings();
        Idea idea;
        int words = 0;
        for (auto& tk : tokens)
        {
            ++words;
            if (! looksLikeChord (tk)) continue;
            const auto sym = tk.trimCharactersAtStart ("*_`\"'([").trimCharactersAtEnd ("*_`\"'.,;:)]!?");
            const auto c = parseChordSymbol (sym);
            if (c.valid() && (int) idea.chords.size() < kMaxSlotsAi) { idea.chords.push_back (c); idea.symbols.add (sym); }
        }
        // a chord line: 3+ chords and mostly chords (skips sentences that happen to contain "A" or "E")
        if (idea.chords.size() < 3 || idea.chords.size() * 10 < (size_t) words * 6) continue;
        name = name.removeCharacters ("*_`\"").trim();
        if (name.length() <= 3) name = "Idea " + juce::String ((int) out.size() + 1);    // "", "P2", "1."
        idea.name = name;
        out.push_back (std::move (idea));
        if (out.size() >= 6) break;
    }
    return out;
}

// ---------------------------------------------------------------- model answers
/** The text the model wrote, from an OpenAI-style /v1/chat/completions response. */
inline juce::String extractContent (const juce::String& responseBody)
{
    const auto v = juce::JSON::parse (responseBody);
    return v["choices"][0]["message"]["content"].toString();
}

/** Pull progressions out of the model's text: a JSON object {"progressions":[{"name","key","chords":[...]}]},
    possibly wrapped in ```json fences or preceded by <think> reasoning. */
inline std::vector<Idea> parseIdeas (juce::String content)
{
    if (content.contains ("</think>")) content = content.fromLastOccurrenceOf ("</think>", false, false);
    const int a = content.indexOfChar ('{'), b = content.lastIndexOfChar ('}');
    if (a < 0 || b <= a) return parseIdeasFromText (content);
    const auto v = juce::JSON::parse (content.substring (a, b + 1));
    std::vector<Idea> out;
    if (auto* arr = v["progressions"].getArray())
        for (auto& p : *arr)
        {
            Idea idea;
            idea.name = p["name"].toString().trim();
            if (auto* cs = p["chords"].getArray())
                for (auto& c : *cs)
                {
                    const auto sym = c.toString().trim();
                    const auto ch = parseChordSymbol (sym);
                    if (ch.valid() && (int) idea.chords.size() < kMaxSlotsAi) { idea.chords.push_back (ch); idea.symbols.add (sym); }
                }
            std::tie (idea.key, idea.scale) = parseKey (p["key"].toString());
            idea.pattern = parsePattern (p["rhythm"].toString());
            if (p["gate"].isDouble() || p["gate"].isInt()) idea.gate = juce::jlimit (10.0f, 100.0f, (float) (double) p["gate"]);
            if (idea.name.isEmpty()) idea.name = "Idea " + juce::String ((int) out.size() + 1);
            if (idea.chords.size() >= 2) out.push_back (std::move (idea));
        }
    if (out.empty()) return parseIdeasFromText (content);
    return out;
}

// ---------------------------------------------------------------- talking to LM Studio
/** "100.73.136.115:1234/v1/" -> "http://100.73.136.115:1234" */
inline juce::String normaliseServer (juce::String s)
{
    s = s.trim();
    while (s.endsWithChar ('/')) s = s.dropLastCharacters (1);
    if (s.endsWithIgnoreCase ("/v1")) s = s.dropLastCharacters (3);
    if (s.isEmpty()) s = defaultServer();
    if (! s.containsIgnoreCase ("://")) s = "http://" + s;
    return s;
}

inline juce::String http (const juce::String& url, const juce::String& postJson, int& status, int timeoutMs)
{
    status = 0;
    std::unique_ptr<juce::InputStream> in;
    if (postJson.isEmpty())
        in = juce::URL (url).createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                                    .withConnectionTimeoutMs (timeoutMs).withStatusCode (&status));
    else
        in = juce::URL (url).withPOSTData (postJson)
                 .createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inPostData)
                                         .withExtraHeaders ("Content-Type: application/json\r\nAuthorization: Bearer lm-studio")
                                         .withConnectionTimeoutMs (timeoutMs).withStatusCode (&status));
    return in != nullptr ? in->readEntireStreamAsString() : juce::String();
}

/** First chat model the server offers (skips embedding models). */
inline juce::String pickModel (const juce::String& server, juce::String& error)
{
    int status = 0;
    const auto body = http (server + "/v1/models", {}, status, 4000);
    if (status == 0 && body.isEmpty()) { error = "Can't reach LM Studio at " + server + ". Is the Model Server running?"; return {}; }
    const auto parsed = juce::JSON::parse (body);     // keep alive while we walk its array
    if (auto* arr = parsed["data"].getArray())
        for (auto& m : *arr)
        {
            const auto id = m["id"].toString();
            if (id.isNotEmpty() && ! id.containsIgnoreCase ("embed")) return id;
        }
    error = "LM Studio is running but has no chat model. Load one (e.g. gemma-4-e4b) and try again.";
    return {};
}

inline juce::String buildRequest (const juce::String& model, const juce::String& idea, int key, int scale, bool structured)
{
    const juce::String system =
        "You are a music producer and harmony expert helping a DJ write chord progressions. "
        "Answer ONLY with JSON in this exact shape: "
        "{\"progressions\":[{\"name\":\"short catchy name\",\"key\":\"A minor\",\"chords\":[\"Am9\",\"Dm9\",\"G13\",\"Cmaj9\"],\"rhythm\":\"Syncopated 3-3-2\",\"gate\":50}]}. "
        "rhythm is how the chords are played, one of: " + patternNames().joinIntoString (", ") + ". "
        "Use Syncopated 3-3-2 or House Offbeats for house stabs and grooves, Sustain for pads and ballads, Arp for flowing ideas. "
        "gate is note length in percent: 35-55 for short stabs, 70-85 for grooves, 90-100 for held pads. "
        "Give 4 different progressions, each 4 to 8 chords. Write chords as standard symbols using only these types: "
        "major (C), m, dim, aug, sus2, sus4, maj7, m7, 7, m7b5, dim7, maj9, m9, 9, add9, m11, 13, 6, m6, 7sus4. No slash chords, no extra text.";
    const juce::String user =
        "The plugin is currently in " + keyNames()[juce::jlimit (0, 11, key)] + " " + scaleNames()[juce::jlimit (0, scaleNames().size() - 1, scale)] + ". "
        "Use that key unless my request asks for something else.\nMy request: " + (idea.trim().isNotEmpty() ? idea.trim() : juce::String ("surprise me"));

    auto msg = [] (const char* role, const juce::String& text)
    {
        auto* o = new juce::DynamicObject(); o->setProperty ("role", role); o->setProperty ("content", text); return juce::var (o);
    };
    juce::Array<juce::var> messages { msg ("system", system), msg ("user", user) };

    auto* req = new juce::DynamicObject();
    req->setProperty ("model", model);
    req->setProperty ("messages", messages);
    req->setProperty ("temperature", 0.85);
    req->setProperty ("max_tokens", 2000);
    req->setProperty ("stream", false);
    if (structured)
        req->setProperty ("response_format", juce::JSON::parse (R"({"type":"json_schema","json_schema":{"name":"chord_ideas","strict":true,"schema":{
            "type":"object","properties":{"progressions":{"type":"array","minItems":1,"maxItems":6,"items":{
              "type":"object","properties":{"name":{"type":"string"},"key":{"type":"string"},
              "chords":{"type":"array","minItems":2,"maxItems":16,"items":{"type":"string"}},
              "rhythm":{"type":"string","enum":)" + juce::JSON::toString (juce::var (patternNames()), true) + R"(},"gate":{"type":"integer","minimum":10,"maximum":100}},
              "required":["name","key","chords","rhythm","gate"]}}},"required":["progressions"]}}})"));
    return juce::JSON::toString (juce::var (req), true);
}

/** Blocking: call from a background thread. */
inline Result askForIdeas (juce::String server, const juce::String& idea, int key, int scale)
{
    Result r;
    server = normaliseServer (server);
    const auto model = pickModel (server, r.error);
    if (model.isEmpty()) return r;

    for (bool structured : { true, false })        // older servers may not support json_schema
    {
        int status = 0;
        const auto body = http (server + "/v1/chat/completions", buildRequest (model, idea, key, scale, structured), status, 180000);
        if (status == 0 && body.isEmpty()) { r.error = "Lost the connection to " + server + " while the AI was answering."; return r; }
        if (status >= 400) { r.error = "LM Studio returned error " + juce::String (status) + "."; continue; }
        r.ideas = parseIdeas (extractContent (body));
        if (! r.ideas.empty())
        {
            // what the user typed wins over the model's rhythm choice ("syncopated stabs" -> 3-3-2, short gate)
            const auto [askedPattern, askedGate] = rhythmFromRequest (idea);
            for (auto& i : r.ideas)
            {
                if (askedPattern >= 0) i.pattern = askedPattern;
                if (askedGate >= 0) i.gate = askedGate;
            }
            r.error.clear(); return r;
        }
        r.error = "The AI answered, but not with chords I could read. Try again or reword your idea.";
    }
    return r;
}
} // namespace vch::ai
