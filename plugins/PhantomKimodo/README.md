# PhantomKimodo

Text to motion with NVIDIA Kimodo, run locally on the CPU or a Vulkan GPU (kimodo.cpp).

## Dependencies

- kimodo.cpp with GGML (Apache-2.0 and MIT), built from source with Vulkan

## Build

```sh
cmake -B build -DPH_ENABLE_KIMODO=ON
```

## Notes

- Model weights are not included; import them into the project as assets.
