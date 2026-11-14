#include "PhAxisMjpeg.hpp"
#include <PhString.hpp>
#include <charconv>
#include <cstdint>

namespace {

// More than this without a whole part is not a stream of pictures.
constexpr size_t kLargestPending = 32u << 20;

// The value of a header among `headers` (lines "Name: value"), or empty.
std::string_view headerValue(std::string_view headers, std::string_view name) {
  for (const auto line : PhString::split(headers, '\n')) {
    const size_t colon = line.find(':');
    if (colon == std::string_view::npos)
      continue;
    if (PhString::toLower(PhString::trim(line.substr(0, colon))) ==
        PhString::toLower(name))
      return PhString::trim(line.substr(colon + 1));
  }
  return {};
}

} // namespace

PhAxisMjpegParser::PhAxisMjpegParser(OnPicture onPicture)
    : _onPicture(std::move(onPicture)) {}

void PhAxisMjpegParser::reset() {
  _buffer.clear();
  _boundary.clear();
}

void PhAxisMjpegParser::feed(const char *data, size_t size) {
  _buffer.append(data, size);
  parse();
  if (_buffer.size() > kLargestPending)
    _buffer.clear();
}

void PhAxisMjpegParser::parse() {
  for (;;) {
    if (_boundary.empty()) {
      // The first line that starts with "--" is the boundary.
      size_t lineStart = 0;
      for (;;) {
        const size_t end = _buffer.find('\n', lineStart);
        if (end == std::string::npos)
          return;
        if (_buffer.compare(lineStart, 2, "--") == 0) {
          _boundary = std::string(PhString::trim(
              std::string_view(_buffer).substr(lineStart, end - lineStart)));
          _buffer.erase(0, lineStart);
          break;
        }
        lineStart = end + 1;
      }
    }

    const size_t at = _buffer.find(_boundary);
    if (at == std::string::npos) {
      // Keep what could be the start of a boundary split across reads.
      if (_buffer.size() > _boundary.size())
        _buffer.erase(0, _buffer.size() - _boundary.size());
      return;
    }
    const size_t lineEnd = _buffer.find('\n', at);
    const size_t blank = _buffer.find("\r\n\r\n", at);
    if (lineEnd == std::string::npos || blank == std::string::npos)
      return;
    const size_t bodyStart = blank + 4;
    const std::string_view headers =
        lineEnd + 1 <= blank
            ? std::string_view(_buffer).substr(lineEnd + 1, blank - lineEnd - 1)
            : std::string_view();

    size_t length = 0;
    bool sized = false;
    if (const auto value = headerValue(headers, "Content-Length");
        !value.empty()) {
      sized = std::from_chars(value.data(), value.data() + value.size(),
                              length)
                  .ec == std::errc();
    }
    size_t partEnd = 0, consumed = 0;
    if (sized) {
      if (_buffer.size() < bodyStart + length)
        return;
      partEnd = bodyStart + length;
      consumed = partEnd;
    } else {
      const size_t next = _buffer.find(_boundary, bodyStart);
      if (next == std::string::npos)
        return;
      partEnd = next;
      // The line break before the next boundary is the multipart's, not the
      // picture's.
      if (partEnd >= bodyStart + 2 && _buffer[partEnd - 1] == '\n')
        partEnd -= _buffer[partEnd - 2] == '\r' ? 2 : 1;
      consumed = next;
    }
    const std::string_view part =
        std::string_view(_buffer).substr(bodyStart, partEnd - bodyStart);
    // A JPEG starts FF D8.
    if (part.size() >= 2 && static_cast<uint8_t>(part[0]) == 0xff &&
        static_cast<uint8_t>(part[1]) == 0xd8 && _onPicture)
      _onPicture(part);
    _buffer.erase(0, consumed);
  }
}
