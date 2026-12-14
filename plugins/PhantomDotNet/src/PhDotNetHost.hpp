#pragma once

#include <filesystem>
#include <memory>
#include <string>

// Starts the .NET runtime in this process and hands back callable managed
// functions.
//
// The runtime is started once and never stopped: CoreCLR cannot be unloaded
// from a process. Hot reload therefore happens a level up, in collectible
// AssemblyLoadContexts -- which is exactly why the managed side owns the
// loading and this class only has to get *one* entry point across the boundary.
class PhDotNetHost {
public:
  PhDotNetHost();
  ~PhDotNetHost();

  PhDotNetHost(const PhDotNetHost &) = delete;
  PhDotNetHost &operator=(const PhDotNetHost &) = delete;

  // Start the runtime for `runtimeConfigPath` (the .runtimeconfig.json next to
  // the managed assembly). False with a diagnostic when no runtime of the
  // required version is installed, which is a normal thing to tell a user
  // rather than an error to crash on.
  // `dotnetRoot` is a runtime to start instead of the machine's (the one
  // the bundle carries); empty: the machine's.
  bool initialize(const std::string &runtimeConfigPath,
                  const std::filesystem::path &dotnetRoot = {});
  bool isInitialized() const;

  const std::string &diagnostic() const;

  // Resolve a static managed method as a native function pointer.
  //
  // `typeName` is assembly-qualified ("Phantom.DotNet.Bridge, PhantomDotNet").
  // The method must be marked [UnmanagedCallersOnly]: the bridge is called
  // through raw function pointers, and asking the runtime to build a delegate
  // instead would mean a managed signature per entry point for no gain.
  // Null when it could not be found.
  void *resolveFunction(const std::string &assemblyPath,
                        const std::string &typeName,
                        const std::string &methodName);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
