#pragma once

#include <core/PhDiagnostic.hpp>
#include <resource/PhResource.hpp>
#include "PhIlda.hpp"

#include <memory>
#include <string>

// A picture or an animation from an ILDA file (PhIlda.hpp), played by
// PhIldaPlayerNode.
class PhIldaResource : public PhResource {
public:
  PhIldaResource();
  ~PhIldaResource() override;

  PhIldaResource(const PhIldaResource &) = delete;
  PhIldaResource &operator=(const PhIldaResource &) = delete;

  // Null where there is none, or not yet. From any thread.
  std::shared_ptr<const PhIldaFile> file() const;

  void setSourcePath(const std::string &path);
  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  int frameCount() const;
  // Which projectors it has frames for: "0, 1".
  std::string projectors() const;
  PhDiagnostic status() const;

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
