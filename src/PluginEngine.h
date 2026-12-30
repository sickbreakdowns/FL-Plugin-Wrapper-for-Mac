// FLEX (Image-Line) als Instrument hosten, macOS. Ordnerlogik und Ablauf nach Fruitcase.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <vector>
#include <memory>
#include <mutex>
#include <string>

class PluginEngine
{
public:
    PluginEngine();
    ~PluginEngine();
    // Nur im Message-Thread aufrufen
    bool start();
    void stop();
    void idle();
    // Zustand (Preset und Regler), wie FL ihn speichert
    std::vector<uint8_t> saveState();
    void loadState (const std::vector<uint8_t>& data);
    void loadDefault();
    void loadPreset (const std::string& file);
    static std::vector<std::string> presets(); // Preset-Dateien aus FL Studio
    static std::string presetPath(const std::string& relative); // voller Pfad oder leer, wenn es die Datei nicht gibt
    int latency() const;
    // Regler des Plugins (fuer die Automation). Werte 0..1, -1 = nicht lesbar
    int paramCount() const;
    bool editorOpened() const;
    std::string paramName (int index);
    std::string paramText (int index);
    float paramValue (int index);
    void setParam (int index, float value);
    bool takeChanged (int index);            // Regler wurde im Plugin-Fenster bewegt
    int namesGeneration() const;             // zaehlt gemeldete Namensaenderungen
    int stateGeneration() const;             // zaehlt geladene Zustaende
    // FLEX-Fenster: parent ist ein NSView, Rueckgabe das EditorHandle des Plugins
    void* openEditor (void* parent);
    void* editorHandle() const;
    void closeEditor();
    static void log (const std::string& line);

    bool ready() const { return running.load(); }
    std::string status() const;

    // Audio-Thread und prepare
    void prepare (double sampleRate, int maxBlock);
    void setTransport (double bpm, double ppq, bool playing);
    void noteOn (int note, float velocity);
    void noteOff (int note);
    void sustain (bool down);
    void pitchBend (float cents);
    void allNotesOff();
    // side: Sidechain links/rechts oder nullptr, nur bei Plugins mit FPW_SIDECHAIN
    void process (float* left, float* right, int numSamples, const float* sideLeft = nullptr, const float* sideRight = nullptr);
    // Ab jetzt gibt es eine Sidechain-Quelle. Nur im Message-Thread aufrufen.
    void connectSidechain();
    void forgetSidechain(); // vor dem Laden des Startzustands, wenn eine neue Spur die Instanz uebernimmt

    struct Impl;
private:
    std::unique_ptr<Impl> impl;
    std::atomic<bool> running { false };
};
