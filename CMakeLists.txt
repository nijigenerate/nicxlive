cmake_minimum_required(VERSION 3.20)
project(nicxlive LANGUAGES CXX)

# Allow FindBoost while CMake 3.31+ defaults to Boost Config packages only.
if(POLICY CMP0167)
  cmake_policy(SET CMP0167 OLD)
endif()

# Require modern C++
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Export all symbols on Windows when building shared
if(WIN32)
  set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()

# Toggle for shared library build
option(NICXLIVE_BUILD_SHARED "Build nicxlive as a shared library" ON)
option(NICXLIVE_BUILD_TESTS "Build nicxlive tests" ON)
option(NICXLIVE_ENABLE_DEBUG_LOG "Enable nicxlive debug log output (NJCX_ENABLE_DEBUG_LOG)" OFF)
option(NICXLIVE_ENABLE_EXTRA_OPT_FLAGS "Enable extra runtime optimization flags for Release/RelWithDebInfo builds" ON)
option(NICXLIVE_ENABLE_FAST_MATH "Enable fast-math style floating-point optimizations for Release/RelWithDebInfo" OFF)
option(NICXLIVE_ENABLE_AVX2 "Enable AVX2 code generation for Release/RelWithDebInfo builds" OFF)

# WASM (Emscripten) build toggle
option(BUILD_WASM "Build nicxlive for WebAssembly via Emscripten" OFF)

# Boost supplies property_tree/qvm headers and the typed JSON SAX parser.
# Prefer a Config package (common on Windows/vcpkg) and fall back to FindBoost.
# On MSVC we default to static, multithreaded runtime unless the user overrides.
if(WIN32 AND NOT DEFINED Boost_USE_STATIC_LIBS)
  set(Boost_USE_STATIC_LIBS ON)
endif()
if(NOT DEFINED Boost_USE_MULTITHREADED)
  set(Boost_USE_MULTITHREADED ON)
endif()

find_package(Boost 1.90 QUIET CONFIG COMPONENTS json)
if(NOT Boost_FOUND)
  find_package(Boost 1.90 REQUIRED COMPONENTS json)
endif()

if(TARGET Boost::headers)
  set(NICXLIVE_BOOST_HEADERS_TARGET Boost::headers)
elseif(TARGET Boost::boost)
  set(NICXLIVE_BOOST_HEADERS_TARGET Boost::boost)
else()
  message(FATAL_ERROR "Boost headers target not found. Ensure Boost is installed and provides Boost::headers or Boost::boost.")
endif()

if(BUILD_WASM)
  if(NOT EMSCRIPTEN AND NOT CMAKE_SYSTEM_NAME STREQUAL "Emscripten")
    message(FATAL_ERROR "BUILD_WASM=ON requires Emscripten toolchain (use emcmake).")
  endif()
  message(STATUS "Configuring for WASM (Emscripten)")
  # Exceptions are used in fmt loader/unity_native error handling paths.
  # Without this, thrown std::runtime_error becomes an abort numeric in JS.
  add_compile_options(-sALLOW_MEMORY_GROWTH=1 -sWASM=1 -fexceptions)
  add_link_options("SHELL:-sDISABLE_EXCEPTION_CATCHING=0")
endif()

function(nicxlive_apply_optimizations target_name)
  if(NICXLIVE_ENABLE_EXTRA_OPT_FLAGS)
    if(MSVC)
      target_compile_options(${target_name} PRIVATE
        $<$<CONFIG:Release>:/Ob2 /Oi /Ot /Gy /Gw /GL->
        $<$<CONFIG:RelWithDebInfo>:/Ob2 /Oi /Ot /Gy /Gw /GL->
      )
      target_link_options(${target_name} PRIVATE
        $<$<CONFIG:Release>:/OPT:REF /OPT:ICF /INCREMENTAL:NO /LTCG:OFF>
        $<$<CONFIG:RelWithDebInfo>:/OPT:REF /OPT:ICF /INCREMENTAL:NO /LTCG:OFF>
      )
      if(NICXLIVE_ENABLE_FAST_MATH)
        target_compile_options(${target_name} PRIVATE
          $<$<CONFIG:Release>:/fp:fast>
          $<$<CONFIG:RelWithDebInfo>:/fp:fast>
        )
      endif()
      if(NICXLIVE_ENABLE_AVX2)
        target_compile_options(${target_name} PRIVATE
          $<$<CONFIG:Release>:/arch:AVX2>
          $<$<CONFIG:RelWithDebInfo>:/arch:AVX2>
        )
      endif()
    else()
      target_compile_options(${target_name} PRIVATE
        $<$<CONFIG:Release>:-O3 -fno-lto>
        $<$<CONFIG:RelWithDebInfo>:-O3 -fno-lto>
      )
      if(APPLE)
        target_link_options(${target_name} PRIVATE
          $<$<CONFIG:Release>:-Wl,-dead_strip -fno-lto>
          $<$<CONFIG:RelWithDebInfo>:-Wl,-dead_strip -fno-lto>
        )
      else()
        target_compile_options(${target_name} PRIVATE
          $<$<CONFIG:Release>:-fno-semantic-interposition>
          $<$<CONFIG:RelWithDebInfo>:-fno-semantic-interposition>
        )
        target_link_options(${target_name} PRIVATE
          $<$<CONFIG:Release>:-Wl,--gc-sections -fno-lto>
          $<$<CONFIG:RelWithDebInfo>:-Wl,--gc-sections -fno-lto>
        )
      endif()
      if(NICXLIVE_ENABLE_FAST_MATH)
        target_compile_options(${target_name} PRIVATE
          $<$<CONFIG:Release>:-ffast-math>
          $<$<CONFIG:RelWithDebInfo>:-ffast-math>
        )
      endif()
      if(NICXLIVE_ENABLE_AVX2)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i[3-6]86)$")
          target_compile_options(${target_name} PRIVATE
            $<$<CONFIG:Release>:-mavx2 -mfma>
            $<$<CONFIG:RelWithDebInfo>:-mavx2 -mfma>
          )
        else()
          message(STATUS "NICXLIVE_ENABLE_AVX2 is ignored for non-x86 target: ${CMAKE_SYSTEM_PROCESSOR}")
        endif()
      endif()
    endif()
  endif()
endfunction()

set_source_files_properties(core/automation/package.cpp core/animation/animation.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/fp:strict>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")

set_source_files_properties(core/animation/player.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/fp:strict>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-fno-fast-math>")

set_source_files_properties(core/nodes/drawable.cpp core/texture.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/fp:strict>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-fno-fast-math>")

# Source Node finite guards and ordered scalar/matrix arithmetic stay precise,
# including when the optional native fast-math policy is enabled elsewhere.
set_property(SOURCE core/nodes/node.cpp APPEND PROPERTY COMPILE_OPTIONS
    "$<$<CXX_COMPILER_ID:MSVC>:/fp:strict>"
    "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>"
    "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-fno-fast-math>")

# Shapes keeps its authored scalar operation order in the normal source target.
set_source_files_properties(core/nodes/shapes.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/fp:strict>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-fno-fast-math>")

# The complete veca_ops source kernels preserve scalar/SIMD operation order.
set_source_files_properties(core/math/veca_ops.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/fp:strict>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-fno-fast-math>")

# Shared defstack scalar arithmetic preserves its authored operation order.
set_source_files_properties(core/param/deformation_ops.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/fp:strict>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>;$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-fno-fast-math>")
set(NICXLIVE_SOURCES
    core/param/deformation_ops.cpp
    core/math/veca_ops.cpp
    core/nodes/shapes.cpp
    core/compat/phobos_file_read.hpp
    core/compat/phobos_file_exception.hpp
    core/compat/phobos_unicode_cursor.hpp
    core/compat/scope_exit.hpp
    core/common/unicode_lowercase.hpp
    core/resource.hpp
    core/common/nullable_string.hpp
    core/nodes/node.hpp
    core/nodes/common.cpp
    core/nodes/initialization.cpp
    core/texture.cpp
    core/texture_loading.cpp
    core/puppet.cpp
    core/utils/snapshot.cpp
    core/utils/snapshot.hpp
    core/animation/animation.cpp
    core/animation/player.cpp
    core/unity_native.cpp
    core/runtime_state.cpp
    core/resource.cpp
    core/timing.cpp
    core/serde_reader.cpp
    core/automation/package.cpp
    core/math/camera.cpp
    utils/stb_image_impl.cpp
    utils/stb_image_write_impl.cpp
    core/render/common.cpp
    core/render/commands.cpp
    core/render/command_emitter.cpp
    core/render/backend_queue.cpp
    core/render/graph_builder.cpp
    core/render/profiler.cpp
    core/render/scheduler.cpp
    core/render/immediate.cpp
    core/render/shared_deform_buffer.cpp
    core/render/commands.cpp
    core/dbg.cpp
    core/nodes/node.cpp
    core/nodes/retained_graph.cpp
    core/nodes/part.cpp
    core/nodes/mask.cpp
    core/nodes/composite.cpp
    core/nodes/dynamic_composite.cpp
    core/nodes/projectable.cpp
    core/nodes/drawable.cpp
    core/nodes/mesh_group.cpp
    core/nodes/grid_deformer.cpp
    core/nodes/path_deformer.cpp
    core/nodes/simple_physics_driver.cpp
    core/nodes/curve.cpp
    core/nodes/deformable.cpp
    core/nodes/filter.cpp
    core/nodes/deformer/drivers/phys.cpp
    core/param/binding_deformation.cpp
    core/math/triangle.cpp
    core/math/mat3.cpp
    # math/transform.hpp is header-only
)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/NicxliveCommon.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/NicxliveImagefmt.cmake")
add_library(nicxlive STATIC ${NICXLIVE_SOURCES})
target_sources(nicxlive PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/core/utils/snapshot.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/simple_physics_driver.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/simple_physics_values.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/simple_physics_systems.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/math/camera.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/serialization_interface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/serialization_fields.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/source_attributes.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/serde_source_attributes.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/type_id.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/fmt/serialize.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/defstack.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/param/deformation_ops.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/math/veca_ops.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/math/veca.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/dynamic_composite.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/animated_part.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/shapes.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/math/serialization.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/param/parameter.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/param/binding.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/param/binding_impl.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/param/deformation_io.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/common.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/initialization.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/animation/player.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/render/immediate.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/runtime_state.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/puppet.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/resource.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/common/resource_key_map.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/common/string_key_map.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/serde_json.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/common/object_key_policy.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/shader.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/render/backend_handles.hpp")
target_link_libraries(nicxlive PUBLIC nicxlive::common nicxlive::imagefmt)
add_library(nicxlive::nicxlive ALIAS nicxlive)

target_include_directories(nicxlive
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/core
        ${CMAKE_CURRENT_SOURCE_DIR}/core/third_party
)
if(Boost_INCLUDE_DIRS)
    target_include_directories(nicxlive PUBLIC ${Boost_INCLUDE_DIRS})
endif()

target_link_libraries(nicxlive
    PUBLIC
        ${NICXLIVE_BOOST_HEADERS_TARGET}
        Boost::json
)

target_compile_features(nicxlive PUBLIC cxx_std_20)
if(NICXLIVE_ENABLE_DEBUG_LOG)
  target_compile_definitions(nicxlive PUBLIC NJCX_ENABLE_DEBUG_LOG=1)
endif()
nicxlive_apply_optimizations(nicxlive)

if(NICXLIVE_BUILD_SHARED)
  add_library(nicxlive_shared SHARED ${NICXLIVE_SOURCES})
  target_sources(nicxlive_shared PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/core/utils/snapshot.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/simple_physics_driver.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/simple_physics_values.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/simple_physics_systems.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/math/camera.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/serialization_interface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/serialization_fields.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/source_attributes.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/serde_source_attributes.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/type_id.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/fmt/serialize.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/defstack.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/param/deformation_ops.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/math/veca_ops.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/math/veca.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/dynamic_composite.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/animated_part.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/shapes.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/math/serialization.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/param/parameter.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/param/binding.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/param/binding_impl.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/param/deformation_io.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/common.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/nodes/initialization.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/animation/player.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/render/immediate.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/runtime_state.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/puppet.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/resource.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/common/resource_key_map.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/common/string_key_map.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/serde_json.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/common/object_key_policy.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/shader.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/render/backend_handles.hpp")
  target_link_libraries(nicxlive_shared PUBLIC nicxlive::common nicxlive::imagefmt)
  set_target_properties(nicxlive_shared PROPERTIES OUTPUT_NAME nicxlive)
  target_include_directories(nicxlive_shared
      PUBLIC
          ${CMAKE_CURRENT_SOURCE_DIR}/core
          ${CMAKE_CURRENT_SOURCE_DIR}/core/third_party
  )
  if(Boost_INCLUDE_DIRS)
      target_include_directories(nicxlive_shared PUBLIC ${Boost_INCLUDE_DIRS})
  endif()
  target_link_libraries(nicxlive_shared
      PUBLIC
          ${NICXLIVE_BOOST_HEADERS_TARGET}
        Boost::json
  )
  target_compile_features(nicxlive_shared PUBLIC cxx_std_20)
  if(NICXLIVE_ENABLE_DEBUG_LOG)
    target_compile_definitions(nicxlive_shared PUBLIC NJCX_ENABLE_DEBUG_LOG=1)
  endif()
  nicxlive_apply_optimizations(nicxlive_shared)
endif()

if(BUILD_WASM)
  add_executable(nicxlive_wasm wasm/main.cpp)
  target_link_libraries(nicxlive_wasm PRIVATE nicxlive::nicxlive)
  set_target_properties(nicxlive_wasm PROPERTIES OUTPUT_NAME nicxlive)
  # Keep Unity C API entrypoints and JS runtime methods required by the wasm/webgl test app.
  target_link_options(nicxlive_wasm PRIVATE
    "SHELL:-sWASM=1"
    "SHELL:-sALLOW_MEMORY_GROWTH=1"
    "SHELL:-sNO_EXIT_RUNTIME=1"
    "SHELL:-sALLOW_TABLE_GROWTH=1"
    "SHELL:-sFORCE_FILESYSTEM=1"
    "SHELL:-sEXPORTED_FUNCTIONS=['_main','_malloc','_free','_njgRuntimeInit','_njgRuntimeTerm','_njgCreateRenderer','_njgDestroyRenderer','_njgLoadPuppet','_njgUnloadPuppet','_njgBeginFrame','_njgTickPuppet','_njgEmitCommands','_njgGetSharedBuffers','_njgGetRenderTargets','_njgSetLogCallback','_njgFlushCommandBuffer','_njgGetTextureStats','_njgSetPuppetScale','_njgSetPuppetTranslation','_njgGetParameters','_njgQuery','_njgUpdateParameters','_njgGetPuppetExtData','_njgPlayAnimation','_njgPauseAnimation','_njgStopAnimation','_njgSeekAnimation','_njgGetWasmLayout']"
    "SHELL:-sEXPORTED_RUNTIME_METHODS=['addFunction','removeFunction','ccall','cwrap','UTF8ToString','stringToUTF8','lengthBytesUTF8','FS_createPath','FS_createDataFile','FS_unlink','HEAP8','HEAPU8','HEAP16','HEAPU16','HEAP32','HEAPU32','HEAPF32','HEAPF64']"
  )
endif()

if(NICXLIVE_BUILD_TESTS)
  add_executable(nicxlive_model_behavior_test tests/model_behavior_test.cpp)
  target_link_libraries(nicxlive_model_behavior_test PRIVATE nicxlive::nicxlive)
  foreach(scenario pin_unload automation_unload sine_roundtrip clone_children shallow_transform
      playback_end queue_channels texture_owner part_defaults scheduler_clear)
    add_test(NAME nicxlive_${scenario} COMMAND nicxlive_model_behavior_test ${scenario})
  endforeach()
  add_executable(nicxlive_node_cycle_lifetime_test tests/node_cycle_lifetime_test.cpp)
  target_link_libraries(nicxlive_node_cycle_lifetime_test PRIVATE nicxlive::nicxlive)
  foreach(scenario acyclic ancestor detached self_mask independent_models reparent undo_reattach
      external_root shared_root cross_model_source root_replacement deleted_subtree mask_snapshot
      welding_unload welding_remove welding_storage_control inp_cycle_roundtrip
      inp_cycle_late_failure exception_unwind repeated_unload destructor_allocation_failure
      external_release delegate_snapshot filter_snapshot children_snapshot map_snapshot
      map_entry_snapshot welding_after_reset deleted_subtree_live_model allocation_failure_recovery
      allocation_failure_textured source_texture_backend_switch
      parameter_cycle binding_snapshot parameter_links grid_filter_cycle grid_delegate_snapshot
      physics_system_cycle physics_system_snapshot projectable_cache_cycle notification_cycle path_driver_cycle path_driver_snapshot surviving_atlas_after_unload)
    add_test(NAME nicxlive_cycle_${scenario} COMMAND nicxlive_node_cycle_lifetime_test ${scenario})
  endforeach()
  add_executable(nicxlive_welding_indices_test tests/welding_indices_test.cpp)
  target_link_libraries(nicxlive_welding_indices_test PRIVATE nicxlive::nicxlive)
  add_test(NAME nicxlive_welding_indices_test COMMAND nicxlive_welding_indices_test)
  add_executable(nicxlive_rescan_render_test tests/rescan_render_test.cpp)
  target_link_libraries(nicxlive_rescan_render_test PRIVATE nicxlive::nicxlive)
  add_test(NAME nicxlive_rescan_render_test COMMAND nicxlive_rescan_render_test)
  add_executable(nicxlive_render_resource_lifetime_test tests/render_resource_lifetime_test.cpp)
  target_link_libraries(nicxlive_render_resource_lifetime_test PRIVATE nicxlive::nicxlive)
  add_test(NAME nicxlive_render_resource_lifetime_test COMMAND nicxlive_render_resource_lifetime_test)
  enable_testing()
  add_executable(nicxlive_texture_readback_test tests/texture_readback_test.cpp)
  target_link_libraries(nicxlive_texture_readback_test PRIVATE nicxlive::nicxlive)
  target_compile_features(nicxlive_texture_readback_test PRIVATE cxx_std_20)
  add_test(NAME nicxlive_texture_readback_test COMMAND nicxlive_texture_readback_test)
  add_executable(nicxlive_vec2array_test tests/vec2array_test.cpp)
  target_link_libraries(nicxlive_vec2array_test PRIVATE nicxlive::nicxlive)
  target_compile_features(nicxlive_vec2array_test PRIVATE cxx_std_20)
  nicxlive_apply_optimizations(nicxlive_vec2array_test)
  add_test(NAME nicxlive_vec2array_test COMMAND nicxlive_vec2array_test)

  add_executable(nicxlive_projectable_texture_offset_test tests/projectable_texture_offset_test.cpp)
  if(BUILD_WASM)
    target_link_options(nicxlive_projectable_texture_offset_test PRIVATE
      "SHELL:-sWASM=1"
      "SHELL:-sALLOW_MEMORY_GROWTH=1"
      "SHELL:-sNO_EXIT_RUNTIME=1"
      "SHELL:-sALLOW_TABLE_GROWTH=1"
      "SHELL:-sFORCE_FILESYSTEM=1"
      "SHELL:-sEXPORTED_FUNCTIONS=['_main','_malloc','_free','_njgRuntimeInit','_njgRuntimeTerm','_njgCreateRenderer','_njgDestroyRenderer','_njgLoadPuppet','_njgUnloadPuppet','_njgBeginFrame','_njgTickPuppet','_njgEmitCommands','_njgGetSharedBuffers','_njgGetRenderTargets','_njgSetLogCallback','_njgFlushCommandBuffer','_njgGetTextureStats','_njgSetPuppetScale','_njgSetPuppetTranslation','_njgGetParameters','_njgQuery','_njgUpdateParameters','_njgGetPuppetExtData','_njgPlayAnimation','_njgPauseAnimation','_njgStopAnimation','_njgSeekAnimation','_njgGetWasmLayout']"
      "SHELL:-sEXPORTED_RUNTIME_METHODS=['addFunction','removeFunction','ccall','cwrap','UTF8ToString','stringToUTF8','lengthBytesUTF8','FS_createPath','FS_createDataFile','FS_unlink','HEAP8','HEAPU8','HEAP16','HEAPU16','HEAP32','HEAPU32','HEAPF32','HEAPF64']"
    )
  endif()
  target_link_libraries(nicxlive_projectable_texture_offset_test PRIVATE nicxlive::nicxlive)
  target_compile_features(nicxlive_projectable_texture_offset_test PRIVATE cxx_std_20)
  nicxlive_apply_optimizations(nicxlive_projectable_texture_offset_test)
  add_test(NAME nicxlive_projectable_texture_offset_test COMMAND nicxlive_projectable_texture_offset_test)
  if(WIN32)
    get_target_property(nicxlive_json_library_type Boost::json TYPE)
    if(nicxlive_json_library_type STREQUAL "SHARED_LIBRARY")
      foreach(test_target nicxlive_rescan_render_test nicxlive_render_resource_lifetime_test
          nicxlive_texture_readback_test nicxlive_vec2array_test nicxlive_projectable_texture_offset_test
          nicxlive_welding_indices_test nicxlive_node_cycle_lifetime_test)
        add_custom_command(TARGET ${test_target} POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:Boost::json> $<TARGET_FILE_DIR:${test_target}>)
      endforeach()
    endif()
  endif()
endif()
