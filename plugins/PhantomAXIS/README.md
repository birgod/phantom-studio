# PhantomAXIS

AXIS network cameras over VAPIX: Motion JPEG over HTTP as a camera device, with Digest or Basic authentication.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_AXIS=ON
```

- On by default; `-DPH_ENABLE_AXIS=OFF` leaves it out.
