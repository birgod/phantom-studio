#include "PhOnnxSession.hpp"

#include <core/PhLog.hpp>
#include <core/PhTensor.hpp>
#include <os/PhFilePath.hpp>

#include <algorithm>
#include <cstring>

#include <onnxruntime_cxx_api.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <string>

#include <windows.h>
#endif

namespace {

#ifdef _WIN32
// The engine puts the process on the safe DLL search order (PhPluginServer:
// SetDefaultDllDirectories), which leaves PATH out. The GPU providers open
// CUDA, cuDNN and TensorRT by name, and their installers put them on PATH
// (CUDA's bin\x64, cuDNN's bin\<CUDA version>\x64): left as it is, the CUDA
// provider fails to load with them installed. Each PATH directory holding one
// of them is added to the search once, ahead of the first session.
void addGpuLibraryDirectories() {
  static const bool added = [] {
    const DWORD size = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (size == 0)
      return false;
    std::wstring path(size, L'\0');
    path.resize(GetEnvironmentVariableW(L"PATH", path.data(), size));
    const wchar_t *const libraries[] = {L"cudart64_*.dll", L"cudnn64_*.dll",
                                        L"nvinfer_*.dll"};
    size_t begin = 0;
    while (begin <= path.size()) {
      size_t end = path.find(L';', begin);
      if (end == std::wstring::npos)
        end = path.size();
      std::wstring directory = path.substr(begin, end - begin);
      begin = end + 1;
      while (!directory.empty() &&
             (directory.back() == L'\\' || directory.back() == L'/'))
        directory.pop_back();
      if (directory.empty())
        continue;
      for (const wchar_t *library : libraries) {
        WIN32_FIND_DATAW found;
        const HANDLE search =
            FindFirstFileW((directory + L'\\' + library).c_str(), &found);
        if (search == INVALID_HANDLE_VALUE)
          continue;
        FindClose(search);
        AddDllDirectory(directory.c_str());
        break;
      }
    }
    return true;
  }();
  (void)added;
}
#endif

// One process-wide Ort::Env shared by all sessions (thread-safe).
Ort::Env &ortEnv() {
  static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "PhantomONNXRuntime");
  return env;
}

PhTensorDType fromOnnx(ONNXTensorElementDataType dt) {
  switch (dt) {
  case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
    return PhTensorDType::Float32;
  case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE:
    return PhTensorDType::Float64;
  case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16:
    return PhTensorDType::Float16;
  case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
    return PhTensorDType::Int64;
  case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
    return PhTensorDType::Int32;
  case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8:
    return PhTensorDType::UInt8;
  case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL:
    return PhTensorDType::Bool;
  default:
    return PhTensorDType::Unknown;
  }
}

ONNXTensorElementDataType toOnnx(PhTensorDType dt) {
  switch (dt) {
  case PhTensorDType::Float32:
    return ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;
  case PhTensorDType::Float64:
    return ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE;
  case PhTensorDType::Float16:
    return ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16;
  case PhTensorDType::Int64:
    return ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64;
  case PhTensorDType::Int32:
    return ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32;
  case PhTensorDType::UInt8:
    return ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8;
  case PhTensorDType::Bool:
    return ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL;
  default:
    return ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
  }
}

// The execution provider a device runs on. Cpu and Auto have none of their
// own (Auto adds CUDA when it can, see addProvider).
const char *providerOf(PhMlDevice device) {
  switch (device) {
  case PhMlDevice::Cuda:
    return "CUDAExecutionProvider";
  case PhMlDevice::Metal:
    return "CoreMLExecutionProvider";
  case PhMlDevice::DirectML:
    return "DmlExecutionProvider";
  default:
    return nullptr;
  }
}

bool providerBuiltIn(const char *provider) {
  const auto providers = Ort::GetAvailableProviders();
  return std::find(providers.begin(), providers.end(), provider) !=
         providers.end();
}

// Puts the device's provider ahead of the CPU, which always stays as the
// fallback for operators the provider does not have. False when the device
// was asked for and cannot be had. A GPU archive has the CUDA provider built
// in, but opens CUDA and cuDNN only here: without them Auto stays on the CPU.
bool addProvider(Ort::SessionOptions &options, PhMlDevice device,
                 const std::string &path) {
  const bool automatic = device == PhMlDevice::Auto;
  if (automatic)
    device = PhMlDevice::Cuda;
  const char *provider = providerOf(device);
  if (!provider)
    return true;
#ifdef _WIN32
  if (device == PhMlDevice::Cuda)
    addGpuLibraryDirectories();
#endif
  if (!providerBuiltIn(provider)) {
    if (automatic)
      return true;
    PH_LOG_ERROR("ONNX Runtime cannot run {} on {}: this build has no {}", path,
                 phMlDeviceName(device), provider);
    return false;
  }
  try {
    if (device == PhMlDevice::Cuda)
      options.AppendExecutionProvider_CUDA(OrtCUDAProviderOptions{});
    else if (device == PhMlDevice::Metal)
      options.AppendExecutionProvider("CoreML", {});
    else
      options.AppendExecutionProvider("DML", {});
    return true;
  } catch (const Ort::Exception &e) {
    if (automatic) {
      PH_LOG_WARN("ONNX Runtime runs {} on the CPU: {}", path, e.what());
      return true;
    }
    PH_LOG_ERROR("ONNX Runtime cannot run {} on {}: {}", path,
                 phMlDeviceName(device), e.what());
    return false;
  }
}

std::shared_ptr<PhTensor> tensorFromValue(const Ort::Value &value) {
  auto info = value.GetTensorTypeAndShapeInfo();
  std::vector<int64_t> shape = info.GetShape();
  const PhTensorDType dtype = fromOnnx(info.GetElementType());
  if (dtype == PhTensorDType::Unknown)
    return nullptr;
  auto out = std::make_shared<PhTensor>(std::move(shape), dtype);
  if (out->data())
    std::memcpy(out->data(), value.GetTensorData<uint8_t>(), out->totalBytes());
  return out;
}

} // namespace

struct PhOnnxSession::Impl {
  std::unique_ptr<Ort::Session> session;
  std::vector<std::string> inputNames;
  std::vector<std::string> outputNames;
  std::vector<PhTensorSpec> inputSpecs;
  std::vector<PhTensorSpec> outputSpecs;
  std::map<std::string, std::string> metadata;
};

PhOnnxSession::PhOnnxSession(const PhModelDesc &desc)
    : _impl(std::make_unique<Impl>()) {
  try {
    Ort::SessionOptions options;
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    // What the caller asks of the threads (PhModelDesc::options):
    //   intraOpThreads  threads one operator is split over (0: all cores)
    //   interOpThreads  operators run side by side
    //   allowSpinning   "0": waiting threads sleep rather than spin. A model
    //                   run beside a scene should not keep idle cores busy.
    const auto option = [&](const char *key) -> const std::string * {
      const auto it = desc.options.find(key);
      return it == desc.options.end() ? nullptr : &it->second;
    };
    //   optimization    "none", "basic", "extended" or "all" (the default):
    //                   how much ONNX Runtime rewrites the graph first
    if (const auto *v = option("optimization")) {
      if (*v == "none")
        options.SetGraphOptimizationLevel(ORT_DISABLE_ALL);
      else if (*v == "basic")
        options.SetGraphOptimizationLevel(ORT_ENABLE_BASIC);
      else if (*v == "extended")
        options.SetGraphOptimizationLevel(ORT_ENABLE_EXTENDED);
    }
    //   deterministic   "1": kernels that give the same result every run
    if (const auto *v = option("deterministic"); v && *v == "1")
      options.SetDeterministicCompute(true);
    if (const auto *v = option("intraOpThreads"))
      options.SetIntraOpNumThreads(std::stoi(*v));
    if (const auto *v = option("interOpThreads"))
      options.SetInterOpNumThreads(std::stoi(*v));
    if (const auto *v = option("allowSpinning")) {
      options.AddConfigEntry("session.intra_op.allow_spinning", v->c_str());
      options.AddConfigEntry("session.inter_op.allow_spinning", v->c_str());
    }
    if (!addProvider(options, desc.device, desc.path))
      return;
    // ORTCHAR_T is wchar_t on Windows: the path goes through the native one.
    const auto path = PhFilePath::fromUtf8(desc.path);
    _impl->session =
        std::make_unique<Ort::Session>(ortEnv(), path.c_str(), options);

    Ort::AllocatorWithDefaultOptions alloc;
    const size_t nIn = _impl->session->GetInputCount();
    for (size_t i = 0; i < nIn; ++i) {
      auto name = _impl->session->GetInputNameAllocated(i, alloc);
      // Keep the TypeInfo alive: its tensor info is a non-owning view.
      Ort::TypeInfo typeInfo = _impl->session->GetInputTypeInfo(i);
      auto info = typeInfo.GetTensorTypeAndShapeInfo();
      _impl->inputNames.emplace_back(name.get());
      _impl->inputSpecs.push_back(
          {name.get(), info.GetShape(), fromOnnx(info.GetElementType())});
    }
    const size_t nOut = _impl->session->GetOutputCount();
    for (size_t i = 0; i < nOut; ++i) {
      auto name = _impl->session->GetOutputNameAllocated(i, alloc);
      Ort::TypeInfo typeInfo = _impl->session->GetOutputTypeInfo(i);
      auto info = typeInfo.GetTensorTypeAndShapeInfo();
      _impl->outputNames.emplace_back(name.get());
      _impl->outputSpecs.push_back(
          {name.get(), info.GetShape(), fromOnnx(info.GetElementType())});
    }
    // Not having any is not a failure to load.
    try {
      Ort::ModelMetadata meta = _impl->session->GetModelMetadata();
      for (const auto &key : meta.GetCustomMetadataMapKeysAllocated(alloc)) {
        auto value = meta.LookupCustomMetadataMapAllocated(key.get(), alloc);
        if (value)
          _impl->metadata[key.get()] = value.get();
      }
    } catch (const Ort::Exception &e) {
      PH_LOG_WARN("ONNX metadata of {} unread: {}", desc.path, e.what());
    }
  } catch (const Ort::Exception &e) {
    PH_LOG_ERROR("ONNX load failed for {}: {}", desc.path, e.what());
    _impl->session.reset();
  }
}

PhOnnxSession::~PhOnnxSession() = default;

bool PhOnnxSession::deviceAvailable(PhMlDevice device) {
  if (device == PhMlDevice::Auto || device == PhMlDevice::Cpu)
    return true;
  const char *provider = providerOf(device);
  try {
    return provider && providerBuiltIn(provider);
  } catch (const Ort::Exception &) {
    return false;
  }
}

bool PhOnnxSession::isValid() const { return _impl->session != nullptr; }

std::map<std::string, std::string> PhOnnxSession::metadata() const {
  return _impl->metadata;
}

std::vector<PhTensorSpec> PhOnnxSession::inputSpecs() const {
  return _impl->inputSpecs;
}
std::vector<PhTensorSpec> PhOnnxSession::outputSpecs() const {
  return _impl->outputSpecs;
}

PhTensorMap PhOnnxSession::run(const PhTensorMap &inputs) {
  if (!_impl->session)
    return {};
  try {
    Ort::MemoryInfo memInfo =
        Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    std::vector<Ort::Value> inputValues;
    std::vector<const char *> inputNamePtrs;
    inputValues.reserve(_impl->inputNames.size());
    for (const auto &name : _impl->inputNames) {
      auto it = inputs.find(name);
      if (it == inputs.end() || !it->second) {
        PH_LOG_ERROR("ONNX run missing input tensor: {}", name);
        return {};
      }
      PhTensor &t = *it->second;
      inputValues.push_back(Ort::Value::CreateTensor(
          memInfo, t.data(), t.totalBytes(), t.shape().data(), t.shape().size(),
          toOnnx(t.dtype())));
      inputNamePtrs.push_back(name.c_str());
    }

    std::vector<const char *> outputNamePtrs;
    outputNamePtrs.reserve(_impl->outputNames.size());
    for (const auto &name : _impl->outputNames)
      outputNamePtrs.push_back(name.c_str());

    auto results = _impl->session->Run(
        Ort::RunOptions{nullptr}, inputNamePtrs.data(), inputValues.data(),
        inputValues.size(), outputNamePtrs.data(), outputNamePtrs.size());

    PhTensorMap outputs;
    for (size_t i = 0; i < results.size() && i < _impl->outputNames.size();
         ++i) {
      if (results[i].IsTensor())
        outputs[_impl->outputNames[i]] = tensorFromValue(results[i]);
    }
    return outputs;
  } catch (const Ort::Exception &e) {
    PH_LOG_ERROR("ONNX run failed: {}", e.what());
    return {};
  }
}
