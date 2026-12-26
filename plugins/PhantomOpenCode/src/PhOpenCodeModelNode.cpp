#include "PhOpenCodeModelNode.hpp"

#include <reflection/PhReflection.hpp>

PhOpenCodeModelNode::PhOpenCodeModelNode()
    : PhProviderChatModelNode("opencode") {
  setName("OpenCode");
}

PH_REGISTRATION {
  PhType<PhOpenCodeModelNode> node("OpenCodeModelNode");
  node.module("OpenCode")
      .constructor<>()
      .base<PhProviderChatModelNode>()
      .typeMeta(PhMeta::Category, "AI")
      .typeMeta(PhMeta::Label, "OpenCode")
      .typeMeta(PhMeta::Description,
                "OpenCode, the CLI, with its own login and any model it "
                "reaches: wire `model` to an Agent, LLM or Vision node.");
  phRegisterChatModelName(node);
}
