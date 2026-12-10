cmake_minimum_required(VERSION 3.22)
project(levi_ai_chat LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# Pin to a stable release (main branch mat use karo)
FetchContent_Declare(
    preloader_android
    GIT_REPOSITORY https://github.com/LiteLDev/preloader-android.git
    GIT_TAG        0.2.3
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(preloader_android)

add_library(ai_chat SHARED src/AiChatMod.cpp)

target_include_directories(ai_chat PRIVATE
    "${preloader_android_SOURCE_DIR}/include"
)

# IMPORTANT: preloader ko properly link karo
target_link_libraries(ai_chat PRIVATE preloader)

target_compile_options(ai_chat PRIVATE
    -Wall -Wextra
    -fvisibility=hidden
    -fvisibility-inlines-hidden
)

# YE LINE HATA DO (yeh problem ki wajah thi):
# target_link_options(ai_chat PRIVATE -Wl,--unresolved-symbols=ignore-all)

set_target_properties(ai_chat PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out"
    OUTPUT_NAME "ai_chat"
)
