# PhantomEDSDK

Canon EOS cameras through Canon's EDSDK: live view, shooting, focus and exposure settings.

## Dependencies

- Canon EDSDK (not via Conan: obtain it from Canon's developer programme)
- libusb (LGPL-2.1), Linux only, shared

## Build

```sh
cmake -B build -DPH_ENABLE_EDSDK=ON
```

- `-DEDSDK_DIR=<SDK folder>` (or the environment variable). Without it the plugin is skipped.
- On a platform the SDK has no library for (Linux x64 as of EDSDK 13.17) only the tests are built.

## Notes

- The EDSDK is not in this repository. Check Canon's terms before distributing a build that contains it.
- A distributed build must credit the Independent JPEG Group ("based in part on the work of the Independent JPEG Group").
