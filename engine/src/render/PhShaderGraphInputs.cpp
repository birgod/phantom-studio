#include "render/PhShaderGraphInputs.hpp"

#include "graph/PhShaderGraphCompiler.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "resource/graph/PhCompiledGraphResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

using Members = std::map<std::string, PhVariant>;

std::vector<float> numbersOf(const PhVariant &value) {
  if (value.isNumeric())
    return {static_cast<float>(value.toDouble())};
  if (value.isBool())
    return {value.toBool() ? 1.0f : 0.0f};
  std::vector<float> numbers;
  if (const auto list = value.getAs<std::vector<PhVariant>>())
    for (const PhVariant &number : *list)
      numbers.push_back(
          number.isNumeric() ? static_cast<float>(number.toDouble()) : 0.0f);
  return numbers;
}

bool isLut(const PhShaderGraphParameter &parameter) {
  return parameter.type == PhShaderGraphParameter::kLut;
}

bool hasNewTables(const PhShaderGraphInputs::Given &given) {
  return std::ranges::any_of(given.luts, [&](const auto &entry) {
    const auto found = given.tables.find(entry.first);
    return found == given.tables.end() ||
           found->second != entry.second->table();
  });
}

// With those the program names and that are not there as null, of its textures
// or its lookup tables.
template <typename Held>
Held withUnset(Held held, const PhShaderGraphInputs::Given &given, bool luts) {
  if (const auto program = given.program())
    for (const PhShaderGraphParameter &parameter : program->textures)
      if (isLut(parameter) == luts)
        held.try_emplace(parameter.name);
  return held;
}

} // namespace

std::shared_ptr<const PhShaderGraphProgram>
PhShaderGraphInputs::Given::program() const {
  const auto compiled = graph.shared();
  return compiled ? compiled->program() : nullptr;
}

std::shared_ptr<PhTextureResource> PhShaderGraphInputs::Given::texture(
    const PhShaderGraphParameter &parameter) const {
  if (isLut(parameter)) {
    const auto found = tables.find(parameter.name);
    // It is there for as long as the table is, and so is what it has on the
    // GPU.
    return found == tables.end() || !found->second->texture
               ? nullptr
               : std::shared_ptr<PhTextureResource>(
                     found->second, found->second->texture.get());
  }
  const auto found = textures.find(parameter.name);
  return found == textures.end() ? nullptr : found->second;
}

std::vector<std::array<float, 4>> PhShaderGraphInputs::Given::valuesFor(
    const PhShaderGraphProgram &program) const {
  std::vector<std::array<float, 4>> packed;
  packed.reserve(program.values.size());
  for (const PhShaderGraphParameter &parameter : program.values) {
    std::array<float, 4> &value = packed.emplace_back(parameter.value);
    if (const auto own = values.find(parameter.name); own != values.end())
      std::copy_n(own->second.begin(),
                  std::min(own->second.size(), value.size()), value.begin());
  }
  return packed;
}

bool PhShaderGraphInputs::Given::isLive() const {
  if (const auto drawn = program(); drawn && drawn->usesTime)
    return true;
  return std::ranges::any_of(textures, [](const auto &entry) {
    return entry.second && entry.second->isLive();
  });
}

bool PhShaderGraphInputs::Given::isDrawnAnew() const {
  if (const auto drawn = program(); drawn && drawn->usesTime)
    return true;
  return std::ranges::any_of(textures, [](const auto &entry) {
    return entry.second && entry.second->isDrawnAnew();
  });
}

void PhShaderGraphInputs::Given::updateTextures() const {
  for (const auto &[name, texture] : textures)
    if (texture)
      texture->update();
}

float PhShaderGraphInputs::shaderTime(double seconds) {
  return static_cast<float>(std::fmod(seconds, 3600.0));
}

void PhShaderGraphInputs::publish() {
  _drawn.set(std::make_shared<const Given>(_given));
}

std::shared_ptr<const PhShaderGraphInputs::Given>
PhShaderGraphInputs::given() const {
  auto drawn = _drawn.get();
  // Another thread may do the same, or a setter come between.
  while (hasNewTables(*drawn)) {
    auto next = std::make_shared<Given>(*drawn);
    for (const auto &[name, lut] : next->luts)
      next->tables[name] = lut->table();
    std::shared_ptr<const Given> now = std::move(next);
    if (_drawn.replace(drawn, now))
      return now;
    drawn = _drawn.get();
  }
  return drawn;
}

std::shared_ptr<PhCompiledGraphResource> PhShaderGraphInputs::graph() const {
  return _given.graph.shared();
}

bool PhShaderGraphInputs::setGraph(
    std::shared_ptr<PhCompiledGraphResource> graph) {
  if (_given.graph.shared() == graph)
    return false;
  _given.graph = std::move(graph);
  publish();
  return true;
}

void PhShaderGraphInputs::hold(const PhVariant &values) {
  const auto members = values.getAs<Members>();
  _values =
      PhVariant(std::make_shared<Members>(members ? *members : Members()));
  _given.values.clear();
  if (members)
    for (const auto &[name, value] : *members)
      if (auto numbers = numbersOf(value); !numbers.empty())
        _given.values[name] = std::move(numbers);
}

void PhShaderGraphInputs::setValues(const PhVariant &values) {
  hold(values);
  publish();
}

void PhShaderGraphInputs::take(const PhShaderGraphInputs &other,
                               const PhVariant &values) {
  auto members = std::make_shared<Members>();
  if (const auto over = values.getAs<Members>())
    *members = *over;
  if (const auto own = other._values.getAs<Members>())
    members->insert(own->begin(), own->end());
  _given = other._given;
  hold(PhVariant(std::move(members)));
  publish();
}

void PhShaderGraphInputs::setValue(const std::string &name,
                                   const PhVariant &value) {
  Members members;
  if (const auto given = _values.getAs<Members>())
    members = *given;
  if (value.isValid() && !value.isNull())
    members[name] = value;
  else
    members.erase(name);
  setValues(PhVariant(std::make_shared<Members>(std::move(members))));
}

PhShaderGraphInputs::Textures PhShaderGraphInputs::textures() const {
  return withUnset(_given.textures, _given, false);
}

void PhShaderGraphInputs::setTextures(const Textures &textures) {
  _given.textures = textures;
  std::erase_if(_given.textures,
                [](const auto &entry) { return !entry.second; });
  publish();
}

void PhShaderGraphInputs::setTexture(
    const std::string &name, std::shared_ptr<PhTextureResource> texture) {
  Textures textures = _given.textures;
  textures[name] = std::move(texture);
  setTextures(textures);
}

PhShaderGraphInputs::Luts PhShaderGraphInputs::luts() const {
  return withUnset(_given.luts, _given, true);
}

void PhShaderGraphInputs::setLuts(const Luts &luts) {
  _given.luts = luts;
  std::erase_if(_given.luts, [](const auto &entry) { return !entry.second; });
  publish();
}

void PhShaderGraphInputs::setLut(const std::string &name,
                                 std::shared_ptr<PhColorLutResource> lut) {
  Luts luts = _given.luts;
  luts[name] = std::move(lut);
  setLuts(luts);
}

bool PhShaderGraphInputs::hasLuts() const { return !luts().empty(); }

PhVariant PhShaderGraphInputs::parameters() const {
  if (const auto graph = _given.graph.shared())
    return graph->parameters();
  return PhVariant(std::make_shared<std::vector<PhVariant>>());
}
