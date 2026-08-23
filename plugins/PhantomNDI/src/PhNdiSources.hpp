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

// Drop receivers nobody holds anymore.
void collect();

// End discovery. ⚠️ Called once, just before the module is unmapped, and after
// every receiver is gone: the finder owns a thread inside the SDK, and a
// thread whose code has been unmapped is a crash with no stack.
void shutdown();

} // namespace PhNdiSources
