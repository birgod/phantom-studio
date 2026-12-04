# PhantomVISCA

PTZ cameras that speak VISCA (Sony BRC / SRG / FR7 and compatibles) over IP or serial: head pose and lens as a device, and pan, tilt, zoom and focus to command.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_VISCA=ON
```

- On by default; `-DPH_ENABLE_VISCA=OFF` leaves it out.
