#include "PhPointCloudRendererComponent3d.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhNode3d.hpp"
#include "PhPointCloudResource.hpp"
#include "PhPostProcessChain.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>

namespace {

struct PointCloudUniform {
  float mvp[16];
  float constantColor[4];
  float heightRange[4];
  float pointSize = 1.0f;
  int32_t colorMode = 0;
  float minIntensity = 0.0f;
  float maxIntensity = 1.0f;
};
static_assert(sizeof(PointCloudUniform) == 112);

} // namespace

struct PhPointCloudRendererComponent3d::Impl {
  PhResourceRef<PhPointCloudResource> pointCloud;
  std::unique_ptr<PhGpuShader> gpuShader;
  // One per sample count of the pass drawn in, indexed by PhGpuSampleCount.
  std::shared_ptr<PhGpuPipeline> pipelines[4];
  bool active = false;

  PhPointCloudColorMode colorMode = PhPointCloudColorMode::Attribute;
  PhColor constantColor = PhColor::White;
  float pointSize = 2.0f;
  float minIntensity = 0.0f;
  float maxIntensity = 1.0f;
  float pickRadius = 0.05f;
};

PhPointCloudRendererComponent3d::PhPointCloudRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhPointCloudRendererComponent3d::~PhPointCloudRendererComponent3d() = default;

void PhPointCloudRendererComponent3d::setPointCloud(
    PhSharedRef<PhPointCloudResource> pointCloud) {
  if (_impl->pointCloud.get() == pointCloud.get()) {
    return;
  }
  _impl->pointCloud.set(pointCloud.shared());
  if (_impl->active) {
    _impl->pointCloud.setActive(true);
  }
  notifyPropertyChanged("pointCloud");
}

PhSharedRef<PhPointCloudResource>
PhPointCloudRendererComponent3d::getPointCloud() const {
  return _impl->pointCloud.shared();
}

void PhPointCloudRendererComponent3d::setColorMode(PhPointCloudColorMode mode) {
  if (_impl->colorMode == mode) {
    return;
  }
  _impl->colorMode = mode;
  notifyPropertyChanged("colorMode");
}

PhPointCloudColorMode PhPointCloudRendererComponent3d::getColorMode() const {
  return _impl->colorMode;
}

void PhPointCloudRendererComponent3d::setConstantColor(const PhColor &color) {
  if (_impl->constantColor == color) {
    return;
  }
  _impl->constantColor = color;
  notifyPropertyChanged("constantColor");
}

PhColor PhPointCloudRendererComponent3d::getConstantColor() const {
  return _impl->constantColor;
}

void PhPointCloudRendererComponent3d::setPointSize(float pointSize) {
  pointSize = std::max(1.0f, pointSize);
  if (_impl->pointSize == pointSize) {
    return;
  }
  _impl->pointSize = pointSize;
  notifyPropertyChanged("pointSize");
}

float PhPointCloudRendererComponent3d::getPointSize() const {
  return _impl->pointSize;
}

void PhPointCloudRendererComponent3d::setIntensityRange(float minIntensity,
                                                        float maxIntensity) {
  if (maxIntensity < minIntensity) {
    std::swap(minIntensity, maxIntensity);
  }
  if (_impl->minIntensity == minIntensity &&
      _impl->maxIntensity == maxIntensity) {
    return;
  }
  _impl->minIntensity = minIntensity;
  _impl->maxIntensity = maxIntensity;
  notifyPropertyChanged("minIntensity");
  notifyPropertyChanged("maxIntensity");
}

float PhPointCloudRendererComponent3d::getMinIntensity() const {
  return _impl->minIntensity;
}

float PhPointCloudRendererComponent3d::getMaxIntensity() const {
  return _impl->maxIntensity;
}

void PhPointCloudRendererComponent3d::setPickRadius(float radius) {
  radius = std::max(0.0f, radius);
  if (_impl->pickRadius == radius) {
    return;
  }
  _impl->pickRadius = radius;
  notifyPropertyChanged("pickRadius");
}

float PhPointCloudRendererComponent3d::getPickRadius() const {
  return _impl->pickRadius;
}

PhGpuPipeline *
PhPointCloudRendererComponent3d::ensurePipeline(PhGpuSampleCount sampleCount) {
  auto &slot = _impl->pipelines[static_cast<size_t>(sampleCount)];
  if (slot) {
    return slot.get();
  }

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice()) {
    return nullptr;
  }
  auto *device = gs->getDevice();

  if (!_impl->gpuShader) {
    auto gpuShader = device->newShader();
    if (!gpuShader->loadVertexBytecodeFromFile(
            "exe://shader/point_cloud.vert.spv") ||
        !gpuShader->loadFragmentBytecodeFromFile(
            "exe://shader/point_cloud.frag.spv")) {
      return nullptr;
    }
    gpuShader->setVertexUniformBufferCount(1);
    gpuShader->setFragmentUniformBufferCount(0);
    gpuShader->setFragmentSamplerCount(0);
    if (!gpuShader->create() || !gpuShader->isValid()) {
      return nullptr;
    }
    _impl->gpuShader = std::move(gpuShader);
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = _impl->gpuShader.get();
  desc.topology = PhGpuPrimitiveTopology::PointList;
  desc.vertexBindings.push_back({0, sizeof(PhPointCloudResource::GpuPoint),
                                 PhGpuVertexInputRate::Vertex});
  desc.vertexAttributes.push_back(
      {0, 0, PhGpuVertexFormat::Float3,
       static_cast<uint32_t>(
           offsetof(PhPointCloudResource::GpuPoint, position))});
  desc.vertexAttributes.push_back(
      {1, 0, PhGpuVertexFormat::Float4,
       static_cast<uint32_t>(offsetof(PhPointCloudResource::GpuPoint, color))});
  desc.vertexAttributes.push_back(
      {2, 0, PhGpuVertexFormat::Float,
       static_cast<uint32_t>(
           offsetof(PhPointCloudResource::GpuPoint, intensity))});

  desc.colorAttachmentFormats.push_back(PhPostProcessChain::HdrFormat);
  desc.sampleCount = sampleCount;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    return nullptr;
  }

  slot = std::move(pipeline);
  return slot.get();
}

void PhPointCloudRendererComponent3d::render3d(
    const PhRender3dContext &context) {
  auto *resource = _impl->pointCloud.get();
  if (!resource || resource->getPointCount() == 0) {
    return;
  }
  PhGpuPipeline *pipeline = ensurePipeline(context.sampleCount);
  if (!pipeline) {
    return;
  }

  auto *pointBuffer = resource->getPointBuffer();
  if (!pointBuffer) {
    return;
  }

  const PhMatrix4f modelMatrix =
      getNode() ? getNode()->getWorldMatrix() : PhMatrix4f::Identity();
  const PhMatrix4f mvp = context.viewProjection * modelMatrix;

  PointCloudUniform uniform{};
  std::memcpy(uniform.mvp, mvp.data(), sizeof(uniform.mvp));
  uniform.constantColor[0] = _impl->constantColor.r;
  uniform.constantColor[1] = _impl->constantColor.g;
  uniform.constantColor[2] = _impl->constantColor.b;
  uniform.constantColor[3] = _impl->constantColor.a;
  const PhAABB &bounds = resource->getLocalBounds();
  uniform.heightRange[0] = bounds.isValid() ? bounds.min.y() : 0.0f;
  uniform.heightRange[1] = bounds.isValid() ? bounds.max.y() : 1.0f;
  uniform.pointSize = _impl->pointSize;
  uniform.colorMode = static_cast<int32_t>(_impl->colorMode);
  uniform.minIntensity = _impl->minIntensity;
  uniform.maxIntensity = _impl->maxIntensity;

  auto &cb = context.commandBuffer;
  cb.bindGraphicsPipeline(*pipeline);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                     sizeof(uniform)));
  cb.bindVertexBuffer(0, *pointBuffer, 0);
  cb.draw(resource->getPointCount());
}

float PhPointCloudRendererComponent3d::pick(
    const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !getNode()) {
    return -1.0f;
  }

  auto *resource = _impl->pointCloud.get();
  if (!resource || resource->getPointCount() == 0) {
    return -1.0f;
  }

  const PhAABB &bounds = resource->getLocalBounds();
  if (!bounds.isValid()) {
    return -1.0f;
  }

  const PhMatrix4f invWorld = getNode()->getWorldMatrix().inverse();
  auto toLocal = [&](const PhVector3f &v, float wc) -> PhVector3f {
    auto r = invWorld * PhVector4f(v.x(), v.y(), v.z(), wc);
    return PhVector3f(r(0), r(1), r(2));
  };
  const PhVector3f lo = toLocal(context.rayOrigin, 1.0f);
  const PhVector3f ld = toLocal(context.rayDirection, 0.0f);

  float tAabb = 0.0f;
  if (!bounds.intersectRay(lo, ld, tAabb)) {
    return -1.0f;
  }

  const float denom = ld.squaredNorm();
  if (denom <= 1e-8f) {
    return -1.0f;
  }

  const auto &cloud = resource->getPointCloud();
  const float radiusSq = _impl->pickRadius * _impl->pickRadius;
  float bestT = std::numeric_limits<float>::max();
  PhVector3f p;
  for (uint32_t i = 0; i < cloud.getPointCount(); ++i) {
    if (!cloud.readPosition(i, p)) {
      continue;
    }
    const float t = (p - lo).dot(ld) / denom;
    if (t < 0.0f || t >= bestT) {
      continue;
    }
    const PhVector3f closest = lo + ld * t;
    if ((p - closest).squaredNorm() <= radiusSq) {
      bestT = t;
    }
  }

  return bestT == std::numeric_limits<float>::max() ? -1.0f : bestT;
}

bool PhPointCloudRendererComponent3d::pickRect(
    const PhRectPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !getNode())
    return false;
  auto *resource = _impl->pointCloud.get();
  if (!resource || resource->getPointCount() == 0)
    return false;
  const PhRectPickContext local =
      context.withModel(getNode()->getWorldMatrix());
  if (!local.mayOverlap(resource->getLocalBounds()))
    return false;
  const auto &cloud = resource->getPointCloud();
  PhVector3f p;
  for (uint32_t i = 0; i < cloud.getPointCount(); ++i)
    if (cloud.readPosition(i, p) && local.containsPoint(p))
      return true;
  return false;
}

void PhPointCloudRendererComponent3d::onLoad() {
  _impl->active = true;
  _impl->pointCloud.setActive(true);
}

void PhPointCloudRendererComponent3d::onUnload() {
  _impl->active = false;
  _impl->pointCloud.setActive(false);
}

void PhPointCloudRendererComponent3d::onStop() {
  for (auto &pipeline : _impl->pipelines)
    pipeline.reset();
  _impl->gpuShader.reset();
}

PH_REGISTRATION {
  PhType<PhPointCloudRendererComponent3d>("PointCloudRendererComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Point Cloud")
      .type_meta(PhMeta::PresetCategory, "Geometry")
      .begin_enum<PhPointCloudColorMode>("ColorMode")
      .value("Attribute", PhPointCloudColorMode::Attribute)
      .value("Constant", PhPointCloudColorMode::Constant)
      .value("Intensity", PhPointCloudColorMode::Intensity)
      .value("Height", PhPointCloudColorMode::Height)
      .end_enum()
      .property("pointCloud", &PhPointCloudRendererComponent3d::getPointCloud,
                &PhPointCloudRendererComponent3d::setPointCloud)
      .property("colorMode", &PhPointCloudRendererComponent3d::getColorMode,
                &PhPointCloudRendererComponent3d::setColorMode)
      .property("constantColor",
                &PhPointCloudRendererComponent3d::getConstantColor,
                &PhPointCloudRendererComponent3d::setConstantColor)
      .property("pointSize", &PhPointCloudRendererComponent3d::getPointSize,
                &PhPointCloudRendererComponent3d::setPointSize)
      .property(
          "minIntensity",
          [](const PhPointCloudRendererComponent3d &r) {
            return r.getMinIntensity();
          },
          [](PhPointCloudRendererComponent3d &r, float v) {
            r.setIntensityRange(v, r.getMaxIntensity());
          })
      .property(
          "maxIntensity",
          [](const PhPointCloudRendererComponent3d &r) {
            return r.getMaxIntensity();
          },
          [](PhPointCloudRendererComponent3d &r, float v) {
            r.setIntensityRange(r.getMinIntensity(), v);
          })
      .property("pickRadius", &PhPointCloudRendererComponent3d::getPickRadius,
                &PhPointCloudRendererComponent3d::setPickRadius);
}
