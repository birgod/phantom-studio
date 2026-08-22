#pragma once

#include "PhApi.hpp"
#include "PhRfidProvider.hpp"
#include <memory>
#include <string>

// Built-in provider that simulates readers in memory. Registered by
// PhRfidServer at initialize() so graphs that read tags run on a desktop with
// no reader attached, and so the whole path -- poll loop, fan-out, mailbox,
// block access -- is testable headless.
//
// Two readers, because "a tag on one reader does not wake the other's
// subscribers" is an invariant worth being able to test.
//
// Tag state is shared by every handle this provider hands out: presentTag()
// injects an arrival that a subscribed node then sees, exactly as a real card
// would produce it.
class PH_API PhMockRfidProvider : public PhRfidProvider {
public:
  static constexpr const char *kName = "mock";
  static constexpr const char *kReaderA = "virtual0";
  static constexpr const char *kReaderB = "virtual1";

  // The form PhRfidServer and nodes use ("mock:virtual0").
  static std::string qualifiedId(const std::string &localId);

  PhMockRfidProvider();
  ~PhMockRfidProvider() override;

  std::string name() const override;
  std::vector<PhRfidReaderInfo> listReaders() const override;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id) override;

  // ── Simulation hooks (local reader ids) ────────────────────────────────
  // Put a tag in the field. `memory` seeds the block storage; a tag whose
  // layout is zeroed exposes none.
  void presentTag(const std::string &localId, const PhRfidTag &tag,
                  const std::string &memory = {});
  void removeTag(const std::string &localId);
  // Block storage as it stands, so a test can see what a write landed on.
  std::string memory(const std::string &localId) const;
  // The key the last memory access presented, so a test can see that the
  // resolved secret -- and not the name -- reached the provider.
  PhRfidKeyBytes lastKey(const std::string &localId) const;

  // Shared reader state, referenced by the handles this provider hands out.
  // Public so those handles can hold it; opaque (defined in the .cpp).
  struct State;

private:
  std::shared_ptr<State> _state;
};
