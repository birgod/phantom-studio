#include "resource/graph/PhCompiledGraphResource.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhProviderServer.hpp"
#include "core/PhRef.hpp"
#include "network/PhWebhookSignature.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPluginManifest.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceServer.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <algorithm>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

namespace fs = std::filesystem;

namespace {

constexpr int64_t kRecordVersion = 1;
constexpr const char *kRecordFile = "shader.json";

// The platform's form of a shader, which PhGpuShader reads a ".spv" path as.
constexpr const char *kShaderExtension =
#if defined(PH_PLATFORM_WINDOWS)
    ".frag.dxil";
#elif defined(PH_PLATFORM_MACOS)
    ".frag.msl";
#else
    ".frag.spv";
#endif

// Where the shaders of one graph are, as a path that resolves later and as the
// folder now: a virtual path is resolved on the thread that may move it.
struct Place {
  std::string name;
  fs::path folder;
};

Place placeFor(const std::string &id) {
  // Without a project there is no folder of its to write into.
  const std::string root =
      PhFilePath::isProjectRootChosen() ? "project://.phantom" : "cache://";
  Place place;
  place.name = std::format("{}/shaders/{}/{}", root,
                           PhPluginManifest::platformTag(), id);
  place.folder = PhFilePath::resolve(place.name);
  return place;
}

// Which graph it is: the same across runs and machines, unlike std::hash, and
// the same for the graph being edited as for what its file reads back as (a 1.0
// there may be a 1).
std::string digestOf(const PhArchive &model) {
  const PhArchive read = PhArchive::parse(model.dump(PhArchive::Format::YAML),
                                          PhArchive::Format::YAML);
  return phHexEncode(phSha256(read.dump(PhArchive::Format::JSON)));
}

constexpr std::pair<PhShaderGraphProgram::Shading, const char *> kShadings[] = {
    {PhShaderGraphProgram::Shading::Unlit, "unlit"},
    {PhShaderGraphProgram::Shading::Pbr, "pbr"},
    {PhShaderGraphProgram::Shading::Layer, "layer"}};

std::string nameOf(PhShaderGraphProgram::Shading shading) {
  for (const auto &[each, name] : kShadings)
    if (each == shading)
      return name;
  return {};
}

PhShaderGraphProgram::Shading shadingFrom(const std::string &name) {
  for (const auto &[shading, each] : kShadings)
    if (each == name)
      return shading;
  return PhShaderGraphProgram::Shading::Pbr;
}

PhArchive toArchive(const std::vector<PhShaderGraphParameter> &parameters) {
  PhArchive list = PhArchive::array();
  for (const auto &parameter : parameters)
    list.push(
        PhArchive::object({{"name", parameter.name},
                           {"type", parameter.type},
                           {"description", parameter.description},
                           {"value", PhArchive::arrayOf(parameter.value)}}));
  return list;
}

std::vector<PhShaderGraphParameter> parametersFrom(const PhArchive &list) {
  std::vector<PhShaderGraphParameter> parameters;
  if (!list.isArray())
    return parameters;
  for (const PhArchive &entry : list.elements()) {
    PhShaderGraphParameter parameter;
    parameter.name = entry.value("name", "");
    parameter.type = entry.value("type", "");
    parameter.description = entry.value("description", "");
    const PhArchive &value = entry["value"];
    for (size_t i = 0; i < parameter.value.size(); ++i)
      parameter.value[i] = static_cast<float>(value[i].asDouble());
    parameters.push_back(std::move(parameter));
  }
  return parameters;
}

// What was compiled, kept beside it: all that drawing with it takes, so that a
// program without the compiler can.
struct Record {
  std::string model;    // of which graph (digestOf)
  std::string compiler; // by which compiler (PhShaderGraphCompiler::version)
  std::string key;
  std::string previousKey;
  PhShaderGraphProgram program;

  PhArchive toArchive() const {
    return PhArchive::object({{"version", kRecordVersion},
                              {"model", model},
                              {"compiler", compiler},
                              {"key", key},
                              {"previousKey", previousKey},
                              {"shading", nameOf(program.shading)},
                              {"usesTime", program.usesTime},
                              {"usesPicture", program.usesPicture},
                              {"values", ::toArchive(program.values)},
                              {"textures", ::toArchive(program.textures)}});
  }
};

std::optional<Record> readRecord(const Place &place) {
  const std::string path = PhFilePath::toUtf8(place.folder / kRecordFile);
  if (!PhFile::exists(path))
    return std::nullopt;
  const std::optional<PhArchive> read =
      PhArchiveFile::read(path, PhArchive::Format::JSON);
  if (!read || read->value("version", int64_t(0)) != kRecordVersion)
    return std::nullopt;
  const PhArchive &file = *read;
  Record record;
  record.model = file.value("model", "");
  record.compiler = file.value("compiler", "");
  record.key = file.value("key", "");
  record.previousKey = file.value("previousKey", "");
  record.program.shader = place.name + "/" + record.key;
  record.program.shading = shadingFrom(file.value("shading", ""));
  record.program.usesTime = file.value("usesTime", false);
  record.program.usesPicture = file.value("usesPicture", false);
  record.program.values = parametersFrom(file["values"]);
  record.program.textures = parametersFrom(file["textures"]);
  std::error_code error;
  if (record.key.empty() ||
      !fs::exists(place.folder / (record.key + kShaderExtension), error))
    return std::nullopt;
  return record;
}

// The one before stays: undo asks for it next.
void removeOldShaders(const Place &place, const Record &record) {
  std::error_code error;
  for (const auto &entry : fs::directory_iterator(place.folder, error)) {
    const std::string file = PhFilePath::toUtf8(entry.path().filename());
    if (file.ends_with(kShaderExtension) &&
        file != record.key + kShaderExtension &&
        file != record.previousKey + kShaderExtension)
      fs::remove(entry.path(), error);
  }
}

} // namespace

// Shared with the build under way, which may outlive the resource.
struct PhCompiledGraphResource::Impl {
  Drawing drawing;

  mutable std::mutex mutex;
  mutable std::condition_variable built;
  // What to build, replaced by every edit: a build that finds another one when
  // it is done goes on with that, so edits that come faster than they compile
  // are skipped rather than queued.
  PhArchive model;
  std::string family;
  Place place;
  bool wanted = false;
  bool running = false;
  // loadSource on one that is not loaded yet.
  bool opening = false;

  std::shared_ptr<const PhShaderGraphProgram> program;
  std::vector<PhShaderGraphIssue> issues;
  PhDiagnostic status = PhDiagnostic::info("No graph yet");

  bool drawsWith(const std::string &shader) const {
    std::lock_guard lock(mutex);
    return program && program->shader == shader;
  }

  struct Outcome {
    // Null: what there was stays.
    std::shared_ptr<const PhShaderGraphProgram> program;
    std::vector<PhShaderGraphIssue> issues;
    PhDiagnostic status;
  };

  static Outcome make(const PhArchive &model, const std::string &family,
                      const Place &place);
  static Outcome compile(const PhShaderGraphCompiler &compiler,
                         const PhArchive &model, const std::string &family,
                         const Place &place, const std::string &digest,
                         const std::optional<Record> &kept);
};

PhCompiledGraphResource::Impl::Outcome PhCompiledGraphResource::Impl::make(
    const PhArchive &model, const std::string &family, const Place &place) {
  const std::string digest = digestOf(model);
  const std::optional<Record> kept = readRecord(place);
  const auto use = [&](PhDiagnostic status) {
    return Outcome{
        .program = std::make_shared<const PhShaderGraphProgram>(kept->program),
        .issues = {},
        .status = std::move(status)};
  };
  auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>();
  const auto compiler = providers
                            ? providers->lease<PhShaderGraphCompiler>()
                            : PhProviderServer::Lease<PhShaderGraphCompiler>();
  const bool current = kept && kept->model == digest;
  if (current && (!compiler || kept->compiler == compiler->version()))
    return use(PhDiagnostic::ok("Compiled"));
  if (compiler)
    return compile(*compiler, model, family, place, digest, kept);
  if (kept)
    return use(PhDiagnostic::warning(
        "Draws an earlier version of the graph: compiling it needs the Shader "
        "Graph plugin"));
  return {.program = nullptr,
          .issues = {},
          .status = PhDiagnostic::error(
              "Not compiled: that needs the Shader Graph plugin")};
}

PhCompiledGraphResource::Impl::Outcome PhCompiledGraphResource::Impl::compile(
    const PhShaderGraphCompiler &compiler, const PhArchive &model,
    const std::string &family, const Place &place, const std::string &digest,
    const std::optional<Record> &kept) {
  const auto fail = [](std::vector<PhShaderGraphIssue> issues) {
    std::string first = issues.front().message;
    return Outcome{.program = nullptr,
                   .issues = std::move(issues),
                   .status = PhDiagnostic::error(std::move(first))};
  };
  PhShaderGraphCompiler::Source source = compiler.generate(model, family);
  if (!source.issues.empty())
    return fail(std::move(source.issues));

  std::error_code error;
  fs::create_directories(place.folder, error);
  const fs::path target = place.folder / (source.key + kShaderExtension);
  if (!fs::exists(target, error)) {
    // Under another name until it is whole: a program killed while compiling
    // would otherwise find half a shader under the right one.
    const fs::path partial = place.folder / (source.key + ".partial");
    if (auto issues = compiler.compile(source, PhFilePath::toUtf8(partial));
        !issues.empty()) {
      fs::remove(partial, error);
      return fail(std::move(issues));
    }
    fs::rename(partial, target, error);
    if (error)
      return fail(
          {{"", std::format("Could not write {}: {}",
                            PhFilePath::toUtf8(target), error.message())}});
  }

  Record record;
  record.model = digest;
  record.compiler = compiler.version();
  record.key = source.key;
  if (kept)
    record.previousKey =
        kept->key == record.key ? kept->previousKey : kept->key;
  record.program = std::move(source.program);
  record.program.shader = place.name + "/" + record.key;
  if (!PhArchiveFile::write(PhFilePath::toUtf8(place.folder / kRecordFile),
                            record.toArchive(), PhArchive::Format::JSON))
    PH_LOG_WARN("Could not write {}: the shader is compiled again next time",
                PhFilePath::toUtf8(place.folder / kRecordFile));
  removeOldShaders(place, record);
  return {.program = std::make_shared<const PhShaderGraphProgram>(
              std::move(record.program)),
          .issues = {},
          .status = PhDiagnostic::ok("Compiled")};
}

PhCompiledGraphResource::PhCompiledGraphResource(const Drawing &drawing)
    : _impl(std::make_shared<Impl>()) {
  _impl->drawing = drawing;
}

PhCompiledGraphResource::~PhCompiledGraphResource() = default;

std::shared_ptr<const PhShaderGraphProgram>
PhCompiledGraphResource::program() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->program;
}

std::vector<PhShaderGraphIssue> PhCompiledGraphResource::issues() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->issues;
}

PhDiagnostic PhCompiledGraphResource::status() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

bool PhCompiledGraphResource::waitBuilt(
    std::chrono::milliseconds timeout) const {
  std::unique_lock lock(_impl->mutex);
  return _impl->built.wait_for(lock, timeout,
                               [this] { return !_impl->running; });
}

bool PhCompiledGraphResource::loadSource(const std::string &path) {
  // An asset gets its id after its source, and its shaders are kept by that id:
  // built here, they would go where nothing finds them again. The load that
  // follows reads the file once more, and builds.
  _impl->opening = !isLoaded();
  const bool loaded = PhGraphModelResource::loadSource(path);
  _impl->opening = false;
  return loaded;
}

void PhCompiledGraphResource::modelChanged() {
  if (!_impl->opening)
    build();
}

void PhCompiledGraphResource::build() {
  PhArchive asked = model();
  if (!asked.isObject())
    return;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->model = std::move(asked);
    _impl->family = graphFamily();
    _impl->place = placeFor(id());
    _impl->wanted = true;
    if (_impl->running)
      return;
    _impl->running = true;
  }

  auto work = [impl = _impl, self = PhRef<PhObject>(this)] {
    std::vector<std::string> replaced;
    for (;;) {
      PhArchive model;
      std::string family;
      Place place;
      {
        std::lock_guard lock(impl->mutex);
        if (!impl->wanted)
          break;
        impl->wanted = false;
        model = impl->model;
        family = impl->family;
        place = impl->place;
      }
      Impl::Outcome outcome;
      try {
        outcome = Impl::make(model, family, place);
        // Ready before anything can draw with it: the one before does until
        // then.
        if (outcome.program && impl->drawing.prepare &&
            !impl->drawsWith(outcome.program->shader))
          impl->drawing.prepare(*outcome.program);
      } catch (const std::exception &e) {
        outcome = {.program = nullptr,
                   .issues = {{"", e.what()}},
                   .status = PhDiagnostic::error(e.what())};
      }
      std::lock_guard lock(impl->mutex);
      if (outcome.program) {
        if (impl->program && impl->program->shader != outcome.program->shader)
          replaced.push_back(impl->program->shader);
        impl->program = std::move(outcome.program);
      }
      impl->issues = std::move(outcome.issues);
      impl->status = std::move(outcome.status);
    }
    // Its users hear of it on the engine's thread, as of any edit.
    PhEngine::instance().post([impl, self, replaced = std::move(replaced)] {
      // An edit undone may have brought one of them back.
      if (impl->drawing.drop)
        for (const std::string &shader : replaced)
          if (!impl->drawsWith(shader))
            impl->drawing.drop(shader);
      if (auto *graph = dynamic_cast<PhCompiledGraphResource *>(self.get())) {
        graph->incrementVersion();
        graph->notifyPropertyChanged("parameters");
        graph->notifyPropertyChanged("status");
      }
    });
    // Another edit may have come since the loop looked: it saw a build running
    // and left it to this one.
    bool again = false;
    {
      std::lock_guard lock(impl->mutex);
      again = impl->wanted;
      impl->running = again;
    }
    if (!again)
      impl->built.notify_all();
    return again;
  };
  auto run = [work = std::move(work)] {
    while (work())
      ;
  };
  if (auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>())
    resources->runInBackground(std::move(run));
  else
    run();
}

PhVariant PhCompiledGraphResource::parameters() const {
  using Members = std::map<std::string, PhVariant>;
  auto list = std::make_shared<std::vector<PhVariant>>();
  const auto drawn = program();
  if (!drawn)
    return PhVariant(std::move(list));
  for (const auto &parameter : drawn->values) {
    auto entry = std::make_shared<Members>();
    (*entry)["name"] = parameter.name;
    (*entry)["type"] = parameter.type;
    (*entry)["description"] = parameter.description;
    if (parameter.type == "float") {
      (*entry)["default"] = static_cast<double>(parameter.value[0]);
    } else {
      const size_t width = parameter.type == "float2"   ? 2
                           : parameter.type == "float3" ? 3
                                                        : 4;
      auto numbers = std::make_shared<std::vector<PhVariant>>();
      for (size_t i = 0; i < width; ++i)
        numbers->emplace_back(static_cast<double>(parameter.value[i]));
      (*entry)["default"] = PhVariant(std::move(numbers));
    }
    list->emplace_back(std::move(entry));
  }
  return PhVariant(std::move(list));
}

PH_REGISTRATION {
  PhType<PhCompiledGraphResource>("CompiledGraphResource")
      .module("Resource")
      .base<PhGraphModelResource>()
      .typeMeta(PhMeta::Description,
                "A graph asset that is made into a shader, compiled as it is "
                "edited.")
      .method("build", &PhCompiledGraphResource::build)
      .meta(PhMeta::Description,
            "Compile it again if the shader there is is not of the graph as "
            "it is.")
      .readOnlyProperty("parameters", &PhCompiledGraphResource::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The values its users can set: a list of {name, type, "
            "description, default}.")
      .readOnlyProperty("status", &PhCompiledGraphResource::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether the graph compiles; what drew before goes on until it "
            "does.");
}
