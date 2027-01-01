#include "resource/graph/PhCompiledGraphResource.hpp"

#include "PhEngine.hpp"
#include "core/PhActivity.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhProviderServer.hpp"
#include "core/PhRef.hpp"
#include "graph/PhShaderPlace.hpp"
#include "graph/run/PhGraphLibrary.hpp"
#include "graph/run/PhGraphParts.hpp"
#include "graph/run/PhGraphRunServer.hpp"
#include "network/PhWebhookSignature.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceServer.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <future>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>

namespace fs = std::filesystem;

namespace {

constexpr int64_t kRecordVersion = 11;
constexpr const char *kRecordFile = "shader.json";

using Place = PhShaderPlace;
using Stage = PhShaderGraphCompiler::Stage;
using Shading = PhShaderGraphProgram::Shading;

// One of the shaders made of one text, or the only one: the end of its name,
// the line it begins with, and what it is.
struct Form {
  std::string end;
  std::string line;
  Stage stage = Stage::Fragment;
};

// Of an offset (PhShaderGraphOffset::shader).
std::vector<Form> offsetForms() {
  return {{"_instanced", "#define PH_INSTANCED 1\n", Stage::Vertex},
          {"_placed", "#define PH_PLACED 1\n", Stage::Vertex}};
}

// Of any other shader of such a graph.
std::vector<Form> formsOf(Shading shading) {
  std::vector<Form> forms;
  const auto add = [&forms](const PhShaderGraphProgram::Form &form,
                            Stage stage) {
    forms.push_back(
        {form.name,
         *form.define ? std::format("#define {} 1\n", form.define) : "",
         stage});
  };
  if (shading == Shading::Particles) {
    for (const auto &form : PhShaderGraphProgram::ParticleForms)
      add(form, Stage::Compute);
  } else if (shading == Shading::Solid) {
    for (const auto &form : PhShaderGraphProgram::SolidForms)
      add(form, Stage::Fragment);
    add(PhShaderGraphProgram::SolidField, Stage::Compute);
  } else {
    forms.push_back({"", ""});
  }
  return forms;
}

// The files that shaders of these keys come to.
struct Compiled {
  std::string key;
  Stage stage;
};
std::vector<Compiled> compiledOf(Shading shading,
                                 const std::vector<std::string> &keys,
                                 const std::string &offsetKey,
                                 const std::string &cutoutKey) {
  std::vector<Compiled> files;
  for (const std::string &key : keys)
    for (const Form &form : formsOf(shading))
      files.push_back({key + form.end, form.stage});
  if (!offsetKey.empty())
    for (const Form &form : offsetForms())
      files.push_back({offsetKey + form.end, Stage::Vertex});
  if (!cutoutKey.empty())
    files.push_back({cutoutKey, Stage::Fragment});
  return files;
}

// Which graph it is: the same across runs and machines, unlike std::hash, and
// the same for the graph being edited as for what its file reads back as (a 1.0
// there may be a 1).
std::string digestOf(const PhArchive &model) {
  const PhArchive read = PhArchive::parse(model.dump(PhArchive::Format::YAML),
                                          PhArchive::Format::YAML);
  return phHexEncode(phSha256(read.dump(PhArchive::Format::JSON)));
}

constexpr std::pair<Shading, const char *> kShadings[] = {
    {Shading::Unlit, "unlit"},         {Shading::Pbr, "pbr"},
    {Shading::Custom, "custom"},       {Shading::Layer, "layer"},
    {Shading::Particles, "particles"}, {Shading::Solid, "solid"}};

std::string nameOf(Shading shading) {
  for (const auto &[each, name] : kShadings)
    if (each == shading)
      return name;
  return {};
}

Shading shadingFrom(const std::string &name) {
  for (const auto &[shading, each] : kShadings)
    if (each == name)
      return shading;
  return Shading::Pbr;
}

PhArchive toArchive(const std::vector<PhShaderGraphParameter> &parameters) {
  PhArchive list = PhArchive::array();
  for (const auto &parameter : parameters) {
    PhArchive choices = PhArchive::array();
    for (const auto &choice : parameter.choices)
      choices.push(
          PhArchive::object({{"name", choice.name}, {"value", choice.value}}));
    list.push(PhArchive::object({{"name", parameter.name},
                                 {"type", parameter.type},
                                 {"description", parameter.description},
                                 {"value", PhArchive::arrayOf(parameter.value)},
                                 {"min", parameter.min},
                                 {"max", parameter.max},
                                 {"choices", choices}}));
  }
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
    parameter.min = static_cast<float>(entry.value("min", 0.0));
    parameter.max = static_cast<float>(entry.value("max", 0.0));
    if (const PhArchive &choices = entry["choices"]; choices.isArray())
      for (const PhArchive &choice : choices.elements())
        parameter.choices.push_back(
            {choice.value("name", ""),
             static_cast<float>(choice.value("value", 0.0))});
    parameters.push_back(std::move(parameter));
  }
  return parameters;
}

PhArchive toArchive(const PhShaderGraphReads &reads) {
  return PhArchive::object({{"picture", reads.picture},
                            {"textures", PhArchive::arrayOf(reads.textures)},
                            {"passes", PhArchive::arrayOf(reads.passes)},
                            {"previous", PhArchive::arrayOf(reads.previous)},
                            {"histories", PhArchive::arrayOf(reads.histories)},
                            {"depth", reads.depth},
                            {"color", reads.color},
                            {"given", reads.given}});
}

std::vector<size_t> indexesFrom(const PhArchive &list) {
  std::vector<size_t> indexes;
  if (list.isArray())
    for (const PhArchive &index : list.elements())
      indexes.push_back(static_cast<size_t>(index.asInt()));
  return indexes;
}

PhShaderGraphReads readsFrom(const PhArchive &file) {
  return {.picture = file.value("picture", false),
          .textures = indexesFrom(file["textures"]),
          .passes = indexesFrom(file["passes"]),
          .previous = indexesFrom(file["previous"]),
          .histories = indexesFrom(file["histories"]),
          .depth = file.value("depth", false),
          .color = file.value("color", false),
          .given = file.value("given", false)};
}

// What was compiled, kept beside it: all that drawing with it takes, so that a
// program without the compiler can.
struct Record {
  std::string model;    // of which graph (digestOf)
  std::string compiler; // by which compiler (PhShaderGraphCompiler::version)
  // Of the program's shaders: the passes', then its own.
  std::vector<std::string> keys;
  std::vector<std::string> previousKeys;
  // Of its offset and its cutout; empty when there is none.
  std::string offsetKey;
  std::string previousOffsetKey;
  std::string cutoutKey;
  std::string previousCutoutKey;
  PhShaderGraphProgram program;

  void nameShaders(const Place &place) {
    for (size_t i = 0; i < program.passes.size(); ++i)
      program.passes[i].shader = place.name + "/" + keys[i];
    program.shader = place.name + "/" + keys.back();
    program.offset.shader =
        offsetKey.empty() ? std::string() : place.name + "/" + offsetKey;
    program.cutout.shader =
        cutoutKey.empty() ? std::string() : place.name + "/" + cutoutKey;
  }

  PhArchive toArchive() const {
    PhArchive passes = PhArchive::array();
    for (const PhShaderGraphPass &pass : program.passes)
      passes.push(PhArchive::object({{"reads", ::toArchive(pass.reads)},
                                     {"divisor", pass.divisor},
                                     {"width", pass.width},
                                     {"height", pass.height},
                                     {"data", pass.data},
                                     {"mipmaps", pass.mipmaps},
                                     {"kept", pass.kept}}));
    PhArchive histories = PhArchive::array();
    for (const PhShaderGraphHistory &history : program.histories)
      histories.push(
          PhArchive::object({{"pass", static_cast<int64_t>(history.pass)},
                             {"divisor", history.divisor},
                             {"seconds", history.seconds},
                             {"frames", history.frames}}));
    return PhArchive::object(
        {{"version", kRecordVersion},
         {"model", model},
         {"compiler", compiler},
         {"keys", PhArchive::arrayOf(keys)},
         {"previousKeys", PhArchive::arrayOf(previousKeys)},
         {"offsetKey", offsetKey},
         {"previousOffsetKey", previousOffsetKey},
         {"cutoutKey", cutoutKey},
         {"previousCutoutKey", previousCutoutKey},
         {"shading", nameOf(program.shading)},
         {"usesTime", program.usesTime},
         {"usesPicture", program.usesPicture},
         {"tellsFrame", program.tellsFrame},
         {"tellsView", program.tellsView},
         {"tellsObject", program.tellsObject},
         {"tellsSecondUv", program.tellsSecondUv},
         {"transmits", program.transmits},
         {"scatters", program.scatters},
         {"values", ::toArchive(program.values)},
         {"textures", ::toArchive(program.textures)},
         {"reads", ::toArchive(program.reads)},
         {"passes", passes},
         {"histories", histories},
         {"offset",
          PhArchive::object(
              {{"textures", static_cast<int64_t>(program.offset.textures)},
               {"usesTime", program.offset.usesTime},
               {"reach", program.offset.reach}})},
         {"cutout",
          PhArchive::object(
              {{"textures", static_cast<int64_t>(program.cutout.textures)},
               {"usesTime", program.cutout.usesTime}})}});
  }
};

std::vector<std::string> namesFrom(const PhArchive &list) {
  std::vector<std::string> names;
  if (list.isArray())
    for (const PhArchive &name : list.elements())
      names.push_back(name.asString());
  return names;
}

// Whether what its shaders read is there, and drawn before them or kept from
// the frame before: a file may say anything.
bool isSound(const PhShaderGraphProgram &program) {
  const bool surface = PhShaderGraphProgram::isSurface(program.shading);
  const auto sound = [&](const PhShaderGraphReads &reads, size_t before) {
    return std::ranges::all_of(
               reads.textures,
               [&](size_t index) { return index < program.textures.size(); }) &&
           std::ranges::all_of(reads.passes,
                               [&](size_t index) { return index < before; }) &&
           std::ranges::all_of(reads.previous,
                               [&](size_t index) {
                                 return index < program.passes.size() &&
                                        program.passes[index].kept;
                               }) &&
           (reads.behind() == 0 || (surface && program.tellsView)) &&
           reads.histories.size() <= PhShaderGraphProgram::MaxHistoriesRead &&
           std::ranges::all_of(reads.histories, [&](size_t index) {
             return index < program.histories.size();
           });
  };
  if (program.histories.size() > PhShaderGraphProgram::MaxHistories ||
      program.offset.textures > program.textures.size() ||
      program.cutout.textures > program.textures.size() ||
      ((program.transmits || program.scatters) &&
       (program.shading != Shading::Pbr || !program.tellsView)) ||
      !std::isfinite(program.offset.reach))
    return false;
  for (const PhShaderGraphHistory &history : program.histories)
    if (history.pass >= program.passes.size() ||
        !program.passes[history.pass].kept || history.divisor < 1 ||
        !std::isfinite(history.seconds) || history.seconds <= 0.0f ||
        history.frames < 1 || history.frames > PhShaderGraphHistory::MaxFrames)
      return false;
  for (size_t i = 0; i < program.passes.size(); ++i)
    if (!sound(program.passes[i].reads, i))
      return false;
  return sound(program.reads, program.passes.size());
}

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
  record.keys = namesFrom(file["keys"]);
  record.previousKeys = namesFrom(file["previousKeys"]);
  record.offsetKey = file.value("offsetKey", "");
  record.previousOffsetKey = file.value("previousOffsetKey", "");
  record.cutoutKey = file.value("cutoutKey", "");
  record.previousCutoutKey = file.value("previousCutoutKey", "");
  record.program.shading = shadingFrom(file.value("shading", ""));
  record.program.usesTime = file.value("usesTime", false);
  record.program.usesPicture = file.value("usesPicture", false);
  record.program.tellsFrame = file.value("tellsFrame", false);
  record.program.tellsView = file.value("tellsView", false);
  record.program.tellsObject = file.value("tellsObject", false);
  record.program.tellsSecondUv = file.value("tellsSecondUv", false);
  record.program.transmits = file.value("transmits", false);
  record.program.scatters = file.value("scatters", false);
  record.program.values = parametersFrom(file["values"]);
  record.program.textures = parametersFrom(file["textures"]);
  record.program.reads = readsFrom(file["reads"]);
  if (const PhArchive &passes = file["passes"]; passes.isArray())
    for (const PhArchive &entry : passes.elements())
      record.program.passes.push_back(
          {.reads = readsFrom(entry["reads"]),
           .divisor = static_cast<int>(entry.value("divisor", int64_t(1))),
           .width = entry.value("width", ""),
           .height = entry.value("height", ""),
           .data = entry.value("data", false),
           .mipmaps = entry.value("mipmaps", false),
           .kept = entry.value("kept", false)});
  if (const PhArchive &histories = file["histories"]; histories.isArray())
    for (const PhArchive &entry : histories.elements())
      record.program.histories.push_back(
          {.pass = static_cast<size_t>(entry.value("pass", int64_t(0))),
           .divisor = static_cast<int>(entry.value("divisor", int64_t(1))),
           .seconds = static_cast<float>(entry.value("seconds", 0.0)),
           .frames = static_cast<int>(entry.value("frames", int64_t(0)))});
  const PhArchive &offset = file["offset"];
  record.program.offset.textures =
      static_cast<size_t>(offset.value("textures", int64_t(0)));
  record.program.offset.usesTime = offset.value("usesTime", false);
  record.program.offset.reach = static_cast<float>(offset.value("reach", 0.0));
  const PhArchive &cutout = file["cutout"];
  record.program.cutout.textures =
      static_cast<size_t>(cutout.value("textures", int64_t(0)));
  record.program.cutout.usesTime = cutout.value("usesTime", false);
  if (!isSound(record.program) ||
      record.keys.size() != record.program.passes.size() + 1)
    return std::nullopt;
  record.nameShaders(place);
  for (const Compiled &shader : compiledOf(record.program.shading, record.keys,
                                           record.offsetKey, record.cutoutKey))
    if (!PhFile::exists(
            PhFilePath::toUtf8(place.file(shader.key, shader.stage))))
      return std::nullopt;
  return record;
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
  std::shared_ptr<const PhInlinedGraph> whole;
  std::string family;
  Place place;
  std::string name; // to be told by, while it compiles
  bool wanted = false;
  bool running = false;
  // loadSource on one that is not loaded yet.
  bool opening = false;

  // The graphs it has as parts, and what they were as it was built last
  // (PhGraphLibrary::stampOf).
  std::vector<std::string> parts;
  uint64_t stamp = 0;
  PhSignal<PhGraphsChangedEvent>::ConnectionId partsChanged = 0;
  // Of those: the mutex is held.
  uint64_t stampOfParts(PhGraphLibrary &library) const {
    uint64_t newest = 0;
    for (const std::string &part : parts)
      newest = std::max(newest, library.stampOf(part));
    return newest;
  }

  std::shared_ptr<const PhShaderGraphProgram> program;
  std::vector<PhShaderGraphIssue> issues;
  PhDiagnostic status = PhDiagnostic::info("No graph yet");

  bool drawsWith(const std::string &shader) const {
    std::lock_guard lock(mutex);
    if (!program)
      return false;
    const auto shaders = program->shaders();
    return std::ranges::find(shaders, shader) != shaders.end();
  }
  bool drawsWithAllOf(const PhShaderGraphProgram &other) const {
    std::lock_guard lock(mutex);
    return program && program->shaders() == other.shaders();
  }

  struct Outcome {
    // Null: what there was stays, unless there is to be none.
    std::shared_ptr<const PhShaderGraphProgram> program;
    std::vector<PhShaderGraphIssue> issues;
    PhDiagnostic status;
    bool isNone = false;
  };

  static Outcome make(const PhArchive &model, const std::string &family,
                      const Place &place, const std::string &name);
  static Outcome compile(const PhShaderGraphCompiler &compiler,
                         const PhArchive &model, const std::string &family,
                         const Place &place, const std::string &digest,
                         const std::optional<Record> &kept);
};

PhCompiledGraphResource::Impl::Outcome PhCompiledGraphResource::Impl::make(
    const PhArchive &model, const std::string &family, const Place &place,
    const std::string &name) {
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
  if (compiler) {
    const PhActivity activity(name.empty() ? std::string("Compiling a shader")
                                           : "Compiling " + name);
    return compile(*compiler, model, family, place, digest, kept);
  }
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
  const Shading shading = source.program.shading;
  std::vector<PhShaderGraphCompiler::PassSource> texts =
      std::move(source.passes);
  texts.push_back({std::move(source.code), std::move(source.key)});
  struct Job {
    PhShaderGraphCompiler::PassSource source;
    Stage stage;
  };
  std::vector<Job> shaders;
  std::vector<std::string> keys;
  for (const auto &text : texts) {
    // Passes may be the same but for what they read, as the steps of a fluid
    // are: one shader does for them all.
    const bool known = std::ranges::find(keys, text.key) != keys.end();
    keys.push_back(text.key);
    if (known)
      continue;
    for (const Form &form : formsOf(shading))
      shaders.push_back(
          {{form.line + text.code, text.key + form.end}, form.stage});
  }
  if (!source.offset.code.empty())
    for (const Form &form : offsetForms())
      shaders.push_back(
          {{form.line + source.offset.code, source.offset.key + form.end},
           Stage::Vertex});
  if (!source.cutout.code.empty())
    shaders.push_back({source.cutout, Stage::Fragment});
  // A few at a time: each is a program of its own that mostly waits for one
  // core, and an edit is seen when the last is done.
  constexpr size_t kAtOnce = 4;
  for (size_t begin = 0; begin < shaders.size(); begin += kAtOnce) {
    std::vector<std::future<std::vector<PhShaderGraphIssue>>> running;
    for (size_t i = begin; i < std::min(begin + kAtOnce, shaders.size()); ++i)
      running.push_back(std::async(std::launch::async, [&, i] {
        return place.compile(compiler, shaders[i].source, shaders[i].stage);
      }));
    std::vector<PhShaderGraphIssue> issues;
    for (auto &shader : running)
      for (PhShaderGraphIssue &issue : shader.get())
        // A node may be written in several of them.
        if (std::ranges::find(issues, issue) == issues.end())
          issues.push_back(std::move(issue));
    if (!issues.empty())
      return fail(std::move(issues));
  }

  Record record;
  record.model = digest;
  record.compiler = compiler.version();
  record.keys = std::move(keys);
  record.offsetKey = std::move(source.offset.key);
  record.cutoutKey = std::move(source.cutout.key);
  if (kept) {
    // An offset and an opacity are part of the shader's own text, so they
    // change together.
    const bool same = kept->keys == record.keys;
    record.previousKeys = same ? kept->previousKeys : kept->keys;
    record.previousOffsetKey = same ? kept->previousOffsetKey : kept->offsetKey;
    record.previousCutoutKey = same ? kept->previousCutoutKey : kept->cutoutKey;
  }
  record.program = std::move(source.program);
  record.nameShaders(place);
  // Many share one folder, and each is quickly written again.
  if (model.find(PhShaderGraphCompiler::Preview))
    return {.program = std::make_shared<const PhShaderGraphProgram>(
                std::move(record.program)),
            .issues = {},
            .status = PhDiagnostic::ok("Compiled")};
  if (!PhArchiveFile::write(PhFilePath::toUtf8(place.folder / kRecordFile),
                            record.toArchive(), PhArchive::Format::JSON))
    PH_LOG_WARN("Could not write {}: the shader is compiled again next time",
                PhFilePath::toUtf8(place.folder / kRecordFile));
  // The one before stays: undo asks for it next.
  std::vector<Compiled> staying =
      compiledOf(shading, record.keys, record.offsetKey, record.cutoutKey);
  std::ranges::move(compiledOf(shading, record.previousKeys,
                               record.previousOffsetKey,
                               record.previousCutoutKey),
                    std::back_inserter(staying));
  for (const Stage stage : {Stage::Vertex, Stage::Fragment, Stage::Compute}) {
    std::vector<std::string> names;
    for (const Compiled &shader : staying)
      if (shader.stage == stage)
        names.push_back(shader.key);
    place.removeOthers(names, stage);
  }
  return {.program = std::make_shared<const PhShaderGraphProgram>(
              std::move(record.program)),
          .issues = {},
          .status = PhDiagnostic::ok("Compiled")};
}

PhCompiledGraphResource::PhCompiledGraphResource(const Drawing &drawing)
    : _impl(std::make_shared<Impl>()) {
  _impl->drawing = drawing;
}

PhCompiledGraphResource::~PhCompiledGraphResource() {
  if (!_impl->partsChanged)
    return;
  if (auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>())
    runs->graphsChanged().disconnect(_impl->partsChanged);
}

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

std::shared_ptr<const PhInlinedGraph> PhCompiledGraphResource::whole() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->whole;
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
  PhInlinedGraph whole;
  auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>();
  if (runs)
    whole = phInlineParts(std::move(asked), runs->library());
  else
    whole.model = std::move(asked);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->parts = whole.parts;
    _impl->whole = std::make_shared<const PhInlinedGraph>(std::move(whole));
    if (!_impl->parts.empty()) {
      _impl->stamp = _impl->stampOfParts(runs->library());
      if (!_impl->partsChanged)
        _impl->partsChanged = runs->graphsChanged().connect(
            [self = PhRef<PhObject>(this)](const PhGraphsChangedEvent &) {
              if (auto *graph =
                      dynamic_cast<PhCompiledGraphResource *>(self.get()))
                graph->partsChanged();
            });
    }
    _impl->family = graphFamily();
    _impl->place = _impl->whole->model.find(PhShaderGraphCompiler::Preview)
                       ? PhShaderPlace::ofPreviews()
                       : PhShaderPlace::of(id());
    _impl->name = name();
    _impl->wanted = true;
    if (_impl->running)
      return;
    _impl->running = true;
  }

  auto work = [impl = _impl, self = PhRef<PhObject>(this)] {
    std::vector<std::string> replaced;
    for (;;) {
      std::shared_ptr<const PhInlinedGraph> whole;
      std::string family;
      Place place;
      std::string name;
      {
        std::lock_guard lock(impl->mutex);
        if (!impl->wanted)
          break;
        impl->wanted = false;
        whole = impl->whole;
        family = impl->family;
        place = impl->place;
        name = impl->name;
      }
      const PhArchive model = impl->drawing.asShader
                                  ? impl->drawing.asShader(whole->model)
                                  : whole->model;
      const auto &origins = whole->origins;
      Impl::Outcome outcome;
      try {
        if (impl->drawing.isShader && !impl->drawing.isShader(model))
          outcome = {.program = nullptr,
                     .issues = {},
                     .status = PhDiagnostic::ok("Nothing to compile"),
                     .isNone = true};
        else
          outcome = Impl::make(model, family, place, name);
        // Ready before anything can draw with it: the one before does until
        // then.
        if (outcome.program && impl->drawing.prepare &&
            !impl->drawsWithAllOf(*outcome.program))
          impl->drawing.prepare(*outcome.program);
      } catch (const std::exception &e) {
        outcome = {.program = nullptr,
                   .issues = {{"", e.what()}},
                   .status = PhDiagnostic::error(e.what())};
      }
      // The graph has the node that is the part, not what is in it.
      for (PhShaderGraphIssue &issue : outcome.issues)
        if (const auto from = origins.find(issue.node); from != origins.end())
          issue = {from->second.node,
                   from->second.where + ": " + issue.message};
      std::lock_guard lock(impl->mutex);
      if (outcome.program || outcome.isNone) {
        // Those it goes on drawing with are told apart once it does (below).
        if (impl->program)
          for (std::string &shader : impl->program->shaders())
            replaced.push_back(std::move(shader));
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
        // A scene that stands still is drawn with it, too.
        countRebuild();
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

void PhCompiledGraphResource::partsChanged() {
  auto &library =
      PhEngine::instance().getSubsystem<PhGraphRunServer>().library();
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->stampOfParts(library) == _impl->stamp)
      return;
  }
  build();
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
      if (parameter.min != parameter.max) {
        (*entry)["min"] = static_cast<double>(parameter.min);
        (*entry)["max"] = static_cast<double>(parameter.max);
      }
      if (!parameter.choices.empty()) {
        auto choices = std::make_shared<std::vector<PhVariant>>();
        for (const auto &choice : parameter.choices)
          choices->emplace_back(std::make_shared<Members>(
              Members{{"name", choice.name},
                      {"value", static_cast<double>(choice.value)}}));
        (*entry)["choices"] = PhVariant(std::move(choices));
      }
    } else if (parameter.type == "bool") {
      (*entry)["default"] = parameter.value[0] != 0.0f;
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
            "description, default}, and of a number that says so min, max and "
            "choices, a list of {name, value}.")
      .readOnlyProperty("status", &PhCompiledGraphResource::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether the graph compiles; what drew before goes on until it "
            "does.");
}
