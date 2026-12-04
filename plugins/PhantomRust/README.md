# PhantomRust

Rust scripting, compiled to a cdylib the engine loads.

## Dependencies

- Rust toolchain (not via Conan): `cargo` on the build machine and where scripts are compiled

## Build

```sh
cmake -B build -DPH_ENABLE_RUST=ON
```

- Found from `CARGO_HOME`, `PATH`, `~/.cargo/bin` or rustup. Without it the plugin is skipped.
