#include "codec/3d/PhModelOpacity.hpp"

#include "codec/3d/PhModelPictures.hpp"
#include "core/PhSideBySide.hpp"

#include <algorithm>
#include <vector>

namespace {

bool isJpeg(const PhByteArray &file) {
  return file.size() > 2 && file.data()[0] == 0xff && file.data()[1] == 0xd8;
}

// Whether nothing is seen through a picture; not of one that cannot be read.
bool isWhole(const Ph3dDecodeTexture &texture) {
  if (texture.picture)
    return false;
  // Where only the file is there it stays so: that is how it is found again
  // compressed.
  Ph3dDecodeTexture read;
  const Ph3dDecodeTexture *with = &texture;
  if (texture.encoded.size() > 0) {
    if (isJpeg(texture.encoded)) // has no alpha
      return true;
    read.encoded = texture.encoded;
    if (!phDecodeModelPicture(read))
      return false;
    with = &read;
  }
  if (with->width <= 0 || with->height <= 0 || with->data.empty())
    return false;
  if (with->channels != 4)
    return with->channels == 1 || with->channels == 3;
  const size_t count = static_cast<size_t>(with->width) * with->height;
  if (with->data.size() < count * 4)
    return false;
  const uint8_t *pixels = with->data.data();
  for (size_t i = 0; i < count; ++i)
    if (pixels[i * 4 + 3] != 255)
      return false;
  return true;
}

} // namespace

void phSettleModelOpacity(Ph3dDecodeResult &model) {
  // Those of which only the picture may be seen through.
  std::vector<char> isAsked(model.materials.size(), 0);
  for (size_t i = 0; i < model.materials.size(); ++i) {
    const Ph3dDecodeMaterial &material = model.materials[i];
    isAsked[i] =
        material.transparent && material.baseColor.a >= 1.0f &&
        material.transmissionWeight <= 0.0f && material.baseColorMap >= 0 &&
        static_cast<size_t>(material.baseColorMap) < model.textures.size();
  }
  for (const Ph3dDecodePrimitive &primitive : model.primitives)
    if (primitive.material >= 0 &&
        static_cast<size_t>(primitive.material) < isAsked.size() &&
        isAsked[primitive.material] &&
        std::ranges::any_of(primitive.mesh.vertices,
                            [](const Ph3dDecodeVertex &vertex) {
                              return vertex.color.a < 1.0f;
                            }))
      isAsked[primitive.material] = 0;

  std::vector<size_t> maps;
  for (size_t i = 0; i < isAsked.size(); ++i)
    if (isAsked[i])
      maps.push_back(static_cast<size_t>(model.materials[i].baseColorMap));
  std::ranges::sort(maps);
  maps.erase(std::ranges::unique(maps).begin(), maps.end());
  std::vector<char> whole(model.textures.size(), 0);
  phSideBySide(maps.size(), [&](size_t i) {
    whole[maps[i]] = isWhole(model.textures[maps[i]]);
  });
  for (size_t i = 0; i < isAsked.size(); ++i)
    if (isAsked[i] && whole[model.materials[i].baseColorMap])
      model.materials[i].transparent = false;
}
