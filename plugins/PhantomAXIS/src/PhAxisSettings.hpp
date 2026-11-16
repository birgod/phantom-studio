#pragma once

#include <settings/PhSettings.hpp>

#include <map>
#include <string>

// Where AXIS cameras' passwords live.
//
// A camera asset names its host and user; the password is here, under
// "user@host" (or "host", for any user). Projects are committed, so a password
// held by the asset would be a password in the repository -- this section is
// User scope, so it stays out of every committed file.
class PhAxisSettings : public PhSettings {
public:
  std::map<std::string, std::string> passwords;
};
