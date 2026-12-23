#include "asset/preview/PhSvgPreviewProvider.hpp"

#include "codec/vector/PhSvg.hpp"
#include "core/PhImage.hpp"
#include "os/PhFile.hpp"

std::shared_ptr<PhImage>
PhSvgPreviewProvider::generate(const PhAsset &, const std::string &sourcePath,
                               int size) {
  PhFile file(sourcePath);
  if (!file.open(PhFile::ReadOnly))
    return nullptr;
  return PhSvg::image(file.readAll(), size);
}
