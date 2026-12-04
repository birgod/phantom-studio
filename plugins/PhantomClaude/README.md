# PhantomClaude

Claude API and Claude Code providers for the AI server.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_CLAUDE=ON
```

## Notes

- The API provider needs an Anthropic API key (the setting or `ANTHROPIC_API_KEY`). The Claude Code provider needs the `claude` CLI installed and signed in.
