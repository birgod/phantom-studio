#include "codec/3d/Ph3dCodec.hpp"
#include "codec/PhCodecs.hpp"
#include "codec/audio/PhAudioCodec.hpp"
#include "codec/document/PhDocumentCodec.hpp"
#include "codec/image/PhImageCodec.hpp"
#include "codec/pointcloud/PhPointCloudCodec.hpp"
#include "codec/splat/PhSplatCodec.hpp"
#include "codec/video/PhVideoCodec.hpp"
#include "core/PhImage.hpp"
#include <reflection/PhReflection.hpp>

#include <memory>
#include <string>

// The codec interfaces are reflected so PhCodecRegistry can discover every
// codec deriving from them. They are abstract: no constructor is declared, so
// discovery skips the bases themselves.
namespace {

std::shared_ptr<PhImage> readImage(const std::string &path) {
  auto image = std::make_shared<PhImage>();
  return PhReadImage(path, *image) ? image : nullptr;
}

bool writeImage(const std::string &path,
                const std::shared_ptr<const PhImage> &image) {
  return image && PhWriteImage(path, *image);
}

} // namespace

PH_REGISTRATION {
  PhType<PhImageCodecInterface>("ImageCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "Image decode/encode codec");
  PhType<Ph3dCodecInterface>("Ph3dCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "3D model decode codec");
  PhType<PhPointCloudCodecInterface>("PointCloudCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "Point cloud decode/encode codec");
  PhType<PhSplatCodecInterface>("SplatCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "Gaussian splat decode/encode codec");
  PhType<PhVideoCodecInterface>("VideoCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "Compressed video stream decode codec");
  PhType<PhAudioCodecInterface>("AudioCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "Audio file decode/encode codec");
  PhType<PhDocumentCodecInterface>("DocumentCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "Document as text codec");
  PhModule("Codec")
      .function("readImage", &readImage)
      .params({"path"})
      .meta(PhMeta::Description,
            "The image in a file (PNG, JPEG and what plugins read); null when "
            "it cannot be read. project:// paths work.")
      .function("writeImage", &writeImage)
      .params({"path", "image"})
      .meta(PhMeta::Description,
            "Writes an image to a file, in the format its extension names "
            "(.png, .jpg). False when it could not.");
}
