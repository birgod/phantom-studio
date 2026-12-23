#include "graph/nodes/image/PhImageLoadNode.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "graph/PhGraphPort.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <memory>

struct PhImageLoadNode::Impl {
  std::string path;
  std::string loadedPath;
  bool loadAttempted = false;
  std::shared_ptr<PhImage> image;
};

PhImageLoadNode::PhImageLoadNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Load");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addOutput("image", "image");
  addOutput("width", "number");
  addOutput("height", "number");
}

PhImageLoadNode::~PhImageLoadNode() = default;

const std::string &PhImageLoadNode::path() const { return _impl->path; }

void PhImageLoadNode::setPath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->path == shortened)
    return;
  _impl->path = shortened;
  notifyPropertyChanged("path");
}

void PhImageLoadNode::onStart() {
  _impl->loadedPath.clear();
  _impl->loadAttempted = false;
  _impl->image.reset();
}

void PhImageLoadNode::process() {
  // Reload only when the path changed since the last attempt.
  if (!_impl->loadAttempted || _impl->path != _impl->loadedPath) {
    _impl->loadAttempted = true;
    _impl->loadedPath = _impl->path;
    if (_impl->path.empty()) {
      _impl->image.reset();
    } else {
      auto image = std::make_shared<PhImage>();
      _impl->image = PhReadImage(_impl->path, *image) ? image : nullptr;
      // The image nodes work on 8 bits; an Image Texture keeps the light.
      if (_impl->image && PhImageOps::needsExpansion(_impl->image->format()))
        _impl->image = PhImageOps::convert(*_impl->image, PhPixelFormat::RGBA8);
    }
  }

  const int width = _impl->image ? _impl->image->width() : 0;
  const int height = _impl->image ? _impl->image->height() : 0;

  auto outs = outputs();
  if (outs.size() > 0)
    outs[0]->setValue(_impl->image ? PhVariant(_impl->image) : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(width));
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(height));
}

PH_REGISTRATION {
  PhType<PhImageLoadNode>("ImageLoadNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Image")
      .property("path", &PhImageLoadNode::path, &PhImageLoadNode::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter,
            "Images (*.png *.jpg *.jpeg *.bmp *.tga *.gif *.webp *.exr "
            "*.hdr)");
}
