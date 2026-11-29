# SPDX-License-Identifier: MPL-2.0
cmake_minimum_required(VERSION 3.14.0)
project(matrox.card LANGUAGES C VERSION 1.0)

set(CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

include(CPM-init)
get_verstring(VERSTRING)

if(NOT TARGET pcie)
    CPMGetPackage(pcie.library)
endif()

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_SOURCE_DIR}/install" CACHE PATH "Install path" FORCE)
endif()

add_library(matrox_hardware OBJECT
    src/g200er.c
    src/hardware.c
    src/blitter.c
)

target_include_directories(matrox_hardware PRIVATE include/private)
target_link_libraries(matrox_hardware PRIVATE pcie)
target_compile_options(matrox_hardware PRIVATE -Os -m68040 -fomit-frame-pointer
    -ffreestanding -fno-builtin -fno-common -Wall -Wextra -Werror)

add_executable(matrox.card
    src/main.c
)

target_include_directories(matrox.card PRIVATE include/private)
target_compile_definitions(matrox.card PRIVATE
    VERSION_STRING="${VERSTRING}"
    LIBRARY_VERSION=${PROJECT_VERSION_MAJOR}
    LIBRARY_REVISION=${PROJECT_VERSION_MINOR}
    LIBRARY_NAME="${PROJECT_NAME}"
)
target_compile_options(matrox.card PRIVATE -Os -m68040 -fomit-frame-pointer
    -ffreestanding -fno-builtin -fno-common -Wall -Wextra -Werror)
set_property(TARGET matrox.card APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ldscript.lds")
target_link_options(matrox.card PRIVATE -m68020 -nostdlib -nostartfiles -s
    "-Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/ldscript.lds"
    "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/matrox.card.map")
target_link_libraries(matrox.card PRIVATE matrox_hardware pcie gcc)

check_rom(matrox.card matrox.card)
bin_to_header(matrox.card)

add_project_info(
    "matrox.card for AmigaOS 3.x"
    "marlon@amigadev.com (Marlon Beijer)"
    "driver/video"
    "m68k-amigaos"
)
add_aminet_readme_generator(matrox.card "matrox.card.readme")

install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/matrox.card DESTINATION Libs/Picasso96)
install(FILES README.md SOURCES.md LICENSE COPYING.Xorg DESTINATION Matrox)
