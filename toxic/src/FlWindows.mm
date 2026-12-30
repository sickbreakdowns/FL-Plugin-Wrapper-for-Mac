// SPDX-License-Identifier: AGPL-3.0-or-later
// Ohne ARC uebersetzt.
#import <Cocoa/Cocoa.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <malloc/malloc.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include "FlWindows.h"
#include "ToxicKnobs.h"

namespace
{
struct Owner
{
    const void* engine = nullptr;
    NSView* container = nullptr;
    NSView* toxic = nullptr;   // eingesetzt, von uns gehalten
    NSView* home = nullptr;    // urspruengliche Elternflaeche in FL, von uns gehalten
    NSRect homeFrame {};
    void** plugin = nullptr;   // Toxic selbst (TFruityPlug), siehe flParamCount
    const void* pluginType = nullptr;
    NSWindow* shell = nullptr; // FL-Fenster, aus dem Toxic stammt (nur zum Vergleichen)
};
std::map<void*, Owner> owners;

bool isToxic (NSView* view) { return strncmp (object_getClassName (view), "TBio_", 5) == 0; }

NSView* findToxic (NSView* view, int depth = 0)
{
    if (view == nil || depth > 24) return nil;
    if (isToxic (view)) return view;
    for (NSView* child in [view subviews])
        if (NSView* found = findToxic (child, depth + 1)) return found;
    return nil;
}

// Liest ein Feld nur dann als Objekt, wenn es laut Laufzeit auch eines ist, und nimmt nur FLs Fensterobjekte an.
// (Fremde Klassen haben gleichnamige Felder mit ganz anderem Inhalt.)
id windowObjectIn (id holder, const char* field)
{
    Ivar ivar = class_getInstanceVariable (object_getClass (holder), field);
    const char* type = ivar != nullptr ? ivar_getTypeEncoding (ivar) : nullptr;
    if (type == nullptr || type[0] != '@') return nil;
    id object = object_getIvar (holder, ivar);
    if (object == nil || malloc_size ((const void*) object) == 0) return nil; // schon freigegeben
    return class_getInstanceVariable (object_getClass (object), "fEventHandlerData") != nullptr ? object : nil;
}

bool hasClass (id object, const char* name)
{
    for (Class c = object_getClass (object); c != nil; c = class_getSuperclass (c))
        if (strcmp (class_getName (c), name) == 0) return true;
    return false;
}

// Flaeche aus FLs Fensterbibliothek (die Klassen gibt es mehrfach, deshalb ueber den Namen)
NSView* findFlView (NSView* view, int depth = 0)
{
    if (view == nil || depth > 24) return nil;
    if (hasClass (view, "D1NSView") && windowObjectIn (view, "owner") != nil) return view;
    for (NSView* child in [view subviews])
        if (NSView* found = findFlView (child, depth + 1)) return found;
    return nil;
}

id windowObjectOf (NSWindow* w) { return hasClass (w, "CustomWindow") ? windowObjectIn (w, "wrappedObject") : nil; }

// Pascal-Empfaenger des Fensters: [0] Klasse, [2] Formular
void** handlerOf (id windowObject)
{
    if (windowObject == nil) return nullptr;
    Ivar ivar = class_getInstanceVariable (object_getClass (windowObject), "fEventHandlerData");
    return ivar == nullptr ? nullptr : *(void***) ((char*) windowObject + ivar_getOffset (ivar));
}

// Die Klasse des Empfaengers liegt in der Bibliothek, die das Fenster erzeugt hat
const void* imageOf (id windowObject, std::string* path = nullptr)
{
    void** handler = handlerOf (windowObject);
    Dl_info info {};
    if (handler == nullptr || handler[0] == nullptr || dladdr (handler[0], &info) == 0) return nullptr;
    if (path != nullptr && info.dli_fname != nullptr) *path = info.dli_fname;
    return info.dli_fbase;
}



void describe (NSWindow* w, const char* what)
{
    static int count = 0;
    if (count++ > 120) return;
    const NSRect f = w.frame;
    char text[300];
    snprintf (text, sizeof text, "%s: %s '%s' Stil %lu %.0fx%.0f %s", what, object_getClassName (w), w.title != nil ? [w.title UTF8String] : "",
              (unsigned long) w.styleMask, f.size.width, f.size.height, w.isVisible ? "sichtbar" : "versteckt");
    bridgeLog (text);
}

void release (Owner& o, bool giveBack)
{
    if (o.toxic == nil) return;
    if (giveBack && [o.toxic superview] == o.container)
    {
        [o.home addSubview: o.toxic];
        [o.toxic setFrame: o.homeFrame];
    }
    [o.toxic release];
    [o.home release];
    o.toxic = o.home = nil;
}

bool naturalScrolling (NSEvent* event)
{
    if (event.isDirectionInvertedFromDevice) return true;
    id value = [[NSUserDefaults standardUserDefaults] objectForKey: @"com.apple.swipescrolldirection"];
    return value == nil || [value boolValue];
}

// Toxic rechnet Klicks ueber das Fenster um, in dem es gerade steckt. Passt das Ereignis nicht dazu, ein passendes bauen.
NSEvent* eventFor (NSView* view, NSEvent* event, NSPoint inView)
{
    const NSPoint location = [view convertPoint: inView toView: nil];
    if (event.window == view.window && std::abs (location.x - event.locationInWindow.x) < 0.5 && std::abs (location.y - event.locationInWindow.y) < 0.5) return event;
    NSEvent* made = [NSEvent mouseEventWithType: event.type location: location modifierFlags: event.modifierFlags timestamp: event.timestamp
                                   windowNumber: view.window.windowNumber context: nil eventNumber: event.eventNumber
                                     clickCount: event.clickCount pressure: event.pressure];
    return made != nil ? made : event;
}

// Position des Klicks in Toxic. Der Halter fuellt das ganze Plugin-Fenster, von dessen oberer linker Ecke aus wird gemessen.
bool locate (NSView* view, NSEvent* event, NSPoint& p, bool& usual)
{
    const NSRect b = view.bounds;
    if (event.window == view.window)
    {
        p = [view convertPoint: event.locationInWindow fromView: nil];
        usual = NSPointInRect (p, b);
        if (usual) return true;
    }
    usual = false;
    if (event.window == nil || strstr (object_getClassName (event.window), "ServiceView") == nullptr) return false;
    const NSSize outer = [event.window contentView].frame.size;
    const CGFloat fromTop = outer.height - event.locationInWindow.y, height = b.size.height;
    p.x = b.origin.x + event.locationInWindow.x;
    p.y = b.origin.y + ([view isFlipped] ? fromTop : height - fromTop);
    return NSPointInRect (p, b);
}

NSEvent* filterMouse (NSEvent* event)
{
    static NSView* dragging = nil; // nur zum Vergleich mit eingesetzten Ansichten, nie allein benutzt
    const auto type = event.type;
    const bool down = type == NSEventTypeLeftMouseDown || type == NSEventTypeRightMouseDown;
    const bool up = type == NSEventTypeLeftMouseUp || type == NSEventTypeRightMouseUp;
    for (auto& entry : owners)
    {
        NSView* view = entry.second.toxic;
        if (view == nil || event.window == nil) continue;
        // Bei mehreren offenen Spuren muss das Fenster stimmen
        if (view.window != event.window && owners.size() > 1) continue;
        NSPoint p {};
        bool usual = false;
        const bool inside = locate (view, event, p, usual);
        if (down)
        {
            dragging = nil;
            NSView* content = [event.window contentView];
            NSView* root = [content superview] != nil ? [content superview] : content;
            NSView* hit = [root hitTest: [root convertPoint: event.locationInWindow fromView: nil]];
            const bool direct = usual && (hit == view || (hit != nil && [hit isDescendantOf: view]));
            if (! inside) continue;
            if (direct) return event;
            dragging = view;
            NSEvent* e = eventFor (view, event, p);
            if (type == NSEventTypeLeftMouseDown) [view mouseDown: e]; else [view rightMouseDown: e];
            return nil;
        }
        if (dragging != view) continue;
        NSEvent* e = eventFor (view, event, p);
        if (up) dragging = nil;
        if (type == NSEventTypeLeftMouseUp) [view mouseUp: e];
        else if (type == NSEventTypeRightMouseUp) [view rightMouseUp: e];
        else if (type == NSEventTypeLeftMouseDragged) [view mouseDragged: e];
        else [view rightMouseDragged: e];
        return nil;
    }
    return event;
}

// Regler oder Liste unter der Maus bewegen. false = dort ist nichts davon, dann entscheidet Toxic selbst.
bool scrollKnob (NSView* view, NSEvent* event)
{
    static bool looked = false;
    static knobs::Layout layout;
    static const int32_t* field = nullptr;
    if (! looked)
    {
        looked = true;
        #if defined(__arm64__)
        const auto* method = (const uint32_t*) class_getMethodImplementation (object_getClass (view), @selector (scrollWheel:));
        Dl_info info {};
        unsigned long size = 0;
        if (method != nullptr && dladdr ((const void*) method, &info) != 0 && strstr (info.dli_fname, "Toxic Biohazard") != nullptr)
            if (const auto* code = (const uint32_t*) getsectiondata ((const mach_header_64*) info.dli_fbase, "__TEXT", "__text", &size))
            {
                layout = knobs::findLayout (code, size / 4);
                field = knobs::findRootField (method);
            }
        #endif
        bridgeLog (layout.valid() && field != nullptr ? "Scrollen an Reglern bereit" : "Scrollen an Reglern: unbekannte Toxic-Fassung");
    }
    if (! layout.valid() || field == nullptr) return false;
    void* root = *(void**) ((char*) view + *field);
    if (root == nullptr) return false;
    const knobs::Hit hit = knobs::underMouse (root, layout);
    void* knob = hit.knob;
    static int told = 0;
    if (told < 12 && event.momentumPhase == NSEventPhaseNone)
    {
        ++told;
        bridgeLog ("Scrollen bei " + std::to_string (knobs::at<int> (root, 0x494)) + "/" + std::to_string (knobs::at<int> (root, 0x498)) + (knob != nullptr ? ": Regler" : hit.list != nullptr ? ": Liste" : ": nichts"));
    }
    if (hit.list != nullptr)
    {
        // Listen folgen den Fingern wie ueberall in macOS, nur Regler laufen andersherum
        knobs::scrollList (hit.list, (float) event.deltaY);
        return true;
    }
    if (knob == nullptr) return false;
    if (event.momentumPhase != NSEventPhaseNone) return true; // Nachlauf wuerde den Regler weiterdrehen
    // Voller Weg: etwa 200 Punkte am Trackpad oder 40 Rasten am Mausrad. Mit Shift fein.
    const bool shift = (event.modifierFlags & NSEventModifierFlagShift) != 0;
    double change = event.hasPreciseScrollingDeltas ? event.scrollingDeltaY * 0.005 : event.deltaY * 0.025;
    if (shift && change == 0) change = event.hasPreciseScrollingDeltas ? event.scrollingDeltaX * 0.005 : event.deltaX * 0.025; // macOS macht aus Shift + Rad eine Querbewegung
    if (naturalScrolling (event)) change = -change;
    if (shift) change *= 0.2;
    static knobs::Turner turner;
    if (change != 0) turner.scroll (knob, (float) change, event.timestamp);
    return true;
}

// Regler drehen beim Scrollen in dieselbe Richtung wie in Logic (wie bei FL Plugin Wrapper)
NSEvent* filterScroll (NSEvent* event)
{
    if (event.window == nil) return event;
    for (auto& entry : owners)
    {
        NSView* view = entry.second.toxic;
        if (view == nil || view.window != event.window
            || ! NSPointInRect ([view convertPoint: event.locationInWindow fromView: nil], view.bounds)) continue;
        // Toxic arbeitet mit der letzten gemeldeten Mausposition. Bewegungen kommen hier aber nicht an.
        [view mouseMoved: event];
        if (scrollKnob (view, event)) return nil;
        ((void (*) (id, SEL, id)) objc_msgSend) (view, @selector (scrollWheel:), event);
        return nil;
    }
    return event;
}
}

std::vector<const void*> flEngines()
{
    std::vector<const void*> result;
    for (uint32_t i = 0; i < _dyld_image_count(); ++i)
        if (const char* name = _dyld_get_image_name (i))
            if (strstr (name, "FLEngine_x64") != nullptr) result.push_back (_dyld_get_image_header (i));
    return result;
}

// Laeuft in allen Modi der Ereignisschleife, auch waehrend FL eigene Dialoge oder Menues offen hat
static void tick (CFRunLoopTimerRef, void*)
{
    std::vector<void*> all;
    for (auto& entry : owners) all.push_back (entry.first);
    for (void* owner : all) flPoll (owner);

}

void flAttach (void* owner, const void* engine)
{
    owners[owner].engine = engine;
    static bool once = false;
    if (once) return;
    once = true;
    CFRunLoopTimerRef timer = CFRunLoopTimerCreate (kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + 0.1, 0.1, 0, 0, tick, nullptr);
    CFRunLoopAddTimer (CFRunLoopGetMain(), timer, kCFRunLoopCommonModes);
    [NSEvent addLocalMonitorForEventsMatchingMask: NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp | NSEventMaskLeftMouseDragged
                                                    | NSEventMaskRightMouseDown | NSEventMaskRightMouseUp | NSEventMaskRightMouseDragged
                                          handler: ^NSEvent* (NSEvent* event) { return filterMouse (event); }];
    [NSEvent addLocalMonitorForEventsMatchingMask: NSEventMaskScrollWheel handler: ^NSEvent* (NSEvent* event) { return filterScroll (event); }];
}

void flDetach (void* owner)
{
    auto it = owners.find (owner);
    if (it == owners.end()) return;
    release (it->second, true);
    owners.erase (it);
}

void* flCreateContainer() { return [[[NSView alloc] initWithFrame: NSMakeRect (0, 0, 910, 594)] autorelease]; }

void flShowIn (void* owner, void* container)
{
    auto it = owners.find (owner);
    if (it == owners.end()) return;
    release (it->second, true);
    it->second.container = (NSView*) container;
}

FlState flPoll (void* owner)
{
    FlState state;
    auto it = owners.find (owner);
    if (it == owners.end()) return state;
    Owner& o = it->second;

    if (o.toxic != nil && [o.toxic superview] != o.container)
    {
        bridgeLog ("FL hat die Toxic-Oberflaeche zurueckgeholt");
        release (o, false);
    }

    NSView* found = nil;
    static std::set<std::pair<NSWindow*, bool>> told;
    for (NSWindow* w in [NSApp windows])
    {
        NSView* view = findToxic ([w contentView]);
        std::string path;
        const void* image = imageOf (windowObjectOf (w), &path);
        const bool fl = path.find ("FLEngine_x64") != std::string::npos;
        if (fl && view != nil && told.insert ({ w, view != nil }).second)
        {
            describe (w, "Fenster mit Toxic");
            bridgeLog ("  gehoert zu " + (path.empty() ? std::string ("?") : path) + (image == o.engine ? " (diese Instanz)" : ""));
        }
        bool mine = image != nullptr && image == o.engine;
        // Herkunft nicht erkennbar: nur dann zuordnen, wenn es keine Verwechslung geben kann
        // Nie das Plugin-Fenster von Logic: Dort sitzt Toxic inzwischen selbst, es darf weder gesperrt noch versteckt werden.
        if (! hasClass (w, "CustomWindow") || (o.container != nil && w == o.container.window)) continue;
        if (! mine && image == nullptr && view != nil && owners.size() == 1) mine = true;
        if (! mine) continue;
        if (view != nil) found = view;
        if (w.frame.size.width < 500) continue; // kleine Fenster (Menues, Hinweise) bleiben, wie sie sind
        // Durchsichtig statt versteckt: FL baut die Toxic-Oberflaeche nur auf, wenn sein Hauptfenster offen ist
        if ([w alphaValue] > 0) [w setAlphaValue: 0];
        // Das Toxic-Fenster von FL sofort ausblenden, auch wenn das Plugin-Fenster dieser Spur noch zu ist (z. B. beim
        // Duplizieren einer Spur). Durchsichtig allein reicht nicht, es war trotzdem zu sehen. Einsetzen geht auch von dort.
        if (w.isVisible && (view != nil || w == o.shell)) [w orderOut: nil];
        if (! [w ignoresMouseEvents]) [w setIgnoresMouseEvents: YES];
        if (w.isVisible && [w.title UTF8String] != nullptr && strncmp ([w.title UTF8String], "FL Studio", 9) == 0) state.mainVisible = true;
    }

    if (o.toxic == nil && found != nil && o.container != nil && [found superview] != nil)
    {
        o.toxic = [found retain];
        o.home = [[found superview] retain];
        o.homeFrame = found.frame;
        o.shell = found.window;
        [o.container addSubview: found];
        char text[120];
        snprintf (text, sizeof text, "Toxic eingesetzt, %.0fx%.0f", found.frame.size.width, found.frame.size.height);
        bridgeLog (text);
    }
    if (o.toxic != nil)
    {
        const NSRect f = o.toxic.frame;
        if (f.origin.x != 0 || f.origin.y != 0) [o.toxic setFrameOrigin: NSMakePoint (0, 0)];
        if ([o.toxic isHidden]) [o.toxic setHidden: NO];
        state.embedded = true;
        state.width = (int) f.size.width;
        state.height = (int) f.size.height;
    }
    state.found = found != nil || o.toxic != nil;
    return state;
}

// Sucht eine Funktion anhand ihres Namens in der Symboltabelle einer geladenen Bibliothek
static void* findSymbol (const void* image, const char* part)
{
    const auto* header = (const mach_header_64*) image;
    if (header == nullptr || header->magic != MH_MAGIC_64) return nullptr;
    const symtab_command* table = nullptr;
    const segment_command_64 *text = nullptr, *link = nullptr;
    const char* p = (const char*) (header + 1);
    for (uint32_t i = 0; i < header->ncmds; ++i)
    {
        const auto* command = (const load_command*) p;
        if (command->cmd == LC_SYMTAB) table = (const symtab_command*) command;
        if (command->cmd == LC_SEGMENT_64)
        {
            const auto* segment = (const segment_command_64*) command;
            if (strcmp (segment->segname, "__TEXT") == 0) text = segment;
            if (strcmp (segment->segname, "__LINKEDIT") == 0) link = segment;
        }
        p += command->cmdsize;
    }
    if (table == nullptr || text == nullptr || link == nullptr) return nullptr;
    const auto slide = (uintptr_t) header - (uintptr_t) text->vmaddr;
    const char* base = (const char*) (slide + link->vmaddr - link->fileoff);
    const auto* symbols = (const nlist_64*) (base + table->symoff);
    const char* names = base + table->stroff;
    for (uint32_t i = 0; i < table->nsyms; ++i)
        if (symbols[i].n_value != 0 && symbols[i].n_un.n_strx < table->strsize && strstr (names + symbols[i].n_un.n_strx, part) != nullptr)
            return (void*) (slide + symbols[i].n_value);
    return nullptr;
}

bool flOpen (void* bridgeView)
{
    NSView* view = findFlView ((NSView*) bridgeView);
    id windowObject = view != nil ? windowObjectIn (view, "owner") : nil;
    std::string path;
    const void* image = imageOf (windowObject, &path);
    if (image == nullptr || path.find ("vstplugin") == std::string::npos) { bridgeLog ("FL-Symbol nicht gefunden " + path); return false; }
    void* form = handlerOf (windowObject)[2];
    void* click = findSymbol (image, "TSYNTHEDITORFORM_$__$$_SHOWBTNCLICK$TOBJECT");
    if (form == nullptr || click == nullptr) { bridgeLog ("FL laesst sich nicht oeffnen"); return false; }
    bridgeLog ("Oeffne FL im Hintergrund");
    ((void (*) (void*, void*)) click) (form, nullptr);
    return true;
}

void flHideBridge (void* bridgeView)
{
    NSView* view = findFlView ((NSView*) bridgeView);
    if (view == nil) return;
    while ([view superview] != nil && [view superview] != (NSView*) bridgeView) view = [view superview];
    if ([view alphaValue] > 0) [view setAlphaValue: 0];
}

static void tree (NSView* view, int depth, int& lines)
{
    if (view == nil || depth > 6 || ++lines > 60) return;
    const NSRect f = view.frame;
    char text[200];
    snprintf (text, sizeof text, "    %*s%s %.0f,%.0f %.0fx%.0f%s", depth * 2, "", object_getClassName (view),
              f.origin.x, f.origin.y, f.size.width, f.size.height, [view isHidden] ? " versteckt" : "");
    bridgeLog (text);
    for (NSView* child in [view subviews]) tree (child, depth + 1, lines);
}

void flDescribeAll (void* owner)
{
    auto it = owners.find (owner);
    if (it == owners.end()) return;
    for (NSWindow* w in [NSApp windows])
    {
        const void* image = imageOf (windowObjectOf (w));
        char text[300];
        snprintf (text, sizeof text, "  %s '%s' %.0fx%.0f %s%s", object_getClassName (w), w.title != nil ? [w.title UTF8String] : "",
                  w.frame.size.width, w.frame.size.height, w.isVisible ? "sichtbar" : "versteckt", image != nullptr && image == it->second.engine ? "" : " (fremd)");
        bridgeLog (text);
        int lines = 0;
        tree ([w contentView], 0, lines);
    }
}

static NSData* vstData (const std::string& state, NSMutableDictionary** dictionary)
{
    id plist = [NSPropertyListSerialization propertyListWithData: [NSData dataWithBytes: state.data() length: state.size()]
                                                         options: NSPropertyListMutableContainers format: nil error: nil];
    if (! [plist isKindOfClass: [NSDictionary class]]) return nil;
    if (dictionary != nullptr) *dictionary = plist;
    id data = [plist objectForKey: @"vstdata"];
    return [data isKindOfClass: [NSData class]] ? data : nil;
}

static void putLength (std::string& s, size_t at, size_t value)
{ for (int i = 0; i < 4; ++i) s[at + (size_t) i] = (char) (value >> (24 - 8 * i)); }

std::string flCombine (const std::string& current, const std::string& start)
{
    NSMutableDictionary* dictionary = nil;
    NSData* a = vstData (current, &dictionary);
    NSData* b = vstData (start, nullptr);
    if (a == nil || b == nil) { bridgeLog ("Zustand ohne vstdata"); return {}; }
    std::string now ((const char*) [a bytes], [a length]), project ((const char*) [b bytes], [b length]);
    const size_t at = now.find ("FLhd"), from = project.find ("FLhd");
    char text[160];
    snprintf (text, sizeof text, "FL-Zustand %zu Byte, Kennung %.4s/%.4s, Projekt ab %zd", now.size(), now.c_str(), now.size() > 12 ? now.c_str() + 8 : "", (ssize_t) at);
    bridgeLog (text);
    if (at == std::string::npos || from == std::string::npos || now.size() < at + 22) return {};
    uint32_t length = 0;
    memcpy (&length, now.data() + at + 18, 4);
    const size_t end = at + 22 + length;
    std::string result = now.substr (0, at) + project.substr (from) + (end < now.size() ? now.substr (end) : std::string());
    if (result.compare (0, 4, "CcnK") == 0)
    {
        const size_t size = result.compare (8, 4, "FBCh") == 0 ? 156 : 56; // Bank oder einzelnes Programm
        if (at < size + 4) return {};
        putLength (result, 4, result.size() - 8);
        putLength (result, size, result.size() - size - 4);
    }
    [dictionary setObject: [NSData dataWithBytes: result.data() length: result.size()] forKey: @"vstdata"];
    NSData* out = [NSPropertyListSerialization dataWithPropertyList: dictionary format: NSPropertyListBinaryFormat_v1_0 options: 0 error: nil];
    return out != nil ? std::string ((const char*) [out bytes], [out length]) : std::string();
}

// ---- Regler ----------------------------------------------------------------
// Toxic ist ein "Fruity"-Plugin mit oeffentlicher Schnittstelle (FL Studio SDK): GetName und ProcessParam.
// FL hat es geladen und freigeschaltet. Hier wird nur das laufende Objekt gesucht und nach seinen Reglern gefragt.
//   [0] Funktionstabelle  [1] Kennung des Hosts  [2] Beschreibung  [3] Fenster  ... irgendwo: Zeiger auf den Host
#pragma pack(push, 4)
struct PlugInfo { int version; const char* longName; const char* shortName; int flags, numParams; };
#pragma pack(pop)

struct Search
{
    uintptr_t low = 0, high = 0; // Bereich der Toxic-Bibliothek
    void** found[32] {};
    int count = 0;
};

static bool looksLikeToxic (const Search& s, void** object)
{
    auto inside = [&s] (const void* p) { return (uintptr_t) p >= s.low && (uintptr_t) p < s.high; };
    if (! inside (object[0]) || ! inside (object[2]) || ((uintptr_t) object[0] & 7) != 0) return false;
    const auto* info = (const PlugInfo*) object[2];
    return info->version == 1 && info->numParams > 129 && info->numParams < 2000 && inside (info->longName)
        && strncasecmp (info->longName, "Toxic", 5) == 0;
}

static void visitBlocks (task_t, void* context, unsigned, vm_range_t* ranges, unsigned n)
{
    auto& s = *(Search*) context;
    for (unsigned i = 0; i < n; ++i)
        if (ranges[i].size >= 0x400 && ranges[i].size < 0x8000 && s.count < 32 && looksLikeToxic (s, (void**) ranges[i].address))
            s.found[s.count++] = (void**) ranges[i].address;
}

static kern_return_t readLocal (task_t, vm_address_t address, vm_size_t, void** out) { *out = (void*) address; return 0; }

static bool toxicImage (Search& s)
{
    for (uint32_t i = 0; i < _dyld_image_count(); ++i)
    {
        const char* name = _dyld_get_image_name (i);
        if (name == nullptr || strstr (name, "/Toxic Biohazard_x64.dylib") == nullptr) continue;
        const auto* header = (const mach_header_64*) _dyld_get_image_header (i);
        const char* p = (const char*) (header + 1);
        uintptr_t text = 0, end = 0;
        for (uint32_t k = 0; k < header->ncmds; ++k)
        {
            const auto* command = (const load_command*) p;
            if (command->cmd == LC_SEGMENT_64)
            {
                const auto* segment = (const segment_command_64*) command;
                if (strcmp (segment->segname, "__TEXT") == 0) text = (uintptr_t) segment->vmaddr;
                if (strcmp (segment->segname, "__LINKEDIT") != 0) end = std::max (end, (uintptr_t) (segment->vmaddr + segment->vmsize));
            }
            p += command->cmdsize;
        }
        s.low = (uintptr_t) header;
        s.high = (uintptr_t) header + end - text;
        return true;
    }
    return false;
}

// Jede Spur hat ihren eigenen FL-Kern. Das Plugin kennt seinen Host, und dessen Klasse liegt in genau diesem Kern.
static bool belongsTo (void** object, const void* engine)
{
    for (int i = 3; i < 0x400 / 8; ++i)
    {
        void** host = (void**) object[i];
        if (host == nullptr || ((uintptr_t) host & 7) != 0 || malloc_zone_from_ptr (host) == nullptr) continue;
        Dl_info info {};
        if (host[0] != nullptr && dladdr (host[0], &info) != 0 && info.dli_fbase == engine) return true;
    }
    // Der Host kann auch ausserhalb des normalen Speichers liegen (Pascal verwaltet eigenen)
    for (int i = 3; i < 0x400 / 8; ++i)
    {
        vm_size_t got = 0;
        void* type = nullptr;
        if (object[i] == nullptr || ((uintptr_t) object[i] & 7) != 0) continue;
        if (vm_read_overwrite (mach_task_self(), (vm_address_t) object[i], 8, (vm_address_t) &type, &got) != 0 || got != 8 || type == nullptr) continue;
        Dl_info info {};
        if (dladdr (type, &info) != 0 && info.dli_fbase == engine) return true;
    }
    return false;
}

static bool alive (const Owner& o)
{ return o.plugin != nullptr && malloc_size (o.plugin) >= 0x400 && o.plugin[0] == o.pluginType; }

static void findPlugin (Owner& o)
{
    Search s;
    if (o.engine == nullptr || ! toxicImage (s)) return;
    vm_address_t* zones = nullptr;
    unsigned count = 0;
    if (malloc_get_all_zones (mach_task_self(), readLocal, &zones, &count) != 0) return;
    for (unsigned i = 0; i < count; ++i)
    {
        auto* zone = (malloc_zone_t*) zones[i];
        if (zone == nullptr || zone->introspect == nullptr || zone->introspect->enumerator == nullptr) continue;
        if (zone->introspect->force_lock != nullptr) zone->introspect->force_lock (zone);
        zone->introspect->enumerator (mach_task_self(), &s, MALLOC_PTR_IN_USE_RANGE_TYPE, (vm_address_t) zone, readLocal, visitBlocks);
        if (zone->introspect->force_unlock != nullptr) zone->introspect->force_unlock (zone);
    }
    for (int i = 0; i < s.count; ++i)
        if (belongsTo (s.found[i], o.engine))
        {
            o.plugin = s.found[i];
            o.pluginType = s.found[i][0];
            return;
        }
}

// Zahl der eigenen Regler (danach folgen in Toxic noch 129 MIDI-Kanaele), 0 = Toxic noch nicht gefunden
int flParamCount (void* owner, bool search)
{
    auto it = owners.find (owner);
    if (it == owners.end()) return 0;
    Owner& o = it->second;
    if (! alive (o))
    {
        o.plugin = nullptr;
        if (! search) return 0;
        findPlugin (o);
        static int told = 0;
        if (told++ < 20) bridgeLog (o.plugin != nullptr ? "Regler gefunden: " + std::to_string (((const PlugInfo*) o.plugin[2])->numParams - 129) : "Regler noch nicht gefunden");
        if (o.plugin == nullptr) return 0;
    }
    return ((const PlugInfo*) o.plugin[2])->numParams - 129;
}

std::string flParamName (void* owner, int index, bool value)
{
    if (index >= flParamCount (owner, false)) return {};
    void** plugin = owners[owner].plugin;
    char text[2048] {};
    ((void (*) (void*, int, int, int, char*)) (*(void***) plugin)[4]) (plugin, value ? 1 : 0, index, 0, text);
    return text;
}

int flParamRaw (void* owner, int index)
{
    if (index >= flParamCount (owner, false)) return -1;
    void** plugin = owners[owner].plugin;
    return ((int (*) (void*, int, int, int)) (*(void***) plugin)[6]) (plugin, index, 0, 2); // REC_GetValue
}

void flParamSet (void* owner, int index, int raw)
{
    if (index >= flParamCount (owner, false)) return;
    void** plugin = owners[owner].plugin;
    ((int (*) (void*, int, int, int)) (*(void***) plugin)[6]) (plugin, index, raw, 1 | 16); // REC_UpdateValue, REC_UpdateControl
}
