#pragma once

#include <device/rfid/PhRfidReader.hpp>

#include <memory>
#include <string>

namespace logicalaccess {
class ReaderProvider;
class ReaderUnit;
} // namespace logicalaccess

// One liblogicalaccess reader unit, behind the engine's reader contract.
//
// Every method is called from that reader's own thread inside
// PhRfidReaderResource, so nothing here locks; and every LLA call is wrapped,
// because LLA reports failure by throwing and the engine's contract is a bool.
// One escaped exception would take down the editor the moment a card left the
// field.
class PhLogicalAccessReader : public PhRfidReader {
public:
  PhLogicalAccessReader(std::shared_ptr<logicalaccess::ReaderProvider> provider,
                        std::shared_ptr<logicalaccess::ReaderUnit> unit);
  ~PhLogicalAccessReader() override;

  // Opens the connection to the reader itself (not to a card). False when the
  // device cannot be talked to, which is how a reader that was unplugged
  // between listing and opening reports itself.
  bool open();

  bool waitInsertion(std::chrono::milliseconds timeout,
                     PhRfidTag &tag) override;
  bool waitRemoval(std::chrono::milliseconds timeout) override;
  bool readBlocks(int block, int count, const PhRfidKeyBytes &key,
                  std::string &out) override;
  bool writeBlocks(int block, const std::string &data,
                   const PhRfidKeyBytes &key) override;
  bool transmitApdu(const std::string &tx, std::string &rx) override;

private:
  // ⚠️ PCSCReaderUnit::waitRemoval() disconnects the card session before it
  // waits -- so polling for removal, which is what the engine's reader loop
  // does, ends the session every time round. Memory access therefore has to
  // re-establish it rather than assume the one waitInsertion() opened is still
  // there. False when there is no card to connect to.
  bool ensureCardSession();

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
