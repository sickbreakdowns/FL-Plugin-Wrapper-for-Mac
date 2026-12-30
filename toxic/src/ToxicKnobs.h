// Scrollen auf den Drehreglern und Listen von Toxic Biohazard.
// Toxic selbst scrollt nur Listen, an Reglern verwirft es das Mausrad. Deshalb wird hier der Regler unter der Maus
// gesucht und so verstellt, wie Toxic es beim Ziehen selbst macht: anfassen, Wert melden, neu zeichnen, loslassen.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace knobs
{
// Wo in "Toxic Biohazard_x64.dylib" (arm64) die Zieh-Funktion der Regler liegt. Das aendert sich mit jeder FL-Fassung,
// deshalb wird sie an ihrem Anfang erkannt. Findet sich nichts Eindeutiges, bleibt das Scrollen an Reglern aus.
struct Layout
{
    uintptr_t drag = 0, dragWithValue = 0, listScroll = 0;
    bool valid() const { return drag != 0; }
};

inline Layout findLayout (const uint32_t* code, size_t words)
{
    static const uint32_t plain[] = { 0x6dbc23e9, 0xa90157f6, 0xa9024ff4, 0xa9037bfd, 0x9100c3fd, 0xaa0003f3, 0xf9400008, 0xf940b508,
                                      0xd63f0100, 0xaa0003f4, 0 /* Sprung */, 0xbd417260, 0xb9418668 };
    static const uint32_t shown[] = { 0x6dbd23e9, 0xa9014ff4, 0xa9027bfd, 0x910083fd, 0xaa0003f3, 0xf9400008, 0xf9401908, 0xd63f0100,
                                      0x1e204008, 0xaa1303e0 }; // danach Aufruf der ersten Funktion
    Layout l;
    int hits = 0;
    for (size_t i = 0; i + 13 <= words; ++i)
    {
        size_t k = 0;
        while (k < 13 && (plain[k] == 0 || code[i + k] == plain[k])) ++k;
        if (k == 13) { l.drag = (uintptr_t) (code + i); ++hits; }
    }
    if (hits != 1) return {};
    for (size_t i = 0; i + 11 <= words; ++i)
    {
        if (memcmp (code + i, shown, sizeof (shown)) != 0 || (code[i + 10] >> 26) != 0x25) continue;
        const int64_t distance = ((int32_t) (code[i + 10] << 6) >> 6) * (int64_t) 4;
        if ((uintptr_t) (code + i + 10) + (uintptr_t) distance == l.drag) l.dragWithValue = (uintptr_t) (code + i);
    }
    // Scroll-Funktion der Listen
    static const uint32_t list[] = { 0x6dbd23e9, 0xa9014ff4, 0xa9027bfd, 0x910083fd, 0x1e204028, 0xaa0003f3, 0xf9411c08, 0xb40000c8, 0xf9400268, 0xf940b508, 0xaa1303e0, 0xd63f0100, 0x34000560, 0xf9400268, 0xf9405908, 0xaa1303e0, 0xd63f0100, 0x340004c0, 0x39482268, 0x34000468 };
    hits = 0;
    for (size_t i = 0; i + 20 <= words; ++i)
        if (memcmp (code + i, list, sizeof (list)) == 0) { l.listScroll = (uintptr_t) (code + i); ++hits; }
    if (hits != 1) l.listScroll = 0;
    return l;
}

// scrollWheel: holt die Oberflaeche aus einem Feld der Ansicht: adrp x8 / ldrsw x8, [x8, #n]. Liefert die Adresse der Feldposition.
inline const int32_t* findRootField (const uint32_t* method)
{
    for (int i = 0; i < 60; ++i)
    {
        const uint32_t a = method[i], b = method[i + 1];
        if (a == 0xd65f03c0) break; // Ende der Funktion
        if ((a & 0x9f000000) != 0x90000000 || (b & 0xffc00000) != 0xb9800000 || ((b >> 5) & 31) != (a & 31)) continue;
        const int64_t pages = ((int32_t) ((((a >> 5) & 0x7ffff) << 2 | ((a >> 29) & 3)) << 11)) >> 11;
        return (const int32_t*) (((uintptr_t) (method + i) & ~(uintptr_t) 4095) + (uintptr_t) (pages * 4096) + ((b >> 10) & 0xfff) * 4);
    }
    return nullptr;
}

inline void* const* table (void* object) { return *(void* const**) object; }
template <typename R, typename... A> R call (void* object, int slot, A... args)
{ return ((R (*) (void*, A...)) table (object)[slot / 8]) (object, args...); }
template <typename T> T& at (void* object, int offset) { return *(T*) ((char*) object + offset); }

inline bool isKnob (void* control, const Layout& layout)
{
    const auto drag = (uintptr_t) table (control)[0x138 / 8];
    return drag == layout.drag || (layout.dragWithValue != 0 && drag == layout.dragWithValue);
}

inline bool isList (void* control, const Layout& layout)
{ return layout.listScroll != 0 && (uintptr_t) table (control)[0x140 / 8] == layout.listScroll; }

struct Hit { void* knob = nullptr; void* list = nullptr; };

// Element an der zuletzt gemeldeten Mausposition, gleiche Suche wie in Toxic. Verdeckt etwas den Regler, gibt es keinen.
inline Hit inGroup (void* group, int x, int y, const Layout& layout)
{
    Hit hit;
    if (call<int> (group, 0x40) & 1) return hit; // ausgeblendet
    bool first = true;
    int guard = 0;
    for (void* c = call<void*> (group, 0x90); c != nullptr && ++guard < 5000; c = at<void*> (c, 0x30))
    {
        const int* r = &at<int> (c, 0x14); // x, y, Breite, Hoehe
        if (x < r[0] || y < r[1] || x >= r[0] + r[2] || y >= r[1] + r[3] || (call<int> (c, 0xd0) & 1)) continue;
        if (first && isKnob (c, layout)) { hit.knob = c; return hit; }
        if (isList (c, layout)) { hit.list = c; return hit; }
        first = false;
    }
    return hit;
}

inline Hit underMouse (void* root, const Layout& layout)
{
    const int x = at<int> (root, 0x494), y = at<int> (root, 0x498);
    int guard = 0;
    // Aufgeklapptes Menue oder gerade gezogener Regler: Toxic selbst entscheiden lassen
    for (void* g = at<void*> (root, 0x468); g != nullptr && ++guard < 1000; g = at<void*> (g, 8))
        if ((call<int> (g, 0x40) & 1) == 0 && call<void*> (g, 0x60) != nullptr) return {};
    if (void* front = at<void*> (root, 0x478)) // offener Dialog
        if (! (call<int> (front, 0x40) & 1)) return inGroup (front, x, y, layout);
    guard = 0;
    for (void* g = at<void*> (root, 0x468); g != nullptr && ++guard < 1000; g = at<void*> (g, 8))
    {
        const Hit hit = inGroup (g, x, y, layout);
        if (hit.knob != nullptr || hit.list != nullptr) return hit;
    }
    return {};
}

// Toxic scrollt nur die zuletzt angeklickte Liste. Hier dieselbe Rechnung fuer die Liste unter der Maus,
// ohne Auswahl oder aktive Liste zu veraendern.
inline void scrollList (void* list, float lines)
{
    if (at<char> (list, 0x208) == 0) return; // passt ganz hinein
    float& top = at<float> (list, 0x20c);
    const int before = (int) top, last = std::max (0, at<int> (list, 0x200) - at<int> (list, 0x210));
    top = std::min ((float) last, std::max (0.0f, top - lines));
    if ((int) top == before) return;
    call<void> (list, 0x200);
    call<void> (list, 0xe8);
}

inline void turn (void* knob, float value)
{
    value = std::min (1.0f, std::max (0.0f, value));
    if (value == call<float> (knob, 0x30)) return;
    if (call<int> (knob, 0x108) == 0) return;     // anfassen
    if (call<int> (knob, 0x118, value) != 0)       // Wert melden
    {
        call<void> (knob, 0x20, value);
        call<void> (knob, 0xe0);
        call<void> (knob, 0xe8);
    }
    call<void> (knob, 0x110);                               // loslassen
}

// Kleine Bewegungen aufsammeln, damit auch Regler mit groben Stufen weiterkommen
struct Turner
{
    void* knob = nullptr;
    double last = 0;
    float value = 0;
    void scroll (void* k, float change, double now)
    {
        if (k != knob || now - last > 0.4) value = call<float> (k, 0x30);
        knob = k; last = now;
        value = std::min (1.0f, std::max (0.0f, value + change));
        turn (k, value);
    }
};
}
