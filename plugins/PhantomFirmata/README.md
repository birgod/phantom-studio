# PhantomFirmata

An Arduino, or another microcontroller that runs [Firmata](https://github.com/firmata/protocol), on a serial port: its digital pins, analog inputs, PWM, servos and I2C, without writing a sketch.

## Board

1. In the Arduino IDE, upload **File > Examples > Firmata > StandardFirmata** to the board.
2. Make a **Firmata Board** asset and choose its **Port**. **Baud** is the sketch's: 57600 there.
3. Give the asset to a node as its **Device**.

The board says itself which pins it has, a few seconds after the scene that uses it starts; the pin lists are empty before that. `D3` is digital pin 3, and `D14 (A0)` is an Uno's first analog input.

## In a graph

| | |
|---|---|
| **GPIO Read** node | a button or a switch. **Pull** `Up` for one wired to ground, with **Active Low**; there is no pull-down |
| **GPIO Write** node | a relay, an LED |
| **Analog Read** node | a knob or a sensor, as 0 to 1 of the board's reference voltage |
| **PWM Write** node | a brightness. The frequency is the board's own, whatever is asked above 100 Hz |
| **I2C** node | writes up to 30 bytes, reads up to 32. That a write arrived is not confirmed |
| **Servo**, **PWM Output** and **Digital Output** assets | the same pins as actuators |

A PWM of 100 Hz or less is taken for a servo's signal: the board makes 50 pulses a second of the width asked for, on any pin that can, and not only on those with PWM.

## When it is unplugged

It is looked for until it is back, and then told everything again; the same after its reset button. When the scene that uses it stops, its pins become inputs, which drive nothing. When Phantom ends without a chance to say so, they stay as they are.

Opening its port resets most boards, so outputs are off for the first seconds.

## Not here

Steppers, encoders, OneWire, SPI, and boards on the network.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_FIRMATA=ON
```
