#pragma once

#include "common/PhEditorApi.hpp"
#include <resource/control/PhCueGridResource.hpp>

#include <string>

// What the Cue Grid panel does to a layout, and nothing else. False when it
// changed nothing.
namespace PhCueGridEdits {

// Named after its place, or as `name` says; before `at`, or last when that is
// out of range. The place it got.
PH_EDITOR_API int addTrack(PhCueLayout &layout, int at = -1,
                           const std::string &name = {});
PH_EDITOR_API int addRow(PhCueLayout &layout, int at = -1,
                         const std::string &name = {});
// Right after the row, under a name of its own.
PH_EDITOR_API int duplicateRow(PhCueLayout &layout, int row);
PH_EDITOR_API bool removeTrack(PhCueLayout &layout, int track);
PH_EDITOR_API bool removeRow(PhCueLayout &layout, int row);
PH_EDITOR_API bool moveTrack(PhCueLayout &layout, int from, int to);
PH_EDITOR_API bool moveRow(PhCueLayout &layout, int from, int to);

PH_EDITOR_API bool renameTrack(PhCueLayout &layout, int track,
                               const std::string &name);
// What is followed by it by its name is followed by it still.
PH_EDITOR_API bool renameRow(PhCueLayout &layout, int row,
                             const std::string &name);

// Null out of range.
PH_EDITOR_API PhCueCell *cellAt(PhCueLayout &layout, int track, int row);
PH_EDITOR_API bool setCell(PhCueLayout &layout, int track, int row,
                           PhCueCell cell);
// What was where it goes comes back to where it was; a copy replaces it.
PH_EDITOR_API bool moveCell(PhCueLayout &layout, int fromTrack, int fromRow,
                            int toTrack, int toRow, bool copy);

} // namespace PhCueGridEdits
