#include "PhAssimpCodec.hpp"

#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <cctype>
#include <limits>

#include <assimp/Importer.hpp>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

namespace {

// What a format leaves unsaid. STL is the language of CAD and 3D printing:
// millimetres, Z up. Collada says both itself (<unit>, <up_axis>), and assimp
// applies them, turning a Z-up file Y up; a caller's upAxis and unitScale are
// only for a format that does not say (Ph3dDecodeParams).
struct FormatDefaults {
  const char *extension;
  double unitScale;
  bool zUp;
  bool describesItself;
};

constexpr FormatDefaults Formats[] = {
    {"stl", 0.001, true, false},
    {"dae", 1.0, false, true},
};

const FormatDefaults *formatFor(std::string extension) {
  std::ranges::transform(extension, extension.begin(),
                         [](unsigned char c) { return std::tolower(c); });
  for (const auto &format : Formats)
    if (extension == format.extension)
      return &format;
  return nullptr;
}

PhColor toColor(const aiColor4D &c) { return PhColor(c.r, c.g, c.b, c.a); }

Ph3dDecodeMaterial toMaterial(const aiMaterial &src) {
  Ph3dDecodeMaterial material;
  aiString name;
  if (src.Get(AI_MATKEY_NAME, name) == AI_SUCCESS)
    material.name = name.C_Str();

  aiColor4D color;
  if (src.Get(AI_MATKEY_BASE_COLOR, color) == AI_SUCCESS ||
      src.Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS)
    material.baseColor = toColor(color);
  ai_real value = 0;
  if (src.Get(AI_MATKEY_OPACITY, value) == AI_SUCCESS)
    material.baseColor.a *= static_cast<float>(value);
  material.transparent = material.baseColor.a < 1.0f;

  if (src.Get(AI_MATKEY_METALLIC_FACTOR, value) == AI_SUCCESS)
    material.baseMetalness = static_cast<float>(value);
  if (src.Get(AI_MATKEY_ROUGHNESS_FACTOR, value) == AI_SUCCESS)
    material.specularRoughness = static_cast<float>(value);

  if (src.Get(AI_MATKEY_COLOR_EMISSIVE, color) == AI_SUCCESS) {
    material.emissionColor = PhColor(color.r, color.g, color.b, 1.0f);
    material.emissionLuminance = 1.0f;
    if (src.Get(AI_MATKEY_EMISSIVE_INTENSITY, value) == AI_SUCCESS)
      material.emissionLuminance = static_cast<float>(value);
  }

  int twoSided = 0;
  if (src.Get(AI_MATKEY_TWOSIDED, twoSided) == AI_SUCCESS)
    material.doubleSided = twoSided != 0;
  return material;
}

} // namespace

const char *PhAssimpCodec::name() const { return "assimp"; }

const std::vector<std::string> &PhAssimpCodec::extensions() const {
  // Only what this build can open: a format whose importer the recipe left out
  // must not be claimed, or its files import as nothing.
  static const std::vector<std::string> extensions = [] {
    Assimp::Importer importer;
    std::vector<std::string> supported;
    for (const auto &format : Formats)
      if (importer.IsExtensionSupported(format.extension))
        supported.emplace_back(format.extension);
    return supported;
  }();
  return extensions;
}

bool PhAssimpCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                           const Ph3dDecodeParams &params) const {
  const std::string extension =
      PhFilePath::toUtf8(PhFilePath::fromUtf8(filepath).extension());
  const auto *format =
      extension.size() > 1 ? formatFor(extension.substr(1)) : nullptr;
  if (!format)
    return false;

  Assimp::Importer importer;
  // A degenerate triangle is dropped, not turned into a line: a mesh file's
  // slivers are noise, not drawing.
  importer.SetPropertyBool(AI_CONFIG_PP_FD_REMOVE, true);
  // Points have no mesh the engine can draw; lines do.
  importer.SetPropertyInteger(AI_CONFIG_PP_SBP_REMOVE, aiPrimitiveType_POINT);
  const aiScene *scene = importer.ReadFile(
      filepath, aiProcess_Triangulate | aiProcess_JoinIdenticalVertices |
                    aiProcess_SortByPType | aiProcess_GenNormals |
                    aiProcess_PreTransformVertices | aiProcess_FindDegenerates |
                    aiProcess_FindInvalidData |
                    aiProcess_ValidateDataStructure);
  if (!scene || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) ||
      scene->mNumMeshes == 0) {
    PH_LOG_WARN("PhAssimpCodec: cannot read '{}': {}", filepath,
                importer.GetErrorString());
    return false;
  }

  double unitScale = format->unitScale;
  bool zUp = format->zUp;
  if (!format->describesItself) {
    if (const auto it = params.find("unitScale");
        it != params.end() && it->second.toDouble() > 0.0)
      unitScale = it->second.toDouble();
    if (const auto it = params.find("upAxis"); it != params.end())
      zUp = it->second.toString() == "z";
  }
  bool recenter = false;
  if (const auto it = params.find("recenter"); it != params.end())
    recenter = it->second.toBool();

  for (unsigned i = 0; i < scene->mNumMaterials; ++i)
    out.materials.push_back(toMaterial(*scene->mMaterials[i]));

  // Z-up files turn so their up is Y; ph3dMirrorDepth at the end takes the
  // right-handed result into the engine's frame.
  const auto orient = [zUp](const aiVector3D &v) {
    return zUp ? PhVector3f(v.x, v.z, -v.y) : PhVector3f(v.x, v.y, v.z);
  };

  float lo[3] = {std::numeric_limits<float>::max(),
                 std::numeric_limits<float>::max(),
                 std::numeric_limits<float>::max()};
  float hi[3] = {-lo[0], -lo[1], -lo[2]};
  for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
    const aiMesh &mesh = *scene->mMeshes[m];
    const bool lines = mesh.mPrimitiveTypes == aiPrimitiveType_LINE;
    if (!lines && mesh.mPrimitiveTypes != aiPrimitiveType_TRIANGLE)
      continue;

    Ph3dDecodePrimitive primitive;
    primitive.mesh.name = mesh.mName.C_Str();
    primitive.mesh.topology =
        lines ? Ph3dDecodeTopology::Lines : Ph3dDecodeTopology::Triangles;
    primitive.material = mesh.mMaterialIndex < scene->mNumMaterials
                             ? static_cast<int>(mesh.mMaterialIndex)
                             : -1;

    primitive.mesh.vertices.resize(mesh.mNumVertices);
    for (unsigned v = 0; v < mesh.mNumVertices; ++v) {
      auto &vertex = primitive.mesh.vertices[v];
      vertex.position =
          orient(mesh.mVertices[v]) * static_cast<float>(unitScale);
      vertex.normal =
          mesh.mNormals ? orient(mesh.mNormals[v]) : PhVector3f::Zero();
      vertex.color = mesh.mColors[0] ? toColor(mesh.mColors[0][v])
                                     : PhColor(1.0f, 1.0f, 1.0f, 1.0f);
      vertex.texCoord = mesh.mTextureCoords[0]
                            ? PhVector2f(mesh.mTextureCoords[0][v].x,
                                         mesh.mTextureCoords[0][v].y)
                            : PhVector2f::Zero();
      const float position[3] = {vertex.position.x(), vertex.position.y(),
                                 vertex.position.z()};
      for (int axis = 0; axis < 3; ++axis) {
        lo[axis] = std::min(lo[axis], position[axis]);
        hi[axis] = std::max(hi[axis], position[axis]);
      }
    }

    const unsigned corners = lines ? 2u : 3u;
    primitive.mesh.indices.reserve(mesh.mNumFaces * corners);
    for (unsigned f = 0; f < mesh.mNumFaces; ++f) {
      const aiFace &face = mesh.mFaces[f];
      if (face.mNumIndices != corners)
        continue;
      primitive.mesh.indices.insert(primitive.mesh.indices.end(), face.mIndices,
                                    face.mIndices + corners);
    }
    out.primitives.push_back(std::move(primitive));
  }

  if (out.primitives.empty()) {
    PH_LOG_WARN("PhAssimpCodec: '{}' has no triangles or lines", filepath);
    return false;
  }

  if (recenter) {
    const PhVector3f centre((lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f,
                            (lo[2] + hi[2]) * 0.5f);
    for (auto &primitive : out.primitives)
      for (auto &vertex : primitive.mesh.vertices)
        vertex.position -= centre;
  }
  ph3dMirrorDepth(out);
  return true;
}

PH_REGISTRATION {
  PhType<PhAssimpCodec>("AssimpCodec")
      .module("Assimp")
      .constructor<>()
      .base_class<Ph3dCodecInterface>();
}
