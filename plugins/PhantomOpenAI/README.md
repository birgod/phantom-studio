# PhantomOpenAI

OpenAI API and Codex providers for the AI server.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_OPENAI=ON
```

## Notes

- The API provider needs an OpenAI API key (the setting or `OPENAI_API_KEY`). The Codex provider needs the `codex` CLI installed and signed in.
