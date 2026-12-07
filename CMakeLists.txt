cmake_minimum_required(VERSION 3.24)
project(uno_club LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
include(CTest)
include(GNUInstallDirs)

add_library(uno_core
  src/uno.cpp
  src/cpu_player.cpp
  third_party/Gusabary_UNO/src/game/cards.cpp
)
target_include_directories(uno_core PUBLIC src third_party/Gusabary_UNO/src/game)
target_compile_features(uno_core PUBLIC cxx_std_17)

if(BUILD_TESTING)
  add_executable(uno_tests tests/uno_tests.cpp)
  target_link_libraries(uno_tests PRIVATE uno_core)
  add_test(NAME uno_tests COMMAND uno_tests)
endif()

option(UNO_BUILD_CLIENT "Build the native raylib/WebRTC client" ON)
option(UNO_USE_SYSTEM_DEPS "Use system raylib, libdatachannel, Opus, and nlohmann-json packages" OFF)
if(UNO_BUILD_CLIENT)
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  if(UNO_USE_SYSTEM_DEPS)
    find_package(raylib CONFIG REQUIRED)
    find_package(LibDataChannel CONFIG REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(OPUS REQUIRED IMPORTED_TARGET GLOBAL opus)
    add_library(Opus::opus ALIAS PkgConfig::OPUS)
    find_package(nlohmann_json CONFIG REQUIRED)
  else()
    include(FetchContent)
    set(FETCHCONTENT_QUIET FALSE)

    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(raylib
      GIT_REPOSITORY https://github.com/raysan5/raylib.git
      GIT_TAG 5.5
      GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(raylib)

    set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
    set(NO_TESTS ON CACHE BOOL "" FORCE)
    set(WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
    # Keep vendored dependencies from registering their own CTest entries.
    set(BUILD_TESTING OFF)
    set(LIBSRTP_TEST_APPS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(libdatachannel
      GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
      GIT_TAG v0.25.0
      GIT_SHALLOW TRUE
      GIT_SUBMODULES_RECURSE TRUE
    )
    FetchContent_MakeAvailable(libdatachannel)

    set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
    set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(opus
      URL https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(opus)

    set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(nlohmann_json
      GIT_REPOSITORY https://github.com/nlohmann/json.git
      GIT_TAG v3.12.0
      GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(nlohmann_json)
  endif()

  set(UNO_RAYLIB_INCLUDES "$<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>")
  if(TARGET raylib_shared)
    set(UNO_RAYLIB_LIB raylib_shared)
  else()
    set(UNO_RAYLIB_LIB raylib)
  endif()

  add_library(uno_rendering_support src/svg_loader.cpp)
  target_include_directories(uno_rendering_support PRIVATE ${UNO_RAYLIB_INCLUDES} third_party)
  target_link_libraries(uno_rendering_support PUBLIC ${UNO_RAYLIB_LIB})

  add_executable(uno_club
    src/main.cpp
    src/match_client.cpp
    src/voice_chat.cpp
    src/game_audio.cpp
    third_party/miniaudio_impl.cpp
  )
  target_include_directories(uno_club PRIVATE src third_party ${UNO_RAYLIB_INCLUDES})
  find_package(Threads REQUIRED)
  target_link_libraries(uno_club PRIVATE
    uno_core
    Threads::Threads
    ${UNO_RAYLIB_LIB}
    uno_rendering_support
    LibDataChannel::LibDataChannel
    Opus::opus
    nlohmann_json::nlohmann_json
  )
  add_custom_command(TARGET uno_club POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_CURRENT_SOURCE_DIR}/assets $<TARGET_FILE_DIR:uno_club>/assets
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_CURRENT_SOURCE_DIR}/uno.ini $<TARGET_FILE_DIR:uno_club>/uno.ini
  )
  if(WIN32 AND VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
    file(GLOB _openssl_runtime_dlls
      "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/libcrypto*.dll"
      "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/libssl*.dll"
    )
    foreach(_dll IN LISTS _openssl_runtime_dlls)
      add_custom_command(TARGET uno_club POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" $<TARGET_FILE_DIR:uno_club>
      )
    endforeach()
  endif()
  if(NOT WIN32)
    target_compile_definitions(uno_club PRIVATE
      UNO_INSTALL_DATADIR="${CMAKE_INSTALL_FULL_DATADIR}/uno-club"
      UNO_INSTALL_SYSCONFDIR="${CMAKE_INSTALL_FULL_SYSCONFDIR}"
    )
  endif()
  install(TARGETS uno_club RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(DIRECTORY assets/ DESTINATION ${CMAKE_INSTALL_DATADIR}/uno-club/assets)
  install(FILES uno.ini DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}/uno-club)
  install(FILES
    LICENSE
    third_party/Gusabary_UNO/LICENSE
    third_party/LIBDATACHANNEL_LICENSE
    third_party/LUCIDE_LICENSE
    third_party/MINIAUDIO_LICENSE
    third_party/NLOHMANN_JSON_LICENSE
    third_party/OPUS_LICENSE
    third_party/RAYLIB_LICENSE
    third_party/nanosvg/LICENSE.txt
    assets/audio/KENNEY_LICENSES.txt
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/licenses/uno-club
  )
  if(WIN32)
    target_compile_definitions(uno_club PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(uno_club PRIVATE winmm ole32 avrt uuid)
  else()
    target_link_libraries(uno_club PRIVATE dl m)
  endif()
endif()
