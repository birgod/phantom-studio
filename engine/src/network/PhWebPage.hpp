#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

// The pages a Web Page asset serves for a workflow: whole documents, styles
// and script inline, so they need nothing else from the server.

// A conversation: each message is POSTed as JSON {message, session} to the
// page's own address, and the answer read from the JSON {answer} (or {error})
// that comes back. The session is kept in the browser until "New chat".
PH_API std::string phChatPageHtml(const std::string &title,
                                  const std::string &greeting);

// One field of a form.
struct PhWebFormField {
  std::string name;
  std::string label;
  // text, paragraph, number, bool, email, password, date, file, choice.
  std::string type = "text";
  bool required = false;
  // What it starts with; for a choice, the first of `choices` when empty.
  std::string value;
  std::vector<std::string> choices;
};

// A form POSTed to its own address (multipart when it has a file field).
PH_API std::string phFormPageHtml(const std::string &title,
                                  const std::string &description,
                                  const std::vector<PhWebFormField> &fields,
                                  const std::string &submitLabel);

// The controls of a Control Panel asset. The page is told what they are, and
// what they say, by the events at "<its address>/events" (panel, values,
// refused), and POSTs {control, revision, value} as JSON to its own address.
PH_API std::string phControlPanelPageHtml(const std::string &title);

// What a form says once sent: `message` as text, line breaks kept, and the way
// back to the form.
PH_API std::string phMessagePageHtml(const std::string &title,
                                     const std::string &message,
                                     bool isError = false);
