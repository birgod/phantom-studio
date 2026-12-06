#include "scene/graph/nodes/network/PhReadMailNode.hpp"

#include "network/PhMimeMessage.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

PhReadMailNode::PhReadMailNode() {
  setName("Read Mail");
  addInput("raw", "string");
  addOutput("from", "string");
  addOutput("subject", "string");
  addOutput("text", "string");
  addOutput("data", "string");
}

void PhReadMailNode::process() {
  const PhVariant raw = findInput("raw")->value();
  if (!raw.isString() || raw.toString().empty()) {
    for (const char *name : {"from", "subject", "text", "data"})
      findOutput(name)->setValue(PhVariant(std::string()));
    return;
  }
  const PhMailMessage message = phReadMime(raw.toString());
  findOutput("from")->setValue(PhVariant(message.from.address));
  findOutput("subject")->setValue(PhVariant(message.subject));
  findOutput("text")->setValue(PhVariant(message.text));
  findOutput("data")->setValue(PhVariant(phMailJson(message)));
}

PH_REGISTRATION {
  PhType<PhReadMailNode>("ReadMailNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("Read Mail"))
      .type_meta(PhMeta::Description,
                 "Reads a mail as it travels (MIME) -- the email field a "
                 "service like SendGrid's Inbound Parse posts to a webhook -- "
                 "into the JSON a Mail Receive gives: from, subject, text "
                 "and the whole as data.");
}
