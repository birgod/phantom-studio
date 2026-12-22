#pragma once

#include <cstddef>
#include <string>
#include <vector>

// HLSL a person wrote, read as far as it takes to call it from a graph: what
// its main() takes and gives. The compiler reads the rest, and says what is
// wrong with it.
//
//   float4 main(float2 uv, Picture source, float amount = 0.5) { ... }
struct PhShaderCode {
  struct Argument {
    std::string name;
    std::string type; // "float" to "float4", "int", "bool" or "Picture"
    bool output = false;
    // What it is with nothing given, an expression; may be empty.
    std::string otherwise;
    int line = 1; // where that is

    bool isPicture() const { return type == "Picture"; }
    // As many numbers as it is.
    int width() const;
  };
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

  // Not empty: it cannot be called, and why ("Line 3: ...").
  std::string error;

  static PhShaderCode read(const std::string &code);
  static std::string at(int line, const std::string &message);
};
