#pragma once

#include "core/PhGaussianSplats.hpp"
#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>

// Files of Gaussian splats (PhGaussianSplats). One extension can hold other
// things too (a .ply of plain points), so a codec is asked with the file's
// first bytes as well.
class PH_API PhSplatCodecInterface {
public:
  virtual ~PhSplatCodecInterface() = default;

  virtual const char *name() const = 0;

  // ext: lowercase, without the dot. `head`: the file's first bytes (up to
  // a few kilobytes; empty when not known).
  virtual bool canDecode(std::string_view ext, std::string_view head) const = 0;
  // In the scene's axes. False with the reason in `error`.
  virtual bool decode(const std::string &path, PhGaussianSplats &out,
                      std::string &error) const = 0;

  virtual bool canEncode(std::string_view ext) const = 0;
  virtual bool encode(const std::string &path, const PhGaussianSplats &splats,
                      std::string &error) const = 0;
};

// The codec that reads the file at `path` (its extension and first bytes),
// or null.
PH_API PhSplatCodecInterface *PhSplatCodecFor(const std::string &path);
