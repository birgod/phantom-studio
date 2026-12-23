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
- The API provider speaks API version `2026-10-21`, which has no sampling parameters: the Claude Model node has no `temperature`.
- The default model, `claude-opus-5-6`, needs an organization with 30-day data retention. Under zero data retention, set the model to `claude-opus-5-5`.
