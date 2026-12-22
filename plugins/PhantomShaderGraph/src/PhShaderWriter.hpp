#pragma once

#include <graph/PhShaderGraphCompiler.hpp>

#include <array>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

class PhGraph;
class PhGraphNode;
class PhGraphPort;
class PhShaderNode;
class PhShaderOutputNode;

// Writes a shader graph as HLSL: the nodes its output is made of, each after
// those it reads, one variable an output.
class PhShaderWriter {
public:
  explicit PhShaderWriter(const PhGraph &graph);

  // The whole shader. Its nodes are named by the ids they have in `graph`.
  PhShaderGraphCompiler::Source run();

  // ---- for a node writing itself (PhShaderNode::write)

  // An input as `width` numbers: an expression to use as often as one likes.
  std::string input(const std::string &name, int width);
  bool wired(const std::string &name) const;
  // The input "uv", or where the pixel is when nothing is wired into it.
  std::string uv();
  // How wide the widest of these is: what a node of floatN pins works in.
  int widest(std::initializer_list<const char *> names);
  // Sets an output, `width` numbers wide.
  void set(const std::string &output, int width, const std::string &expression);
  // A line before it.
  void line(const std::string &code);
  // A name for a variable of the node's own.
  std::string local(const std::string &name) const;

  // A value the graph's users set (PhShaderGraphParameter), as an expression as
  // wide as its type. The same name twice is the same value.
  std::string parameter(const std::string &name, const std::string &type,
                        const std::string &description,
                        std::array<float, 4> value);
  // A texture they set: its slot, for the functions of
  // shader_graph.hlsli; -1 when there is no room.
  int texture(const std::string &name, const std::string &description);
  void usesTime() { _source.program.usesTime = true; }
  // The layer's picture at `uv`, an expression; where the pixel is when empty.
  std::string picture(const std::string &uv);
  // For code that reads phPicture itself.
  void usesPicture() { _source.program.usesPicture = true; }

  // Something is wrong at the node being written.
  void fail(const std::string &message);

private:
  struct Value {
    std::string expression;
    int width = 1;
  };

  const PhGraphPort *sourceOf(const PhGraphPort &input) const;
  Value read(const std::string &name);
  bool visit(const PhShaderNode &node);
  bool belongs(const PhGraphNode &node) const;
  void failAt(const std::string &node, const std::string &message);
  const PhShaderOutputNode *findOutput();
  std::string assemble() const;

  const PhGraph &_graph;
  PhShaderGraphCompiler::Source _source;
  std::string _body;

  enum class Mark { Writing, Written };
  std::unordered_map<const PhShaderNode *, Mark> _marks;
  std::unordered_map<const PhGraphPort *, const PhGraphPort *> _wires;
  std::unordered_map<const PhGraphPort *, Value> _outputs;
  const PhShaderNode *_node = nullptr;
  size_t _index = 0; // the node's, for its variables' names
};

// An expression of `from` numbers as one of `to`: a single number fills all, a
// longer one is cut, a shorter one is filled as a colour is (0, 0, 0, 1).
std::string phShaderConvert(const std::string &expression, int from, int to);
// Numbers as HLSL has them.
std::string phShaderLiteral(const std::array<float, 4> &value, int width);
// Its width, for a pin's or a parameter's type; 4 for a colour.
int phShaderWidth(const std::string &type);
