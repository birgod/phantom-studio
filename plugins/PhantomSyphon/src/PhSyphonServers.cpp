#include "PhSyphonServers.hpp"

#import <Syphon/SyphonServerDirectory.h>

namespace {

std::string toString(id value) {
  if (![value isKindOfClass:[NSString class]])
    return {};
  const char *utf8 = [(NSString *)value UTF8String];
  return utf8 ? utf8 : "";
}

} // namespace

std::string PhSyphonServers::Server::displayName() const {
  if (appName.empty())
    return name;
  if (name.empty())
    return appName;
  return appName + " - " + name;
}

bool PhSyphonServers::Server::matches(const std::string &selection) const {
  return selection.empty() || selection == displayName() || selection == name;
}

PhSyphonServers::Server
PhSyphonServers::fromDescription(NSDictionary *description) {
  return {toString(description[SyphonServerDescriptionNameKey]),
          toString(description[SyphonServerDescriptionAppNameKey]),
          toString(description[SyphonServerDescriptionUUIDKey])};
}

std::vector<PhSyphonServers::Server> PhSyphonServers::available() {
  std::vector<Server> result;
  // Any thread, so possibly one with nowhere for Objective-C's temporaries to
  // go.
  @autoreleasepool {
    for (NSDictionary *description in
         [[SyphonServerDirectory sharedDirectory] servers]) {
      result.push_back(fromDescription(description));
    }
  }
  return result;
}
