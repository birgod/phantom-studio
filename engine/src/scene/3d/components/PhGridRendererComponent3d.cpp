#include "scene/3d/components/PhGridRendererComponent3d.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

struct FragGridUniform {
  float invVP[16];    // offset   0, 64 bytes
  float vpRel[16];    // offset  64, 64 bytes
  float cameraPos[4]; // offset 128, 16 bytes
  float nearFade;     // offset 144,  4 bytes
  float farFade;      // offset 148,  4 bytes
  float planeMode;    // offset 152,  4 bytes
  float axisAligned;  // offset 156,  4 bytes
  float originDepth;  // offset 160,  4 bytes
  float tMin;         // offset 164,  4 bytes
  float pad[2];       // offset 168,  8 bytes
  float axisLineU[4]; // offset 176, 16 bytes
  float axisLineV[4]; // offset 192, 16 bytes
};
static_assert(sizeof(FragGridUniform) == 208);

struct PhGridRendererComponent3d::Impl {
  std::unique_ptr<PhGpuShader> gpuShader;
  // One per overlay target format. The editor viewport and a render texture
  // can differ, and the same grid may draw into both every frame.
  std::unordered_map<PhGpuTextureFormat, std::shared_ptr<PhGpuPipeline>>
      pipelines;
  float nearFade = 20.0f;
  float farFade = 200.0f;
  int plane = 0; // 0 = XZ, 1 = XY, 2 = YZ
  bool axisAligned = false;
};

PhGridRendererComponent3d::PhGridRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhGridRendererComponent3d::~PhGridRendererComponent3d() = default;

void PhGridRendererComponent3d::setNearFade(float d) {
  if (_impl->nearFade == d) {
    return;
  }
  _impl->nearFade = d;
  notifyPropertyChanged("nearFade");
}
float PhGridRendererComponent3d::getNearFade() const { return _impl->nearFade; }
void PhGridRendererComponent3d::setFarFade(float d) {
  if (_impl->farFade == d) {
    return;
  }
  _impl->farFade = d;
  notifyPropertyChanged("farFade");
}
float PhGridRendererComponent3d::getFarFade() const { return _impl->farFade; }
void PhGridRendererComponent3d::setPlane(int mode) {
  if (_impl->plane == mode)
    return;
  _impl->plane = mode;
  notifyPropertyChanged("plane");
}
int PhGridRendererComponent3d::getPlane() const { return _impl->plane; }
void PhGridRendererComponent3d::setAxisAligned(bool aligned) {
  if (_impl->axisAligned == aligned)
    return;
  _impl->axisAligned = aligned;
  notifyPropertyChanged("axisAligned");
}
bool PhGridRendererComponent3d::getAxisAligned() const {
  return _impl->axisAligned;
}

PhGpuPipeline *
PhGridRendererComponent3d::ensurePipeline(PhGpuTextureFormat format) {
  if (auto it = _impl->pipelines.find(format); it != _impl->pipelines.end())
    return it->second.get();

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;
  auto *device = gs->getDevice();

  if (!_impl->gpuShader) {
    const std::string vertPath = "exe://shader/grid.vert.spv";
    const std::string fragPath = "exe://shader/grid.frag.spv";

    auto gpuShader = device->newShader();
    if (!gpuShader->loadVertexBytecodeFromFile(vertPath) ||
        !gpuShader->loadFragmentBytecodeFromFile(fragPath)) {
      return nullptr;
    }
    // The vertex stage only emits the quad's NDC; everything else is
    // per-fragment.
    gpuShader->setVertexUniformBufferCount(0);
    gpuShader->setFragmentSamplerCount(0);
    // set=3 binding=0: FragGridBlock
    gpuShader->setFragmentUniformBufferCount(1);
    if (!gpuShader->create() || !gpuShader->isValid()) {
      return nullptr;
    }
    _impl->gpuShader = std::move(gpuShader);
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = _impl->gpuShader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  // No vertex bindings: positions are generated from gl_VertexIndex

  desc.colorAttachmentFormats.push_back(format);
  // The 3D targets are single-sampled; the post-process chain's FXAA does
  // the anti-aliasing.
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = false; // transparent — don't occlude scene objects
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.colorBlendOp = PhGpuBlendOp::Add;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.alphaBlendOp = PhGpuBlendOp::Add;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    return nullptr;
  }

  PhGpuPipeline *created = pipeline.get();
  _impl->pipelines.emplace(format, std::move(pipeline));
  return created;
}

void PhGridRendererComponent3d::render3d(const PhRender3dContext &context) {
  PhGpuPipeline *pipeline = ensurePipeline(context.overlayFormat);
  if (!pipeline)
    return;

  PhGpuCommandBuffer &cb = context.commandBuffer;
  const PhMatrix4f &viewProjection = context.viewProjection;
  const PhVector3f &cameraPosition = context.cameraPosition;

  cb.bindGraphicsPipeline(*pipeline);

  // Two things put this pass' accuracy at the mercy of the far plane, and both
  // had to go. Unlike ordinary geometry, which is transformed forwards from its
  // own local space, the grid rebuilds a world position from the inverse
  // view-projection -- so its error is set by the absolute magnitude of the
  // points it reconstructs, and the far plane puts those a thousand units out.
  // At a deep zoom one fp32 ulp there is several pixels here, and the lattice
  // slides around as the camera orbits while the polygons beside it stay put.
  //
  // First: reconstruct camera-relative. Moving the camera to the origin before
  // inverting keeps every quantity the size of what is on screen, and the world
  // position is that offset plus the exact camera position. The inverse is done
  // in double because near/far leave the fp32 view-projection ill-conditioned
  // by ~1e6 once the near plane closes in.
  //
  // Second -- and this is the one that actually shows -- the ray itself is
  // rebuilt in the fragment shader. It used to be built per-vertex and
  // interpolated, and its far end is a thousand units long: the hardware
  // interpolator is not exact fp32, and the error it leaves on a vector that
  // large survives being multiplied by the tiny ray parameter. Measured on the
  // editor camera at its closest, the whole lattice sat 3 px off the world.
  Eigen::Matrix4d toWorld = Eigen::Matrix4d::Identity();
  toWorld.block<3, 1>(0, 3) = cameraPosition.toEigen().cast<double>();
  const Eigen::Matrix4d vpRel =
      viewProjection.toEigen().cast<double>() * toWorld;
  const Eigen::Matrix4f invVPRel = vpRel.inverse().cast<float>();
  const Eigen::Matrix4f vpRelF = vpRel.cast<float>();

  // Where the ray origin is taken, as an NDC depth. A perspective camera has no
  // depth of its own -- it maps to w == 0, which is what tells the two apart --
  // and its near plane is already right in front of it, so 0 is the closest
  // approach. An orthographic one does have a depth, and needs it: its range is
  // symmetric about the camera (see syncOrthographicExtents), so NDC 0 lies a
  // far plane behind, which is the magnitude this is all trying to avoid.
  const bool orthographic =
      vpRel.row(3).head<3>().norm() < std::abs(vpRel(3, 3));
  const float originDepth =
      orthographic ? std::clamp(float(vpRel(2, 3) / vpRel(3, 3)), 0.0f, 0.9f)
                   : 0.0f;
  // t runs from 0 at originDepth to 1 at the far plane, affinely in the
  // orthographic case, so the near end of the depth range sits here.
  const float tMin = -originDepth / (1.0f - originDepth);

  // The two world axes lying in the grid plane, projected once here rather than
  // reconstructed per fragment. Both pass through the world origin, which is at
  // -cameraPosition in the camera-relative frame everything else uses.
  const Eigen::Vector3d axisDirU =
      _impl->plane == 2 ? Eigen::Vector3d(0, 0, 1) : Eigen::Vector3d(1, 0, 0);
  const Eigen::Vector3d axisDirV =
      _impl->plane == 0 ? Eigen::Vector3d(0, 0, 1) : Eigen::Vector3d(0, 1, 0);
  const Eigen::Vector3d originRel = -toWorld.block<3, 1>(0, 3);
  const auto projectAxis = [&](const Eigen::Vector3d &direction) {
    const Eigen::Vector4d point =
        vpRel *
        Eigen::Vector4d(originRel.x(), originRel.y(), originRel.z(), 1.0);
    const Eigen::Vector4d along =
        vpRel *
        Eigen::Vector4d(direction.x(), direction.y(), direction.z(), 0.0);
    // A 3D line projects to a 2D line, whose homogeneous coefficients are the
    // cross product of the images of a point on it and of its direction. This
    // holds at every angle, the horizon included, which is the whole point.
    Eigen::Vector3d line =
        Eigen::Vector3d(point.x(), point.y(), point.w())
            .cross(Eigen::Vector3d(along.x(), along.y(), along.w()));
    // Scale it so dot(line, (ndc, 1)) comes out as a distance in pixels.
    const double gx = line.x() * 2.0 / std::max(context.viewportWidth, 1.0f);
    const double gy = line.y() * 2.0 / std::max(context.viewportHeight, 1.0f);
    const double gradient = std::hypot(gx, gy);
    Eigen::Vector4f packed = Eigen::Vector4f::Zero();
    // An axis pointing straight at the viewer projects to a point, not a line;
    // w == 0 then says there is nothing to draw rather than dividing by it.
    if (gradient > 1e-12) {
      line /= gradient;
      packed << float(line.x()), float(line.y()), float(line.z()), 1.0f;
    }
    return packed;
  };
  const Eigen::Vector4f axisLineU = projectAxis(axisDirU);
  const Eigen::Vector4f axisLineV = projectAxis(axisDirV);

  FragGridUniform frag{};
  std::memcpy(frag.axisLineU, axisLineU.data(), sizeof(float) * 4);
  std::memcpy(frag.axisLineV, axisLineV.data(), sizeof(float) * 4);
  std::memcpy(frag.invVP, invVPRel.data(), sizeof(float) * 16);
  std::memcpy(frag.vpRel, vpRelF.data(), sizeof(float) * 16);
  frag.originDepth = originDepth;
  frag.tMin = tMin;
  frag.cameraPos[0] = cameraPosition.x();
  frag.cameraPos[1] = cameraPosition.y();
  frag.cameraPos[2] = cameraPosition.z();
  frag.cameraPos[3] = 0.0f;
  frag.nearFade = _impl->nearFade;
  frag.farFade = _impl->farFade;
  frag.planeMode = static_cast<float>(_impl->plane);
  frag.axisAligned = _impl->axisAligned ? 1.0f : 0.0f;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag)));

  // 6 vertices, 2 triangles — full-screen quad via gl_VertexIndex in shader
  cb.draw(6);
}

void PhGridRendererComponent3d::onStart() {}

void PhGridRendererComponent3d::onStop() {
  _impl->pipelines.clear();
  _impl->gpuShader.reset();
}

PH_REGISTRATION {
  PhType<PhGridRendererComponent3d>("GridRendererComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .property(
          "nearFade",
          [](const PhGridRendererComponent3d &g) { return g.getNearFade(); },
          [](PhGridRendererComponent3d &g, float v) { g.setNearFade(v); })
      .property(
          "farFade",
          [](const PhGridRendererComponent3d &g) { return g.getFarFade(); },
          [](PhGridRendererComponent3d &g, float v) { g.setFarFade(v); })
      .property(
          "plane",
          [](const PhGridRendererComponent3d &g) { return g.getPlane(); },
          [](PhGridRendererComponent3d &g, int v) { g.setPlane(v); })
      .property(
          "axisAligned",
          [](const PhGridRendererComponent3d &g) { return g.getAxisAligned(); },
          [](PhGridRendererComponent3d &g, bool v) { g.setAxisAligned(v); });
}
