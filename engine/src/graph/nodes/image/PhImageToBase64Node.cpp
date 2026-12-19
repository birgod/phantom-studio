#include "graph/nodes/image/PhImageToBase64Node.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhBase64.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

namespace {
const char *extFor(PhImageToBase64Node::Format f) {
  return f == PhImageToBase64Node::Format::Jpeg ? "jpg" : "png";
}
const char *mediaTypeFor(PhImageToBase64Node::Format f) {
  return f == PhImageToBase64Node::Format::Jpeg ? "image/jpeg" : "image/png";
}
} // namespace

struct PhImageToBase64Node::Impl {
  Format format = Format::Png;
  PhImage *lastImage = nullptr;
  Format lastFormat = Format::Png;
  std::string base64;
  std::string mediaType;
  std::string dataUri;
};

PhImageToBase64Node::PhImageToBase64Node() : _impl(std::make_unique<Impl>()) {
  setName("Image To Base64");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("base64", "string");
  addOutput("mediaType", "string");
  addOutput("dataUri", "string");
}

PhImageToBase64Node::~PhImageToBase64Node() = default;

PhImageToBase64Node::Format PhImageToBase64Node::format() const {
  return _impl->format;
}
void PhImageToBase64Node::setFormat(Format format) {
  if (_impl->format == format)
    return;
  _impl->format = format;
  notifyPropertyChanged("format");
}

void PhImageToBase64Node::process() {
  auto ins = inputs();
  auto outs = outputs();
  std::shared_ptr<PhImage> image =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();

  // Re-encode only when the image or format changed.
  if (image.get() != _impl->lastImage || _impl->format != _impl->lastFormat) {
    _impl->lastImage = image.get();
    _impl->lastFormat = _impl->format;
    _impl->base64.clear();
    _impl->mediaType.clear();
    _impl->dataUri.clear();

    PhByteArray encoded;
    if (image && PhEncodeImage(*image, extFor(_impl->format), encoded) &&
        !encoded.empty()) {
      _impl->base64 = phBase64Encode(encoded.data(), encoded.size());
      _impl->mediaType = mediaTypeFor(_impl->format);
      _impl->dataUri = "data:" + _impl->mediaType + ";base64," + _impl->base64;
    }
  }

  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->base64));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->mediaType));
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(_impl->dataUri));
}

PH_REGISTRATION {
  PhType<PhImageToBase64Node>("ImageToBase64Node")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .begin_enum<PhImageToBase64Node::Format>("Base64Format")
      .value("PNG", PhImageToBase64Node::Format::Png)
      .value("JPEG", PhImageToBase64Node::Format::Jpeg)
      .end_enum()
      .property(
          "format",
          [](const PhImageToBase64Node &n) {
            return static_cast<int>(n.format());
          },
          [](PhImageToBase64Node &n, int v) {
            n.setFormat(static_cast<PhImageToBase64Node::Format>(v));
          })
      .meta(PhMeta::Enum, "Base64Format");
}
