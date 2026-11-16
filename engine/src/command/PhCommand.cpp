#include "command/PhCommand.hpp"

#include "reflection/PhReflection.hpp"

// Commands are the engine's editing operations: each does the work and knows
// how to take it back. They are reflected so the whole set can be listed and
// run by name -- by the editor, by a script, by an agent -- which is why a new
// command needs no tool and no central list, only its own registration.
PH_REGISTRATION { PhType<PhCommand>("Command").module("Command"); }
