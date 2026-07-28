cmake_minimum_required(VERSION 3.16)

project(PhantomJetson)

ph_plugin_begin(Jetson)

# The shared c-periphery backend lives in the PhantomCPeriphery plugin; the
# manifest declares it with link = true, so ph_add_plugin links it and
# points the rpath at its bundle.
ph_add_plugin(Jetson)
