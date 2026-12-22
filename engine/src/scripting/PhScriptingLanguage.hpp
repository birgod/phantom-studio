#pragma once

#include "scripting/PhScriptTypes.hpp"

#include <memory>
#include <string>
#include <vector>

class PhScriptDomain;

// What a language can actually do. An interpreter evaluates strings; a compiled
// language does not, but defines classes. Capabilities let both live behind one
// interface instead of pretending every language is a REPL.
struct PH_API PhScriptLanguageCaps {
  bool evaluate = false;   // run a string (console, expression node)
  bool classes = false;    // define classes the engine can instantiate
  bool imports = false;    // modules may reference each other
  bool hotReload = false;  // a module can be replaced while running
  bool completion = false; // supplies its own completions
  bool compile = false;    // needs a build step (dotnet)

  // Whether a class of this language may run inside the audio callback.
  //
  // Not a matter of degree. A garbage collector or an interpreter lock decides
  // when it stops the world, and a stop lands as a hole in the sound -- so
  // Python and C# are out and Rust is in, and no amount of careful writing
  // moves either. What this gates is which classes the signal graph will
  // offer at all; every language still extends the control-rate graph, which
  // is where most of what people write belongs anyway.
  bool realtimeSafe = false;
};

class PH_API PhScriptingLanguage {
public:
  virtual ~PhScriptingLanguage() = default;
  virtual const std::string &name() = 0;
  // The primary extension, used when one has to be named (a New Script file,
  // the language list in the console).
  virtual const std::string &extension() = 0;
  // Every extension this language claims. Defaults to just the primary one, so
  // a backend only overrides it when it has alternates (.py / .pyw).
  virtual std::vector<std::string> extensions();

  // What a person calls it: "C#" rather than "csharp". Defaults to the name,
  // which reads well enough for most ("python").
  virtual std::string displayName();

  // How its text reads, for the editor's colours. Nothing by default: the text
  // is shown in one colour.
  virtual PhScriptSyntax syntax();

  // The starting contents of a new script asset of this language.
  //
  // Belongs to the backend because only it knows what an empty script has to
  // say to be worth anything -- C# needs a class before it does nothing at all,
  // where Python is happy empty. `className` is the asset's name.
  //
  // `baseTypeName` is the engine type the class extends ("Component3d",
  // "GraphNode"). The hooks it starts with are not written here: they come from
  // whatever the host for that base declared, so a new base needs no change in
  // any language backend. `folder` is where the file will be, for a language
  // whose files say so (Go's package).
  virtual std::string getSourceTemplate(const std::string &className,
                                        const std::string &baseTypeName,
                                        const std::string &folder);

  // The same source with the class called `from` now called `to`, for a script
  // asset whose name changed and whose class follows it.
  //
  // The default renames every whole-word occurrence, which is the declaration
  // and the class's references to itself -- true in both shipped languages. A
  // language whose syntax needs more than that says so here rather than having
  // the caller learn to parse it.
  virtual std::string renameClass(const std::string &code,
                                  const std::string &from,
                                  const std::string &to);

  // Defaults describe an evaluate-only interpreter, so such a backend overrides
  // nothing.
  virtual PhScriptLanguageCaps caps() const;

  // The execution world for this language in this project. Null when the
  // language does not support classes; the server calls it once and keeps the
  // domain.
  virtual std::shared_ptr<PhScriptDomain> createDomain();
  virtual PhScriptResult runString(const std::string &code) = 0;
  virtual PhScriptResult runStringWithContext(const std::string &code,
                                              const PhScriptContext &context);
  virtual PhScriptResult runFile(const std::string &path);
  virtual PhScriptCompletionResult complete(const std::string &code,
                                            int64_t cursor);
  virtual PhScriptCompletionResult
  completeWithContext(const std::string &code, int64_t cursor,
                      const PhScriptContext &context);
};
