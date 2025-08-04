# Минимальная версия CMake
cmake_minimum_required(VERSION 3.5)

# Включение проекта ESP-IDF
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Указание имени проекта
project(aquabox)

# Указание дополнительных директорий компонентов, если нужно (опционально)
set(EXTRA_COMPONENT_DIRS ${CMAKE_SOURCE_DIR}/components/arduino)
set(EXTRA_COMPONENT_DIRS "main/components")
