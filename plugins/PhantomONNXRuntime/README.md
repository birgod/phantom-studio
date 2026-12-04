# PhantomONNXRuntime

ONNX Runtime inference backend for the ML server.

## Dependencies

- ONNX Runtime (MIT), Microsoft's prebuilt NuGet packages, shared

## Build

```sh
cmake -B build -DPH_ENABLE_ONNXRUNTIME=ON
```

- `-DPH_ONNXRUNTIME_DEVICE=cpu|cuda13` (default `cpu`). CUDA builds exist for Linux x64 and Windows x64.

## Notes

- The CUDA build does not bundle CUDA or cuDNN: the machine running it needs the CUDA 13 runtime and cuDNN. Without them it falls back to the CPU.
- Models are not included; import them into the project as assets.
