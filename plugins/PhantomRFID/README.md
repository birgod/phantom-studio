# PhantomRFID

RFID / NFC readers: chips driven directly (RC-S380, MFRC522, RDM6300, PN532, keyboard wedges) and readers through liblogicalaccess (PC/SC, USB, serial).

## Dependencies

- liblogicalaccess (LGPL-3.0-or-later), shared
- libusb (LGPL-2.1), shared

## Build

```sh
cmake -B build -DPH_ENABLE_RFID=ON
```

## Notes

- Both libraries are LGPL, so they are linked dynamically and shipped beside the module, where a user can replace them.
