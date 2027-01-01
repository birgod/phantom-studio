#pragma once

#include "math/PhAABB.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// What a file of volumes holds: numbers, or colours, in the cells of space, and
// of most of it nothing. All in metres, in the file's own axes.
struct PhVolumeContents {
  struct Channel {
    enum class Kind {
      Number, // smoke, warmth
      Color,  // three numbers: a colour, or which way something goes
      Shape,  // how far it is to a surface
    };
    std::string name;
    Kind kind = Kind::Number;
    PhAABB box; // around the cells there is something in
    float cellSize = 0.0f;
    bool operator==(const Channel &other) const {
      return name == other.name && kind == other.kind;
    }
  };
  std::vector<Channel> channels;
  std::string writtenBy; // the program, where it says so
};

// Which part of it is wanted, and how finely: cells that are cubes, in blocks
// of 8 along each side.
struct PhVolumeRequest {
  PhVector3f corner{0.0f, 0.0f, 0.0f}; // where the first cell begins
  float cellSize = 0.1f;
  std::array<uint32_t, 3> blocks{1, 1, 1};
  // The channels, by their names; empty for none. One that the file does not
  // have is nothing.
  std::string density, heat, color;

  bool operator==(const PhVolumeRequest &) const = default;
};

// What there is in those cells.
struct PhVolumeCells {
  static constexpr uint32_t BlockSide = 8;
  static constexpr uint32_t BlockCells = BlockSide * BlockSide * BlockSide;

  template <typename T> struct Channel {
    using Block = std::array<T, BlockCells>; // x first, then y
    // For each block of the request, x first, then y: one more than where it is
    // in `blocks`, and 0 for one with nothing in it. Empty: nothing anywhere.
    std::vector<uint32_t> at;
    std::vector<Block> blocks;

    const Block *find(size_t block) const {
      return block < at.size() && at[block] != 0 ? &blocks[at[block] - 1]
                                                 : nullptr;
    }
  };
  Channel<float> density, heat;
  Channel<PhVector3f> color;
};

// Which surface in a file is wanted, and how finely.
struct PhVolumeSurfaceRequest {
  std::string channel;
  // How far outside of it, in metres, of a Shape; below 0 inside. As far as the
  // file tells how far it is, which is a few cells. Of a Number, how much there
  // is where the surface goes.
  float level = 0.0f;
  // Along the longest side, at most: a finer file is made coarser.
  uint32_t maxCells = 512;
  // Fewer triangles where it is nearly flat: 0 for none of that, up to 1.
  float simplify = 0.0f;
  std::string color; // a channel; empty for none

  bool operator==(const PhVolumeSurfaceRequest &) const = default;
};

struct PhVolumeSurface {
  std::vector<PhVector3f> positions;
  std::vector<PhVector3f> normals;
  std::vector<PhVector3f> colors;  // linear light; empty for none
  std::vector<uint32_t> triangles; // counter-clockwise from outside
};

// Files of volumes: OpenVDB's, by a plugin. Any thread, several at once.
class PH_API PhVolumeCodecInterface {
public:
  virtual ~PhVolumeCodecInterface() = default;

  virtual const char *name() const = 0;
  // Lowercase, without the dot.
  virtual const std::vector<std::string> &extensions() const = 0;
  // Without reading all of it. False with the reason in `error`, as below.
  virtual bool describe(const std::string &path, PhVolumeContents &out,
                        std::string &error) const = 0;
  // A wanted cell larger than the file's has the mean of those in it. What is
  // below 0, or no number, is 0; a Shape is 1 in its depth.
  virtual bool read(const std::string &path, const PhVolumeRequest &request,
                    PhVolumeCells &out, std::string &error) const = 0;
  // Nothing is no error: a file may have a frame without any.
  virtual bool surface(const std::string &path,
                       const PhVolumeSurfaceRequest &request,
                       PhVolumeSurface &out, std::string &error) const {
    (void)path, (void)request, (void)out;
    error = "No surface is made of such a file.";
    return false;
  }
};
