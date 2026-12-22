#include "PhCSharpLanguage.hpp"

#include <PhEngine.hpp>
#include <reflection/PhModuleInfo.hpp>
#include <reflection/PhParameterInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptType.hpp>
#include "PhCSharpDomain.hpp"
#include <PhProject.hpp>

#include <cctype>
#include <map>

namespace {

const std::string kName = "csharp";
const std::string kExtension = ".cs";

// How the generated API spells a type, for the few that appear in a hook
// signature. The full mapping belongs to the stub generator, which writes the
// API itself; what a starting file needs is the same answer for the handful of
// types a lifecycle hook passes.
std::string csharpTypeOf(const PhTypeInfo *type) {
  // Integers by the names reflection gives them (PhTypeTraits::integerName).
  static const std::map<std::string, std::string> primitives = {
      {"bool", "bool"},           {"signed char", "long"},
      {"unsigned char", "long"},  {"short", "long"},
      {"unsigned short", "long"}, {"int", "long"},
      {"unsigned int", "long"},   {"long", "long"},
      {"unsigned long", "long"},  {"float", "double"},
      {"double", "double"},       {"string", "string"},
  };
  if (!type)
    return "void";
  if (auto it = primitives.find(type->name()); it != primitives.end())
    return it->second;
  return "Ph" + type->name();
}

} // namespace

const std::string &PhCSharpLanguage::name() { return kName; }

const std::string &PhCSharpLanguage::extension() { return kExtension; }

std::string PhCSharpLanguage::displayName() { return "C#"; }

PhScriptSyntax PhCSharpLanguage::syntax() {
  return {.keywords =
              {"abstract", "as",        "async",    "await",     "base",
               "bool",     "break",     "byte",     "case",      "catch",
               "char",     "checked",   "class",    "const",     "continue",
               "decimal",  "default",   "delegate", "do",        "double",
               "else",     "enum",      "event",    "explicit",  "extern",
               "false",    "finally",   "fixed",    "float",     "for",
               "foreach",  "get",       "goto",     "if",        "implicit",
               "in",       "init",      "int",      "interface", "internal",
               "is",       "lock",      "long",     "nameof",    "namespace",
               "new",      "null",      "object",   "operator",  "out",
               "override", "params",    "private",  "protected", "public",
               "readonly", "record",    "ref",      "return",    "sbyte",
               "sealed",   "set",       "short",    "sizeof",    "stackalloc",
               "static",   "string",    "struct",   "switch",    "this",
               "throw",    "true",      "try",      "typeof",    "uint",
               "ulong",    "unchecked", "unsafe",   "ushort",    "using",
               "var",      "virtual",   "void",     "volatile",  "while",
               "yield"},
          .lineComment = "//",
          .blockCommentStart = "/*",
          .blockCommentEnd = "*/",
          .quotes = {"\"", "'"},
          .rawQuotes = {"\"\"\""}};
}

std::string PhCSharpLanguage::getSourceTemplate(const std::string &className,
                                                const std::string &baseType,
                                                const std::string &) {
  // An empty .cs file declares nothing, so a new C# script has to arrive with a
  // class or it cannot be attached to anything. The name comes from the asset,
  // which arrives as a person would write it ("New Script") and has to be made
  // into something C# will accept -- through PhScriptNaming, which is also what
  // the editor asks whether the name is free.
  const std::string identifier = PhScriptNaming::classIdentifier(className);

  PhTypeInfo *base = PhTypeRegistry::findType(baseType);
  if (!base)
    return {};
  const std::string baseName = "Ph" + baseType;
  const std::string module =
      base->module() ? base->module()->name() : std::string();

  // The root for [Export], then the module the base class comes from. Both are
  // written out: nothing is in scope that the file does not say.
  std::string out = "using PhantomEngine;\n"
                    "using PhantomEngine." +
                    module +
                    ";\n"
                    "\n"
                    "public class " +
                    identifier + " : " + baseName +
                    "\n"
                    "{\n";

  // A member of each kind the base can have, because each is one line and it is
  // the line the author edits first.
  //
  // A graph node gets pins as well as an export -- the two are different things
  // and the template is where that shows: a pin is where a value passes
  // through, an export is the node's own state and is saved with the scene. A
  // node with no pins would also do nothing and connect to nothing.
  PhTypeInfo *graphNodeType = PhTypeRegistry::findType("GraphNode");
  if (base && base->isDerivedFrom(graphNodeType))
    out += "    [Input] public double Value = 0.0;\n"
           "    [Output] public double Result = 0.0;\n"
           "\n";
  // The export carries its hints rather than being a bare [Export]: both export
  // the member, and this way the first script an author opens shows where the
  // panel's bounds and widget come from.
  out += "    [Export(Min = 0.0, Max = 1.0, Widget = \"slider\")]\n"
         "    public double Speed = 1.0;\n";

  // `protected override`, not `public`: these mirror the engine's own virtuals,
  // so the generated base declares them protected and overriding one is what
  // makes it run. Written as `public void`, the
  // compiler reports CS0114 and the method only works because the engine looks
  // it up by name.
  //
  // The list comes from whatever the host for this base declared, so a base the
  // engine grows later starts its scripts off right without this file changing.
  for (const PhScriptHookInfo &hook : PhScriptType::hooksFor(baseType)) {
    std::string parameters;
    size_t index = 0;
    for (const PhParameterInfo &parameter : hook.signature.parameters()) {
      if (!parameters.empty())
        parameters += ", ";
      // A keyword behind `@`: a hook's `event` would not compile otherwise.
      parameters += csharpTypeOf(parameter.type()) + " " +
                    (parameter.name().empty()
                         ? "arg" + std::to_string(index)
                         : PhScriptNaming::csharpIdentifier(parameter.name()));
      ++index;
    }
    const std::string returns = csharpTypeOf(hook.signature.returnType());
    out += "\n    protected override " + returns + " " +
           PhScriptNaming::pascalCase(hook.signature.name()) + "(" +
           parameters +
           ")\n"
           "    {\n" +
           (returns == "void" ? "" : "        return default;\n") + "    }\n";
  }
  out += "}\n";
  return out;
}

PhScriptLanguageCaps PhCSharpLanguage::caps() const {
  PhScriptLanguageCaps caps;
  caps.classes = true;
  caps.imports = true;
  caps.hotReload = true;
  caps.compile = true;
  // Completion comes from an external language server, not from this backend.
  return caps;
}

std::shared_ptr<PhScriptDomain> PhCSharpLanguage::createDomain() {
  const PhProject *project = PhEngine::instance().project();
  if (!project)
    return nullptr; // nothing to compile until a project is open
  const std::string &projectRoot = project->root();
  return std::make_shared<PhCSharpDomain>(projectRoot);
}

PhScriptResult PhCSharpLanguage::runString(const std::string &) {
  return PhScriptResult::fail(
      "C# has no expression evaluation; put the code in "
      "a script class instead");
}
