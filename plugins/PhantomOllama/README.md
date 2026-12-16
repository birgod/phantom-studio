# PhantomOllama

Models Ollama runs, on this machine or another, for the AI server: chat with
tools, pictures and replies of a JSON Schema's shape, and embeddings.

## Dependencies

None beyond the engine. Ollama itself is installed separately
(<https://ollama.com>) and a model pulled (`ollama pull qwen3`).

## Build

```sh
cmake -B build -DPH_ENABLE_OLLAMA=ON
```

## Notes

- It speaks Ollama's own API (`/api/chat`, `/api/embed`, `/api/tags`), not its
  OpenAI-compatible one, which cannot set the context length or how long the
  model stays loaded.
- The live tests run against a running Ollama when `PH_OLLAMA_MODEL` names a
  pulled model (`PH_OLLAMA_MODEL=qwen3:1.7b`), and are skipped otherwise.
