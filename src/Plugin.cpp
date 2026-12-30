// AU-Huelle um PluginEngine (JUCE).
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include "PluginEngine.h"
#include "NativeView.h"
#include <atomic>
#include <cstring>
#include <mutex>

namespace {

// Eine FLEX-Instanz samt Fenster. Sie wird nie zerstoert (FLEX stuerzt beim Abbau ab, wenn sein
// Fenster offen war), sondern fuer das naechste Plugin wiederverwendet.
struct Runner : private juce::Timer
{
    struct User { virtual ~User() = default; virtual void tick() = 0; };
    std::recursive_mutex userLock;
    User* user = nullptr; // die Plugin-Instanz, die diese Engine gerade nutzt
    std::shared_ptr<PluginEngine> engine = std::make_shared<PluginEngine>();
    void* container = nullptr; // NSView, in dem FLEX zeichnet
    bool windowOpened = false;
    std::mutex lock;
    std::vector<uint8_t> pending; // Zustand, der auf den Start wartet

    void begin()
    {
        engine->start();
        applyPending();
        startTimer (33);
    }
    void applyPending()
    {
        std::vector<uint8_t> data;
        { std::lock_guard<std::mutex> g (lock); if (! engine->ready()) return; data.swap (pending); }
        engine->loadState (data);
    }
    // Ohne Plugin-Instanz ruht der Timer, sonst stuerzt er beim Beenden des Prozesses ab
    void resume() { startTimer (33); }
    void pause() { std::lock_guard<std::recursive_mutex> g (userLock); if (user == nullptr) stopTimer(); }
    void timerCallback() override
    {
        engine->idle();
        std::lock_guard<std::recursive_mutex> g (userLock);
        if (user != nullptr) user->tick();
    }
};

struct Pool
{
    std::mutex lock;
    std::vector<Runner*> free;
    // Haelt JUCE (Timer, Message-Thread) am Leben, auch wenn kein Plugin mehr geladen ist
    juce::ScopedJuceInitialiser_GUI* keepAlive = nullptr;
};
// Absichtlich nie freigegeben
Pool& pool() { static Pool* p = new Pool(); return *p; }

class Editor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    Editor (juce::AudioProcessor& p, Runner& r) : AudioProcessorEditor (p), runner (r)
    {
       #if JUCE_MAC
        if (runner.container == nullptr) runner.container = nvCreate();
        host.setView (runner.container);
        addAndMakeVisible (host);
       #endif
        setSize (420, 120);
        startTimer (100);
    }
    ~Editor() override
    {
        stopTimer();
       #if JUCE_MAC
        host.setView (nullptr); // FLEX bleibt im Behaelter und wird beim naechsten Oeffnen wieder gezeigt
       #endif
    }
    void resized() override
    {
       #if JUCE_MAC
        host.setBounds (getLocalBounds());
       #endif
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff202428));
        g.setColour (juce::Colours::white);
        g.setFont (15.0f);
        const auto text = runner.engine->ready() ? juce::String (FPW_NAME " is running, loading its window ...")
                                                 : juce::String (runner.engine->status());
        g.drawFittedText (text, getLocalBounds().reduced (12), juce::Justification::centred, 5);
    }
private:
    void timerCallback() override
    {
       #if JUCE_MAC
        if (! runner.engine->ready() || ! isShowing()) { repaint(); return; }
        if (! runner.windowOpened) { runner.windowOpened = true; nvPrepare(); runner.engine->openEditor (runner.container); }
        int w = 0, h = 0;
        if (nvAdopt (runner.container, runner.engine->editorHandle(), w, h) && w > 50 && h > 50
            && (w != getWidth() || h != getHeight()))
            setSize (w, h);
       #else
        repaint();
       #endif
    }
    Runner& runner;
   #if JUCE_MAC
    juce::NSViewComponent host;
   #endif
};

// Ein Regler des FL-Plugins als automatisierbarer AU-Parameter
class FlParam : public juce::AudioProcessorParameterWithID
{
public:
    FlParam (std::shared_ptr<PluginEngine> e, int i, const juce::String& title, float initial)
        : AudioProcessorParameterWithID (juce::ParameterID { "p" + juce::String (i), 1 }, title),
          title (title), index (i), engine (std::move (e)), value (initial), initialValue (initial) {}
    // Namen koennen sich mit dem Preset aendern
    juce::String getName (int length) const override
    { const juce::ScopedLock g (titleLock); return title.substring (0, length); }
    bool rename (const juce::String& name)
    {
        const juce::ScopedLock g (titleLock);
        if (name == title) return false;
        title = name;
        return true;
    }
    float getValue() const override { return value.load(); }
    void setValue (float v) override { value = v; dirty = true; }
    float getDefaultValue() const override { return initialValue; }
    juce::String getText (float v, int length) const override
    {
        // Das Plugin darf nur im Message-Thread und mit bereits geoeffnetem Fenster nach dem Text gefragt werden
        // (Sakura stuerzt sonst ab), alle anderen bekommen den zuletzt gelesenen Text
        juce::String text;
        const juce::ScopedLock g (titleLock);
        if (std::abs (v - textValue) < 1.0e-6f) text = lastText;
        if (text.isEmpty()) text = juce::String (v * 100.0f, 1) + " %";
        return length > 0 ? text.substring (0, length) : text;
    }
    float getValueForText (const juce::String& text) const override { return juce::jlimit (0.0f, 1.0f, text.getFloatValue() / 100.0f); }
    // Nur im Message-Thread
    void refreshText()
    {
        const float v = value.load();
        if (v == textValue || dirty.load() || ! engine->editorOpened()) return;
        const auto text = juce::String::fromUTF8 (engine->paramText (index).c_str());
        const juce::ScopedLock g (titleLock);
        lastText = text;
        textValue = v;
    }
    // Wert vom Host an das Plugin weitergeben
    void flush() { if (dirty.exchange (false)) engine->setParam (index, value.load()); }
    // Wert aus dem Plugin uebernehmen und dem Host melden
    void pull()
    {
        const float v = engine->paramValue (index);
        dirty = false;
        if (v < 0.0f || std::abs (v - value.load()) < 1.0e-6f) return;
        setValueNotifyingHost (v);
        dirty = false;
    }
private:
    juce::CriticalSection titleLock;
    juce::String title, lastText;
    std::atomic<float> textValue { -1.0f };
public:
    const int index;
    int touched = 0; // Takte bis zum Ende der Geste
private:
    std::shared_ptr<PluginEngine> engine;
    std::atomic<float> value;
    std::atomic<bool> dirty { false };
    const float initialValue;
};

class Processor : public juce::AudioProcessor, private Runner::User
{
public:
    static BusesProperties buses()
    {
        auto b = BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true);
        if (FPW_EFFECT) b = b.withInput ("Input", juce::AudioChannelSet::stereo(), true);
        return FPW_SIDECHAIN ? b.withInput ("Sidechain", juce::AudioChannelSet::stereo(), true) : b;
    }
    Processor() : AudioProcessor (buses())
    {
        addParameter (gain = new juce::AudioParameterFloat (juce::ParameterID { "gain", 1 }, "Output (dB)",
                                                            juce::NormalisableRange<float> (-24.0f, 6.0f, 0.1f),
                                                            FPW_EFFECT ? 0.0f : -6.0f));
        // Hat presets.py die Presets samt Unterordnern als .aupreset angelegt, waere die flache Liste doppelt
        if (! juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                  .getChildFile ("Library/Audio/Presets/" JucePlugin_Manufacturer "/" JucePlugin_Name "/.fl-presets").existsAsFile())
            presetFiles = PluginEngine::presets();
        bool reused = false;
        {
            std::lock_guard<std::mutex> g (pool().lock);
            if (pool().keepAlive == nullptr) pool().keepAlive = new juce::ScopedJuceInitialiser_GUI();
            if (! pool().free.empty()) { runner = pool().free.back(); pool().free.pop_back(); reused = true; }
        }
        if (runner == nullptr) runner = new Runner();
        engine = runner->engine;
        auto done = std::make_shared<juce::WaitableEvent>();
        onMessageThread ([r = runner, reused, done] {
            if (! reused) r->begin();
            else
            {
                PluginEngine::log ("Instanz wiederverwendet");
                r->resume();
                r->engine->forgetSidechain();
                r->engine->loadDefault();
                r->applyPending();
            }
            done->signal();
        });
        // Die Regler muessen beim Erzeugen bekannt sein
        if (! done->wait (15000.0)) PluginEngine::log ("Start dauert zu lange, Regler ohne Namen");
        const auto names = paramNames();
        for (int i = 0; i < engine->paramCount(); ++i)
        {
            const float v = engine->paramValue (i);
            auto* param = new FlParam (engine, i, names[i], v < 0.0f ? 0.0f : v);
            params.push_back (param);
            addParameter (param);
        }
        generation = engine->stateGeneration();
        namesSeen = engine->namesGeneration();
        std::lock_guard<std::recursive_mutex> g (runner->userLock);
        runner->user = this;
    }
    ~Processor() override
    {
        { std::lock_guard<std::recursive_mutex> g (runner->userLock); runner->user = nullptr; }
        onMessageThread ([r = runner] { r->pause(); });
        engine->allNotesOff();
        { std::lock_guard<std::mutex> g (runner->lock); runner->pending.clear(); }
        std::lock_guard<std::mutex> g (pool().lock);
        pool().free.push_back (runner);
    }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return ! FPW_EFFECT; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 10.0; }
    // Die Presets von FL Studio erscheinen in Logic als Werks-Presets
    int getNumPrograms() override { return 1 + (int) presetFiles.size(); }
    int getCurrentProgram() override { return program; }
    void setCurrentProgram (int i) override
    {
        if (i == program || i < 0 || i >= getNumPrograms()) return;
        program = i;
        const std::string file = i > 0 ? presetFiles[(size_t) (i - 1)] : std::string();
        onMessageThread ([r = runner, file] { if (file.empty()) r->engine->loadDefault(); else r->engine->loadPreset (file); });
    }
    const juce::String getProgramName (int i) override
    {
        if (i <= 0 || i >= getNumPrograms()) return "Default";
        return juce::File (juce::String::fromUTF8 (presetFiles[(size_t) (i - 1)].c_str())).getFileNameWithoutExtension();
    }
    void changeProgramName (int, const juce::String&) override {}
    // Format: "FPW1" oder mit angeschlossener Sidechain "FPW2", Ausgang (float), Zustand des Plugins
    void getStateInformation (juce::MemoryBlock& out) override
    {
        for (auto* param : params) param->flush();
        std::vector<uint8_t> data;
        { std::lock_guard<std::mutex> g (runner->lock); data = runner->pending; }
        if (data.empty()) data = engine->saveState();
        const float db = gain->get();
        out.reset();
        out.append (sideSeen ? "FPW2" : "FPW1", 4);
        out.append (&db, sizeof db);
        out.append (data.data(), data.size());
    }
    void setStateInformation (const void* source, int size) override
    {
        const auto* bytes = static_cast<const uint8_t*> (source);
        if (size > 4 && std::memcmp (bytes, "FPWP", 4) == 0) // Verweis auf eine Preset-Datei, siehe setup.pl
        {
            const auto file = PluginEngine::presetPath (std::string (bytes + 4, bytes + size));
            if (file.empty()) { PluginEngine::log ("Preset-Datei nicht gefunden: " + std::string (bytes + 4, bytes + size)); return; }
            for (auto* param : params) param->flush();
            onMessageThread ([r = runner, file] { r->engine->loadPreset (file); });
            return;
        }
        const bool side = size >= 8 && std::memcmp (bytes, "FPW2", 4) == 0;
        if (size < 8 || (! side && std::memcmp (bytes, "FPW1", 4) != 0)) return;
        if (side) sideSeen = true; // Quelle gilt sofort, nicht erst beim ersten Ton
        float db = 0;
        std::memcpy (&db, bytes + 4, sizeof db);
        *gain = db;
        { std::lock_guard<std::mutex> g (runner->lock); runner->pending.assign (bytes + 8, bytes + size); }
        onMessageThread ([r = runner] {
            r->applyPending();
            std::lock_guard<std::recursive_mutex> g (r->userLock);
            if (r->user != nullptr) r->user->tick();
        });
    }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override { return new Editor (*this, *runner); }
    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto out = l.getMainOutputChannelSet(), in = l.getMainInputChannelSet();
        if (! FPW_EFFECT) return out == juce::AudioChannelSet::stereo();
        for (int i = 1; i < l.inputBuses.size(); ++i) // Sidechain: aus, mono oder stereo
            if (l.inputBuses.getReference (i).size() > 2) return false;
        const auto mono = juce::AudioChannelSet::mono(), stereo = juce::AudioChannelSet::stereo();
        return (in == mono && (out == mono || out == stereo)) || (in == stereo && out == stereo);
    }

    void prepareToPlay (double rate, int block) override
    {
        engine->prepare (rate, block);
        spare.setSize (1, juce::jmax (1, block));
        side.setSize (2, juce::jmax (1, block));
        setLatencySamples (engine->latency());
        lastGain = juce::Decibels::decibelsToGain (gain->get());
    }
    void releaseResources() override { engine->allNotesOff(); }
    void reset() override { engine->allNotesOff(); }

    void processBlock (juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) override
    {
        juce::ScopedNoDenormals noDenormals;
        const int total = audio.getNumSamples();
        const int channels = getMainBusNumOutputChannels(); // danach kann noch die Sidechain kommen
        if (channels < 1 || (channels < 2 && total > spare.getNumSamples())) return;
        if (auto* head = getPlayHead())
            if (auto pos = head->getPosition())
                engine->setTransport (pos->getBpm().orFallback (120.0), pos->getPpqPosition().orFallback (0.0), pos->getIsPlaying());

        // Sidechain zuerst sichern, ihr Kanal kann mit dem rechten Ausgang zusammenfallen.
        // Logic sagt nicht, ob eine Quelle gewaehlt ist: Als angeschlossen gilt sie, sobald einmal Ton kam.
        const float* sideLeft = nullptr, *sideRight = nullptr;
        if (FPW_SIDECHAIN && getBusCount (true) > 1 && total <= side.getNumSamples())
        {
            const auto in = getBusBuffer (audio, true, 1);
            if (in.getNumChannels() > 0)
            {
                if (! sideSeen && in.getMagnitude (0, total) > 0.0f) sideSeen = true;
                if (sideSeen)
                {
                    for (int c = 0; c < 2; ++c) side.copyFrom (c, 0, in, juce::jmin (c, in.getNumChannels() - 1), 0, total);
                    sideLeft = side.getReadPointer (0);
                    sideRight = side.getReadPointer (1);
                }
            }
        }

        // Mono: zweiter Kanal als Kopie; mono rein, stereo raus: links nach rechts kopieren
        float* left = audio.getWritePointer (0);
        float* right = channels > 1 ? audio.getWritePointer (1) : spare.getWritePointer (0);
        if (FPW_EFFECT && getMainBusNumInputChannels() < 2) juce::FloatVectorOperations::copy (right, left, total);

        for (auto* param : params) param->flush();
        int at = 0;
        auto renderUpTo = [&] (int end) {
            if (end > at) engine->process (left + at, right + at, end - at, sideLeft != nullptr ? sideLeft + at : nullptr, sideRight != nullptr ? sideRight + at : nullptr);
            at = juce::jmax (at, end);
        };
        for (const auto meta : midi)
        {
            renderUpTo (juce::jlimit (0, total, meta.samplePosition));
            const auto m = meta.getMessage();
            if (m.isNoteOn())            engine->noteOn (m.getNoteNumber(), m.getFloatVelocity());
            else if (m.isNoteOff())      engine->noteOff (m.getNoteNumber());
            else if (m.isSustainPedalOn())  engine->sustain (true);
            else if (m.isSustainPedalOff()) engine->sustain (false);
            else if (m.isPitchWheel())   engine->pitchBend ((float) (m.getPitchWheelValue() - 8192) / 8192.0f * 200.0f);
            else if (m.isAllNotesOff() || m.isAllSoundOff()) engine->allNotesOff();
        }
        renderUpTo (total);
        const float target = juce::Decibels::decibelsToGain (gain->get());
        audio.applyGainRamp (0, total, lastGain, target);
        lastGain = target;
        if (engine->latency() != getLatencySamples()) setLatencySamples (engine->latency());
    }

private:
    juce::StringArray paramNames() const
    {
        juce::StringArray names;
        for (int i = 0; i < engine->paramCount(); ++i) names.add (juce::String::fromUTF8 (engine->paramName (i).c_str()));
        // FLEX nennt seine acht Makros erst mit einem Preset: Regler 11 bis 18
        const bool flex = juce::String (FPW_NAME) == "FLEX";
        bool macros = flex;
        for (int i = 10; flex && i < 18; ++i) macros = macros && names[i].isEmpty();
        macros = macros && names[9].isNotEmpty();
        for (int i = 0; i < names.size(); ++i)
            if (names[i].isEmpty())
                names.set (i, macros && i >= 10 && i < 18 ? "Macro " + juce::String (i - 9) : "Regler " + juce::String (i + 1));
        return names;
    }
    void updateNames()
    {
        namesSeen = engine->namesGeneration();
        const auto names = paramNames();
        bool changed = false;
        for (auto* param : params) changed = param->rename (param->index < names.size() ? names[param->index] : param->getName (1024)) || changed;
        if (changed) updateHostDisplay (ChangeDetails().withParameterInfoChanged (true));
    }
    // Message-Thread, etwa 30-mal je Sekunde
    void tick() override
    {
        if (! engine->ready()) return;
        if (FPW_SIDECHAIN && sideSeen) engine->connectSidechain();
        if (engine->stateGeneration() != generation)
        {
            generation = engine->stateGeneration();
            for (auto* param : params) param->pull();
            updateNames();
            return;
        }
        if (engine->namesGeneration() != namesSeen) updateNames();
        for (auto* param : params)
        {
            param->flush();
            if (engine->takeChanged (param->index))
            {
                if (param->touched == 0) param->beginChangeGesture();
                param->touched = 12;
                param->pull();
            }
            else if (param->touched > 0 && --param->touched == 0) param->endChangeGesture();
            param->refreshText();
        }
    }
    std::vector<FlParam*> params;
    int generation = 0, namesSeen = 0;
    template <class F> static void onMessageThread (F f)
    {
        if (juce::MessageManager::getInstance()->isThisTheMessageThread()) f();
        else juce::MessageManager::callAsync (std::move (f));
    }
    Runner* runner = nullptr;
    std::shared_ptr<PluginEngine> engine;
    juce::AudioParameterFloat* gain = nullptr;
    float lastGain = 0.5f;
    juce::AudioBuffer<float> spare, side;
    std::atomic<bool> sideSeen { false };
    std::vector<std::string> presetFiles;
    int program = 0;
};

} // namespace

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
