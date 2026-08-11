#pragma once

#include "PhRustAbi.hpp"

#include <memory>
#include <string>

// One generation of a project's compiled scripts.
//
// A build produces a cdylib; loading it is how its classes come to exist. The
// next build produces another, and this one is left behind.
//
// It is left behind *deliberately*, and this is the one thing about the Rust
// backend that is not simply the C# backend rewritten. Measured on glibc, with
// a scene thread that has run script code:
//
//   100 reloads, old libraries leaked : +355.6 kB per reload
//   100 reloads, old libraries closed : +356.0 kB per reload
//
// dlclose returns success and frees nothing, because the loader is holding the
// object for a thread-local destructor that has not run yet -- and every thread
// that has executed a script has one. Closing therefore buys no memory at all,
// while a library closed under a live thread corrupts the next load: reproduced
// as a segfault on the very first load after such a close.
//
// So there is no unload path here, and there should not be one. The cost is
// address space for the length of an editing session, which is what the .NET
// side pays a collectible load context to avoid.
class PhRustLibrary {
public:
  ~PhRustLibrary();

  PhRustLibrary(const PhRustLibrary &) = delete;
  PhRustLibrary &operator=(const PhRustLibrary &) = delete;

  // Loads `path` and resolves the whole script API against it. Null when the
  // file will not map, does not export the API, or answers with an ABI this
  // build does not speak -- `diagnostic` says which.
  //
  // The caller passes a path nothing has loaded before. Two generations must
  // not share a file name: the loader answers a repeated name with the mapping
  // it already has, which would silently keep running the previous build.
  static std::shared_ptr<PhRustLibrary> load(const std::string &path,
                                             std::string &diagnostic);

  const PhRustScriptApi &api() const { return _api; }
  const std::string &path() const { return _path; }

private:
  PhRustLibrary() = default;

  void *_handle = nullptr;
  std::string _path;
  PhRustScriptApi _api{};
};
