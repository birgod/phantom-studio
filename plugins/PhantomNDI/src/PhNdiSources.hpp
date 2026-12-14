#pragma once

#include <memory>
#include <string>
#include <vector>

class PhNdiReceiver;

// Discovery and receiver sharing, in one place.
//
// Two jobs that have to live together: what is on the network, and who is
// already receiving it.
//
// **Nothing here blocks.** NDI discovery is asynchronous -- the finder learns
// about sources in the background and is asked what it knows so far -- so a
// finder is kept alive and polled with no wait. Creating one per question and
// waiting for it (which is what the SDK examples do) costs half a second per
// call, and both callers here are on threads that must not stop: the property
// panel builds its dropdown on the GUI thread, and a texture asks for frames on
// the render path.
namespace PhNdiSources {

// Stream names visible right now. Empty early on means "not yet", not "none".
std::vector<std::string> available();

// The receiver for `name` (empty = the first source found), created on the
// first ask and shared by every later one. Null when the runtime is
// unavailable or nothing matching has been discovered *yet* -- asking again a
// moment later is the intended response, and is cheap.
//
// Lifetime is the shared_ptr's: the receiver closes when the last holder lets
// go, so a source that stops being used stops costing bandwidth.
std::shared_ptr<PhNdiReceiver> acquire(const std::string &name);

// What discovery says about a receiver's connection right now: where it lists
// `name` (empty when it does not), and whether it lists another source at
// `url`. Never starts discovery: after shutdown() it knows nothing.
//
// ⚠️ This is the only way to tell that a receiver is showing the wrong stream.
// When a sender comes back on another port and a second sender has taken the
// old one, the SDK reconnects to the old address and stays there: the second
// sender's picture, for as long as it runs, while NDIlib_recv_get_source_name
// goes on naming the first. Measured: 3 runs in 4, with or without the address.
struct Placement {
  std::string listedAt;
  bool urlTakenByAnother = false;
};
Placement placement(const std::string &name, const std::string &url);

// Drop receivers nobody holds anymore.
void collect();

// End discovery. ⚠️ Called once, just before the module is unmapped, and after
// every receiver is gone: the finder owns a thread inside the SDK, and a
// thread whose code has been unmapped is a crash with no stack.
void shutdown();

} // namespace PhNdiSources
