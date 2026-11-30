cmake_minimum_required(VERSION 3.24)
project(carbon LANGUAGES C CXX)

# Register our own headless executables without enabling dependency test
# scaffolding (openNURBS' BUILD_TESTING has a separate unsupported header path).
enable_testing()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(shortcuts_test tools/shortcuts_test.cpp src/shortcuts.cpp)
target_include_directories(shortcuts_test PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_executable(sketch_snap_test tools/sketch_snap_test.cpp src/sketch_snap.cpp)
target_include_directories(sketch_snap_test PRIVATE ${CMAKE_SOURCE_DIR}/src)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# ---------------------------------------------------------------------------
# Dependencies (mirrors Photon: system Vulkan/GLFW/glm; the rest is fetched)
# ---------------------------------------------------------------------------
include(FetchContent)
# openNURBS references a nonexistent opennurbs_plus_testheader.h when
# BUILD_TESTING is on (a fetched dep's include(CTest) flips it) — our tests
# are standalone executables, so keep dependency test scaffolding off.
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(FETCHCONTENT_QUIET OFF)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON)

find_package(Vulkan REQUIRED)
find_package(glfw3 REQUIRED)
find_package(glm REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(Threads REQUIRED)

if(NOT Vulkan_GLSLC_EXECUTABLE)
  find_program(Vulkan_GLSLC_EXECUTABLE glslc REQUIRED)
endif()

# OpenCASCADE for STEP/IGES import — optional: without it carbon still builds
# as an STL/OBJ/PLY viewer (SIXP_HAS_OCCT gates the STEP loader). A project-
# local minimal build (see README) is preferred over a system install.
list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/occt")
find_package(OpenCASCADE QUIET)
# Toolkits the importer and the exact modeling kernel (src/cad/kernel_*.cpp) use.
set(SIXP_OCCT_LIBS TKDESTEP TKDEIGES TKDESTL TKMesh TKTopAlgo TKBRep TKernel TKMath TKG2d
  TKG3d TKGeomBase TKGeomAlgo TKXSBase TKShHealing TKPrim TKBO TKBool TKFillet TKOffset TKFeat)
file(GLOB SIXP_CAD_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/cad/*.cpp)

FetchContent_Declare(vk_bootstrap
  GIT_REPOSITORY https://github.com/charles-lunarg/vk-bootstrap
  # Pinned to the system Vulkan headers' era (VK_HEADER_VERSION 350) — the
  # main branch tracks headers newer than the distro ships.
  GIT_TAG        v1.4.350
  GIT_SHALLOW    TRUE)
FetchContent_Declare(vma
  GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator
  GIT_TAG        3aa921224c154a0d2c43912bc88e1c42ce1f7607 # master, pinned so a clean checkout builds
  SOURCE_SUBDIR  _skip_build)
FetchContent_Declare(tinyply
  GIT_REPOSITORY https://github.com/ddiakopoulos/tinyply
  GIT_TAG        c9bb690dfe5e9105961e9e28120c48c9ae084bc6 # main, pinned so a clean checkout builds
  SOURCE_SUBDIR  _skip_build)
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui
  # Pinned: docking moves fast (1.93 dropped ImGuiCol_TabActive, which ui.cpp uses).
  GIT_TAG        ca49eff3980443a97c470e09fe55b1740cfb9584 # docking, pinned so a clean checkout builds
  SOURCE_SUBDIR  _skip_build)
FetchContent_Declare(stb
  GIT_REPOSITORY https://github.com/nothings/stb
  GIT_TAG        31c1ad37456438565541f4919958214b6e762fb4 # master, pinned so a clean checkout builds
  SOURCE_SUBDIR  _skip_build)
FetchContent_Declare(tinyexr
  GIT_REPOSITORY https://github.com/syoyo/tinyexr
  GIT_TAG        1b106618644dbf8a0935c2348ba51a2d863dd7c2 # release, pinned so a clean checkout builds
  SOURCE_SUBDIR  _skip_build)

FetchContent_MakeAvailable(vk_bootstrap vma tinyply imgui stb tinyexr)

# Scene import (src/import_*.cpp, mesh_import.hpp): glTF through cgltf (MIT),
# COLLADA and 3MF models through pugixml (MIT), USD through tinyusdz
# (Apache-2.0). All PINNED per AGENTS.md; see third_party/GEOMETRY-DEPS.md.
# 3MF packages are read with the miniz already compiled for tinyexr.
FetchContent_Declare(cgltf
  GIT_REPOSITORY https://github.com/jkuhlmann/cgltf
  GIT_TAG        360db1a95480fe102ae9c69b27c5d101167ff5ba # v1.15
  SOURCE_SUBDIR  _skip_build)
FetchContent_Declare(pugixml
  GIT_REPOSITORY https://github.com/zeux/pugixml
  GIT_TAG        ee86beb30e4973f5feffe3ce63bfa4fbadf72f38 # v1.15
  SOURCE_SUBDIR  _skip_build)
FetchContent_Declare(tinyusdz
  URL      https://github.com/lighttransport/tinyusdz/archive/a04ee0bcbd1a930e30cc40938fcee3526a6fa8eb.tar.gz # v0.9.1
  URL_HASH SHA256=5ec1a79171a8835a7dadbd28b444f27dcafedecae4bad6a488d080cbcd93a2dd
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SOURCE_SUBDIR  _skip_build)
FetchContent_MakeAvailable(cgltf pugixml tinyusdz)

# tinyusdz: only its USDA/USDC/USDZ core, layer composition and the Tydra
# render-scene converter, compiled here as one static library behind
# src/import_usd.cpp. Its viewer, Python, audio, EXR/TIFF, MaterialX and its
# own stb implementations stay out (it links Carbon's, src/stb_impl.cpp).
# Built as C++17 with its warnings silenced; GCC 13+ needs <cstdint> forced
# in (upstream headers omit it).
set(CARBON_TINYUSDZ_SOURCES
  asset-resolution.cc tinyusdz.cc xform.cc performance.cc ascii-parser.cc
  ascii-parser-basetype.cc ascii-parser-timesamples.cc ascii-parser-timesamples-array.cc
  audio-loader.cc base122.cc usda-reader.cc usdc-reader.cc usda-writer.cc usdc-writer.cc
  composition.cc crate-reader.cc crate-format.cc crate-writer.cc crate-pprint.cc path-util.cc
  prim-reconstruct.cc prim-composition.cc prim-types.cc primvar.cc str-util.cc value-pprint.cc
  value-types.cc tiny-format.cc io-util.cc image-loader.cc image-writer.cc image-util.cc
  linear-algebra.cc usdGeom.cc usdSkel.cc usdShade.cc usdLux.cc usdMtlx.cc usdObj.cc
  pprinter.cc stage.cc tydra/facial.cc tydra/prim-apply.cc tydra/scene-access.cc
  tydra/attribute-eval.cc tydra/attribute-eval-typed.cc tydra/attribute-eval-typed-animatable.cc
  tydra/attribute-eval-typed-fallback.cc tydra/attribute-eval-typed-animatable-fallback.cc
  tydra/obj-export.cc tydra/usd-export.cc tydra/shader-network.cc tydra/render-data.cc
  tydra/texture-util.cc integerCoding.cpp lz4-compression.cc)
list(TRANSFORM CARBON_TINYUSDZ_SOURCES PREPEND ${tinyusdz_SOURCE_DIR}/src/)
set_source_files_properties(${CARBON_TINYUSDZ_SOURCES} PROPERTIES COMPILE_OPTIONS "-include;cstdint")
set_source_files_properties(${tinyusdz_SOURCE_DIR}/src/external/fpng.cpp PROPERTIES
  COMPILE_DEFINITIONS FPNG_NO_SSE=1)
add_library(carbon_tinyusdz STATIC ${CARBON_TINYUSDZ_SOURCES}
  ${tinyusdz_SOURCE_DIR}/src/lz4/lz4.c ${tinyusdz_SOURCE_DIR}/src/external/fpng.cpp)
set_target_properties(carbon_tinyusdz PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
  POSITION_INDEPENDENT_CODE ON)
target_include_directories(carbon_tinyusdz SYSTEM PUBLIC ${tinyusdz_SOURCE_DIR}/src)
target_compile_definitions(carbon_tinyusdz PRIVATE TINYUSDZ_WITH_TYDRA TINYUSDZ_PRODUCTION_BUILD
  TINYUSDZ_NO_STB_IMAGE_IMPLEMENTATION TINYUSDZ_NO_STB_IMAGE_WRITE_IMPLEMENTATION)
target_compile_options(carbon_tinyusdz PRIVATE -w)

# Everything a scene import needs, shared by the app and the headless tests.
set(CARBON_IMPORT_SOURCES
  ${CMAKE_SOURCE_DIR}/src/mesh_import.cpp ${CMAKE_SOURCE_DIR}/src/scene_import.cpp
  ${CMAKE_SOURCE_DIR}/src/import_gltf.cpp ${CMAKE_SOURCE_DIR}/src/import_collada.cpp
  ${CMAKE_SOURCE_DIR}/src/import_3mf.cpp ${CMAKE_SOURCE_DIR}/src/import_usd.cpp
  ${CMAKE_SOURCE_DIR}/src/cgltf_impl.cpp ${pugixml_SOURCE_DIR}/src/pugixml.cpp)
set(CARBON_IMPORT_INCLUDES ${cgltf_SOURCE_DIR} ${pugixml_SOURCE_DIR}/src ${stb_SOURCE_DIR}
  ${tinyexr_SOURCE_DIR}/deps/miniz)

# Manifold — robust solid-mesh booleans/extrusion (Apache-2.0), PINNED per the
# dependency policy in AGENTS.md. MANIFOLD_CROSS_SECTION brings Clipper2
# (BSL-1.0) for 2D profile offset/clipping ONLY (its triangulator stays
# unused; Manifold's own triangulator handles caps). See
# third_party/GEOMETRY-DEPS.md for the license/redistribution note.
set(MANIFOLD_TEST OFF CACHE BOOL "" FORCE)
set(MANIFOLD_CROSS_SECTION ON CACHE BOOL "" FORCE)
set(MANIFOLD_PAR OFF CACHE BOOL "" FORCE)
set(MANIFOLD_CBIND OFF CACHE BOOL "" FORCE)
set(MANIFOLD_JSBIND OFF CACHE BOOL "" FORCE)
set(MANIFOLD_PYBIND OFF CACHE BOOL "" FORCE)
set(MANIFOLD_DOWNLOADS ON CACHE BOOL "" FORCE)
# Always build the pinned Clipper2 that ships with Manifold. A system
# libClipper2.a (static, non-PIC) otherwise gets linked into libmanifold.so
# and every executable fails to link with unresolved Clipper2Lib symbols.
set(MANIFOLD_USE_BUILTIN_CLIPPER2 ON CACHE BOOL "" FORCE)
FetchContent_Declare(manifold
  GIT_REPOSITORY https://github.com/elalish/manifold
  GIT_TAG        v3.5.2
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(manifold)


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

add_executable(carbon ${SIXP_SOURCES})
add_dependencies(carbon sixp_shaders)

target_include_directories(carbon PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${vma_SOURCE_DIR}/include
  ${tinyply_SOURCE_DIR}/source
  ${stb_SOURCE_DIR}
  ${tinyexr_SOURCE_DIR}
  ${tinyexr_SOURCE_DIR}/deps/miniz
  ${CARBON_IMPORT_INCLUDES})

# tinyexr's zlib (miniz) compiles as C alongside the app sources; it also
# reads 3MF packages. pugixml (COLLADA / 3MF) compiles with them.
target_sources(carbon PRIVATE ${tinyexr_SOURCE_DIR}/deps/miniz/miniz.c
  ${pugixml_SOURCE_DIR}/src/pugixml.cpp)
target_compile_definitions(carbon PRIVATE CARBON_HAS_TINYUSDZ)
target_link_libraries(carbon PRIVATE carbon_tinyusdz)

target_compile_definitions(carbon PRIVATE
  PHOTON_SHADER_DIR="${SIXP_SHADER_OUT}"
  PHOTON_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
  PHOTON_DATA_DIR="${CMAKE_SOURCE_DIR}/data"
  GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_FORCE_RADIANS
  GLM_ENABLE_EXPERIMENTAL)

target_link_libraries(carbon PRIVATE
  Vulkan::Vulkan
  glfw
  glm::glm
  Threads::Threads
  vk-bootstrap::vk-bootstrap
  imgui
  SQLite3::SQLite3
  manifold::manifold)

# Headless self-test of the EditMesh / snap core (ctest or run directly).
add_executable(edit_test tools/edit_test.cpp src/edit_mesh.cpp src/snap.cpp src/ray_bvh.cpp src/primitives.cpp)
target_include_directories(edit_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(edit_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(edit_test PRIVATE glm::glm)

# Headless camera projection regression checks. In particular, zooming out
# after a fit must not move the scene beyond a stale far clipping plane.
add_executable(camera_test tools/camera_test.cpp src/camera.cpp)
target_include_directories(camera_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(camera_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(camera_test PRIVATE glm::glm)

add_executable(selection_ui_test tools/selection_ui_test.cpp)
target_include_directories(selection_ui_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(selection_ui_test PRIVATE -UNDEBUG)

# Headless persistence, corruption, and invalidation checks for the derived
# STEP mesh cache. The injected loader keeps this target independent of OCCT.
add_executable(step_cache_test tools/step_cache_test.cpp
  src/step_cache.cpp src/step_loader.cpp src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(step_cache_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(step_cache_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(step_cache_test PRIVATE glm::glm)

# Process crash/cancel isolation and detached cache-restore preparation. This
# target is intentionally headless and carries no Vulkan/GLFW dependency.
add_executable(step_import_job_test tools/step_import_job_test.cpp
  src/step_import_job.cpp src/edit_mesh.cpp src/snap.cpp src/ray_bvh.cpp src/primitives.cpp)
target_include_directories(step_import_job_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(step_import_job_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(step_import_job_test PRIVATE glm::glm Threads::Threads)

# Headless self-test of the Photon Geometry operation layer (geom::evaluate).
file(GLOB SIXP_GEOM_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/geom/*.cpp)
add_executable(geom_test tools/geom_test.cpp ${SIXP_GEOM_SOURCES}
  src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(geom_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(geom_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(geom_test PRIVATE glm::glm manifold::manifold)

# Headless self-tests of the parametric sketch core and the sketch-feature
# replay (GEOMETRY.md "Parametric sketch features"). The solver itself has no
# kernel dependency; it links the profile layer for circle/slot tessellation.
file(GLOB SIXP_SKETCH_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/sketch/*.cpp)
add_executable(sketch_test tools/sketch_test.cpp src/sketch/sketch.cpp
  src/geom/profile.cpp src/edit_mesh.cpp)
target_include_directories(sketch_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(sketch_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(sketch_test PRIVATE glm::glm manifold::manifold)

add_executable(part_test tools/part_test.cpp ${SIXP_SKETCH_SOURCES} ${SIXP_GEOM_SOURCES}
  src/alu/jsonio.cpp src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(part_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(part_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(part_test PRIVATE glm::glm manifold::manifold)

# Headless reader of a .carbon-part: replays it and prints the feature and
# hole table (text or --json).
add_executable(part_check tools/part_check.cpp ${SIXP_SKETCH_SOURCES} ${SIXP_GEOM_SOURCES}
  src/alu/jsonio.cpp src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(part_check PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(part_check PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(part_check PRIVATE glm::glm manifold::manifold)

add_executable(operation_json_test tools/operation_json_test.cpp src/operation_json.cpp
  src/alu/jsonio.cpp ${SIXP_GEOM_SOURCES} src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(operation_json_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(operation_json_test PRIVATE glm::glm manifold::manifold)

add_executable(format_io_test tools/format_io_test.cpp src/format_io.cpp
  src/alu/jsonio.cpp src/geom/validate.cpp src/edit_mesh.cpp src/primitives.cpp
  src/import_gltf.cpp src/mesh_import.cpp src/cgltf_impl.cpp src/stb_impl.cpp)
target_include_directories(format_io_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CARBON_IMPORT_INCLUDES})
target_link_libraries(format_io_test PRIVATE glm::glm Threads::Threads)

# Headless OBJ + MTL import: imported materials, per-face assignment, the
# missing-file fallbacks, topology ops on imported ids and their persistence.
add_executable(obj_material_test tools/obj_material_test.cpp src/mesh_loader.cpp
  src/format_io.cpp src/alu/jsonio.cpp src/alu/part_mesh.cpp src/blender_export.cpp
  src/tinyply_impl.cpp src/stb_impl.cpp src/edit_mesh.cpp src/primitives.cpp
  src/import_gltf.cpp src/mesh_import.cpp src/cgltf_impl.cpp
  ${SIXP_GEOM_SOURCES})
target_include_directories(obj_material_test PRIVATE ${CMAKE_SOURCE_DIR}/src
  ${tinyply_SOURCE_DIR}/source ${CARBON_IMPORT_INCLUDES})
target_compile_definitions(obj_material_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(obj_material_test PRIVATE glm::glm manifold::manifold Threads::Threads)

# Headless scene import with materials: glTF (data-URI .gltf, external .bin,
# .glb), COLLADA, USD (.usda, references, .usdz), 3MF, coloured PLY, FBX and
# 3DM fixtures written by the test; triangle and material counts, linear
# albedo / metallic / roughness / emission, per-triangle assignment, unit
# scale and up axis, objects per node, malformed inputs, large-file timing.
add_executable(format_material_test tools/format_material_test.cpp src/mesh_loader.cpp
  src/rich_loader.cpp src/format_io.cpp src/alu/jsonio.cpp src/geom/validate.cpp
  src/tinyply_impl.cpp src/stb_impl.cpp src/edit_mesh.cpp src/primitives.cpp
  ${CARBON_IMPORT_SOURCES} ${tinyexr_SOURCE_DIR}/deps/miniz/miniz.c
  ${CMAKE_SOURCE_DIR}/third_party/ufbx/ufbx.c)
target_include_directories(format_material_test PRIVATE ${CMAKE_SOURCE_DIR}/src
  ${tinyply_SOURCE_DIR}/source ${CARBON_IMPORT_INCLUDES} ${CMAKE_SOURCE_DIR}/third_party/ufbx)
target_compile_definitions(format_material_test PRIVATE CARBON_HAS_TINYUSDZ
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(format_material_test PRIVATE glm::glm carbon_tinyusdz Threads::Threads)

add_executable(inspection_test tools/inspection_test.cpp src/inspection.cpp
  src/geom/profile.cpp src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(inspection_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(inspection_test PRIVATE glm::glm manifold::manifold)

add_executable(edge_loop_test tools/edge_loop_test.cpp src/edge_loop.cpp
  src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(edge_loop_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(edge_loop_test PRIVATE glm::glm)

add_executable(nurbs_test tools/nurbs_test.cpp src/nurbs.cpp src/alu/jsonio.cpp)
add_executable(route_display_test tools/route_display_test.cpp src/rechner/route_display.cpp
  src/rechner/document.cpp src/rechner/model.cpp src/edit_mesh.cpp)
target_include_directories(route_display_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(route_display_test PRIVATE glm::glm)
target_compile_definitions(route_display_test PRIVATE GLM_ENABLE_EXPERIMENTAL)
add_executable(rechner_json_test tools/rechner_json_test.cpp src/rechner/document.cpp
  src/rechner/model.cpp src/rechner/serialization.cpp src/alu/jsonio.cpp)
target_include_directories(rechner_json_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_json_test PRIVATE GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(rechner_json_test PRIVATE glm::glm)
target_include_directories(nurbs_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(nurbs_test PRIVATE glm::glm)

add_executable(agent_bridge_test tools/agent_bridge_test.cpp src/agent_bridge.cpp src/alu/jsonio.cpp)
target_include_directories(agent_bridge_test PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_executable(workshop_test tools/workshop_test.cpp src/rechner/workshop_audit.cpp
  src/rechner/bom.cpp src/rechner/electrical.cpp src/rechner/document.cpp src/rechner/model.cpp)
target_include_directories(workshop_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(workshop_test PRIVATE glm::glm)

# Headless self-test of the Aluframe core (catalog, sections, BOM — ALUFRAME.md).
file(GLOB SIXP_ALU_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/alu/*.cpp)
add_executable(alu_test tools/alu_test.cpp ${SIXP_ALU_SOURCES} ${SIXP_GEOM_SOURCES}
  src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(alu_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(alu_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL
  PHOTON_DATA_DIR="${CMAKE_SOURCE_DIR}/data")
target_link_libraries(alu_test PRIVATE glm::glm manifold::manifold)

# Headless self-test of the supplier-neutral Rechner assembly/document core.
file(GLOB SIXP_RECHNER_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/rechner/*.cpp)
add_executable(rechner_test tools/rechner_test.cpp ${SIXP_RECHNER_SOURCES}
  ${SIXP_ALU_SOURCES} ${SIXP_GEOM_SOURCES} src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(rechner_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL
  PHOTON_DATA_DIR="${CMAKE_SOURCE_DIR}/data")
target_link_libraries(rechner_test PRIVATE glm::glm manifold::manifold)

# Headless interaction geometry for Rechner placement, routed wire/rod
# previews, aesthetic tension cables, and kinematic joint poses.
add_executable(rechner_interaction_test tools/rechner_interaction_test.cpp
  src/rechner/model.cpp src/rechner/document.cpp src/rechner/placement.cpp
  src/rechner/routing.cpp src/rechner/kinematics.cpp)
target_include_directories(rechner_interaction_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_interaction_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(rechner_interaction_test PRIVATE glm::glm)

# Headless shared-asset render plan and flattened EditMesh compatibility path.
add_executable(rechner_materialize_test tools/rechner_materialize_test.cpp
  src/rechner/materialize.cpp src/rechner/model.cpp src/rechner/document.cpp
  src/edit_mesh.cpp)
target_include_directories(rechner_materialize_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_materialize_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(rechner_materialize_test PRIVATE glm::glm)

# Headless component tree: nesting, stacks, typed links (rigid / revolute /
# slider) evaluated as a kinematic tree, reparenting and the record round trip.
add_executable(rechner_tree_test tools/rechner_tree_test.cpp
  src/rechner/tree.cpp src/rechner/materialize.cpp src/rechner/model.cpp
  src/rechner/document.cpp src/rechner/serialization.cpp src/alu/jsonio.cpp
  src/edit_mesh.cpp)
target_include_directories(rechner_tree_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_tree_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(rechner_tree_test PRIVATE glm::glm)

# Headless electrical connectivity rules and deterministic ideal-DC runtime.
add_executable(rechner_electrical_test tools/rechner_electrical_test.cpp
  src/rechner/electrical.cpp src/rechner/model.cpp src/rechner/document.cpp)
target_include_directories(rechner_electrical_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_electrical_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(rechner_electrical_test PRIVATE glm::glm)

# Headless typed electronics catalog and perfboard-grid placement.
add_executable(rechner_electronics_test tools/rechner_electronics_test.cpp
  src/rechner/electronics.cpp src/rechner/model.cpp src/rechner/document.cpp
  src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(rechner_electronics_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_electronics_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(rechner_electronics_test PRIVATE glm::glm)

# Headless interactive build checklist and generated manual.
add_executable(rechner_instructions_test tools/rechner_instructions_test.cpp
  src/rechner/instructions.cpp src/rechner/model.cpp)
target_include_directories(rechner_instructions_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_instructions_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(rechner_instructions_test PRIVATE glm::glm)

# Headless semantic lenses and virtualized component/object-tree projection.
add_executable(rechner_organization_test tools/rechner_organization_test.cpp
  src/rechner/organization.cpp src/rechner/model.cpp src/rechner/document.cpp)
target_include_directories(rechner_organization_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_organization_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(rechner_organization_test PRIVATE glm::glm)

# Headless truth-preserving item24 catalog -> canonical Rechner placement.
add_executable(rechner_item24_bridge_test tools/rechner_item24_bridge_test.cpp
  src/rechner/item24_bridge.cpp src/rechner/bom.cpp src/rechner/model.cpp
  src/rechner/document.cpp)
target_include_directories(rechner_item24_bridge_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_item24_bridge_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(rechner_item24_bridge_test PRIVATE glm::glm)

# Read-only embedded item24 catalog query layer (paged search + CAD provenance).
add_executable(item_catalog_test tools/item_catalog_test.cpp
  src/item_catalog.cpp src/item_browser.cpp)
target_include_directories(item_catalog_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(item_catalog_test PRIVATE SQLite3::SQLite3)

# Headless Workshop document check: validation, audit and sourced BOM without
# a window (no Vulkan, no GLFW). Not a test target; a small command-line tool.
add_executable(workshop_check tools/workshop_check.cpp src/rechner/workshop_audit.cpp
  src/rechner/bom.cpp src/rechner/electrical.cpp src/rechner/document.cpp
  src/rechner/model.cpp src/rechner/serialization.cpp src/alu/jsonio.cpp)
target_include_directories(workshop_check PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(workshop_check PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(workshop_check PRIVATE glm::glm)

# Headless self-test of the Carbon -> Blender package and instance bridge.
add_executable(blender_export_test tools/blender_export_test.cpp
  src/blender_export.cpp src/edit_mesh.cpp src/primitives.cpp)
target_include_directories(blender_export_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(blender_export_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(blender_export_test PRIVATE glm::glm)

# Offline user-curated Amazon/McMaster records and local CAD provenance.
add_executable(rechner_procurement_test tools/rechner_procurement_test.cpp
  src/rechner/procurement.cpp src/rechner/bom.cpp src/rechner/model.cpp
  src/rechner/document.cpp)
target_include_directories(rechner_procurement_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(rechner_procurement_test PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(rechner_procurement_test PRIVATE glm::glm)

# ufbx — FBX import, vendored single-file library (committed).
target_sources(carbon PRIVATE ${CMAKE_SOURCE_DIR}/third_party/ufbx/ufbx.c)
target_include_directories(carbon PRIVATE ${CMAKE_SOURCE_DIR}/third_party/ufbx)

# openNURBS — Rhino .3dm import. Vendored like OCCT (gitignored; clone
# https://github.com/mcneel/opennurbs into third_party/opennurbs to enable).
if(EXISTS ${CMAKE_SOURCE_DIR}/third_party/opennurbs/CMakeLists.txt)
  add_subdirectory(third_party/opennurbs EXCLUDE_FROM_ALL)
  target_compile_definitions(carbon PRIVATE SIXP_HAS_OPENNURBS)
  target_include_directories(carbon PRIVATE ${CMAKE_SOURCE_DIR}/third_party/opennurbs)
  # zlib (inside openNURBS) calls back into opennurbs' zcalloc — repeat the
  # archive after zlib to close the static-link cycle.
  target_link_libraries(carbon PRIVATE opennurbsStatic zlib opennurbsStatic)
  target_compile_definitions(format_material_test PRIVATE SIXP_HAS_OPENNURBS)
  target_include_directories(format_material_test PRIVATE ${CMAKE_SOURCE_DIR}/third_party/opennurbs)
  target_link_libraries(format_material_test PRIVATE opennurbsStatic zlib opennurbsStatic)
  message(STATUS "carbon: openNURBS found — .3dm import enabled")
else()
  message(STATUS "carbon: third_party/opennurbs missing — building without .3dm import")
endif()

if(OpenCASCADE_FOUND)
  message(STATUS "carbon: OpenCASCADE ${OpenCASCADE_VERSION} found — STEP import enabled")
  target_compile_definitions(carbon PRIVATE SIXP_HAS_OCCT)
  target_include_directories(carbon PRIVATE ${OpenCASCADE_INCLUDE_DIR})
  target_link_libraries(carbon PRIVATE ${SIXP_OCCT_LIBS})
  set_target_properties(carbon PROPERTIES BUILD_RPATH "${OpenCASCADE_LIBRARY_DIR}")
else()
  message(STATUS "carbon: OpenCASCADE not found — building without STEP import or exact modeling")
endif()

# Exact modeling core (GEOMETRY.md "Exact modeling core"): the timeline
# document, typed expressions and the OpenCASCADE kernel adapter. cad_test is
# the headless contract; cad_check replays a .carbon file, prints its
# timeline and bodies, and converts it (--step / --iges / --stl / --brep).
foreach(CARBON_CAD_TOOL cad_test cad_check)
  add_executable(${CARBON_CAD_TOOL} tools/${CARBON_CAD_TOOL}.cpp ${SIXP_CAD_SOURCES}
    ${SIXP_SKETCH_SOURCES} ${SIXP_GEOM_SOURCES} src/alu/jsonio.cpp src/edit_mesh.cpp
    src/primitives.cpp)
  target_include_directories(${CARBON_CAD_TOOL} PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_compile_definitions(${CARBON_CAD_TOOL} PRIVATE
    GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
  target_link_libraries(${CARBON_CAD_TOOL} PRIVATE glm::glm manifold::manifold)
  if(OpenCASCADE_FOUND)
    target_compile_definitions(${CARBON_CAD_TOOL} PRIVATE SIXP_HAS_OCCT)
    target_include_directories(${CARBON_CAD_TOOL} PRIVATE ${OpenCASCADE_INCLUDE_DIR})
    target_link_libraries(${CARBON_CAD_TOOL} PRIVATE ${SIXP_OCCT_LIBS})
    set_target_properties(${CARBON_CAD_TOOL} PROPERTIES BUILD_RPATH "${OpenCASCADE_LIBRARY_DIR}")
  endif()
endforeach()

# Headless STEP/IGES ingestion benchmark. This deliberately links only the
# importer and editable mesh path: Vulkan, GLFW, item24 SQLite, and the Carbon
# window are excluded so launch/import latency is measurable in isolation.
add_executable(step_load_benchmark tools/step_load_benchmark.cpp
  src/step_cache.cpp src/step_loader.cpp src/edit_mesh.cpp src/snap.cpp src/ray_bvh.cpp)
target_include_directories(step_load_benchmark PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(step_load_benchmark PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(step_load_benchmark PRIVATE glm::glm)

if(OpenCASCADE_FOUND)
  target_compile_definitions(step_load_benchmark PRIVATE SIXP_HAS_OCCT)
  target_include_directories(step_load_benchmark PRIVATE ${OpenCASCADE_INCLUDE_DIR})
  target_link_libraries(step_load_benchmark PRIVATE
    TKDESTEP TKDEIGES TKMesh TKTopAlgo TKBRep TKernel TKMath TKG3d TKXSBase TKShHealing)
  set_target_properties(step_load_benchmark PROPERTIES
    BUILD_RPATH "${OpenCASCADE_LIBRARY_DIR}")
endif()

# Crash-isolated STEP ingestion helper. Carbon depends on the sibling even
# when users build only --target carbon; no-OCCT builds retain the loader stub
# and report the unsupported import cleanly at runtime.
add_executable(step_load_worker tools/step_load_worker.cpp
  src/step_cache.cpp src/step_loader.cpp src/edit_mesh.cpp)
target_include_directories(step_load_worker PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(step_load_worker PRIVATE
  GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_link_libraries(step_load_worker PRIVATE glm::glm)
if(OpenCASCADE_FOUND)
  target_compile_definitions(step_load_worker PRIVATE SIXP_HAS_OCCT)
  target_include_directories(step_load_worker PRIVATE ${OpenCASCADE_INCLUDE_DIR})
  target_link_libraries(step_load_worker PRIVATE
    TKDESTEP TKDEIGES TKMesh TKTopAlgo TKBRep TKernel TKMath TKG3d TKXSBase TKShHealing)
  set_target_properties(step_load_worker PROPERTIES
    BUILD_RPATH "${OpenCASCADE_LIBRARY_DIR}")
endif()
add_dependencies(carbon step_load_worker)

get_property(CARBON_LOCAL_TARGETS DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(CARBON_TEST_TARGET IN LISTS CARBON_LOCAL_TARGETS)
  if(CARBON_TEST_TARGET MATCHES "_test$")
    add_test(NAME ${CARBON_TEST_TARGET} COMMAND $<TARGET_FILE:${CARBON_TEST_TARGET}>)
    set_tests_properties(${CARBON_TEST_TARGET} PROPERTIES
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  endif()
endforeach()

# The committed 2P box light records must keep loading: the part replays and
# every sketch stays fully defined; the assembly stays structurally valid.
# Neither check needs the untracked vendor CAD.
add_test(NAME box_light_part COMMAND $<TARGET_FILE:part_check>
  data/box-light/2p-box-light.carbon-part --require-defined)
add_test(NAME box_light_assembly COMMAND $<TARGET_FILE:workshop_check>
  data/box-light/2p-box-light.carbon-assembly)
set_tests_properties(box_light_part box_light_assembly PROPERTIES
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
