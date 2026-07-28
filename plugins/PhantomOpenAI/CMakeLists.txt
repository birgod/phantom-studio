cmake_minimum_required(VERSION 3.16)

project(PhantomOpenAI)

ph_plugin_begin(OpenAI)

# Keep SDK dependencies out of Core. OpenAI API calls use PhHttpClient over
# raw HTTPS.
ph_add_plugin(OpenAI)
