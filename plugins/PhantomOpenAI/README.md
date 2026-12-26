# PhantomOpenAI

OpenAI API and Codex providers for the AI server.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_OPENAI=ON
```

## Notes

- The API provider needs an OpenAI API key (the setting or `OPENAI_API_KEY`). The Codex provider needs the `codex` CLI installed and signed in; with no model chosen it uses the one in `~/.codex/config.toml`.
- Servers compatible with OpenAI (LM Studio, vLLM, llama.cpp's server) work by pointing `baseUrl` at them; no key is needed there. `api = Auto` talks to them by Chat Completions and to OpenAI by the Responses API. A local thinking model is several times faster with `reasoningEffort = none`.
- Ollama has its own plugin, PhantomOllama, which speaks Ollama's own API.
