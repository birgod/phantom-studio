cmake_minimum_required(VERSION 3.27)

project(PhantomClaude)

ph_plugin_begin(Claude)

# Engine headers (AI types, HTTP client, PhArchive) come transitively from
# PhEngine; the provider talks to the Claude API over raw HTTPS (no SDK).
ph_add_plugin(Claude)
