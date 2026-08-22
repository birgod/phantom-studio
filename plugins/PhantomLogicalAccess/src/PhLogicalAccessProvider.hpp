#pragma once

#include <PhRfidProvider.hpp>
#include <string>
#include <vector>

// Readers reached through liblogicalaccess: PC/SC (USB desktop readers), and
// the serial protocols LLA speaks natively.
//
// Enumeration asks every reader backend LLA found for its list. PC/SC answers
// with the readers the daemon can see; the serial ones answer with whatever
// they have been configured for, which is usually nothing -- a device on a COM
// port cannot announce itself, and inventing entries for ports that might have
// a reader on them would fill the dropdown with guesses.
class PhLogicalAccessProvider : public PhRfidProvider {
public:
  static constexpr const char *kName = "logicalaccess";

  std::string name() const override;
  std::vector<PhRfidReaderInfo> listReaders() const override;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id) override;
};
