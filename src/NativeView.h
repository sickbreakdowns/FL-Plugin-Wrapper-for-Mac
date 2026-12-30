// Cocoa-Teil fuer das FLEX-Fenster
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
void* nvCreate();
// Vor dem ersten Oeffnen eines Plugin-Fensters aufrufen (siehe NativeView.mm)
void nvPrepare();
// Haengt das Fenster von FLEX in den Behaelter und liefert seine Groesse
bool nvAdopt (void* container, void* editorHandle, int& width, int& height);
