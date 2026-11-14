#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

// Motion JPEG as AXIS's video.cgi sends it: multipart/x-mixed-replace, each
// part a JPEG behind a boundary line and its headers.
//
//   --myboundary
//   Content-Type: image/jpeg
//   Content-Length: 41837
//
//   <the JPEG>
//   --myboundary
//   ...
//
// The bytes come as the network delivers them, so a part can be split
// anywhere. The boundary is read from the stream itself (its first line that
// starts with "--"); Content-Length is used when a part has one, the next
// boundary otherwise.
class PhAxisMjpegParser {
public:
  using OnPicture = std::function<void(std::string_view jpeg)>;

  explicit PhAxisMjpegParser(OnPicture onPicture);

  void feed(const char *data, size_t size);
  void reset();

  // The boundary line found, "--" and all; empty until one is.
  const std::string &boundary() const { return _boundary; }

private:
  // Parts it found, in the buffer, until none is complete.
  void parse();

  OnPicture _onPicture;
  std::string _buffer;
  std::string _boundary;
};
