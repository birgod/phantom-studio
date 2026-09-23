# PhantomGemini

`gemini` uses the Gemini Interactions API. The default model is
`gemini-3.8-flash`; the user-scoped Gemini settings can override it. Credentials
come from the API key setting, `GEMINI_API_KEY`, or `GOOGLE_API_KEY`, in that order.
Requests use `store=false` and replay the complete interaction steps, including
thought signatures. Images, PDFs, and images returned by tools are supported.
Text embeddings use `gemini-embedding-2`; rebuild indexes made with the previous
`text-embedding-004` model before querying them with the new embeddings.

`antigravity` drives `agy` through its `stream-json` input and output protocol
(verified with 1.2.7). Sign in to `agy` first. Model choices use the identifiers
from `agy models`. Conversation IDs are saved and resumed with `--conversation`.
The CLI accepts text attachments; use the API provider for images and PDFs.

## Phantom MCP tools in AGY

Phantom starts its local MCP HTTP server and supplies an isolated temporary AGY
plugin through `--add-dir`. Its generated server name is `phantom_phantom`.
The temporary configuration contains the server's authentication and agent
headers; it is removed when the backend is destroyed or reset. Neither the
project's nor the user's AGY configuration is overwritten.

AGY headless mode cannot display its own permission prompts. Merge this scoped
rule into `permissions.allow` in `~/.gemini/antigravity-cli/settings.json`:

```json
{
  "permissions": {
    "allow": ["mcp(phantom_phantom/*)"]
  }
}
```

This permits AGY to reach Phantom's approval handler. Phantom still decides
whether a call is read-only and asks for approval before edits. Existing AGY
Deny/Ask rules take precedence. Other CLI tools retain the user's AGY policy;
Phantom does not pass `--dangerously-skip-permissions`. A headless permission
denial is surfaced as an error, even when AGY exits with a `SUCCESS` envelope.

## Verification

`PhantomGeminiTest` covers request/response conversion. `PhAntigravityTest`
covers streaming, sessions, errors, cancellation, MCP authentication and approval.
The disabled installed-CLI tests are opt-in. On Linux,
`DISABLED_InstalledCliUsesAuthenticatedMcpAndResumes` requires `agy` and `bwrap`;
it overlays a disposable CLI profile and serves a local Gemini model fixture,
without changing the user's CLI settings or calling a hosted model.

References: [Interactions](https://ai.google.dev/gemini-api/docs/get-started),
[embeddings](https://ai.google.dev/gemini-api/docs/embeddings),
[AGY headless](https://www.antigravity.google/docs/cli/headless/),
[plugins](https://www.antigravity.google/docs/plugins/),
[permissions](https://www.antigravity.google/docs/permissions/).
