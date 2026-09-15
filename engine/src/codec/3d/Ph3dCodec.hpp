#pragma once

#include <PhApi.hpp>

#include <PhByteArray.hpp>
#include <PhColor.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

using Ph3dDecodeParams = std::unordered_map<std::string, PhVariant>;

struct Ph3dDecodeVertex {
  PhVector3f position;
  PhVector3f normal;
  PhColor color;
  PhVector2f texCoord;
};

// How the indices group into primitives. Mirrors PhMesh3d::Topology.
enum class Ph3dDecodeTopology : uint8_t { Triangles, Lines };

struct Ph3dDecodeMesh {
  std::string name;
  Ph3dDecodeTopology topology = Ph3dDecodeTopology::Triangles;
  std::vector<Ph3dDecodeVertex> vertices;
  std::vector<uint32_t> indices;
};

struct Ph3dDecodeTexture {
  std::string name;
  PhByteArray data;
  int width = 0;
  int height = 0;
  int channels = 0;
};

// A material as the file describes it, in the vocabulary the engine shades
// with. The names are OpenPBR's, which both sources already speak: glTF's
// metallic-roughness maps onto it directly, and ufbx normalises every FBX
// material flavour -- Phong, Lambert, Standard Surface, Principled -- onto very
// nearly this same set before we ever see it.
//
// The defaults are PhPbrMaterial3dResource's, so a source that says nothing
// about a parameter leaves it exactly where the engine would have.
struct Ph3dDecodeMaterial {
  std::string name;

  PhColor baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
  float baseMetalness = 0.0f;
  float baseDiffuseRoughness = 0.0f;

  float specularRoughness = 0.5f;
  float specularWeight = 1.0f;
  float specularIor = 1.5f;
  PhColor specularColor = {1.0f, 1.0f, 1.0f, 1.0f};

  float coatWeight = 0.0f;
  float coatRoughness = 0.1f;
  float coatIor = 1.5f;

  PhColor emissionColor = {0.0f, 0.0f, 0.0f, 1.0f};
  float emissionLuminance = 0.0f;

  float geometryOcclusion = 1.0f;

  bool doubleSided = false;
  bool transparent = false;

  // Indices into Ph3dDecodeResult::textures, or -1 for "no map". Indices rather
  // than the pixels themselves so a texture used by several materials is
  // decoded and stored once.
  //
  // Which slot a texture lands in decides how it is read: the base colour and
  // emission maps are display-encoded, the rest carry linear data (roughness is
  // not a colour), and confusing the two is invisible until the shading is
  // subtly wrong everywhere.
  int baseColorMap = -1;
  int metalnessRoughnessMap = -1;
  int normalMap = -1;
  int geometryOcclusionMap = -1;
  int emissionColorMap = -1;
};

struct Ph3dDecodePrimitive {
  Ph3dDecodeMesh mesh;
  // Index into Ph3dDecodeResult::materials, or -1 when the source gave the
  // primitive none.
  int material = -1;
};

struct Ph3dDecodeResult {
  // Shared tables. A file's materials and textures belong to the file, not to
  // whichever primitive happened to mention them first -- keeping them here is
  // what stops one texture becoming N copies of itself.
  std::vector<Ph3dDecodeTexture> textures;
  std::vector<Ph3dDecodeMaterial> materials;
  std::vector<Ph3dDecodePrimitive> primitives;
};

class PH_API Ph3dCodecInterface {
public:
  virtual ~Ph3dCodecInterface() = default;

  virtual const char *name() const = 0;

  // Lowercase extensions without the dot ("gltf", "glb"). The single source of
  // truth for which files this codec opens: the scene container resource claims
  // exactly the union of these, so a plugin codec's format imports with no
  // engine change.
  virtual const std::vector<std::string> &extensions() const = 0;

  virtual bool decode(const std::string &filepath, Ph3dDecodeResult &out,
                      const Ph3dDecodeParams &params = {}) const = 0;
};
