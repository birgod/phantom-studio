#include "PhProcessNode.hpp"
#include "PhGraphPort.hpp"
#include "PhProcess.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

std::string trim(std::string value) {
  auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
  value.erase(value.begin(),
              std::find_if(value.begin(), value.end(),
                           [&](unsigned char c) { return !isSpace(c); }));
  value.erase(std::find_if(value.rbegin(), value.rend(),
                           [&](unsigned char c) { return !isSpace(c); })
                  .base(),
              value.end());
  return value;
}

bool splitArguments(const std::string &text, std::vector<std::string> &out,
                    std::string &error) {
  std::string current;
  char quote = '\0';
  bool escaping = false;

  for (char c : text) {
    if (escaping) {
      current.push_back(c);
      escaping = false;
      continue;
    }
    if (c == '\\') {
      escaping = true;
      continue;
    }
    if (quote != '\0') {
      if (c == quote) {
        quote = '\0';
      } else {
        current.push_back(c);
      }
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = c;
      continue;
    }
    if (std::isspace(static_cast<unsigned char>(c)) != 0) {
      if (!current.empty()) {
        out.push_back(current);
        current.clear();
      }
      continue;
    }
    current.push_back(c);
  }

  if (escaping)
    current.push_back('\\');
  if (quote != '\0') {
    error = "Unterminated quoted argument";
    return false;
  }
  if (!current.empty())
    out.push_back(current);
  return true;
}

std::vector<PhProcess::EnvVar> parseEnvironment(const std::string &text) {
  std::vector<PhProcess::EnvVar> out;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos)
      end = text.size();
    std::string line = trim(text.substr(start, end - start));
    if (!line.empty()) {
      const size_t eq = line.find('=');
      if (eq != std::string::npos && eq > 0)
        out.emplace_back(line.substr(0, eq), line.substr(eq + 1));
    }
    if (end == text.size())
      break;
    start = end + 1;
  }
  return out;
}

void appendCapped(std::string &dst, const std::string &line, int maxBytes,
                  bool &truncated) {
  if (maxBytes <= 0 || truncated)
    return;
  const std::string chunk = line + "\n";
  const size_t remaining = static_cast<size_t>(maxBytes) - dst.size();
  if (chunk.size() <= remaining) {
    dst += chunk;
    return;
  }
  dst.append(chunk.data(), remaining);
  dst += "\n[output truncated]\n";
  truncated = true;
}

} // namespace

struct PhProcessNode::Impl {
  std::string program;
  std::string arguments;
  std::string workingDirectory;
  std::string environment;
  double timeoutSeconds = 30.0;
  int maxOutputBytes = 65536;

  std::string jobProgram;
  std::string jobArguments;
  std::string jobWorkingDirectory;
  std::string jobEnvironment;
  std::string jobStdin;
  double jobTimeoutSeconds = 30.0;
  int jobMaxOutputBytes = 65536;

  int resultExitCode = -1;
  std::string resultOutput;
  bool resultTimedOut = false;
  std::string resultStatus = "idle";

  int exitCode = -1;
  std::string output;
  bool running = false;
  bool timedOut = false;
  std::string status = "idle";
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhProcessNode::PhProcessNode() : _impl(std::make_unique<Impl>()) {
  setName("Process");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("stdin", "string");
  addOutput("running", "bool");
  addOutput("exitCode", "number");
  addOutput("output", "string");
  addOutput("timedOut", "bool");
  addOutput("status", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhProcessNode::~PhProcessNode() = default;

const std::string &PhProcessNode::program() const { return _impl->program; }
void PhProcessNode::setProgram(const std::string &program) {
  if (_impl->program == program)
    return;
  _impl->program = program;
  notifyPropertyChanged("program");
}

const std::string &PhProcessNode::arguments() const { return _impl->arguments; }
void PhProcessNode::setArguments(const std::string &arguments) {
  if (_impl->arguments == arguments)
    return;
  _impl->arguments = arguments;
  notifyPropertyChanged("arguments");
}

const std::string &PhProcessNode::workingDirectory() const {
  return _impl->workingDirectory;
}
void PhProcessNode::setWorkingDirectory(const std::string &workingDirectory) {
  if (_impl->workingDirectory == workingDirectory)
    return;
  _impl->workingDirectory = workingDirectory;
  notifyPropertyChanged("workingDirectory");
}

const std::string &PhProcessNode::environment() const {
  return _impl->environment;
}
void PhProcessNode::setEnvironment(const std::string &environment) {
  if (_impl->environment == environment)
    return;
  _impl->environment = environment;
  notifyPropertyChanged("environment");
}

double PhProcessNode::timeoutSeconds() const { return _impl->timeoutSeconds; }
void PhProcessNode::setTimeoutSeconds(double timeoutSeconds) {
  timeoutSeconds = std::max(0.0, timeoutSeconds);
  if (_impl->timeoutSeconds == timeoutSeconds)
    return;
  _impl->timeoutSeconds = timeoutSeconds;
  notifyPropertyChanged("timeoutSeconds");
}

int PhProcessNode::maxOutputBytes() const { return _impl->maxOutputBytes; }
void PhProcessNode::setMaxOutputBytes(int maxOutputBytes) {
  maxOutputBytes = std::max(0, maxOutputBytes);
  if (_impl->maxOutputBytes == maxOutputBytes)
    return;
  _impl->maxOutputBytes = maxOutputBytes;
  notifyPropertyChanged("maxOutputBytes");
}

void PhProcessNode::onAsyncReset() {
  _impl->exitCode = -1;
  _impl->output.clear();
  _impl->running = false;
  _impl->timedOut = false;
  _impl->status = "idle";
}

bool PhProcessNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  _impl->jobProgram = _impl->program;
  _impl->jobArguments = _impl->arguments;
  _impl->jobWorkingDirectory = _impl->workingDirectory;
  _impl->jobEnvironment = _impl->environment;
  _impl->jobStdin = ins.size() > 1 ? ins[1]->value().toString() : "";
  _impl->jobTimeoutSeconds = _impl->timeoutSeconds;
  _impl->jobMaxOutputBytes = _impl->maxOutputBytes;

  _impl->running = true;
  _impl->timedOut = false;
  _impl->exitCode = -1;
  _impl->output.clear();
  _impl->status = "running";
  return true;
}

void PhProcessNode::runJob() {
  _impl->resultExitCode = -1;
  _impl->resultOutput.clear();
  _impl->resultTimedOut = false;
  _impl->resultStatus = "done";

  if (_impl->jobProgram.empty()) {
    _impl->resultStatus = "error";
    _impl->resultOutput = "No program set\n";
    return;
  }

  std::vector<std::string> args;
  std::string parseError;
  if (!splitArguments(_impl->jobArguments, args, parseError)) {
    _impl->resultStatus = "error";
    _impl->resultOutput = parseError + "\n";
    return;
  }

  PhProcess proc;
  if (!proc.start(_impl->jobProgram, args,
                  parseEnvironment(_impl->jobEnvironment), {},
                  _impl->jobWorkingDirectory)) {
    _impl->resultStatus = "error";
    _impl->resultOutput = "Failed to start process\n";
    return;
  }

  if (!_impl->jobStdin.empty())
    proc.writeLine(_impl->jobStdin);
  proc.closeStdin();

  const auto startedAt = std::chrono::steady_clock::now();
  const auto timeout = std::chrono::duration<double>(_impl->jobTimeoutSeconds);
  bool truncated = false;

  for (;;) {
    std::string line;
    while (proc.readLineFor(line, std::chrono::milliseconds(10)))
      appendCapped(_impl->resultOutput, line, _impl->jobMaxOutputBytes,
                   truncated);

    if (!proc.isRunning())
      break;

    if (_impl->jobTimeoutSeconds > 0.0 &&
        std::chrono::steady_clock::now() - startedAt >= timeout) {
      _impl->resultTimedOut = true;
      _impl->resultStatus = "timeout";
      proc.terminate();
      break;
    }
  }

  for (int i = 0; i < 20; ++i) {
    std::string line;
    if (!proc.readLineFor(line, std::chrono::milliseconds(5)))
      break;
    appendCapped(_impl->resultOutput, line, _impl->jobMaxOutputBytes,
                 truncated);
  }

  int exitCode = -1;
  if (proc.waitForFinished(std::chrono::milliseconds(1000), exitCode))
    _impl->resultExitCode = exitCode;
}

void PhProcessNode::publishResult() {
  _impl->exitCode = _impl->resultExitCode;
  _impl->output = std::move(_impl->resultOutput);
  _impl->running = false;
  _impl->timedOut = _impl->resultTimedOut;
  _impl->status = std::move(_impl->resultStatus);
  ++_impl->donePulse;
  if (_impl->timedOut || _impl->status != "done" || _impl->exitCode != 0)
    ++_impl->failedPulse;
}

void PhProcessNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(_impl->running);
  if (outs.size() > 1)
    outs[1]->setValue(_impl->exitCode);
  if (outs.size() > 2)
    outs[2]->setValue(_impl->output);
  if (outs.size() > 3)
    outs[3]->setValue(_impl->timedOut);
  if (outs.size() > 4)
    outs[4]->setValue(_impl->status);
  if (outs.size() > 5 && _impl->donePulse > 0)
    outs[5]->setValue(_impl->donePulse);
  if (outs.size() > 6 && _impl->failedPulse > 0)
    outs[6]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhProcessNode>("PhProcessNode")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta("category", "OS")
      .property(
          "program", [](const PhProcessNode &n) { return n.program(); },
          [](PhProcessNode &n, const std::string &v) { n.setProgram(v); })
      .property(
          "arguments", [](const PhProcessNode &n) { return n.arguments(); },
          [](PhProcessNode &n, const std::string &v) { n.setArguments(v); })
      .property(
          "workingDirectory",
          [](const PhProcessNode &n) { return n.workingDirectory(); },
          [](PhProcessNode &n, const std::string &v) {
            n.setWorkingDirectory(v);
          })
      .property(
          "environment", [](const PhProcessNode &n) { return n.environment(); },
          [](PhProcessNode &n, const std::string &v) { n.setEnvironment(v); })
      .property(
          "timeoutSeconds",
          [](const PhProcessNode &n) { return n.timeoutSeconds(); },
          [](PhProcessNode &n, double v) { n.setTimeoutSeconds(v); })
      .property(
          "maxOutputBytes",
          [](const PhProcessNode &n) { return n.maxOutputBytes(); },
          [](PhProcessNode &n, int v) { n.setMaxOutputBytes(v); });
}
