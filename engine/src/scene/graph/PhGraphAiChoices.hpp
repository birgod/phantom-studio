#pragma once

#include "PhAiChoices.hpp"
#include "PhApi.hpp"
#include <string>

class PhGraphNode;

// A graph node's model dropdown (options_method). The list arrives later
// (phAiModelChoices); when it does, the node's graph publishes its objects
// again, which is how a dropdown is handed new choices.
PH_API std::string phGraphModelChoices(const PhGraphNode &node,
                                       const std::string &provider,
                                       const std::string &current);
