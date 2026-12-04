# PhantomASIO

Audio interfaces through their ASIO drivers: every channel of the interface as one device, inputs and outputs on one clock.

## Dependencies

- Steinberg ASIO SDK (headers only; the plugin's Conan recipe downloads it from Steinberg)

## Build

```sh
cmake -B build -DPH_ENABLE_ASIO=ON
```

- Windows only. Elsewhere only the platform-independent part is built and tested.

## Notes

- The ASIO SDK is dual-licensed: Steinberg's proprietary licence (a signed agreement with Steinberg is required before shipping, and the SDK may not be redistributed) or GPLv3. This repository is under neither, so the SDK is not included. Whoever builds and ships the plugin chooses the licence and must meet its terms.
- Steinberg does not allow "ASIO" to be used in a product or company name.
