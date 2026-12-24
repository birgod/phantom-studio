#pragma once

#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// A prefab as its file has it: read once for everywhere it is used.
struct PhPrefabDefinition {
  // As the project names it (PhFilePath::shorten).
  std::string path;
  // The node and all under it, without what follows.
  PhArchive root;
  // What a use of it may have otherwise, a line each (PhPrefabUse::controls).
  std::vector<std::string> controls;
  // Why there is none.
  std::string error;
};

// The prefabs that open scenes use, kept up with their files: one that is
// written, here or by another program, is made again wherever it is used.
class PH_API PhPrefabServer : public PhSubsystem {
public:
  PhPrefabServer();
  ~PhPrefabServer() override;

  bool initialize() override { return true; }
  void finalize() override { clear(); }
  // Once a frame, on the main thread.
  void update();
  void clear();

  // Any thread. As it was read last, or read now when it never was; one with
  // an `error` when there is none.
  std::shared_ptr<const PhPrefabDefinition> find(const std::string &path);
  // Another one whenever it reads otherwise than before.
  uint64_t stampOf(const std::string &path) const;

  // Writes it, for update() to tell all that use it. False when it cannot be.
  bool write(const PhPrefabDefinition &definition);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
