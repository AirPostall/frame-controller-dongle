# Frame Dongle: ESP32-S3 firmware that turns controllers into a USB or Bluetooth gamepad.
cmake_minimum_required(VERSION 3.22)

set(PROJECT_VER "0.1.0")   # release version, shown at boot and in the app header

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(frame_dongle)
