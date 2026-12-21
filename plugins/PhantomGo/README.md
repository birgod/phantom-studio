# PhantomGo

Go scripting, compiled to a shared library the engine loads.

**In progress**: it loads and reloads Go libraries, and registers no language yet.

## Dependencies

- Go toolchain (not via Conan): `go` on the build machine and where scripts are compiled
- A C compiler for cgo there too: gcc or clang, on Windows MinGW's

## Build

```sh
cmake -B build -DPH_ENABLE_GO=ON
```

- Found from `GOROOT`, `PATH` or `/usr/local/go`. Without either tool the plugin is skipped.
