# PhantomPJLink

Projectors and displays on the network that speak PJLink (class 1 and 2), which most of any make do: switched on and off, their input chosen, picture and sound muted, and how they are doing.

## Projector

Make a **PJLink Projector** asset for each and give its **Host**. PJLink has to be on in the projector's own network menu. When it has a password there, put it among this machine's credentials (Settings, or `--secret name=...`) and name it in **Credential**: the project keeps only the name.

The status says what it is doing, and what it complains of: a lamp, a filter, its temperature.

## In a graph

| | |
|---|---|
| **PJLink Projector** node | `turnOn` and `turnOff` it, `select` an input, and mute or freeze it by a value. `turnedOn` and `turnedOff` fire once it really is, a warm-up or a cooling later |
| **Actuator** node | its switches by name: Power, Video Mute, Audio Mute, Freeze |
| **Call Method** node, scripts | `setPower`, `selectInput`, `muteVideo`, `muteAudio`, `freeze`, `stepVolume`, `stepMicrophone` |

An input is chosen by the name the projector has for it (`HDMI 1`, class 2), by its kind and number (`Digital 1`) or by its code (`31`).

A command the projector cannot take yet, such as an input while it warms up, or any while it is not on the network, is kept and sent once it can; the newest of a kind counts. One it was given once is not repeated: the remote control still works.

What it is told last is still sent when the scene that uses it is closed. It is not switched off by that.

## Not here

Searching the network for projectors, and the notices some send by themselves: each is asked every **Poll Interval**.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_PJLINK=ON
```
