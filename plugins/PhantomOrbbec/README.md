# PhantomOrbbec

Orbbec depth cameras (Femto, Gemini, Astra, ...) as sensors: depth, colour, infrared and IMU, over USB or the network, or replayed from a recording.

## Dependencies

- Orbbec SDK v2 (MIT, extensions proprietary), Orbbec's prebuilt release

## Build

```sh
cmake -B build -DPH_ENABLE_ORBBEC=ON
```

## Notes

- The SDK's extensions (the Femto depth engine and others) are Orbbec's proprietary binaries: free for use with Orbbec products, and redistributable inside a product but not on their own. The macOS SDK has no depth engine, so Femto Bolt / Mega give no depth there.
- On Linux, install `resources/99-obsensor-libusb.rules` from the bundle to open cameras without root.
