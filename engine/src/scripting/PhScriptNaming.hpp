#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>

// How each language spells a reflected name.
//
// The engine names its members in camelCase (`getNode`, `onUpdate`), and every
// language writes them its own way -- C# `GetNode`, Python `get_node`. The
// alternative, one spelling everywhere, makes every script look like a
// transcription of a foreign API in whichever language lost.
//
// Both directions are one place, because the same conversion has to be agreed
// on by the binding that exposes a name, the stub that describes it, and the
// code that looks it up again.
namespace PhScriptNaming {

// getNode -> get_node, toRGBA8 -> to_rgba8.
//
// An underscore goes before an upper-case letter when the previous character
// ends a word (lower-case or a digit) or when the next one starts a new one
// (lower-case, ending a run of capitals). A run of capitals is one word, which
// is what keeps RGBA together.
//
// One-way: `to_rgba8` cannot be turned back into `toRGBA8`. Code that needs the
// engine's name back matches candidates through this function rather than
// trying to invert it.
PH_API std::string snakeCase(std::string_view name);

// get_node -> GetNode, onUpdate -> OnUpdate.
//
// Accepts either spelling, because the engine's own names are camelCase while
// the hooks it calls have historically been snake, and both have to arrive at
// the same C# member.
PH_API std::string pascalCase(std::string_view name);

// Names that are not members and keep their spelling in every language: types
// (PhVector3f), enum values (Linear), module constants (PI). Converting those
// would turn PI into `pi` and an enum into something no one recognises.

// "New Script" -> NewScript: the class a new script file declares, from the
// name the asset was given. Every language spells a class the same way here,
// so a template writing one and the editor checking whether the name is free
// arrive at the same answer -- which they must, or the check would clear a
// name the file then fails to register.
PH_API std::string classIdentifier(std::string_view name);

// A name as C# may write it: a keyword (`event`, `object`) behind `@`. What a
// generated API and a new script's template both put into the file.
PH_API bool isCSharpKeyword(const std::string &name);
PH_API std::string csharpIdentifier(const std::string &name);

} // namespace PhScriptNaming
