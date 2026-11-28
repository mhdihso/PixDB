cmake_minimum_required(VERSION 3.10)

set(TARGET_NAME pixdb)

set(EXTENSION_NAME ${TARGET_NAME}_extension)

project(${TARGET_NAME})

set(CMAKE_CXX_STANDARD "17" CACHE STRING "C++ standard to enforce")
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb/stb_image.h")
  message(
    FATAL_ERROR
      "stb_image is missing; run: git submodule update --init --recursive")
endif()

include_directories(src/include)
include_directories(SYSTEM third_party/stb)

set(
  EXTENSION_SOURCES
  src/pixdb_extension.cpp
  src/functions/ascii.cpp
  src/functions/brightness.cpp
  src/functions/functions.cpp
  src/functions/image_info.cpp
  src/image/brightness.cpp
  src/image/image.cpp
  src/image/metadata.cpp
  src/image/stb_image.cpp
  src/ingestion/images.cpp
  src/ingestion/ingestion.cpp
  src/vector/vector.cpp)

build_static_extension(${TARGET_NAME} ${EXTENSION_SOURCES})
build_loadable_extension(${TARGET_NAME} " " ${EXTENSION_SOURCES})

install(
  TARGETS ${EXTENSION_NAME}
  EXPORT "${DUCKDB_EXPORT_SET}"
  LIBRARY DESTINATION "${INSTALL_LIB_DIR}"
  ARCHIVE DESTINATION "${INSTALL_LIB_DIR}")
