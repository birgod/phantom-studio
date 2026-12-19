#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

// Tensor element type. Float32 is the primary compute/interchange type; the
// integer and half types exist to carry model I/O (token ids, quantised inputs)
// without a separate container.
enum class PhTensorDType : uint8_t {
  Unknown = 0,
  Float32,
  Float16,
  Int64,
  Int32,
  UInt8,
  Bool,
  // Appended after the original set to keep existing values stable.
  Float64,
};

PH_API size_t phDTypeSize(PhTensorDType dtype);
PH_API const char *phDTypeName(PhTensorDType dtype);

// Memory layout hint for image-shaped tensors. Kept as metadata; the buffer is
// always dense row-major over shape().
enum class PhTensorLayout : uint8_t { Unknown = 0, NCHW, NHWC };

// CPU N-dimensional dense tensor: the ML interchange type, sitting next to
// PhImage. Passed between graph nodes, ml sessions and plugins as
// shared_ptr<const PhTensor>; immutability there is by convention. Plugins
// adapt to/from vendor tensors (Ort::Value / torch::Tensor) inside the plugin.
class PH_API PhTensor {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTensor();
  PhTensor(std::vector<int64_t> shape,
           PhTensorDType dtype = PhTensorDType::Float32);
  ~PhTensor();

  PhTensor(PhTensor &&) noexcept;
  PhTensor &operator=(PhTensor &&) noexcept;
  PhTensor(const PhTensor &) = delete;
  PhTensor &operator=(const PhTensor &) = delete;

  // Shape / type
  const std::vector<int64_t> &shape() const;
  size_t rank() const;
  int64_t dim(size_t index) const; // 0 when out of range
  int64_t elementCount() const;    // product of dims (0 if empty/invalid)
  PhTensorDType dtype() const;
  PhTensorLayout layout() const;
  void setLayout(PhTensorLayout layout);
  size_t totalBytes() const;
  bool isValid() const;

  // Raw data access.
  uint8_t *data();
  const uint8_t *data() const;

  // Typed views; null when dtype does not match.
  float *floatData();
  const float *floatData() const;
  double *doubleData();
  const double *doubleData() const;

  // Float32 helpers (no-op when dtype != Float32).
  void fill(float value);

  // Deep copy (the class itself is move-only).
  std::shared_ptr<PhTensor> clone() const;

  // Factories.
  static std::shared_ptr<PhTensor>
  zeros(std::vector<int64_t> shape,
        PhTensorDType dtype = PhTensorDType::Float32);
  static std::shared_ptr<PhTensor> fromFloats(std::vector<int64_t> shape,
                                              const float *values);
};
