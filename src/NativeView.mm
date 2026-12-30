// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Cocoa/Cocoa.h>
#include <malloc/malloc.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <cmath>
#include <cstring>
#include <string>
#include "NativeView.h"
#include "PluginEngine.h"

static NSMutableArray* containers = nil;

// ---- Fensterposition ------------------------------------------------------
// Die Regler der FL-Plugins vergleichen die Mausposition auf dem Bildschirm mit der Position ihres
// Fensters. In einer fremden App liefert FLs Fensterbibliothek (MacVclCocoa) dafuer aber die Lage eines
// versteckten Hilfsfensters. Hier wird fuer unsere Behaelter die wirkliche Lage gemeldet.
// Alle Huellen teilen sich in Logic einen Prozess und diese Bibliothek, deshalb nur einmal einbauen.

static const void* containerKey() { return sel_registerName ("flwContainerOffset"); }

static NSView* containerOf (NSView* view)
{
    for (; view != nil; view = view.superview)
        if (objc_getAssociatedObject (view, containerKey()) != nil) return view;
    return nil;
}

// Lage auf dem Bildschirm in Cocoa-Punkten (Ursprung unten links)
static NSRect screenRect (NSView* view, NSView* container)
{
    NSRect r = [view.window convertRectToScreen: [view convertRect: view.bounds toView: nil]];
    const NSPoint offset = [(NSValue*) objc_getAssociatedObject (container, containerKey()) pointValue];
    r.origin.x += offset.x;
    r.origin.y += offset.y;
    return r;
}

static id sendId (id object, const char* name)
{ return ((id (*) (id, SEL)) objc_msgSend) (object, sel_registerName (name)); }

struct PropWriter { void* data; int size; };
using GetProp = void (*) (id, SEL, int, int, PropWriter*);

// FLs Fensterbibliothek kann mehrfach geladen sein: Das FL-Studio-Plugin von Image-Line bringt eine eigene Kopie mit.
// Ihre Klassen heissen gleich, objc_getClass liefert aber nur eine davon. Deshalb wird jede Kopie einzeln berichtigt,
// und sonst immer von der Klasse des Objekts selbst ausgegangen.
struct Patched { Class cls; GetProp original; float (*scale)(); };
static Patched patched[8];
static int patchedCount = 0;

static const Patched* patchFor (id object)
{
    for (Class c = object_getClass (object); c != nil; c = class_getSuperclass (c))
        for (int i = 0; i < patchedCount; ++i)
            if (patched[i].cls == c) return &patched[i];
    return nullptr;
}

static bool hasClass (id object, const char* name)
{
    for (Class c = object_getClass (object); c != nil; c = class_getSuperclass (c))
        if (strcmp (class_getName (c), name) == 0) return true;
    return false;
}

// Bibliothek, aus der die Klasse des Objekts stammt
static void* libraryOf (Class cls, const char* method)
{
    Dl_info info;
    Method m = class_getInstanceMethod (cls, sel_registerName (method));
    if (m == nullptr || dladdr ((void*) method_getImplementation (m), &info) == 0) return nullptr;
    return dlopen (info.dli_fname, RTLD_NOW | RTLD_NOLOAD);
}

static void hostedGetProp (id self, SEL cmd, int prop, int index, PropWriter* writer)
{
    const Patched* patch = patchFor (self);
    if (patch == nullptr) return;
    // 0x3e9 = Fensterrahmen, 0x3ea = Inhaltsbereich, jeweils x, y, Breite, Hoehe von oben links in Pixeln
    if ((prop == 0x3e9 || prop == 0x3ea) && writer != nullptr && writer->size == 32
        && ((BOOL (*) (id, SEL)) objc_msgSend) (self, sel_registerName ("isNSViewHosted")))
    {
        NSWindow* own = (NSWindow*) sendId (self, "window");
        NSView* view = [own respondsToSelector: sel_registerName ("savedContentView")] ? (NSView*) sendId (own, "savedContentView") : nil;
        NSView* container = containerOf (view);
        if (container != nil && view.window != nil && view.window != own)
        {
            if (own.isVisible) [own orderOut: nil];
            const NSRect r = screenRect (view, container);
            const double s = patch->scale != nullptr ? patch->scale() : 1.0;
            const double top = [[NSScreen screens] firstObject].frame.size.height - NSMaxY (r);
            const double out[4] = { r.origin.x * s, top * s, r.size.width * s, r.size.height * s };
            memcpy (writer->data, out, sizeof out);
            return;
        }
    }
    patch->original (self, cmd, prop, index, writer);
}

static void patchClass (Class cls)
{
    SEL marker = sel_registerName ("flwHostedPosition");
    if (class_respondsToSelector (cls, marker) || patchedCount >= 8) return; // erledigt oder eine andere Huelle war schneller
    SEL getProp = sel_registerName ("getProp:withIndex:writer:");
    Method method = class_getInstanceMethod (cls, getProp);
    if (method == nullptr || class_getInstanceMethod (cls, sel_registerName ("isNSViewHosted")) == nullptr)
    { PluginEngine::log ("Fensterposition: Bibliothek nicht erkannt"); return; }
    Patched entry { cls, (GetProp) method_getImplementation (method), nullptr };
    if (void* lib = libraryOf (cls, "getProp:withIndex:writer:")) entry.scale = (float (*)()) dlsym (lib, "MVScreenScale");
    patched[patchedCount++] = entry;
    class_addMethod (cls, marker, (IMP) hostedGetProp, "v@:");
    // Geerbte Methode nicht in der Oberklasse aendern
    if (! class_addMethod (cls, getProp, (IMP) hostedGetProp, method_getTypeEncoding (method))) method_setImplementation (method, (IMP) hostedGetProp);
    PluginEngine::log (std::string ("Fensterposition wird berichtigt") + (entry.scale != nullptr ? "" : ", Skalierung unbekannt")
                     + ", Bibliothek " + std::to_string (patchedCount));
}

// Alle geladenen Kopien der Fensterbibliothek berichtigen
void nvPrepare()
{
    static uint32_t checked = 0;
    const uint32_t images = _dyld_image_count();
    if (images == checked) return;
    checked = images;
    for (uint32_t i = 0; i < images; ++i)
    {
        const char* name = _dyld_get_image_name (i);
        if (name == nullptr || strstr (name, "MacVclCocoa") == nullptr) continue;
        const auto* header = (const struct mach_header_64*) _dyld_get_image_header (i);
        for (const char* segment : { "__DATA_CONST", "__DATA" })
        {
            unsigned long size = 0;
            const auto* list = (Class const*) getsectiondata (header, segment, "__objc_classlist", &size);
            for (unsigned long k = 0; list != nullptr && k < size / sizeof (Class); ++k)
                if (strcmp (class_getName (list[k]), "MVWindow") == 0)
                    patchClass (((Class (*) (id, SEL)) objc_msgSend) ((id) list[k], sel_registerName ("class"))); // Aufruf macht die Klasse bereit
        }
    }
}

// Das MVWindow, zu dem der Inhalt des Behaelters gehoert
static id findOwner (NSView* view)
{
    if (hasClass (view, "D1NSView"))
        if (Ivar ivar = class_getInstanceVariable (object_getClass (view), "owner"))
        {
            id owner = object_getIvar (view, ivar);
            if (owner != nil && hasClass (owner, "MVWindow")) return owner;
        }
    for (NSView* sub in view.subviews)
        if (id owner = findOwner (sub)) return owner;
    return nil;
}

// Dem Plugin mitteilen, dass sein Fenster woanders liegt
static void notifyMoved (NSView* container)
{
    static const char lastKey = 0;
    NSView* child = [[container subviews] firstObject];
    if (child == nil || container.window == nil) return;
    const NSRect now = screenRect (child, container);
    NSValue* last = (NSValue*) objc_getAssociatedObject (container, &lastKey);
    if (last != nil && NSEqualRects (last.rectValue, now)) return;
    id owner = findOwner (child);
    if (owner == nil) return;
    objc_setAssociatedObject (container, &lastKey, [NSValue valueWithRect: now], OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (last == nil)
        PluginEngine::log (std::string ("Fenster ") + object_getClassName (child) + " bei " + std::to_string ((int) now.origin.x) + "," + std::to_string ((int) now.origin.y)
                         + " Groesse " + std::to_string ((int) now.size.width) + "x" + std::to_string ((int) now.size.height));
    ((void (*) (id, SEL, id)) objc_msgSend) (owner, @selector (windowDidMove:), nil);
}

// ---- Festgehaltene Maus ----------------------------------------------------
// FLEX laesst nach der Auswahl einer Soundbank die dann unsichtbare Bankliste (TQuickPaintBox) die Maus
// weiter festhalten. Der naechste Klick und das Scrollen landen deshalb dort statt in der Soundliste.
// Ohne gedrueckte Taste darf eine PaintBox die Maus nicht halten, also geben wir sie dann frei.
// Popups und Menues halten die Maus absichtlich fest und bleiben unberuehrt.
// Die beiden Funktionen der Pascal-Bibliothek werden am Code erkannt (Adressen ausgeblendet). Werden sie
// nach einem Update nicht eindeutig gefunden, bleibt alles wie es ist.
struct CodeWord { uint32_t value, mask; };
[[maybe_unused]] static const CodeWord getCaptureCode[] = { { 0xa9bf7bfd, 0xffffffff }, { 0x910003fd, 0xffffffff }, { 0x90000000, 0x9f00001f }, { 0x91000000, 0xffc003ff }, { 0xf8400000, 0xffffffff }, { 0xf9400000, 0xffc003ff }, { 0x90000001, 0x9f00001f }, { 0x91000021, 0xffc003ff }, { 0xf8400021, 0xffffffff }, { 0xd63f0020, 0xffffffff }, { 0xf9400000, 0xffffffff }, { 0xa8c17bfd, 0xffffffff }, { 0xd65f03c0, 0xffffffff } };
[[maybe_unused]] static const CodeWord setCaptureCode[] = { { 0xa9bf7bfd, 0xffffffff }, { 0x910003fd, 0xffffffff }, { 0xa9bf4ff3, 0xffffffff }, { 0xaa0003f3, 0xffffffff }, { 0x90000000, 0x9f00001f }, { 0x91000000, 0xffc003ff }, { 0xf8400000, 0xffffffff }, { 0xf9400000, 0xffc003ff }, { 0x90000001, 0x9f00001f }, { 0x91000021, 0xffc003ff }, { 0xf8400021, 0xffffffff }, { 0xd63f0020, 0xffffffff }, { 0xaa1303e1, 0xffffffff }, { 0xf9000001, 0xffffffff }, { 0x90000000, 0x9f00001f }, { 0x91000000, 0xffc003ff }, { 0x3800001f, 0xffffffff }, { 0xf84107f3, 0xffffffff }, { 0xa8c17bfd, 0xffffffff }, { 0xd65f03c0, 0xffffffff } };

[[maybe_unused]] static const uint32_t* findCode (const uint32_t* code, size_t count, const CodeWord* pattern, size_t length)
{
    const uint32_t* found = nullptr;
    for (size_t i = 0; i + length <= count; ++i)
    {
        size_t k = 0;
        while (k < length && (code[i + k] & pattern[k].mask) == pattern[k].value) ++k;
        if (k < length) continue;
        if (found != nullptr) return nullptr; // nicht eindeutig
        found = code + i;
    }
    return found;
}

// Programmcode des geladenen FL-Plugins (nur Apple Silicon)
[[maybe_unused]] static const uint32_t* pluginCode (size_t& count)
{
    const std::string file = std::string ("/") + FPW_NAME + "_x64.dylib";
    for (uint32_t i = 0; i < _dyld_image_count(); ++i)
    {
        const char* name = _dyld_get_image_name (i);
        if (name == nullptr || strstr (name, file.c_str()) == nullptr) continue;
        unsigned long size = 0;
        const auto* code = (const uint32_t*) getsectiondata ((const struct mach_header_64*) _dyld_get_image_header (i), "__TEXT", "__text", &size);
        count = size / 4;
        return code;
    }
    return nullptr;
}

// Klassenname eines Pascal-Objekts: Klassentabelle, an vierter Stelle der Name (Laenge + Zeichen)
static std::string pascalClass (void* object)
{
    const unsigned char* name = object != nullptr ? (*(const unsigned char***) object)[3] : nullptr;
    return name != nullptr ? std::string ((const char*) name + 1, name[0]) : std::string();
}

static void releaseStaleCapture()
{
    using Getter = void* (*)();
    using Setter = void (*) (void*);
    static Getter getCapture = nullptr;
    static Setter setCapture = nullptr;
    static bool searched = false;
    if (! searched)
    {
        searched = true;
       #if defined (__arm64__)
        size_t count = 0;
        if (const uint32_t* code = pluginCode (count))
        {
            getCapture = (Getter) findCode (code, count, getCaptureCode, sizeof getCaptureCode / sizeof getCaptureCode[0]);
            setCapture = (Setter) findCode (code, count, setCaptureCode, sizeof setCaptureCode / sizeof setCaptureCode[0]);
        }
       #endif
        PluginEngine::log (getCapture != nullptr && setCapture != nullptr ? "Mausfreigabe aktiv" : "Mausfreigabe: FLEX-Fassung nicht erkannt");
    }
    if (getCapture == nullptr || setCapture == nullptr) return;
    void* control = getCapture();
    if (control == nullptr || pascalClass (control) != "TQuickPaintBox") return;
    setCapture (nullptr);
    static int count = 0;
    if (count++ < 5) PluginEngine::log ("Maus freigegeben");
}

static bool isPluginEvent (NSEvent* event)
{
    if (std::string (FPW_NAME) != "FLEX" || event.window == nil) return false;
    for (NSView* view in containers)
        if (view.window == event.window && [[view subviews] firstObject] != nil) return true;
    return false;
}

// ---- Scrollrichtung auf Reglern --------------------------------------------
// Bei "natuerlichem Scrollen" liefert macOS die umgekehrte Richtung. Logic dreht sie auf Reglern zurueck
// (Finger nach oben = aufdrehen), die FL-Plugins nicht. Das holen wir hier nach, aber nur ueber Reglern:
// Listen und Preset-Browser scrollen weiter wie gewohnt.

// FindDragTarget der Pascal-Bibliothek. Darin stehen die Aufrufe, mit denen es das Element unter der Maus sucht.
[[maybe_unused]] static const CodeWord findTargetCode[] = { { 0xa9bf7bfd, 0xffffffff }, { 0x910003fd, 0xffffffff }, { 0xa9bf53f3, 0xffffffff }, { 0xa9bf5bf5, 0xffffffff }, { 0xd10043ff, 0xffffffff }, { 0xaa0003f3, 0xffffffff }, { 0x2a0103f4, 0xffffffff }, { 0xd2800015, 0xffffffff }, { 0x90000000, 0x9f00001f }, { 0x91000000, 0xffc003ff }, { 0xf8400000, 0xffffffff }, { 0xf9400000, 0xffc003ff }, { 0xf100001f, 0xffffffff }, { 0x54000160, 0xffffffff }, { 0x90000000, 0x9f00001f }, { 0x91000000, 0xffc003ff }, { 0xf8400000, 0xffffffff }, { 0xf9400000, 0xffc003ff }, { 0x90000001, 0x9f00001f }, { 0x91000021, 0xffc003ff }, { 0xf8400021, 0xffffffff }, { 0xd63f0020, 0xffffffff }, { 0xf9400016, 0xffc003ff }, { 0x14000002, 0xffffffff }, { 0xd2800016, 0xffffffff }, { 0xaa1303e0, 0xffffffff }, { 0x94000000, 0xfc000000 }, { 0xfd0003e0, 0xffffffff }, { 0xfd0007e1, 0xffffffff }, { 0xfd4003e0, 0xffffffff }, { 0xfd4007e1, 0xffffffff }, { 0x90000000, 0x9f00001f }, { 0x91000000, 0xffc003ff }, { 0xf8400001, 0xffffffff }, { 0xaa1603e2, 0xffffffff }, { 0x90000000, 0x9f00001f }, { 0x91000000, 0xffc003ff }, { 0xf8400000, 0xffffffff }, { 0x94000000, 0xfc000000 }, { 0xd3407c16, 0xffffffff }, { 0x710002df, 0xffffffff }, { 0x54000640, 0xffffffff }, { 0x90000000, 0x9f00001f }, { 0x91000000, 0xffc003ff }, { 0xf8400001, 0xffffffff }, { 0x90000000, 0x9f00001f }, { 0x91000000, 0xffc003ff }, { 0xf8400000, 0xffffffff }, { 0x94000000, 0xfc000000 }, { 0x90000001, 0x9f00001f }, { 0x91000021, 0xffc003ff }, { 0xf8400021, 0xffffffff }, { 0x93407ec2, 0xffffffff }, { 0x94000000, 0xfc000000 }, { 0xf100001f, 0xffffffff }, { 0x54000480, 0xffffffff }, { 0x90000001, 0x9f00001f }, { 0x91000021, 0xffc003ff }, { 0xf8400021, 0xffffffff }, { 0x94000000, 0xfc000000 }, { 0x94000000, 0xfc000000 }, { 0xaa0003f6, 0xffffffff }, { 0xf10002df, 0xffffffff }, { 0x54000380, 0xffffffff }, { 0x394002c0, 0xffc003ff }, { 0x7100001f, 0xffffffff }, { 0x54000320, 0xffffffff }, { 0xaa1603e0, 0xffffffff }, { 0x39400000, 0xffc003ff }, { 0x7100001f, 0xffffffff }, { 0x540002a1, 0xffffffff }, { 0xaa1603f5, 0xffffffff }, { 0x1400000d, 0xffffffff }, { 0xaa1303e1, 0xffffffff }, { 0xaa1603e0, 0xffffffff }, { 0x94000000, 0xfc000000 }, { 0xaa0003e1, 0xffffffff }, { 0x2a1403e2, 0xffffffff }, { 0xaa1603e0, 0xffffffff }, { 0x52800023, 0xffffffff }, { 0x94000000, 0xfc000000 }, { 0xaa0003f6, 0xffffffff }, { 0xf10002df, 0xffffffff }, { 0x54000040, 0xffffffff }, { 0xaa1603f5, 0xffffffff }, { 0xf10002df, 0xffffffff }, { 0x540000a0, 0xffffffff }, { 0x394002c0, 0xffc003ff }, { 0x7100001f, 0xffffffff }, { 0x54000040, 0xffffffff }, { 0x17ffffef, 0xffffffff }, { 0xaa1503e0, 0xffffffff }, { 0x910043ff, 0xffffffff }, { 0xa8c15bf5, 0xffffffff }, { 0xa8c153f3, 0xffffffff }, { 0xa8c17bfd, 0xffffffff }, { 0xd65f03c0, 0xffffffff } };

[[maybe_unused]] static const void* callTarget (const uint32_t* at) // Ziel eines bl-Befehls
{
    int32_t offset = (int32_t) (*at & 0x03ffffff);
    if (offset & 0x02000000) offset -= 0x04000000;
    return at + offset;
}

struct TargetFinder
{
    int64_t (*screenToClient) (void* control, int64_t point) = nullptr;
    void* (*controlAt) (void* control, int64_t point, int allowDisabled, int allowWindowed) = nullptr;
    size_t windowedFlag = 0;
};

[[maybe_unused]] static bool makeFinder (const uint32_t* code, size_t count, TargetFinder& finder)
{
    const uint32_t* at = findCode (code, count, findTargetCode, sizeof findTargetCode / sizeof findTargetCode[0]);
    if (at == nullptr) return false;
    finder.screenToClient = (int64_t (*) (void*, int64_t)) callTarget (at + 75);
    finder.controlAt = (void* (*) (void*, int64_t, int, int)) callTarget (at + 80);
    finder.windowedFlag = (at[87] >> 10) & 0xfff;
    return true;
}

static bool isKnob (const std::string& name)
{ return name.find ("Wheel") != std::string::npos || name.find ("Slider") != std::string::npos; }

// Das Pascal-Formular zu einem Fenster. Das Fenster kennt nur seinen Ereignis-Empfaenger: ein TEventHandler
// mit Methode (bei 8) und Objekt (bei 16), und dieses Objekt ist das Formular.
static void* formOf (id owner, std::string& problem)
{
    Ivar ivar = class_getInstanceVariable (object_getClass (owner), "fEventHandlerData");
    if (ivar == nullptr) { problem = "Feld fehlt"; return nullptr; }
    void* handler = *(void**) ((const char*) (__bridge void*) owner + ivar_getOffset (ivar));
    if (handler == nullptr) { problem = "kein Empfaenger"; return nullptr; }
    const auto name = pascalClass (handler);
    if (name != "TEventHandler") { problem = "Empfaenger " + name; return nullptr; }
    void* form = ((void**) handler)[2];
    if (form == nullptr) problem = "kein Formular";
    return form;
}

// "Natuerliches Scrollen" an? Im Hilfsprozess von Logic fehlt die Angabe am Ereignis moeglicherweise,
// dann gilt die Systemeinstellung (ohne Eintrag: an).
static bool naturalScrolling (NSEvent* event)
{
    if (event.isDirectionInvertedFromDevice) return true;
    id value = [[NSUserDefaults standardUserDefaults] objectForKey: @"com.apple.swipescrolldirection"];
    return value == nil || [value boolValue];
}

// Steht die Maus ueber einem Drehknopf oder Fader? path nennt die gefundenen Elemente von aussen nach innen
static bool mouseOverKnob (id owner, std::string& path)
{
    static TargetFinder finder;
    static void (*cursorPos) (double*) = nullptr;
    static bool searched = false;
    if (! searched)
    {
        searched = true;
       #if defined (__arm64__)
        size_t count = 0;
        if (const uint32_t* code = pluginCode (count)) makeFinder (code, count, finder);
       #endif
        if (void* lib = libraryOf (object_getClass (owner), "windowDidMove:"))
            cursorPos = (void (*) (double*)) dlsym (lib, "MVScreenGetCursorPos");
        PluginEngine::log (finder.controlAt != nullptr ? "Scrollrichtung: Suche bereit" : "Scrollrichtung: Plugin-Fassung nicht erkannt");
    }
    if (finder.controlAt == nullptr || cursorPos == nullptr) { path = "Suche nicht moeglich"; return false; }
    void* control = formOf (owner, path);
    if (control == nullptr) return false;

    // dieselbe Mausposition, die auch die Regler selbst verwenden
    double mouse[2] {};
    cursorPos (mouse);
    const auto x = (int32_t) std::lround (mouse[0]), y = (int32_t) std::lround (mouse[1]);
    const auto point = (int64_t) (((uint64_t) (uint32_t) y << 32) | (uint32_t) x);

    path = pascalClass (control) + " " + std::to_string (x) + "," + std::to_string (y);
    bool knob = false;
    for (int depth = 0; depth < 32 && control != nullptr; ++depth)
    {
        if (((const unsigned char*) control)[finder.windowedFlag] == 0) break; // hat keine Unterelemente
        control = finder.controlAt (control, finder.screenToClient (control, point), 1, 1);
        if (control == nullptr) break;
        const auto name = pascalClass (control);
        path += " > " + name;
        knob = knob || isKnob (name);
    }
    return knob;
}

// Stellvertreter fuer ein Scroll-Ereignis mit umgekehrter Richtung, alles andere beantwortet das Original
static const void* eventKey() { return sel_registerName ("flwOriginalEvent"); }
static CGFloat negated (id self, SEL cmd)
{ return -((CGFloat (*) (id, SEL)) objc_msgSend) (objc_getAssociatedObject (self, eventKey()), cmd); }
static id forwardTo (id self, SEL, SEL) { return objc_getAssociatedObject (self, eventKey()); }

static id reversed (NSEvent* event)
{
    // alle Huellen im selben Prozess teilen sich diese Klasse
    Class cls = objc_getClass ("FPWReversedScroll");
    if (cls == nil)
    {
        cls = objc_allocateClassPair ([NSObject class], "FPWReversedScroll", 0);
        if (cls == nil) return event;
        for (const char* name : { "scrollingDeltaX", "scrollingDeltaY", "deltaX", "deltaY" })
            class_addMethod (cls, sel_registerName (name), (IMP) negated, "d@:");
        class_addMethod (cls, sel_registerName ("forwardingTargetForSelector:"), (IMP) forwardTo, "@@::");
        objc_registerClassPair (cls);
    }
    id proxy = [[[cls alloc] init] autorelease];
    objc_setAssociatedObject (proxy, eventKey(), event, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return proxy;
}

// Entscheidung am Anfang einer Geste treffen und bis zum Ende des Nachlaufs behalten
static bool gestureStarts (NSEvent* event)
{ return event.phase == NSEventPhaseBegan || (event.phase == NSEventPhaseNone && event.momentumPhase == NSEventPhaseNone); }

// Scrollen (Mausrad und Trackpad): in FLs Fensterbibliothek ist scrollWheel: bei eingebetteten Fenstern leer,
// in FL Studio reicht das Hauptfenster die Ereignisse weiter. Hier uebernehmen wir das.
static NSEvent* forwardScroll (NSEvent* event)
{
    if (event.window == nil) return event;
    for (NSView* view in containers)
    {
        if (view.window != event.window
            || ! NSPointInRect ([view convertPoint: event.locationInWindow fromView: nil], view.bounds)) continue;
        NSView* child = [[view subviews] firstObject];
        id owner = findOwner (child);
        SEL send = sel_registerName ("sendMouseEvent:");
        if (owner == nil || ! [owner respondsToSelector: send]) return event;
        notifyMoved (view);
        static bool told = false;
        if (! told) { told = true; PluginEngine::log ("Scrollen wird weitergereicht"); }
        static bool reverse = false;
        if (gestureStarts (event))
        {
            std::string path;
            const bool knob = mouseOverKnob (owner, path);
            reverse = knob && naturalScrolling (event);
            static int count = 0;
            if (count++ < 12)
                PluginEngine::log (std::string (reverse ? "Scrollen umgedreht: " : "Scrollen normal: ") + path
                                 + (event.isDirectionInvertedFromDevice ? ", Ereignis natuerlich" : ", Ereignis ohne Angabe")
                                 + (naturalScrolling (event) ? ", System natuerlich" : ", System klassisch"));
        }
        ((BOOL (*) (id, SEL, id)) objc_msgSend) (owner, send, reverse ? reversed (event) : event);
        return nil;
    }
    return event;
}

// Vor jedem Klick: stimmt die gemeldete Fensterlage mit der wirklichen Maus ueberein?
static void checkOffset (NSEvent* event)
{
    if (event.window == nil) return;
    for (NSView* view in containers)
    {
        if (view.window != event.window) continue;
        const NSPoint p = [view convertPoint: event.locationInWindow fromView: nil];
        if (! NSPointInRect (p, view.bounds)) continue;
        const NSPoint mouse = [NSEvent mouseLocation];
        const NSPoint expected = [event.window convertPointToScreen: event.locationInWindow];
        NSPoint offset = NSMakePoint (mouse.x - expected.x, mouse.y - expected.y);
        if (std::abs (offset.x) < 4 && std::abs (offset.y) < 4) offset = NSZeroPoint;
        const NSPoint before = [(NSValue*) objc_getAssociatedObject (view, containerKey()) pointValue];
        if (! NSEqualPoints (before, offset))
            objc_setAssociatedObject (view, containerKey(), [NSValue valueWithPoint: offset], OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        static int count = 0;
        if (count++ < 8)
            PluginEngine::log ("Klick " + std::to_string ((int) p.x) + "," + std::to_string ((int) p.y)
                             + " Versatz " + std::to_string ((int) offset.x) + "," + std::to_string ((int) offset.y));
        notifyMoved (view);
    }
}

void* nvCreate()
{
    NSView* view = [[NSView alloc] initWithFrame: NSMakeRect (0, 0, 420, 120)];
    if (containers == nil)
    {
        containers = [[NSMutableArray alloc] init];
        [NSEvent addLocalMonitorForEventsMatchingMask: NSEventMaskScrollWheel
                                              handler: ^NSEvent* (NSEvent* e) { return forwardScroll (e); }];
        [NSEvent addLocalMonitorForEventsMatchingMask: NSEventMaskLeftMouseDown
                                              handler: ^NSEvent* (NSEvent* e) {
            checkOffset (e);
            if (isPluginEvent (e)) releaseStaleCapture(); // ein neuer Klick beginnt immer ohne festgehaltene Maus
            return e;
        }];
        [NSEvent addLocalMonitorForEventsMatchingMask: NSEventMaskLeftMouseUp
                                              handler: ^NSEvent* (NSEvent* e) {
            // erst nachdem FLEX das Loslassen verarbeitet hat
            if (isPluginEvent (e))
                dispatch_async (dispatch_get_main_queue(), ^{ if ([NSEvent pressedMouseButtons] == 0) releaseStaleCapture(); });
            return e;
        }];
    }
    [containers addObject: view];
    objc_setAssociatedObject (view, containerKey(), [NSValue valueWithPoint: NSZeroPoint], OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return view;
}

bool nvAdopt (void* c, void* handle, int& width, int& height)
{
    NSView* container = (NSView*) c;
    NSView* child = [[container subviews] firstObject];

    // FLEX hat sich nicht selbst eingehaengt: EditorHandle auswerten (nur wenn es ein Objekt sein kann)
    if (child == nil && handle != nullptr && malloc_size (handle) > 0)
    {
        id object = (id) handle;
        PluginEngine::log (std::string ("EditorHandle ist ein ") + object_getClassName (object));
        if ([object isKindOfClass: [NSView class]])
            child = (NSView*) object;
        else if ([object isKindOfClass: [NSWindow class]])
            child = [(NSWindow*) object contentView];
        if (child != nil)
            [container addSubview: child];
    }
    if (child == nil)
    {
        static bool told = false;
        if (! told) { told = true; PluginEngine::log (handle ? "Kein View aus dem EditorHandle" : "EditorHandle ist leer"); }
        return false;
    }
    if (! NSEqualPoints (child.frame.origin, NSZeroPoint))
        [child setFrameOrigin: NSZeroPoint];
    [child setHidden: NO];
    nvPrepare();
    if (id owner = findOwner (child))
        if (patchFor (owner) == nullptr && ! [owner respondsToSelector: sel_registerName ("flwHostedPosition")])
            for (Class c = object_getClass (owner); c != nil; c = class_getSuperclass (c))
                if (strcmp (class_getName (c), "MVWindow") == 0) { patchClass (c); break; }
    notifyMoved (container);
    width = (int) child.frame.size.width;
    height = (int) child.frame.size.height;
    return true;
}
