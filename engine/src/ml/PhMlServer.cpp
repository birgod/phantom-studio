#include "ml/PhMlServer.hpp"

#include "core/PhProvided.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <unordered_map>

namespace {

// Builtin passthrough backend. Loads nothing; each input tensor is echoed as an
// output (optionally scaled by options["scale"]). It exists so the tensor /
// session / graph plumbing is exercisable headlessly before any framework
// plugin is present.
class PhBuiltinMlSession : public PhMlSession {
public:
  explicit PhBuiltinMlSession(float scale) : _scale(scale) {}

  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override { return {}; }
  std::vector<PhTensorSpec> outputSpecs() const override { return {}; }

  PhTensorMap run(const PhTensorMap &inputs) override {
    PhTensorMap outputs;
    for (const auto &[name, tensor] : inputs) {
      if (!tensor) {
        outputs[name] = nullptr;
        continue;
      }
      auto out = tensor->clone();
      if (_scale != 1.0f) {
        if (float *p = out->floatData()) {
          const int64_t count = out->elementCount();
          for (int64_t i = 0; i < count; ++i)
            p[i] *= _scale;
        }
      }
      outputs[name] = std::move(out);
    }
    return outputs;
  }

private:
  float _scale;
};

class PhBuiltinMlBackend : public PhMlBackend {
public:
  std::string name() const override { return "builtin"; }
  std::string displayName() const override { return "Builtin (passthrough)"; }

  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &desc) override {
    float scale = 1.0f;
    if (auto it = desc.options.find("scale"); it != desc.options.end()) {
      try {
        scale = std::stof(it->second);
      } catch (...) {
      }
    }
    return std::make_unique<PhBuiltinMlSession>(scale);
  }
};

std::string lowerExtension(const std::string &path) {
  std::string ext = std::filesystem::path(path).extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return ext;
}

} // namespace

const char *phMlDeviceName(PhMlDevice device) {
  switch (device) {
  case PhMlDevice::Cpu:
    return "cpu";
  case PhMlDevice::Cuda:
    return "cuda";
  case PhMlDevice::Metal:
    return "metal";
  case PhMlDevice::DirectML:
    return "directml";
  default:
    return "auto";
  }
}

struct PhMlServer::Impl {
  std::unordered_map<std::string, std::shared_ptr<PhMlBackend>> backends;
  std::vector<std::string> order;
  std::string defaultBackend;
  bool initialized = false;
};

PhMlServer::PhMlServer() : _impl(std::make_unique<Impl>()) {}
PhMlServer::~PhMlServer() = default;

bool PhMlServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  registerBackend(std::make_shared<PhBuiltinMlBackend>());
  return true;
}

void PhMlServer::finalize() {
  if (!_impl->initialized)
    return;
  _impl->backends.clear();
  _impl->order.clear();
  _impl->defaultBackend.clear();
  _impl->initialized = false;
}

void PhMlServer::registerBackend(const std::shared_ptr<PhMlBackend> &backend) {
  if (!backend)
    return;
  const std::string name = backend->name();
  if (name.empty() || _impl->backends.contains(name))
    return;
  _impl->backends[name] = backend;
  _impl->order.push_back(name);
  PhProvided::note("ml", name);
  if (_impl->defaultBackend.empty())
    _impl->defaultBackend = name;
}

void PhMlServer::unregisterBackend(const std::string &name) {
  _impl->backends.erase(name);
  std::erase(_impl->order, name);
  if (_impl->defaultBackend == name)
    _impl->defaultBackend =
        _impl->order.empty() ? std::string() : _impl->order.front();
}

bool PhMlServer::hasBackend(const std::string &name) const {
  return _impl->backends.contains(name);
}

PhMlBackend *PhMlServer::getBackend(const std::string &name) const {
  auto it = _impl->backends.find(name);
  return it == _impl->backends.end() ? nullptr : it->second.get();
}

std::vector<std::string> PhMlServer::getBackendNames() const {
  std::vector<std::string> names;
  names.reserve(_impl->order.size());
  for (const auto &name : _impl->order)
    if (_impl->backends.contains(name))
      names.push_back(name);
  return names;
}

PhMlBackend *PhMlServer::findBackendForPath(const std::string &path) const {
  const std::string ext = lowerExtension(path);
  if (ext.empty())
    return nullptr;
  for (const auto &name : _impl->order) {
    auto it = _impl->backends.find(name);
    if (it == _impl->backends.end())
      continue;
    for (const auto &e : it->second->supportedExtensions())
      if (e == ext)
        return it->second.get();
  }
  return nullptr;
}

void PhMlServer::setDefaultBackend(const std::string &name) {
  if (_impl->backends.contains(name))
    _impl->defaultBackend = name;
}

PhMlBackend *PhMlServer::getDefaultBackend() const {
  return getBackend(_impl->defaultBackend);
}

std::unique_ptr<PhMlSession>
PhMlServer::createSession(const PhModelDesc &desc) const {
  PhMlBackend *backend = nullptr;
  if (!desc.backend.empty()) {
    // An explicitly named backend must exist; no silent fallback to default.
    backend = getBackend(desc.backend);
    if (!backend)
      return nullptr;
  } else if (!desc.path.empty()) {
    backend = findBackendForPath(desc.path);
    if (!backend)
      backend = getDefaultBackend();
  } else {
    backend = getDefaultBackend();
  }
  return backend ? backend->createSession(desc) : nullptr;
}

PH_REGISTRATION {
  PhType<PhMlServer>("MlServer")
      .module("ML")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("hasBackend", &PhMlServer::hasBackend)
      .params({"name"})
      .method("getBackendNames", &PhMlServer::getBackendNames)
      .method("unregisterBackend", &PhMlServer::unregisterBackend)
      .params({"name"})
      .meta(PhMeta::Internal, true)
      .method("setDefaultBackend", &PhMlServer::setDefaultBackend)
      .params({"name"});
}
