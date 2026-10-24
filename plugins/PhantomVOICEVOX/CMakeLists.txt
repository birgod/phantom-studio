cmake_minimum_required(VERSION 3.16)

project(PhantomVOICEVOX)

ph_plugin_begin(VOICEVOX)

# The engine provider talks to a running VOICEVOX engine with PhHttpClient;
# nothing is linked in for it.
ph_add_plugin(VOICEVOX)
