#pragma once

#include <cstddef>
#include <string>
#include <vector>

// HLSL a person wrote, read as far as it takes to call it from a graph: what
// its main() takes and gives. The compiler reads the rest, and says what is
// wrong with it.
//
//   float4 main(float2 uv, Picture source, float amount = 0.5) { ... }
//
// or, of the points of a graph:
//
//   void main(inout Point p, float amount = 0.5) { ... }
struct PhShaderCode {
  // What main() is run for.
  enum class Of { Pixel, Point };

  struct Argument {
    std::string name;
    // "float" to "float4", "int", "bool", "Picture" or "Texture".
    std::string type;
    bool output = false;
    // What it is with nothing given, an expression; may be empty.
    std::string otherwise;
    int line = 1; // where that is

    bool isPicture() const { return type == "Picture"; }
    // One the graph's users set by its name, not one on a wire.
    bool isTexture() const { return type == "Texture"; }
    // As many numbers as it is.
    int width() const;
  };
  // ⚠️ Without the point itself, which comes first.
  std::vector<Argument> arguments;
  // What it returns: as an argument's type, or "void".
  std::string returns;
  // The code without what `otherwise` has: HLSL has that only at the end of the
  // arguments. All else is where it was, for the compiler's lines to be right.
  std::string text;
  // What it #defines, which would reach whatever comes after it.
  std::vector<std::string> macros;

  // Reads a picture smaller than it is: SampleLevel() of more than level 0.
  bool usesLevels = false;

  // Mentions the clock (time, deltaTime, frame), or the step before
  // (previous), or the points round one (nearby): a point's code has them
  // without asking.
  bool usesClock = false;
  bool usesPrevious = false;
  bool usesNearby = false;

  // Not empty: it cannot be called, and why ("Line 3: ...").
  std::string error;

  static PhShaderCode read(const std::string &code, Of of = Of::Pixel);
  static std::string at(int line, const std::string &message);
};
