# PhantomMIDI

MIDI controllers, keyboards and instruments, MIDI clock and MIDI timecode.

## Devices

Make a **MIDI Device** asset and choose the port to listen to (**Input**), the port to play (**Output**), or both. Ports are kept by name, so a device that is unplugged goes on when it is back. **Last Message** shows what was heard last: move a knob to see which it is.

## Nodes

| Node | |
|---|---|
| **MIDI to Notes** | what is played, as notes for the Music nodes of a signal graph, on the sample it is played at. **Expressive** is for MPE instruments |
| **Notes to MIDI** | plays the notes of a signal graph on an instrument, as they would be heard from the speakers |
| **MIDI Control** | a knob, fader, pedal, pitch wheel or key pressure, as a number; also fine (14-bit) controllers, RPN and NRPN |
| **MIDI Note** | a key or pad: whether it is held, how hard it was hit, and when it was pressed and released. Note -1 is any key |
| **MIDI Send** | plays a note, or sends a controller, pitch bend, pressure, program or parameter when its value changes |
| **MIDI SysEx** | system exclusive messages, heard and sent, as hexadecimal |
| **MIDI Timecode** | sends a timecode, such as a Timecode Generator's |

To play an instrument of the graph from a keyboard, use MIDI to Notes: MIDI Note steps with the picture, and is for starting things.

To play an MPE instrument, put **Expressive Notes** before Notes to MIDI and leave its **Channel** at 0: each note then has a channel of its own, and is bent and pressed by itself. **Control to Notes** makes a bend or a pressure of a number of the graph.

To choose what a Control or Note node follows, turn on its **Learn** while the graph runs, and move the knob or press the key.

A knob can also set a property without a graph. Right-click the property, choose **Learn a Controller** and the device, and move the knob. The property then has an expression that reads the knob, such as `mix(0, 10, @Faders.cc21_ch1)`, which can be changed like any other. While the scene plays, the knob sets the property once it has been moved; until then the property keeps its own value. The names an expression can read, each from 0 to 1:

| Name | What it is |
| --- | --- |
| `cc21`, `cc21_ch3` | Controller 21, of any channel or of channel 3 |
| `note60` | How hard key 60 is held down; 0 when it is not |
| `bend`, `pressure` | The pitch wheel (0.5 at rest), the pressure on the keyboard |
| `nrpn300`, `rpn1` | A parameter by its number |

Each of them takes `_ch1` to `_ch16`.

A program that holds a port on Windows holds it alone: close the other one if a port cannot be opened.

## Timecode

MIDI timecode heard on the input is the device's Timecode sensor, for the timecode nodes and for a timeline that chases a device.

To send it, wire a Timecode Generator's `timecode` and `running` to a **MIDI Timecode** node.

## Clock

With **Follows Clock** on, the music (the tempo, bars and beats that the Music nodes and Music tracks go by) starts, stops and keeps up with the MIDI clock heard on the input. With **Sends Clock** on, the output is told where the music is: ticks, start, stop, and the place to go on from.

## Recording

A **Sensor Recorder** with the MIDI Device as its device records what is played and turned to an MCAP file, and a **Sensor Playback** of that file stands in for the device in the MIDI Control, MIDI Note and MIDI SysEx nodes. Keys still held down when the take ends are let go of. MIDI to Notes and the names in expressions follow a real device only.

MIDI files (`.mid`) are not this plugin's: they are assets of the engine, played by a Note Clip Player and written by a Note Recorder.

## Dependencies

- [RtMidi](https://github.com/thestk/rtmidi) (MIT), from Conan. On Linux it uses the system's ALSA (`libasound.so.2`).

## Build

```sh
cmake -B build -DPH_ENABLE_MIDI=ON
```
