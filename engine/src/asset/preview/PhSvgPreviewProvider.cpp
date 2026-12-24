#include "asset/preview/PhSvgPreviewProvider.hpp"

#include "codec/vector/PhSvg.hpp"
#include "core/PhImage.hpp"
#include "os/PhFile.hpp"
#include "render/PhVectorDocument2d.hpp"
#include "scene/PhSceneRuntime.hpp"

#include <mutex>

std::shared_ptr<PhImage>
PhSvgPreviewProvider::generate(const PhAsset &, const std::string &sourcePath,
                               int size) {
  PhFile file(sourcePath);
  if (!file.open(PhFile::ReadOnly))
    return nullptr;
  const auto read = PhSvg::read(file.readAll());
  if (!read.document)
    return nullptr;
  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  return PhVectorDocument2d::image(*read.document, size);
}
