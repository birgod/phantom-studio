#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhColorLut.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

class PhTextureResource;

/**
 * @brief A 3D colour lookup table as an asset (`.cube`)
 *
 * What a colour correction looks colours up in. Holds the table and, while
 * enabled, the texture a shader reads it from.
 *
 * **Not a texture resource**, though it owns one: a table is not a picture, and
 * as a texture type it would be offered wherever a sprite asks for something
 * to show. The texture is reached through texture() by the one thing that
 * knows how to read it (shader/coloradjust.hlsli).
 */
class PH_API PhColorLutResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhColorLutResource();
  ~PhColorLutResource() override;

  PhColorLutResource(const PhColorLutResource &) = delete;
  PhColorLutResource &operator=(const PhColorLutResource &) = delete;

  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;

  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  // The table. Invalid until a file has been read, or one has been set.
  const PhColorLut &lut() const;
  // A table made in code rather than read from a file.
  void setLut(PhColorLut lut);

  int getLutSize() const;
  const std::string &getTitle() const;

  // The table laid out as PhColorLut::layout() says, or null while there is no
  // valid table. Uploaded on first use.
  PhTextureResource *texture() const;

protected:
  void onLoad() override;
  void onReload() override;
  void onEnable() override;
  void onDisable() override;
};
