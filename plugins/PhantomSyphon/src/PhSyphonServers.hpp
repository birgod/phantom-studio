#pragma once

#include <string>
#include <vector>

// The servers on this computer, as Syphon's directory lists them.
//
// The directory learns of servers by distributed notifications, which are
// delivered on the main thread's run loop: the editor's event loop runs it, and
// a process that never does (a test) sees no server but its own until it does.
namespace PhSyphonServers {

// How a server is told apart: by its own name and by its application's, since
// a name alone is often empty or the same in two applications.
struct Server {
  std::string name;
  std::string appName;
  std::string uuid;

  // "App - Name", or whichever of the two is not empty: what a user picks a
  // server by, and what PhSyphonTextureResource stores.
  std::string displayName() const;
  // Whether `selection` -- a display name, or a server name on its own -- is
  // this server. Empty matches any.
  bool matches(const std::string &selection) const;
};

// The servers right now, in the order they were announced. Any thread.
std::vector<Server> available();

} // namespace PhSyphonServers

#ifdef __OBJC__
@class NSDictionary;
namespace PhSyphonServers {
// A server as the directory describes it.
Server fromDescription(NSDictionary *description);
} // namespace PhSyphonServers
#endif
