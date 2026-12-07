#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <map>
#include <optional>
#include <string>

// Secrets of this machine (a database's password, a webhook's key), by the
// name an asset gives: the asset is committed with the project and names one;
// the secret itself never leaves this file.
class PH_API PhCredentialSettings : public PhSettings {
public:
  std::map<std::string, std::string> secrets;
};

// The secret called `name`: given at launch (PhEngineConfig) first, then this
// machine's settings. Null when neither has it, or with no engine.
PH_API std::optional<std::string> phSecret(const std::string &name);
// Keeps `value` as this machine's secret `name` (a sign-in's refresh token),
// saved with the user's settings. Any thread: written on the main thread,
// so phSecret() says it only after that.
PH_API void phSetSecret(const std::string &name, const std::string &value);
// What an asset says when phSecret(name) has nothing: where to give it.
PH_API std::string phNoSecretMessage(const std::string &name);
