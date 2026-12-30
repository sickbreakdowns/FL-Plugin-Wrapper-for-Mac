// Prueft ein einzelnes FL-Plugin: startet es, klingt es, haelt es seinen Zustand, oeffnet es ein Fenster?
// Aufruf: FPW_PROBE="Sytrus" ./probe    Ausgabe: eine Zeile je Schritt, damit auch ein Absturz auswertbar bleibt
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/PluginEngine.h"
#ifdef __APPLE__
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#endif
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

static void say (const char* key, const std::string& value) { printf ("%s=%s\n", key, value.c_str()); fflush (stdout); }

static void pump (PluginEngine& e, int ms)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds (ms);
    while (std::chrono::steady_clock::now() < end)
    {
        e.idle();
       #ifdef __APPLE__
        CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.01, false);
       #else
        std::this_thread::sleep_for (std::chrono::milliseconds (5));
       #endif
    }
}

static float run (PluginEngine& e, int blocks)
{
    float peak = 0;
    std::vector<float> l (512), r (512);
    static double phase = 0;
    for (int b = 0; b < blocks; ++b)
    {
        for (int i = 0; i < 512; ++i) { l[(size_t) i] = r[(size_t) i] = FPW_EFFECT ? 0.4f * (float) std::sin (phase) : 0.0f; phase += 0.0288; }
        e.process (l.data(), r.data(), 512);
        for (int i = 0; i < 512; ++i) peak = std::max (peak, std::max (std::abs (l[(size_t) i]), std::abs (r[(size_t) i])));
    }
    return peak;
}

int main()
{
   #ifdef __APPLE__
    @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy: NSApplicationActivationPolicyProhibited];
   #endif
    auto* e = new PluginEngine(); // wird absichtlich nicht aufgeraeumt, das Programm endet hart
    const bool ok = e->start();
    for (int i = 0; ok && i < 50 && ! e->ready(); ++i) pump (*e, 100);
    say ("start", e->ready() ? "ja" : "nein " + e->status());
    if (! e->ready()) _Exit (0);
    e->prepare (48000, 512);
    pump (*e, 500);
    say ("regler", std::to_string (e->paramCount()));
    run (*e, 8);
    float peak = 0;
    // Effekte bekommen keine Noten: Sie haben keine Stimmen, der Aufruf wuerde sie beenden
    for (int note : { 60, 36, 48, 72 })
    {
        if (! FPW_EFFECT) e->noteOn (note, 0.8f);
        for (int i = 0; i < 12; ++i) { peak = std::max (peak, run (*e, 8)); pump (*e, 20); }
        if (! FPW_EFFECT) e->noteOff (note);
        if (peak > 0.0001f) break;
    }
    say ("pegel", std::to_string (peak));

    // Zustand: Regler verstellen, alten Zustand laden, stimmt der Wert wieder?
    const auto before = e->saveState();
    say ("zustand", std::to_string (before.size()));
    int tested = 0, restored = 0;
    std::vector<std::pair<int, float>> changed;
    for (int i = 0; i < e->paramCount() && tested < 6; ++i)
    {
        const float old = e->paramValue (i);
        if (old < 0) continue;
        e->setParam (i, old > 0.5f ? 0.1f : 0.9f);
        run (*e, 2); pump (*e, 30);
        if (std::abs (e->paramValue (i) - old) < 0.2f) continue;
        ++tested; changed.push_back ({ i, old });
    }
    e->loadState (before);
    for (int i = 0; i < 10; ++i) { run (*e, 4); pump (*e, 100); }
    for (auto& c : changed) restored += std::abs (e->paramValue (c.first) - c.second) < 0.02f;
    say ("speichern", std::to_string (restored) + "/" + std::to_string (tested));
   #ifdef __APPLE__
    say ("fenster", "abgestuerzt");
    NSWindow* w = [[NSWindow alloc] initWithContentRect: NSMakeRect (0, 0, 900, 700) styleMask: 0 backing: NSBackingStoreBuffered defer: NO];
    NSView* view = [w contentView];
    e->openEditor (view);
    pump (*e, 1200);
    NSView* child = [[view subviews] firstObject];
    say ("fenster", child != nil ? std::string (object_getClassName (child)) + " " + std::to_string ((int) child.frame.size.width) + "x" + std::to_string ((int) child.frame.size.height) : "leer");
   #endif
    say ("fertig", "ja");
    _Exit (0);
   #ifdef __APPLE__
    }
   #endif
}
