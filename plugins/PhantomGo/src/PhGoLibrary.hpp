#pragma once

#include <memory>
#include <string>

// One generation of a project's compiled Go scripts.
//
// Each build is a shared library with a Go runtime of its own -- heap,
// collector, threads -- and a reload loads the next beside it. Go cannot be
// unloaded, so the old one stays: about six idle threads and 2.5 MB each.
//
// ⚠️ Several Go runtimes in one process is something Go itself does not
// support. What breaks is signals, which phLoadRuntimeModule settles.
class PhGoLibrary {
public:
  PhGoLibrary(const PhGoLibrary &) = delete;
  PhGoLibrary &operator=(const PhGoLibrary &) = delete;

  // Loads `path` and waits for its runtime to be up. Null with a `diagnostic`
  // when it does not load or is not a script library.
  //
  // ⚠️ A path nothing has loaded before: the loader answers a repeated name with
  // the library it already has.
  static std::shared_ptr<PhGoLibrary> load(const std::string &path,
                                           std::string &diagnostic);

  // An exported function, or null.
  void *findSymbol(const char *name) const;

private:
  PhGoLibrary() = default;

  void *_handle = nullptr;
};
