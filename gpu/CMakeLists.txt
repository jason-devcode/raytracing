# Versión 2: raytracer por GPU (Vulkan ray query + RT cores) con DLSS.
# Usa las variables que define el CMakeLists.txt de la raíz (DLSS, Vulkan, SDL2, OpenMP).

# Shaders: GLSL -> SPIR-V con glslangValidator al compilar.
find_program(GLSLANG glslangValidator REQUIRED)
set(SHADER_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/raytrace.comp)
set(SHADER_SPV ${CMAKE_CURRENT_BINARY_DIR}/raytrace.spv)
add_custom_command(
  OUTPUT ${SHADER_SPV}
  COMMAND ${GLSLANG} --target-env vulkan1.2 -V ${SHADER_SRC} -o ${SHADER_SPV}
  DEPENDS ${SHADER_SRC} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/common.glsl ${CMAKE_CURRENT_SOURCE_DIR}/shaders/textures.glsl
  COMMENT "Compilando el shader de rayos")
set(TAA_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/taa.comp)
set(TAA_SPV ${CMAKE_CURRENT_BINARY_DIR}/taa.spv)
add_custom_command(
  OUTPUT ${TAA_SPV}
  COMMAND ${GLSLANG} --target-env vulkan1.2 -V ${TAA_SRC} -o ${TAA_SPV}
  DEPENDS ${TAA_SRC}
  COMMENT "Compilando el shader de TAA")
set(OVERLAY_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/overlay.comp)
set(OVERLAY_SPV ${CMAKE_CURRENT_BINARY_DIR}/overlay.spv)
add_custom_command(
  OUTPUT ${OVERLAY_SPV}
  COMMAND ${GLSLANG} --target-env vulkan1.2 -V ${OVERLAY_SRC} -o ${OVERLAY_SPV}
  DEPENDS ${OVERLAY_SRC}
  COMMENT "Compilando el shader del panel")
set(CLOUDS_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds.comp)
set(CLOUDS_SPV ${CMAKE_CURRENT_BINARY_DIR}/clouds.spv)
add_custom_command(
  OUTPUT ${CLOUDS_SPV}
  COMMAND ${GLSLANG} --target-env vulkan1.2 -V ${CLOUDS_SRC} -o ${CLOUDS_SPV}
  DEPENDS ${CLOUDS_SRC} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/common.glsl ${CMAKE_CURRENT_SOURCE_DIR}/shaders/textures.glsl
  COMMENT "Compilando el shader de las nubes")
add_custom_target(gpu_shaders DEPENDS ${SHADER_SPV} ${TAA_SPV} ${OVERLAY_SPV} ${CLOUDS_SPV})

# FreeType: el texto del panel de atajos.
find_package(Freetype REQUIRED)
find_package(PNG REQUIRED)

add_executable(raytracer_gpu
  src/main.cpp
  src/vk_context.cpp
  src/accel.cpp
  src/renderer.cpp
  src/dlss_gpu.cpp
  src/taa.cpp
  src/overlay.cpp
  src/tga.cpp
  # El mundo (escena, cámara, olas, mallas) es el mismo que el de la versión CPU.
  ${CMAKE_SOURCE_DIR}/src/raytracer.cpp
  ${CMAKE_SOURCE_DIR}/src/mesh.cpp
  ${CMAKE_SOURCE_DIR}/src/mesh_gltf.cpp)
add_dependencies(raytracer_gpu gpu_shaders)

target_include_directories(raytracer_gpu PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party/cgltf ${VULKAN_INCLUDE} ${DLSS_SDK_DIR}/include
                           ${SDL2_INCLUDE_DIRS})
target_compile_definitions(raytracer_gpu PRIVATE RT_SHADER_PATH="${SHADER_SPV}" RT_TAA_SHADER_PATH="${TAA_SPV}" RT_OVERLAY_SHADER_PATH="${OVERLAY_SPV}" RT_CLOUDS_SHADER_PATH="${CLOUDS_SPV}"
                           RT_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets" DLSS_SNIPPET_DIR=L"${DLSS_SNIPPET_DIR}")
target_link_libraries(raytracer_gpu PRIVATE
  ${DLSS_SDK_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a
  ${VULKAN_LIB} ${SDL2_LIBRARIES} Freetype::Freetype PNG::PNG OpenMP::OpenMP_CXX dl pthread)

# NGX busca el "snippet" de DLSS junto al ejecutable.
add_custom_command(TARGET raytracer_gpu POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy ${DLSS_SNIPPET} $<TARGET_FILE_DIR:raytracer_gpu>)
