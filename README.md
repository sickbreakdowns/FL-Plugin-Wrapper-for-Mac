# FL Plugin Wrapper for Mac

Use 93 of FL Studio's own plugins as separate Audio Unit (AU) plugins on macOS, in any DAW that supports the format. You choose which ones to install.
*(Deutsche Anleitung weiter unten.)*

| | Plugins |
|---|---|
| Instruments | 3x Osc, Autogun, BassDrum, BeepMap, BooBass, Drumpad, FLEX, Fruit Kick, Fruity DX10, Harmless, Harmor, Kepler, Kepler Exo, Morphine, Ogun, Plucked!, PoiZone, Sakura, Sawer, Sytrus, Toxic Biohazard\*, Transistor Bass |
| Effects | Distructor, Effector, Emphasis, Emphasizer, EQUO, FL Pitch Shifter, Frequency Shifter, Frequency Splitter, Fruity 7 Band EQ, Fruity Balance, Fruity Bass Boost, Fruity Blood Overdrive, Fruity Center, Fruity Chorus, Fruity Compressor, Fruity Convolver, Fruity dB meter, Fruity Delay, Fruity Delay 2, Fruity Delay 3, Fruity Delay Bank, Fruity Fast Dist, Fruity Fast LP, Fruity Filter, Fruity Flanger, Fruity Flangus, Fruity Free Filter, Fruity Limiter, Fruity Love Philter, Fruity Multiband Compressor, Fruity Mute 2, Fruity PanOMatic, Fruity Parametric EQ, Fruity Parametric EQ 2, Fruity Phase Inverter, Fruity Phaser, Fruity Reeverb, Fruity Reeverb 2, Fruity Scratcher, Fruity Soft Clipper, Fruity Spectroman, Fruity Squeeze, Fruity Stereo Enhancer, Fruity Stereo Shaper, Fruity Vocoder, Fruity WaveShaper, Gross Beat, Hyper Chorus, Low Lifter, LuxeVerb, Maximus, Multiband Delay, PitchHiker, Pressure, Soundgoodizer, Spreader, Transient Processor, Transmitter, Transporter, Tuner, Vintage Chorus, Vintage Phaser, Vocodex, Wave Candy |
| Experimental, not ticked by default | Edison, FPC, Fruity Granulizer, Fruity Slicer, Fruity Slicer 2, Slicex, Wave Traveller |

\* Loads FL Studio in the background.

- The plugins' own windows, including trackpad scrolling
- Automation with readable parameter names
- FL Studio's presets as AU presets, in the same subfolders
- Settings are saved with the project of your DAW
- Sidechain input for Transporter, Transmitter, Frequency Shifter, LuxeVerb, Pressure, Fruity Compressor, Fruity Limiter, Vocodex

FL Plugin Wrapper loads the plugins from **your own FL Studio installation**. It contains no Image-Line files and does not
patch, fake or bypass licence checks. A plugin that only runs as a demo outside FL Studio keeps its demo limits here.

Toxic Biohazard is different: it only saves its settings inside FL Studio. So it loads Image-Line's own FL Studio Audio
Unit in the background and shows the synth from there. FL Studio checks the licence itself.

## Requirements

- A Mac with a DAW that supports Audio Units, and FL Studio in `/Applications`, including licences for the plugins you use
- For Toxic Biohazard: the FL Studio Audio Unit (`/Library/Audio/Plug-Ins/Components/FL Studio.component`)

Developed and tested on an Apple Silicon Mac with FL Studio 2026.2 and Logic Pro. Other DAWs that support Audio Units,
such as Ableton Live, GarageBand and REAPER, should work but are untested, as are Intel Macs and other FL Studio versions.
DAWs that only load VST3 or AAX are not supported. An FL Studio update can break individual plugins.

## Install

1. Download `FL-Plugin-Wrapper-for-Mac-x.y.z.pkg` from **Releases** and quit your DAW.
2. Double-click it. The package is not signed with an Apple developer account, so macOS blocks it the first time: go to
   **System Settings → Privacy & Security**, scroll down and click **Open Anyway**.
3. Tick the plugins you want. If you are asked for a destination, choose **Install for me only**.
4. Open your DAW. The plugins are listed under **Image-Line**. If they are missing, enable Audio Units in its plugin settings.

Run the installer again when an FL Studio update brings new presets.

### Sidechain

1. Choose the sidechain source for the plugin in your DAW.
2. Play the song for a moment. The plugin only sees the input once it has received sound.
3. Select input 1 (Sidechain) in the plugin itself. Pressure also needs its Detector menu set to Sidechain.

## Uninstall

Quit your DAW and run `Uninstall.command`. It removes all plugins of this project, their links to FL Studio's presets, the
logs and the support folder. FL Studio and presets you saved yourself stay.

## Build the installer yourself

You need Apple's command line tools (`xcode-select --install`), [CMake](https://cmake.org/download/) 3.22 or newer and
an internet connection (JUCE is downloaded). Then run `Paket bauen.command`. It builds all plugins for your kind of Mac and
creates the `.pkg` in the project folder. The plugin list is in `plugins.txt`.

## Known limits

- FLEX, Transistor Bass, Kepler Exo, Sakura, Harmor, Harmless, Toxic Biohazard, FL Pitch Shifter, Low Lifter, Transporter,
  PitchHiker, Transmitter, Gross Beat and Soundgoodizer have been used in projects. The others passed an automated test
  (start, sound, saving, window) but are otherwise new.
- The experimental samplers start and save, but stayed silent in the test.
- Not included because they crash, stay empty or save nothing outside FL Studio: DirectWave, Drumaxx, FL Keys, FL Slayer,
  Fruity DrumSynth Live, Fruity LSD, GMS, Hardcore, MiniSynth, Newtime, Newtone, Pitcher, SimSynth, Soundfont Player, Wasp, Wasp XT,
  ZGameEditor Visualizer.
- PitchHiker cannot be controlled by MIDI. The extra outputs of Frequency Splitter, EQUO, Transmitter and a few others
  are not available.
- Sakura's built-in file list only shows `.sakura` and `.fxp` files. Use the AU presets in your DAW instead.
- If something goes wrong, look at `~/Library/Logs/FL Plugin Wrapper.log` (`FL Plugin Wrapper Toxic.log` for Toxic Biohazard). Log and code comments are in German.
  The logs contain your user name in file paths, so check them before posting.

## Credits and licence

Based on ideas and techniques from [Fruitcase](https://github.com/MauriceVanMental/Fruitcase) (AGPL-3.0), which does
the same on Windows. Built with [JUCE](https://juce.com). Much of the code was written with the help of an AI assistant.

Licensed under the [GNU AGPL v3 or later](LICENSE).

This is an unofficial project, not affiliated with or endorsed by Image-Line. FL Studio and the plugin names
belong to Image-Line; your DAW shows Image-Line as the manufacturer because the plugins inside are theirs. Please report
problems with FL Plugin Wrapper here, not to Image-Line.

---

## Deutsch

Mit FL Plugin Wrapper laufen 93 Plugins aus FL Studio einzeln als Audio Units (AU) auf dem Mac, in jeder DAW, die das Format unterstützt. Welche installiert
werden, suchst du dir aus. Du brauchst dein eigenes, lizenziertes FL Studio. Es sind keine Dateien von Image-Line
enthalten, und Lizenzprüfungen werden nicht umgangen. Toxic Biohazard lädt dafür im Hintergrund das FL-Studio-Plugin.

1. `FL-Plugin-Wrapper-for-Mac-x.y.z.pkg` unter **Releases** laden und die DAW beenden.
2. Doppelklick. Das Paket ist nicht mit einem Apple-Entwicklerkonto signiert, deshalb blockiert macOS es beim ersten Mal:
   **Systemeinstellungen → Datenschutz & Sicherheit**, nach unten scrollen, **Dennoch öffnen**.
3. Plugins ankreuzen. Falls nach dem Ort gefragt wird: **Nur für mich installieren**.
4. DAW öffnen. Die Plugins stehen unter **Image-Line**.

Selbst bauen: `Paket bauen.command` starten, dafür braucht es Apples Kommandozeilen-Werkzeuge und CMake.
