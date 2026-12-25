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
compile_shader(ground_bake "del suelo guardado")
compile_shader(material "del plano de materiales")
compile_shader(pick "de señalar objetos" pick -DRT_INTERIOR -DRT_CITY)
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
  src/app/app.cpp
  src/app/benchmark.cpp
  src/app/hud.cpp
  src/app/main.cpp
  src/app/overlay.cpp
  src/app/panel.cpp
  src/app/ui.cpp
  src/edit/scene_document.cpp
  src/edit/scene_file.cpp
  src/edit/scene_layer.cpp
  src/edit/transform.cpp
  src/scenes/common_meshes.cpp
  src/scenes/grass_field.cpp
  src/scenes/scenario.cpp
  src/scenes/scenario_city.cpp
  src/scenes/scenario_interior.cpp
  src/scenes/scenario_plane.cpp
  src/scenes/scenario_pavilion.cpp
  src/scenes/scenario_sea.cpp
  src/scenes/scenario_valley.cpp
  src/city/city_layout.cpp
  src/city/city_lights.cpp
  src/city/city_moulds.cpp
  src/city/city_stream.cpp
  src/city/city_traffic.cpp
  src/render/atmosphere.cpp
  src/render/bloom.cpp
  src/render/camera_pass.cpp
  src/render/culling.cpp
  src/render/dlss_gpu.cpp
  src/render/frame_uniform.cpp
  src/render/ground_cache.cpp
  src/render/instances.cpp
  src/render/light_grid.cpp
  src/render/ocean_waves.cpp
  src/render/renderer.cpp
  src/render/sky_baker.cpp
  src/render/taa.cpp
  src/assets/bc7.cpp
  src/assets/foliage.cpp
  src/assets/mesh_builder.cpp
  src/assets/mesh_library.cpp
  src/assets/opacity.cpp
  src/assets/scene_loader.cpp
  src/assets/tga.cpp
  src/gpu/accel.cpp
  src/gpu/compute_pipeline.cpp
  src/gpu/image_io.cpp
  src/gpu/vk_context.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui_draw.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui_tables.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui_widgets.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/backends/imgui_impl_sdl2.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/backends/imgui_impl_vulkan.cpp
  # El mundo (escena, cámara, olas, mallas) es el mismo que el de la versión CPU.
  ${CMAKE_SOURCE_DIR}/src/raytracer.cpp
  ${CMAKE_SOURCE_DIR}/src/mesh.cpp
  ${CMAKE_SOURCE_DIR}/src/mesh_gltf.cpp)
add_dependencies(raytracer_gpu gpu_shaders)

# Las carpetas de src/, de arriba abajo: cada una sólo usa las de debajo (app: ventana y panel; edit: la escena editable; scenes y city:
# lo que hay en cada escenario; render: el fotograma; assets: mallas y texturas; gpu: Vulkan).
set(RT_SOURCE_DIRS src/app src/edit src/scenes src/city src/render src/assets src/gpu)
target_include_directories(raytracer_gpu PRIVATE ${RT_SOURCE_DIRS} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party/cgltf ${CMAKE_SOURCE_DIR}/third_party/imgui ${VULKAN_INCLUDE} ${DLSS_SDK_DIR}/include
                           ${SDL2_INCLUDE_DIRS})
target_compile_definitions(raytracer_gpu PRIVATE RT_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}"
                           RT_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets" DLSS_SNIPPET_DIR=L"${DLSS_SNIPPET_DIR}")
target_link_libraries(raytracer_gpu PRIVATE
  ${DLSS_SDK_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a
  ${VULKAN_LIB} ${SDL2_LIBRARIES} Freetype::Freetype PNG::PNG JPEG::JPEG OpenMP::OpenMP_CXX dl pthread)

# NGX busca el "snippet" de DLSS junto al ejecutable.
add_custom_command(TARGET raytracer_gpu POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy ${DLSS_SNIPPET} $<TARGET_FILE_DIR:raytracer_gpu>)

# Pruebas de lo que no necesita la tarjeta (tests/tests.cpp).
add_executable(gpu_tests tests/tests.cpp src/edit/transform.cpp src/edit/scene_document.cpp src/edit/scene_file.cpp src/render/culling.cpp
  src/assets/bc7.cpp src/assets/opacity.cpp
  ${CMAKE_SOURCE_DIR}/src/raytracer.cpp ${CMAKE_SOURCE_DIR}/src/mesh.cpp ${CMAKE_SOURCE_DIR}/src/mesh_gltf.cpp)
target_include_directories(gpu_tests PRIVATE ${RT_SOURCE_DIRS} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party/cgltf)
target_link_libraries(gpu_tests PRIVATE OpenMP::OpenMP_CXX)
add_test(NAME gpu_tests COMMAND gpu_tests)
