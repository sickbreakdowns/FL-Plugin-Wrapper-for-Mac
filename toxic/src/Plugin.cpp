// Toxic Biohazard als eigenes Plugin: laedt im Hintergrund das FL-Studio-AU von Image-Line.
// Toxic laeuft vollstaendig in FL Studio, FL prueft die Lizenz selbst. Hier wird nichts vorgetaeuscht oder veraendert.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <juce_audio_utils/juce_audio_utils.h>
#include "FlWindows.h"

void bridgeLog (const std::string& text)
{
    const auto file = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Logs/FL Plugin Wrapper Toxic.log");
    file.getParentDirectory().createDirectory();
    if (file.getSize() > 1000000) file.deleteFile();
    file.appendText (juce::Time::getCurrentTime().toString (true, true, true, true) + "  " + juce::String::fromUTF8 (text.c_str()) + "\n");
}

#if ! JUCE_MAC
FlState testState; // nur fuer Tests
int testOpens = 0;
std::vector<const void*> flEngines() { return {}; }
void flAttach (void*, const void*) {}
void flDetach (void*) {}
void* flCreateContainer() { return nullptr; }
void flShowIn (void*, void*) {}
FlState flPoll (void*) { return testState; }
bool flOpen (void*) { ++testOpens; return true; }
void flHideBridge (void*) {}
int testParams = 0; std::vector<int> testRaw; // nur fuer Tests
int flParamCount (void*, bool) { return testParams; }
std::string flParamName (void*, int i, bool value) { return value ? "Wert " + std::to_string (testRaw[(size_t) i]) : "Regler " + std::to_string (i); }
int flParamRaw (void*, int i) { return testRaw[(size_t) i]; }
void flParamSet (void*, int i, int raw) { testRaw[(size_t) i] = raw; }
void flDescribeAll (void*) {}
std::string flCombine (const std::string&, const std::string&) { return {}; }
#endif

#if FPW_TOXIC_TEST
std::unique_ptr<juce::AudioPluginInstance> makeTestInstance();
#endif

namespace
{
// Startzustand: leeres FL-Projekt, in dem nur Toxic liegt. Legt startzustand.py beim Installieren an.
juce::MemoryBlock loadTemplate()
{
    juce::MemoryBlock data;
    juce::File::getSpecialLocation (juce::File::userHomeDirectory)
        .getChildFile ("Library/Application Support/FL Plugin Wrapper/Start.aupreset").loadFileAsData (data);
    return data;
}

std::unique_ptr<juce::AudioPluginInstance> createFl (juce::String& error)
{
   #if FPW_TOXIC_TEST
    return makeTestInstance();
   #elif JUCE_MAC
    // Die Plugin-Pruefung von Logic soll nicht jedes Mal ganz FL starten
    if (juce::File::getSpecialLocation (juce::File::hostApplicationPath).getFileName().containsIgnoreCase ("auval"))
    { error = "Pruefung ohne FL Studio"; return {}; }
    juce::AudioUnitPluginFormat format;
    juce::OwnedArray<juce::PluginDescription> found;
    juce::PluginDescription description;
    description.pluginFormatName = format.getName();
    description.fileOrIdentifier = "AudioUnit:Synths/aumu,BNDL,FLAU";
    return format.createInstanceFromDescription (description, 44100.0, 512, error);
   #else
    error = "Nur auf dem Mac";
    return {};
   #endif
}
}

// Ein Regler von Toxic fuer die Automation in Logic. Alles ausser setValue/getValue nur im Haupt-Thread.
class ToxicParam : public juce::AudioProcessorParameterWithID
{
public:
    ToxicParam (int i, const juce::String& name)
        : AudioProcessorParameterWithID (juce::ParameterID { "t" + juce::String (i), 1 }, name), title (name), index (i) {}
    juce::String getName (int length) const override { const juce::ScopedLock g (lock); return title.substring (0, length); }
    float getValue() const override { return value.load(); }
    void setValue (float v) override { value = v; dirty = true; }
    float getDefaultValue() const override { return 0.0f; }
    juce::String getText (float v, int length) const override
    {
        juce::String t;
        { const juce::ScopedLock g (lock); if (std::abs (v - textValue) < 1.0e-6f) t = text; }
        if (t.isEmpty()) t = juce::String (v * 100.0f, 1) + " %";
        return length > 0 ? t.substring (0, length) : t;
    }
    float getValueForText (const juce::String& t) const override { return juce::jlimit (0.0f, 1.0f, t.getFloatValue() / 100.0f); }
    bool rename (const juce::String& name) { const juce::ScopedLock g (lock); if (name.isEmpty() || name == title) return false; title = name; return true; }
    void setText (const juce::String& t, float v) { const juce::ScopedLock g (lock); text = t; textValue = v; }

    std::atomic<float> value { 0.0f };
    std::atomic<bool> dirty { false };
    int raw = std::numeric_limits<int>::min(); // zuletzt in Toxic gesehen
    int touched = 0;
private:
    juce::CriticalSection lock;
    juce::String title, text;
    float textValue = -1.0f;
public:
    const int index;
};

class Processor : public juce::AudioProcessor, private juce::Timer
{
public:
    Processor() : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true))
    {
        // Die Namen stehen erst fest, wenn Toxic laeuft. Vom letzten Mal sind sie gemerkt.
        juce::StringArray names;
        namesFile().readLines (names);
        for (int i = 0; i < kParams; ++i)
        {
            const auto known = i < names.size() ? names[i].trim() : juce::String();
            auto* p = new ToxicParam (i, known.isNotEmpty() ? known : "Toxic " + juce::String (i + 1));
            params.add (p);
            addParameter (p);
        }
        onMain ([this]
        {
            // Jede Instanz bekommt ihren eigenen FL-Kern. Der neu dazugekommene gehoert zu uns.
            const auto before = flEngines();
            fl = createFl (error);
            const void* engine = nullptr;
            for (auto* e : flEngines())
                if (std::find (before.begin(), before.end(), e) == before.end()) engine = e;
            if (fl != nullptr && engine == nullptr) bridgeLog ("Kern von FL Studio nicht erkannt");
            flAttach (this, engine);
        });
        if (fl == nullptr) { bridgeLog ("FL-Plugin nicht geladen: " + error.toStdString()); return; }
        bridgeLog ("FL-Plugin geladen, Kanaele " + std::to_string (fl->getTotalNumInputChannels()) + "/" + std::to_string (fl->getTotalNumOutputChannels()));
        start = loadTemplate();
        if (start.isEmpty()) bridgeLog ("Startzustand fehlt");
        startTimer (33);
    }
    ~Processor() override
    {
        stopTimer();
        onMain ([this] { flDetach (this); });
        fl = nullptr;
    }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 10.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    bool isBusesLayoutSupported (const BusesLayout& layout) const override
    { return layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo(); }

    void prepareToPlay (double rate, int block) override
    {
        if (fl == nullptr) return;
        fl->setRateAndBufferSizeDetails (rate, block);
        fl->prepareToPlay (rate, block);
        buffer.setSize (juce::jmax (2, fl->getTotalNumInputChannels(), fl->getTotalNumOutputChannels()), block);
        setLatencySamples (fl->getLatencySamples());
        ready = true;
    }
    void releaseResources() override
    {
        ready = false;
        if (fl != nullptr) fl->releaseResources();
    }
    void reset() override { if (fl != nullptr) fl->reset(); }

    void processBlock (juce::AudioBuffer<float>& out, juce::MidiBuffer& midi) override
    {
        juce::ScopedNoDenormals noDenormals;
        const int samples = out.getNumSamples();
        if (! ready || fl == nullptr || samples > buffer.getNumSamples()) { out.clear(); midi.clear(); return; }
        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), samples);
        view.clear();
        fl->setPlayHead (getPlayHead());
        fl->setNonRealtime (isNonRealtime());
        fl->processBlock (view, midi);
        for (int c = 0; c < out.getNumChannels(); ++c) out.copyFrom (c, 0, view, juce::jmin (c, 1), 0, samples);
        midi.clear();
    }

    // Format: "FPWT", danach unveraendert der Zustand, den FL Studio liefert
    void getStateInformation (juce::MemoryBlock& out) override
    {
        juce::MemoryBlock inner;
        {
            const juce::ScopedLock lock (stateLock);
            if (fl == nullptr) inner = kept;            // FL fehlt: gespeicherten Sound nicht verlieren
            else if (! stateSet) inner = start;         // Vorlage ist noch nicht geladen
            // FL laedt Projekte erst kurz nach dem Aufruf. Bis dahin wuerde es noch das alte liefern.
            else if (loadedAt != 0 && juce::Time::getMillisecondCounter() - loadedAt < 3000) inner = kept;
        }
        if (fl != nullptr && inner.isEmpty()) fl->getStateInformation (inner);
        out.replaceAll ("FPWT", 4);
        out.append (inner.getData(), inner.getSize());
    }
    void setStateInformation (const void* data, int size) override
    {
        if (size <= 4 || std::memcmp (data, "FPWT", 4) != 0) return;
        {
            const juce::ScopedLock lock (stateLock);
            stateSet = true;
            kept.replaceAll (juce::addBytesToPointer (data, 4), (size_t) size - 4);
        }
        apply (kept);
    }

    std::unique_ptr<juce::AudioPluginInstance> fl;
    juce::String error;
    FlState windows;
    std::atomic<juce::uint32> loadedAt { 0 }; // Zeitpunkt, zu dem ein Zustand geladen war

    // Startprojekt laden. Bevorzugt mit dem Kopf, den das laufende FL selbst liefert.
    void loadStart (bool combined)
    {
        juce::MemoryBlock data = start;
        if (combined && fl != nullptr)
        {
            juce::MemoryBlock current;
            fl->getStateInformation (current);
            const auto mixed = flCombine (std::string ((const char*) current.getData(), current.getSize()),
                                          std::string ((const char*) start.getData(), start.getSize()));
            if (! mixed.empty()) data.replaceAll (mixed.data(), mixed.size());
            else bridgeLog ("Nehme den Startzustand unveraendert");
        }
        apply (data);
    }
    bool checkToxic()
    {
        if (fl == nullptr) return false;
        juce::MemoryBlock now;
        fl->getStateInformation (now);
        const char wanted[] = "T\0o\0x\0i\0c\0 \0B\0i\0o";
        const auto* begin = (const char*) now.getData();
        const bool there = std::search (begin, begin + now.getSize(), wanted, wanted + sizeof (wanted) - 1) != begin + now.getSize();
        bridgeLog (std::string ("Toxic im FL-Projekt: ") + (there ? "ja" : "nein") + ", " + std::to_string (now.getSize()) + " Byte");
        return there;
    }

private:
    static void onMain (std::function<void()> f)
    {
        if (juce::MessageManager::getInstance()->isThisTheMessageThread()) f();
        else juce::MessageManager::getInstance()->callSync (std::move (f));
    }
    void apply (const juce::MemoryBlock& data)
    {
        if (fl == nullptr) return;
        const bool main = juce::MessageManager::getInstance()->isThisTheMessageThread();
        bridgeLog ("Lade Zustand, " + std::to_string (data.getSize()) + " Byte" + (main ? "" : ", nicht im Haupt-Thread"));
        { const juce::ScopedLock lock (stateLock); if (&data != &kept) kept = data; }
        fl->setStateInformation (data.getData(), (int) data.getSize());
        loadedAt = juce::Time::getMillisecondCounter();
        searches = 0;
    }
    void timerCallback() override
    {
        // Setzt der Host gleich nach dem Erzeugen einen Zustand, waere die Vorlage doppelte Arbeit
        if (! stateSet && ++ticks >= 4)
        {
            { const juce::ScopedLock lock (stateLock); if (stateSet) return; stateSet = true; }
            if (! start.isEmpty()) loadStart (true);
        }
        ++count;
        if (! windows.found || count % 8 == 0) windows = flPoll (this); // solange FL noch Fenster oeffnet, schnell verstecken
        syncParams();
    }

    static juce::File namesFile()
    { return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Application Support/FL Plugin Wrapper/Regler.txt"); }

    void syncParams()
    {
        if (loadedAt == 0) return;
        const auto age = juce::Time::getMillisecondCounter() - loadedAt;
        if (age < 1500) { known = 0; return; } // FL raeumt beim Laden das alte Toxic weg, erst danach suchen
        const int found = juce::jmin (kParams, flParamCount (this, known > 0 || (searches < 40 && count % 15 == 0 && ++searches > 0)));
        if (found == 0) { known = 0; return; }
        const bool fresh = known == 0;
        known = found;
        if (fresh)
        {
            searches = 0;
            // Zahlenformat erkennen: ganze Zahlen bis 256 oder Kommazahlen
            floats = false;
            for (int i = 0; i < found; ++i) floats = floats || flParamRaw (this, i) > 256;
            juce::StringArray names;
            bool renamed = false;
            for (int i = 0; i < found; ++i)
            {
                names.add (juce::String::fromUTF8 (flParamName (this, i, false).c_str()).trim());
                renamed = params[i]->rename (names[i]) || renamed;
            }
            if (renamed)
            {
                namesFile().getParentDirectory().createDirectory();
                namesFile().replaceWithText (names.joinIntoString ("\n"));
                updateHostDisplay (ChangeDetails().withParameterInfoChanged (true));
            }
            bridgeLog ("Regler bereit, " + std::string (floats ? "Kommazahlen" : "ganze Zahlen") + ", erster: " + names[0].toStdString());
        }

        int changes = 0;
        for (int i = 0; i < found; ++i)
        {
            auto& p = *params[i];
            if (! fresh && p.dirty.exchange (false))
            {
                const float v = juce::jlimit (0.0f, 1.0f, p.value.load());
                int raw = juce::roundToInt (v * 256.0f);
                if (floats) std::memcpy (&raw, &v, 4);
                flParamSet (this, i, raw);
                p.raw = flParamRaw (this, i); // eigene Aenderung nicht als Drehen am Regler melden
                p.setText (juce::String::fromUTF8 (flParamName (this, i, true).c_str()).trim(), p.value.load());
            }
        }
        if (! fresh && count % 2 != 0) return;
        for (int i = 0; i < found; ++i)
        {
            const int raw = flParamRaw (this, i);
            now[(size_t) i] = raw;
            if (raw != params[i]->raw) ++changes;
        }
        // Ein Regler (oder wenige, verbundene) bewegt: als Geste melden. Viele auf einmal: Preset geladen.
        const bool gesture = ! fresh && changes <= 4;
        for (int i = 0; i < found; ++i)
        {
            auto& p = *params[i];
            if (now[(size_t) i] != p.raw)
            {
                p.raw = now[(size_t) i];
                float v = (float) p.raw / 256.0f;
                if (floats) std::memcpy (&v, &p.raw, 4);
                if (! std::isfinite (v)) continue;
                v = juce::jlimit (0.0f, 1.0f, v);
                if (gesture) { if (p.touched == 0) p.beginChangeGesture(); p.touched = 8; }
                p.setText (juce::String::fromUTF8 (flParamName (this, i, true).c_str()).trim(), v);
                p.setValueNotifyingHost (v);
                p.dirty = false;
            }
            else if (p.touched > 0 && --p.touched == 0) p.endChangeGesture();
        }
    }

    juce::AudioBuffer<float> buffer;
    juce::MemoryBlock start, kept;
    juce::CriticalSection stateLock;
    std::atomic<bool> ready { false }, stateSet { false };
    int ticks = 0, count = 0;
    static constexpr int kParams = 294;
    juce::Array<ToxicParam*> params; // gehoeren dem AudioProcessor
    std::array<int, kParams> now {};
    int known = 0, searches = 0;
    bool floats = false;
};

class Editor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit Editor (Processor& p) : AudioProcessorEditor (p), processor (p)
    {
       #if JUCE_MAC
        view.setView (flCreateContainer());
        flShowIn (&processor, view.getView());
        addAndMakeVisible (view);
       #endif
        setSize (lastWidth(), lastHeight());
        opened = juce::Time::getMillisecondCounter();
        refresh();
        startTimer (50);
    }
    ~Editor() override
    {
        stopTimer();
        flShowIn (&processor, nullptr);
        bridge = nullptr;
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff17191b));
        if (processor.windows.embedded) return;
        g.setColour (juce::Colours::white.withAlpha (0.7f));
        g.setFont (juce::FontOptions (16.0f));
        g.drawFittedText (message, getLocalBounds().reduced (40), juce::Justification::centred, 4);
    }
    void resized() override
    {
       #if JUCE_MAC
        view.setBounds (getLocalBounds());
       #endif
    }

private:
    static int& lastWidth() { static int w = 910; return w; }
    static int& lastHeight() { static int h = 594; return h; }
    void timerCallback() override { refresh(); }
    void refresh()
    {
        const auto w = processor.windows = flPoll (&processor);
       #if JUCE_MAC
        if (bridge != nullptr)
            if (auto* peer = getPeer()) flHideBridge (peer->getNativeHandle());
       #endif
        const auto now = juce::Time::getMillisecondCounter();
        juce::String text ("Toxic Biohazard");
        if (processor.fl == nullptr) text = "FL Studio konnte nicht geladen werden: " + processor.error;
        else if (w.embedded)
        {
            bridge = nullptr; // laege sonst ueber Toxic und wuerde Klicks schlucken
            if (w.width > 100 && w.height > 100 && (w.width != getWidth() || w.height != getHeight()))
            {
                lastWidth() = w.width; lastHeight() = w.height;
                setSize (w.width, w.height);
            }
        }
        else if (processor.loadedAt != 0)
        {
            // Normalerweise oeffnet FL Toxic beim Laden von selbst. Sonst FL im Hintergrund anstossen.
            const auto since = now - juce::jmax (opened, processor.loadedAt.load(), openedFl);
            if (tries < 3 && since > (tries == 0 ? 4000u : 6000u))
            {
                // Das Fenster von Image-Lines Plugin wird nur gebraucht, um FL notfalls anzustossen
                if (bridge == nullptr)
                {
                    bridge.reset (processor.fl->createEditorIfNeeded());
                    if (bridge != nullptr) { addAndMakeVisible (*bridge); bridge->setTopLeftPosition (0, 0); }
                }
                if (tries > 0)
                {
                    bridgeLog ("Toxic fehlt noch, Versuch " + std::to_string (tries + 1));
                    flDescribeAll (&processor);
                    if (! processor.checkToxic()) processor.loadStart (tries == 2);
                }
                ++tries;
                openedFl = juce::Time::getMillisecondCounter();
                if (! flPoll (&processor).mainVisible)
                {
                   #if JUCE_MAC
                    if (auto* peer = getPeer()) flOpen (peer->getNativeHandle());
                   #else
                    flOpen (nullptr);
                   #endif
                }
            }
            else if (tries >= 3 && since > 6000)
            {
                if (! told) { told = true; flDescribeAll (&processor); }
                text = juce::String::fromUTF8 ("Toxic Biohazard ließ sich nicht öffnen.\nDetails stehen in ~/Library/Logs/FL Plugin Wrapper Toxic.log");
            }
        }
        else if (now - opened > 4000) text = juce::String::fromUTF8 ("Der Startzustand fehlt. Bitte Installieren.command noch einmal ausführen.");
        if (text != message || w.embedded != shown) { message = text; shown = w.embedded; repaint(); }
    }

    Processor& processor;
    std::unique_ptr<juce::AudioProcessorEditor> bridge;
   #if JUCE_MAC
    juce::NSViewComponent view;
   #endif
    juce::String message;
    juce::uint32 opened = 0, openedFl = 0;
    int tries = 0;
    bool shown = false, told = false;
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
