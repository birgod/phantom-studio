# PhantomCLAP

Instruments and effects in the [CLAP](https://cleveraudio.org) format, made for music programs and played in a signal graph.

## Use

Install the plugins as their makers say, then create an **Audio Plugin** asset and choose one under **Plugin**. It plays in a signal graph through an **Audio Plugin** node:

- An effect takes the sound at **in**; what steers it (a compressor's key) goes to **sidechain**.
- An instrument takes notes, from a Step Sequencer, a Note Clip Player, or a keyboard through MIDI to Notes.
- **Add Knob** puts one of the plugin's knobs on the node as an input.
- **Add Input** gives an input of the plugin beyond the sidechain a pin.
- **Add Output** gives another output of the plugin a pin: the drums of a drum machine, each by itself.
- In a **Voices** group the plugin is opened once for each voice, and each plays one note. All of them are set as the asset is.

**Open Window** shows the plugin's own window. Everything set there is saved with the project; the plugin itself is not, and has to be installed wherever the project is opened.

Plugins are looked for where the format says:

| | |
|---|---|
| macOS | `~/Library/Audio/Plug-Ins/CLAP`, `/Library/Audio/Plug-Ins/CLAP` |
| Windows | `%LOCALAPPDATA%\Programs\Common\CLAP`, `%COMMONPROGRAMFILES%\CLAP` |
| Linux | `~/.clap`, `/usr/lib/clap` |

and in the folders of the `CLAP_PATH` environment variable.

Each is looked into once, by a program of its own that runs beside Phantom Studio (`PhantomRuntime`). One that crashes or hangs there is left out, and tried again by **Find Plugins**. A plugin that is played runs in Phantom Studio itself.

## Not supported

- A plugin's own window on Linux. Its knobs are in the inspector.
- Presets of the format's own kind. Snapshots, or copies of the asset, do the same.

## Dependencies

- [CLAP](https://github.com/free-audio/clap) (MIT), headers only. The Conan recipe is this plugin's own.

## Build

```sh
cmake -B build -DPH_ENABLE_CLAP=ON
```
