cmake_minimum_required(VERSION 3.16)
project(cpu_raytracer_dlss CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -march=native -fno-math-errno")

# --- DLSS SDK (github.com/NVIDIA/DLSS)
set(DLSS_SDK_DIR "${CMAKE_SOURCE_DIR}/third_party/DLSS" CACHE PATH "Carpeta del DLSS SDK")
set(DLSS_SNIPPET_DIR "${DLSS_SDK_DIR}/lib/Linux_x86_64/rel")
file(GLOB DLSS_SNIPPET "${DLSS_SNIPPET_DIR}/libnvidia-ngx-dlss.so.*")
if(NOT DLSS_SNIPPET)
  message(FATAL_ERROR "No encuentro libnvidia-ngx-dlss.so en ${DLSS_SNIPPET_DIR}")
endif()

# --- Vulkan: cabeceras (paquete libvulkan-dev) y el loader del sistema
set(VULKAN_HEADERS_DIR "" CACHE PATH "Carpeta 'include' con vulkan/vulkan.h si no está instalado libvulkan-dev")
find_path(VULKAN_INCLUDE vulkan/vulkan.h HINTS ${VULKAN_HEADERS_DIR})
if(NOT VULKAN_INCLUDE)
  message(FATAL_ERROR "Faltan las cabeceras de Vulkan. Instala:  sudo apt install libvulkan-dev")
endif()
find_library(VULKAN_LIB NAMES vulkan libvulkan.so.1 REQUIRED)

find_package(SDL2 REQUIRED)
find_package(OpenMP REQUIRED)

# Ancho SIMD: vacío = automático (AVX-512 si la CPU lo tiene), o 1 / 8 / 16 para forzarlo.
set(RT_SIMD "" CACHE STRING "Carriles SIMD del raytracer: vacío=auto, 1=escalar, 8=AVX2, 16=AVX-512")

add_executable(raytracer
  src/main.cpp
  src/raytracer.cpp
  src/dlss_bridge.cpp
  src/mesh.cpp
  src/mesh_gltf.cpp)

target_include_directories(raytracer PRIVATE ${CMAKE_SOURCE_DIR}/third_party/cgltf ${VULKAN_INCLUDE} ${DLSS_SDK_DIR}/include ${SDL2_INCLUDE_DIRS})
target_compile_definitions(raytracer PRIVATE DLSS_SNIPPET_DIR=L"${DLSS_SNIPPET_DIR}")
target_compile_definitions(raytracer PRIVATE RT_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets")
target_link_libraries(raytracer PRIVATE
  ${DLSS_SDK_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a
  ${VULKAN_LIB} ${SDL2_LIBRARIES} OpenMP::OpenMP_CXX dl pthread)
if(RT_SIMD)
  target_compile_definitions(raytracer PRIVATE RT_SIMD=${RT_SIMD})
endif()

# NGX busca el "snippet" de DLSS junto al ejecutable: lo copiamos allí.
add_custom_command(TARGET raytracer POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy ${DLSS_SNIPPET} $<TARGET_FILE_DIR:raytracer>)

enable_testing()

# Versión 2: todo el render en la GPU (ver gpu/).
add_subdirectory(gpu)
