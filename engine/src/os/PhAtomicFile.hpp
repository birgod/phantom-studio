#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>

// Replace the file at `path` (virtual prefixes resolve) with `data`, so that a
// crash or a power cut at any moment leaves either the old file or the new one
// whole -- never an empty or torn one.
//
// Written to a sibling temporary file, flushed to the disk, then renamed over
// the target. A plain truncate-and-write is not enough on a machine whose power
// is cut: NTFS (and ext4 without data journaling) journal the file's size but
// not its contents, so a file written seconds before comes back empty or full
// of zero bytes. That lost an installation's session, and with it the scenes
// it opens at boot.
//
// `text` writes line ends the way a text-mode stream does on this platform
// (CRLF on Windows), which is what the files written with PhFile::Text have.
PH_API bool phWriteFileAtomically(const std::string &path,
                                  std::string_view data, bool text = false);
