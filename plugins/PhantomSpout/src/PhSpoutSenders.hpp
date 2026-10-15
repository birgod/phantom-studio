#pragma once

#include <string>
#include <vector>

// The senders on this computer, as Spout lists them in shared memory.
//
// Unlike NDI there is no discovery to keep running: the list is a shared
// memory map every sender writes its name into, so reading it is cheap and
// never waits, and nothing has to be shut down before the module unloads.
namespace PhSpoutSenders {

// Sender names right now, sorted. Any thread.
std::vector<std::string> available();

} // namespace PhSpoutSenders
