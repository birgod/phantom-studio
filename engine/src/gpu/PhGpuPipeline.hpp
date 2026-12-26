#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

class PhGpuDevice;
struct SDL_GPUDevice;
class PhGpuShader;

// Vertex attribute format
enum class PhGpuVertexFormat : uint8_t {
  Float,
  Float2,
  Float3,
  Float4,
  Byte4Norm,
  UByte4Norm,
  Short2,
  Short2Norm,
  Short4,
  Short4Norm
};

// Vertex input rate
enum class PhGpuVertexInputRate : uint8_t {
  Vertex,  // Per-vertex data
  Instance // Per-instance data
};

// Vertex attribute description
struct PhGpuVertexAttribute {
  uint32_t location = 0;
  uint32_t binding = 0;
  PhGpuVertexFormat format = PhGpuVertexFormat::Float3;
  uint32_t offset = 0;
};

// Vertex binding description
struct PhGpuVertexBinding {
  uint32_t binding = 0;
  uint32_t stride = 0;
  PhGpuVertexInputRate inputRate = PhGpuVertexInputRate::Vertex;
};

// Primitive topology
enum class PhGpuPrimitiveTopology : uint8_t {
  TriangleList,
  TriangleStrip,
  LineList,
  LineStrip,
  PointList
};

// How primitives are rasterized. Line draws the triangle edges only, which is
// what a wireframe view is.
enum class PhGpuFillMode : uint8_t { Fill, Line };

// Which faces are discarded before rasterization.
enum class PhGpuCullMode : uint8_t { None, Back, Front };

// Blend factor
enum class PhGpuBlendFactor : uint8_t {
  Zero,
  One,
  SrcColor,
  OneMinusSrcColor,
  DstColor,
  OneMinusDstColor,
  SrcAlpha,
  OneMinusSrcAlpha,
  DstAlpha,
  OneMinusDstAlpha,
  Constant // PhGpuCommandBuffer::setBlendConstant
};

// Blend operation
enum class PhGpuBlendOp : uint8_t { Add, Subtract, ReverseSubtract, Min, Max };

enum class PhGpuCompareOp : uint8_t {
  Never,
  Less,
  Equal,
  LessOrEqual,
  Greater,
  NotEqual,
  GreaterOrEqual,
  Always
};

// What becomes of what the stencil holds. Replace: it takes the reference
// (PhGpuCommandBuffer::setStencilReference).
enum class PhGpuStencilOp : uint8_t {
  Keep,
  Zero,
  Replace,
  IncrementAndClamp,
  DecrementAndClamp,
  Invert,
  IncrementAndWrap,
  DecrementAndWrap
};

// How one side of what is drawn treats the stencil. The reference is compared
// with what is there: Less passes where the reference is less.
struct PhGpuStencilFace {
  PhGpuCompareOp compareOp = PhGpuCompareOp::Always;
  PhGpuStencilOp failOp = PhGpuStencilOp::Keep;
  PhGpuStencilOp depthFailOp = PhGpuStencilOp::Keep;
  PhGpuStencilOp passOp = PhGpuStencilOp::Keep;
};

// Color component flags
enum class PhGpuColorComponent : uint8_t {
  None = 0,
  R = 1 << 0,
  G = 1 << 1,
  B = 1 << 2,
  A = 1 << 3,
  RGBA = 0x0F // R | G | B | A = 1 | 2 | 4 | 8 = 15
};

inline PhGpuColorComponent operator|(PhGpuColorComponent a,
                                     PhGpuColorComponent b) {
  return static_cast<PhGpuColorComponent>(static_cast<uint8_t>(a) |
                                          static_cast<uint8_t>(b));
}

// Graphics pipeline descriptor
struct PhGpuGraphicsPipelineDesc {
  PhGpuShader *shader = nullptr;

  // Vertex input
  std::vector<PhGpuVertexAttribute> vertexAttributes;
  std::vector<PhGpuVertexBinding> vertexBindings;

  // Primitive assembly
  PhGpuPrimitiveTopology topology = PhGpuPrimitiveTopology::TriangleList;

  // Rasterization
  bool depthClampEnable = false;
  PhGpuFillMode fillMode = PhGpuFillMode::Fill;
  PhGpuCullMode cullMode = PhGpuCullMode::None;
  bool frontFaceCounterClockwise = false;

  // Depth/Stencil
  bool depthTestEnable = false;
  bool depthWriteEnable = false;
  PhGpuCompareOp depthCompareOp = PhGpuCompareOp::Less;
  PhGpuTextureFormat depthAttachmentFormat = PhGpuTextureFormat::Unknown;
  // Takes a depthAttachmentFormat with a stencil (D24S8, D32FS8). The masks are
  // of the bits that are compared, and of those that can change.
  bool stencilTestEnable = false;
  PhGpuStencilFace stencilFront;
  PhGpuStencilFace stencilBack;
  uint8_t stencilCompareMask = 0xff;
  uint8_t stencilWriteMask = 0xff;

  // Blending
  bool blendEnable = false;
  PhGpuBlendFactor srcColorBlendFactor = PhGpuBlendFactor::One;
  PhGpuBlendFactor dstColorBlendFactor = PhGpuBlendFactor::Zero;
  PhGpuBlendOp colorBlendOp = PhGpuBlendOp::Add;
  PhGpuBlendFactor srcAlphaBlendFactor = PhGpuBlendFactor::One;
  PhGpuBlendFactor dstAlphaBlendFactor = PhGpuBlendFactor::Zero;
  PhGpuBlendOp alphaBlendOp = PhGpuBlendOp::Add;
  PhGpuColorComponent colorWriteMask = PhGpuColorComponent::RGBA;

  // Render target
  // One for each colour target of the pass; none is one of RGBA8.
  std::vector<PhGpuTextureFormat> colorAttachmentFormats;

  // MSAA: must match the render target's sample count.
  PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
};

class PH_API PhGpuPipeline {
  friend class PhGpuDevice;
  friend class PhGpuCommandBuffer;

public:
  PhGpuPipeline();
  ~PhGpuPipeline();

  PhGpuPipeline(PhGpuPipeline &&) noexcept;
  PhGpuPipeline &operator=(PhGpuPipeline &&) noexcept;

  // Configuration (call before create())
  void setDescriptor(const PhGpuGraphicsPipelineDesc &desc);

  // Create pipeline using the current configuration
  bool create();

  void destroy();

  bool isValid() const;

  // Native pipeline access (for debugging/interop)
  void *nativePipeline() const;

private:
  // Internal initialization (called by PhGpuDevice)
  void initInternal(const std::weak_ptr<SDL_GPUDevice> &device, void *pipeline);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
