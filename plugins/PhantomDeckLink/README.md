# PhantomDeckLink

SDI / HDMI video and audio output through Blackmagic DeckLink cards.

## Dependencies

- Blackmagic DeckLink SDK (not via Conan: download it from Blackmagic)
- libyuv (BSD-3-Clause)

## Build

```sh
cmake -B build -DPH_ENABLE_DECKLINK=ON
```

- `-DDECKLINK_SDK_DIR=<unpacked SDK>` (or the environment variable). Without it the plugin is skipped.

## Notes

- The SDK is only headers and a dispatcher; the library itself comes with the Blackmagic Desktop Video driver, which has to be installed where the plugin runs. Nothing of it is bundled.
