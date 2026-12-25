#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <future>
#include <memory>
#include <span>
#include <vector>

class PhGpuBuffer;
class PhGpuDevice;
class PhMesh3d;

// How far it is from a mesh's surface, below 0 inside, at the corners of a
// grid round it: what particles and smoke meet a mesh by. In the mesh's own
// units.
//
// A mesh that is closed, but for small holes, is solid. One that is not has a
// skin about a cell thick, and so has any wall thinner than a cell: the grid
// would not know of it otherwise.
struct PH_API PhDistanceField {
  PhVector3f origin = PhVector3f::Zero(); // of the first corner
  float cell = 1.0f;                      // from each corner to the next
  std::array<uint32_t, 3> corners{};
  std::vector<float> values; // x runs fastest, then y
  bool isSolid = false;

  // Half of a box round the mesh and round its own (0, 0, 0).
  PhVector3f reach() const;

  // Null for a mesh without a surface, and once `stop` is set. `hull`: of the
  // smallest convex shape round it, near enough.
  static std::shared_ptr<const PhDistanceField>
  bake(const PhMesh3d &mesh, bool hull = false,
       const std::atomic<bool> *stop = nullptr);
};

// Bakes the field of one thing's mesh on threads of its own, again whenever
// that is another mesh. One thread at a time asks.
class PH_API PhDistanceFieldBaker {
public:
  PhDistanceFieldBaker() = default;
  ~PhDistanceFieldBaker();
  PhDistanceFieldBaker(const PhDistanceFieldBaker &) = delete;
  PhDistanceFieldBaker &operator=(const PhDistanceFieldBaker &) = delete;

  // The last one that is ready, which for a mesh that keeps changing is a
  // little behind it, and null before the first. While a movie is rendered it
  // is always this mesh's.
  std::shared_ptr<const PhDistanceField>
  of(const std::shared_ptr<const PhMesh3d> &mesh, bool hull = false);

private:
  struct Asked {
    std::weak_ptr<const PhMesh3d> mesh;
    bool hull = false;
    bool is(const std::shared_ptr<const PhMesh3d> &other, bool hulled) const {
      return hull == hulled && mesh.lock() == other;
    }
  };
  void stop();

  Asked _made, _making;
  std::shared_ptr<const PhDistanceField> _field;
  std::future<std::shared_ptr<const PhDistanceField>> _next;
  std::atomic<bool> _stop = false;
};

// Several fields one after the other, as distance_field.hlsli reads them.
class PhDistanceFieldBuffer {
public:
  PhDistanceFieldBuffer();
  ~PhDistanceFieldBuffer();

  // Those that at() is asked for next; the same ones again cost nothing.
  void hold(std::vector<std::shared_ptr<const PhDistanceField>> fields);
  // Where one of them begins, in steps of 16 bytes.
  float at(const PhDistanceField *field) const;

  // There is a buffer after it, whether or not it holds any.
  bool upload(PhGpuDevice &device);
  PhGpuBuffer *buffer() const { return _buffer.get(); }
  void release();

private:
  struct Held {
    std::shared_ptr<const PhDistanceField> field;
    uint32_t at = 0;
  };
  std::vector<Held> _held;
  uint32_t _size = 0; // in steps of 16 bytes
  bool _stale = true;
  std::unique_ptr<PhGpuBuffer> _buffer;
};
