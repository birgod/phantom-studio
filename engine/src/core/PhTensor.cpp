#include "core/PhTensor.hpp"

#include <cstring>

size_t phDTypeSize(PhTensorDType dtype) {
  switch (dtype) {
  case PhTensorDType::Float32:
  case PhTensorDType::Int32:
    return 4;
  case PhTensorDType::Float16:
    return 2;
  case PhTensorDType::Int64:
  case PhTensorDType::Float64:
    return 8;
  case PhTensorDType::UInt8:
  case PhTensorDType::Bool:
    return 1;
  default:
    return 0;
  }
}

const char *phDTypeName(PhTensorDType dtype) {
  switch (dtype) {
  case PhTensorDType::Float32:
    return "float32";
  case PhTensorDType::Float64:
    return "float64";
  case PhTensorDType::Float16:
    return "float16";
  case PhTensorDType::Int64:
    return "int64";
  case PhTensorDType::Int32:
    return "int32";
  case PhTensorDType::UInt8:
    return "uint8";
  case PhTensorDType::Bool:
    return "bool";
  default:
    return "unknown";
  }
}

struct PhTensor::Impl {
  std::vector<int64_t> shape;
  PhTensorDType dtype = PhTensorDType::Unknown;
  PhTensorLayout layout = PhTensorLayout::Unknown;
  std::vector<uint8_t> bytes;
};

namespace {
int64_t productOf(const std::vector<int64_t> &shape) {
  if (shape.empty())
    return 0;
  int64_t count = 1;
  for (int64_t d : shape) {
    if (d < 0)
      return 0; // dynamic dims have no concrete element count
    count *= d;
  }
  return count;
}
} // namespace

PhTensor::PhTensor() : _impl(std::make_unique<Impl>()) {}

PhTensor::PhTensor(std::vector<int64_t> shape, PhTensorDType dtype)
    : _impl(std::make_unique<Impl>()) {
  _impl->shape = std::move(shape);
  _impl->dtype = dtype;
  const int64_t count = productOf(_impl->shape);
  _impl->bytes.assign(static_cast<size_t>(count) * phDTypeSize(dtype), 0);
}

PhTensor::~PhTensor() = default;
PhTensor::PhTensor(PhTensor &&) noexcept = default;
PhTensor &PhTensor::operator=(PhTensor &&) noexcept = default;

const std::vector<int64_t> &PhTensor::shape() const { return _impl->shape; }
size_t PhTensor::rank() const { return _impl->shape.size(); }

int64_t PhTensor::dim(size_t index) const {
  return index < _impl->shape.size() ? _impl->shape[index] : 0;
}

int64_t PhTensor::elementCount() const { return productOf(_impl->shape); }
PhTensorDType PhTensor::dtype() const { return _impl->dtype; }
PhTensorLayout PhTensor::layout() const { return _impl->layout; }
void PhTensor::setLayout(PhTensorLayout layout) { _impl->layout = layout; }
size_t PhTensor::totalBytes() const { return _impl->bytes.size(); }

bool PhTensor::isValid() const {
  return _impl->dtype != PhTensorDType::Unknown && !_impl->bytes.empty();
}

uint8_t *PhTensor::data() {
  return _impl->bytes.empty() ? nullptr : _impl->bytes.data();
}
const uint8_t *PhTensor::data() const {
  return _impl->bytes.empty() ? nullptr : _impl->bytes.data();
}

float *PhTensor::floatData() {
  return _impl->dtype == PhTensorDType::Float32
             ? reinterpret_cast<float *>(data())
             : nullptr;
}
const float *PhTensor::floatData() const {
  return _impl->dtype == PhTensorDType::Float32
             ? reinterpret_cast<const float *>(data())
             : nullptr;
}

double *PhTensor::doubleData() {
  return _impl->dtype == PhTensorDType::Float64
             ? reinterpret_cast<double *>(data())
             : nullptr;
}
const double *PhTensor::doubleData() const {
  return _impl->dtype == PhTensorDType::Float64
             ? reinterpret_cast<const double *>(data())
             : nullptr;
}

void PhTensor::fill(float value) {
  float *p = floatData();
  if (!p)
    return;
  const int64_t count = elementCount();
  for (int64_t i = 0; i < count; ++i)
    p[i] = value;
}

std::shared_ptr<PhTensor> PhTensor::clone() const {
  auto out = std::make_shared<PhTensor>(_impl->shape, _impl->dtype);
  out->_impl->layout = _impl->layout;
  std::memcpy(out->_impl->bytes.data(), _impl->bytes.data(),
              _impl->bytes.size());
  return out;
}

std::shared_ptr<PhTensor> PhTensor::zeros(std::vector<int64_t> shape,
                                          PhTensorDType dtype) {
  return std::make_shared<PhTensor>(std::move(shape), dtype);
}

std::shared_ptr<PhTensor> PhTensor::fromFloats(std::vector<int64_t> shape,
                                               const float *values) {
  auto out =
      std::make_shared<PhTensor>(std::move(shape), PhTensorDType::Float32);
  if (values && out->floatData())
    std::memcpy(out->floatData(), values,
                static_cast<size_t>(out->elementCount()) * sizeof(float));
  return out;
}
