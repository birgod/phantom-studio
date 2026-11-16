#include "resource/ml/PhModelResource.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "ml/PhMlBackend.hpp"
#include "ml/PhMlServer.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"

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

const std::string &PhModelResource::path() const { return _impl->path; }

std::unique_ptr<PhMlSession> PhModelResource::openWorkerSession() const {
  auto *server = PhEngine::getInstance().findSubsystem<PhMlServer>();
  if (_impl->path.empty() || !server)
    return nullptr;
  PhModelDesc desc;
  desc.path = _impl->path;
  desc.backend = _impl->backend;
  desc.device = _impl->device;
  desc.options["intraOpThreads"] =
      std::to_string(PhThread::backgroundComputeThreads());
  desc.options["allowSpinning"] = "0";
  return server->createSession(desc);
}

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

namespace {
std::string formatSpecs(const std::vector<PhTensorSpec> &specs) {
  std::string out;
  for (const auto &spec : specs) {
    if (!out.empty())
      out += "\n";
    out += spec.name + " [";
    for (size_t i = 0; i < spec.shape.size(); ++i) {
      if (i)
        out += ",";
      out +=
          spec.shape[i] < 0 ? std::string("?") : std::to_string(spec.shape[i]);
    }
    out += "] ";
    out += phDTypeName(spec.dtype);
  }
  return out;
}
} // namespace

std::string PhModelResource::inputInfo() const {
  return formatSpecs(_impl->inputSpecs);
}
std::string PhModelResource::outputInfo() const {
  return formatSpecs(_impl->outputSpecs);
}

void PhModelResource::onLoad() {
  _impl->session.reset();
  _impl->inputSpecs.clear();
  _impl->outputSpecs.clear();
  if (_impl->path.empty())
    return;

  auto *server = PhEngine::getInstance().findSubsystem<PhMlServer>();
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
  PhType<PhModelResource>("ModelResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "AI")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "onnx ort pt torchscript lgb lgbm")
      .begin_enum<PhMlDevice>("MlDevice")
      .value("Auto", PhMlDevice::Auto)
      .value("Cpu", PhMlDevice::Cpu)
      .value("Cuda", PhMlDevice::Cuda)
      .value("Metal", PhMlDevice::Metal)
      .value("DirectML", PhMlDevice::DirectML)
      .end_enum()
      .property(
          "backend", [](const PhModelResource &r) { return r.backend(); },
          [](PhModelResource &r, const std::string &v) { r.setBackend(v); })
      .meta(PhMeta::ProviderKind, "ml")
      .property(
          "device",
          [](const PhModelResource &r) { return static_cast<int>(r.device()); },
          [](PhModelResource &r, int v) {
            r.setDevice(static_cast<PhMlDevice>(v));
          })
      .meta(PhMeta::Enum, "MlDevice")
      .readonly_property("inputs",
                         [](const PhModelResource &r) { return r.inputInfo(); })
      .readonly_property(
          "outputs", [](const PhModelResource &r) { return r.outputInfo(); });
}
