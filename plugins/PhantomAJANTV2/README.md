# PhantomAJANTV2

SDI video and audio capture and output through AJA NTV2 cards.

## Dependencies

- AJA NTV2 SDK, libajantv2 (MIT), built from source

## Build

```sh
cmake -B build -DPH_ENABLE_AJANTV2=ON
```

## Notes

- Using a card needs AJA's driver installed on the machine.
