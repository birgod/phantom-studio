# PhantomVMC

Virtual Motion Capture protocol (OSC): a performer app's body (VSeeFace, Warudo, VirtualMotionCapture) as a device with a Skeleton sensor.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_VMC=ON
```

- On by default; `-DPH_ENABLE_VMC=OFF` leaves it out.
