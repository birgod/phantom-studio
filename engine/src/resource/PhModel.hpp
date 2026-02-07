#pragma once

#include "PhApi.hpp"
#include "PhByteArray.hpp"
#include "PhColor.hpp"
#include "PhResource.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhGpuDevice;
class PhGpuBuffer;
class PhGpuTexture;
class PhGpuSampler;
class PhImage;

class PH_API PhModel : public PhResource {
public:
  struct Vertex {
    PhVector3f position;  // offset 0, 12 bytes
    PhVector3f normal;    // offset 12, 12 bytes
    PhColor color;        // offset 24, 16 bytes
    PhVector2f texCoord;  // offset 40, 8 bytes
  };

  struct Mesh {
    PhByteArray vertexData;
    PhByteArray indexData;
    uint32_t vertexCount;
    uint32_t indexCount;
    std::unique_ptr<PhGpuBuffer> vertexBuffer;
    std::unique_ptr<PhGpuBuffer> indexBuffer;

    // Texture support
    std::shared_ptr<PhImage> baseColorTexture;
    std::unique_ptr<PhGpuTexture> gpuTexture;
    std::unique_ptr<PhGpuSampler> gpuSampler;
    bool hasTexture = false;
  };

  PhModel();
  ~PhModel();

  // リソースライフサイクル
  void start() override;
  void stop() override;
  void update(double deltaTime) override;

  // glTF/FBX/OBJファイルからロード
  bool loadFromFile(const std::string &filepath);

  // メッシュアクセス
  size_t getMeshCount() const;
  const Mesh &getMesh(size_t index) const;
  const std::vector<Mesh> &getMeshes() const;

  // モデル情報
  bool isLoaded() const;
  bool isGpuReady() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  bool loadGltf(const std::string &filepath);
  bool loadFbx(const std::string &filepath);
};
