#include "graph/nodes/text/PhFormatTextNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhFormatTextNode::Impl {
  std::string format;
  PhTextEncoding encode = PhTextEncoding::None;
};

PhFormatTextNode::PhFormatTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Format Text");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addOutput("text", "string");
}

PhFormatTextNode::~PhFormatTextNode() = default;

const std::string &PhFormatTextNode::format() const { return _impl->format; }
void PhFormatTextNode::setFormat(const std::string &format) {
  if (_impl->format == format)
    return;
  _impl->format = format;
  syncHoles({_impl->format});
  notifyPropertyChanged("format");
}
PhTextEncoding PhFormatTextNode::encode() const { return _impl->encode; }
void PhFormatTextNode::setEncode(PhTextEncoding encode) {
  if (_impl->encode == encode)
    return;
  _impl->encode = encode;
  notifyPropertyChanged("encode");
}

void PhFormatTextNode::process() {
  findOutput("text")->setValue(filled(_impl->format, _impl->encode));
}

PH_REGISTRATION {
  PhType<PhFormatTextNode>("FormatTextNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Text")
      .type_meta(PhMeta::Label, "Format Text")
      .property("format", &PhFormatTextNode::format,
                &PhFormatTextNode::setFormat)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::TextTemplate)
      .meta(PhMeta::Description,
            "The text. {{name}} is the value of an input of that name, which "
            "appears as it is written; {{order.customer.name}} is a part of "
            "one.")
      .property("encode", &PhFormatTextNode::encode,
                &PhFormatTextNode::setEncode)
      .meta(PhMeta::Description,
            "How each value is written: Url percent-encodes it, for a URL; "
            "Json writes it as a JSON value, or as escaped text inside "
            "quotes, for a body to send; Html escapes it and makes its line "
            "breaks <br>, for a mail's HTML.");
}
