cmake_minimum_required(VERSION 3.27)

project(PhantomBullet)

ph_plugin_begin(Bullet)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# Global: the VRM plugin's physics tests compile this backend's provider and
# link what it links, from their own directory.
find_package(Bullet CONFIG REQUIRED GLOBAL)

ph_add_plugin(Bullet
    LINK Bullet::Bullet)
