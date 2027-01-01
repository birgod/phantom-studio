#pragma once

#include "core/PhRef.hpp"
#include "core/PhSnapshot.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

class PhColorLutResource;
class PhCompiledGraphResource;
class PhTextureResource;
struct PhColorLutTable;
struct PhShaderGraphParameter;
struct PhShaderGraphProgram;

// What one user of a compiled graph gives it: which graph, and the values,
// textures and lookup tables the graph asks for by name. Every user of one has
// these, a material as much as a layer, and draws them the same way.
//
// Set on the engine's thread; a draw on any other reads them whole, as they
// were after some setter (given()).
class PH_API PhShaderGraphInputs {
public:
  using Textures = std::map<std::string, std::shared_ptr<PhTextureResource>>;
  using Luts = std::map<std::string, std::shared_ptr<PhColorLutResource>>;
  using Tables = std::map<std::string, std::shared_ptr<const PhColorLutTable>>;

  struct PH_API Given {
    PhRef<PhCompiledGraphResource> graph;
    // The numbers of each value given.
    std::map<std::string, std::vector<float>> values;
    Textures textures;
    Luts luts;
    // What those hold (given()): one that is read anew leaves a draw under way
    // the table it began with.
    Tables tables;

    // The graph's shader now; it may have another at any moment, so a draw
    // asks once.
    std::shared_ptr<const PhShaderGraphProgram> program() const;
    // Of one of its textures (PhShaderGraphProgram::textures): that given, or
    // that of the lookup table given.
    std::shared_ptr<PhTextureResource>
    texture(const PhShaderGraphParameter &parameter) const;
    // The values as `program`'s shader takes them, the graph's own where none
    // is given. Four numbers a value, whatever it is: std140 leaves no choice
    // for most, and one layout is one thing to agree on.
    std::vector<std::array<float, 4>>
    valuesFor(const PhShaderGraphProgram &program) const;
    // What it draws changes though nothing is set: it reads the clock, or a
    // texture that does.
    bool isLive() const;
    // The same of a scene that samples them (PhTextureResource::isDrawnAnew).
    bool isDrawnAnew() const;
    void updateTextures() const;
  };
  std::shared_ptr<const Given> given() const;

  // A scene's time (PhScene::contentTime) as a shader is given it: kept small
  // enough for a float to tell frames apart.
  static float shaderTime(double seconds);

  std::shared_ptr<PhCompiledGraphResource> graph() const;
  // False when it is that one already.
  bool setGraph(std::shared_ptr<PhCompiledGraphResource> graph);

  // By the names the graph gives them: a number, or a list of them for a
  // vector or a colour. One left out has the graph's own default, and one the
  // graph no longer has is kept, for when it does again.
  const PhVariant &values() const { return _values; }
  void setValues(const PhVariant &values);
  // No value is the graph's own default again.
  void setValue(const std::string &name, const PhVariant &value);

  // Has all that `other` has, with `values` laid over its own.
  void take(const PhShaderGraphInputs &other, const PhVariant &values);

  // The graph's textures by name, the ones not chosen among them as null.
  Textures textures() const;
  void setTextures(const Textures &textures);
  void setTexture(const std::string &name,
                  std::shared_ptr<PhTextureResource> texture);

  // Likewise its lookup tables.
  Luts luts() const;
  void setLuts(const Luts &luts);
  void setLut(const std::string &name, std::shared_ptr<PhColorLutResource> lut);
  // Whether there is any to show: one the graph asks for, or one given.
  bool hasLuts() const;

  // What `values` can hold (PhCompiledGraphResource::parameters).
  PhVariant parameters() const;

private:
  // ⚠️ A setter that writes _given calls publish(), or the change is never
  // drawn.
  void publish();
  void hold(const PhVariant &values);

  PhVariant _values =
      PhVariant(std::make_shared<std::map<std::string, PhVariant>>());
  Given _given;
  // given() brings its tables up to date.
  mutable PhSnapshot<Given> _drawn{std::make_shared<const Given>()};
};
