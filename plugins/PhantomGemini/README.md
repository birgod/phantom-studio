# PhantomGemini

Gemini API and Antigravity CLI providers for the AI server.

## Dependencies

None beyond the engine.

## Build

```sh
cmake -B build -DPH_ENABLE_GEMINI=ON
```

## Notes

- The API provider needs a Gemini API key: the setting, `GEMINI_API_KEY` or `GOOGLE_API_KEY`, in that order.
- The Antigravity provider needs the `agy` CLI installed and signed in. To let it call Phantom's MCP tools, add `mcp(phantom_phantom/*)` to `permissions.allow` in `~/.gemini/antigravity-cli/settings.json`; Phantom still asks before edits.
