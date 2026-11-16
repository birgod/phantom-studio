#pragma once

#include "reflection/PhApi.hpp"
#include "resource/font/PhFontResource.hpp"

#include <string>

// A font backed by a project/file-system .ttf/.otf. Loaded via the AssetServer
// meta pipeline (extensions ttf/otf).
class PH_API PhFileFontResource : public PhFontResource {
public:
  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;

  bool loadSource(const std::string &path) override;

protected:
  std::string faceFile() const override { return _sourcePath; }

private:
  std::string _sourcePath;
};
