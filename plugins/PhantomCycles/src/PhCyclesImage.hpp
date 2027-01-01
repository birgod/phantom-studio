#pragma once

#include <render/PhSceneShot.hpp>

#include <memory>

#include <scene/image_loader.h>

// A picture of a shot, as Cycles asks for it.
class PhCyclesImage : public ccl::ImageLoader {
public:
  enum class Is {
    Color,   // it comes out as linear light
    Numbers, // as the numbers that are in it
    Normals, // those, with the blue that one of two channels leaves out
  };
  PhCyclesImage(std::shared_ptr<const PhSceneShot::Picture> picture, Is is);

  bool load_metadata(ccl::ImageMetaData &metadata,
                     const ccl::ImageLoaderParams &params,
                     ccl::Progress &progress) override;
  bool load_pixels(const ccl::ImageMetaData &metadata, void *pixels) override;
  ccl::string name() const override { return "picture"; }
  bool equals(const ccl::ImageLoader &other) const override;

private:
  std::shared_ptr<const PhSceneShot::Picture> _picture;
  Is _is;
};
