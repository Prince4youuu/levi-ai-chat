cmake_minimum_required(VERSION 3.22)
project(levi_ai_chat LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# Headers from the exact preloader version that LeviLaunchroid bundles.
FetchContent_Declare(
    preloader_android
    GIT_REPOSITORY https://github.com/LiteLDev/preloader-android.git
    GIT_TAG        cc08b40a31471d3e2dedb267f5f17b28da2b0604)
FetchContent_GetProperties(preloader_android)
if(NOT preloader_android_POPULATED)
    FetchContent_Populate(preloader_android)
endif()

# fmt is used header-only (the preloader headers include it).
FetchContent_Declare(
    fmt
    GIT_REPOSITORY https://github.com/fmtlib/fmt.git
    GIT_TAG        11.2.0
    GIT_SHALLOW    TRUE)
FetchContent_GetProperties(fmt)
if(NOT fmt_POPULATED)
    FetchContent_Populate(fmt)
endif()

# stb_image (single header) lets "My picture" load PNG/JPG files.
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        21866938dc8288aec83f31bb02e655a0d3847cd7)
FetchContent_GetProperties(stb)
if(NOT stb_POPULATED)
    FetchContent_Populate(stb)
endif()

# Empty stand-in named libpreloader.so. It is NOT shipped. Linking against it
# only makes our .so record "I need libpreloader.so", so at runtime Android
# resolves pl::modmenu::* from the launcher's already-loaded real preloader.
file(WRITE "${CMAKE_BINARY_DIR}/stub/stub.cpp"
     "extern \"C\" void levi_ai_chat_stub() {}\n")
add_library(preloader_stub SHARED "${CMAKE_BINARY_DIR}/stub/stub.cpp")
set_target_properties(preloader_stub PROPERTIES
    OUTPUT_NAME preloader
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/stub")

add_library(ai_chat SHARED src/AiChatMod.cpp)
target_include_directories(ai_chat PRIVATE
    "${preloader_android_SOURCE_DIR}/include"
    "${fmt_SOURCE_DIR}/include"
    "${stb_SOURCE_DIR}")
target_compile_definitions(ai_chat PRIVATE FMT_HEADER_ONLY=1)
target_compile_options(ai_chat PRIVATE
    -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)

find_library(LOG_LIB log)
target_link_libraries(ai_chat PRIVATE
    -Wl,--no-as-needed preloader_stub -Wl,--as-needed)
if(LOG_LIB)
    target_link_libraries(ai_chat PRIVATE "${LOG_LIB}")
endif()

# The symbols themselves come from the launcher at runtime.
target_link_options(ai_chat PRIVATE -Wl,--unresolved-symbols=ignore-all)

set_target_properties(ai_chat PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")

# ---- second pack: AI Imagine (image generator) ----
add_library(ai_imagine SHARED src/ImagineMod.cpp)
target_include_directories(ai_imagine PRIVATE
    "${preloader_android_SOURCE_DIR}/include"
    "${fmt_SOURCE_DIR}/include"
    "${stb_SOURCE_DIR}")
target_compile_definitions(ai_imagine PRIVATE FMT_HEADER_ONLY=1)
target_compile_options(ai_imagine PRIVATE
    -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_libraries(ai_imagine PRIVATE
    -Wl,--no-as-needed preloader_stub -Wl,--as-needed)
if(LOG_LIB)
    target_link_libraries(ai_imagine PRIVATE "${LOG_LIB}")
endif()
target_link_options(ai_imagine PRIVATE -Wl,--unresolved-symbols=ignore-all)
set_target_properties(ai_imagine PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")

# ---- third pack: Friends Chat ----
add_library(levi_chat SHARED src/ChatRoomMod.cpp)
target_include_directories(levi_chat PRIVATE
    "${preloader_android_SOURCE_DIR}/include"
    "${fmt_SOURCE_DIR}/include"
    "${stb_SOURCE_DIR}")
target_compile_definitions(levi_chat PRIVATE FMT_HEADER_ONLY=1)
target_compile_options(levi_chat PRIVATE
    -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_libraries(levi_chat PRIVATE
    -Wl,--no-as-needed preloader_stub -Wl,--as-needed)
if(LOG_LIB)
    target_link_libraries(levi_chat PRIVATE "${LOG_LIB}")
endif()
target_link_options(levi_chat PRIVATE -Wl,--unresolved-symbols=ignore-all)
set_target_properties(levi_chat PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")

# ---- fourth pack: Buddy Pack ----
add_library(levi_buddy SHARED src/BuddyMod.cpp)
target_include_directories(levi_buddy PRIVATE
    "${preloader_android_SOURCE_DIR}/include"
    "${fmt_SOURCE_DIR}/include"
    "${stb_SOURCE_DIR}")
target_compile_definitions(levi_buddy PRIVATE FMT_HEADER_ONLY=1)
target_compile_options(levi_buddy PRIVATE
    -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_libraries(levi_buddy PRIVATE
    -Wl,--no-as-needed preloader_stub -Wl,--as-needed)
if(LOG_LIB)
    target_link_libraries(levi_buddy PRIVATE "${LOG_LIB}")
endif()
target_link_options(levi_buddy PRIVATE -Wl,--unresolved-symbols=ignore-all)
set_target_properties(levi_buddy PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")

# ---- fifth pack: Reply Helper (chat reply suggestions) ----
add_library(reply_helper SHARED src/ReplyMod.cpp)
target_include_directories(reply_helper PRIVATE
    "${preloader_android_SOURCE_DIR}/include"
    "${fmt_SOURCE_DIR}/include"
    "${stb_SOURCE_DIR}")
target_compile_definitions(reply_helper PRIVATE FMT_HEADER_ONLY=1)
target_compile_options(reply_helper PRIVATE
    -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_libraries(reply_helper PRIVATE
    -Wl,--no-as-needed preloader_stub -Wl,--as-needed)
if(LOG_LIB)
    target_link_libraries(reply_helper PRIVATE "${LOG_LIB}")
endif()
target_link_options(reply_helper PRIVATE -Wl,--unresolved-symbols=ignore-all)
set_target_properties(reply_helper PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")

# ---- sixth pack: English Tutor ----
add_library(english_tutor SHARED src/TutorMod.cpp)
target_include_directories(english_tutor PRIVATE
    "${preloader_android_SOURCE_DIR}/include"
    "${fmt_SOURCE_DIR}/include"
    "${stb_SOURCE_DIR}")
target_compile_definitions(english_tutor PRIVATE FMT_HEADER_ONLY=1)
target_compile_options(english_tutor PRIVATE
    -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_libraries(english_tutor PRIVATE
    -Wl,--no-as-needed preloader_stub -Wl,--as-needed)
if(LOG_LIB)
    target_link_libraries(english_tutor PRIVATE "${LOG_LIB}")
endif()
target_link_options(english_tutor PRIVATE -Wl,--unresolved-symbols=ignore-all)
set_target_properties(english_tutor PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")

# ---- ALL mods in one pack: Mystic Suite ----
add_library(mystic_suite SHARED
    src/SuiteMod.cpp src/AiChatMod.cpp src/BuddyMod.cpp src/ChatRoomMod.cpp
    src/ImagineMod.cpp src/ReplyMod.cpp src/TutorMod.cpp)
target_include_directories(mystic_suite PRIVATE
    "${preloader_android_SOURCE_DIR}/include"
    "${fmt_SOURCE_DIR}/include"
    "${stb_SOURCE_DIR}")
target_compile_definitions(mystic_suite PRIVATE FMT_HEADER_ONLY=1 LEVI_SUITE=1)
target_compile_options(mystic_suite PRIVATE
    -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_libraries(mystic_suite PRIVATE
    -Wl,--no-as-needed preloader_stub -Wl,--as-needed)
if(LOG_LIB)
    target_link_libraries(mystic_suite PRIVATE "${LOG_LIB}")
endif()
target_link_options(mystic_suite PRIVATE -Wl,--unresolved-symbols=ignore-all)
set_target_properties(mystic_suite PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")


# ---- seventh pack: AI Chat Gothic (copy of AI Chat, separate ids and settings) ----
add_library(ai_chat_gothic SHARED src/AiChatGothicMod.cpp)
target_include_directories(ai_chat_gothic PRIVATE
    "${preloader_android_SOURCE_DIR}/include"
    "${fmt_SOURCE_DIR}/include"
    "${stb_SOURCE_DIR}")
target_compile_definitions(ai_chat_gothic PRIVATE FMT_HEADER_ONLY=1)
target_compile_options(ai_chat_gothic PRIVATE
    -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_libraries(ai_chat_gothic PRIVATE
    -Wl,--no-as-needed preloader_stub -Wl,--as-needed)
if(LOG_LIB)
    target_link_libraries(ai_chat_gothic PRIVATE "${LOG_LIB}")
endif()
target_link_options(ai_chat_gothic PRIVATE -Wl,--unresolved-symbols=ignore-all)
set_target_properties(ai_chat_gothic PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out")
