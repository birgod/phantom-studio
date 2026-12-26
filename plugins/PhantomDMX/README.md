# PhantomDMX

Stage lighting: DMX sent and received over the network, as sACN (ANSI E1.31) or Art-Net, or through a USB interface.

## Lights

Make a **DMX Output** asset and list the fixtures, one a line, as they are addressed:

```text
1.1    Spot 1: Dimmer Pan:16=0.5 Tilt:16=0.5 _ Shutter=1
1.101  Par x8: Dimmer Red Green Blue
2.1    Fogger: Fog:switch
```

A line is `<universe>.<address> <name>: <channels>`. Each channel becomes an actuator called `<fixture>/<channel>`, from 0 to 1, which an **Actuator** node, a script or an agent commands by name (`Spot 1/Dimmer`).

| Written | Means |
|---|---|
| `Dimmer` | one channel |
| `Pan:16` | two channels, coarse then fine |
| `Fog:switch` | on or off |
| `Shutter=1` | its value while nothing commands it (0 unless said) |
| `_` | a channel left alone |
| `Par x8` | eight in a row, `Par 1` to `Par 8` |

sACN's universes begin at 1, Art-Net's at 0. The asset sends while something uses it. **On Stop** is what the lights are told after that: Idle (each channel's value while uncommanded) or Hold (the last look).

### From the maker's description

Instead of typing the channels, take them from the light's GDTF file (from the maker, or [gdtf-share.com](https://gdtf-share.com)): import the file, add a row to **Fixture Types** with a name, the file and the mode the light is set to, and write that name after an `@`:

```text
1.1  Wash x4: @Aura
```

The actuators are then called by what the file says they do (`Wash 1/Pan`, `Wash 1/ColorAdd_R`), one of several parts by its own name too (`Wash 1/Pixel 3_ColorAdd_R`), and stand at the file's defaults while nothing commands them. The **GDTF Fixture** asset lists the channels of each mode, and from which level on a gobo or a strobe begins.

Not read: channels a light has at a second address, what a file says about how channels depend on each other, and its 3D model, wheels and photometry.

## Pixels

A **DMX Send** node fills channels from an address on, over as many universes as it takes, from an image (red, green and blue of each pixel), a tensor, a set of channels or a number.

## Consoles

A **DMX Input** asset listens to a lighting console, or whatever else sends DMX. Give it the **Universes**, such as `1-4, 7`; each becomes a sensor of the asset.

A **DMX Receive** node reads channels of one from an address on, as values from 0 to 1: **Fine** takes two channels a value (16 bits), and a **Count** past the end of the universe goes on in the next.

When several send the same universe, those with the highest priority count (sACN), and of these each channel is the highest value. A universe nobody sends any more stays as it was, unless **Hold Last** is off.

Consoles that look for Art-Net nodes find the asset. Not read: sACN's per-address priority and universe synchronization, and RDM.

## Record and play back

A **Sensor Recorder** with the DMX Input as its device records what the console sends to an MCAP file, and a **Sensor Playback** of that file stands in for the console: a DMX Receive node reads it the same way.

To light the stage with it, choose the Sensor Playback as the **Source** of a DMX Output. Its universes are sent on by their numbers, with whatever protocol the output has. The source is under everything else: a fixture's channel follows it until something commands that channel, and again once it is released. When the take ends the lights stay as they were left.

The source may also be the DMX Input itself, to pass a console on: from Art-Net to sACN, or to USB. Do not send on to everyone with the protocol it is heard with: the input would hear its own levels, and the status says so.

A take can be opened in Foxglove too, as `phantom_msgs/msg/DmxUniverse`.

## USB

With **Protocol** on Usb Pro, both assets use an ENTTEC DMX USB Pro, or an interface that speaks as it does, plugged into this computer: choose its **Serial Port**. It has one socket, so a DMX Output sends one **Universe** of its fixtures through it, or a DMX Input hears one, and not both at once.

It goes on sending what it was last told by itself, also when this program ends.

Not supported: plain adapters whose timing the computer has to keep (Open DMX USB), the second socket of a Mk2, and RDM.

## Network

With no host, sACN goes out by multicast and Art-Net by broadcast. On a computer with several networks, set **Local Address** to its address on the lighting one, for sending and for receiving.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_DMX=ON
```
