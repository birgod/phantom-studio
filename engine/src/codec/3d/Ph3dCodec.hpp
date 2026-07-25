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

struct Ph3dDecodeMesh {
  std::string name;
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

struct Ph3dDecodePrimitive {
  Ph3dDecodeMesh mesh;
  std::string materialName;
  bool hasTexture = false;
  Ph3dDecodeTexture texture;
  PhColor baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
};

struct Ph3dDecodeResult {
  std::vector<Ph3dDecodePrimitive> primitives;
};

class PH_API Ph3dCodecInterface {
public:
  virtual ~Ph3dCodecInterface() = default;

  virtual const char *name() const = 0;

  // ext: lowercase extension without dot (e.g. "fbx", "gltf", "glb", "obj")
  virtual bool canDecode(const char *ext) const = 0;

  virtual bool decode(const std::string &filepath, Ph3dDecodeResult &out,
                      const Ph3dDecodeParams &params = {}) const = 0;
};
