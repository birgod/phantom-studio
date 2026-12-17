# PhantomTorch

LibTorch inference and training backend for the ML server.

## Dependencies

- LibTorch (BSD-3-Clause), PyTorch's prebuilt archives, shared

## Build

```sh
cmake -B build -DPH_ENABLE_TORCH=ON
```

- `-DPH_TORCH_DEVICE=cpu|cu132|cu134|cu135|rocm10.1|rocm10.2` (default `cpu`). CUDA builds exist for Linux x64 and Windows x64, ROCm for Linux x64.
- No build for Linux arm64. On Windows, Release runtime only.

## Notes

- The bundle is large (about 500 MB for the CPU build).
