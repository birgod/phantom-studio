#pragma once

#include <graph/PhShaderGraphCompiler.hpp>

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class PhGraph;
class PhGraphContainer;
class PhGraphNode;
class PhGraphPort;
class PhVariant;
class PhShaderNode;
class PhShaderOutputNode;
class PhShaderParticleOutputNode;
class PhShaderPreviewNode;
struct PhShaderCode;

// Writes a shader graph as HLSL: the nodes its output is made of, each after
// those it reads, one variable an output.
//
// A picture on a wire (a "texture2d" pin) is what other shaders drew before:
// the node it comes from writes those (PhShaderNode::drawPicture), once however
// many read it. A node that a shader and one of those before it both read is
// written in each.
//
// A Group is only a frame around nodes: a wire goes through its edge to what is
// on the other side of it.
//
// Or it is what one of them drew a frame earlier (previous): then what drew it
// is written last, when all that may read it has been, so that it can be made
// of what it was itself.
class PhShaderWriter {
public:
  explicit PhShaderWriter(const PhGraph &graph);

  ~PhShaderWriter();

  // Has the shader show what is on an output of one of its nodes, wherever that
  // is in it (PhShaderGraphCompiler::Preview). Before run().
  void show(const PhGraphPort &output);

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

  // A value the graph's users set, as an expression as wide as its type. The
  // same name twice is the same value; what the first says nothing of -- its
  // range, its choices -- another may.
  std::string parameter(const PhShaderGraphParameter &asked);
  // A texture they set: its slot in the shader being written, for the functions
  // of shader_graph.hlsli; -1 when there is no room.
  int texture(const std::string &name, const std::string &description);
  // And a colour lookup table, for phGraphLookUp: a texture among those.
  int lut(const std::string &name, const std::string &description);
  void usesTime();
  // For the functions of shader_graph_surface.hlsli that ask where in the
  // picture the pixel is, and for those that ask how far what is behind it is.
  void usesView();
  void usesDepth();
  // For code that reads at.object or at.front.
  void usesObject();
  // Where the pixel is by the mesh's second texture coordinates, an expression.
  // What is on no mesh has only the one place, uv()'s.
  std::string secondUv();
  // And that which side is seen, which a light cannot tell: false, and said so
  // at the node, where there is none.
  bool usesSide();
  // For those that ask what is behind it looks like.
  void usesColor();
  // For phGraphThrough and phGraphScattering, which a surface ends with that
  // light goes through or into (PhShaderGraphProgram::transmits, scatters).
  void usesThrough();
  void usesScattering();
  // For code that reads the scene's light: false, and said so at the node,
  // where there is none. `what` it needs, for that.
  bool usesLight(const std::string &what);
  struct Level {
    // Which of its smaller copies, an expression; empty for the one that is as
    // fine as the pixels are, `bias` levels further (an expression, too).
    std::string level;
    std::string bias;
  };
  // That slot's texel at `uv`, an expression.
  std::string texel(int slot, const std::string &uv, const Level &from) const;
  std::string texel(int slot, const std::string &uv) const {
    return texel(slot, uv, {});
  }
  // The slot's names, as a call takes them.
  static std::string names(int slot);

  // Whether it is worked out for pixels, which have others beside them: how
  // things change from one to the next is known then. Not of a vertex, nor of a
  // particle, nor of a place in a solid.
  bool hasPixels() const;
  // What is being written says how far a vertex moves. There are no pixels
  // beside it, so nothing that asks how things change from one to the next; nor
  // a camera, for a shadow is that of all of them.
  bool inOffset() const;
  // Says so at the node, which needs `what`.
  void failInOffset(const std::string &what);
  // What is being written is worked out for each of the scene's lights: there
  // is a PhGraphLight `phLight`, and `phShaded`, the way the surface faces.
  bool inLight() const { return _inLight; }
  // For the output: the input of that name for each light, `width` 3, and all
  // of them added up, as a variable's name. `otherwise` it is with nothing
  // wired in, an expression that may read the two above; `normal` is phShaded.
  std::string sumOfLights(const std::string &name, const std::string &normal,
                          const std::string &otherwise);
  // The layer's picture at `uv`, an expression; where the pixel is when empty.
  std::string picture(const std::string &uv);
  // For code that reads phPicture itself.
  void usesPicture();

  // ---- pictures on wires

  // What PhShaderNode::drawPicture gives for the picture the layer shows, which
  // no pass draws.
  static constexpr int kLayerPicture = -1;
  // The picture on a "texture2d" input at `uv`, straight colour and alpha as
  // Picture has them: an expression. The layer's own when nothing is wired in.
  std::string sample(const std::string &name, const std::string &uv);
  // The pass that holds that picture, for code that reads it in a way of its
  // own; one that copies the layer's, when it is that. `mipmaps`: it is read
  // smaller, too.
  int passOf(const std::string &name, bool mipmaps);
  // Has the shader being written read a pass: the names of its texture and its
  // sampler, as a call takes them.
  std::string readPass(int pass);
  // Whether that picture is four numbers as they are (PhShaderGraphPass::data).
  bool holdsData(const std::string &name);
  // For drawPicture: the picture on that input as it was a frame earlier.
  int previous(const std::string &name);
  // And the one the node itself draws, as it was then.
  int previousOwn();

  struct Reach {
    // PhShaderGraphHistory::divisor.
    int divisor = 1;
    // How far back, and how many frames in each second of it.
    float seconds = 1.0f;
    float rate = 60.0f;
  };
  // For drawPicture: the picture on that input as it was at any moment of the
  // last while. Of several who ask for the same one there is one history, that
  // does for all of them.
  int history(const std::string &name, const Reach &reach);
  // Has the shader being written read it: what phGraphHistory takes first.
  std::string readHistory(int history);

  struct Target {
    // How many times smaller than the layer.
    int divisor = 1;
    // PhShaderGraphPass::data.
    bool data = false;
  };
  // Writes another shader, drawn before the one being written, and gives its
  // pass. `body` writes the node's code in it, which ends in a return of what
  // the pass is to hold (phGraphStore); input() and the rest are of that shader
  // while it runs.
  int draw(const Target &target, const std::function<void()> &body);

  // ---- code by hand

  // Puts `code`, the node's, into the shader being written; the namespace its
  // functions are in there. main() is phMain, and what argument `i` is with
  // nothing given is phOtherwise<i>().
  std::string addCode(const PhShaderCode &code);
  // Whether this kind of graph has any on its wires.
  bool hasPictures() const {
    return _source.program.shading == PhShaderGraphProgram::Shading::Layer;
  }
  // Sets `variable`, a Picture of shader_graph_layer.hlsli, to the picture on
  // that input. `mipmaps`: as passOf has it.
  void givePicture(const std::string &name, const std::string &variable,
                   bool mipmaps);

  // Something is wrong at the node being written.
  void fail(const std::string &message);

private:
  struct Value {
    std::string expression;
    int width = 1;
  };

  // A shader being written.
  struct Shader {
    std::string code; // written by hand, before main
    std::string body;
    PhShaderGraphReads reads;
    std::unordered_set<const PhShaderNode *> written;
    std::unordered_map<const PhGraphPort *, Value> outputs;
    size_t index = 0; // the node's, for its variables' names
  };

  // A picture that is read a frame later. Its pass has a number only once it is
  // written; until then it goes by kPrevious less its place in _kept, in what
  // drawPicture gives, and by that place in PhShaderGraphReads::previous.
  static constexpr int kPrevious = -2;
  struct Kept {
    // That asked, and its input; with none it is the node's own.
    const PhShaderNode *node = nullptr;
    std::string input;
    const PhGraphPort *source = nullptr;
    int pass = kLayerPicture; // none yet
    bool open = false;        // being written
    bool mipmaps = false;
  };

  // Of _source.program.histories, whose passes have no numbers until all are
  // written.
  struct Remembered {
    size_t kept = 0; // of _kept
    int divisor = 1;
    float seconds = 0.0f;
    float rate = 0.0f;
  };

  // Where what comes in on an input is from, past the edges of the groups
  // between them. All null when nothing comes in.
  struct From {
    // What it is an output of, or an input of a group that nothing is wired to:
    // its value then.
    const PhGraphPort *port = nullptr;
    const PhShaderNode *node = nullptr;
    // Neither: what is wrong, and where.
    const PhGraphNode *wrong = nullptr;
    const char *why = "";
    // How many numbers it is made into on the way, the last edge first.
    std::vector<int> widths;
  };
  void addWires(const PhGraphContainer &container);
  From sourceOf(const PhGraphPort &input) const;
  From sourceOf(const PhShaderNode &node, const std::string &input) const;
  Value read(const std::string &name);
  static Value constant(const PhVariant &value);
  bool visit(const PhShaderNode &node);
  bool visitInputs(const PhShaderNode &node);
  bool canWrite(const PhShaderNode &node);
  void begin(const PhShaderNode &node);
  int pictureOn(const std::string &name);
  int writeKept(size_t index);
  void writeAllKept();
  bool hasRoom() const;
  int slotOf(std::string_view type, const std::string &name,
             const std::string &description);
  bool usesBehind(bool PhShaderGraphReads::*what);
  bool goesByLight(const PhShaderNode &node,
                   std::unordered_set<const PhShaderNode *> &asked) const;
  void writeBefore(const PhShaderNode &node,
                   std::unordered_set<const PhShaderNode *> &done);
  void failRoom();
  // draw(), of code that is no node's.
  int drawShader(const Target &target, const std::function<void()> &body);
  bool belongs(const PhGraphNode &node) const;
  void failAt(const std::string &node, const std::string &message);
  const PhShaderOutputNode *findOutput();
  void writeParticles();
  std::string assembleParticles(
      const Shader &shader,
      const std::vector<const PhShaderParticleOutputNode *> &outputs) const;
  void writeOffset(const PhShaderOutputNode &output);
  std::string assembleOffset() const;
  void writeCutout(const PhShaderOutputNode &output);
  std::string assembleCutout() const;
  static std::string declareTextures(size_t count, const char *space);
  std::string assembleSolid(const Shader &shader) const;
  std::string materialBlock(const std::string &where) const;
  // `pass` it is, or none for the layer's own.
  std::string assemble(const Shader &shader,
                       const PhShaderGraphPass *pass) const;

  const PhGraph &_graph;
  std::unique_ptr<PhShaderPreviewNode> _shown;
  PhShaderGraphCompiler::Source _source;
  Shader *_shader = nullptr;
  std::vector<Shader> _passes; // those of _source.program.passes
  // What moves the vertices; no code when nothing does.
  Shader _offset;
  const char *_offsetInput = nullptr; // of the graph's output
  // What cuts holes into its shadow; no code when nothing does.
  Shader _cutout;
  // It asked for what there is not in a light's view of the mesh.
  bool _cutoutAsksMore = false;
  bool _inLight = false;
  // The nodes being written, or waiting for what they read to be, in whichever
  // shader: one that is come to again is in a loop.
  std::unordered_set<const PhShaderNode *> _open;
  std::unordered_map<const PhGraphPort *, const PhGraphPort *> _wires;
  std::unordered_map<const PhShaderNode *, int> _pictures;
  int _copy = kLayerPicture; // the pass that copies the layer's picture
  std::vector<Kept> _kept;
  std::vector<Remembered> _remembered;
  std::unordered_set<const PhShaderNode *> _asked; // by holdsData
  const PhShaderNode *_node = nullptr;
};

// An expression of `from` numbers as one of `to`: a single number fills all, a
// longer one is cut, a shorter one is filled as a colour is (0, 0, 0, 1).
std::string phShaderConvert(const std::string &expression, int from, int to);
// Numbers as HLSL has them.
std::string phShaderLiteral(const std::array<float, 4> &value, int width);
// Its width, for a pin's or a parameter's type; 4 for a colour.
int phShaderWidth(const std::string &type);
