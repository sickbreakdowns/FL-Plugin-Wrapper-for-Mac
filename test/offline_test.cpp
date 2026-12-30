#include <juce_audio_utils/juce_audio_utils.h>
#include <cstdio>
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();
int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    std::unique_ptr<juce::AudioProcessor> p (createPluginFilter());
    p->enableAllBuses();
    p->prepareToPlay (48000, 512);
    printf ("%s, Programme: %d\n", FPW_NAME, p->getNumPrograms());
    juce::AudioBuffer<float> b (2, 512);
    auto run = [&] (juce::MidiBuffer m) {
        b.clear();
        if (FPW_EFFECT) for (int c = 0; c < 2; ++c) for (int i = 0; i < 512; ++i) b.setSample (c, i, 0.5f);
        p->processBlock (b, m);
        return b.getMagnitude (0, 512);
    };
    juce::MidiBuffer none, on, off;
    on.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 100);
    off.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
    printf ("vorher %.3f\n", run (none));
    printf ("an     %.3f\n", run (on));
    run (off);
    for (int i = 0; i < 4; ++i) run (none);
    printf ("danach %.3f\n", run (none));
    if (p->getNumPrograms() > 1) p->setCurrentProgram (1);
    auto& params = p->getParameters();
    printf ("Parameter %d, erster Regler: %s\n", params.size(), params[1]->getName (64).toRawUTF8());
    params[2]->setValue (0.75f);
    run (none);
    printf ("gesetzt %.3f, Anzeige %s\n", params[2]->getValue(), params[2]->getText (params[2]->getValue(), 64).toRawUTF8());
    // Verweis auf eine Preset-Datei, wie ihn presets.py anlegt
    for (const char* ref : { "FPWPOrdner/Test.fst", "FPWPgibtsnicht.fst", "FPWP../../x.fst" })
    { juce::MemoryBlock before, after; p->getStateInformation (before); p->setStateInformation (ref, (int) strlen (ref)); p->getStateInformation (after); printf ("Verweis %s: %s\n", ref, before == after ? "unveraendert" : "geladen"); }
    juce::MemoryBlock saved, again;
    p->getStateInformation (saved);
    p.reset();
    p.reset (createPluginFilter());
    p->setStateInformation (saved.getData(), (int) saved.getSize());
    p->getStateInformation (again);
    printf ("Regler nach Laden %.3f\n", p->getParameters()[2]->getValue());
    printf ("Zustand %d Byte, gleich: %d\n", (int) saved.getSize(), (int) (again == saved));
}
