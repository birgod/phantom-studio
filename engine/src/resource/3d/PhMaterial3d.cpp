#include "PhMaterial3d.hpp"
#include "PhReflection.hpp"

struct PhMaterial3d::Impl {
  BlendMode blendMode = BlendMode::Opaque;
  CullMode  cullMode  = CullMode::Back;
  bool      depthWrite = true;
  bool      depthTest  = true;
};

PhMaterial3d::PhMaterial3d() : _impl(std::make_unique<Impl>()) {}
PhMaterial3d::~PhMaterial3d() = default;

PhMaterial3d::BlendMode PhMaterial3d::getBlendMode() const { return _impl->blendMode; }
void PhMaterial3d::setBlendMode(BlendMode m) { _impl->blendMode = m; }

PhMaterial3d::CullMode PhMaterial3d::getCullMode() const { return _impl->cullMode; }
void PhMaterial3d::setCullMode(CullMode m) { _impl->cullMode = m; }

bool PhMaterial3d::getDepthWrite() const { return _impl->depthWrite; }
void PhMaterial3d::setDepthWrite(bool v) { _impl->depthWrite = v; }

bool PhMaterial3d::getDepthTest() const { return _impl->depthTest; }
void PhMaterial3d::setDepthTest(bool v) { _impl->depthTest = v; }

PH_REGISTRATION {
  PhType<PhMaterial3d>("PhMaterial3d")
      .base_class<PhResource>();
}
