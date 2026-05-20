#pragma once

#include <PhByteArray.hpp>
#include <PhVariant.hpp>
#include <cstdint>
#include <string>
#include <unordered_map>

using PhImageDecodeParams = std::unordered_map<std::string, PhVariant>;

struct PhImageDecodeResult {
  PhByteArray data;
  int width = 0;
  int height = 0;
  int channels = 0;
};

class PhImageCodecInterface {
public:
  virtual ~PhImageCodecInterface() = default;

  virtual const char *name() const = 0;

  // header: up to 16 leading bytes, ext: lowercase extension without dot
  // (nullable)
  virtual bool canDecode(const uint8_t *header, size_t headerSize,
                         const char *ext) const = 0;

  virtual bool decode(const uint8_t *data, size_t size,
                      PhImageDecodeResult &out,
                      const PhImageDecodeParams &params = {}) const = 0;
};
