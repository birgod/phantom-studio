#pragma once

#include <PhRfidProvider.hpp>
#include <string>
#include <vector>

// Reader chips this plugin drives itself.
//
// A finished PC/SC reader announces what it is and speaks a standard protocol;
// these do neither, so the provider looks for them. A Port-100 is found by its
// USB id -- the same question an MFRC522 provider will answer by probing its
// SPI bus for a version register.
class PhPort100Provider : public PhRfidProvider {
public:
  static constexpr const char *kName = "port100";

  std::string name() const override;
  std::vector<PhRfidReaderInfo> listReaders() const override;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id) override;
};
