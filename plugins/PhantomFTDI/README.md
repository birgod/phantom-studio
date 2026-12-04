# PhantomFTDI

FTDI USB chips as a pin header: GPIO, SPI and I2C over MPSSE (FT232H / FT2232H / FT4232H / FT2232D), bit-bang GPIO on the others.

## Dependencies

- libftdi (LGPL-2.1), shared
- libusb (LGPL-2.1), shared

## Build

```sh
cmake -B build -DPH_ENABLE_FTDI=ON
```

## Notes

- Both libraries are LGPL, so they are linked dynamically and shipped beside the module with their licences, where a user can replace them.
