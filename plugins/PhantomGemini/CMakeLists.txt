cmake_minimum_required(VERSION 3.27)

project(PhantomGemini)

ph_plugin_begin(Gemini)

# Gemini API calls use PhHttpClient over raw HTTPS; no SDK dependency is
# pulled in.
ph_add_plugin(Gemini)
