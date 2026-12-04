# Phantom Studio

Phantom Studio is an integrated platform that connects sensing, simulation and
hardware. Scenes are built from 3D scenes, 2D scenes and node graphs, and can run
on their own together with LLMs. Beyond robotics, it applies to projection
mapping, live production and AR, art installations, industrial operations and
other fields.

## Platforms

Tested on:

- Windows x64
- macOS arm64
- Linux x64
- Linux arm64 (Raspberry Pi, Jetson)

## Roadmap

| Stage | Goal |
|---|---|
| **Alpha (current)** | **Developers accomplish tasks by editing the source code** |
| Beta | Developers accomplish tasks with scripts and the editor |
| Production | Dedicated workbenches make each task easy |

## Status

- **API**: not yet refined. Feedback from many users is needed.
- **Compatibility**: not guaranteed between versions until 1.0.
- **Documentation**: there is no API documentation yet.

| Task | Status |
|---|---|
| Robot operation | In development |
| Projection mapping | Production ready |
| Live production AR | Not tested |

## Building

Requirements:

- A C++20 compiler
- CMake 3.27 or later
- Conan 2
- Python 3.11 or later

```sh
git clone --recursive https://github.com/frontline-engineering/PhantomStudio.git
cd PhantomStudio
conan profile detect
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Conan runs during configure and builds the dependencies it has no binaries for, so
the first build takes a while. The editor is `build/bin/PhantomStudio`, and the
player for exported projects is `build/bin/PhantomRuntime`.

Options:

- `-DPH_ENABLE_<PLUGIN>=ON` builds a plugin; see [plugins/](plugins/README.md)
- `-DPH_USE_SYSTEM_QT=ON` uses the system's Qt 6 instead of Conan's
- `-DPH_ENABLE_TESTING=OFF` skips the tests (run them with `ctest` in `build/`)

## License

Apache License 2.0. See [LICENSE](LICENSE). Redistributions, including software
built on Phantom Engine, must carry the attribution in [NOTICE](NOTICE).
