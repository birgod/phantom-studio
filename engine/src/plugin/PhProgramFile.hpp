#pragma once

#include "os/PhPackKey.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// A picture of a program's icon at one size, as an .ico file holds it.
struct PhProgramIcon {
  int size = 0; // its side, in pixels
  std::vector<uint8_t> bytes;
};

// The icon in `file`: an .ico as it is, any other picture the engine reads at
// the sizes systems ask for up to `largest`, fitted into a square. Empty with
// the reason in `error` when it cannot be read. An .ico has none over 256.
PH_API std::vector<PhProgramIcon> phReadProgramIcon(const std::string &file,
                                                    std::string &error,
                                                    int largest = 256);

struct PhProgramLook {
  std::string name;
  std::string company;
  std::string version; // "1.2.3": what Explorer shows, and its numbers
  std::vector<PhProgramIcon> icon; // empty: the one it has
};

// Makes `file`, a copy of the runtime's program, one of its own: its icon,
// what the system shows of it, and no console opening with it. Before it is
// signed: a signature is of the bytes as they were. Windows only, where these
// are in the program itself; elsewhere nothing is done. Returns the reason
// when it could not be, empty otherwise.
PH_API std::string phDressProgram(const std::string &file,
                                  const PhProgramLook &look);

// Where a program keeps the key of the pack beside it: empty in the runtime,
// found by its mark in the copy an export makes of that, and filled there. The
// program has one, constant and volatile, so that what is read is what is in
// the file and not what it was compiled with.
//
// The key is scrambled, so that nobody comes across it by looking for one. Who
// takes the program apart finds it: it is what the program itself reads.
struct PhProgramKeySlot {
  uint8_t mark[16] = {0x68, 0x4E, 0xF7, 0xB5, 0x54, 0xF7, 0xBC, 0x2F,
                      0x0F, 0xA2, 0x78, 0xEE, 0xAC, 0xEF, 0xAE, 0xA4};
  uint8_t mask[32] = {}; // all 0: there is no key
  uint8_t key[32] = {};  // with the mask over it

  std::optional<PhPackKey> read() const volatile {
    PhPackKey found;
    bool isThere = false;
    for (size_t i = 0; i < found.bytes.size(); ++i) {
      const uint8_t hidden = mask[i];
      isThere = isThere || hidden != 0;
      found.bytes[i] = static_cast<uint8_t>(key[i] ^ hidden);
    }
    return isThere ? std::optional(found) : std::nullopt;
  }
};

// Puts a key into that place in `file`, a copy of the runtime's program that
// has none yet. Before it is signed for others; on macOS it gets the signature
// of nobody in particular, without which it would not run at all. Returns the
// reason when it could not be done, empty otherwise.
PH_API std::string phPutKeyInProgram(const std::string &file,
                                     const PhPackKey &key);