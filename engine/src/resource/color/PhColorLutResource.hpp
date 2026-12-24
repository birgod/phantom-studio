#pragma once

#include "core/PhLease.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhColorLut.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

class PhGpuTexture;
class PhTextureResource;

// A table and the texture a shader reads it from, made together and replaced
// together: a shader never reads one table's layout from another's texture,
// and the texture lives as long as anything holds the table.
struct PH_API PhColorLutTable {
  PhColorLut lut;
  // Laid out as PhColorLut::layout() says; null for an invalid table.
  std::shared_ptr<PhTextureResource> texture;
  // The texture's GPU copy, while the resource is enabled; let go with the last
  // holder of the table. Not part of what the table is, and changed under the
  // resource's lock.
  mutable PhLease<PhTextureResource> textureUse;

  // A table and the texture of it, not on the GPU yet.
  static std::shared_ptr<PhColorLutTable> make(PhColorLut lut);
  // Takes textureUse: the texture goes to the GPU, on this thread.
  void useTexture() const;
  // What a shader binds; null until the texture is on the GPU.
  PhGpuTexture *gpuTexture() const;

  // Both where the texture's type is complete: MSVC defines an exported
  // class's implicit constructor in every file that sees it, and its unwinding
  // destroys the lease.
  PhColorLutTable();
  ~PhColorLutTable();
};

/**
 * @brief A 3D colour lookup table as an asset (`.cube`, and what the lookup
 * table codecs of plugins read)
 *
 * What a colour correction looks colours up in. Holds the table and, while
 * enabled, the texture a shader reads it from. The file is read on a loading
 * thread; a new one (or a reload) replaces the table whole.
 *
 * **Not a texture resource**, though it owns one: a table is not a picture, and
 * as a texture type it would be offered wherever a sprite asks for something
 * to show. The texture is reached through table() by the one thing that knows
 * how to read it (shader/coloradjust.hlsli).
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
  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  // The table as it is now, never null (its lut invalid until a file has been
  // read, or one has been set). Held by whatever draws with it for the frame.
  std::shared_ptr<const PhColorLutTable> table() const;
  // A table made in code rather than read from a file.
  void setLut(PhColorLut lut);

  int lutSize() const;
  std::string title() const;

  bool loadsInBackground() const override;
  // A table read from its file is let go while nothing uses it, and read
  // again when something does; one set in code is not.
  size_t contentBytes() const override;
  bool canReleaseContent() const override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onReload() override;
  void onEdited() override;
  void onEnable() override;
  void onDisable() override;
};
