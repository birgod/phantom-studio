#include "PhKimodoGenerateNode.hpp"
#include "PhKimodoRuntime.hpp"
#include <PhBvh.hpp>
#include <PhFilePath.hpp>
#include <PhGraphPort.hpp>
#include <PhReflection.hpp>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

namespace {

constexpr double kDefaultSeconds = 4.0;

// One segment per non-empty line.
std::vector<PhKimodoSegment> segmentsOf(const std::string &prompt,
                                        double seconds) {
  std::vector<PhKimodoSegment> segments;
  std::istringstream lines(prompt);
  std::string line;
  while (std::getline(lines, line)) {
    const auto begin = line.find_first_not_of(" \t\r");
    if (begin == std::string::npos)
      continue;
    const auto end = line.find_last_not_of(" \t\r");
    segments.push_back({line.substr(begin, end - begin + 1), seconds});
  }
  return segments;
}

} // namespace

struct PhKimodoGenerateNode::Impl {
  std::string path;
  int diffusionSteps = 0;
  // Kept while the node exists, so the model stays loaded between runs.
  std::shared_ptr<PhKimodoRuntime> runtime = PhKimodoRuntime::instance();

  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  PhKimodoConfig jobConfig;
  PhKimodoRequest jobRequest;
  std::filesystem::path jobFile;
  std::string jobPath;
  std::string jobError;

  // Written by runJob(), moved to the published fields in publishResult().
  std::string resultPath;
  std::string resultError;

  // Published outputs (graph thread), emitted every tick.
  std::string outPath;
  std::string outError;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhKimodoGenerateNode::PhKimodoGenerateNode() : _impl(std::make_unique<Impl>()) {
  setName("Generate Motion");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("prompt", "string");
  addInput("seconds", "number");
  addInput("seed", "number");
  addOutput("path", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhKimodoGenerateNode::~PhKimodoGenerateNode() = default;

const std::string &PhKimodoGenerateNode::getPath() const { return _impl->path; }

void PhKimodoGenerateNode::setPath(const std::string &path) {
  if (_impl->path == path)
    return;
  _impl->path = path;
  notifyPropertyChanged("path");
}

int PhKimodoGenerateNode::getDiffusionSteps() const {
  return _impl->diffusionSteps;
}

void PhKimodoGenerateNode::setDiffusionSteps(int steps) {
  steps = std::max(0, steps);
  if (_impl->diffusionSteps == steps)
    return;
  _impl->diffusionSteps = steps;
  notifyPropertyChanged("diffusionSteps");
}

void PhKimodoGenerateNode::onAsyncReset() {
  _impl->outPath.clear();
  _impl->outError.clear();
}

bool PhKimodoGenerateNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant trigger = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(trigger))
    return false;

  const std::string prompt = ins.size() > 1 ? ins[1]->value().toString() : "";
  const PhVariant secondsValue = ins.size() > 2 ? ins[2]->value() : PhVariant();
  const PhVariant seedValue = ins.size() > 3 ? ins[3]->value() : PhVariant();
  double seconds = secondsValue.isValid() && !secondsValue.isNull()
                       ? secondsValue.toReal()
                       : 0.0;
  if (!std::isfinite(seconds) || seconds <= 0.0)
    seconds = kDefaultSeconds;
  const double seed =
      seedValue.isValid() && !seedValue.isNull() ? seedValue.toReal() : 0.0;

  _impl->jobRequest = {};
  _impl->jobRequest.segments = segmentsOf(prompt, seconds);
  _impl->jobRequest.seed =
      std::isfinite(seed) && seed > 0.0 ? static_cast<uint64_t>(seed) : 0;
  _impl->jobRequest.diffusionSteps = _impl->diffusionSteps;
  _impl->jobConfig = phKimodoConfig();
  _impl->jobPath = _impl->path;
  _impl->jobFile = _impl->path.empty() ? std::filesystem::path()
                                       : PhFilePath::resolve(_impl->path);
  _impl->jobError =
      _impl->path.empty() ? "Choose the path to write the motion to." : "";
  return true;
}

void PhKimodoGenerateNode::runJob() {
  _impl->resultPath.clear();
  _impl->resultError = _impl->jobError;
  if (!_impl->resultError.empty())
    return;

  const PhKimodoResult result =
      _impl->runtime->generate(_impl->jobConfig, _impl->jobRequest);
  if (!result.error.empty()) {
    _impl->resultError = result.error;
    return;
  }

  std::error_code ignored;
  if (_impl->jobFile.has_parent_path())
    std::filesystem::create_directories(_impl->jobFile.parent_path(), ignored);
  std::ofstream out(_impl->jobFile, std::ios::binary | std::ios::trunc);
  out << phEncodeBvh(result.take);
  if (!out) {
    _impl->resultError =
        "Could not write " + PhFilePath::toUtf8(_impl->jobFile) + ".";
    return;
  }
  _impl->resultPath = _impl->jobPath;
}

void PhKimodoGenerateNode::publishResult() {
  _impl->outPath = _impl->resultPath;
  _impl->outError = _impl->resultError;
  if (_impl->outError.empty())
    ++_impl->donePulse;
  else
    ++_impl->failedPulse;
}

void PhKimodoGenerateNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->outPath));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->outError));
  if (outs.size() > 2 && _impl->donePulse > 0)
    outs[2]->setValue(_impl->donePulse);
  if (outs.size() > 3 && _impl->failedPulse > 0)
    outs[3]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhKimodoGenerateNode>("KimodoGenerateNode")
      .module("Kimodo")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Generate Motion"))
      .type_meta(PhMeta::Description,
                 "Generates a motion from words (Kimodo) and writes it as a "
                 "BVH: each line of `prompt` is a part, `seconds` long, "
                 "continuing from the one before. Retarget it onto a humanoid.")
      .property("path", &PhKimodoGenerateNode::getPath,
                &PhKimodoGenerateNode::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "BVH (*.bvh)")
      .meta(PhMeta::Description,
            "The BVH to write each motion to (project:// works).")
      .property("diffusionSteps", &PhKimodoGenerateNode::getDiffusionSteps,
                &PhKimodoGenerateNode::setDiffusionSteps)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 200)
      .meta(PhMeta::Description,
            "Denoising steps: more is finer and slower, in proportion. 0: "
            "the Kimodo settings'.");
}
