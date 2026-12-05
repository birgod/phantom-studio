#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <map>
#include <optional>
#include <string>

// Database passwords of this machine, by the name a Database asset gives its
// credential: the asset is committed with the project and names one; the
// password itself never leaves this file.
class PH_API PhDatabaseSettings : public PhSettings {
public:
  std::map<std::string, std::string> passwords;
};

// The password called `credential`: given at launch (PhEngineConfig) first,
// then this machine's settings. Null when neither has it.
PH_API std::optional<std::string>
phDatabasePassword(const std::string &credential);
