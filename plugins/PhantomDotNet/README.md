# PhantomDotNet

Hosts the .NET runtime so scripts can be written in C#.

## Dependencies

- The .NET SDK (not via Conan): the `dotnet` CLI and the nethost library

## Build

```sh
cmake -B build -DPH_ENABLE_DOTNET=ON
```

- Found from `DOTNET_ROOT`, `PATH` or `~/.dotnet`. Without them the plugin is skipped.
