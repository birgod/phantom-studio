#pragma once

#include "reflection/PhMetaKey.hpp"

// Metadata of the types scripts declare, and of what runs them.
namespace PhMeta {
// On the type made of a script class: the module it was read from.
inline constexpr PhMetaKey<std::string> ScriptModule{"scriptModule"};
// On a script's member that is a list or a dict: the reflected name of what it
// holds. One engine type (a list of PhVariant) serves them all, so the type of
// the property cannot say.
inline constexpr PhMetaKey<std::string> ElementType{"elementType"};
// On a script's dict: the reflected name of its keys.
inline constexpr PhMetaKey<std::string> KeyType{"keyType"};
// On a settings property: the scripting language whose language server this
// command starts. What lets the editor collect them from every section,
// including ones a plugin registered.
inline constexpr PhMetaKey<std::string> ScriptLanguageServer{
    "scriptLanguageServer"};
} // namespace PhMeta
