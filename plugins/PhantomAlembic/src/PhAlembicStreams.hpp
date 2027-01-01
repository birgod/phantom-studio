#pragma once

#include <cstddef>
#include <istream>
#include <memory>
#include <string>
#include <vector>

// A file opened as often as it is read from at once. Alembic opens one itself
// so that on Windows nobody may delete or rename it, and an archive stays open
// for as long as its meshes may play.
class PhAlembicStreams {
public:
  PhAlembicStreams();
  ~PhAlembicStreams();
  PhAlembicStreams(const PhAlembicStreams &) = delete;
  PhAlembicStreams &operator=(const PhAlembicStreams &) = delete;

  // Whether Alembic is to read from these rather than open the file.
  static bool areNeeded();
  // False when the file cannot be read.
  bool open(const std::string &filepath, std::size_t count);
  // ⚠️ Gone with this.
  std::vector<std::istream *> streams() const;

private:
  struct Stream;
  std::vector<std::unique_ptr<Stream>> _streams;
};
