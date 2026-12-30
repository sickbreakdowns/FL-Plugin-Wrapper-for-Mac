// Offline-Test mit einer Attrappe statt FL Studio
#include <juce_audio_utils/juce_audio_utils.h>
#include <cstdio>
namespace juce::detail { bool dispatchNextMessageOnSystemQueue (bool); }
#include "../toxic/src/FlWindows.h"
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();
extern FlState testState; extern int testOpens; extern int testParams; extern std::vector<int> testRaw;
static int stateLoads = 0;
struct Fake : juce::AudioPluginInstance
{
    Fake() : AudioPluginInstance (BusesProperties().withOutput ("o", juce::AudioChannelSet::stereo())) {}
    std::string state = "leer"; bool on = false;
    const juce::String getName() const override { return "Fake"; }
    void fillInPluginDescription (juce::PluginDescription&) const override {}
    void prepareToPlay (double, int) override {} void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer& m) override
    { for (auto e : m) on = e.getMessage().isNoteOn() || (on && ! e.getMessage().isNoteOff());
      if (on) for (int c = 0; c < b.getNumChannels(); ++c) juce::FloatVectorOperations::fill (b.getWritePointer (c), .25f, b.getNumSamples()); }
    double getTailLengthSeconds() const override { return 0; } bool acceptsMidi() const override { return true; } bool producesMidi() const override { return false; }
    struct Ed : juce::AudioProcessorEditor { Ed (juce::AudioProcessor& p) : AudioProcessorEditor (p) { setSize (300, 120); } ~Ed() override { processor.editorBeingDeleted (this); } };
    juce::AudioProcessorEditor* createEditor() override { return new Ed (*this); } bool hasEditor() const override { return true; }
    int getNumPrograms() override { return 1; } int getCurrentProgram() override { return 0; } void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; } void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& m) override { m.replaceAll (state.data(), state.size()); }
    void setStateInformation (const void* d, int n) override { state.assign ((const char*) d, (size_t) n); ++stateLoads; }
};
std::unique_ptr<juce::AudioPluginInstance> makeTestInstance() { return std::make_unique<Fake>(); }
static void pump (int ms) { const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) ms; while (juce::Time::getMillisecondCounter() < end) if (! juce::detail::dispatchNextMessageOnSystemQueue (true)) juce::Thread::sleep (2); }
static int failed = 0;
static void check (const char* what, bool ok) { printf ("%s  %s\n", ok ? "ok    " : "FEHLER", what); failed += ! ok; }
static std::string stateOf (juce::AudioProcessor& p) { juce::MemoryBlock m; p.getStateInformation (m); return { (const char*) m.getData(), m.getSize() }; }
int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    const auto vorlage = home.getChildFile ("Library/Application Support/FL Plugin Wrapper/Start.aupreset");
    {
        std::unique_ptr<juce::AudioProcessor> p (createPluginFilter());
        p->prepareToPlay (48000, 512);
        juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer m;
        p->processBlock (b, m); check ("still ohne Note", b.getMagnitude (0, 512) == 0);
        m.addEvent (juce::MidiMessage::noteOn (1, 60, .8f), 0); p->processBlock (b, m); check ("Ton mit Note", b.getMagnitude (0, 512) == .25f);
        juce::AudioBuffer<float> small (2, 64); m.clear(); p->processBlock (small, m); check ("kleiner Block", small.getMagnitude (0, 64) == .25f);
        juce::AudioBuffer<float> big (2, 2048); p->processBlock (big, m); check ("zu grosser Block still", big.getMagnitude (0, 2048) == 0);
        pump (1000); check ("ohne Vorlage kein Laden", stateLoads == 0 && stateOf (*p) == "FPWTleer");
        p->setStateInformation ("FPWTMeinSound", 13); check ("Zustand kommt an", stateLoads == 1 && stateOf (*p) == "FPWTMeinSound"); pump (3100); check ("spaeter der Stand von FL", stateOf (*p) == "FPWTMeinSound");
        p->setStateInformation ("Muell", 5); check ("fremder Zustand ignoriert", stateLoads == 1);
        std::unique_ptr<juce::AudioProcessorEditor> e (p->createEditorIfNeeded()); check ("Fenster 910x594", e->getWidth() == 910 && e->getHeight() == 594);
        pump (3000); check ("FL nicht sofort angestossen", testOpens == 0); pump (1700); check ("FL einmal angestossen", testOpens == 1);
        testState = { true, true, false, 900, 580 }; pump (300); check ("Groesse von Toxic", e->getWidth() == 900 && e->getHeight() == 580); pump (2500); check ("danach Ruhe", testOpens == 1);
        testState = {};
        e = nullptr;
    }
    vorlage.getParentDirectory().createDirectory(); vorlage.replaceWithText ("VORLAGE");
    { stateLoads = 0; std::unique_ptr<juce::AudioProcessor> p (createPluginFilter()); check ("Vorlage gilt sofort", stateOf (*p) == "FPWTVORLAGE"); pump (1200); check ("Vorlage einmal geladen", stateLoads == 1 && stateOf (*p) == "FPWTVORLAGE"); }
    { stateLoads = 0; std::unique_ptr<juce::AudioProcessor> p (createPluginFilter()); p->setStateInformation ("FPWTProjekt", 11); pump (1200); check ("Projekt geht vor Vorlage", stateLoads == 1 && stateOf (*p) == "FPWTProjekt"); }
    { // Regler
        namespace J = juce; std::unique_ptr<J::AudioProcessor> p (createPluginFilter()); testRaw.assign (294, 0); testRaw[3] = 100; testParams = 294;
        auto& ps = p->getParameters(); check ("294 Regler", ps.size() == 294 && ps[5]->getName (50) == "Toxic 6");
        pump (3000); check ("Namen und Werte uebernommen", ps[5]->getName (50) == "Regler 5" && std::abs (ps[3]->getValue() - 100 / 256.0f) < 1e-4);
        ps[7]->setValue (0.5f); pump (150); check ("Automation kommt an", testRaw[7] == 128);
        struct L : J::AudioProcessorListener { int gestures = 0, values = 0; void audioProcessorParameterChanged (J::AudioProcessor*, int, float) override { ++values; } void audioProcessorChanged (J::AudioProcessor*, const ChangeDetails&) override {}
            void audioProcessorParameterChangeGestureBegin (J::AudioProcessor*, int) override { ++gestures; } void audioProcessorParameterChangeGestureEnd (J::AudioProcessor*, int) override { gestures += 100; } } l; p->addListener (&l);
        pump (200); check ("kein Echo", l.values == 0);
        testRaw[9] = 200; pump (900); check ("Drehen wird als Geste gemeldet", l.gestures == 101 && l.values == 1 && std::abs (ps[9]->getValue() - 200 / 256.0f) < 1e-4 && ps[9]->getCurrentValueAsText() == "Wert 200");
        for (auto& r : testRaw) r = 77; pump (300); check ("Preset ohne Gesten", l.gestures == 101 && l.values > 200);
        for (auto& r : testRaw) { float f = 0.25f; std::memcpy (&r, &f, 4); } p->removeListener (&l); testParams = 0; pump (100); testParams = 294; pump (800);
        check ("Kommazahlen", std::abs (ps[9]->getValue() - 0.25f) < 1e-6); ps[1]->setValue (0.6f); pump (150); float f; std::memcpy (&f, &testRaw[1], 4); check ("Kommazahl setzen", std::abs (f - 0.6f) < 1e-6);
        testParams = 0; p.reset();
        std::unique_ptr<J::AudioProcessor> q (createPluginFilter()); check ("Namen gemerkt", q->getParameters()[5]->getName (50) == "Regler 5");
    }
    return failed;
}
