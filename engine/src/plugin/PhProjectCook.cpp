#include "plugin/PhProjectCook.hpp"

#include "asset/PhAssetMeta.hpp"
#include "codec/3d/PhCookedModel.hpp"
#include "codec/3d/PhModelOpacity.hpp"
#include "codec/PhCodecs.hpp"
#include "codec/image/PhCookedPicture.hpp"
#include "core/PhImage.hpp"
#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <algorithm>
#include <memory>
#include <string_view>
#include <utility>

namespace {

// These and no type made of them: one of those reads its file in its own way.
constexpr std::string_view kPicture = "ImageTextureResource";
constexpr std::string_view kModel = "SceneContainer3dResource";

// By the names of PhTextureCompression, which PhMeta::PictureUse has too.
std::optional<PhPictureUse> useNamed(std::string_view name) {
  if (name == "Color")
    return PhPictureUse::Color;
  if (name == "Normal")
    return PhPictureUse::Normal;
  if (name == "Data")
    return PhPictureUse::Data;
  return std::nullopt;
}

std::string textOf(const PhArchive *node, const char *key) {
  const PhArchive *found = node ? node->find(key) : nullptr;
  return found && found->isString() ? found->asString() : std::string{};
}

bool isInId(char c) {
  return PhString::isAsciiAlnum(static_cast<unsigned char>(c)) || c == '-' ||
         c == '_';
}

} // namespace

PhProjectCook::PhProjectCook(bool compressesPictures)
    : _compressesPictures(compressesPictures) {}

void PhProjectCook::addAsset(const PhArchive &asset,
                             const std::string &source) {
  Asset added{textOf(&asset, "id"), textOf(&asset, "type"), {}, {}};
  if (added.id.empty() || source.empty())
    return;
  if (const PhArchive *changed = asset.find("overrides"))
    added.changed = *changed;
  if (const PhArchive *parts = asset.find("subresourceOverrides"))
    added.parts = *parts;
  if (added.type == kPicture || added.type == kModel)
    _uses.try_emplace(added.id);
  _assets[source].push_back(std::move(added));
}

void PhProjectCook::use(const std::string &name,
                        std::optional<PhPictureUse> as) {
  // Whatever names no picture or model is of no interest.
  if (!_uses.contains(name.substr(0, name.find('#'))))
    return;
  Uses &uses = _uses[name];
  if (!as)
    uses.otherwise = true;
  else
    uses.as = uses.as ? phUseForBoth(*uses.as, *as) : *as;
}

void PhProjectCook::look(const PhArchive &node, PhTypeInfo *owner,
                         std::optional<PhPictureUse> as) {
  if (node.isString()) {
    const std::string text = node.asString();
    if (_uses.contains(text.substr(0, text.find('#'))))
      use(text, as);
    else // in the midst of something else: code, a list in one string
      lookThroughText(text);
  } else if (node.isArray()) {
    for (const PhArchive &element : node.elements())
      look(element, nullptr, as);
  } else if (node.isObject()) {
    if (const std::string type = textOf(&node, "__type"); !type.empty())
      owner = PhTypeRegistry::findType(type);
    for (const auto &[key, value] : node.members()) {
      PhPropertyInfo *property =
          owner ? owner->resolveProperty(key, nullptr, nullptr) : nullptr;
      // Below here the keys are a value's own, not this type's.
      look(value, nullptr,
           property ? useNamed(property->meta(PhMeta::PictureUse))
                    : std::nullopt);
    }
  }
}

void PhProjectCook::lookThrough(const PhArchive &document) {
  look(document, nullptr, {});
}

void PhProjectCook::lookThroughAsset(const PhArchive &asset) {
  if (const PhArchive *changed = asset.find("overrides"))
    look(*changed, PhTypeRegistry::findType(textOf(&asset, "type")), {});
  if (const PhArchive *parts = asset.find("subresourceOverrides");
      parts && parts->isObject())
    for (const auto &[name, changed] : parts->members())
      look(changed,
           name.starts_with("mat:")
               ? PhTypeRegistry::findType("PbrMaterial3dResource")
               : nullptr,
           {});
}
void PhProjectCook::lookThroughText(const std::string &text) {
  for (auto at = text.begin(); at != text.end();) {
    at = std::find_if(at, text.end(), isInId);
    const auto end = std::find_if_not(at, text.end(), isInId);
    if (at != end)
      use(std::string(at, end), {});
    at = end;
  }
}

bool PhProjectCook::isModel(const std::string &source) const {
  const auto it = _assets.find(source);
  return it != _assets.end() && it->second.size() == 1 &&
         it->second.front().type == kModel;
}

bool PhProjectCook::isCooked(const std::string &source) const {
  const auto it = _assets.find(source);
  return it != _assets.end() &&
         std::ranges::all_of(it->second, [](const Asset &asset) {
           return asset.type == kPicture || asset.type == kModel;
         });
}

std::optional<PhPictureUse>
PhProjectCook::compressionOf(const PhArchive *changed, const std::string &name,
                             std::optional<PhPictureUse> known,
                             bool hasPixels) const {
  const std::string chosen = textOf(changed, "compression");
  if (!_compressesPictures || chosen == "None" ||
      !textOf(changed, "colorSpace").empty())
    return std::nullopt;
  if (const auto as = useNamed(chosen))
    return as;
  // To be seen pixel by pixel.
  if (hasPixels || textOf(changed, "minFilter") == "Nearest" ||
      textOf(changed, "magFilter") == "Nearest")
    return std::nullopt;
  const auto it = _uses.find(name);
  if (it == _uses.end())
    return known;
  if (it->second.otherwise)
    return std::nullopt;
  return known && it->second.as ? phUseForBoth(*known, *it->second.as)
                                : (known ? known : it->second.as);
}

std::optional<std::vector<uint8_t>>
PhProjectCook::cook(const std::string &source,
                    const std::filesystem::path &file) {
  const auto it = _assets.find(source);
  if (it == _assets.end())
    return std::nullopt;
  if (isModel(source))
    return cookModel(it->second.front(), file);
  if (std::ranges::all_of(it->second, [](const Asset &asset) {
        return asset.type == kPicture;
      }))
    return cookPicture(it->second, file);
  return std::nullopt;
}

std::optional<std::vector<uint8_t>>
PhProjectCook::cookPicture(const std::vector<Asset> &assets,
                           const std::filesystem::path &file) {
  std::optional<PhPictureUse> as;
  for (const Asset &asset : assets) {
    const auto its = compressionOf(&asset.changed, asset.id, {}, false);
    if (!its)
      return std::nullopt;
    as = as ? phUseForBoth(*as, *its) : *its;
  }
  auto picture = std::make_shared<PhImage>();
  if (!as || !PhReadImage(PhFilePath::toUtf8(file), *picture))
    return std::nullopt;
  const auto compressed = phCompressPicture(std::move(picture), *as);
  if (!compressed)
    return std::nullopt;
  ++_compressed;
  return phWriteCookedPicture(*compressed);
}

std::optional<std::vector<uint8_t>>
PhProjectCook::cookModel(const Asset &asset,
                         const std::filesystem::path &file) {
  const Ph3dCodecInterface *codec =
      Ph3dCodecForExtension(PhFilePath::toUtf8(file.extension()));
  Ph3dDecodeResult model;
  // One that comes in versions is read again when another is chosen.
  if (!codec || !codec->decode(PhFilePath::toUtf8(file), model) ||
      !model.variantSets.empty() ||
      // Its file is read as it plays.
      std::ranges::any_of(model.primitives, [](const auto &primitive) {
        return !primitive.moves.empty();
      }))
    return std::nullopt;
  phSettleModelOpacity(model);
  auto uses = phModelPictureUses(model);
  const auto names = ph3dPartNames(model.textures);
  for (size_t i = 0; i < uses.size(); ++i) {
    const std::string name = "tex:textures/" + names[i];
    const Ph3dDecodeTexture &texture = model.textures[i];
    uses[i] =
        compressionOf(asset.parts.find(name), asset.id + "#" + name, uses[i],
                      texture.minFilter == PhTextureFilter::Nearest ||
                          texture.magFilter == PhTextureFilter::Nearest);
  }
  _compressed += phCompressModelPictures(model, uses);
  return phWriteCookedModel(model);
}
