#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhVectorDocument.hpp"
#include "core/PhVectorPicture.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

// A drawing of outlines from an SVG file (PhSvg says what of one is read),
// sharp at any size: shown in a layer by SVG (PhSvgLayerComponent), and given
// a thickness in a 3D scene by SVG 3D (PhSvgComponent3d).
class PH_API PhSvgResource : public PhResource {
public:
  PhSvgResource();
  ~PhSvgResource() override;

  PhSvgResource(const PhSvgResource &) = delete;
  PhSvgResource &operator=(const PhSvgResource &) = delete;

  struct Drawing {
    std::shared_ptr<const PhVectorDocument> document;
    PhVectorPicture picture;          // of the document
    PhVectorPicture::Surface surface; // of the picture
    // What of the document the picture has not, in words ("masks and blur").
    std::string notInPicture;
  };
  // Null where there is none, or not yet. Replaced whole: one already taken
  // stays as it was. From any thread.
  std::shared_ptr<const Drawing> drawing() const;

  void setSourcePath(const std::string &path);
  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  // As the file gives it, in its units, which are pixels. (0, 0) without one.
  PhVector2f size() const;
  int shapeCount() const;
  // What of the file is not shown, or why it could not be read.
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
