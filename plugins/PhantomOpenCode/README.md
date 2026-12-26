# PhantomOpenCode

OpenCode, the CLI, for the AI server: an agent with its own tools and login, on
any model it reaches (its free ones, a provider's, a local server's).

## Dependencies

None beyond the engine. OpenCode itself (version 2) is installed separately
(<https://opencode.ai>). Its free models need no login; for the others run
`opencode auth login` in a terminal.

## Build

```sh
cmake -B build -DPH_ENABLE_OPENCODE=ON
```

## Notes

- It is driven over the Agent Client Protocol (`opencode acp`), by a private
  server that ends with the conversation's process.
- OpenCode runs commands and edits files without asking unless it is told to.
  Here it always asks, in the same card as Phantom's own tools, whatever its
  configuration allows. Refusing one ends the turn.
- A model is named `provider/model`, or `provider/model/variant` for a
  reasoning effort.
- Your own OpenCode configuration (providers, MCP servers, instructions)
  applies in the agent panel. An LLM node or a graph's Agent node gets none of
  its tools, but OpenCode still adds a global `AGENTS.md` from its
  configuration folder.
- The test against the installed CLI is off by default:
  `PhantomOpenCodeTest --gtest_also_run_disabled_tests`.
