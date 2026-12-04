# PhantomNDI

NDI video and audio output over the network.

## Dependencies

- NDI SDK (not via Conan: install it from NDI, or the system package on Linux)

## Build

```sh
cmake -B build -DPH_ENABLE_NDI=ON
```

- `-DNDI_SDK_DIR=<SDK folder>` (or the environment variable). Without it the plugin is skipped.

## Notes

- The NDI runtime library and its licence text are copied into the plugin bundle, so the target machine needs no NDI install. Distribution is subject to the NDI SDK licence.
