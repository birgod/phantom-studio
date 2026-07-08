#include "PhModelResource.hpp"
#include "PhEngine.hpp"
#include "PhLog.hpp"
#include "PhMlBackend.hpp"
#include "PhMlServer.hpp"
#include "PhReflection.hpp"

struct PhModelResource::Impl {
  std::string path;
  std::string backend; // "" -> resolve by extension / default
  PhMlDevice device = PhMlDevice::Auto;
  std::unique_ptr<PhMlSession> session;
  std::vector<PhTensorSpec> inputSpecs;
  std::vector<PhTensorSpec> outputSpecs;
};

PhModelResource::PhModelResource() : _impl(std::make_unique<Impl>()) {}
PhModelResource::~PhModelResource() = default;

bool PhModelResource::loadSource(const std::string &path) {
  _impl->path = path;
  return true;
}

const std::string &PhModelResource::backend() const { return _impl->backend; }
void PhModelResource::setBackend(const std::string &backend) {
  if (_impl->backend == backend)
    return;
  _impl->backend = backend;
  markDirty();
  notifyPropertyChanged("backend");
}

PhMlDevice PhModelResource::device() const { return _impl->device; }
void PhModelResource::setDevice(PhMlDevice device) {
  if (_impl->device == device)
    return;
  _impl->device = device;
  markDirty();
  notifyPropertyChanged("device");
}

PhMlSession *PhModelResource::session() const { return _impl->session.get(); }

std::vector<PhTensorSpec> PhModelResource::inputSpecs() const {
  return _impl->inputSpecs;
}
std::vector<PhTensorSpec> PhModelResource::outputSpecs() const {
  return _impl->outputSpecs;
}

void PhModelResource::onLoad() {
  _impl->session.reset();
  _impl->inputSpecs.clear();
  _impl->outputSpecs.clear();
  if (_impl->path.empty())
    return;

  auto *server = PhEngine::getInstance().getSubsystem<PhMlServer>();
  if (!server) {
    PH_LOG_ERROR("PhModelResource: no PhMlServer");
    return;
  }

  PhModelDesc desc;
  desc.path = _impl->path;
  desc.backend = _impl->backend;
  desc.device = _impl->device;
  _impl->session = server->createSession(desc);
  if (!_impl->session) {
    PH_LOG_ERROR("PhModelResource: failed to load model {}", _impl->path);
    return;
  }
  _impl->inputSpecs = _impl->session->inputSpecs();
  _impl->outputSpecs = _impl->session->outputSpecs();
}

void PhModelResource::onUnload() {
  _impl->session.reset();
  _impl->inputSpecs.clear();
  _impl->outputSpecs.clear();
}

PH_REGISTRATION {
  PhType<PhModelResource>("PhModelResource")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta("extensions", "onnx ort pt torchscript lgb lgbm")
      .begin_enum<PhMlDevice>("PhMlDevice")
      .value("Auto", PhMlDevice::Auto)
      .value("Cpu", PhMlDevice::Cpu)
      .value("Cuda", PhMlDevice::Cuda)
      .value("Metal", PhMlDevice::Metal)
      .value("DirectML", PhMlDevice::DirectML)
      .end_enum()
      .property(
          "backend", [](const PhModelResource &r) { return r.backend(); },
          [](PhModelResource &r, const std::string &v) { r.setBackend(v); })
      .property(
          "device",
          [](const PhModelResource &r) { return static_cast<int>(r.device()); },
          [](PhModelResource &r, int v) {
            r.setDevice(static_cast<PhMlDevice>(v));
          })
      .property_meta("enum", "PhMlDevice");
}
