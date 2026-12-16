cmake_minimum_required(VERSION 3.27)

project(PhantomOllama)

ph_plugin_begin(Ollama)

# Ollama's own API (/api/chat) over plain HTTP: no SDK, and none of the OpenAI
# plugin's, whose compatible endpoint cannot set the context length.
ph_add_plugin(Ollama)
