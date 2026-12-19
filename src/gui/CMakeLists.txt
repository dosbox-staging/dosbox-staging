target_sources(dosboxcommon PRIVATE
  clipboard.cpp
  mapper.cpp
  sdl_gui.cpp
  titlebar.cpp
  window_geometry.cpp

  render/auto_image_adjustments.cpp
  render/auto_shader_switcher.cpp
  render/deinterlacer.cpp
  render/format_convert.cpp
  render/opengl_renderer.cpp
  render/render.cpp
  render/sdl_renderer.cpp
  render/shader.cpp
  render/shader_manager.cpp
  render/shader_pipeline.cpp
  render/shader_pragma_parser.cpp
)

if(APPLE)
target_sources(dosboxcommon PRIVATE
  macos_window.mm
  render/macos_colorspace.mm
)
endif()

if (OPT_DEBUGGER)
  target_link_libraries(dosboxcommon PRIVATE imgui::imgui)
endif()

target_link_libraries(dosboxcommon PRIVATE OpenGL::GL json simpleini)

if (C_OPENGL)
  target_link_libraries(dosboxcommon PRIVATE glad)
endif()

# Compiles the bundled Vulkan GLSL shaders ahead of time. Runs on Windows, the
# only platform with every compiler the targets need (DXC). Not built by
# default:
#
#   cmake --build --preset release-windows --target shader_compiler
#
if (WIN32)
  find_package(glslang CONFIG REQUIRED)
  find_package(spirv_cross_core CONFIG REQUIRED)
  find_package(spirv_cross_glsl CONFIG REQUIRED)
  find_package(spirv_cross_hlsl CONFIG REQUIRED)
  find_package(spirv_cross_msl CONFIG REQUIRED)

  find_path(DXC_INCLUDE_DIR directx-dxc/dxcapi.h REQUIRED)
  find_file(DXCOMPILER_DLL dxcompiler.dll
    PATHS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
    NO_DEFAULT_PATH REQUIRED
  )

  add_executable(shader_compiler EXCLUDE_FROM_ALL
    render/shader_compiler.cpp
    render/shader_compiler_dxc.cpp
    render/shader_compiler_tool.cpp
  )
  target_include_directories(shader_compiler PRIVATE render ${DXC_INCLUDE_DIR})
  target_link_libraries(shader_compiler PRIVATE
    project_headers
    json
    glslang::glslang
    glslang::SPIRV
    glslang::glslang-default-resource-limits
    spirv-cross-glsl
    spirv-cross-hlsl
    spirv-cross-msl
  )
  add_custom_command(TARGET shader_compiler POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${DXCOMPILER_DLL} $<TARGET_FILE_DIR:shader_compiler>
  )
endif()
