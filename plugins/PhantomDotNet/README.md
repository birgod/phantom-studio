# PhantomDotNet

Hosts the .NET runtime so scripts can be written in C#.

## Dependencies

- The .NET SDK, to build (not via Conan): the `dotnet` CLI and the nethost library
- The .NET runtime it carries: Microsoft's build, through the local Conan recipe
  `conan/recipes/dotnet-runtime`

## Build

```sh
cmake -B build -DPH_ENABLE_DOTNET=ON
```

- The SDK is found from `DOTNET_ROOT`, `PATH` or `~/.dotnet`. Without one the plugin is skipped.
  A distribution's own build of .NET (Arch's `arch-x64`) is found too.

## What the bundle carries

- `managed/`: `PhantomDotNet.dll`, the engine's side in C#
- `runtime/<platform>/`: the .NET runtime as a dotnet root (`host/fxr`, `shared/Microsoft.NETCore.App`), started
  instead of the machine's. The machine needs no .NET to run C# scripts.
- Not the SDK: compiling the project's scripts and restoring their NuGet packages need the author to install it.
  An export carries the scripts' build (`.phantom/csharp/bin`), so the machine that runs it does not.
