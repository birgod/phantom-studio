#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

struct PhSpriteFrames;

// Where the pictures of a sheet lie in it and how they follow one another, from
// the JSON file of the program that packed them (PhSpriteFrames says which).
// The sheet itself is a texture of its own: a sprite is given both
// (PhSpriteSheetHost).
class PH_API PhSpriteSheetResource : public PhResource {
public:
  PhSpriteSheetResource();
  ~PhSpriteSheetResource() override;

  PhSpriteSheetResource(const PhSpriteSheetResource &) = delete;
  PhSpriteSheetResource &operator=(const PhSpriteSheetResource &) = delete;

  // Never null: without any where there is no file, or not yet. Replaced whole:
  // one already taken stays as it was. From any thread.
  std::shared_ptr<const PhSpriteFrames> frames() const;
  int frameCount() const;
  std::vector<std::string> animations() const;
  // Why it could not be read.
  PhDiagnostic status() const;

  // Whether the file at `path` is such a one (PhMeta::ClaimsFile).
  static bool claimsFile(const std::string &path);

  void setSourcePath(const std::string &path);
  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  bool loadsInBackground() const override;
  size_t contentBytes() const override;
  bool canReleaseContent() const override;

protected:
  void onLoad() override;
  void onReload() override;
  void onEdited() override;
  void onUnload() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
