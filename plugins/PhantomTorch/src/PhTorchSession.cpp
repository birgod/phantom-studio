#include "PhTorchSession.hpp"

#include <core/PhLog.hpp>
#include <core/PhTensor.hpp>

#include <cstring>
#include <optional>

#include <torch/cuda.h>
#include <torch/mps.h>
#include <torch/script.h>

namespace {

PhTensorDType fromScalar(c10::ScalarType t) {
  switch (t) {
  case torch::kFloat32:
    return PhTensorDType::Float32;
  case torch::kFloat64:
    return PhTensorDType::Float64;
  case torch::kFloat16:
    return PhTensorDType::Float16;
  case torch::kInt64:
    return PhTensorDType::Int64;
  case torch::kInt32:
    return PhTensorDType::Int32;
  case torch::kUInt8:
    return PhTensorDType::UInt8;
  case torch::kBool:
    return PhTensorDType::Bool;
  default:
    return PhTensorDType::Unknown;
  }
}

c10::ScalarType toScalar(PhTensorDType t) {
  switch (t) {
  case PhTensorDType::Float64:
    return torch::kFloat64;
  case PhTensorDType::Float16:
    return torch::kFloat16;
  case PhTensorDType::Int64:
    return torch::kInt64;
  case PhTensorDType::Int32:
    return torch::kInt32;
  case PhTensorDType::UInt8:
    return torch::kUInt8;
  case PhTensorDType::Bool:
    return torch::kBool;
  default:
    return torch::kFloat32;
  }
}

// PhTensor -> at::Tensor on the model's device (an owning copy, so the model
// may keep or modify it freely).
at::Tensor toTorch(PhTensor &t, const torch::Device &device) {
  std::vector<int64_t> sizes(t.shape().begin(), t.shape().end());
  auto options = torch::TensorOptions().dtype(toScalar(t.dtype()));
  at::Tensor tensor = torch::from_blob(t.data(), sizes, options);
  return device.is_cpu() ? tensor.clone() : tensor.to(device);
}

// Where a model asked for `device` runs; nothing when it cannot run there.
// Auto takes the GPU when the build has one that works, else the CPU. A ROCm
// libtorch answers as CUDA (HIP keeps the CUDA API).
std::optional<torch::Device> resolveDevice(PhMlDevice device) {
  switch (device) {
  case PhMlDevice::Auto:
    return torch::cuda::is_available() ? torch::Device(torch::kCUDA)
                                       : torch::Device(torch::kCPU);
  case PhMlDevice::Cpu:
    return torch::Device(torch::kCPU);
  case PhMlDevice::Cuda:
    if (torch::cuda::is_available())
      return torch::Device(torch::kCUDA);
    return std::nullopt;
  case PhMlDevice::Metal:
    if (torch::mps::is_available())
      return torch::Device(torch::kMPS);
    return std::nullopt;
  default:
    return std::nullopt;
  }
}

std::shared_ptr<PhTensor> fromTorch(const at::Tensor &tensor) {
  at::Tensor c = tensor.to(torch::kCPU).contiguous();
  const PhTensorDType dtype = fromScalar(c.scalar_type());
  if (dtype == PhTensorDType::Unknown)
    return nullptr;
  std::vector<int64_t> shape(c.sizes().begin(), c.sizes().end());
  auto out = std::make_shared<PhTensor>(std::move(shape), dtype);
  if (out->data())
    std::memcpy(out->data(), c.data_ptr(), out->totalBytes());
  return out;
}

// Flatten a forward result (tensor / tuple / list) into named outputs.
void collectOutputs(const c10::IValue &value, PhTensorMap &out, int &index) {
  if (value.isTensor()) {
    out["output" + std::to_string(index++)] = fromTorch(value.toTensor());
  } else if (value.isTuple()) {
    for (const auto &elem : value.toTuple()->elements())
      collectOutputs(elem, out, index);
  } else if (value.isTensorList()) {
    const auto list = value.toTensorList();
    for (size_t i = 0; i < list.size(); ++i)
      out["output" + std::to_string(index++)] = fromTorch(list.get(i));
  }
}

} // namespace

struct PhTorchSession::Impl {
  std::optional<torch::jit::Module> module;
  torch::Device device = torch::kCPU;
  std::vector<std::string> inputNames;
  std::vector<PhTensorSpec> inputSpecs;
};

PhTorchSession::PhTorchSession(const PhModelDesc &desc)
    : _impl(std::make_unique<Impl>()) {
  try {
    const auto device = resolveDevice(desc.device);
    if (!device) {
      PH_LOG_ERROR("Torch cannot run {} on {}: this libtorch or machine has no "
                   "such device",
                   desc.path, phMlDeviceName(desc.device));
      return;
    }
    _impl->device = *device;
    torch::jit::Module module = torch::jit::load(desc.path, *device);
    module.eval();

    // Forward-argument names become input specs (shape/dtype are dynamic in
    // TorchScript). The leading "self" argument is the module itself.
    try {
      const auto &schema = module.get_method("forward").function().getSchema();
      for (const auto &arg : schema.arguments()) {
        if (arg.name() == "self")
          continue;
        _impl->inputNames.push_back(arg.name());
        _impl->inputSpecs.push_back({arg.name(), {}, PhTensorDType::Float32});
      }
    } catch (...) {
      // Schema introspection is best-effort; run() falls back to map order.
    }

    _impl->module = std::move(module);
  } catch (const c10::Error &e) {
    PH_LOG_ERROR("Torch load failed for {}: {}", desc.path, e.what());
  } catch (const std::exception &e) {
    PH_LOG_ERROR("Torch load failed for {}: {}", desc.path, e.what());
  }
}

PhTorchSession::~PhTorchSession() = default;

bool PhTorchSession::deviceAvailable(PhMlDevice device) {
  try {
    return resolveDevice(device).has_value();
  } catch (const std::exception &) {
    return false;
  }
}

bool PhTorchSession::isValid() const { return _impl->module.has_value(); }

std::vector<PhTensorSpec> PhTorchSession::inputSpecs() const {
  return _impl->inputSpecs;
}
std::vector<PhTensorSpec> PhTorchSession::outputSpecs() const { return {}; }

PhTensorMap PhTorchSession::run(const PhTensorMap &inputs) {
  if (!_impl->module)
    return {};
  try {
    torch::NoGradGuard noGrad;

    std::vector<torch::jit::IValue> ivalues;
    if (!_impl->inputNames.empty()) {
      ivalues.reserve(_impl->inputNames.size());
      for (const auto &name : _impl->inputNames) {
        auto it = inputs.find(name);
        if (it == inputs.end() || !it->second) {
          PH_LOG_ERROR("Torch run missing input tensor: {}", name);
          return {};
        }
        ivalues.push_back(toTorch(*it->second, _impl->device));
      }
    } else {
      // No schema names: feed tensors in map (key) order.
      for (const auto &[name, tensor] : inputs) {
        if (!tensor)
          return {};
        ivalues.push_back(toTorch(*tensor, _impl->device));
      }
    }

    c10::IValue result = _impl->module->forward(ivalues);
    PhTensorMap outputs;
    int index = 0;
    collectOutputs(result, outputs, index);
    return outputs;
  } catch (const c10::Error &e) {
    PH_LOG_ERROR("Torch run failed: {}", e.what());
    return {};
  } catch (const std::exception &e) {
    PH_LOG_ERROR("Torch run failed: {}", e.what());
    return {};
  }
}
