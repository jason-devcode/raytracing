# Versión 2: raytracer por GPU (Vulkan ray query + RT cores) con DLSS.
# Usa las variables que define el CMakeLists.txt de la raíz (DLSS, Vulkan, SDL2, OpenMP).

# Shaders: GLSL -> SPIR-V con glslangValidator al compilar. Cualquier .glsl (incluidos los
# módulos de shaders/rt/) es dependencia de todos: cambiar uno recompila los que lo usan.
find_program(GLSLANG glslangValidator REQUIRED)
file(GLOB_RECURSE SHADER_INCLUDES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.glsl)
set(ALL_SPV)
# compile_shader(nombre "comentario" [fuente [opciones...]]): fuente, si no se llama igual.
function(compile_shader name comment)
  set(base ${name})
  set(flags ${ARGN})
  if(ARGC GREATER 2)
    list(POP_FRONT flags base)
  endif()
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${base}.comp)
  set(spv ${CMAKE_CURRENT_BINARY_DIR}/${name}.spv)
  add_custom_command(
    OUTPUT ${spv}
    COMMAND ${GLSLANG} --target-env vulkan1.2 ${flags} -V ${src} -o ${spv}
    DEPENDS ${src} ${SHADER_INCLUDES}
    COMMENT "Compilando el shader ${comment}")
  set(ALL_SPV ${ALL_SPV} ${spv} PARENT_SCOPE)
endfunction()
compile_shader(raytrace "de rayos")
compile_shader(raytrace_interior "de rayos (interiores)" raytrace -DRT_INTERIOR)
compile_shader(raytrace_city "de rayos (la ciudad)" raytrace -DRT_INTERIOR -DRT_CITY)
compile_shader(taa "de TAA")
compile_shader(overlay "del panel")
compile_shader(clouds "de las nubes")
compile_shader(bloom "del resplandor")
compile_shader(camera "de la cámara")
compile_shader(ocean_waves "del oleaje")
compile_shader(sea_sky "del reflejo del mar lejano")
compile_shader(cloud_map "del mapa de nubes")
compile_shader(cloud_noise "del ruido de las nubes")
add_custom_target(gpu_shaders DEPENDS ${ALL_SPV})

# FreeType: el texto del panel de atajos.
find_package(Freetype REQUIRED)
find_package(PNG REQUIRED)
find_package(JPEG REQUIRED)

add_executable(raytracer_gpu
  src/main.cpp
  src/app.cpp
  src/benchmark.cpp
  src/hud.cpp
  src/image_io.cpp
  src/vk_context.cpp
  src/accel.cpp
  src/compute_pipeline.cpp
  src/renderer.cpp
  src/instance_builder.cpp
  src/scenario_sea.cpp
  src/scenario_valley.cpp
  src/scenario_interior.cpp
  src/scenario_pavilion.cpp
  src/grass_field.cpp
  src/foliage.cpp
  src/mesh_builder.cpp
  src/city_moulds.cpp
  src/city_layout.cpp
  src/city_stream.cpp
  src/city_traffic.cpp
  src/city_lights.cpp
  src/scenario_city.cpp
  src/mesh_library.cpp
  src/sky_baker.cpp
  src/atmosphere.cpp
  src/ocean_waves.cpp
  src/bloom.cpp
  src/camera_pass.cpp
  src/light_grid.cpp
  src/dlss_gpu.cpp
  src/taa.cpp
  src/overlay.cpp
  src/ui.cpp
  src/panel.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui_draw.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui_tables.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui_widgets.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/backends/imgui_impl_sdl2.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/backends/imgui_impl_vulkan.cpp
  src/tga.cpp
  src/bc7.cpp
  src/opacity.cpp
  # El mundo (escena, cámara, olas, mallas) es el mismo que el de la versión CPU.
  ${CMAKE_SOURCE_DIR}/src/raytracer.cpp
  ${CMAKE_SOURCE_DIR}/src/mesh.cpp
  ${CMAKE_SOURCE_DIR}/src/mesh_gltf.cpp)
add_dependencies(raytracer_gpu gpu_shaders)

target_include_directories(raytracer_gpu PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party/cgltf ${CMAKE_SOURCE_DIR}/third_party/imgui ${VULKAN_INCLUDE} ${DLSS_SDK_DIR}/include
                           ${SDL2_INCLUDE_DIRS})
target_compile_definitions(raytracer_gpu PRIVATE RT_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}"
                           RT_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets" DLSS_SNIPPET_DIR=L"${DLSS_SNIPPET_DIR}")
target_link_libraries(raytracer_gpu PRIVATE
  ${DLSS_SDK_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a
  ${VULKAN_LIB} ${SDL2_LIBRARIES} Freetype::Freetype PNG::PNG JPEG::JPEG OpenMP::OpenMP_CXX dl pthread)

# NGX busca el "snippet" de DLSS junto al ejecutable.
add_custom_command(TARGET raytracer_gpu POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy ${DLSS_SNIPPET} $<TARGET_FILE_DIR:raytracer_gpu>)
