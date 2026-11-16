#pragma once

#include <resource/texture/PhTextureResource.hpp>

#include <memory>
#include <string>

// A Syphon server as a texture.
//
// A texture rather than a media input (PhMediaResource), as with Spout: a media
// source hands out frames in CPU memory, and the whole point of Syphon is that
// the picture never leaves the GPU. Here the engine samples the server's
// IOSurface itself (adoptGpuTexture), so a server at 4K costs no copy and no
// read-back at all.
//
// The cost of that choice is acquireImage(): there are no CPU pixels to hand a
// consumer that processes on the CPU, and it returns null, as a render texture
// does.
class PhSyphonTextureResource : public PhTextureResource {
public:
  PhSyphonTextureResource();
  ~PhSyphonTextureResource() override;

  PhSyphonTextureResource(const PhSyphonTextureResource &) = delete;
  PhSyphonTextureResource &operator=(const PhSyphonTextureResource &) = delete;

  // "App - Name" as the server list shows it, or a server name on its own.
  // Empty means the first server there is.
  void setServerName(const std::string &name);
  std::string getServerName() const;

  // Servers on this computer, for the property panel's dropdown.
  std::string getServerListStr() const;

  bool isReceiving() const;

  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override { return true; }

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
