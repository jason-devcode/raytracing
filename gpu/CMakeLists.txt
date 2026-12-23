# Versión 2: raytracer por GPU (Vulkan ray query + RT cores) con DLSS.
# Usa las variables que define el CMakeLists.txt de la raíz (DLSS, Vulkan, SDL2).

add_executable(raytracer_gpu
  src/main.cpp
  src/vk_context.cpp)

target_include_directories(raytracer_gpu PRIVATE ${VULKAN_INCLUDE} ${DLSS_SDK_DIR}/include ${SDL2_INCLUDE_DIRS})
target_link_libraries(raytracer_gpu PRIVATE
  ${DLSS_SDK_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a
  ${VULKAN_LIB} ${SDL2_LIBRARIES} dl pthread)
