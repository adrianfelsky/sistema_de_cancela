# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION 3.5)

file(MAKE_DIRECTORY
  "/home/adrianfelsky/ESP32/esp-idf/components/bootloader/subproject"
  "/home/adrianfelsky/ESP32/projeto/build/bootloader"
  "/home/adrianfelsky/ESP32/projeto/build/bootloader-prefix"
  "/home/adrianfelsky/ESP32/projeto/build/bootloader-prefix/tmp"
  "/home/adrianfelsky/ESP32/projeto/build/bootloader-prefix/src/bootloader-stamp"
  "/home/adrianfelsky/ESP32/projeto/build/bootloader-prefix/src"
  "/home/adrianfelsky/ESP32/projeto/build/bootloader-prefix/src/bootloader-stamp"
)

set(configSubDirs )
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "/home/adrianfelsky/ESP32/projeto/build/bootloader-prefix/src/bootloader-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "/home/adrianfelsky/ESP32/projeto/build/bootloader-prefix/src/bootloader-stamp${cfgdir}") # cfgdir has leading slash
endif()
