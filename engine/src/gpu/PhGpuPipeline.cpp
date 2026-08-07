#include "PhGpuPipeline.hpp"
#include "PhGpuShader.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <vector>

namespace {
SDL_GPUTextureFormat convertTextureFormat(PhGpuTextureFormat format) {
  switch (format) {
  case PhGpuTextureFormat::R8:
    return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
  case PhGpuTextureFormat::RG8:
    return SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
  case PhGpuTextureFormat::RGBA8:
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  case PhGpuTextureFormat::BGRA8:
    return SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
  case PhGpuTextureFormat::R16:
    return SDL_GPU_TEXTUREFORMAT_R16_UNORM;
  case PhGpuTextureFormat::RG16:
    return SDL_GPU_TEXTUREFORMAT_R16G16_UNORM;
  case PhGpuTextureFormat::RGBA16:
    return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM;
  case PhGpuTextureFormat::R16F:
    return SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
  case PhGpuTextureFormat::RG16F:
    return SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
  case PhGpuTextureFormat::RGBA16F:
    return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
  case PhGpuTextureFormat::R32F:
    return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
  case PhGpuTextureFormat::RG32F:
    return SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT;
  case PhGpuTextureFormat::RGBA32F:
    return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
  case PhGpuTextureFormat::D16:
    return SDL_GPU_TEXTUREFORMAT_D16_UNORM;
  case PhGpuTextureFormat::D24S8:
    return SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
  case PhGpuTextureFormat::D32F:
    return SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
  case PhGpuTextureFormat::D32FS8:
    return SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
  default:
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  }
}

SDL_GPUVertexElementFormat convertVertexFormat(PhGpuVertexFormat format) {
  switch (format) {
  case PhGpuVertexFormat::Float:
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;
  case PhGpuVertexFormat::Float2:
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
  case PhGpuVertexFormat::Float3:
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
  case PhGpuVertexFormat::Float4:
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
  case PhGpuVertexFormat::Byte4Norm:
    return SDL_GPU_VERTEXELEMENTFORMAT_BYTE4_NORM;
  case PhGpuVertexFormat::UByte4Norm:
    return SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM;
  case PhGpuVertexFormat::Short2:
    return SDL_GPU_VERTEXELEMENTFORMAT_SHORT2;
  case PhGpuVertexFormat::Short2Norm:
    return SDL_GPU_VERTEXELEMENTFORMAT_SHORT2_NORM;
  case PhGpuVertexFormat::Short4:
    return SDL_GPU_VERTEXELEMENTFORMAT_SHORT4;
  case PhGpuVertexFormat::Short4Norm:
    return SDL_GPU_VERTEXELEMENTFORMAT_SHORT4_NORM;
  default:
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
  }
}

SDL_GPUVertexInputRate convertVertexInputRate(PhGpuVertexInputRate rate) {
  switch (rate) {
  case PhGpuVertexInputRate::Vertex:
    return SDL_GPU_VERTEXINPUTRATE_VERTEX;
  case PhGpuVertexInputRate::Instance:
    return SDL_GPU_VERTEXINPUTRATE_INSTANCE;
  default:
    return SDL_GPU_VERTEXINPUTRATE_VERTEX;
  }
}

SDL_GPUPrimitiveType convertPrimitiveTopology(PhGpuPrimitiveTopology topology) {
  switch (topology) {
  case PhGpuPrimitiveTopology::TriangleList:
    return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
  case PhGpuPrimitiveTopology::TriangleStrip:
    return SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
  case PhGpuPrimitiveTopology::LineList:
    return SDL_GPU_PRIMITIVETYPE_LINELIST;
  case PhGpuPrimitiveTopology::LineStrip:
    return SDL_GPU_PRIMITIVETYPE_LINESTRIP;
  case PhGpuPrimitiveTopology::PointList:
    return SDL_GPU_PRIMITIVETYPE_POINTLIST;
  default:
    return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
  }
}

SDL_GPUBlendFactor convertBlendFactor(PhGpuBlendFactor factor) {
  switch (factor) {
  case PhGpuBlendFactor::Zero:
    return SDL_GPU_BLENDFACTOR_ZERO;
  case PhGpuBlendFactor::One:
    return SDL_GPU_BLENDFACTOR_ONE;
  case PhGpuBlendFactor::SrcColor:
    return SDL_GPU_BLENDFACTOR_SRC_COLOR;
  case PhGpuBlendFactor::OneMinusSrcColor:
    return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
  case PhGpuBlendFactor::DstColor:
    return SDL_GPU_BLENDFACTOR_DST_COLOR;
  case PhGpuBlendFactor::OneMinusDstColor:
    return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR;
  case PhGpuBlendFactor::SrcAlpha:
    return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
  case PhGpuBlendFactor::OneMinusSrcAlpha:
    return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
  case PhGpuBlendFactor::DstAlpha:
    return SDL_GPU_BLENDFACTOR_DST_ALPHA;
  case PhGpuBlendFactor::OneMinusDstAlpha:
    return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
  default:
    return SDL_GPU_BLENDFACTOR_ZERO;
  }
}

SDL_GPUBlendOp convertBlendOp(PhGpuBlendOp op) {
  switch (op) {
  case PhGpuBlendOp::Add:
    return SDL_GPU_BLENDOP_ADD;
  case PhGpuBlendOp::Subtract:
    return SDL_GPU_BLENDOP_SUBTRACT;
  case PhGpuBlendOp::ReverseSubtract:
    return SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
  case PhGpuBlendOp::Min:
    return SDL_GPU_BLENDOP_MIN;
  case PhGpuBlendOp::Max:
    return SDL_GPU_BLENDOP_MAX;
  default:
    return SDL_GPU_BLENDOP_ADD;
  }
}

SDL_GPUCompareOp convertCompareOp(PhGpuCompareOp op) {
  switch (op) {
  case PhGpuCompareOp::Never:
    return SDL_GPU_COMPAREOP_NEVER;
  case PhGpuCompareOp::Less:
    return SDL_GPU_COMPAREOP_LESS;
  case PhGpuCompareOp::Equal:
    return SDL_GPU_COMPAREOP_EQUAL;
  case PhGpuCompareOp::LessOrEqual:
    return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
  case PhGpuCompareOp::Greater:
    return SDL_GPU_COMPAREOP_GREATER;
  case PhGpuCompareOp::NotEqual:
    return SDL_GPU_COMPAREOP_NOT_EQUAL;
  case PhGpuCompareOp::GreaterOrEqual:
    return SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
  case PhGpuCompareOp::Always:
    return SDL_GPU_COMPAREOP_ALWAYS;
  default:
    return SDL_GPU_COMPAREOP_LESS;
  }
}

SDL_GPUColorComponentFlags convertColorWriteMask(PhGpuColorComponent mask) {
  SDL_GPUColorComponentFlags flags = 0;
  uint8_t m = static_cast<uint8_t>(mask);
  if (m & static_cast<uint8_t>(PhGpuColorComponent::R)) {
    flags |= SDL_GPU_COLORCOMPONENT_R;
  }
  if (m & static_cast<uint8_t>(PhGpuColorComponent::G)) {
    flags |= SDL_GPU_COLORCOMPONENT_G;
  }
  if (m & static_cast<uint8_t>(PhGpuColorComponent::B)) {
    flags |= SDL_GPU_COLORCOMPONENT_B;
  }
  if (m & static_cast<uint8_t>(PhGpuColorComponent::A)) {
    flags |= SDL_GPU_COLORCOMPONENT_A;
  }
  return flags;
}
} // namespace

struct PhGpuPipeline::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUGraphicsPipeline *pipeline = nullptr;
  PhGpuGraphicsPipelineDesc desc;
};

PhGpuPipeline::PhGpuPipeline() : _impl(std::make_unique<Impl>()) {}

PhGpuPipeline::~PhGpuPipeline() { destroy(); }

PhGpuPipeline::PhGpuPipeline(PhGpuPipeline &&) noexcept = default;
PhGpuPipeline &PhGpuPipeline::operator=(PhGpuPipeline &&) noexcept = default;

void PhGpuPipeline::destroy() {
  if (_impl->pipeline && _impl->device) {
    SDL_ReleaseGPUGraphicsPipeline(_impl->device, _impl->pipeline);
    _impl->pipeline = nullptr;
  }
  _impl->device = nullptr;
}

bool PhGpuPipeline::isValid() const { return _impl->pipeline != nullptr; }

void PhGpuPipeline::setDescriptor(const PhGpuGraphicsPipelineDesc &desc) {
  _impl->desc = desc;
}

bool PhGpuPipeline::create() {
  if (!_impl->device)
    return false;

  if (_impl->pipeline)
    return false;

  if (!_impl->desc.shader || !_impl->desc.shader->isValid())
    return false;

  SDL_GPUGraphicsPipelineCreateInfo createInfo{};
  createInfo.props = 0;

  createInfo.vertex_shader =
      static_cast<SDL_GPUShader *>(_impl->desc.shader->nativeVertexShader());

  createInfo.fragment_shader =
      static_cast<SDL_GPUShader *>(_impl->desc.shader->nativeFragmentShader());

  std::vector<SDL_GPUVertexAttribute> vertexAttributes;
  for (const auto &attr : _impl->desc.vertexAttributes) {
    SDL_GPUVertexAttribute sdlAttr{};
    sdlAttr.location = attr.location;
    sdlAttr.buffer_slot = attr.binding;
    sdlAttr.format = convertVertexFormat(attr.format);
    sdlAttr.offset = attr.offset;
    vertexAttributes.push_back(sdlAttr);
  }

  std::vector<SDL_GPUVertexBufferDescription> vertexBindings;
  for (const auto &binding : _impl->desc.vertexBindings) {
    SDL_GPUVertexBufferDescription sdlBinding{};
    sdlBinding.slot = binding.binding;
    sdlBinding.pitch = binding.stride;
    sdlBinding.input_rate = convertVertexInputRate(binding.inputRate);
    sdlBinding.instance_step_rate = 0;
    vertexBindings.push_back(sdlBinding);
  }

  SDL_GPUVertexInputState vertexInputState{};
  vertexInputState.vertex_buffer_descriptions = vertexBindings.data();
  vertexInputState.num_vertex_buffers = vertexBindings.size();
  vertexInputState.vertex_attributes = vertexAttributes.data();
  vertexInputState.num_vertex_attributes = vertexAttributes.size();

  createInfo.vertex_input_state = vertexInputState;

  createInfo.primitive_type = convertPrimitiveTopology(_impl->desc.topology);

  createInfo.multisample_state.sample_count = static_cast<SDL_GPUSampleCount>(
      static_cast<uint8_t>(_impl->desc.sampleCount));

  SDL_GPURasterizerState rasterizerState{};
  rasterizerState.fill_mode = _impl->desc.fillMode == PhGpuFillMode::Line
                                  ? SDL_GPU_FILLMODE_LINE
                                  : SDL_GPU_FILLMODE_FILL;
  rasterizerState.cull_mode =
      _impl->desc.cullMode == PhGpuCullMode::Back    ? SDL_GPU_CULLMODE_BACK
      : _impl->desc.cullMode == PhGpuCullMode::Front ? SDL_GPU_CULLMODE_FRONT
                                                     : SDL_GPU_CULLMODE_NONE;
  rasterizerState.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;

  createInfo.rasterizer_state = rasterizerState;

  std::vector<SDL_GPUTextureFormat> formats;
  if (!_impl->desc.colorAttachmentFormats.empty()) {
    for (PhGpuTextureFormat format : _impl->desc.colorAttachmentFormats) {
      formats.push_back(convertTextureFormat(format));
    }
  } else {
    for (uint32_t i = 0; i < _impl->desc.colorAttachmentCount; ++i) {
      formats.push_back(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    }
  }

  SDL_GPUColorTargetBlendState blendState{};
  blendState.enable_blend = _impl->desc.blendEnable;
  blendState.src_color_blendfactor =
      convertBlendFactor(_impl->desc.srcColorBlendFactor);
  blendState.dst_color_blendfactor =
      convertBlendFactor(_impl->desc.dstColorBlendFactor);
  blendState.color_blend_op = convertBlendOp(_impl->desc.colorBlendOp);
  blendState.src_alpha_blendfactor =
      convertBlendFactor(_impl->desc.srcAlphaBlendFactor);
  blendState.dst_alpha_blendfactor =
      convertBlendFactor(_impl->desc.dstAlphaBlendFactor);
  blendState.alpha_blend_op = convertBlendOp(_impl->desc.alphaBlendOp);
  blendState.color_write_mask =
      convertColorWriteMask(_impl->desc.colorWriteMask);

  std::vector<SDL_GPUColorTargetDescription> colorTargetDescs;
  for (uint32_t i = 0; i < _impl->desc.colorAttachmentCount; ++i) {
    SDL_GPUColorTargetDescription colorTargetDesc{};
    colorTargetDesc.format = formats[i];
    colorTargetDesc.blend_state = blendState;
    colorTargetDescs.push_back(colorTargetDesc);
  }

  createInfo.target_info.color_target_descriptions = colorTargetDescs.data();
  createInfo.target_info.num_color_targets = colorTargetDescs.size();

  if (_impl->desc.depthAttachmentFormat != PhGpuTextureFormat::Unknown) {
    createInfo.target_info.has_depth_stencil_target = true;
    createInfo.target_info.depth_stencil_format =
        convertTextureFormat(_impl->desc.depthAttachmentFormat);

    SDL_GPUDepthStencilState depthState{};
    depthState.enable_depth_test = _impl->desc.depthTestEnable;
    depthState.enable_depth_write = _impl->desc.depthWriteEnable;
    depthState.compare_op = convertCompareOp(_impl->desc.depthCompareOp);
    createInfo.depth_stencil_state = depthState;
  } else {
    createInfo.target_info.has_depth_stencil_target = false;
  }

  _impl->pipeline = SDL_CreateGPUGraphicsPipeline(_impl->device, &createInfo);

  if (!_impl->pipeline)
    return false;

  return true;
}

void PhGpuPipeline::initInternal(void *device, void *pipeline) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->pipeline = static_cast<SDL_GPUGraphicsPipeline *>(pipeline);
}

void *PhGpuPipeline::nativePipeline() const { return _impl->pipeline; }

PH_REGISTRATION {
  PhType<PhGpuPipeline>("GpuPipeline")
      .module("Gpu")
      .constructor<>()
      .method("destroy", &PhGpuPipeline::destroy)
      .method("isValid", &PhGpuPipeline::isValid);
}
