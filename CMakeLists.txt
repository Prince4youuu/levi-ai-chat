cmake_minimum_required(VERSION 3.22)
project(levi_ai_chat LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# LeviLauncher's native mod headers (header-only use; symbols resolve at runtime).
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
    GIT_TAG        11.2.0)
set(FMT_DOC OFF CACHE BOOL "" FORCE)
set(FMT_TEST OFF CACHE BOOL "" FORCE)
set(FMT_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(fmt)

add_library(ai_chat SHARED src/AiChatMod.cpp)
target_include_directories(ai_chat PRIVATE "${preloader_android_SOURCE_DIR}/include")
target_compile_options(ai_chat PRIVATE
    -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_libraries(ai_chat PRIVATE fmt::fmt-header-only)

find_library(LOG_LIB log)
if(LOG_LIB)
    target_link_libraries(ai_chat PRIVATE "${LOG_LIB}")
endif()

# The launcher's preloader provides pl::modmenu::* when the game starts.
target_link_options(ai_chat PRIVATE -Wl,--unresolved-symbols=ignore-all)

set_target_properties(ai_chat PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")
    
