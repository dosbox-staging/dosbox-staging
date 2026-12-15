cmake_minimum_required(VERSION 3.25)
project(shader_targets CXX)

if(APPLE)
  enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

find_package(glslang CONFIG REQUIRED)
find_package(SPIRV-Tools CONFIG REQUIRED)
find_package(spirv_cross_core CONFIG REQUIRED)
find_package(spirv_cross_glsl CONFIG REQUIRED)
find_package(spirv_cross_hlsl CONFIG REQUIRED)
find_package(spirv_cross_msl CONFIG REQUIRED)
find_package(SDL3 CONFIG REQUIRED)

add_library(compiler STATIC src/compiler.cpp)
target_include_directories(compiler PUBLIC src)
target_link_libraries(compiler PUBLIC
  glslang::glslang glslang::SPIRV glslang::glslang-default-resource-limits
  SPIRV-Tools-static
  spirv-cross-glsl spirv-cross-hlsl spirv-cross-msl)

if(WIN32)
  find_path(DXC_INCLUDE_DIR directx-dxc/dxcapi.h REQUIRED)
  add_executable(shader_targets src/shader_targets.cpp src/native_dxc.cpp)
  target_include_directories(shader_targets PRIVATE ${DXC_INCLUDE_DIR})
  target_link_libraries(shader_targets PRIVATE compiler d3d12 dxgi)
  # Only dxcompiler.dll, never dxil.dll
  find_file(DXCOMPILER_DLL dxcompiler.dll
    PATHS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
    NO_DEFAULT_PATH REQUIRED)
  add_custom_command(TARGET shader_targets POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DXCOMPILER_DLL}
            $<TARGET_FILE_DIR:shader_targets>)
elseif(APPLE)
  add_executable(shader_targets src/shader_targets.cpp src/native_metal.mm)
  target_link_libraries(shader_targets PRIVATE compiler
    "-framework Metal" "-framework Foundation")
  set_source_files_properties(src/native_metal.mm PROPERTIES
    COMPILE_FLAGS "-fobjc-arc")
else()
  add_executable(shader_targets src/shader_targets.cpp src/native_none.cpp)
  target_link_libraries(shader_targets PRIVATE compiler)
endif()

add_executable(gl_compare src/gl_compare.cpp)
target_link_libraries(gl_compare PRIVATE compiler SDL3::SDL3)
