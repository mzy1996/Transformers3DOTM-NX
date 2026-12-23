cmake_minimum_required(VERSION 3.25)
project(t3dotm_switch LANGUAGES C CXX)

# t3dotm-wfc: el mismo camino que Transformers: War for Cybertron NX (misma editora, mismo Unreal Engine 3,
# misma consola de origen): el codigo de guest se recompila y el renderizado va por el procesador de comandos
# Xenos del SDK hasta deko3d, con un paquete de shaders compilado aparte. No usa Renut.
#
# Lo que hay que darle para construir:
#   -DREXSDK_DIR=<ruta a rexglue-sdk o al sdk de renut_nx_ultimate_base>
#   -DDEVKITPRO=<ruta a devkitPro>
#   -DT3DOTM_BUILD=<numero>
#
# El codigo generado se toma de t3dotm-wfc/generated (los mismos ficheros que produce el codegen de ReXGlue:
# sources.cmake, rexglue.cmake, *_pch.h, *_init.cpp, *_register.cpp).

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# v98 comparison build: keep all current game code and swap ONLY the graphics system to the SDK's Xenos
# command-processor + Mesa NVK (Vulkan) backend. Default OFF = the normal deko3d T3DOTM build.
option(T3DOTM_VULKAN_GRAPHICS "Use the SDK Vulkan/NVK graphics backend instead of the deko3d renderer" OFF)
# Startup-only Vulkan rewrite probes. All preconditions were validated on hardware in v104-v112;
# leave OFF for normal builds (the 251 VkShaderModule probe allocations also perturb host memory).
option(T3DOTM_VULKAN_PROBES "Run Vulkan rewrite startup probes (development only)" OFF)
# Use the new T3DOTM-native Vulkan GraphicsSystem/CommandProcessor instead of the SDK xenos plugin.
# OFF until VulkanT3dotmRenderer's draw/copy/present are implemented; the shell is still compiled.
option(T3DOTM_VULKAN_BACKEND "Use the new Vulkan T3DOTM renderer backend" OFF)

if(NOT REXSDK_DIR)
  message(FATAL_ERROR "REXSDK_DIR no esta definido: pasa la ruta del SDK de ReXGlue.")
endif()
if(NOT T3DOTM_BUILD)
  set(T3DOTM_BUILD 1)
endif()

# Vulkan-Hpp's built-in dynamic loader has no Switch branch (it #errors on an unrecognized platform);
# the SDK's NVK Vulkan provider loads the static driver itself. Tell Vulkan-Hpp not to emit that class.
if(T3DOTM_VULKAN_GRAPHICS)
  add_compile_definitions(VULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL=0)
endif()

add_subdirectory("${REXSDK_DIR}" rexglue-sdk EXCLUDE_FROM_ALL)
include("${REXSDK_DIR}/cmake/rexglue_helpers.cmake")
# rexglue_switch_add_deko3d y rexglue_switch_add_nro viven en rexglue_switch.cmake.
if(EXISTS "${REXSDK_DIR}/cmake/rexglue_switch.cmake")
  include("${REXSDK_DIR}/cmake/rexglue_switch.cmake")
endif()

# This SDK fork's Switch helper always links rex::switch_gpu, but only defines it for its deko3d branch.
# For the Vulkan/NVK comparison build restore the old Switch NVK static-driver interface (same linkage the
# earlier fix44 NVK build used): Mesa's static libvulkan.a and its libs from the Horizon SDK.
if(T3DOTM_VULKAN_GRAPHICS AND NOT TARGET rex::switch_gpu)
  add_library(rexglue_switch_gpu INTERFACE)
  add_library(rex::switch_gpu ALIAS rexglue_switch_gpu)
  target_link_directories(rexglue_switch_gpu INTERFACE
    "${REXGLUE_SWITCH_NVK_SDK}/lib" "${DEVKITPRO}/portlibs/switch/lib" "${DEVKITPRO}/libnx/lib")
  target_link_libraries(rexglue_switch_gpu INTERFACE
    vulkan expat zstd z nx vulkan expat zstd z nx stdc++ m)
  target_link_options(rexglue_switch_gpu INTERFACE -pthread)
endif()

# El SDK trae cabextract con enlaces simbolicos que Git en Windows materializa como texto.
set(mspack_sources "${REXSDK_DIR}/thirdparty/libmspack/libmspack/mspack")
if(TARGET mspack)
  set_property(TARGET mspack PROPERTY SOURCES "${mspack_sources}/lzxd.c")
  target_include_directories(mspack BEFORE PUBLIC "${mspack_sources}")
endif()

set(T3DOTM_GENERATED "${CMAKE_CURRENT_SOURCE_DIR}/../generated")
if(NOT EXISTS "${T3DOTM_GENERATED}/sources.cmake")
  message(FATAL_ERROR "falta ${T3DOTM_GENERATED}/sources.cmake (ejecuta el codegen de ReXGlue sobre el XEX)")
endif()
include("${T3DOTM_GENERATED}/sources.cmake")

add_library(t3dotm_guest OBJECT ${GENERATED_SOURCES})
target_link_libraries(t3dotm_guest PRIVATE rex::runtime)
target_include_directories(t3dotm_guest PRIVATE "${REXSDK_DIR}/switch_compat")
target_compile_options(t3dotm_guest PRIVATE -g0)
rexglue_apply_target_settings(t3dotm_guest)

# El PCH lo genera el codegen junto a los fuentes; su nombre depende del proyecto.
file(GLOB T3DOTM_PCH_CANDIDATES "${T3DOTM_GENERATED}/*_pch.h")
list(LENGTH T3DOTM_PCH_CANDIDATES T3DOTM_PCH_COUNT)
if(T3DOTM_PCH_COUNT GREATER 0)
  list(GET T3DOTM_PCH_CANDIDATES 0 T3DOTM_PCH)
  target_precompile_headers(t3dotm_guest PRIVATE "${T3DOTM_PCH}")
endif()

# Los ficheros de init/register tienen mas de 100.000 entradas y solo corren al arrancar.
foreach(_f IN LISTS GENERATED_SOURCES)
  if(_f MATCHES "_init\\.cpp$" OR _f MATCHES "_register\\.cpp$")
    set_source_files_properties("${_f}" PROPERTIES COMPILE_OPTIONS -O1 SKIP_PRECOMPILE_HEADERS ON)
  endif()
endforeach()

set(T3DOTM_APP_SOURCES main.cpp throw_probe.cpp trainer_state.cpp trainer_menu.cpp gamehan_font_16px_hei.cpp renut_base_compat.cpp)
if(NOT T3DOTM_VULKAN_GRAPHICS)
  list(APPEND T3DOTM_APP_SOURCES graphics.cpp)
else()
  # Mesa's libvulkan.a (fossilize_db.c) calls newlib's declared-but-missing flockfile/funlockfile.
  # The old NVK fix44 build carried these no-op stubs; the T3DOTM tree had dropped them along with NVK.
  list(APPEND T3DOTM_APP_SOURCES switch_stdio_lock_stubs.cpp)
  # VulkanT3dotm rewrite core (round 2/3): T3DOTM shader-pack loader and descriptor/pipeline layout built from
  # the reflected SPIR-V bindings. These become part of the new backend; they do not touch the deko3d build.
  list(APPEND T3DOTM_APP_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_shader_pack.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_descriptor_layout.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_selftest.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_descriptor_selftest.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_final_draw_test.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_renderer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_graphics_system.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_image.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_formats.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_render_targets.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_commands.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_rt_ops.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_renderer_copiar.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_readback.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_clear_probe.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_resolved_textures.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_renderer_presentar.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_renderer_dibujar.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_vertex_input.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_shader_modules.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_pipeline.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_buffer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_descriptor_pool.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_rectangle.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_texture_cache.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm/t3dotm_vk_resolve_copy.cpp")
endif()
add_executable(t3dotm ${T3DOTM_APP_SOURCES})
target_include_directories(t3dotm PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${REXSDK_DIR}/switch_compat"
  "${CMAKE_CURRENT_SOURCE_DIR}/../vulkan-t3dotm")
if(T3DOTM_VULKAN_GRAPHICS)
  target_compile_definitions(t3dotm PRIVATE T3DOTM_BUILD_ATTEMPT=${T3DOTM_BUILD} T3DOTM_THROW_PROBE=1 T3DOTM_VULKAN_GRAPHICS=1)
  if(T3DOTM_VULKAN_PROBES)
    target_compile_definitions(t3dotm PRIVATE T3DOTM_VULKAN_PROBES=1)
  endif()
  if(T3DOTM_VULKAN_BACKEND)
    target_compile_definitions(t3dotm PRIVATE T3DOTM_VULKAN_BACKEND=1)
  endif()
else()
  target_compile_definitions(t3dotm PRIVATE T3DOTM_BUILD_ATTEMPT=${T3DOTM_BUILD} T3DOTM_THROW_PROBE=1)
endif()
# El fallo del 2026-12-13 es std::uncaught_exception() en un hilo sin TLS de C++ (igual que v62 en el
# proyecto anterior): __cxa_get_globals() devuelve basura. El envoltorio da un bloque a cero.
target_link_options(t3dotm PRIVATE -Wl,--wrap=__cxa_throw -Wl,--wrap=__cxa_get_globals -Wl,--wrap=_Znwm -Wl,--wrap=_Znam -Wl,--wrap=pthread_create)
# libavutil: main.cpp incluye libavutil/lzo.h para descomprimir bloques LZO del paquete del juego.
target_sources(libavutil PRIVATE "${REXSDK_DIR}/thirdparty/FFmpeg/libavutil/lzo.c")
target_link_libraries(t3dotm PRIVATE t3dotm_guest rex::runtime libavutil)
rexglue_apply_target_settings(t3dotm)
rexglue_configure_target(t3dotm GPU_PLUGINS xenos)
if(T3DOTM_VULKAN_GRAPHICS)
  if(REXGLUE_SWITCH_DEKO3D)
    message(FATAL_ERROR "T3DOTM_VULKAN_GRAPHICS requires REXGLUE_SWITCH_DEKO3D=OFF")
  endif()
else()
  rexglue_switch_add_deko3d(t3dotm)
endif()

rexglue_switch_add_nro(t3dotm
  NAME "Transformers: Dark of the Moon"
  AUTHOR "mzy1996"
  VERSION "0.1.0"
  ICON "${CMAKE_CURRENT_SOURCE_DIR}/icon.jpg")
