# PhantomPython

Python scripting, bound from reflection.

## Dependencies

- pybind11 (BSD-3-Clause)
- CPython (PSF-2.0): carried in the bundle on Windows, the system's elsewhere

## Build

```sh
cmake -B build -DPH_ENABLE_PYTHON=ON
```

- `-DPH_PYTHON_USE_SYSTEM=ON|OFF`: build against the system's Python instead of carrying one. Default `OFF` on Windows; other platforms only support `ON` for now.
