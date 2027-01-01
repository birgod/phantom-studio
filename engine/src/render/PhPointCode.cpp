#include "render/PhPointCode.hpp"

#include "PhEngine.hpp"
#include "core/PhActivity.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "core/PhProviderServer.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "graph/PhShaderPlace.hpp"
#include "network/PhWebhookSignature.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "render/PhGpuPoints.hpp"
#include "render/PhPointGrid.hpp"
#include "resource/PhResourceServer.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int64_t kRecordVersion = 1;
constexpr const char *kRecordFile = "shader.json";
constexpr auto kStage = PhShaderGraphCompiler::Stage::Compute;
constexpr uint32_t kThreads = 64;

using Program = std::shared_ptr<const PhPointProgram>;

PhProviderServer::Lease<PhShaderGraphCompiler> compilerThereIs() {
  auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>();
  return providers ? providers->lease<PhShaderGraphCompiler>()
                   : PhProviderServer::Lease<PhShaderGraphCompiler>();
}

// ── What was compiled, kept beside it ────────────────────────────────────────

struct Record {
  std::string compiler; // by which compiler (PhShaderGraphCompiler::version)
  std::string key;
  PhPointProgram program;
};

std::optional<Record> readRecord(const PhShaderPlace &place) {
  const std::string path = PhFilePath::toUtf8(place.folder / kRecordFile);
  if (!PhFile::exists(path))
    return std::nullopt;
  const std::optional<PhArchive> file =
      PhArchiveFile::read(path, PhArchive::Format::JSON);
  if (!file || file->value("version", int64_t(0)) != kRecordVersion)
    return std::nullopt;
  Record record;
  record.compiler = file->value("compiler", "");
  record.key = file->value("key", "");
  record.program.goesOn = file->value("goesOn", false);
  record.program.usesPrevious = file->value("usesPrevious", false);
  record.program.usesNearby = file->value("usesNearby", false);
  if (const PhArchive &values = (*file)["values"]; values.isArray())
    for (const PhArchive &value : values.elements())
      record.program.values.push_back(
          {value.value("name", ""), value.value("type", "")});
  if (record.key.empty() ||
      record.program.values.size() > PhPointProgram::MaxValues ||
      !PhFile::exists(PhFilePath::toUtf8(place.file(record.key, kStage))))
    return std::nullopt;
  record.program.shader = place.name + "/" + record.key;
  return record;
}

bool writeRecord(const PhShaderPlace &place, const Record &record) {
  PhArchive values = PhArchive::array();
  for (const auto &value : record.program.values)
    values.push(
        PhArchive::object({{"name", value.name}, {"type", value.type}}));
  return PhArchiveFile::write(
      PhFilePath::toUtf8(place.folder / kRecordFile),
      PhArchive::object({{"version", kRecordVersion},
                         {"compiler", record.compiler},
                         {"key", record.key},
                         {"goesOn", record.program.goesOn},
                         {"usesPrevious", record.program.usesPrevious},
                         {"usesNearby", record.program.usesNearby},
                         {"values", values}}),
      PhArchive::Format::JSON);
}

// ── The pipelines ────────────────────────────────────────────────────────────

// By the shader's path, for the whole process. Never destroyed, as code may be
// let go of after everything else.
struct PipelineCache {
  std::mutex mutex;
  std::map<std::string, std::shared_ptr<PhGpuComputePipeline>> pipelines;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache *const cache = new PipelineCache;
  return *cache;
}

PhGpuDevice *gpuDevice() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server ? server->device() : nullptr;
}

std::shared_ptr<PhGpuComputePipeline>
pipelineOf(PhGpuDevice &device, const PhPointProgram &program) {
  PipelineCache &cache = pipelineCache();
  {
    std::lock_guard lock(cache.mutex);
    if (const auto found = cache.pipelines.find(program.shader);
        found != cache.pipelines.end())
      return found->second;
    auto &server = PhEngine::instance().getSubsystem<PhGpuServer>();
    if (cache.teardownServer != &server) {
      cache.teardownServer = &server;
      server.addDeviceTeardownHandler([] {
        PipelineCache &dropped = pipelineCache();
        std::lock_guard held(dropped.mutex);
        dropped.pipelines.clear();
        dropped.teardownServer = nullptr;
      });
    }
  }
  // Without the lock: a driver may take long over one, and a frame that has its
  // own is not to wait for it.
  std::shared_ptr<PhGpuComputePipeline> made = device.newComputePipeline();
  PhGpuComputePipeline::Desc desc;
  desc.path = program.shader + ".comp.spv";
  desc.readOnlyStorageBuffers =
      1 + (program.usesPrevious ? 1 : 0) + (program.usesNearby ? 2 : 0);
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  // One that would not is kept too, not to be tried every frame.
  if (!made->create(desc))
    made.reset();
  std::lock_guard lock(cache.mutex);
  return cache.pipelines.try_emplace(program.shader, std::move(made))
      .first->second;
}

void dropPipeline(const std::string &shader) {
  PipelineCache &cache = pipelineCache();
  std::shared_ptr<PhGpuComputePipeline> dropped;
  std::lock_guard lock(cache.mutex);
  if (const auto found = cache.pipelines.find(shader);
      found != cache.pipelines.end()) {
    dropped = std::move(found->second);
    cache.pipelines.erase(found);
  }
}

struct Uniform {
  uint32_t step[4] = {};
  uint32_t given[4] = {};
  float times[4] = {};
  uint32_t values[PhPointProgram::MaxValues][4] = {};
};
static_assert(sizeof(Uniform) == 48 + 16 * PhPointProgram::MaxValues);

} // namespace

// Shared with the build under way, which may outlive the code.
struct PhPointCode::Impl {
  std::string code;
  PhShaderPlace place;

  mutable std::mutex mutex;
  std::optional<Values> values;
  bool isRead = false; // by a compiler
  mutable std::condition_variable built;
  bool wanted = false;
  bool running = false;
  Program program;
  std::string compiler; // that made it
  PhDiagnostic status = PhDiagnostic::info("Not compiled yet");
  std::vector<std::function<void()>> told;

  ~Impl() {
    if (program)
      dropPipeline(program->shader);
  }

  // What it takes, as soon as there is something that can tell.
  void read();

  struct Outcome {
    Program program; // null: what there was stays
    std::string compiler;
    PhDiagnostic status;
  };
  Outcome make() const;
  void buildNow();
};

namespace {

// All there are, by where what is made of them goes. Never destroyed, as the
// pipelines.
struct Registry {
  std::mutex mutex;
  std::map<std::string, std::weak_ptr<PhPointCode>> codes;
};

Registry &registry() {
  static Registry *const kept = new Registry;
  return *kept;
}

} // namespace

PhPointCode::PhPointCode(std::shared_ptr<Impl> impl) : _impl(std::move(impl)) {}

PhPointCode::~PhPointCode() {
  Registry &all = registry();
  std::lock_guard lock(all.mutex);
  // Another of the same code may be there by now.
  const auto found = all.codes.find(PhFilePath::toUtf8(_impl->place.folder));
  if (found != all.codes.end() && found->second.expired())
    all.codes.erase(found);
}

std::shared_ptr<PhPointCode> PhPointCode::of(const std::string &code) {
  // As every file has it, whatever system it was written on.
  std::string text = code;
  std::erase(text, '\r');
  const PhShaderPlace place =
      PhShaderPlace::of("points-" + phHexEncode(phSha256(text)).substr(0, 32));
  const std::string where = PhFilePath::toUtf8(place.folder);
  Registry &all = registry();
  {
    std::lock_guard lock(all.mutex);
    if (const auto found = all.codes.find(where); found != all.codes.end())
      if (auto there = found->second.lock()) {
        there->_impl->read();
        return there;
      }
  }
  auto impl = std::make_shared<Impl>();
  impl->place = place;
  impl->code = std::move(text);
  impl->read();
  std::shared_ptr<PhPointCode> made(new PhPointCode(std::move(impl)));
  std::lock_guard lock(all.mutex);
  all.codes[where] = made;
  return made;
}

void PhPointCode::buildAll() {
  std::vector<std::shared_ptr<PhPointCode>> codes;
  {
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    for (const auto &[where, code] : all.codes)
      if (auto there = code.lock())
        codes.push_back(std::move(there));
  }
  for (const auto &code : codes) {
    // One nobody asked for yet is asked for when it is used.
    {
      std::lock_guard lock(code->_impl->mutex);
      if (code->_impl->told.empty())
        continue;
    }
    code->_impl->read();
    code->build();
  }
}

std::optional<PhPointCode::Values> PhPointCode::values() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->values;
}

std::shared_ptr<const PhPointProgram> PhPointCode::program() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->program;
}

PhDiagnostic PhPointCode::status() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

void PhPointCode::whenBuilt(std::function<void()> told) {
  std::lock_guard lock(_impl->mutex);
  _impl->told.push_back(std::move(told));
}

bool PhPointCode::waitBuilt(std::chrono::milliseconds timeout) const {
  std::unique_lock lock(_impl->mutex);
  return _impl->built.wait_for(lock, timeout,
                               [this] { return !_impl->running; });
}

void PhPointCode::discard() const {
  if (!compilerThereIs())
    return;
  // Only what is put there (writeRecord, PhShaderPlace): never a whole folder.
  std::error_code error;
  _impl->place.removeOthers({}, kStage);
  fs::remove(_impl->place.folder / kRecordFile, error);
  fs::remove(_impl->place.folder, error);
}

void PhPointCode::Impl::read() {
  std::lock_guard lock(mutex);
  if (isRead)
    return;
  if (const auto reader = compilerThereIs()) {
    isRead = true;
    auto source = reader->readPoints(code);
    if (source.error.empty())
      values = std::move(source.program.values);
    else
      status = PhDiagnostic::error(std::move(source.error));
  } else if (!values) {
    if (auto record = readRecord(place))
      values = std::move(record->program.values);
  }
}

PhPointCode::Impl::Outcome PhPointCode::Impl::make() const {
  const auto use = [](Record record) {
    return Outcome{.program = std::make_shared<const PhPointProgram>(
                       std::move(record.program)),
                   .compiler = std::move(record.compiler),
                   .status = PhDiagnostic::ok("Compiled")};
  };
  const auto fail = [](std::string why) {
    return Outcome{.program = nullptr,
                   .compiler = {},
                   .status = PhDiagnostic::error(std::move(why))};
  };
  const auto compiler = compilerThereIs();
  auto kept = readRecord(place);
  if (kept && (!compiler || kept->compiler == compiler->version()))
    return use(std::move(*kept));
  if (!compiler)
    return fail("Not compiled: that needs the Shader Graph plugin");

  auto source = compiler->readPoints(code);
  if (!source.error.empty())
    return fail(std::move(source.error));
  const PhActivity activity("Compiling point code");
  std::error_code error;
  fs::create_directories(place.folder, error);
  if (const auto issues =
          place.compile(*compiler, {source.code, source.key}, kStage);
      !issues.empty()) {
    fs::remove(place.folder, error); // when it is empty
    return fail(issues.front().message);
  }
  Record record{.compiler = compiler->version(),
                .key = std::move(source.key),
                .program = std::move(source.program)};
  record.program.shader = place.name + "/" + record.key;
  if (!writeRecord(place, record))
    PH_LOG_WARN("Could not write {}: the code is compiled again next time",
                PhFilePath::toUtf8(place.folder / kRecordFile));
  place.removeOthers({record.key}, kStage);
  return use(std::move(record));
}

void PhPointCode::Impl::buildNow() {
  Outcome outcome;
  try {
    outcome = make();
    // Ready before the first frame that wants it.
    if (PhGpuDevice *device = outcome.program ? gpuDevice() : nullptr)
      if (!pipelineOf(*device, *outcome.program)) {
        dropPipeline(outcome.program->shader);
        outcome = {.program = nullptr,
                   .compiler = {},
                   .status = PhDiagnostic::error(
                       "The GPU would not take what it was compiled into")};
      }
  } catch (const std::exception &e) {
    outcome = {.program = nullptr,
               .compiler = {},
               .status = PhDiagnostic::error(e.what())};
  }
  std::lock_guard lock(mutex);
  if (outcome.program) {
    if (program && program->shader != outcome.program->shader)
      dropPipeline(program->shader);
    program = std::move(outcome.program);
    compiler = std::move(outcome.compiler);
  }
  status = std::move(outcome.status);
}

void PhPointCode::build() {
  const auto compiler = compilerThereIs();
  // An export takes the files along: one that is gone is made again.
  const bool isKept = readRecord(_impl->place).has_value();
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->program &&
        (!compiler || (isKept && _impl->compiler == compiler->version())))
      return;
    _impl->wanted = true;
    if (_impl->running)
      return;
    _impl->running = true;
    if (_impl->status.severity != PhSeverity::Error)
      _impl->status = PhDiagnostic::info("Compiling");
  }
  // Code typed over before its turn came is not compiled at all.
  auto work = [weak = std::weak_ptr(_impl)] {
    const auto impl = weak.lock();
    if (!impl)
      return;
    for (bool again = true; again;) {
      {
        std::lock_guard lock(impl->mutex);
        impl->wanted = false;
      }
      impl->buildNow();
      // Before it is said to be over: who waited for that and then goes a frame
      // on has been told.
      PhEngine::instance().post([weak] {
        const auto built = weak.lock();
        if (!built)
          return;
        std::vector<std::function<void()>> told;
        {
          std::lock_guard lock(built->mutex);
          told = built->told;
        }
        for (const auto &tell : told)
          tell();
      });
      std::lock_guard lock(impl->mutex);
      again = impl->wanted;
      impl->running = again;
    }
    impl->built.notify_all();
  };
  if (auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>())
    resources->runInBackground(std::move(work));
  else
    work();
}

std::shared_ptr<PhGpuPoints> PhPointCode::run(const PhPointProgram &program,
                                              const Step &step) {
  PhGpuDevice *device = gpuDevice();
  const uint32_t total = std::min(
      step.points ? step.points->count() : step.count, PhGpuPoints::MostPoints);
  if (!device || total == 0)
    return nullptr;
  const auto pipeline = pipelineOf(*device, program);
  auto buffer = PhGpuPoints::newBuffer(total);
  if (!pipeline || !buffer)
    return nullptr;

  Uniform uniform;
  uniform.step[0] = total;
  uniform.step[1] = step.number;
  uniform.given[0] = step.points ? step.points->count() : 0;
  uniform.given[1] = step.previous ? step.previous->count() : 0;
  uniform.times[0] = static_cast<float>(step.time);
  uniform.times[1] = static_cast<float>(step.deltaTime);
  const size_t values = std::min(program.values.size(), step.values.size());
  for (size_t i = 0; i < values; ++i) {
    if (!step.values[i])
      continue;
    uniform.step[2] |= 1u << i;
    const std::string &type = program.values[i].type;
    for (size_t part = 0; part < 4; ++part) {
      const double value = (*step.values[i])[part];
      uint32_t &bits = uniform.values[i][part];
      if (type == "bool")
        bits = value != 0.0 ? 1 : 0;
      else if (type == "int")
        bits = std::bit_cast<uint32_t>(static_cast<int32_t>(
            std::isfinite(value)
                ? std::clamp(std::round(value), -2147483648.0, 2147483647.0)
                : 0.0));
      else
        bits = std::bit_cast<uint32_t>(static_cast<float>(value));
    }
  }

  // A buffer has to be bound whether the shader reads it or not. What is made
  // cannot stand in: it is written.
  std::shared_ptr<PhGpuBuffer> nothing;
  if (!step.points && !step.previous && !(nothing = PhGpuPoints::newBuffer(1)))
    return nullptr;
  PhGpuBuffer *const incoming = step.points     ? step.points->buffer().get()
                                : step.previous ? step.previous->buffer().get()
                                                : nothing.get();
  std::vector<PhGpuBuffer *> read = {incoming};
  if (program.usesPrevious)
    read.push_back(step.previous ? step.previous->buffer().get() : incoming);

  const auto commands = device->acquireCommandBuffer();
  PhPointGrid own;
  if (program.usesNearby) {
    PhPointGrid &grid = step.grid ? *step.grid : own;
    const PhGpuPoints *from = program.usesPrevious && step.previous
                                  ? step.previous.get()
                                  : step.points.get();
    const float reach = std::max(step.nearbyReach, 1e-4f);
    if (from && from->count() > 0) {
      if (!commands || !grid.build(*commands,
                                   {.buffer = from->buffer().get(),
                                    .layout = PhPointLayout::Full,
                                    .count = from->count()},
                                   reach))
        return nullptr;
      uniform.step[3] = grid.placeMask();
      read.insert(read.end(), {grid.points(), grid.places()});
    } else {
      read.insert(read.end(), 2, incoming);
    }
    uniform.times[2] = reach;
  }
  // Cycled: a draw on its way may still read what the buffer held for others.
  PhGpuBuffer *const written[] = {buffer.get()};
  if (!commands || !commands->beginComputePass(written))
    return nullptr;
  commands->bindComputePipeline(*pipeline);
  commands->bindComputeStorageBuffers(0, read);
  commands->pushComputeUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                     sizeof(uniform)));
  commands->dispatch((total + kThreads - 1) / kThreads);
  commands->endComputePass();
  if (!commands->submit(false))
    return nullptr;
  return std::make_shared<PhGpuPoints>(std::move(buffer), total, step.bounds,
                                       step.largest);
}
