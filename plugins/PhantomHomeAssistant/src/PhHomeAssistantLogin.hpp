#pragma once

#include <network/PhOAuth2.hpp>
#include "PhHomeAssistant.hpp"

#include <chrono>
#include <stop_token>
#include <string>

class PhWebSocket;

// Where a Home Assistant is, and how its certificate is checked.
struct PhHomeAssistantServer {
  PhHomeAssistantAddress address;
  bool verifyCertificate = true;
  std::string caFile; // a path on this machine, or empty

  void prepare(PhWebSocket &socket) const;
  // As the engine signs a person in to it: it knows no apps, only addresses.
  PhOAuth2Client client() const;
};

enum class PhHomeAssistantLogin {
  Taken,
  Refused,       // the token
  NotConnected,  // the socket says why
  NotUnderstood, // it is something else
};
// Connects `socket` and shows the token. `version` is Home Assistant's, when it
// said so.
PhHomeAssistantLogin phHomeAssistantLogin(PhWebSocket &socket,
                                          const PhHomeAssistantServer &server,
                                          const std::string &token,
                                          std::string &version);

// A token that lasts, for the one of a person's sign-in, which is over after
// this. `name` is what Home Assistant lists it as; it takes a name only once.
// Empty, with why, when there is none.
std::string phHomeAssistantLastingToken(const PhHomeAssistantServer &server,
                                        const PhOAuth2Token &signedIn,
                                        const std::string &name,
                                        std::stop_token stop, std::string &why);
