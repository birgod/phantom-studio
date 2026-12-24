#pragma once

#include <graph/PhShaderGraphCompiler.hpp>

#include <cstddef>
#include <string>
#include <vector>

// A shader as others publish it, read: what it is given, what it draws one
// after the other, and the GLSL of each, in which the names that the GLSL
// compiled here has for itself have been replaced (PhGlslWriter has the rest).
//
// Reads two kinds. ISF: JSON in the first comment of the text, and a main().
// Shadertoy: a mainImage(), or several in tabs, either as text
//
//   #tab Buffer A
//   #iChannel0 "self"
//   void mainImage(out vec4 fragColor, in vec2 fragCoord) { ... }
//   #tab Image
//   #iChannel0 "Buffer A"
//   ...
//
// or as the JSON its site exports.
struct PhGlslShader {
  enum class Kind { Isf, Shadertoy };
  Kind kind = Kind::Isf;

  // A value whoever draws with it sets, by the name it has in the code.
  struct Value {
    std::string name;
    std::string type; // "float", "int", "bool", "vec2", "vec3" or "vec4"
    PhShaderGraphParameter parameter;
  };
  std::vector<Value> values;
  // The pictures it is given (PhShaderGraphProgram::textures).
  std::vector<PhShaderGraphParameter> textures;

  // A picture the code reads by name.
  struct Image {
    enum class Of {
      Nothing,  // there is none here: see-through
      Texture,  // one it is given
      Pass,     // what a pass before this one drew
      Previous, // what a pass drew a frame earlier
    };
    std::string name;
    Of of = Of::Nothing;
    size_t index = 0; // of `textures`, or of `passes`
    // With no texture given, the layer's own picture.
    bool orPicture = false;
    // Its first row is the lowest: what a pass drew always is so.
    bool upward = true;
    bool repeats = false;
    bool nearest = false;
  };

  struct Pass {
    // What the code is called when something is wrong with it.
    std::string name;
    std::string code;
    // The pictures it mentions, and no other.
    std::vector<Image> images;
    // PhShaderGraphPass has the same.
    bool data = false;
    bool mipmaps = false;
    bool kept = false;
    std::string width, height;
    // ISF: what it draws is read by another, so it is stored as it is.
    bool isTarget = false;
  };
  // The last one is what is shown.
  std::vector<Pass> passes;
  // Code before each pass's: Shadertoy's Common, ISF's vertex shader.
  std::string common;
  std::string vertex;

  // Something moves in it by itself.
  bool usesTime = false;
  bool mentionsMouse = false;

  // Why there is none; empty when there is.
  std::string error;

  // `vertex`: the text of the .vs beside an ISF shader, if there is one.
  static PhGlslShader read(const std::string &text, const std::string &vertex);

  // Whether one of its passes reads the layer's picture.
  bool readsPicture() const;
};
