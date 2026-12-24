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
- The CUDA builds bundle the CUDA they run on. On Linux it comes with LibTorch. On Windows it is copied from the machine that builds, which needs CUDA of the same version (13.5 for `cu135`) with CUPTI, and cuDNN 9; the bundle is then about 3 GB. Set `PH_TORCH_CUDA_DIR` (the CUDA folder) and `PH_TORCH_CUDNN_DIR` (the folder of `cudnn64_9.dll`) where they are not installed in their usual places. Without them the build warns, and the plugin does not load.
