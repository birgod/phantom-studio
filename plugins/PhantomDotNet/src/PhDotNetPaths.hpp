#pragma once

#include <filesystem>
#include <string>

// Where the plugin's managed assembly (PhantomDotNet.dll and its
// runtimeconfig) is: the bundle's copy, or the build tree's where there is no
// bundle.
std::filesystem::path phDotNetManagedDir();

// The dotnet CLI of this machine, whose SDK compiles the scripts.
std::string phDotNetCli();

// The .NET runtime the bundle carries, as a dotnet root; empty when it
// carries none, and the machine's is used.
std::filesystem::path phDotNetRuntimeRoot();
