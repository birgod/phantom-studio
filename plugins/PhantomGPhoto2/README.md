# PhantomGPhoto2

DSLR and mirrorless cameras through libgphoto2: live view, shooting, focus and every setting the body offers.

## Dependencies

- libgphoto2 (LGPL-2.1), shared
- libusb (LGPL-2.1), shared

## Build

```sh
cmake -B build -DPH_ENABLE_GPHOTO2=ON
```

- Linux and macOS only.

## Notes

- Both libraries are LGPL, so they are shipped beside the module, where a user can replace them.
- On Linux, cameras need udev rules and hwdb entries to be opened without root.
