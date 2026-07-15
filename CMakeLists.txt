cmake_minimum_required(VERSION 3.24)
project(sixphoton LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# ---------------------------------------------------------------------------
# Dependencies (mirrors Photon: system Vulkan/GLFW/glm; the rest is fetched)
# ---------------------------------------------------------------------------
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON)

find_package(Vulkan REQUIRED)
find_package(glfw3 REQUIRED)
find_package(glm REQUIRED)

if(NOT Vulkan_GLSLC_EXECUTABLE)
  find_program(Vulkan_GLSLC_EXECUTABLE glslc REQUIRED)
endif()

# OpenCASCADE for STEP/IGES import — optional: without it 6photon still builds
# as an STL/OBJ/PLY viewer (SIXP_HAS_OCCT gates the STEP loader). A project-
# local minimal build (see README) is preferred over a system install.
list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/occt")
find_package(OpenCASCADE QUIET)

FetchContent_Declare(vk_bootstrap
  GIT_REPOSITORY https://github.com/charles-lunarg/vk-bootstrap
  GIT_TAG        main
  GIT_SHALLOW    TRUE)
FetchContent_Declare(vma
  GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator
  GIT_TAG        master
  GIT_SHALLOW    TRUE
  SOURCE_SUBDIR  _skip_build)
FetchContent_Declare(tinyply
  GIT_REPOSITORY https://github.com/ddiakopoulos/tinyply
  GIT_TAG        main
  GIT_SHALLOW    TRUE
  SOURCE_SUBDIR  _skip_build)
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui
  GIT_TAG        docking
  GIT_SHALLOW    TRUE
  SOURCE_SUBDIR  _skip_build)
FetchContent_Declare(stb
  GIT_REPOSITORY https://github.com/nothings/stb
  GIT_TAG        master
  GIT_SHALLOW    TRUE
  SOURCE_SUBDIR  _skip_build)
FetchContent_Declare(tinyexr
  GIT_REPOSITORY https://github.com/syoyo/tinyexr
  GIT_TAG        release
  GIT_SHALLOW    TRUE
  SOURCE_SUBDIR  _skip_build)

FetchContent_MakeAvailable(vk_bootstrap vma tinyply imgui stb tinyexr)

add_library(imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
target_include_directories(imgui PUBLIC
  ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(imgui PUBLIC Vulkan::Vulkan glfw)

# ---------------------------------------------------------------------------
# Shaders: shaders/* -> build/shaders/*.spv
# ---------------------------------------------------------------------------
set(SIXP_SHADER_OUT ${CMAKE_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SIXP_SHADER_OUT})
file(GLOB SIXP_SHADER_SRC CONFIGURE_DEPENDS
  ${CMAKE_SOURCE_DIR}/shaders/*.vert
  ${CMAKE_SOURCE_DIR}/shaders/*.frag
  ${CMAKE_SOURCE_DIR}/shaders/*.comp
  ${CMAKE_SOURCE_DIR}/shaders/*.rgen
  ${CMAKE_SOURCE_DIR}/shaders/*.rmiss
  ${CMAKE_SOURCE_DIR}/shaders/*.rchit)
set(SIXP_SPV_FILES "")
foreach(shader ${SIXP_SHADER_SRC})
  get_filename_component(fname ${shader} NAME)
  set(spv ${SIXP_SHADER_OUT}/${fname}.spv)
  add_custom_command(
    OUTPUT ${spv}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O ${shader} -o ${spv}
    DEPENDS ${shader}
    COMMENT "glslc ${fname}"
    VERBATIM)
  list(APPEND SIXP_SPV_FILES ${spv})
endforeach()
add_custom_target(sixp_shaders DEPENDS ${SIXP_SPV_FILES})

# ---------------------------------------------------------------------------
# The application
# ---------------------------------------------------------------------------
file(GLOB_RECURSE SIXP_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.cpp)

add_executable(6photon ${SIXP_SOURCES})
add_dependencies(6photon sixp_shaders)

target_include_directories(6photon PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${vma_SOURCE_DIR}/include
  ${tinyply_SOURCE_DIR}/source
  ${stb_SOURCE_DIR}
  ${tinyexr_SOURCE_DIR}
  ${tinyexr_SOURCE_DIR}/deps/miniz)

# tinyexr's zlib (miniz) compiles as C alongside the app sources.
target_sources(6photon PRIVATE ${tinyexr_SOURCE_DIR}/deps/miniz/miniz.c)

target_compile_definitions(6photon PRIVATE
  PHOTON_SHADER_DIR="${SIXP_SHADER_OUT}"
  PHOTON_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
  GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_FORCE_RADIANS
  GLM_ENABLE_EXPERIMENTAL)

target_link_libraries(6photon PRIVATE
  Vulkan::Vulkan
  glfw
  glm::glm
  vk-bootstrap::vk-bootstrap
  imgui)

# Headless self-test of the EditMesh / snap core (ctest or run directly).
add_executable(edit_test tools/edit_test.cpp src/edit_mesh.cpp src/snap.cpp src/primitives.cpp)
target_include_directories(edit_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(edit_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(edit_test PRIVATE glm::glm)

# ufbx — FBX import, vendored single-file library (committed).
target_sources(6photon PRIVATE ${CMAKE_SOURCE_DIR}/third_party/ufbx/ufbx.c)
target_include_directories(6photon PRIVATE ${CMAKE_SOURCE_DIR}/third_party/ufbx)

# openNURBS — Rhino .3dm import. Vendored like OCCT (gitignored; clone
# https://github.com/mcneel/opennurbs into third_party/opennurbs to enable).
if(EXISTS ${CMAKE_SOURCE_DIR}/third_party/opennurbs/CMakeLists.txt)
  add_subdirectory(third_party/opennurbs EXCLUDE_FROM_ALL)
  target_compile_definitions(6photon PRIVATE SIXP_HAS_OPENNURBS)
  target_include_directories(6photon PRIVATE ${CMAKE_SOURCE_DIR}/third_party/opennurbs)
  # zlib (inside openNURBS) calls back into opennurbs' zcalloc — repeat the
  # archive after zlib to close the static-link cycle.
  target_link_libraries(6photon PRIVATE opennurbsStatic zlib opennurbsStatic)
  message(STATUS "6photon: openNURBS found — .3dm import enabled")
else()
  message(STATUS "6photon: third_party/opennurbs missing — building without .3dm import")
endif()

if(OpenCASCADE_FOUND)
  message(STATUS "6photon: OpenCASCADE ${OpenCASCADE_VERSION} found — STEP import enabled")
  target_compile_definitions(6photon PRIVATE SIXP_HAS_OCCT)
  target_include_directories(6photon PRIVATE ${OpenCASCADE_INCLUDE_DIR})
  target_link_libraries(6photon PRIVATE TKDESTEP TKDEIGES TKMesh TKTopAlgo TKBRep TKernel TKMath TKG3d TKXSBase TKShHealing)
  set_target_properties(6photon PROPERTIES BUILD_RPATH "${OpenCASCADE_LIBRARY_DIR}")
else()
  message(STATUS "6photon: OpenCASCADE not found — building without STEP import")
endif()
