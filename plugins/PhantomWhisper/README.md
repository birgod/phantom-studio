# PhantomWhisper

Local speech-to-text provider built on whisper.cpp.

## Dependencies

- whisper.cpp (MIT), static, CPU

## Build

```sh
cmake -B build -DPH_ENABLE_WHISPER=ON
```

## Notes

- Models are not included; import them into the project as assets.
