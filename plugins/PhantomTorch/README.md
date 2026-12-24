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
- On Linux the CUDA builds bundle CUDA and cuDNN. On Windows they do not: the plugin needs the DLLs of the matching CUDA version, cuDNN 9 and CUPTI (in the CUDA toolkit, `extras/CUPTI/lib/x64`), and does not load without them. Copy them beside the plugin's module, in `bin/windows-x64` of its bundle, again after each build of the plugin, which clears that folder: the engine does not search `PATH` for them.
