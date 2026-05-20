#pragma once

#include <PhByteArray.hpp>
#include <PhColor.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

using PhModelDecodeParams = std::unordered_map<std::string, PhVariant>;

struct PhModelDecodeVertex {
  PhVector3f position;
  PhVector3f normal;
  PhColor color;
  PhVector2f texCoord;
};

struct PhModelDecodeMesh {
  std::vector<PhModelDecodeVertex> vertices;
  std::vector<uint32_t> indices;
};

struct PhModelDecodeTexture {
  PhByteArray data;
  int width = 0;
  int height = 0;
  int channels = 0;
};

struct PhModelDecodeSubMesh {
  PhModelDecodeMesh mesh;
  bool hasTexture = false;
  PhModelDecodeTexture texture;
  PhColor baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
};

struct PhModelDecodeResult {
  std::vector<PhModelDecodeSubMesh> subMeshes;
};

class PhModelCodecInterface {
public:
  virtual ~PhModelCodecInterface() = default;

  virtual const char *name() const = 0;

  // ext: lowercase extension without dot (e.g. "fbx", "gltf", "glb", "obj")
  virtual bool canDecode(const char *ext) const = 0;

  virtual bool decode(const std::string &filepath, PhModelDecodeResult &out,
                      const PhModelDecodeParams &params = {}) const = 0;
};
