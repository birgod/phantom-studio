#include "graph/PhNewGraphFile.hpp"

#include "graph/PhAbsentGraphNode.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <memory>
#include <utility>

PhNewGraphFile::PhNewGraphFile(const std::string &family) {
  _graph.setFamily(family);
}

PhGraphNode &PhNewGraphFile::add(const std::string &type,
                                 const PhVector2f &position) {
  PhGraphNode *node = _graph.createNode(type);
  if (!node) {
    PhArchive absent = PhArchive::object();
    absent["__type"] = type;
    node = _graph.addNode(std::make_shared<PhAbsentGraphNode>(absent));
  }
  node->setPosition(position);
  return *node;
}

void PhNewGraphFile::connect(PhGraphNode &from, const std::string &output,
                             PhGraphNode &to, const std::string &input) {
  // What stands for a node has the pins that are wired. The node has the rest,
  // and knows what each is of.
  PhGraphPort *out = from.findOutput(output);
  if (!out && dynamic_cast<PhAbsentGraphNode *>(&from))
    out = from.addOutput(output);
  PhGraphPort *in = to.findInput(input);
  if (!in && dynamic_cast<PhAbsentGraphNode *>(&to))
    in = to.addInput(input);
  _graph.connect(out, in);
}

std::string PhNewGraphFile::text() const {
  PhArchive file = PhGraphArchive::saveGraph(_graph);
  file.remove("execution");
  // As PhArchiveFile::write stamps every project file.
  file[PhArchiveFile::VersionKey] = PhArchive(PhArchiveFile::FormatVersion);
  return file.dump(PhArchive::Format::YAML);
}
