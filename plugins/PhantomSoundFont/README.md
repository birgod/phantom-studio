# PhantomSoundFont

Recorded instruments from SoundFonts (`.sf2`): pianos, strings, drum kits, a whole orchestra in one file.

## Use

Drop a `.sf2` file into the project. It becomes a **SoundFont** asset, and **Sounds** lists what is in it.

In a signal graph, a **SoundFont Player** plays the notes that reach it: from a Step Sequencer, a Note Clip Player, or a keyboard through MIDI to Notes.

- **Sound** chooses from a list, by name. **Bank** and **Program** are the same as numbers, for an expression or a snapshot.
- **By Channel** is for a MIDI file with several instruments. Each channel gets the sound the file asks for, and channel 10 is drums.
- The sustain pedal, the pitch wheel, and each channel's volume, pan and expression are followed.

Up to 256 recordings sound at once. A stereo piano uses two or more for each note.

## Not supported

- Compressed SoundFonts (SF3, `.sfo`). Convert them to SF2.
- The SoundFont's own reverb and chorus. Use the graph's Reverb node.
- Modulators that a file defines itself, so the modulation wheel and pressure do nothing.
- 24-bit recordings are played with 16 bits.

## Dependencies

- [TinySoundFont](https://github.com/schellingb/TinySoundFont) (MIT), a single header. The Conan recipe is this plugin's own.

## Build

```sh
cmake -B build -DPH_ENABLE_SOUNDFONT=ON
```
