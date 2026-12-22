#pragma once

#include "common/PhEditorApi.hpp"
#include <serialization/PhArchive.hpp>

#include <QList>
#include <QObject>

// A piece of a line of a script, and what it is.
struct PhCodeToken {
  enum class Kind {
    Keyword,
    String,
    Comment,
    Number,
    // Only a language server can tell these apart.
    Namespace,
    Type,
    Function,
    Variable,
    Property,
    Constant,
  };

  int start = 0;
  int length = 0;
  Kind kind = Kind::Keyword;

  bool operator==(const PhCodeToken &) const = default;
};

// What a language server found in a document, the tokens of each line in
// order. A gadget so that a QML binding can hand it on whole.
class PH_EDITOR_API PhCodeTokens {
  Q_GADGET

public:
  // Of the answer to textDocument/semanticTokens. `legend` is the server's:
  // `data` names a type by its place there. What the language's own syntax
  // colours already (keywords, strings, comments) is left out.
  static PhCodeTokens fromLsp(const PhArchive &legend, const PhArchive &data);

  QList<QList<PhCodeToken>> lines;

  bool operator==(const PhCodeTokens &) const = default;
};
