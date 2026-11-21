cmake_minimum_required(VERSION 3.27)

project(PhantomStreaming CXX)

ph_plugin_begin(Streaming)

# No third-party code: the HTTP server, sockets, encoders and decoders are the
# engine's; the CMAF muxer, LL-HLS, RTMP (AMF0, FLV) and RTSP/RTP are this
# plugin's.
ph_add_plugin(Streaming)
