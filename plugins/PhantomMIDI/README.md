# PhantomMIDI

MIDI controllers, keyboards and instruments, and MIDI timecode.

## Devices

Make a **MIDI Device** asset and choose the port to listen to (**Input**), the port to play (**Output**), or both. Ports are kept by name, so a device that is unplugged goes on when it is back. **Last Message** shows what was heard last: move a knob to see which it is.

## Nodes

| Node | |
|---|---|
| **MIDI Control** | a knob, fader, pedal, pitch wheel or key pressure, as a number |
| **MIDI Note** | a key or pad: whether it is held, how hard it was hit, and when it was pressed and released. Note -1 is any key |
| **MIDI Send** | plays a note, or sends a controller, pitch bend or program when its value changes |

To choose what a Control or Note node follows, turn on its **Learn** while the graph runs, and move the knob or press the key.

A program that holds a port on Windows holds it alone: close the other one if a port cannot be opened.

## Timecode

MIDI timecode heard on the input is the device's Timecode sensor, for the timecode nodes and for a timeline that chases a device.

MIDI clock (tempo) is not read, and timecode is not sent.

## Dependencies

- [RtMidi](https://github.com/thestk/rtmidi) (MIT), from Conan. On Linux it uses the system's ALSA (`libasound.so.2`).

## Build

```sh
cmake -B build -DPH_ENABLE_MIDI=ON
```
