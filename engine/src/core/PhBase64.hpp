#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <string>

// Standard Base64 (RFC 4648) encoding. Self-contained so core stays free of
// crypto-library dependencies.
PH_API std::string phBase64Encode(const uint8_t *data, size_t size);
