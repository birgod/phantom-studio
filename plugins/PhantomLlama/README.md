# PhantomLlama

Local GGUF inference provider built on llama.cpp.

## Dependencies

- llama.cpp (MIT), static, CPU

## Build

```sh
cmake -B build -DPH_ENABLE_LLAMA=ON
```

## Notes

- Models are not included; import GGUF files into the project as assets.
