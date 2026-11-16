#pragma once

#include <scene/graph/nodes/ai/PhChatModelNode.hpp>

// The Claude API's models, for an LLM, Vision or Agent node.
class PhClaudeModelNode : public PhProviderChatModelNode {
public:
  PhClaudeModelNode();
};

// Claude Code, the CLI: an agent of its own, for an Agent node (or one turn
// of it, for an LLM node).
class PhClaudeCodeModelNode : public PhProviderChatModelNode {
public:
  PhClaudeCodeModelNode();
};
