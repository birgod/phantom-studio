# PhantomCPeriphery

Shared Linux GPIO / I2C / SPI / PWM backend for the board plugins (Raspberry Pi, Jetson).

## Dependencies

- c-periphery (MIT), linked statically

## Build

```sh
cmake -B build -DPH_ENABLE_CPERIPHERY=ON
```

- Linux only.
- Turned on automatically when a plugin that links it (RaspberryPi, Jetson) is on.
