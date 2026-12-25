#include "graph/nodes/graph/PhCommentNode.hpp"

#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

PhCommentNode::PhCommentNode() {
  setName("Comment");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
}

void PhCommentNode::setText(const std::string &text) {
  if (_text == text)
    return;
  _text = text;
  notifyPropertyChanged("text");
}

PH_REGISTRATION {
  PhType<PhCommentNode>("CommentNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Graph")
      .typeMeta(PhMeta::GraphFamily, "*")
      .typeMeta(PhMeta::Description,
                "Words on the canvas, for whoever reads the graph. It does "
                "nothing.")
      .property("text", &PhCommentNode::text, &PhCommentNode::setText)
      .meta(PhMeta::Widget, "multiline");
}
