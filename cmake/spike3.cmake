# ---------------------------------------------------------------------------
#  Optional Stern Spike 3 subsystem (src/spike3)
#
#  Stern's third SPIKE platform: the game is a dynamically linked AArch64 Linux program (Godot, on a
#  Raspberry Pi CM4 class board). Like Spike 2 (cmake/spike2.cmake) it runs in dynarmic - here its A64
#  frontend - with Linux emulated at the system-call level, and the libraries that drive hardware
#  provided by the host. It shares Spike 2's dynarmic (cmake/spike2_dynarmic.cmake's patches) and, as
#  Chicago Gaming's, needs a 64-bit build.
#
#  Usage in a top-level CMakeLists, after pinmame_enable_spike2():
#      include(${CMAKE_SOURCE_DIR}/cmake/spike3.cmake)
#      pinmame_enable_spike3(<target>)
# ---------------------------------------------------------------------------

option(PINMAME_SPIKE3 "Build the Stern Spike 3 subsystem (src/spike3)" OFF)

set(_PINMAME_SPIKE3_LIST_DIR ${CMAKE_CURRENT_LIST_DIR})

set(_PINMAME_SPIKE3_SOURCES
   src/spike3/spike3_cpu.cpp
   src/spike3/spike3_cpuboard.cpp
   src/spike3/spike3_devices.cpp
   src/spike3/spike3_drm.cpp
   src/spike3/spike3_hle.cpp
   src/spike3/spike3_hle_audio.cpp
   src/spike3/spike3_hle_av.cpp
   src/spike3/spike3_inventory.cpp
   src/spike3/spike3_outputs.cpp
   src/spike3/spike3_patches.cpp
   src/spike3/spike3_hle_video.cpp
   src/spike3/spike3_hle_gl.cpp
   src/spike3/spike3_hle_gl_egl.cpp
   src/spike3/spike3_hle_gl_gbm.cpp
   src/spike3/spike3_hle_gl_gles.cpp
   src/spike3/spike3_hle_gl_draw.cpp
   src/spike3/spike3_hle_gl_host.cpp
   src/spike3/spike3_hle_gl_image.cpp
   src/spike3/spike3_hle_gl_objects.cpp
   src/spike3/spike3_hle_gl_query.cpp
   src/spike3/spike3_hle_libs.cpp
   src/spike3/spike3_linux.cpp
   src/spike3/spike3_memory.cpp
   src/spike3/spike3_netbridge.cpp
   src/spike3/spike3_nodes.cpp
   src/spike3/spike3_pinmame.cpp
   src/spike3/spike3_profiles.cpp
   src/spike3/spike3_root.cpp
   src/spike3/spike3_set.cpp
   src/spike3/spike3_titles.cpp
   src/spike3/spike3_vfs.cpp
)

# Standalone C++ spike_extract scaffold (target spk_extract). The Python script stays
# the active extractor until the native port is verified, so build this on request.
if(PINMAME_SPIKE3 AND NOT TARGET spk_extract)
   set(_spk_extract_dir ${_PINMAME_SPIKE3_LIST_DIR}/../scripts/spike3/spk-extract)
   set(_spk_zlib ${_PINMAME_SPIKE3_LIST_DIR}/../ext/zlib)
   add_executable(spk_extract EXCLUDE_FROM_ALL
      ${_spk_extract_dir}/spike_extract.cpp
      ${_spk_extract_dir}/spike_extract_crypto.cpp
      ${_spk_extract_dir}/spike_extract_filesystem.cpp
      ${_spk_extract_dir}/spike_extract_hash.cpp
      ${_spk_extract_dir}/spike_extract_direct.cpp
      ${_spk_extract_dir}/spike_extract_direct.cpp
      ${_spk_extract_dir}/spike_extract_image.cpp
      ${_spk_extract_dir}/spike_extract_import.cpp
      ${_spk_extract_dir}/spike_extract_zip.cpp
      ${_spk_extract_dir}/spike_extract_zip.cpp
      ${_spk_extract_dir}/spike_extract_win.cpp
      ${_spk_zlib}/adler32.c
      ${_spk_zlib}/crc32.c
      ${_spk_zlib}/inffast.c
      ${_spk_zlib}/inflate.c
      ${_spk_zlib}/inftrees.c
      ${_spk_zlib}/zutil.c)
   target_include_directories(spk_extract PRIVATE ${_spk_extract_dir}
      ${_PINMAME_SPIKE3_LIST_DIR}/../ext
      ${_spk_zlib})
   target_compile_definitions(spk_extract PRIVATE _CRT_SECURE_NO_WARNINGS)
   set_target_properties(spk_extract PROPERTIES
      CXX_STANDARD 20
      CXX_STANDARD_REQUIRED ON)
   if(MSVC)
      target_compile_options(spk_extract PRIVATE /GR /EHsc /W3 /bigobj /Zc:__cplusplus)
      target_compile_definitions(spk_extract PRIVATE _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
   else()
      target_compile_options(spk_extract PRIVATE -frtti -fno-strict-aliasing -w)
   endif()
endif()

function(_pinmame_spike3_add_libraries reference_target)
   if(MSVC)
      get_target_property(_rt ${reference_target} MSVC_RUNTIME_LIBRARY)
      if(_rt)
         set(CMAKE_MSVC_RUNTIME_LIBRARY "${_rt}")
      endif()
   endif()
   if(NOT TARGET dynarmic)
      message(FATAL_ERROR "PINMAME_SPIKE3 needs dynarmic: turn on PINMAME_SPIKE2 or PINMAME_CGC, which add it")
   endif()
   set(_srcs "")
   foreach(_s IN LISTS _PINMAME_SPIKE3_SOURCES)
      list(APPEND _srcs ${_PINMAME_SPIKE3_LIST_DIR}/../${_s})
   endforeach()
   find_package(Threads REQUIRED)
   add_library(spike3 OBJECT ${_srcs})
   target_include_directories(spike3 BEFORE PRIVATE ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3)
   target_link_libraries(spike3 PUBLIC dynarmic Threads::Threads)
   set_target_properties(spike3 PROPERTIES
      CXX_STANDARD 20
      CXX_STANDARD_REQUIRED ON
      POSITION_INDEPENDENT_CODE ON
   )
   if(MSVC)
      target_compile_options(spike3 PRIVATE /GR /EHsc /W3 /bigobj /Zc:__cplusplus)
      target_compile_definitions(spike3 PRIVATE _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
   else()
      target_compile_options(spike3 PRIVATE -frtti -fno-strict-aliasing -w)
   endif()

   # the standalone bring-up harness: a program of its own, built on request (target spike3boot)
   # (SHA-256 is Spike 2's: the plugin's library has it from there, the harness compiles it itself)
   add_executable(spike3boot EXCLUDE_FROM_ALL ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3/spike3_boot.cpp
      ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike2/spike2_crypto.cpp $<TARGET_OBJECTS:spike3>)
   target_include_directories(spike3boot BEFORE PRIVATE ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3)
   target_link_libraries(spike3boot PRIVATE dynarmic Threads::Threads)
   set_target_properties(spike3boot PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
   if(MSVC)
      target_compile_options(spike3boot PRIVATE /GR /EHsc /W3 /bigobj /Zc:__cplusplus)
      target_compile_definitions(spike3boot PRIVATE _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
   endif()

   # JIT translate-ahead regression test: block list capture, warm precompile and checksum/format checks (target spike3_test_jit)
   add_executable(spike3_test_jit EXCLUDE_FROM_ALL ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3/test_jit.cpp
      ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike2/spike2_crypto.cpp $<TARGET_OBJECTS:spike3>)
   target_include_directories(spike3_test_jit BEFORE PRIVATE ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3)
   target_link_libraries(spike3_test_jit PRIVATE dynarmic Threads::Threads)
   set_target_properties(spike3_test_jit PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
   if(MSVC)
      target_compile_options(spike3_test_jit PRIVATE /GR /EHsc /W3 /bigobj /Zc:__cplusplus)
      target_compile_definitions(spike3_test_jit PRIVATE _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
   endif()

   # Scheduler context save/reload regression test (target spike3_test_threads)
   add_executable(spike3_test_threads EXCLUDE_FROM_ALL ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3/test_threads.cpp
      ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike2/spike2_crypto.cpp $<TARGET_OBJECTS:spike3>)
   target_include_directories(spike3_test_threads BEFORE PRIVATE ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3)
   target_link_libraries(spike3_test_threads PRIVATE dynarmic Threads::Threads)
   set_target_properties(spike3_test_threads PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
   if(MSVC)
      target_compile_options(spike3_test_threads PRIVATE /GR /EHsc /W3 /bigobj /Zc:__cplusplus)
      target_compile_definitions(spike3_test_threads PRIVATE _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
   endif()

   # LCD readback regression test: scaled BGRA pixels with a padded PinMAME row stride (target spike3_test_lcd)
   add_executable(spike3_test_lcd EXCLUDE_FROM_ALL ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3/test_lcd.cpp
      ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike2/spike2_crypto.cpp $<TARGET_OBJECTS:spike3>)
   target_include_directories(spike3_test_lcd BEFORE PRIVATE ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3)
   target_link_libraries(spike3_test_lcd PRIVATE dynarmic Threads::Threads)
   set_target_properties(spike3_test_lcd PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
   if(MSVC)
      target_compile_options(spike3_test_lcd PRIVATE /GR /EHsc /W3 /bigobj /Zc:__cplusplus)
      target_compile_definitions(spike3_test_lcd PRIVATE _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
   endif()

   # device-output decoder regression test: pins, coils, fades and wide WS2812 strip frames
   # (target spike3_test_outputs)
   add_executable(spike3_test_outputs EXCLUDE_FROM_ALL ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3/test_outputs.cpp
      ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike2/spike2_crypto.cpp $<TARGET_OBJECTS:spike3>)
   target_include_directories(spike3_test_outputs BEFORE PRIVATE ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3)
   target_link_libraries(spike3_test_outputs PRIVATE dynarmic Threads::Threads)
   set_target_properties(spike3_test_outputs PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
   if(MSVC)
      target_compile_options(spike3_test_outputs PRIVATE /GR /EHsc /W3 /bigobj /Zc:__cplusplus)
      target_compile_definitions(spike3_test_outputs PRIVATE _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
   endif()

   # audio HLE regression test: gain/mute applied to already-queued samples (target spike3_test_audio)
   add_executable(spike3_test_audio EXCLUDE_FROM_ALL ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3/test_audio.cpp
      ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike2/spike2_crypto.cpp $<TARGET_OBJECTS:spike3>)
   target_include_directories(spike3_test_audio BEFORE PRIVATE ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike3)
   target_link_libraries(spike3_test_audio PRIVATE dynarmic Threads::Threads)
   set_target_properties(spike3_test_audio PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
   if(MSVC)
      target_compile_options(spike3_test_audio PRIVATE /GR /EHsc /W3 /bigobj /Zc:__cplusplus)
      target_compile_definitions(spike3_test_audio PRIVATE _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
   endif()
endfunction()

# Attach the Spike 3 subsystem to a pinmame target. No-op unless PINMAME_SPIKE3 is ON.
function(pinmame_enable_spike3 target)
   if(NOT PINMAME_SPIKE3)
      return()
   endif()
   if(NOT TARGET spike3)
      _pinmame_spike3_add_libraries(${target})
   endif()
   target_sources(${target} PRIVATE
      ${_PINMAME_SPIKE3_LIST_DIR}/../src/wpc/spike3.c
      $<TARGET_OBJECTS:spike3>)
   if(NOT PINMAME_SPIKE2)
      target_sources(${target} PRIVATE ${_PINMAME_SPIKE3_LIST_DIR}/../src/spike2/spike2_crypto.cpp)
   endif()
   set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES dynarmic)
   target_compile_definitions(${target} PRIVATE HAS_SPIKE3=1)
endfunction()
