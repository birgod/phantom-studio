#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// What is done to texts. Where one is counted it is by its characters, not its
// bytes.

enum class PhTextChange {
  Uppercase,
  Lowercase,
  Capitalize, // the first letter of each word
  Trim,       // without the space around it
  Reverse,
};

// Another text made of one.
class PH_API PhChangeTextNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhChangeTextNode();
  ~PhChangeTextNode() override;

  PhTextChange operation() const;
  void setOperation(PhTextChange operation);

  void process() override;
};

// So many characters of a text from one on, and how long all of it is.
class PH_API PhTextPartNode : public PhGraphNode {
public:
  PhTextPartNode();

  void process() override;
};

// A text cut into a list at each separator.
class PH_API PhSplitTextNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSplitTextNode();
  ~PhSplitTextNode() override;

  // "\n" is a new line and "\t" a tab. Empty: into its characters.
  const std::string &separator() const;
  void setSeparator(const std::string &separator);
  bool trim() const;
  void setTrim(bool trim);
  bool keepEmpty() const;
  void setKeepEmpty(bool keep);

  void process() override;
};

// The items of a list as one text.
class PH_API PhJoinTextNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhJoinTextNode();
  ~PhJoinTextNode() override;

  const std::string &separator() const;
  void setSeparator(const std::string &separator);

  void process() override;
};

// What a text is searched for: these very characters, or a regular expression.
class PH_API PhTextSearchNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhTextSearchNode(const std::string &name);
  ~PhTextSearchNode() override;

  const std::string &find() const;
  void setFind(const std::string &text);
  bool regularExpression() const;
  void setRegularExpression(bool is);
  bool ignoreCase() const;
  void setIgnoreCase(bool ignore);

  // Whether what is looked for can be read.
  PhDiagnostic status() const;

protected:
  // Null when there is nothing to look for, with the reason in the status.
  const struct PhTextPattern *pattern(const std::string &text);
  void reportSearch(const std::string &problem);
};

// Whether and where a text has another in it.
class PH_API PhFindTextNode : public PhTextSearchNode {
public:
  PhFindTextNode();

  void process() override;
};

// A text with each place another is found at replaced.
class PH_API PhReplaceTextNode : public PhTextSearchNode {
private:
  std::string _replacement;

public:
  PhReplaceTextNode();

  const std::string &replacement() const;
  void setReplacement(const std::string &text);

  void process() override;
};

enum class PhTextCode {
  Characters, // the number of each in Unicode
  Bytes,      // of the text as UTF-8, as a file or a device has it
};

// A text as numbers, and numbers as a text.
class PH_API PhTextCodeNode : public PhGraphNode {
private:
  PhTextCode _code = PhTextCode::Characters;

public:
  PhTextCode code() const { return _code; }
  void setCode(PhTextCode code);
};

class PH_API PhTextToCodesNode : public PhTextCodeNode {
public:
  PhTextToCodesNode();

  void process() override;
};

// What is no character, or no whole one, becomes U+FFFD.
class PH_API PhCodesToTextNode : public PhTextCodeNode {
public:
  PhCodesToTextNode();

  void process() override;
};
