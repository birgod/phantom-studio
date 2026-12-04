# PhantomFreeD

The FreeD camera tracking protocol over UDP or serial: a tracked camera's pose and lens as a device, and a scene camera sent out as FreeD.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_FREED=ON
```

- On by default; `-DPH_ENABLE_FREED=OFF` leaves it out.
