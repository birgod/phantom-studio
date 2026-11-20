#include "resource/ml/PhModelResource.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "core/PhSnapshot.hpp"
#include "cv/PhClassNames.hpp"
#include "ml/PhMlBackend.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"

#include <filesystem>
#include <mutex>

// What a load made, replaced whole: a run under way keeps the session it
// started with.
struct PhModelLoaded {
  std::shared_ptr<PhMlSession> session;
  // The model file's size: what a session takes is the backend's to know,
  // and the weights it holds are about this.
  size_t bytes = 0;
  std::vector<PhTensorSpec> inputSpecs;
  std::vector<PhTensorSpec> outputSpecs;
};

struct PhModelResource::Impl {
  // The definition, written on the engine's thread; a loading thread reads a
  // copy (desc()).
  mutable std::mutex definitionMutex;
  std::string path;
  std::string backend; // "" -> resolve by extension / default
  PhMlDevice device = PhMlDevice::Auto;
  std::string classNames;
  PhSnapshot<PhModelLoaded> loaded{std::make_shared<const PhModelLoaded>()};

  PhModelDesc desc() const {
    std::lock_guard lock(definitionMutex);
    PhModelDesc desc;
    desc.path = path;
    desc.backend = backend;
    desc.device = device;
    return desc;
  }
};

PhModelResource::PhModelResource() : _impl(std::make_unique<Impl>()) {}
PhModelResource::~PhModelResource() = default;

const std::string &PhModelResource::path() const { return _impl->path; }

std::unique_ptr<PhMlSession> PhModelResource::openWorkerSession() const {
  PhModelDesc desc = _impl->desc();
  if (desc.path.empty())
    return nullptr;
  desc.options["intraOpThreads"] =
      std::to_string(PhThread::backgroundComputeThreads());
  desc.options["allowSpinning"] = "0";
  return phCreateMlSession(desc);
}

bool PhModelResource::loadSource(const std::string &path) {
  {
    std::lock_guard lock(_impl->definitionMutex);
    if (_impl->path == path)
      return true;
    _impl->path = path;
  }
  edited();
  return true;
}

bool PhModelResource::loadsInBackground() const {
  return !_impl->desc().path.empty();
}

const std::string &PhModelResource::backend() const { return _impl->backend; }
void PhModelResource::setBackend(const std::string &backend) {
  {
    std::lock_guard lock(_impl->definitionMutex);
    if (_impl->backend == backend)
      return;
    _impl->backend = backend;
  }
  edited();
  notifyPropertyChanged("backend");
}

PhMlDevice PhModelResource::device() const { return _impl->device; }
void PhModelResource::setDevice(PhMlDevice device) {
  {
    std::lock_guard lock(_impl->definitionMutex);
    if (_impl->device == device)
      return;
    _impl->device = device;
  }
  edited();
  notifyPropertyChanged("device");
}

const std::string &PhModelResource::getClassNames() const {
  return _impl->classNames;
}
void PhModelResource::setClassNames(const std::string &names) {
  {
    std::lock_guard lock(_impl->definitionMutex);
    if (_impl->classNames == names)
      return;
    _impl->classNames = names;
  }
  notifyPropertyChanged("classNames");
  notifyPropertyChanged("classes");
}

std::vector<std::string> PhModelResource::classNameList() const {
  std::string written, path;
  {
    std::lock_guard lock(_impl->definitionMutex);
    written = _impl->classNames;
    path = _impl->path;
  }
  if (auto names = phParseClassNames(written); !names.empty())
    return names;
  return phClassNamesBeside(path);
}

std::string PhModelResource::classesInfo() const {
  std::vector<std::string> names = phParseClassNames(_impl->classNames);
  std::string from = "written here";
  if (names.empty()) {
    names = phClassNamesBeside(path());
    from = "a file beside the model";
  }
  if (names.empty()) {
    if (const auto session = this->session())
      names = phClassNamesOfMetadata(session->metadata());
    from = "the model's metadata";
  }
  if (names.empty())
    return "COCO's 80 (none given)";
  return std::to_string(names.size()) + " from " + from + ": " +
         phJoinClassNames(names);
}

std::shared_ptr<PhMlSession> PhModelResource::session() const {
  return _impl->loaded.get()->session;
}

std::vector<PhTensorSpec> PhModelResource::inputSpecs() const {
  return _impl->loaded.get()->inputSpecs;
}
std::vector<PhTensorSpec> PhModelResource::outputSpecs() const {
  return _impl->loaded.get()->outputSpecs;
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
  return formatSpecs(inputSpecs());
}
std::string PhModelResource::outputInfo() const {
  return formatSpecs(outputSpecs());
}

void PhModelResource::onLoad() {
  const PhModelDesc desc = _impl->desc();
  auto loaded = std::make_shared<PhModelLoaded>();
  if (!desc.path.empty()) {
    loaded->session = phCreateMlSession(desc);
    if (loaded->session) {
      std::error_code error;
      const auto bytes = std::filesystem::file_size(
          PhFilePath::fromUtf8(PhFilePath::resolveString(desc.path)), error);
      loaded->bytes = error ? 0 : static_cast<size_t>(bytes);
      loaded->inputSpecs = loaded->session->inputSpecs();
      loaded->outputSpecs = loaded->session->outputSpecs();
    } else {
      PH_LOG_ERROR("PhModelResource: failed to load model {}", desc.path);
    }
  }
  _impl->loaded.set(std::move(loaded));
  notifyPropertyChanged("inputInfo");
  notifyPropertyChanged("outputInfo");
  notifyPropertyChanged("classes");
}

size_t PhModelResource::contentBytes() const {
  return _impl->loaded.get()->bytes;
}

bool PhModelResource::canReleaseContent() const {
  return !_impl->desc().path.empty();
}

void PhModelResource::onUnload() {
  _impl->loaded.set(std::make_shared<const PhModelLoaded>());
}

// The session in use stays until the new one is made.
void PhModelResource::onReload() { onLoad(); }
void PhModelResource::onEdited() { onLoad(); }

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
          "outputs", [](const PhModelResource &r) { return r.outputInfo(); })
      .property("classNames", &PhModelResource::getClassNames,
                &PhModelResource::setClassNames)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "A detector's class names, by index: one a line or "
            "comma-separated, or a labels file pasted in (JSON list, "
            "id2label, COCO categories, YOLO data.yaml names). Empty: those "
            "in a file beside the model (classes.txt, <model>.names), or in "
            "its metadata, or COCO's 80")
      .readonly_property("classes",
                         [](const PhModelResource &r) {
                           return r.classesInfo();
                         })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The class names a detector on this model uses, and where they "
            "come from");
}
