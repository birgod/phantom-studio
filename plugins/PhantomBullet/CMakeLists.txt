cmake_minimum_required(VERSION 3.16)

project(PhantomBullet)

ph_plugin_begin(Bullet)

if(USE_CONAN)
    conan_install()
endif()

find_package(Bullet CONFIG REQUIRED)

ph_add_plugin(Bullet
    LINK Bullet::Bullet)
