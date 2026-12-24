#pragma once

#include "codec/3d/Ph3dCodec.hpp"

#include <string>

struct PhStepOptions;

// The meshes made of a STEP file, kept in the project's .phantom/step/ (the
// user's cache folder outside a project): converting a large file takes a
// minute, reading its meshes back a moment.
//
// An entry is found by the file's contents and the options, so it holds
// wherever the project is moved, copied or exported to. Its name leads with a
// tag of the file's path, by which the entry of an earlier version of the same
// file is found and removed.
class PhStepCache {
public:
  PhStepCache(const std::string &path, const std::string &bytes,
              const PhStepOptions &options);

  bool contains() const;
  bool load(Ph3dDecodeResult &out) const;
  void store(const Ph3dDecodeResult &result) const;

  // What an entry holds: the materials, nodes and triangles a STEP file gives.
  static std::string encode(const Ph3dDecodeResult &result);
  static bool decode(const std::string &data, Ph3dDecodeResult &out);

private:
  // The entry's file; empty when there is none.
  std::string find() const;

  std::string _folder;
  std::string _tag;
  std::string _key;
};
