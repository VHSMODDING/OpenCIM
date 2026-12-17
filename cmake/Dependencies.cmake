include(FetchContent)

if(NOT OPENCIM_BUNDLED_ZLIB)
  find_package(ZLIB QUIET)
endif()
if(NOT TARGET ZLIB::ZLIB)
  message(STATUS "Using bundled zlib")
  set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
  set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
  set(ZLIB_INSTALL OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(zlib GIT_REPOSITORY https://github.com/madler/zlib.git GIT_TAG v1.3.2 GIT_SHALLOW ON EXCLUDE_FROM_ALL SYSTEM)
  FetchContent_MakeAvailable(zlib)
  if(NOT TARGET ZLIB::ZLIB)
    add_library(ZLIB::ZLIB ALIAS zlibstatic)
  endif()
endif()

if(OPENCIM_BUILD_APP OR OPENCIM_BUILD_TESTS)
  # A single header, its own build files are not used.
  FetchContent_Declare(miniaudio GIT_REPOSITORY https://github.com/mackron/miniaudio.git GIT_TAG 0.11.26 GIT_SHALLOW ON SOURCE_SUBDIR none)
  FetchContent_MakeAvailable(miniaudio)
endif()

if(OPENCIM_BUILD_APP)
  set(OpenGL_GL_PREFERENCE GLVND)
  find_package(OpenGL REQUIRED)

  find_package(SDL3 3.2 CONFIG QUIET)
  if(NOT SDL3_FOUND)
    message(STATUS "Using bundled SDL3")
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3 GIT_REPOSITORY https://github.com/libsdl-org/SDL.git GIT_TAG release-3.4.22 GIT_SHALLOW ON EXCLUDE_FROM_ALL SYSTEM)
    FetchContent_MakeAvailable(SDL3)
  endif()

  FetchContent_Declare(imgui_src GIT_REPOSITORY https://github.com/ocornut/imgui.git GIT_TAG v1.93.1-docking GIT_SHALLOW ON)
  FetchContent_MakeAvailable(imgui_src)
  add_library(imgui STATIC
    ${imgui_src_SOURCE_DIR}/imgui.cpp
    ${imgui_src_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_src_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_src_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_src_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
    ${imgui_src_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp)
  target_include_directories(imgui SYSTEM PUBLIC ${imgui_src_SOURCE_DIR} ${imgui_src_SOURCE_DIR}/backends)
  target_link_libraries(imgui PUBLIC SDL3::SDL3 PRIVATE ${CMAKE_DL_LIBS})
endif()

if(OPENCIM_BUILD_TESTS)
  FetchContent_Declare(doctest GIT_REPOSITORY https://github.com/doctest/doctest.git GIT_TAG v2.5.3 GIT_SHALLOW ON EXCLUDE_FROM_ALL SYSTEM)
  set(DOCTEST_WITH_TESTS OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(doctest)
endif()
