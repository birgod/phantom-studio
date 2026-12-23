#include "PhClaudeModelNodes.hpp"

#include <reflection/PhReflection.hpp>

PhClaudeModelNode::PhClaudeModelNode() : PhProviderChatModelNode("claude") {
  setName("Claude Model");
}

PhClaudeCodeModelNode::PhClaudeCodeModelNode()
    : PhProviderChatModelNode("claude-code") {
  setName("Claude Code");
}

PH_REGISTRATION {
  PhType<PhClaudeModelNode> claude("ClaudeModelNode");
  claude.module("Claude")
      .constructor<>()
      .base<PhProviderChatModelNode>()
      .typeMeta(PhMeta::Category, "AI")
      .typeMeta(PhMeta::Label, "Claude Model")
      .typeMeta(PhMeta::Description,
                "The Claude API: wire `model` to an LLM, Vision or Agent "
                "node.");
  phRegisterChatModelName(claude);
  // No temperature: the API takes no sampling parameters.
  phRegisterChatReplyLength(claude);

  PhType<PhClaudeCodeModelNode> code("ClaudeCodeModelNode");
  code.module("Claude")
      .constructor<>()
      .base<PhProviderChatModelNode>()
      .typeMeta(PhMeta::Category, "AI")
      .typeMeta(PhMeta::Label, "Claude Code")
      .typeMeta(PhMeta::Description,
                "Claude Code, the CLI, with its own login and tools: wire "
                "`model` to an Agent or LLM node.");
  phRegisterChatModelName(code);
}
