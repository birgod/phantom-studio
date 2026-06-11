#pragma once

#include "PhApi.hpp"
#include "PhFont.hpp"
#include <string>

// A font backed by a project/file-system .ttf/.otf. Loaded via the AssetServer
// meta pipeline (extensions ttf/otf).
class PH_API PhFileFont : public PhFont {
public:
  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;

  bool loadSource(const std::string &path) override;

protected:
  std::string faceFile() const override { return _sourcePath; }

private:
  std::string _sourcePath;
};
