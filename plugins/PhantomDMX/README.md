# PhantomDMX

Stage lighting over the network: DMX sent as sACN (ANSI E1.31) or Art-Net.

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

## Pixels

A **DMX Send** node fills channels from an address on, over as many universes as it takes, from an image (red, green and blue of each pixel), a tensor or a number.

## Network

With no host, sACN goes out by multicast and Art-Net by broadcast. On a computer with several networks, set **Local Address** to its address on the lighting one.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_DMX=ON
```
