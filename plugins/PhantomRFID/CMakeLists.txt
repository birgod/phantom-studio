cmake_minimum_required(VERSION 3.27)

project(PhantomRFID CXX)

ph_plugin_begin(RFID)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(libusb REQUIRED CONFIG)

# liblogicalaccess is LGPL, so it stays a shared library the plugin links
# against and ships beside -- never absorbed the way the MIT-licensed code
# elsewhere in the tree is (compare PhantomCPeriphery / PhantomHap).
find_package(logicalaccess CONFIG REQUIRED)

# ph_add_plugin does not export where the bundle lands, so recompute it the way
# it does. Before the call, not after: ph_add_plugin adds test/, and the test
# asserts that this is the folder liblogicalaccess loads its backends from.
ph_platform_tag(PH_LLA_PLATFORM_TAG)
set(PH_LLA_BACKEND_DIR "${PH_PLUGIN_DIR}/RFID/bin/${PH_LLA_PLATFORM_TAG}")

# The reader and card backends (LOGICALACCESS_BACKENDS, from the package) are
# opened by LLA's own LibraryManager, not linked, so they are shipped as runtime
# files. The package gives them unversioned sonames and an $ORIGIN rpath: the
# name LLA picks a file by is the name the other backends ask for, and they
# find each other in the one folder.
#
# ⚠️ mifarecards / mifareultralightcards are linked as well: the reader resolves
# a card's command set with dynamic_pointer_cast, and that needs their typeinfo
# at link time. Loading them twice is not a problem -- dlopen of an
# already-loaded soname returns the same handle -- but leaving them out is: the
# module would fail to resolve `typeinfo for logicalaccess::MifareCommands` the
# moment it is mapped.
#
# ⚠️ RUNTIME_DIRS is what vendors LLA's core DLLs and libusb-1.0.dll on
# Windows, where no rpath leads the bundler to them. One module serves every
# reader here, so without them the chips this plugin drives directly would not
# load either.
ph_add_plugin(RFID
    LINK libusb::libusb
         logicalaccess::core
         logicalaccess::mifarecards
         logicalaccess::mifareultralightcards
    RUNTIME_DIRS ${logicalaccess_BIN_DIRS_RELEASE} ${libusb_BIN_DIRS_RELEASE}
    RUNTIME_FILES ${LOGICALACCESS_BACKENDS})
