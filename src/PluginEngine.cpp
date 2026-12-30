// FLEX (Image-Line) als Instrument hosten, macOS. Ordnerlogik und Ablauf nach Fruitcase.
// Die Lizenzfrage des Plugins wird nur mit 0 beantwortet, nie vorgetaeuscht.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "PluginEngine.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <set>
#include <utility>
#include <chrono>
#include <thread>
#include <vector>
#include <dlfcn.h>
#include <fnmatch.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

// Free Pascal: die virtuellen Funktionen beginnen 25 Plaetze nach dem Tabellenanfang
constexpr int BASE = 25;
constexpr int kMaxParams = 4096;
// Neuere Einbindungen benutzen statt eines Mutex die Sperre aus Fruitcase (siehe Gate)
constexpr bool kGate = FPW_GATE != 0;
constexpr int kVoices = 128;
// Je Plugin beim Bauen gesetzt (CMakeLists.txt)
const std::string kName = FPW_NAME;
constexpr bool kEffect = FPW_EFFECT != 0;
#ifndef FPW_SIDECHAIN
#define FPW_SIDECHAIN 0
#endif
constexpr bool kSidechain = FPW_SIDECHAIN != 0; // Plugin fragt den Host nach weiteren Eingaengen
const std::string kFolder = kEffect ? "Effects/" : "Generators/";
const bool kIsFlex = kName == "FLEX";
const bool kIsBass = kName == "Transistor Bass"; // braucht eigene Behandlung (nach Fruitcase)
constexpr int kWantNewTick = 1 << 5, kNewVoiceParams = 1 << 21;
std::string flDir;

// Neueste FL-Studio-Installation in /Applications (nach der Zahl im Namen)
std::string findFl()
{
    namespace fs = std::filesystem;
    std::string best;
    int bestNumber = -1;
    std::error_code ec;
    for (fs::directory_iterator it("/Applications", ec), end; !ec && it != end; it.increment(ec))
    {
        const std::string name = it->path().filename().string();
        if (name.rfind("FL Studio", 0) != 0 || it->path().extension() != ".app") continue;
        const std::string dir = it->path().string() + "/Contents/Resources/FL/";
        std::error_code e2;
        if (!fs::is_directory(dir + "Plugins/Fruity", e2)) continue;
        const int number = name.size() > 10 ? atoi(name.c_str() + 10) : 0;
        if (number > bestNumber) { bestNumber = number; best = dir; }
    }
    return best.empty() ? "/Applications/FL Studio 2026.app/Contents/Resources/FL/" : best;
}
std::string pluginLib, sharedDir, userDir, testDir;
bool newFlex = false;

void logLine(const std::string& s)
{
    const char* home = getenv("HOME");
    if (!home) return;
    if (FILE* f = fopen((std::string(home) + "/Library/Logs/FL Plugin Wrapper.log").c_str(), "a"))
    { fprintf(f, "[%s] %s\n", kName.c_str(), s.c_str()); fclose(f); }
}

intptr_t zero() { return 0; }
void* nullTable[128];
struct Obj { void** vtbl; char pad[512]; };
Obj pathObject;

bool exists(const std::string& p) { struct stat s; return stat(p.c_str(), &s) == 0; }

// ---- Pfadverwaltung -------------------------------------------------------
// Ordner der Werks- und eigenen Presets (Pfad 1011)
static std::string presetDir(int flag, std::string extra)
{
    std::replace(extra.begin(), extra.end(), '\\', '/');
    const std::string factory = flDir + "Data/Patches/Plugin presets/" + extra;
    const std::string user = userDir + "FL Studio/Presets/Plugin presets/" + extra;
    if (flag != 1 && flag != 2 && exists(user)) return user;
    if (flag != 0 && flag != 2 && exists(factory)) return factory;
    return {};
}
static intptr_t answerPath(int id, int flag, const char* extraIn, char* out)
{
    std::string extra = extraIn ? extraIn : "", a;
    std::replace(extra.begin(), extra.end(), '\\', '/');
    if (id == 0x421) newFlex = true;
    else if (id == 0x415) {
        if (extra.empty()) {
            a = flag == 1 ? flDir + "Data/Patches/Packs/" : userDir;
            if (newFlex) a += "FLEX/Packs/";
        } else {
            for (const std::string& root : { userDir, flDir + "Data/Patches/Packs/" })
                for (const char* sub : { "", "FLEX/Packs/" })
                    if (a.empty() && exists(root + sub + extra)) a = root + sub + extra;
        }
    }
    else if (id == 0x3fc) a = flDir + "Plugins/Fruity/Generators/" + extra;
    else if (id == 0x3fb) a = flDir + "Plugins/Fruity/Effects/" + extra;
    else if (id == 0x3fd) a = flDir + "System/Internet/" + extra;
    else if (id == 0x40f) a = testDir + extra;
    else if (id == 0x3f3) a = presetDir(flag, extra);
    else if (id == 0x42b) { a = userDir + "FL Studio/" + extra; if (!exists(a)) a.clear(); }
    if (a.empty()) { static std::set<int> told; if (told.insert(id).second) logLine("Pfad ohne Antwort: " + std::to_string(id) + " " + extra); }
    if (a.empty() || a.size() >= 1024 || !out) return 0;
    strcpy(out, a.c_str());
    return 1;
}
// Pfad-Funktion 3: alle passenden Dateien an das Plugin melden
static intptr_t enumFiles(void*, intptr_t id, const char* sub, const char* mask, intptr_t, void* cb, int a7, int flags)
{
    namespace fs = std::filesystem;
    if ((int)id != 0x3f3 || !cb) return 0;
    std::string folder = presetDir(a7 == 1 ? 0 : a7 == 2 ? 1 : a7 == 4 ? 2 : -1, sub ? sub : "");
    if (folder.empty()) { static int none = 0; if (none++ < 16) logLine(std::string("Preset-Liste: kein Ordner fuer '") + (sub ? sub : "") + "', " + (mask ? mask : "") + ", Ort " + std::to_string(a7)); return 0; }
    if (folder.back() != '/') folder += '/';
    const std::string pattern = mask && *mask ? mask : "*";
    std::vector<std::string> files;
    std::error_code ec;
    auto consider = [&](const fs::directory_entry& e) {
        std::error_code e2;
        if (e.is_regular_file(e2) && fnmatch(pattern.c_str(), e.path().filename().c_str(), FNM_CASEFOLD) == 0)
            files.push_back(e.path().string());
    };
    if (flags & 0x08) for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) consider(*it);
    else              for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) consider(*it);
    std::sort(files.begin(), files.end(), [](const std::string& a, const std::string& b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });

    // Rueckruf: erste eigene virtuelle Methode des Objekts. Pascal-Klassen beginnen wie das Plugin erst bei BASE
    void** vtbl = *reinterpret_cast<void***>(cb);
    Dl_info info;
    const int at = dladdr(vtbl[0], &info) ? 0 : 25;
    if (at != 0 && !dladdr(vtbl[at], &info)) { logLine("Preset-Liste: Rueckruf nicht erkannt"); return 0; }
    auto onFile = reinterpret_cast<void (*)(void*, void*, const char*, const char*, int, double, void*)>(vtbl[at]);
    static int told = 0;
    if (told < 16) { ++told; logLine("Preset-Liste: " + std::to_string(files.size()) + " x " + pattern + " in " + folder + ", Ort " + std::to_string(a7) + ", Rueckruf " + std::to_string(at)); }
    // Zweites Argument: der Ort (0 Benutzer, 1 Werk, 2 ...), aus dem die Datei stammt.
    // Die Pascal-Plugins haben ihn bisher nicht gebraucht.
    const intptr_t place = at == 0 ? (a7 == 2 ? 1 : a7 == 4 ? 2 : 0) : 0;
    for (const auto& full : files)
    {
        const auto cut = full.find_last_of('/');
        const std::string dir = full.substr(0, cut + 1), name = full.substr(cut + 1);
        struct stat st {};
        const double when = stat(full.c_str(), &st) == 0 ? st.st_mtime / 86400.0 + 25569.0 : 0.0; // Delphi TDateTime
        onFile(cb, (void*)place, name.c_str(), dir.c_str(), 0x80, when, nullptr);
    }
    return 0;
}
static intptr_t path0(void*, intptr_t id, intptr_t flag, char* out)
{ return answerPath((int)id, (int)(flag & 0xff), nullptr, out); }
static intptr_t path6(void*, intptr_t id, const char* extra, intptr_t flag, intptr_t, char* out)
{ return answerPath((int)id, (int)flag, extra, out); }
template <int N> static intptr_t pathSlot(void*, intptr_t a, intptr_t b)
{ logLine("unbekannte Pfad-Funktion " + std::to_string(N) + " (" + std::to_string((long)a) + ")"); (void)b; return 0; }
static void* pathTable[32];
template <int... I> static void fillPath(std::integer_sequence<int, I...>) { ((pathTable[I] = (void*)&pathSlot<I>), ...); }

// ---- Datenstrom fuer das Preset ------------------------------------------
struct Stream {
    virtual int QueryInterface(const void*, void** o) { if (o) *o = nullptr; return (int)0x80004002; }
    virtual int AddRef() { return 2; }
    virtual int Release() { return 1; }
    virtual int Read(void* p, uint32_t n, uint32_t* got) {
        uint32_t k = (uint32_t)std::min<size_t>(n, data.size() - std::min(pos, data.size()));
        if (k) memcpy(p, data.data() + pos, k);
        pos += k; if (got) *got = k; return k == n ? 0 : 1;
    }
    virtual int Write(const void* p, uint32_t n, uint32_t* done) {
        if (pos + n > data.size()) data.resize(pos + n);
        if (n) memcpy(data.data() + pos, p, n);
        pos += n; if (done) *done = n; return 0;
    }
    virtual int Seek(int64_t move, uint32_t origin, uint64_t* now) {
        int64_t p = (origin == 0 ? 0 : origin == 1 ? (int64_t)pos : (int64_t)data.size()) + move;
        if (p < 0) return (int)0x80030001;
        pos = (size_t)p; if (now) *now = pos; return 0;
    }
    virtual int SetSize(uint64_t n) { data.resize((size_t)n); return 0; }
    virtual int CopyTo(Stream*, uint64_t, uint64_t*, uint64_t*) { return (int)0x80004001; }
    virtual int Commit(uint32_t) { return 0; }
    virtual int Revert() { return (int)0x80004001; }
    virtual int LockRegion(uint64_t, uint64_t, uint32_t) { return (int)0x80004001; }
    virtual int UnlockRegion(uint64_t, uint64_t, uint32_t) { return (int)0x80004001; }
    virtual int Stat(void* st, uint32_t) {
        // STATSTG: Name(8), Typ(4), Luecke(4), Groesse(8), Rest
        memset(st, 0, 72);
        *(uint32_t*)((char*)st + 8) = 2; *(uint64_t*)((char*)st + 16) = data.size(); return 0;
    }
    virtual int Clone(Stream**) { return (int)0x80004001; }
    std::vector<uint8_t> data; size_t pos = 0;
};

// Plugin-Zustand (Ereignis 213) aus einer .fst-Datei holen
static std::vector<uint8_t> presetData(const std::string& file)
{
    std::vector<uint8_t> b;
    if (FILE* f = fopen(file.c_str(), "rb")) { int c; while ((c = fgetc(f)) != EOF) b.push_back((uint8_t)c); fclose(f); }
    size_t o = 22; // FLhd (14 Byte) + FLdt-Kopf (8 Byte)
    while (o < b.size()) {
        int id = b[o++];
        size_t len = id < 64 ? 1 : id < 128 ? 2 : id < 192 ? 4 : 0;
        if (id >= 192) for (int shift = 0; o < b.size(); shift += 7) { uint8_t c = b[o++]; len |= (size_t)(c & 127) << shift; if (!(c & 128)) break; }
        if (o + len > b.size()) break;
        if (id == 213) return { b.begin() + o, b.begin() + o + len };
        o += len;
    }
    return {};
}

// Sperre fuer LockMix, LockPlugin und SuspendOutput, nach Fruitcase: Harmor sperrt in einem Thread und gibt
// in einem anderen frei, das vertraegt kein Mutex. Solange gesperrt ist, rechnet der Audio-Thread nicht.
thread_local bool inRender = false;
struct Gate
{
    std::atomic<int> holds { 0 }, rendering { 0 };
    void lock()
    {
        ++holds;
        if (inRender) return;
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
        while (rendering > 0 && std::chrono::steady_clock::now() < end) std::this_thread::yield();
    }
    void unlock() { int v = holds; while (v > 0 && !holds.compare_exchange_weak(v, v - 1)) {} }
    bool begin()
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
        for (;;)
        {
            if (holds == 0)
            {
                ++rendering;
                if (holds == 0) return true;
                --rendering;
            }
            if (std::chrono::steady_clock::now() >= end) return false;
            std::this_thread::yield();
        }
    }
    void end() { --rendering; }
};
Gate mixGate;                  // fuer alle Instanzen
std::atomic<double> songTick { 0.0 };
thread_local float* currentBlock = nullptr;

struct Host { void** vtbl; int version, flags; intptr_t appHandle; void* waveTables[10]; void* tempBuffers[4]; int reserved[30]; };
#pragma pack(push, 4)
struct Info { int sdk; const char* longName; const char* shortName; int flags, numParams, defPoly; };
#pragma pack(pop)
struct Plugin { void** vtbl; intptr_t hostTag; Info* info; void* editorHandle; };

struct Level { float pan, vol, pitch, fcut, fres; };
struct VoiceParams { Level init, final; };
struct LevelOld { int pan; float vol; int pitch; float fcut, fres; };
struct VoiceParamsOld { LevelOld init, final; };
struct Voice {
    union { VoiceParams params {}; VoiceParamsOld old; };
    intptr_t handle = 0;
    int note = -1;
    bool used = false, released = false, held = false;
    std::atomic<bool> killRequested { false };
    uint64_t age = 0;
};
struct TimeSig { int stepsPerBar, stepsPerBeat, ppq; };
struct IOBuffer { void* buffer; uint32_t flags; };
// FHD_GetInName in neueren Plugins (110): Name, Kurzname, Farbe, Index, dahinter die Kennung fuer GetInBuffer. Nach Fruitcase.
#pragma pack(push, 1)
struct InputName { char name[256], shortName[256]; int color, index; int64_t id; };
#pragma pack(pop)
static_assert(sizeof(InputName) == 0x210, "InputName");
struct FPTime { double t, t2; };

// Kennung je Instanz. Beginnt wie ein leeres Objekt, weil manche Plugins darauf Methoden aufrufen.
struct Tag { Obj null; PluginEngine::Impl* owner; };

template <class F> F fn(Plugin* p, int n) { return reinterpret_cast<F>(p->vtbl[BASE + n]); }
intptr_t bits(float f) { int32_t i; memcpy(&i, &f, 4); return i; }

} // namespace

struct PluginEngine::Impl
{
    Plugin* plugin = nullptr;
    Tag tag {};
    std::recursive_mutex mutex;
    std::array<Voice, kVoices> voices;
    std::vector<float> block, side;         // side: Sidechain zum gerade berechneten Stueck
    std::atomic<int> sideInputs { 0 };      // dem Plugin gemeldete weitere Eingaenge
    bool sideFilled = false;
    uint64_t clock = 0;
    int rate = 44100, maxBlock = 512;
    double tempo = 0.0;
    float bend = 0.0f;
    bool pedal = false;
    std::string status = kName + " is starting ...";
    int flags = 0;
    std::atomic<int> latency { 0 };
    double ppq = 0.0, samplesToTick = 0.0;
    bool playing = false;
    std::vector<uint8_t> initialState;
    std::array<std::atomic<bool>, kMaxParams> changed {};
    std::atomic<int> numParams { -1 };      // vom Plugin geaenderte Anzahl
    std::atomic<bool> editorOpened { false };
    Gate gate;
    std::mutex queueLock;
    std::vector<intptr_t> messages;         // PlugMsg_Delayed
    std::vector<std::pair<int, float>> keys; // Klaviertasten im Plugin-Fenster: Note, Anschlag (0 = los)
    int paramCount() const { return plugin ? std::clamp(numParams >= 0 ? numParams.load() : plugin->info->numParams, 0, kMaxParams) : 0; }
    std::atomic<int> generation { 0 }, names { 0 };
    bool writing = false;
    int fromMidiMax = 1 << 30;
    int processParam(int index, int value, int recFlags)
    { return fn<int (*)(Plugin*, int, int, int)>(plugin, 6)(plugin, index, value, recFlags); }
    void getName(int section, int index, int value, char* out)
    { fn<void (*)(Plugin*, int, int, int, char*)>(plugin, 4)(plugin, section, index, value, out); }
    bool paramIsFloat(int index)
    { return (fn<intptr_t (*)(Plugin*, intptr_t, intptr_t, intptr_t)>(plugin, 1)(plugin, 26, index, 0) & 2) != 0; }
    bool hasParam(int index) const { return plugin && index >= 0 && index < paramCount(); }
    // Aeltere Plugins erwarten Werte bis 65536 statt 2^30
    void detectScale()
    {
        int seen = 0, old = 0;
        for (int i = 0; hasParam(i) && seen < 16; ++i)
        {
            if (paramIsFloat(i)) continue;
            const int lo = processParam(i, 0, 32), mid = processParam(i, 1 << 16, 32), hi = processParam(i, 1 << 30, 32);
            if (hi == lo) continue;
            ++seen;
            if (mid > lo && hi < lo) ++old;
        }
        if (seen > 0 && old == seen) { fromMidiMax = 1 << 16; logLine("Alte Regler-Skala"); }
    }
    double samplesPerTick() const { return rate * 60.0 / ((tempo > 0 ? tempo : 120.0) * 96.0); }

    void send(intptr_t id, intptr_t index, intptr_t value)
    { fn<intptr_t (*)(Plugin*, intptr_t, intptr_t, intptr_t)>(plugin, 1)(plugin, id, index, value); }
    void event(int id, int value, int flags)
    { fn<int (*)(Plugin*, int, int, int)>(plugin, 5)(plugin, id, value, flags); }
    void release(Voice& v)
    {
        if (v.released) return;
        v.released = true;
        fn<void (*)(Plugin*, intptr_t)>(plugin, 10)(plugin, v.handle);
    }
    void kill(Voice& v)
    {
        release(v);
        fn<void (*)(Plugin*, intptr_t)>(plugin, 11)(plugin, v.handle);
        v.used = false;
    }
    void configure()
    {
        static TimeSig sig = { 16, 4, 96 };
        send(4, 0, rate);
        send(3, 0, maxBlock);
        samplesToTick = 0.0;
        tempo = 0.0;
        if (kIsBass)
        {
            sendTempo(120.0);
            send(1, 0, 0);
            send(11, 0, 1);
            send(2, 0, 0);  // FPD_Flush
            send(40, 0, 0); // FPD_PluginLoaded
            return;
        }
        send(17, 0, 0);
        send(14, 0, (intptr_t)&sig);
        sendTempo(120.0);
        if (!kEffect) event(1, 0, 0); // ohne Stimmenbegrenzung
        if (kIsFlex) event(3, 127, (int)bits(1.0f));
        send(1, 0, 0);
        send(11, 0, 1);
        if (kEffect) send(25, 0, 0); // FPD_RoutingChanged
    }
    void sendTempo(double bpm)
    {
        if (bpm <= 0.0 || std::abs(bpm - tempo) < 0.001) return;
        tempo = bpm;
        if (kIsBass) send(20, 0, bits((float)samplesPerTick()));
        event(0, (int)bits((float)bpm), (int)std::lround(rate * 60.0 / (bpm * 96.0)));
    }
};

namespace {

std::recursive_mutex mixMutex;

PluginEngine::Impl* owner(intptr_t sender) { return sender ? reinterpret_cast<Tag*>(sender)->owner : nullptr; }
// Namen in FL beginnen mit Kuerzeln fuer die Hinweisleiste ("^b^aCutoff", "^^M^Mute"). Nach Fruitcase.
std::string cleanName(const std::string& raw)
{
    size_t i = 0;
    while (i + 1 < raw.size() && raw[i] == '^')
    {
        const char c = raw[i + 1];
        if (c == '^')
        {
            const auto end = raw.find('^', i + 2);
            if (end == std::string::npos) break;
            i = end + 1;
        }
        else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) i += 2;
        else break;
    }
    std::string s;
    for (; i < raw.size(); ++i) if ((unsigned char)raw[i] >= 0x20 && raw[i] != 0x7f) s += raw[i];
    const auto first = s.find_first_not_of(' ');
    return first == std::string::npos ? std::string() : s.substr(first, s.find_last_not_of(' ') - first + 1);
}
intptr_t paramChanged(void*, intptr_t sender, int index, int)
{
    if (auto* o = owner(sender)) if (!o->writing && index >= 0 && index < kMaxParams) o->changed[(size_t)index] = true;
    return 0;
}
intptr_t voiceKill(void*, intptr_t voiceTag, intptr_t)
{ if (voiceTag) reinterpret_cast<Voice*>(voiceTag)->killRequested = true; return 0; }
intptr_t lockMix(void*) { if (kGate) mixGate.lock(); else mixMutex.lock(); return 0; }
intptr_t unlockMix(void*) { if (kGate) mixGate.unlock(); else mixMutex.unlock(); return 0; }
intptr_t suspend(void*, intptr_t sender) { if (auto* o = owner(sender)) o->gate.lock(); return 0; }
intptr_t resume(void*, intptr_t sender) { if (auto* o = owner(sender)) o->gate.unlock(); return 0; }
intptr_t lockPlugin(void*, intptr_t sender) { if (auto* o = owner(sender)) { if (kGate) o->gate.lock(); else o->mutex.lock(); } return 0; }
intptr_t unlockPlugin(void*, intptr_t sender) { if (auto* o = owner(sender)) { if (kGate) o->gate.unlock(); else o->mutex.unlock(); } return 0; }
intptr_t getOutBuffer(void*, intptr_t sender, intptr_t, IOBuffer* b)
{
    auto* o = owner(sender);
    if (b) { b->buffer = o ? o->block.data() : nullptr; b->flags = 0; }
    return 0;
}
intptr_t getInBuffer(void*, intptr_t sender, intptr_t index, IOBuffer* b)
{
    auto* o = owner(sender);
    // Ohne Quelle nullptr statt Stille: Vocodex wuerde einen stummen Eingang fuer einen echten halten
    const bool filled = kSidechain && o && index == 1 && o->sideFilled;
    if (b) { b->buffer = filled ? o->side.data() : nullptr; b->flags = filled ? 1 : 0; } // IO_Filled
    return 0;
}
void* getMixBuffer(void*, int n) { return n == 0 ? currentBlock : nullptr; }
template <int channels> intptr_t addWave(void*, const float* s, float* d, int n, float lv, float rv, float* lastL, float* lastR)
{
    if (s && d && n > 0)
    {
        const float dl = (lv - *lastL) / n, dr = (rv - *lastR) / n;
        for (int i = 0; i < n; ++i)
        {
            *lastL += dl; *lastR += dr;
            d[2 * i] += s[channels * i] * *lastL;
            d[2 * i + 1] += s[channels * i + channels - 1] * *lastR;
        }
    }
    *lastL = lv; *lastR = rv;
    return 0;
}
intptr_t plugMsgDelayed(void*, intptr_t sender, intptr_t msg)
{
    if (auto* o = owner(sender)) { std::lock_guard<std::mutex> g(o->queueLock); if (o->messages.size() < 1024) o->messages.push_back(msg); }
    return 0;
}
int voiceQuery(void*, intptr_t voiceTag, intptr_t id, intptr_t, intptr_t)
{
    const auto* v = reinterpret_cast<const Voice*>(voiceTag);
    if (id == 1) return -1;                                          // Laenge unbekannt
    if (id == 3) return (int)bits(v ? v->params.init.vol : 0.0f);    // Anschlag (vol liegt in beiden Fassungen gleich)
    if (id == 4) return (int)bits(0.5f);
    if (id == 5) return (int)bits(1.0f);
    return 0;
}
void pushKey(PluginEngine::Impl* o, intptr_t index, intptr_t velocity)
{
    const int note = (int)(index & 0xffff);
    if (!o || kIsBass || kEffect || note > 131) return;
    std::lock_guard<std::mutex> g(o->queueLock);
    if (o->keys.size() < 256) o->keys.push_back({ note, std::clamp((int)velocity, 0, 127) / 127.0f });
}
intptr_t dispatcher(void*, intptr_t sender, intptr_t id, intptr_t index, intptr_t value)
{
    static std::set<long> seen;
    static std::mutex m;
    { std::lock_guard<std::mutex> g(m); if (seen.insert((long)id).second) logLine("Host-Frage " + std::to_string((long)id)); }
    auto* o = owner(sender);
    switch (id)
    {
        case 29: return (intptr_t)(index == 7 ? sharedDir.c_str() : flDir.c_str());
        case 71: return (intptr_t)&pathObject;
        case 3: if (o) ++o->names; return 0;                            // FHD_NamesChanged
        case 20: pushKey(o, index, value > 0 ? value : 100); return 0;   // FHD_NoteOn
        case 21: pushKey(o, index, 0); return 0;                        // FHD_NoteOff
        case 56: pushKey(o, index, value); return 0;                    // FHD_NoteOnOff
        case 27: if (o) o->numParams = (int)value; return 0;            // FHD_SetNumParams
        case 30: if (o) o->latency = (int)value; return 0;               // FHD_SetLatency
        case 36: case 37:                                               // Songposition
        {
            if (!o || !value) return 0;
            auto* t = reinterpret_cast<FPTime*>(value);
            const double bpm = o->tempo > 0 ? o->tempo : 120.0;
            const int format = (int)(index & 0xff);
            t->t = format >= 1 && format <= 3 ? o->ppq * 60000.0 / bpm : format == 4 ? o->ppq * 96.0 : o->ppq;
            t->t2 = 0;
            return 1;
        }
        case 39: return kIsBass ? bits(1.0f) : 0;                       // FHD_GetTimeMul
        case 50: return kEffect ? 1 + (o && index == 0 ? o->sideInputs.load() : 0) : 0; // Haupt-Ein- und Ausgang, dazu Sidechain
        case 51: case 110:                                              // FHD_GetInName, alte und neue Fassung
        {
            if (!o || !value || index < 1 || index > o->sideInputs) return 0;
            auto* n = reinterpret_cast<InputName*>(value);
            memset(n, 0, offsetof(InputName, id));
            snprintf(n->name, sizeof n->name, "Sidechain");
            snprintf(n->shortName, sizeof n->shortName, "Sidechain");
            n->color = 0x808080;
            n->index = (int)index;
            if (id == 110) n->id = index;
            return 1;
        }
        default: return 0;
    }
}
int songTicks(void*) { return (int)songTick.load(); }
double songTime(void*) { return songTick.load(); }
intptr_t computeLRVol(void*, float* left, float* right, float pan, float volume)
{
    if (!left || !right) return 0;
    if (kIsBass)
    {
        const float angle = (pan + 1.0f) * 0.25f * 3.14159265f;
        *left = volume * std::cos(angle);
        *right = volume * std::sin(angle);
    }
    else
    {
        *left = volume * std::min(1.0f, 1.0f - pan);
        *right = volume * std::min(1.0f, 1.0f + pan);
    }
    return 0;
}

template <int N> intptr_t slot(void*) { return 0; }
void* hostTable[BASE + 64];
template <int... I> void fill(std::integer_sequence<int, I...>) { ((hostTable[I] = (void*)&slot<I>), ...); }

Host host = {};
float waves[6][16384], temp[4][1 << 16];

void initHost()
{
    static std::once_flag once;
    std::call_once(once, [] {
        const std::string home = getenv("HOME") ? getenv("HOME") : ".";
        if (const char* o = getenv("FPW_FL_DIR")) flDir = o; // nur fuer Tests
        else flDir = findFl();
        pluginLib = flDir + "Plugins/Fruity/" + kFolder + kName + "/" + kName + "_x64.dylib";
        sharedDir = flDir + "Shared/";
        userDir = home + "/Documents/Image-Line/";
        testDir = home + "/Library/Application Support/FL Plugin Wrapper/";
        mkdir(testDir.c_str(), 0755);
        for (auto& f : nullTable) f = (void*)&zero;
        fillPath(std::make_integer_sequence<int, 32>{});
        pathTable[0] = (void*)&path0;
        pathTable[3] = (void*)&enumFiles;
        pathTable[6] = (void*)&path6;
        pathObject.vtbl = pathTable;
        fill(std::make_integer_sequence<int, BASE + 64>{});
        hostTable[BASE + 0] = (void*)&dispatcher;
        hostTable[BASE + 1] = (void*)&paramChanged;
        hostTable[BASE + 5] = (void*)&voiceKill;
        hostTable[BASE + 7] = (void*)&lockMix;
        hostTable[BASE + 8] = (void*)&unlockMix;
        hostTable[BASE + 16] = (void*)&songTicks;
        hostTable[BASE + 17] = (void*)&songTime;
        hostTable[BASE + 18] = (void*)&songTime;
        hostTable[BASE + 31] = (void*)&computeLRVol;
        hostTable[BASE + 32] = (void*)&lockPlugin;
        hostTable[BASE + 33] = (void*)&unlockPlugin;
        hostTable[BASE + 37] = (void*)&getOutBuffer;
        hostTable[BASE + 36] = (void*)&getInBuffer;
        if (kGate) // die uebrigen laufen ohne diese Funktionen
        {
            hostTable[BASE + 6] = (void*)&voiceQuery;
            hostTable[BASE + 11] = (void*)&addWave<1>;
            hostTable[BASE + 12] = (void*)&addWave<2>;
            hostTable[BASE + 21] = (void*)&plugMsgDelayed;
            hostTable[BASE + 25] = (void*)&getMixBuffer;
            hostTable[BASE + 28] = (void*)&lockMix;
            hostTable[BASE + 29] = (void*)&unlockMix;
            hostTable[BASE + 43] = (void*)&suspend;
            hostTable[BASE + 44] = (void*)&resume;
        }
        // Wellenformen des alten SDK: Sinus, Dreieck, Rechteck, Saegezahn, weicher Saegezahn, Rauschen
        uint32_t seed = 0x1234567u;
        for (int t = 0; kGate && t < 6; ++t)
            for (int i = 0; i < 16384; ++i)
            {
                const double ph = i / 16384.0, w = 2.0 * 3.14159265358979 * ph;
                double s = 0.0;
                if (t == 0) s = std::sin(w);
                else if (t == 1) s = ph < 0.25 ? 4 * ph : ph < 0.75 ? 2 - 4 * ph : 4 * ph - 4;
                else if (t == 2) s = ph < 0.5 ? 1.0 : -1.0;
                else if (t == 3) s = 2.0 * ph - 1.0;
                else if (t == 4) { for (int h = 1; h <= 32; ++h) s += std::sin(h * w) / h * (h % 2 ? 1 : -1); s *= 2.0 / 3.14159265358979; }
                else { seed = seed * 1664525u + 1013904223u; s = (seed >> 8) / 8388608.0 - 1.0; }
                waves[t][i] = (float)s;
            }
        host.vtbl = hostTable;
        host.version = 26001000;
        for (int i = 0; i < 6; ++i) host.waveTables[i] = waves[i];
        for (int i = 0; i < 4; ++i) host.tempBuffers[i] = temp[i];
    });
}

} // namespace

PluginEngine::PluginEngine() : impl(std::make_unique<Impl>())
{
    impl->block.assign(1 << 14, 0.0f);
    impl->side.assign(1 << 14, 0.0f);
    impl->tag.null.vtbl = nullTable;
    impl->tag.owner = impl.get();
}

PluginEngine::~PluginEngine() { stop(); }

std::string PluginEngine::status() const
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    return impl->status;
}

bool PluginEngine::start()
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    if (running) return true;
    initHost();
    logLine("Starte (Prozess " + std::to_string((long)getpid()) + ")");
    auto failed = [this](const std::string& why) { impl->status = why; logLine(why); return false; };

    // Bleibt geladen: ein erneutes Laden eines Free-Pascal-Plugins ist riskant
    static void* lib = nullptr;
    if (!lib) lib = dlopen(pluginLib.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib) { const char* e = dlerror(); return failed(std::string(kName + " could not be loaded: ") + (e ? e : "")); }
    auto create = (Plugin* (*)(Host*, intptr_t))dlsym(lib, "CreatePlugInstance");
    if (!create) return failed("CreatePlugInstance is missing");
    const intptr_t tag = (intptr_t)&impl->tag;
    Plugin* p = create(&host, tag);
    if (!p || !p->info) return failed(kName + " did not return an instance");
    Dl_info where;
    for (int i : { 0, 1, 3, 4, 6, 7, 8, 9 })
        if (!dladdr(p->vtbl[BASE + i], &where)) return failed(kName + ": unknown plugin layout");
    p->hostTag = tag;
    impl->plugin = p;
    impl->flags = p->info->flags;
    logLine("Flags " + std::to_string(impl->flags) + ", Parameter " + std::to_string(p->info->numParams) + (impl->flags & 0x8000 ? ", meldet Demo" : ""));
    impl->configure();

    impl->status = kName + " is running";
    logLine(impl->status);
    running = true;
    const std::string preset = kIsFlex ? flDir + "Data/System/FLEX.fst"
        : flDir + "Data/Patches/Plugin presets/" + kFolder + kName + "/Default.fst";
    loadState(presetData(preset));
    impl->initialState = saveState();
    impl->detectScale();
    return true;
}

void PluginEngine::stop()
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    if (!running) return;
    running = false;
    for (auto& v : impl->voices) if (v.used) impl->kill(v);
    fn<void (*)(Plugin*)>(impl->plugin, 0)(impl->plugin);
    impl->plugin = nullptr;
    logLine("Beendet");
}

void PluginEngine::idle()
{
    if (running && kGate)
    {
        std::vector<intptr_t> messages;
        { std::lock_guard<std::mutex> g(impl->queueLock); messages.swap(impl->messages); }
        for (auto m : messages) fn<void (*)(Plugin*, intptr_t)>(impl->plugin, 17)(impl->plugin, m); // MsgIn
    }
    if (running) fn<void (*)(Plugin*)>(impl->plugin, 2)(impl->plugin);
}

void* PluginEngine::openEditor(void* parent)
{
    // Ohne Sperre: der Audio-Thread soll beim Aufbau des Fensters weiterlaufen
    if (!running) return nullptr;
    logLine("Oeffne Fenster");
    // FPD_ShowEditor. Auf dem Mac sagt das unterste Bit, was uebergeben wird: 1 = natives NSView,
    // 0 = Pascal-Objekt (ohne das Bit stuerzt FLEX beim Oeffnen ab). C++-Plugins erwarten das View selbst.
    impl->send(0, 0, (intptr_t)parent | 1);
    impl->editorOpened = true;
    impl->send(11, 0, 1);                 // FPD_SetEnabled
    impl->send(22, 0, 1);                 // FPD_SetFocus
    return impl->plugin->editorHandle;
}

void* PluginEngine::editorHandle() const { return running ? impl->plugin->editorHandle : nullptr; }

void PluginEngine::closeEditor()
{
    if (running) impl->send(0, 0, 0);
}

void PluginEngine::log(const std::string& line) { logLine(line); }

void PluginEngine::loadState(const std::vector<uint8_t>& data)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    if (!running || data.empty()) return;
    for (auto& v : impl->voices) if (v.used) impl->kill(v);
    Stream stream;
    stream.data = data;
    fn<void (*)(Plugin*, Stream*, int)>(impl->plugin, 3)(impl->plugin, &stream, 0);
    if (kSidechain) impl->send(25, 0, 0); // FPD_RoutingChanged: erst damit gilt die gespeicherte Sidechain-Auswahl
    ++impl->generation;
    for (auto& c : impl->changed) c = false;
}

std::vector<uint8_t> PluginEngine::saveState()
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    if (!running) return {};
    Stream stream;
    fn<void (*)(Plugin*, Stream*, int)>(impl->plugin, 3)(impl->plugin, &stream, 1);
    return stream.data;
}

void PluginEngine::loadDefault()
{
    loadState(impl->initialState);
}

void PluginEngine::loadPreset(const std::string& file)
{
    loadState(presetData(file));
}

std::string PluginEngine::presetPath(const std::string& relative)
{
    initHost();
    if (relative.empty() || relative.find("..") != std::string::npos) return {};
    const std::string full = flDir + "Data/Patches/Plugin presets/" + kFolder + kName + "/" + relative;
    return exists(full) ? full : std::string();
}
std::vector<std::string> PluginEngine::presets()
{
    namespace fs = std::filesystem;
    std::vector<std::string> list;
    if (kIsFlex) return list; // FLEX hat einen eigenen Preset-Browser
    initHost();
    std::error_code ec;
    for (fs::recursive_directory_iterator it(flDir + "Data/Patches/Plugin presets/" + kFolder + kName, ec), end;
         !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".fst") list.push_back(it->path().string());
    std::sort(list.begin(), list.end());
    return list;
}

std::string PluginEngine::paramName(int index)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    char buf[512] {};
    if (running && impl->hasParam(index)) impl->getName(0, index, 0, buf);
    return cleanName(buf);
}

std::string PluginEngine::paramText(int index)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    char buf[512] {};
    if (running && impl->hasParam(index)) impl->getName(1, index, impl->processParam(index, 0, 2), buf);
    return cleanName(buf);
}

float PluginEngine::paramValue(int index)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    if (!running || !impl->hasParam(index)) return -1.0f;
    const bool isFloat = impl->paramIsFloat(index);
    auto number = [isFloat](int32_t raw) { if (!isFloat) return (double)raw; float f; memcpy(&f, &raw, 4); return (double)f; };
    // Ohne REC_UpdateValue rechnet das Plugin nur um: Anfang und Ende des Wertebereichs
    const double lo = number(impl->processParam(index, 0, 32)), hi = number(impl->processParam(index, impl->fromMidiMax, 32));
    const double now = number(impl->processParam(index, 0, 2));
    if (!std::isfinite(lo) || !std::isfinite(hi) || !std::isfinite(now) || std::abs(hi - lo) < 1e-12) return -1.0f;
    return (float)std::clamp((now - lo) / (hi - lo), 0.0, 1.0);
}

void PluginEngine::setParam(int index, float value)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    if (!running || !impl->hasParam(index)) return;
    impl->writing = true;
    const int midi = (int)std::lround(std::clamp((double)value, 0.0, 1.0) * impl->fromMidiMax);
    impl->processParam(index, midi, 1 | 16 | 32); // REC_UpdateValue, REC_UpdateControl, REC_FromMIDI
    impl->writing = false;
}

bool PluginEngine::takeChanged(int index)
{ return index >= 0 && index < kMaxParams && impl->changed[(size_t)index].exchange(false); }

int PluginEngine::paramCount() const { return running ? impl->paramCount() : 0; }

bool PluginEngine::editorOpened() const { return impl->editorOpened; }

int PluginEngine::stateGeneration() const { return impl->generation.load(); }

int PluginEngine::namesGeneration() const { return impl->names.load(); }

int PluginEngine::latency() const { return impl->latency.load(); }

void PluginEngine::prepare(double sampleRate, int maxBlock)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    impl->rate = (int)std::lround(sampleRate);
    impl->maxBlock = std::clamp(maxBlock, 1, 8192);
    if (running) impl->configure();
}

void PluginEngine::setTransport(double bpm, double ppq, bool playing)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    if (!running) return;
    impl->sendTempo(bpm);
    const bool jumped = playing && std::abs(ppq - impl->ppq) > 1.0;
    if (playing != impl->playing) { impl->playing = playing; impl->send(12, 0, playing ? 1 : 0); }
    if (playing) impl->ppq = ppq;
    if (jumped) impl->send(13, 0, 0);
}

void PluginEngine::noteOn(int note, float velocity)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    if (!running) return;
    Voice* v = nullptr;
    for (auto& c : impl->voices)
        if (!c.used) { v = &c; break; }
        else if (!v || c.age < v->age) v = &c;
    if (v->used) impl->kill(*v); // alle belegt: aelteste Stimme ersetzen

    const float pitch = (float)((note - 60) * 100) + (kIsBass ? 0.0f : impl->bend);
    const float key = kIsBass ? pitch : (float)(note * 100);
    if (kIsBass) noteOff(note); // erneuter Anschlag beendet die alte Note
    if (impl->flags & kNewVoiceParams)
        v->params = { { 0, velocity, key, 0, 0 }, { 0, velocity, pitch, 0, 0 } };
    else
        v->old = { { 0, velocity, (int)key, 0, 0 }, { 0, velocity, (int)std::lround(pitch), 0, 0 } };
    v->note = note;
    v->used = true;
    v->released = v->held = false;
    v->killRequested = false;
    v->age = ++impl->clock;
    v->handle = fn<intptr_t (*)(Plugin*, VoiceParams*, intptr_t)>(impl->plugin, 9)(impl->plugin, &v->params, (intptr_t)v);
    if (v->handle == -1) v->used = false;
}

void PluginEngine::noteOff(int note)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    if (!running) return;
    for (auto& v : impl->voices)
        if (v.used && !v.released && v.note == note)
        {
            if (impl->pedal) v.held = true;
            else impl->release(v);
        }
}

void PluginEngine::sustain(bool down)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    impl->pedal = down;
    if (down || !running) return;
    for (auto& v : impl->voices)
        if (v.used && v.held) { v.held = false; impl->release(v); }
}

void PluginEngine::pitchBend(float cents)
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    impl->bend = cents;
    if (!running) return;
    if (kIsBass) { impl->event(4, (int)cents, 0); return; }
    for (auto& v : impl->voices)
    {
        if (!v.used) continue;
        const float pitch = (float)((v.note - 60) * 100) + cents;
        if (impl->flags & kNewVoiceParams) v.params.final.pitch = pitch;
        else v.old.final.pitch = (int)std::lround(pitch);
    }
}

void PluginEngine::allNotesOff()
{
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    impl->pedal = false;
    if (!running) return;
    for (auto& v : impl->voices) if (v.used) impl->kill(v);
}

void PluginEngine::connectSidechain()
{
    if (!kSidechain || !running || impl->sideInputs.exchange(1) != 0) return;
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    logLine("Sidechain angeschlossen");
    impl->send(25, 0, 0); // FPD_RoutingChanged
}

void PluginEngine::forgetSidechain() { impl->sideInputs = 0; }

// Instrumente schreiben nach left/right, Effekte bearbeiten den Inhalt an Ort und Stelle
void PluginEngine::process(float* left, float* right, int numSamples, const float* sideLeft, const float* sideRight)
{
    auto silence = [&] { if (!kEffect) { std::fill(left, left + numSamples, 0.0f); std::fill(right, right + numSamples, 0.0f); } };
    std::lock_guard<std::recursive_mutex> g(impl->mutex);
    if (!running) { silence(); return; }
    Plugin* p = impl->plugin;
    if (kGate)
    {
        const bool a = mixGate.begin(), b = a && impl->gate.begin();
        if (!b) { if (a) mixGate.end(); silence(); return; } // Plugin baut gerade um: Effekte lassen durch
    }
    struct Leave { Gate* own; ~Leave() { if (kGate) { inRender = false; currentBlock = nullptr; own->end(); mixGate.end(); } } } leave { &impl->gate };
    inRender = kGate;
    currentBlock = impl->block.data();
    if (std::unique_lock<std::mutex> g2(impl->queueLock, std::try_to_lock); g2.owns_lock() && !impl->keys.empty())
    {
        const auto keys = std::move(impl->keys);
        impl->keys.clear();
        g2.unlock();
        for (const auto& k : keys) { if (k.second > 0) noteOn(k.first, k.second); else noteOff(k.first); }
    }
    for (int done = 0; done < numSamples;)
    {
        int len = std::min(numSamples - done, impl->maxBlock);
        if (impl->flags & kWantNewTick)
        {
            if (impl->samplesToTick <= 0.0)
            {
                fn<void (*)(Plugin*)>(p, 14)(p); // NewTick
                impl->samplesToTick = std::max(1.0, impl->samplesToTick + impl->samplesPerTick());
            }
            len = std::min(len, (int)std::ceil(impl->samplesToTick));
            impl->samplesToTick -= len;
        }
        float* b = impl->block.data();
        songTick = impl->ppq * 96.0;
        for (int i = 0; i < len; ++i)
        {
            b[2 * i] = kEffect ? left[done + i] : 0.0f;
            b[2 * i + 1] = kEffect ? right[done + i] : 0.0f;
        }
        impl->sideFilled = kSidechain && sideLeft != nullptr && sideRight != nullptr && impl->sideInputs > 0;
        if (impl->sideFilled)
            for (int i = 0; i < len; ++i)
            {
                impl->side[(size_t)(2 * i)] = sideLeft[done + i];
                impl->side[(size_t)(2 * i + 1)] = sideRight[done + i];
            }
        if (kEffect)
            fn<void (*)(Plugin*, float*, float*, int)>(p, 7)(p, b, b, len);
        else
        {
            int rendered = len;
            fn<void (*)(Plugin*, float*, int*)>(p, 8)(p, b, &rendered);
        }
        for (int i = 0; i < len; ++i)
        {
            float l = b[2 * i], r = b[2 * i + 1];
            if (kIsBass) { l = std::tanh(l); r = std::tanh(r); }
            left[done + i] = l;
            right[done + i] = r;
        }
        done += len;
        if (impl->playing) impl->ppq += len / (impl->samplesPerTick() * 96.0);
        for (auto& v : impl->voices)
            if (v.used && v.killRequested) { v.released = true; impl->kill(v); }
    }
}
