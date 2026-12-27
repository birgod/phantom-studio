#include "codec/3d/PhCookedModel.hpp"

#include "codec/image/PhCookedPicture.hpp"
#include "core/PhImage.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {

constexpr std::string_view kMagic = "PHCMDL07";

// What is written and read as it is in memory: numbers side by side.
template <typename T> struct IsPlain : std::false_type {};
template <typename T>
  requires(std::is_arithmetic_v<T> || std::is_enum_v<T>)
struct IsPlain<T> : std::true_type {};
template <> struct IsPlain<PhVector2f> : std::true_type {};
template <> struct IsPlain<PhVector3f> : std::true_type {};
template <> struct IsPlain<PhVector4f> : std::true_type {};
template <> struct IsPlain<PhQuaternionf> : std::true_type {};
template <> struct IsPlain<PhMatrix4f> : std::true_type {};
template <> struct IsPlain<PhColor> : std::true_type {};
template <> struct IsPlain<Ph3dDecodeVertex> : std::true_type {};
template <> struct IsPlain<PhUvPlacement> : std::true_type {};
template <> struct IsPlain<PhMapPlacement> : std::true_type {};
template <> struct IsPlain<std::array<uint16_t, 4>> : std::true_type {};
static_assert(sizeof(PhVector2f) == 8 && sizeof(PhVector3f) == 12 &&
              sizeof(PhVector4f) == 16 && sizeof(PhQuaternionf) == 16 &&
              sizeof(PhMatrix4f) == 64 && sizeof(PhColor) == 16 &&
              sizeof(Ph3dDecodeVertex) == 48 && sizeof(PhUvPlacement) == 24 &&
              sizeof(PhMapPlacement) == 28);

class Writer {
public:
  std::vector<uint8_t> bytes;

  void raw(const void *from, size_t size) {
    const auto *begin = static_cast<const uint8_t *>(from);
    bytes.insert(bytes.end(), begin, begin + size);
  }
  // How many follow. (A reader changes the count to what it finds.)
  void count(size_t &size) {
    const auto written = static_cast<uint64_t>(size);
    raw(&written, sizeof(written));
  }
};

class Reader {
public:
  Reader(const uint8_t *data, size_t size) : _rest(data), _size(size) {}

  void raw(void *to, size_t size) {
    if (size > _size) {
      fine = false;
      _size = 0;
      return;
    }
    if (size > 0)
      std::memcpy(to, _rest, size);
    _rest += size;
    _size -= size;
  }
  void count(size_t &size) {
    uint64_t written = 0;
    raw(&written, sizeof(written));
    // None takes less than a byte; what a damaged one claims is not to fill
    // the memory.
    if (written > _size) {
      fine = false;
      written = 0;
    }
    size = static_cast<size_t>(written);
  }
  bool isAtEnd() const { return fine && _size == 0; }

  bool fine = true;

private:
  const uint8_t *_rest;
  size_t _size;
};

template <typename Archive, typename... Parts>
void all(Archive &archive, Parts &...parts);

template <typename Archive> void parts(Archive &archive, PhByteArray &data) {
  size_t size = data.size();
  archive.count(size);
  if constexpr (std::is_same_v<Archive, Reader>)
    data.resize(size);
  archive.raw(data.data(), size);
}

template <typename Archive>
void parts(Archive &archive, std::shared_ptr<PhImage> &picture) {
  std::vector<uint8_t> bytes;
  if constexpr (std::is_same_v<Archive, Writer>)
    if (picture)
      bytes = phWriteCookedPicture(*picture);
  all(archive, bytes);
  if constexpr (std::is_same_v<Archive, Reader>)
    if (!bytes.empty()) {
      picture = phReadCookedPicture(bytes.data(), bytes.size());
      archive.fine = archive.fine && picture;
    }
}

template <typename Archive>
void parts(Archive &archive, Ph3dDecodeMesh::MorphTarget &it) {
  all(archive, it.name, it.positions, it.normals, it.weight);
}
template <typename Archive> void parts(Archive &archive, Ph3dDecodeMesh &it) {
  all(archive, it.name, it.topology, it.vertices, it.secondTexCoords,
      it.indices, it.joints, it.weights, it.morphTargets);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodeTexture &it) {
  all(archive, it.name, it.data, it.width, it.height, it.channels, it.wrapU,
      it.wrapV, it.minFilter, it.magFilter, it.source, it.key, it.picture);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodeMaterial &it) {
  all(archive, it.name, it.baseColor, it.baseMetalness, it.baseDiffuseRoughness,
      it.specularRoughness, it.specularWeight, it.specularIor, it.specularColor,
      it.specularRoughnessAnisotropy, it.geometryTangentRotation, it.coatWeight,
      it.coatRoughness, it.coatIor, it.coatColor, it.thinFilmWeight,
      it.thinFilmThickness, it.thinFilmIor, it.fuzzWeight, it.fuzzColor,
      it.fuzzRoughness, it.transmissionWeight, it.transmissionColor,
      it.transmissionDepth, it.geometryThickness, it.emissionColor,
      it.emissionLuminance, it.geometryOcclusion, it.doubleSided,
      it.transparent, it.alphaCutoff, it.baseColorMap, it.metalnessRoughnessMap,
      it.normalMap, it.geometryOcclusionMap, it.emissionColorMap,
      it.specularRoughnessAnisotropyMap, it.fuzzColorMap, it.fuzzRoughnessMap,
      it.coatWeightMap, it.coatRoughnessMap, it.coatNormalMap, it.placement,
      it.mapPlacements, it.key);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodePrimitive &it) {
  all(archive, it.mesh, it.material, it.key);
}
template <typename Archive> void parts(Archive &archive, Ph3dDecodeNode &it) {
  all(archive, it.name, it.parent, it.position, it.rotation, it.scale,
      it.primitives, it.skin, it.camera, it.light, it.copies, it.source);
}
template <typename Archive> void parts(Archive &archive, Ph3dDecodeSkin &it) {
  all(archive, it.name, it.joints, it.inverseBindMatrices, it.key);
}
template <typename Archive> void parts(Archive &archive, Ph3dDecodeCamera &it) {
  all(archive, it.name, it.fieldOfView, it.aspectRatio, it.nearPlane,
      it.farPlane, it.lensShift, it.key);
}
template <typename Archive> void parts(Archive &archive, Ph3dDecodeLight &it) {
  all(archive, it.name, it.kind, it.color, it.intensity, it.range, it.spotAngle,
      it.innerSpotAngle, it.size, it.castShadows, it.key);
}
template <typename Archive> void parts(Archive &archive, Ph3dDecodeCopies &it) {
  all(archive, it.name, it.positions, it.rotations, it.scales, it.colors,
      it.key);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodeVariantSet &it) {
  all(archive, it.key, it.name, it.owner, it.options, it.selected, it.authored);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodeChannel &it) {
  all(archive, it.node, it.property, it.target, it.interpolation, it.times,
      it.values);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodeAnimation &it) {
  all(archive, it.name, it.channels);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodePhysics::Body &it) {
  all(archive, it.node, it.motion, it.mass, it.centerOfMass, it.inertiaDiagonal,
      it.inertiaRotation, it.linearVelocity, it.angularVelocity, it.startAsleep,
      it.passes);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodePhysics::Shape &it) {
  all(archive, it.name, it.type, it.halfExtents, it.radius, it.height,
      it.primitive, it.key);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodePhysics::Surface &it) {
  all(archive, it.name, it.friction, it.restitution, it.density, it.key);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodePhysics::Collider &it) {
  all(archive, it.node, it.shape, it.surface, it.position, it.rotation,
      it.layer, it.mask);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodePhysics::Drive &it) {
  all(archive, it.target, it.stiffness, it.damping, it.maxForce);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodePhysics::Joint &it) {
  all(archive, it.name, it.body, it.to, it.type, it.anchor, it.axis,
      it.lowerLimit, it.upperLimit, it.drive);
}
template <typename Archive>
void parts(Archive &archive, Ph3dDecodePhysics &it) {
  all(archive, it.bodies, it.shapes, it.surfaces, it.colliders, it.joints,
      it.gravity);
}
template <typename Archive> void parts(Archive &archive, Ph3dDecodeResult &it) {
  all(archive, it.textures, it.materials, it.primitives, it.nodes, it.skins,
      it.animations, it.cameras, it.lights, it.copies, it.physics,
      it.variantSets);
}

template <typename Archive> void one(Archive &archive, std::string &text) {
  size_t size = text.size();
  archive.count(size);
  text.resize(size);
  archive.raw(text.data(), size);
}
template <typename Archive, typename T>
void one(Archive &archive, std::vector<T> &items) {
  size_t size = items.size();
  archive.count(size);
  if constexpr (std::is_same_v<Archive, Reader>)
    items.resize(size);
  if constexpr (IsPlain<T>::value) {
    archive.raw(static_cast<void *>(items.data()), items.size() * sizeof(T));
  } else {
    for (T &item : items)
      all(archive, item);
  }
}
template <typename Archive, typename T>
void one(Archive &archive, std::optional<T> &item) {
  // As a list of one, or of none.
  size_t size = item ? 1 : 0;
  archive.count(size);
  if constexpr (std::is_same_v<Archive, Reader>)
    if (size > 0)
      item.emplace();
  if (item)
    all(archive, *item);
}
template <typename Archive, typename T> void one(Archive &archive, T &item) {
  if constexpr (IsPlain<T>::value)
    archive.raw(static_cast<void *>(&item), sizeof(item));
  else
    parts(archive, item);
}

template <typename Archive, typename... Parts>
void all(Archive &archive, Parts &...items) {
  (one(archive, items), ...);
}

// Its pixels, taken from it; null, and it is as it was, when there are none.
std::shared_ptr<PhImage> pixelsOf(Ph3dDecodeTexture &texture) {
  const PhPixelFormat format = texture.channels == 1   ? PhPixelFormat::R8
                               : texture.channels == 3 ? PhPixelFormat::RGB8
                               : texture.channels == 4 ? PhPixelFormat::RGBA8
                                                       : PhPixelFormat::Unknown;
  const size_t size = phImageByteSize(texture.width, texture.height, format);
  if (size == 0 || texture.data.size() < size)
    return nullptr;
  // Moved from only it would hold nothing, not even no bytes.
  return std::make_shared<PhImage>(std::exchange(texture.data, PhByteArray()),
                                   texture.width, texture.height, format);
}

} // namespace

std::vector<std::optional<PhPictureUse>>
phModelPictureUses(const Ph3dDecodeResult &model) {
  std::vector<std::optional<PhPictureUse>> uses(model.textures.size());
  const auto use = [&](int map, PhPictureUse as) {
    if (map >= 0 && static_cast<size_t>(map) < uses.size())
      uses[map] = uses[map] ? phUseForBoth(*uses[map], as) : as;
  };
  for (const Ph3dDecodeMaterial &material : model.materials) {
    use(material.baseColorMap, PhPictureUse::Color);
    use(material.emissionColorMap, PhPictureUse::Color);
    use(material.normalMap, PhPictureUse::Normal);
    use(material.metalnessRoughnessMap, PhPictureUse::Data);
    use(material.geometryOcclusionMap, PhPictureUse::Data);
    use(material.specularRoughnessAnisotropyMap, PhPictureUse::Data);
    use(material.fuzzColorMap, PhPictureUse::Color);
    use(material.fuzzRoughnessMap, PhPictureUse::Data);
    use(material.coatWeightMap, PhPictureUse::Data);
    use(material.coatRoughnessMap, PhPictureUse::Data);
    use(material.coatNormalMap, PhPictureUse::Normal);
  }
  return uses;
}

size_t
phCompressModelPictures(Ph3dDecodeResult &model,
                        const std::vector<std::optional<PhPictureUse>> &uses) {
  size_t made = 0;
  for (size_t i = 0; i < std::min(uses.size(), model.textures.size()); ++i)
    if (uses[i])
      if (const auto pixels = pixelsOf(model.textures[i])) {
        model.textures[i].picture = phCompressPicture(pixels, *uses[i]);
        ++made;
      }
  return made;
}

std::vector<uint8_t> phWriteCookedModel(const Ph3dDecodeResult &model) {
  Writer writer;
  writer.raw(kMagic.data(), kMagic.size());
  // Not changed: one description serves reading and writing.
  parts(writer, const_cast<Ph3dDecodeResult &>(model));
  return std::move(writer.bytes);
}

bool phIsCookedModel(const uint8_t *data, size_t size) {
  return data && size >= kMagic.size() &&
         std::memcmp(data, kMagic.data(), kMagic.size()) == 0;
}

bool phReadCookedModel(const uint8_t *data, size_t size,
                       Ph3dDecodeResult &out) {
  if (!phIsCookedModel(data, size))
    return false;
  Reader reader(data + kMagic.size(), size - kMagic.size());
  Ph3dDecodeResult model;
  parts(reader, model);
  if (!reader.isAtEnd())
    return false;
  out = std::move(model);
  return true;
}
