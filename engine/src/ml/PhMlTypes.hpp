#pragma once

#include "core/PhTensor.hpp"
#include "reflection/PhApi.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

// Compute device request for a session. Auto lets the backend pick the best
// available; a specific device fails session creation if unsupported.
enum class PhMlDevice : uint8_t { Auto = 0, Cpu, Cuda, Metal, DirectML };

PH_API const char *phMlDeviceName(PhMlDevice device);

// Description of one model input/output tensor. Dynamic dims are -1.
struct PhTensorSpec {
  std::string name;
  std::vector<int64_t> shape;
  PhTensorDType dtype = PhTensorDType::Float32;
};

// What/where to load. `backend` empty -> resolve by file extension, else the
// server default. `options` carries backend-specific hints (e.g. execution
// provider, thread count).
struct PhModelDesc {
  std::string path;
  std::string backend;
  PhMlDevice device = PhMlDevice::Auto;
  std::map<std::string, std::string> options;
};

// Named tensor bundle for inference I/O. Tensors are treated as immutable while
// referenced, matching the graph port convention.
using PhTensorMap = std::map<std::string, std::shared_ptr<PhTensor>>;
