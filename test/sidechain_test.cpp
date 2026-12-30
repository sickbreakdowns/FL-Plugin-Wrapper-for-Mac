// Die Attrappe gibt ihren Sidechain-Eingang aus, ohne Quelle den halben Haupteingang
#include <juce_audio_utils/juce_audio_utils.h>
#include <cstdio>
namespace juce::detail { bool dispatchNextMessageOnSystemQueue (bool); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();
static int bad = 0;
static void check (const char* what, bool ok) { printf ("%s %s\n", ok ? "ok  " : "FEHLER", what); bad += ! ok; }
int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    using Set = juce::AudioChannelSet;
    juce::MidiBuffer none;
    juce::MemoryBlock saved;
    auto pump = [] { const auto end = juce::Time::getMillisecondCounter() + 200; while (juce::Time::getMillisecondCounter() < end) if (! juce::detail::dispatchNextMessageOnSystemQueue (true)) juce::Thread::sleep (2); };
    for (int variant = 0; variant < 3; ++variant) // Haupteingang/Sidechain: stereo/stereo, mono/stereo, stereo/mono
    {
        std::unique_ptr<juce::AudioProcessor> p (createPluginFilter());
        juce::AudioProcessor::BusesLayout l;
        l.inputBuses = { variant == 1 ? Set::mono() : Set::stereo(), variant == 2 ? Set::mono() : Set::stereo() };
        l.outputBuses = { Set::stereo() };
        check ("Kanaele moeglich", p->setBusesLayout (l));
        p->prepareToPlay (48000, 512);
        juce::AudioBuffer<float> b (juce::jmax (p->getTotalNumInputChannels(), 2), 512);
        auto run = [&] (float side) {
            b.clear();
            auto main = p->getBusBuffer (b, true, 0), sc = p->getBusBuffer (b, true, 1);
            for (int c = 0; c < main.getNumChannels(); ++c) for (int i = 0; i < 512; ++i) main.setSample (c, i, 0.5f);
            for (int c = 0; c < sc.getNumChannels(); ++c) for (int i = 0; i < 512; ++i) sc.setSample (c, i, side * (float) (i + 1) / 512.0f);
            p->processBlock (b, none);
        };
        auto is = [&] (int i, float v) { return std::abs (b.getSample (0, i) - v) < 0.001f && std::abs (b.getSample (1, i) - v) < 0.001f; };
        pump(); run (0.0f);
        check ("ohne Quelle: Haupteingang", is (100, 0.25f));
        run (0.8f); pump(); run (0.8f);
        check ("mit Quelle: Sidechain", is (255, 0.4f) && is (511, 0.8f));
        run (0.0f);
        check ("Quelle schweigt: bleibt angeschlossen", is (100, 0.0f));
        p->getStateInformation (saved);
        p->setStateInformation (saved.getData(), (int) saved.getSize()); pump(); run (0.0f);
        check ("nach dem Laden sofort angeschlossen", is (100, 0.0f));
        check ("Zustand merkt sich die Quelle", std::memcmp (saved.getData(), "FPW2", 4) == 0);
    }
    printf ("%d Fehler\n", bad);
    return bad;
}
