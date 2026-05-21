#pragma once

#include <PhByteArray.hpp>
#include <PhColor.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

using PhSceneContainer3dDecodeParams =
    std::unordered_map<std::string, PhVariant>;

struct PhSceneContainer3dDecodeVertex {
  PhVector3f position;
  PhVector3f normal;
  PhColor color;
  PhVector2f texCoord;
};

struct PhSceneContainer3dDecodeMesh {
  std::vector<PhSceneContainer3dDecodeVertex> vertices;
  std::vector<uint32_t> indices;
};

struct PhSceneContainer3dDecodeTexture {
  PhByteArray data;
  int width = 0;
  int height = 0;
  int channels = 0;
};

struct PhSceneContainer3dDecodePrimitive {
  PhSceneContainer3dDecodeMesh mesh;
  bool hasTexture = false;
  PhSceneContainer3dDecodeTexture texture;
  PhColor baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
};

struct PhSceneContainer3dDecodeResult {
  std::vector<PhSceneContainer3dDecodePrimitive> primitives;
};

class PhSceneContainer3dCodecInterface {
public:
  virtual ~PhSceneContainer3dCodecInterface() = default;

  virtual const char *name() const = 0;

  // ext: lowercase extension without dot (e.g. "fbx", "gltf", "glb", "obj")
  virtual bool canDecode(const char *ext) const = 0;

  virtual bool
  decode(const std::string &filepath, PhSceneContainer3dDecodeResult &out,
         const PhSceneContainer3dDecodeParams &params = {}) const = 0;
};
