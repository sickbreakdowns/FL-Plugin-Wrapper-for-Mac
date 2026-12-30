// Holt die Oberflaeche von Toxic Biohazard aus den Fenstern von FL Studio und haelt FL selbst unsichtbar.
// Alles nur vom Haupt-Thread aufrufen. "owner" ist die Plugin-Instanz.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <string>
#include <vector>
void bridgeLog (const std::string& text);
struct FlState { bool found = false, embedded = false, mainVisible = false; int width = 0, height = 0; };
std::vector<const void*> flEngines();                 // geladene Kerne von FL Studio (jede Instanz hat ihren eigenen)
void flAttach (void* owner, const void* engine);
void flDetach (void* owner);
void* flCreateContainer();                            // NSView, in die Toxic eingesetzt wird
void flShowIn (void* owner, void* container);         // nullptr: Toxic an FL zurueckgeben
FlState flPoll (void* owner);
bool flOpen (void* bridgeView);                       // wie ein Klick auf das FL-Symbol im Plugin von Image-Line
std::string flCombine (const std::string& current, const std::string& start); // Kopf des aktuellen FL-Zustands + Projekt aus dem Startzustand
void flDescribeAll (void* owner);                     // alle Fenster ins Protokoll
void flHideBridge (void* bridgeView);                 // das FL-Symbol selbst soll man nicht sehen
// Regler von Toxic. raw: entweder 0..256 oder die Bits einer Kommazahl 0..1, je nachdem, was FL eingestellt hat
int flParamCount (void* owner, bool search);
std::string flParamName (void* owner, int index, bool value); // value: Text zum aktuellen Wert statt des Namens
int flParamRaw (void* owner, int index);
void flParamSet (void* owner, int index, int raw);
