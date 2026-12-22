#include "PhDotNetPaths.hpp"

#include <os/PhFilePath.hpp>
#include <os/PhProcess.hpp>
#include <plugin/PhPluginManifest.hpp>

#ifndef PH_DOTNET_CLI
#define PH_DOTNET_CLI ""
#endif

#ifndef PH_DOTNET_MANAGED_DIR
#define PH_DOTNET_MANAGED_DIR ""
#endif

namespace fs = std::filesystem;

fs::path phDotNetManagedDir() {
  std::error_code ec;
  const fs::path bundled = PhFilePath::pluginRoot("DotNet") / "managed";
  if (fs::exists(bundled / "PhantomDotNet.dll", ec))
    return bundled;
  return PhFilePath::fromUtf8(PH_DOTNET_MANAGED_DIR);
}

std::string phDotNetCli() {
  return PhProcess::findProgram("dotnet", PH_DOTNET_CLI);
}

fs::path phDotNetRuntimeRoot() {
  std::error_code ec;
  const fs::path root = PhFilePath::pluginRoot("DotNet") / "runtime" /
                        PhPluginManifest::platformTag();
  return fs::is_directory(root / "host" / "fxr", ec) ? root : fs::path();
}
