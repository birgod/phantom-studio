# PhantomAudioUnit

Audio Units, the instruments and effects of macOS and its music programs, played in a signal graph. macOS only.

## Use

Create an **Audio Plugin** asset and choose one under **Plugin**. Those that come with macOS are there from the start (AULowpass, AUMatrixReverb, AUPitch, the small synthesizer DLSMusicDevice); others appear once their makers' installers have run. It plays in a signal graph through an **Audio Plugin** node:

- An effect takes the sound at **in**; what steers it (a compressor's key) goes to **sidechain**.
- An instrument takes notes, from a Step Sequencer, a Note Clip Player, or a keyboard through MIDI to Notes.
- **Add Knob** puts one of the plugin's knobs on the node as an input.
- **Add Input** gives an input of the plugin beyond the sidechain a pin.
- **Add Output** gives another output of the plugin a pin: the drums of a drum machine, each by itself.
- In a **Voices** group the plugin is opened once for each voice, and each plays one note. All of them are set as the asset is.

**Open Window** shows the plugin's own window, or a list of sliders for one that has none. Everything set there is saved with the project; the plugin itself is not, and has to be installed wherever the project is opened.

## Not supported

- Version 3 units that can only be started in the background. They are not listed.
- The own window of a version 3 unit. It gets the list of sliders.
- Units that mix, pan or convert, and those that make notes but no sound.

## Dependencies

None but macOS.

## Build

```sh
cmake -B build -DPH_ENABLE_AUDIOUNIT=ON
```
