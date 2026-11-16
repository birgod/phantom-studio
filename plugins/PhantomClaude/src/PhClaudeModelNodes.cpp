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
      .base_class<PhProviderChatModelNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Claude Model"))
      .type_meta(PhMeta::Description,
                 "The Claude API: wire `model` to an LLM, Vision or Agent "
                 "node.");
  phRegisterChatModelName(claude);
  phRegisterChatSampling(claude);

  PhType<PhClaudeCodeModelNode> code("ClaudeCodeModelNode");
  code.module("Claude")
      .constructor<>()
      .base_class<PhProviderChatModelNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Claude Code"))
      .type_meta(PhMeta::Description,
                 "Claude Code, the CLI, with its own login and tools: wire "
                 "`model` to an Agent or LLM node.");
  phRegisterChatModelName(code);
}
