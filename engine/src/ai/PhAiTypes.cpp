#include "PhAiTypes.hpp"

const char *phAiRoleName(PhAiRole role) {
  switch (role) {
  case PhAiRole::System:
    return "system";
  case PhAiRole::User:
    return "user";
  case PhAiRole::Assistant:
    return "assistant";
  case PhAiRole::Tool:
    return "tool";
  }
  return "user";
}

PhAiRole phAiRoleFromName(const std::string &name) {
  if (name == "system")
    return PhAiRole::System;
  if (name == "assistant")
    return PhAiRole::Assistant;
  if (name == "tool")
    return PhAiRole::Tool;
  return PhAiRole::User;
}
