# PhantomOpenXR

VR headsets through OpenXR: a 3D scene drawn for both eyes, and the head and hands as a device.

## Dependencies

- OpenXR loader (Apache-2.0 OR MIT)
- Vulkan headers (Apache-2.0)

## Build

```sh
cmake -B build -DPH_ENABLE_OPENXR=ON
```

- On by default; `-DPH_ENABLE_OPENXR=OFF` leaves it out.
- Not built on macOS (there is no OpenXR runtime).

## Notes

- Needs an OpenXR runtime (SteamVR, Monado, ...) on the machine.
