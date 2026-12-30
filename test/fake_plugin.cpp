// Attrappe mit gleicher Tabellenbelegung wie FLEX
#ifndef VB
#define VB 25
#endif
#include <cstdint>
#include <cstdio>
#pragma pack(push,4)
struct Info { int s; const char* l; const char* sh; int f, n, p; } info { 1, "FAKE", "FAKE", FAKE_FLAGS, 45, 0 };
#pragma pack(pop)
struct P { void** v; intptr_t tag; Info* i; };
static void* vt[64]; static P pl { vt, 0, &info };
static void** host; static void* hostSelf; static intptr_t voice; static int dying;
static intptr_t vz() { return 0; }
static intptr_t trig(P*, void*, intptr_t t) { voice = t; dying = 0; puts ("  trigger"); return 7; }
static void rel(P*, intptr_t) { dying = 3; puts ("  release"); }
static void kil(P*, intptr_t) { voice = 0; puts ("  kill"); }
static void rnd(P*, float*, int* n)
{
    struct B { float* b; uint32_t f; } o {};
    using L = intptr_t (*)(void*, intptr_t); ((L) host[VB + 32]) (hostSelf, pl.tag);
    ((intptr_t (*)(void*, intptr_t, intptr_t, B*)) host[VB + 37]) (hostSelf, pl.tag, 0, &o);
    if (voice) for (int k = 0; k < *n * 2; ++k) o.b[k] = .25f;
    ((L) host[VB + 33]) (hostSelf, pl.tag);
    if (voice && dying && --dying == 0) ((intptr_t (*)(void*, intptr_t, intptr_t)) host[VB + 5]) (hostSelf, voice, 1);
}
struct S { virtual int q(const void*, void**); virtual int a(); virtual int r();
    virtual int Read(void*, uint32_t, uint32_t*); virtual int Write(const void*, uint32_t, uint32_t*); };
static char preset[8] = "DEFAULT";
static int val[256];
static void state(P*, S* s, int save)
{
    uint32_t n = 0;
    if (save) { s->Write(preset, 8, &n); s->Write(val, sizeof val, &n); } else { s->Read(preset, 8, &n); s->Read(val, sizeof val, &n); printf("  geladen: %s\n", preset); }
}
static intptr_t sideId; struct IB { float* b; uint32_t f; };
static void eff(P*, float* s, float* d, int n) { IB i {}; if (sideId) ((intptr_t (*)(void*, intptr_t, intptr_t, IB*)) host[VB + 36]) (hostSelf, pl.tag, sideId, &i); for (int k = 0; k < n * 2; ++k) d[k] = i.b ? i.b[k] : s[k] * .5f; }
static intptr_t disp(P*, intptr_t id, intptr_t, intptr_t) { if (id == 25) { auto ask = (intptr_t (*)(void*, intptr_t, intptr_t, intptr_t, intptr_t)) host[VB]; const auto c = ask (hostSelf, pl.tag, 50, 0, 0); sideId = 0; for (intptr_t x = -c; x <= c; ++x) { char n[0x220] {}; if (ask (hostSelf, pl.tag, 110, x, (intptr_t) n)) sideId = *(int64_t*) (n + 0x208); } printf ("  Eingaenge %d, Kennung %d\n", (int) c, (int) sideId); } return 0; }
static void tick(P*) {}
static int pp(P*, int i, int v, int fl)
{
    int r = (fl & 32) ? (int) ((long long) v * 1000 / (1 << 30)) : v;
    if (fl & 1) { val[i] = r; ((void (*)(void*, intptr_t, int, int)) host[VB + 1]) (hostSelf, pl.tag, i, r); }
    return (fl & 2) ? val[i] : r;
}
static void gn(P*, int sec, int i, int v, char* out) { if (sec == 0) snprintf (out, 32, "^b^aKnopf %d", i); else snprintf (out, 32, "%d Stk", v); }
extern "C" void fakeTurnKnob (int i, int v) { val[i] = v; ((void (*)(void*, intptr_t, int, int)) host[VB + 1]) (hostSelf, pl.tag, i, v); }
extern "C" void fakeSetPreset(const char* p) { snprintf(preset, 8, "%s", p); }
extern "C" P* CreatePlugInstance (void** h, intptr_t t)
{
    host = (void**) *h; hostSelf = h;
    for (auto& x : vt) x = (void*) &vz;
    vt[VB + 1] = (void*) &disp; vt[VB + 3] = (void*) &state; vt[VB + 4] = (void*) &gn; vt[VB + 6] = (void*) &pp; vt[VB + 7] = (void*) &eff; vt[VB + 14] = (void*) &tick; vt[VB + 8] = (void*) &rnd; vt[VB + 9] = (void*) &trig; vt[VB + 10] = (void*) &rel; vt[VB + 11] = (void*) &kil;
    pl.tag = t; return &pl;
}
