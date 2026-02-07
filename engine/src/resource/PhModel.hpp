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

class PH_API PhModel : public PhResource {
public:
  struct Vertex {
    PhVector3f position;
    PhVector3f normal;
    PhColor color; // Vertex color (default white)
  };

  struct Mesh {
    PhByteArray vertexData;
    PhByteArray indexData;
    uint32_t vertexCount;
    uint32_t indexCount;
    std::unique_ptr<PhGpuBuffer> vertexBuffer;
    std::unique_ptr<PhGpuBuffer> indexBuffer;
  };

  PhModel();
  ~PhModel();

  // リソースライフサイクル
  void start() override;
  void stop() override;
  void update(double deltaTime) override;

  // glTFファイルからロード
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
};
