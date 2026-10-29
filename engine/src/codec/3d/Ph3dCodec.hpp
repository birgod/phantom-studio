#pragma once

#include <PhApi.hpp>

#include <PhByteArray.hpp>
#include <PhColor.hpp>
#include <PhTextureSampling.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Codec specific, except for what a caller may know about a file that the file
// itself does not say. A format that states its axes and unit (glTF, FBX,
// Collada) is believed instead; one that does not (OBJ, STL) is read as told:
//   upAxis     "y" or "z", the file's up (right handed either way)
//   unitScale  metres per file unit
// A URDF's meshes, say, are metres with z up, whatever their format.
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
  // How the file asks for it to be sampled (a glTF sampler, an FBX texture's
  // wrap). Repeat and linear are what both formats mean when they say nothing.
  PhTextureWrap wrapU = PhTextureWrap::Repeat;
  PhTextureWrap wrapV = PhTextureWrap::Repeat;
  PhTextureFilter minFilter = PhTextureFilter::Linear;
  PhTextureFilter magFilter = PhTextureFilter::Linear;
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

// Turns a mesh's triangles over. A mirroring transform reverses the winding,
// so whatever applies one rewinds to keep the triangles facing out.
inline void ph3dRewind(Ph3dDecodeMesh &mesh) {
  if (mesh.topology != Ph3dDecodeTopology::Triangles)
    return;
  // Without indices the vertices themselves are the triangle list.
  if (mesh.indices.empty())
    for (size_t i = 0; i + 2 < mesh.vertices.size(); i += 3)
      std::swap(mesh.vertices[i + 1], mesh.vertices[i + 2]);
  else
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
      std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
}

// Brings a right-handed, Y-up result into the engine's left-handed frame (Y up,
// Z forward, X right) by mirroring it through its depth axis and rewinding its
// triangles. A file that is Z-up turns its up onto Y first and then calls this.
//
// Mirroring through depth rather than X is what keeps the named views
// together: the engine's Front, Top and Right show what the authoring tool's
// views of the same name showed, and a model that faced its front view faces
// the engine's.
inline void ph3dMirrorDepth(Ph3dDecodeResult &result) {
  for (auto &primitive : result.primitives) {
    Ph3dDecodeMesh &mesh = primitive.mesh;
    for (auto &vertex : mesh.vertices) {
      vertex.position.z() = -vertex.position.z();
      vertex.normal.z() = -vertex.normal.z();
    }
    ph3dRewind(mesh);
  }
}

class PH_API Ph3dCodecInterface {
public:
  virtual ~Ph3dCodecInterface() = default;

  virtual const char *name() const = 0;

  // Lowercase extensions without the dot ("gltf", "glb"). The single source of
  // truth for which files this codec opens: the scene container resource claims
  // exactly the union of these, so a plugin codec's format imports with no
  // engine change.
  virtual const std::vector<std::string> &extensions() const = 0;

  // Into the engine's frame (see ph3dMirrorDepth): a codec never hands back
  // a file's own handedness.
  virtual bool decode(const std::string &filepath, Ph3dDecodeResult &out,
                      const Ph3dDecodeParams &params = {}) const = 0;
};
