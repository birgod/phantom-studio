cmake_minimum_required(VERSION 3.27)

project(PhantomBullet)

ph_plugin_begin(Bullet)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(Bullet CONFIG REQUIRED)

ph_add_plugin(Bullet
    LINK Bullet::Bullet)
