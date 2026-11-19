cmake_minimum_required(VERSION 3.27)

project(PhantomRaspberryPi)

ph_plugin_begin(RaspberryPi)

# The shared c-periphery backend lives in the PhantomCPeriphery plugin; the
# manifest declares it with link = true, so ph_add_plugin links it and
# points the rpath at its bundle.
ph_add_plugin(RaspberryPi)
