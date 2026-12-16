#include "scene/graph/nodes/ai/PhAddKnowledgeNode.hpp"

#include "codec/PhCodecs.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ai/PhKnowledgeBaseResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"

struct PhAddKnowledgeNode::Impl {
  PhRef<PhKnowledgeBaseResource> knowledgeRef;
  // Taken in prepareJob(), read on the worker.
  std::shared_ptr<PhKnowledgeBaseResource> jobResource;
  std::string jobText;
  std::string jobFile;
  std::string jobSource;
  // Written on the worker.
  int resultCount = 0;
  std::string resultError;
  // Published (graph thread).
  int count = 0;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhAddKnowledgeNode::PhAddKnowledgeNode() : _impl(std::make_unique<Impl>()) {
  setName("Add Knowledge");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("text", "string");
  addInput("file", "string");
  addInput("source", "string");
  addOutput("count", "number");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhAddKnowledgeNode::~PhAddKnowledgeNode() { onStop(); }

PhRef<PhKnowledgeBaseResource> PhAddKnowledgeNode::knowledgeBase() const {
  return _impl->knowledgeRef.shared();
}
void PhAddKnowledgeNode::setKnowledgeBase(
    PhRef<PhKnowledgeBaseResource> knowledgeBase) {
  if (_impl->knowledgeRef.shared() == knowledgeBase.shared())
    return;
  _impl->knowledgeRef = knowledgeBase.shared();
  notifyPropertyChanged("knowledgeBase");
}

void PhAddKnowledgeNode::onAsyncReset() {
  _impl->count = 0;
  _impl->error.clear();
}

bool PhAddKnowledgeNode::prepareJob() {
  if (!detectTrigger(findInput("trigger")->value()))
    return false;
  _impl->jobResource = _impl->knowledgeRef.shared();
  _impl->jobText = phValueText(findInput("text")->value());
  _impl->jobFile = phValueText(findInput("file")->value());
  _impl->jobSource = phValueText(findInput("source")->value());
  return true;
}

PhRequestOutcome PhAddKnowledgeNode::runRequest() {
  _impl->resultCount = 0;
  _impl->resultError.clear();
  const auto &kb = _impl->jobResource;
  if (!kb) {
    _impl->resultError = "No knowledge base: choose one.";
    return PhRequestOutcome::Failed;
  }
  std::string text = _impl->jobText;
  std::string source = _impl->jobSource;
  if (!_impl->jobFile.empty()) {
    PhDocumentText document;
    if (!PhReadDocument(_impl->jobFile, document, &_impl->resultError))
      return PhRequestOutcome::Failed;
    text = std::move(document.text);
    if (source.empty())
      source = PhFilePath::shorten(
          PhFilePath::toUtf8(PhFilePath::resolve(_impl->jobFile)));
  }
  if (text.empty()) {
    _impl->resultError = "Nothing to add: give text or file.";
    return PhRequestOutcome::Failed;
  }
  _impl->resultCount = kb->addText(source, text, _impl->resultError);
  // The provider may only have been away.
  return _impl->resultError.empty() ? PhRequestOutcome::Done
         : source.empty()           ? PhRequestOutcome::Failed
                                    : PhRequestOutcome::TryAgain;
}

void PhAddKnowledgeNode::publishResult() {
  _impl->jobResource.reset();
  _impl->count = _impl->resultCount;
  _impl->error = _impl->resultError;
  if (_impl->error.empty())
    ++_impl->donePulse;
  else
    ++_impl->failedPulse;
}

void PhAddKnowledgeNode::onProcessTick() {
  findOutput("count")->setValue(PhVariant(_impl->count));
  findOutput("error")->setValue(PhVariant(_impl->error));
  if (_impl->donePulse > 0)
    findOutput("done")->setValue(_impl->donePulse);
  if (_impl->failedPulse > 0)
    findOutput("failed")->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhAddKnowledgeNode>("AddKnowledgeNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhRequestGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Adds `text`, or `file` read as a document, to a knowledge "
                 "base as the pieces of `source` (the file's path when "
                 "empty), in place of what that source had.")
      .property("knowledgeBase", &PhAddKnowledgeNode::knowledgeBase,
                &PhAddKnowledgeNode::setKnowledgeBase)
      .meta(PhMeta::Description, "The Knowledge Base asset to add to.");
}
