#include "scene/graph/nodes/network/PhPackBinaryNode.hpp"

#include "core/PhTensor.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "network/PhBinaryFormat.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <array>
#include <charconv>
#include <cstring>

namespace {

constexpr const char *kDefaultFormat =
    "<i{count} [f{x} f{z} f{radius} i{zone}]";

// One element of a table, whatever it holds, as a number.
double elementOf(const PhTensor &table, int64_t at) {
  const uint8_t *bytes = table.data();
  if (!bytes)
    return 0.0;
  switch (table.dtype()) {
  case PhTensorDType::Float32:
    return table.floatData()[at];
  case PhTensorDType::Float64:
    return table.doubleData()[at];
  case PhTensorDType::Int64: {
    int64_t v;
    std::memcpy(&v, bytes + at * 8, 8);
    return static_cast<double>(v);
  }
  case PhTensorDType::Int32: {
    int32_t v;
    std::memcpy(&v, bytes + at * 4, 4);
    return v;
  }
  case PhTensorDType::UInt8:
  case PhTensorDType::Bool:
    return bytes[at];
  default:
    return 0.0;
  }
}

std::optional<double> numberIn(const PhGraphPort *port) {
  if (!port)
    return std::nullopt;
  const PhVariant value = port->value();
  if (!value.isValid())
    return 0.0;
  return value.toDouble();
}

} // namespace

struct PhPackBinaryNode::Impl {
  std::string format = kDefaultFormat;
  PhBinaryFormat parsed;
  std::string parseError;
  bool parsedNow = false;
  uint64_t seenPack = 0;

  void reparse() {
    parseError.clear();
    parsed = PhBinaryFormat();
    if (!parsed.parse(format, &parseError) && parseError.empty())
      parseError = "Not a format";
    parsedNow = true;
  }
};

PhPackBinaryNode::PhPackBinaryNode() : _impl(std::make_unique<Impl>()) {
  setName("Pack Binary");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addExecInput("pack");
  addInput("frame", "objectFrame");
  addInput("rows", "tensor");
  addInput("a", "number");
  addInput("b", "number");
  addInput("c", "number");
  addInput("d", "number");
  addInput("text", "string");
  addOutput("data", "string");
  addOutput("size", "number");
  addOutput("error", "string");
  addExecOutput("packed");
  addExecOutput("failed");
}

PhPackBinaryNode::~PhPackBinaryNode() = default;

const std::string &PhPackBinaryNode::getFormat() const { return _impl->format; }

void PhPackBinaryNode::setFormat(const std::string &format) {
  if (_impl->format == format)
    return;
  _impl->format = format;
  _impl->parsedNow = false;
  notifyPropertyChanged("format");
}

void PhPackBinaryNode::onStart() {
  _impl->parsedNow = false;
  if (const PhGraphPort *pack = findInput("pack"))
    _impl->seenPack = pack->revision();
}

void PhPackBinaryNode::process() {
  // With something to say when, only then.
  if (wiredInto("pack")) {
    const uint64_t now = findInput("pack")->revision();
    if (now == _impl->seenPack)
      return;
    _impl->seenPack = now;
  }
  if (!_impl->parsedNow)
    _impl->reparse();

  const auto fail = [&](const std::string &why) {
    findOutput("error")->setValue(why);
    trigger("failed");
  };
  if (!_impl->parseError.empty()) {
    fail(_impl->parseError);
    return;
  }

  const auto frame = findInput("frame")->value().getAs<PhObjectFrame>();
  const auto table = findInput("rows")->value().getAs<PhTensor>();
  const bool hasTable =
      !frame && table && table->rank() >= 1 && table->dim(0) > 0;
  const int64_t columns =
      hasTable ? (table->rank() >= 2 ? table->dim(1) : 1) : 0;

  PhBinaryFormat::Source source;
  source.rows = frame ? frame->objects.size()
                      : (hasTable ? static_cast<size_t>(table->dim(0)) : 0);
  const std::string text = findInput("text")->value().toString();
  const auto inputs = std::array{findInput("a"), findInput("b"), findInput("c"),
                                 findInput("d")};
  source.value = [&](std::string_view name) -> std::optional<PhBinaryValue> {
    if (name == "count")
      return static_cast<double>(source.rows);
    if (name == "sequence")
      return frame ? static_cast<double>(frame->stamp.sequence) : 0.0;
    if (name == "time")
      return frame ? static_cast<double>(frame->stamp.hostTimeNs) / 1e9 : 0.0;
    if (name == "text")
      return text;
    if (name.size() == 1 && name[0] >= 'a' && name[0] <= 'd')
      if (const auto n = numberIn(inputs[name[0] - 'a']))
        return *n;
    return std::nullopt;
  };
  source.rowValue = [&](size_t row,
                        std::string_view name) -> std::optional<PhBinaryValue> {
    if (name == "index")
      return static_cast<double>(row);
    if (frame) {
      if (const auto v = phTrackedObjectValue(frame->objects[row], name))
        return *v;
      return std::nullopt;
    }
    if (hasTable) {
      int64_t column = -1;
      const auto [p, ec] =
          std::from_chars(name.data(), name.data() + name.size(), column);
      if (ec == std::errc() && p == name.data() + name.size() && column >= 0 &&
          column < columns)
        return elementOf(*table, static_cast<int64_t>(row) * columns + column);
    }
    return std::nullopt;
  };

  std::string bytes;
  std::string why;
  if (!_impl->parsed.pack(source, bytes, &why)) {
    fail(why);
    return;
  }
  findOutput("size")->setValue(static_cast<double>(bytes.size()));
  findOutput("error")->setValue(std::string());
  findOutput("data")->setValue(std::move(bytes));
  trigger("packed");
}

PH_REGISTRATION {
  PhType<PhPackBinaryNode>("PackBinaryNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("Pack Binary"))
      .property(
          "format", [](const PhPackBinaryNode &n) { return n.getFormat(); },
          [](PhPackBinaryNode &n, const std::string &v) { n.setFormat(v); })
      .meta(PhMeta::Description,
            "The bytes, the way Python's struct writes them: < > byte order; "
            "b B h H i I q Q f d ? types; x 4x padding; s s16 text; [ ] once "
            "a row. Each type takes {name}, a number or \"text\". Names: "
            "count sequence time a b c d text, and in [ ] index and an "
            "object's id x y z vx vz width depth height radius motion seen "
            "age zone u v dwell dwelling score yaw, or a table's 0 1 2 ...");
}
