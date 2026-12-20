#pragma once

#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <scripting/PhScriptClass.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptInstance.hpp>
#include <scripting/PhScriptingLanguage.hpp>

#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// A stand-in language. It "compiles" a source of the form
//
//   class <Name> : <Base>
//   prop <name> <default>
//   objprop <name> <EngineType>
//   in <name> <EngineType|exec> [default]
//   out <name> <EngineType|exec> [default]
//   method <name>
//   signal <name> [<type>|any]
//
// which is enough to exercise every engine-side path without depending on a
// language plugin -- the same reason Phase 2 tested dynamic types by hand.
namespace {

class FakeInstance : public PhScriptInstance {
public:
  std::map<std::string, PhVariant> members;
  std::map<std::string, int> callCounts;
  double lastDelta = 0.0;

  bool hasMember(std::string_view name) const override {
    const std::string key(name);
    return members.contains(key) || methods.contains(key);
  }

  PhVariant get(std::string_view name) const override {
    auto it = members.find(std::string(name));
    return it == members.end() ? PhVariant() : it->second;
  }

  bool set(std::string_view name, const PhVariant &value) override {
    members[std::string(name)] = value;
    return true;
  }

  PhVariant call(std::string_view name,
                 std::span<const PhVariant> args) override {
    const std::string key(name);
    ++callCounts[key];
    if ((key == "on_update" || key == "onUpdate") && !args.empty())
      lastDelta = args.front().toDouble();
    return {};
  }

  std::vector<StateEntry> captureState() const override {
    return {members.begin(), members.end()};
  }

  void restoreState(std::span<const StateEntry> state) override {
    for (const auto &[name, value] : state)
      members[name] = value;
  }

  std::set<std::string> methods;
};

class FakeDomain : public PhScriptDomain {
public:
  std::map<std::string, std::vector<PhScriptClass>> modules;
  std::vector<FakeInstance *> instances;

  const std::string &languageName() const override {
    static const std::string name = "fake";
    return name;
  }

  PhScriptModuleResult loadModule(const PhScriptModuleSource &source) override {
    std::vector<PhScriptClass> classes;
    PhScriptClass current;

    std::istringstream stream(source.code);
    for (std::string line; std::getline(stream, line);) {
      std::istringstream parts(line);
      std::string keyword;
      parts >> keyword;
      if (keyword == "class") {
        if (current.isValid())
          classes.push_back(current);
        current = PhScriptClass{};
        std::string colon;
        parts >> current.name >> colon >> current.baseTypeName;
        current.moduleId = source.id;
      } else if (keyword == "prop") {
        PhScriptProperty property;
        double value = 0.0;
        parts >> property.name >> value;
        property.type = PhTypeRegistry::getType<double>();
        property.defaultValue = value;
        current.properties.push_back(property);
      } else if (keyword == "objprop") {
        // A member declared as one of the engine's own objects, which is a
        // reference rather than a value the script holds.
        PhScriptProperty property;
        std::string typeName;
        parts >> property.name >> typeName;
        property.type = PhTypeRegistry::findType(typeName);
        if (!property.type)
          property.typeName = typeName;
        current.properties.push_back(property);
      } else if (keyword == "listprop") {
        // A list, as the .NET bridge describes one: a run of variants whose
        // element type is said beside it rather than in the container.
        PhScriptProperty property;
        std::string elementType;
        parts >> property.name >> elementType;
        property.type = PhTypeRegistry::getType<std::vector<PhVariant>>();
        property.metadata.emplace_back("elementType", PhVariant(elementType));
        current.properties.push_back(property);
      } else if (keyword == "dictprop") {
        // A dictionary, as the .NET bridge describes one: keyed by text, with
        // the value type said beside it.
        PhScriptProperty property;
        std::string elementType;
        parts >> property.name >> elementType;
        property.type =
            PhTypeRegistry::getType<std::map<std::string, PhVariant>>();
        property.metadata.emplace_back("elementType", PhVariant(elementType));
        current.properties.push_back(property);
      } else if (keyword == "in" || keyword == "out") {
        // A pin: `in <name> <type>` / `out <name> <type>`, where the type is
        // the engine's name for it or "exec" for a trigger.
        PhScriptPort port;
        std::string typeName;
        parts >> port.name >> typeName;
        port.output = keyword == "out";
        port.exec = typeName == "exec";
        if (!port.exec) {
          port.type = PhTypeRegistry::findType(typeName);
          // An optional trailing number is what an unconnected pin reads as.
          if (double value = 0.0; parts >> value)
            port.defaultValue = value;
        }
        current.ports.push_back(port);
      } else if (keyword == "signal") {
        PhScriptSignal signal;
        std::string typeName;
        parts >> signal.name >> typeName;
        signal.type = PhTypeRegistry::findType(typeName);
        signal.carriesNothing = typeName.empty();
        if (!signal.type && typeName != "any")
          signal.typeName = typeName;
        current.declaredSignals.push_back(signal);
      } else if (keyword == "method") {
        // `method <name> [<parameter>:<type>[=<number>] ...] [-> <type>]`,
        // where "any" is a parameter that said nothing and "void" a return
        // that said there is none.
        PhScriptMethod method;
        parts >> method.name;
        for (std::string word; parts >> word;) {
          if (word == "->") {
            parts >> word;
            method.returnsNothing = word == "void";
            method.returnType = PhTypeRegistry::findType(word);
            if (!method.returnType && !method.returnsNothing)
              method.returnTypeName = word;
            continue;
          }
          PhScriptParameter &parameter = method.parameters.emplace_back();
          const size_t colon = word.find(':');
          const size_t equals = word.find('=');
          parameter.name = word.substr(0, colon);
          const std::string typeName =
              word.substr(colon + 1, equals - colon - 1);
          parameter.type = PhTypeRegistry::findType(typeName);
          if (!parameter.type && typeName != "any")
            parameter.typeName = typeName;
          if (equals != std::string::npos)
            parameter.defaultValue = std::stod(word.substr(equals + 1));
        }
        current.methods.push_back(method);
      } else if (keyword == "error") {
        return PhScriptModuleResult::fail("deliberate failure");
      }
    }
    if (current.isValid())
      classes.push_back(current);

    modules[source.id] = classes;
    return PhScriptModuleResult::ok(source.id, classes);
  }

  bool unloadModule(const std::string &moduleId) override {
    return modules.erase(moduleId) > 0;
  }

  std::vector<std::string> moduleIds() const override {
    std::vector<std::string> ids;
    for (const auto &[id, classes] : modules)
      ids.push_back(id);
    return ids;
  }

  std::vector<PhScriptClass>
  classesOf(const std::string &moduleId) const override {
    auto it = modules.find(moduleId);
    return it == modules.end() ? std::vector<PhScriptClass>{} : it->second;
  }

  std::unique_ptr<PhScriptInstance> instantiate(const std::string &className,
                                                PhObject *host) override {
    (void)host;
    for (const auto &[id, classes] : modules)
      for (const PhScriptClass &cls : classes)
        if (cls.name == className) {
          auto instance = std::make_unique<FakeInstance>();
          for (const PhScriptProperty &property : cls.properties)
            instance->members[property.name] = property.defaultValue;
          for (const PhScriptMethod &method : cls.methods)
            instance->methods.insert(method.name);
          instances.push_back(instance.get());
          return instance;
        }
    return nullptr;
  }
};

class FakeLanguage : public PhScriptingLanguage {
public:
  std::shared_ptr<FakeDomain> lastDomain;

  const std::string &name() override {
    static const std::string name = "fake";
    return name;
  }
  const std::string &extension() override {
    static const std::string extension = ".fake";
    return extension;
  }
  PhScriptResult runString(const std::string &) override {
    return PhScriptResult::ok();
  }
  PhScriptLanguageCaps caps() const override {
    PhScriptLanguageCaps caps;
    caps.classes = true;
    caps.imports = true;
    caps.hotReload = true;
    return caps;
  }
  std::shared_ptr<PhScriptDomain> createDomain() override {
    lastDomain = std::make_shared<FakeDomain>();
    return lastDomain;
  }
};

} // namespace
