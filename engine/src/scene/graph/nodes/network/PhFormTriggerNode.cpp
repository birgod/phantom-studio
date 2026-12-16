#include "scene/graph/nodes/network/PhFormTriggerNode.hpp"

#include "core/PhString.hpp"
#include "network/PhHttpPendingReply.hpp"
#include "network/PhWebPage.hpp"
#include "os/PhAtomicFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhWebPageResource.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/run/PhGraphDefinition.hpp"
#include "scene/graph/run/PhGraphParameterPorts.hpp"

#include <deque>
#include <format>
#include <map>
#include <random>

#include <nlohmann/json.hpp>

namespace {

using Values = std::map<std::string, PhVariant>;

struct Field {
  PhWebFormField form;
  std::string pin; // its pin's type
};

std::string pinOf(const std::string &type) {
  if (type == "number" || type == "bool")
    return type;
  return "string";
}

std::vector<Field> fieldsOf(const std::vector<std::string> &lines) {
  std::vector<Field> fields;
  for (const auto &line : lines) {
    std::string text = line;
    bool required = false;
    // "name*": the star is not part of the name.
    const size_t nameEnd = text.find_first_of("(=:");
    const size_t star = text.substr(0, nameEnd).find('*');
    if (star != std::string::npos) {
      required = true;
      text.erase(star, 1);
    }
    const auto parameter = PhGraphParameter::parse(text);
    if (!parameter || parameter->isExec() ||
        std::ranges::any_of(fields, [&](const Field &f) {
          return f.form.name == parameter->name;
        }))
      continue;
    Field field;
    field.form.name = parameter->name;
    field.form.label = parameter->description;
    field.form.required = required;
    // What the line says, before it is a pin's type.
    const std::string type =
        parameter->type == "string" ? std::string("text") : parameter->type;
    field.form.type = type == "any" ? std::string("text") : type;
    if (const auto list = parameter->fallback.getAs<std::vector<PhVariant>>()) {
      for (const auto &choice : *list)
        field.form.choices.push_back(phValueText(choice));
      if (field.form.type != "choice")
        field.form.type = "choice";
      if (!field.form.choices.empty())
        field.form.value = field.form.choices.front();
    } else if (parameter->fallback.isValid()) {
      field.form.value = phValueText(parameter->fallback);
    }
    field.pin = pinOf(field.form.type);
    fields.push_back(std::move(field));
  }
  return fields;
}

std::vector<PhGraphParameter> parametersOf(const std::vector<Field> &fields) {
  std::vector<PhGraphParameter> parameters;
  for (const auto &field : fields) {
    PhGraphParameter parameter;
    parameter.name = field.form.name;
    parameter.type = field.pin;
    parameter.description = field.form.label;
    parameters.push_back(std::move(parameter));
  }
  return parameters;
}

std::string newId() {
  static std::mt19937_64 random{std::random_device{}()};
  return std::format("{:016x}", random());
}

// A file's name as sent, without a folder to climb out with.
std::string safeName(const std::string &name) {
  const size_t slash = name.find_last_of("/\\");
  std::string out = slash == std::string::npos ? name : name.substr(slash + 1);
  for (char &c : out)
    if (std::string_view(":*?\"<>|").find(c) != std::string_view::npos ||
        static_cast<unsigned char>(c) < 0x20)
      c = '_';
  if (out.empty() || out == "." || out == "..")
    out = "file";
  return out;
}

std::string joined(const std::vector<std::string> &items) {
  std::string out;
  for (const auto &item : items)
    out += (out.empty() ? "" : ", ") + item;
  return out;
}

struct Sent {
  PhVariant event;
  std::shared_ptr<PhHttpPendingReply> reply;
  bool json = false;
};

// Answers with a page, or JSON to a program that sent JSON.
void answer(PhHttpPendingReply &reply, bool json, int status,
            const std::string &title, const std::string &message) {
  const bool failed = status >= 300;
  if (json)
    reply.answer(status,
                 nlohmann::json(failed ? nlohmann::json{{"error", message}}
                                       : nlohmann::json{{"answer", message}})
                     .dump(),
                 "application/json");
  else
    reply.answer(status, phMessagePageHtml(title, message, failed),
                 "text/html; charset=utf-8");
}

class FormHandoff : public PhGraphRunHandoff {
public:
  FormHandoff(std::shared_ptr<PhHttpPendingReply> reply, bool json,
              std::string title, std::string done)
      : reply(std::move(reply)), json(json), title(std::move(title)),
        done(std::move(done)) {}

  void ended(const PhGraphRunInfo &info) override {
    if (!reply->isOpen())
      return;
    if (info.state == PhGraphRunState::Failed)
      answer(*reply, json, 500, title, info.error);
    else if (info.state == PhGraphRunState::Stopped)
      answer(*reply, json, 503, title, "Stopped.");
    else
      answer(*reply, json, 200, title, done);
  }

  std::shared_ptr<PhHttpPendingReply> reply;
  bool json;
  std::string title;
  std::string done;
};

} // namespace

struct PhFormTriggerNode::Impl {
  PhRef<PhWebPageResource> page;
  std::string title = "Form";
  std::string description;
  std::vector<std::string> lines;
  std::vector<Field> fields;
  std::string submitLabel = "Submit";
  std::string doneMessage = "Thank you: it was sent.";

  std::unique_ptr<PhWebPageListener> listener;
  std::deque<Sent> arrived;
  Sent current;
  std::string error;
  uint64_t replySeen = 0;
  bool givesEvent = false;
  bool started = false;

  std::string html() const {
    std::vector<PhWebFormField> form;
    for (const auto &field : fields)
      form.push_back(field.form);
    return phFormPageHtml(title, description, form, submitLabel);
  }

  void listen() {
    listener.reset();
    if (const auto resource = page.shared())
      listener = resource->listen(html());
  }

  void showPage() {
    if (listener)
      listener->setPage(html());
  }

  // What was sent as the event of a run: {data, files}; why not when a field
  // that must be filled in is not.
  std::optional<PhVariant> eventOf(const PhWebPageSubmission &sent,
                                   std::string &why) const {
    auto data = std::make_shared<Values>();
    auto files = std::make_shared<std::vector<PhVariant>>();
    std::vector<std::string> missing;
    const std::string folder = "cache://uploads/" + newId();
    for (const auto &field : fields) {
      const std::string &name = field.form.name;
      PhVariant value;
      if (field.form.type == "file") {
        std::string path;
        for (const auto &part : sent.files) {
          if (part.name != name || part.content.empty())
            continue;
          path = folder + "/" + safeName(part.filename);
          if (!phWriteFileAtomically(PhFilePath::resolveString(path),
                                     part.content)) {
            why = "Could not keep " + part.filename + ".";
            return std::nullopt;
          }
          auto file = std::make_shared<Values>();
          (*file)["field"] = PhVariant(name);
          (*file)["name"] = PhVariant(part.filename);
          (*file)["path"] = PhVariant(path);
          (*file)["contentType"] = PhVariant(part.contentType);
          (*file)["size"] =
              PhVariant(static_cast<int64_t>(part.content.size()));
          files->push_back(PhVariant(std::move(file)));
          break;
        }
        value = PhVariant(path);
        if (path.empty() && field.form.required)
          missing.push_back(field.form.label.empty() ? name : field.form.label);
      } else {
        const auto given = sent.fields.find(name);
        const std::string text =
            given != sent.fields.end() ? given->second : std::string();
        if (field.form.type == "bool")
          value = PhVariant(text == "true" || text == "on" || text == "1");
        else if (field.form.type == "number")
          value = text.empty() ? PhVariant()
                               : phValueFromJson(text).value_or(PhVariant());
        else
          value = PhVariant(text);
        if (field.form.required && field.form.type != "bool" &&
            PhString::trim(text).empty())
          missing.push_back(field.form.label.empty() ? name : field.form.label);
      }
      (*data)[name] = value;
    }
    if (!missing.empty()) {
      why = "Fill in: " + joined(missing) + ".";
      return std::nullopt;
    }
    auto event = std::make_shared<Values>();
    (*event)["data"] = PhVariant(std::move(data));
    (*event)["files"] = PhVariant(std::move(files));
    return PhVariant(std::move(event));
  }
};

PhFormTriggerNode::PhFormTriggerNode() : _impl(std::make_unique<Impl>()) {
  setName("Form Trigger");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("reply");
  addInput("response", "string");
  addOutput("data", "json");
  addOutput("files", "json");
  addOutput("error", "string");
  addExecOutput("submitted");
}

PhFormTriggerNode::~PhFormTriggerNode() { onStop(); }

PhRef<PhWebPageResource> PhFormTriggerNode::page() const {
  return _impl->page.shared();
}
void PhFormTriggerNode::setPage(PhRef<PhWebPageResource> page) {
  if (_impl->page.shared() == page.shared())
    return;
  _impl->page = page.shared();
  if (_impl->started && !_impl->givesEvent)
    _impl->listen();
  notifyPropertyChanged("page");
}

#define PH_FORM_TEXT(Get, Set, field, name)                                    \
  const std::string &PhFormTriggerNode::Get() const { return _impl->field; }   \
  void PhFormTriggerNode::Set(const std::string &value) {                      \
    if (_impl->field == value)                                                 \
      return;                                                                  \
    _impl->field = value;                                                      \
    _impl->showPage();                                                         \
    notifyPropertyChanged(name);                                               \
  }

PH_FORM_TEXT(title, setTitle, title, "title")
PH_FORM_TEXT(description, setDescription, description, "description")
PH_FORM_TEXT(submitLabel, setSubmitLabel, submitLabel, "submitLabel")
PH_FORM_TEXT(doneMessage, setDoneMessage, doneMessage, "doneMessage")

#undef PH_FORM_TEXT

const std::vector<std::string> &PhFormTriggerNode::fields() const {
  return _impl->lines;
}
void PhFormTriggerNode::setFields(const std::vector<std::string> &fields) {
  if (_impl->lines == fields)
    return;
  _impl->lines = fields;
  _impl->fields = fieldsOf(fields);
  phSyncParameterPorts(*this, PhGraphPortDirection::Output,
                       parametersOf(_impl->fields),
                       {"data", "files", "error", "submitted"});
  _impl->showPage();
  notifyPropertyChanged("fields");
}

void PhFormTriggerNode::onStart() {
  PhGraphNode::onStart();
  _impl->replySeen = findInput("reply")->revision();
  _impl->current = {};
  _impl->givesEvent = triggerRole() == TriggerRole::GivesEvent;
  _impl->started = true;
  if (!_impl->givesEvent)
    _impl->listen();
}

void PhFormTriggerNode::onStop() {
  _impl->started = false;
  if (!_impl->givesEvent && _impl->current.reply &&
      _impl->current.reply->isOpen())
    answer(*_impl->current.reply, _impl->current.json, 200, _impl->title,
           _impl->doneMessage);
  for (auto &waiting : _impl->arrived)
    answer(*waiting.reply, waiting.json, 503, _impl->title, "Stopped.");
  _impl->arrived.clear();
  _impl->current = {};
  _impl->listener.reset();
}

bool PhFormTriggerNode::needsGraphTick() const {
  return _impl->started && !_impl->givesEvent;
}

void PhFormTriggerNode::give(const PhVariant &event) {
  const auto values = event.getAs<Values>();
  const auto member = [&](const char *name) {
    const auto found = values ? values->find(name) : Values::const_iterator();
    return values && found != values->end() ? found->second : PhVariant();
  };
  const PhVariant data = member("data");
  findOutput("data")->setValue(data);
  findOutput("files")->setValue(member("files"));
  const auto fields = data.getAs<Values>();
  for (const auto &field : _impl->fields) {
    auto *port = findOutput(field.form.name);
    if (!port || port->isExec())
      continue;
    const auto value =
        fields ? fields->find(field.form.name) : Values::const_iterator();
    port->setValue(fields && value != fields->end() ? value->second
                                                    : PhVariant());
  }
}

void PhFormTriggerNode::startRun(const PhVariant &event) {
  if (const auto graphRun = run())
    if (const auto handoff =
            std::dynamic_pointer_cast<FormHandoff>(graphRun->handoff)) {
      _impl->current.reply = handoff->reply;
      _impl->current.json = handoff->json;
    }
  give(event);
  trigger("submitted");
}

void PhFormTriggerNode::process() {
  if (_impl->listener)
    for (auto &taken : _impl->listener->take()) {
      std::string why;
      auto event = _impl->eventOf(taken.submission, why);
      if (!event) {
        answer(*taken.reply, taken.submission.json, 400, _impl->title, why);
        continue;
      }
      _impl->arrived.push_back(
          {std::move(*event), std::move(taken.reply), taken.submission.json});
    }
  if (const auto resource = _impl->page.shared()) {
    const PhDiagnostic status = resource->getStatus();
    _impl->error =
        status.severity == PhSeverity::Error ? status.message : std::string();
  } else {
    _impl->error = "No page: choose a Web Page asset.";
  }

  const uint64_t pulse = findInput("reply")->revision();
  if (pulse != _impl->replySeen) {
    _impl->replySeen = pulse;
    if (_impl->current.reply)
      answer(*_impl->current.reply, _impl->current.json, 200, _impl->title,
             phValueText(findInput("response")->value()));
  }
  findOutput("error")->setValue(PhVariant(_impl->error));

  if (triggerRole() == TriggerRole::StartsRuns) {
    for (auto &sent : _impl->arrived) {
      give(sent.event);
      if (startRunFor(sent.event, std::make_shared<FormHandoff>(
                                      sent.reply, sent.json, _impl->title,
                                      _impl->doneMessage))
              .empty())
        answer(*sent.reply, sent.json, 503, _impl->title, "No workflows here.");
    }
    _impl->arrived.clear();
    return;
  }

  // One at a time, a form waiting for its answer holding the next back; with
  // nothing to reply, each is answered with doneMessage as it comes out.
  const bool answered =
      !_impl->current.reply || !_impl->current.reply->isOpen();
  if (answered && !_impl->arrived.empty()) {
    _impl->current = std::move(_impl->arrived.front());
    _impl->arrived.pop_front();
    give(_impl->current.event);
    trigger("submitted");
    if (!replyWired())
      answer(*_impl->current.reply, _impl->current.json, 200, _impl->title,
             _impl->doneMessage);
  }
}

bool PhFormTriggerNode::replyWired() const {
  const PhGraphPort *reply = findInput("reply");
  auto *graph = getGraph();
  return graph && std::ranges::any_of(graph->getAllConnectionsRecursive(),
                                      [&](const PhGraphConnection *c) {
                                        return c->toPort() == reply;
                                      });
}

PH_REGISTRATION {
  PhType<PhFormTriggerNode>("FormTriggerNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta(PhMeta::StartsRuns, true)
      .type_meta("label", std::string("Form Trigger"))
      .type_meta(PhMeta::Description,
                 "Serves a form at a Web Page and fires for each one sent, "
                 "its fields on pins of their names. The sender waits for "
                 "reply, whose response is the page shown after. In a "
                 "workflow each form sent is a run of its own.")
      .property("page", &PhFormTriggerNode::page, &PhFormTriggerNode::setPage)
      .meta(PhMeta::Description, "The Web Page asset to serve the form at.")
      .property("title", &PhFormTriggerNode::title,
                &PhFormTriggerNode::setTitle)
      .meta(PhMeta::Description, "The form's heading.")
      .property("description", &PhFormTriggerNode::description,
                &PhFormTriggerNode::setDescription)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description, "What the form says under its heading.")
      .property("fields", &PhFormTriggerNode::fields,
                &PhFormTriggerNode::setFields)
      .meta(PhMeta::Description,
            "A line each: name* (type) = default: Label. * must be filled "
            "in. Types: text, paragraph, number, bool, email, password, date, "
            "file, choice (= [\"S\", \"M\"]).")
      .property("submitLabel", &PhFormTriggerNode::submitLabel,
                &PhFormTriggerNode::setSubmitLabel)
      .meta(PhMeta::Description, "What the send button says.")
      .property("doneMessage", &PhFormTriggerNode::doneMessage,
                &PhFormTriggerNode::setDoneMessage)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "What the page says once sent, when the workflow gives no "
            "response.");
}
