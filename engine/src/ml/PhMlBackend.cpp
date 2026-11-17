#include "ml/PhMlBackend.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>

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

PhProviderServer *providers() {
  return PhEngine::getInstance().findSubsystem<PhProviderServer>();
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

std::shared_ptr<PhMlBackend> phCreateBuiltinMlBackend() {
  return std::make_shared<PhBuiltinMlBackend>();
}

std::shared_ptr<PhMlBackend> phMlBackend(const std::string &name) {
  auto *server = providers();
  return server ? server->find<PhMlBackend>(name) : nullptr;
}

std::vector<std::string> phMlBackendNames() {
  auto *server = providers();
  return server ? server->getNames(std::string(PhMlBackend::kKind))
                : std::vector<std::string>{};
}

std::shared_ptr<PhMlBackend> phMlBackendForPath(const std::string &path) {
  const std::string ext = lowerExtension(path);
  auto *server = providers();
  if (ext.empty() || !server)
    return nullptr;
  for (const auto &backend : server->all<PhMlBackend>())
    for (const auto &e : backend->supportedExtensions())
      if (e == ext)
        return backend;
  return nullptr;
}

std::shared_ptr<PhMlBackend> phDefaultMlBackend() {
  auto *server = providers();
  return server ? server->choose<PhMlBackend>({}) : nullptr;
}

std::unique_ptr<PhMlSession> phCreateMlSession(const PhModelDesc &desc) {
  auto *server = providers();
  if (!server)
    return nullptr;
  // An explicitly named backend must exist; no silent fallback to default.
  std::string name = desc.backend;
  if (name.empty() && !desc.path.empty())
    if (const auto byPath = phMlBackendForPath(desc.path))
      name = byPath->name();
  // Leased while the session is made: its plugin going meanwhile waits.
  const auto backend = server->lease<PhMlBackend>(name);
  return backend ? backend->createSession(desc) : nullptr;
}

PH_REGISTRATION {
  PhModule("ML")
      .function("backendNames", &phMlBackendNames)
      .meta(PhMeta::Description,
            "The ML backends there are (ProviderServer kind \"ml\"): the "
            "engine's passthrough and those plugins bring (ONNX Runtime, "
            "Torch, LightGBM). ProviderServer.setDefault(\"ml\", name) picks "
            "the one a model with no backend and an unknown file runs on.");
}
