#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The pictures of a GIF, one after another, each as it is to be seen: a GIF
// stores of most only what changes, and leaves out what is see-through.
//
// Not read are what it says of its background, which no browser shows, and of
// how often it repeats: whoever plays it says that.
class PH_API PhGifReader {
public:
  // False when there is no picture in it. One that breaks off has those before.
  bool open(std::vector<uint8_t> file);
  // The same of a file; project:// paths work. False, at little cost, for one
  // that is not a .gif by its name and by how it begins.
  bool openFile(const std::string &path);

  int width() const { return _width; }
  int height() const { return _height; }
  int pictureCount() const { return static_cast<int>(_pictures.size()); }
  // In seconds, all of them together.
  double duration() const;
  double startOf(int picture) const;

  // The next picture, as RGBA of 8 bits, its colour not scaled by the alpha:
  // width() times height() of them, tightly packed. False after the last.
  bool read(uint8_t *rgba, double *start = nullptr);
  // The picture seen at `seconds` is the next one. Gives where that starts.
  double seek(double seconds);

private:
  // What becomes of a picture before the next.
  enum class After : uint8_t { Stays, Goes, GivesBack };

  struct Picture {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int start = 0;           // in hundredths of a second
    size_t colors = 0;       // where in the file its palette is
    int colorCount = 0;      // none where it has no palette
    int seeThrough = -1;     // the colour that is none
    size_t data = 0;         // where its compressed pixels are
    bool interlaced = false; // every eighth row first
    After after = After::Stays;
  };

  uint8_t byteAt(size_t at) const { return at < _file.size() ? _file[at] : 0; }
  int wordAt(size_t at) const { return byteAt(at) | byteAt(at + 1) << 8; }
  // Past a run of blocks that each begin with their length.
  size_t pastBlocks(size_t at) const;
  void findPictures();
  // Onto the canvas, after seeing to the one before.
  void draw(const Picture &picture);
  // How many pixels of `_indices` it filled.
  size_t decompress(const Picture &picture);
  void clear(const Picture &picture);

  std::vector<uint8_t> _file;
  int _width = 0;
  int _height = 0;
  int _length = 0; // in hundredths of a second
  std::vector<Picture> _pictures;

  int _next = 0;
  int _drawn = -1; // the last on the canvas
  std::vector<uint8_t> _canvas;
  std::vector<uint8_t> _before; // the canvas, for one that gives it back
  std::vector<uint8_t> _indices;
};
