cmake_minimum_required(VERSION 3.22)
project(levi_ai_chat LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

FetchContent_Declare(
    preloader_android
    GIT_REPOSITORY https://github.com/LiteLDev/preloader-android.git
    GIT_TAG        main
    GIT_SHALLOW    TRUE)
FetchContent_GetProperties(preloader_android)
if(NOT preloader_android_POPULATED)
    FetchContent_Populate(preloader_android)
endif()

FetchContent_Declare(
    fmt
    GIT_REPOSITORY https://github.com/fmtlib/fmt.git
    GIT_TAG        11.2.0
    GIT_SHALLOW    TRUE)
FetchContent_GetProperties(fmt)
if(NOT fmt_POPULATED)
    FetchContent_Populate(fmt)
endif()

add_library(ai_chat SHARED src/AiChatMod.cpp)
target_include_directories(ai_chat PRIVATE
    "${preloader_android_SOURCE_DIR}/include"
    "${fmt_SOURCE_DIR}/include")
target_compile_definitions(ai_chat PRIVATE FMT_HEADER_ONLY=1)
target_compile_options(ai_chat PRIVATE
    -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)

find_library(LOG_LIB log)
if(LOG_LIB)
    target_link_libraries(ai_chat PRIVATE "${LOG_LIB}")
endif()

target_link_options(ai_chat PRIVATE -Wl,--unresolved-symbols=ignore-all)

set_target_properties(ai_chat PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")
