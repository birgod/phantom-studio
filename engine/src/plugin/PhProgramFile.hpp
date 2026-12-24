#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <vector>

// A picture of a program's icon at one size, as an .ico file holds it.
struct PhProgramIcon {
  int size = 0; // its side, in pixels
  std::vector<uint8_t> bytes;
};

// The icon in `file`: an .ico as it is, any other picture the engine reads at
// the sizes Windows asks for, fitted into a square. Empty with the reason in
// `error` when it cannot be read.
PH_API std::vector<PhProgramIcon> phReadProgramIcon(const std::string &file,
                                                    std::string &error);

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