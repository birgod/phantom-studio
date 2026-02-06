#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhGpuDevice;
class PhGpuBuffer;

class PH_API PhModel : public PhResource {
public:
  struct Vertex {
    float position[3];
    float normal[3];
    float color[4]; // 頂点カラー（デフォルト白）
  };

  struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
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
