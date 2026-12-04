# PhantomPanasonicPTZ

Panasonic PTZ cameras (AW-HE / AW-UE) over HTTP: head pose and lens as a device, and pan, tilt, zoom and focus to command.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_PANASONICPTZ=ON
```

- On by default; `-DPH_ENABLE_PANASONICPTZ=OFF` leaves it out.
