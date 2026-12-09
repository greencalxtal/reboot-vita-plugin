cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Set VITASDK to the SDK path")
  endif()
endif()

project(reboot_menu C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

# Development build: writes a log to ux0:data/reboot-menu/.
option(REBOOT_MENU_DEBUG "Debug log" OFF)

add_executable(reboot_menu src/main.c)
target_compile_options(reboot_menu PRIVATE -std=gnu17 -O2 -Wall -Wextra -Werror -fno-builtin)
target_link_options(reboot_menu PRIVATE -nostdlib -Wl,-q)
if(REBOOT_MENU_DEBUG)
  target_compile_definitions(reboot_menu PRIVATE REBOOT_MENU_DEBUG)
endif()

target_link_libraries(reboot_menu
  taihen_stub
  SceLibKernel_stub
  SceKernelModulemgr_stub
  SceIofilemgr_stub
  SceRegistryMgr_stub
  gcc
)

vita_create_self(reboot_menu.suprx reboot_menu CONFIG reboot_menu.yml UNSAFE)
