cmake_minimum_required(VERSION 3.22)
project(StrataEngine LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(EMSCRIPTEN)
    option(ENABLE_VULKAN "Enable Vulkan RHI backend" OFF)
    option(ENABLE_METAL "Enable native Apple Metal RHI backend" OFF)
    option(ENABLE_METALFX "Enable Apple MetalFX hook on macOS" OFF)
    option(ENABLE_WEBGPU "Enable WebGPU RHI backend" ON)
else()
    option(ENABLE_VULKAN "Enable Vulkan RHI backend" ON)
    if(APPLE)
        option(ENABLE_METAL "Enable native Apple Metal RHI backend" ON)
        option(ENABLE_METALFX "Enable Apple MetalFX hook on macOS" ON)
        enable_language(OBJCXX)
    else()
        option(ENABLE_METAL "Enable native Apple Metal RHI backend" OFF)
        option(ENABLE_METALFX "Enable Apple MetalFX hook on macOS" OFF)
    endif()
    option(ENABLE_WEBGPU "Enable WebGPU RHI backend" OFF)
endif()

if(NOT EMSCRIPTEN)
    find_package(glfw3 REQUIRED)
endif()

find_path(GLM_INCLUDE_DIR glm/glm.hpp
    HINTS
        /opt/homebrew/include
        /usr/local/include
        /usr/include
    NO_CMAKE_FIND_ROOT_PATH
)
if(NOT GLM_INCLUDE_DIR)
    message(FATAL_ERROR "GLM not found. Try: brew install glm (or apt install libglm-dev)")
endif()

if(EMSCRIPTEN)
    set(GLM_ISOLATED_DIR "${CMAKE_BINARY_DIR}/glm_include")
    file(MAKE_DIRECTORY "${GLM_ISOLATED_DIR}")
    if(NOT EXISTS "${GLM_ISOLATED_DIR}/glm")
        file(CREATE_LINK "${GLM_INCLUDE_DIR}/glm" "${GLM_ISOLATED_DIR}/glm" SYMBOLIC)
    endif()
    set(GLM_INCLUDE_DIR "${GLM_ISOLATED_DIR}")
endif()

if(ENABLE_VULKAN)
    find_package(Vulkan REQUIRED)
endif()

find_program(GLSLC glslc HINTS /opt/homebrew/bin /usr/local/bin $ENV{VULKAN_SDK}/bin NO_CMAKE_FIND_ROOT_PATH)
if(NOT GLSLC)
    message(FATAL_ERROR "glslc not found. Did you source the Vulkan SDK setup script or install shaderc?")
endif()

if(ENABLE_METAL)
    find_program(SPIRV_CROSS spirv-cross HINTS /opt/homebrew/bin /usr/local/bin $ENV{VULKAN_SDK}/bin)
    if(NOT SPIRV_CROSS)
        message(FATAL_ERROR "spirv-cross not found. Try: brew install spirv-cross")
    endif()
endif()

if(ENABLE_WEBGPU)
    find_program(NAGA naga HINTS $ENV{HOME}/.cargo/bin /opt/homebrew/bin /usr/local/bin NO_CMAKE_FIND_ROOT_PATH)
    if(NOT NAGA)
        message(FATAL_ERROR "naga not found. Try: cargo install naga-cli --version 30.0.2 --locked")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
endif()

set(SHADER_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders)
set(SHADER_BIN ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_BIN})

set(SHADERS
    atmo_transmittance.comp
    atmo_multiscatter.comp
    atmo_skyview.comp
    bloom_downsample.comp
    bloom_upsample.comp
    cloud_noise_bake.comp
    fg_interpolate.comp
    fg_luma_pyramid.comp
    fg_optical_flow.comp
    foliage.frag
    foliage.vert
    gtao.comp
    gtao_blur.comp
    material_bake.comp
    material_mipgen.comp
    postprocess.frag
    postprocess.vert
    precipitation.frag
    precipitation.vert
    present_blit.frag
    present_blit.vert
    rt_denoise.comp
    shadow_foliage.vert
    shadow_terrain.vert
    sky.frag
    sky.vert
    taa.comp
    terrain.comp
    terrain_rt_verts.comp
    terrain.frag
    terrain.vert
    volumetric_rays.comp
    water.frag
    water.vert
    water_ripples.comp
    water_spectrum.comp
)

set(SHADER_OUTPUTS "")
foreach(SHADER ${SHADERS})
    if(ENABLE_WEBGPU)
        if(SHADER STREQUAL "terrain_rt_verts.comp")
            continue()
        endif()
        set(WGSL_FILE ${SHADER_BIN}/${SHADER}.wgsl)
        set(WGSL_MAP_FILE ${SHADER_BIN}/${SHADER}.wgsl.map)
        add_custom_command(
            OUTPUT ${WGSL_FILE} ${WGSL_MAP_FILE}
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_wgsl.py ${GLSLC} ${NAGA} ${SHADER_SRC}/${SHADER} ${WGSL_FILE} ${WGSL_MAP_FILE}
            DEPENDS ${SHADER_SRC}/${SHADER} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_wgsl.py
            COMMENT "Translating ${SHADER} -> WGSL + binding map"
        )
        list(APPEND SHADER_OUTPUTS ${WGSL_FILE} ${WGSL_MAP_FILE})
    else()
        set(SPV_FILE ${SHADER_BIN}/${SHADER}.spv)
        add_custom_command(
            OUTPUT ${SPV_FILE}
            COMMAND ${GLSLC} ${SHADER_SRC}/${SHADER} -o ${SPV_FILE}
            DEPENDS ${SHADER_SRC}/${SHADER}
            COMMENT "Compiling ${SHADER} -> SPIR-V"
        )
        list(APPEND SHADER_OUTPUTS ${SPV_FILE})

        if(ENABLE_METAL)
            set(MSL_FILE ${SHADER_BIN}/${SHADER}.metal)
            set(MAP_FILE ${SHADER_BIN}/${SHADER}.metal.map)
            if(SHADER MATCHES "\\.vert$")
                set(MSL_EXTRA_FLAGS --flip-vert-y)
            else()
                set(MSL_EXTRA_FLAGS "")
            endif()
            add_custom_command(
                OUTPUT ${MSL_FILE} ${MAP_FILE}
                COMMAND ${SPIRV_CROSS} ${SPV_FILE} --msl --msl-version 30000 ${MSL_EXTRA_FLAGS} --output ${MSL_FILE}
                COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_metal_map.py ${SPIRV_CROSS} ${SPV_FILE} ${MAP_FILE} ${MSL_FILE}
                DEPENDS ${SPV_FILE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_metal_map.py
                COMMENT "Cross-compiling ${SHADER}.spv -> MSL + binding map"
            )
            list(APPEND SHADER_OUTPUTS ${MSL_FILE} ${MAP_FILE})
        endif()
    endif()
endforeach()
add_custom_target(shaders ALL DEPENDS ${SHADER_OUTPUTS})

if(NOT ENABLE_WEBGPU)
    set(RT_SHADERS
        rt_shadows.comp
        rt_water_refl.comp
        rt_gi.comp
    )

    set(RT_SHADER_OUTPUTS "")
    foreach(SHADER ${RT_SHADERS})
        set(SPV_FILE ${SHADER_BIN}/${SHADER}.spv)
        add_custom_command(
            OUTPUT ${SPV_FILE}
            COMMAND ${GLSLC} --target-env=vulkan1.2 ${SHADER_SRC}/${SHADER} -o ${SPV_FILE}
            DEPENDS ${SHADER_SRC}/${SHADER}
            COMMENT "Compiling RT shader ${SHADER} -> SPIR-V (vk1.2)"
        )
        list(APPEND RT_SHADER_OUTPUTS ${SPV_FILE})

        if(ENABLE_METAL)
            set(MSL_FILE ${SHADER_BIN}/${SHADER}.metal)
            set(MAP_FILE ${SHADER_BIN}/${SHADER}.metal.map)
            add_custom_command(
                OUTPUT ${MSL_FILE} ${MAP_FILE}
                COMMAND ${SPIRV_CROSS} ${SPV_FILE} --msl --msl-version 30000 --output ${MSL_FILE}
                COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_metal_map.py ${SPIRV_CROSS} ${SPV_FILE} ${MAP_FILE} ${MSL_FILE}
                DEPENDS ${SPV_FILE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_metal_map.py
                COMMENT "Cross-compiling RT shader ${SHADER}.spv -> MSL 3.0 + binding map"
            )
            list(APPEND RT_SHADER_OUTPUTS ${MSL_FILE} ${MAP_FILE})
        endif()
    endforeach()
    add_custom_target(rt_shaders ALL DEPENDS ${RT_SHADER_OUTPUTS})
endif()

# Dear ImGui static library
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/vendor/imgui)
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
)
if(ENABLE_VULKAN)
    list(APPEND IMGUI_SOURCES ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp)
endif()
if(ENABLE_METAL)
    list(APPEND IMGUI_SOURCES ${IMGUI_DIR}/backends/imgui_impl_metal.mm)
endif()
if(ENABLE_WEBGPU)
    list(APPEND IMGUI_SOURCES ${IMGUI_DIR}/backends/imgui_impl_wgpu.cpp)
endif()

add_library(strata_imgui STATIC ${IMGUI_SOURCES})
target_include_directories(strata_imgui PUBLIC
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)
if(EMSCRIPTEN)
    target_compile_options(strata_imgui PUBLIC "--use-port=emdawnwebgpu" "--use-port=contrib.glfw3")
    target_compile_definitions(strata_imgui PRIVATE IMGUI_IMPL_WEBGPU_BACKEND_DAWN=1)
else()
    target_link_libraries(strata_imgui PUBLIC glfw)
endif()
if(ENABLE_VULKAN)
    target_link_libraries(strata_imgui PUBLIC Vulkan::Vulkan)
endif()
if(ENABLE_METAL)
    set_source_files_properties(${IMGUI_DIR}/backends/imgui_impl_metal.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
endif()

# Engine sources
set(ENGINE_SOURCES
    src/main.cpp
    src/app/Application.cpp
    src/camera/Camera.cpp
    src/plugin/ContentPackManager.cpp
    src/plugin/PluginManager.cpp
    src/renderer/AtmosphereRenderer.cpp
    src/renderer/FoliageRenderer.cpp
    src/renderer/FrameGenSystem.cpp
    src/renderer/GTAORenderer.cpp
    src/renderer/MaterialLibrary.cpp
    src/renderer/TextureLoader.cpp
    src/renderer/PrecipitationRenderer.cpp
    src/renderer/RayTracingManager.cpp
    src/renderer/Renderer.cpp
    src/renderer/ShadowRenderer.cpp
    src/renderer/SkyRenderer.cpp
    src/renderer/VolumetricRenderer.cpp
    src/renderer/WaterRenderer.cpp
    src/renderer/WeatherSystem.cpp
    src/terrain/ChunkManager.cpp
    src/terrain/ComputeTerrainGenerator.cpp
    src/terrain/TerrainChunk.cpp
    src/rhi/RHIFactory.cpp
)

if(ENABLE_VULKAN)
    list(APPEND ENGINE_SOURCES
        src/core/PipelineBuilder.cpp
        src/core/VulkanBuffer.cpp
        src/core/VulkanContext.cpp
        src/core/VulkanImage.cpp
        src/core/VulkanSwapchain.cpp
        src/rhi/vulkan/VulkanDevice.cpp
    )
endif()

if(ENABLE_METAL)
    list(APPEND ENGINE_SOURCES
        src/rhi/metal/MetalDevice.mm
    )
    set_source_files_properties(src/rhi/metal/MetalDevice.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    if(ENABLE_METALFX)
        find_library(METALFX_FRAMEWORK MetalFX)
        if(METALFX_FRAMEWORK)
            list(APPEND ENGINE_SOURCES src/rhi/metal/MetalFXPlugin.mm)
            set_source_files_properties(src/rhi/metal/MetalFXPlugin.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
        endif()
    endif()
endif()

if(ENABLE_WEBGPU)
    list(APPEND ENGINE_SOURCES
        src/rhi/webgpu/WebGPUDevice.cpp
    )
endif()

add_executable(strata ${ENGINE_SOURCES})
add_dependencies(strata shaders)
if(NOT ENABLE_WEBGPU)
    add_dependencies(strata rt_shaders)
endif()

target_include_directories(strata PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${GLM_INCLUDE_DIR}
)

if(ENABLE_VULKAN)
    target_compile_definitions(strata PRIVATE TERRAIN_ENABLE_VULKAN=1)
    target_link_libraries(strata PRIVATE Vulkan::Vulkan)
endif()

if(ENABLE_METAL)
    target_compile_definitions(strata PRIVATE TERRAIN_ENABLE_METAL=1)
    target_link_libraries(strata PRIVATE
        "-framework Metal"
        "-framework QuartzCore"
        "-framework Foundation"
        "-framework Cocoa"
        "-framework ImageIO"
        "-framework CoreGraphics"
    )
    if(ENABLE_METALFX AND METALFX_FRAMEWORK)
        target_compile_definitions(strata PRIVATE TERRAIN_ENABLE_METALFX=1)
        target_link_libraries(strata PRIVATE "-framework MetalFX")
    endif()
endif()

if(ENABLE_WEBGPU)
    target_compile_definitions(strata PRIVATE TERRAIN_ENABLE_WEBGPU=1)
    target_compile_options(strata PRIVATE "--use-port=emdawnwebgpu" "--use-port=contrib.glfw3")
endif()

if(EMSCRIPTEN)
    set_target_properties(strata PROPERTIES SUFFIX ".js")
    target_link_libraries(strata PRIVATE strata_imgui)
    target_link_options(strata PRIVATE
        "--use-port=emdawnwebgpu"
        "--use-port=contrib.glfw3"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sINITIAL_MEMORY=134217728"
        "-sASYNCIFY"
        "-sASYNCIFY_STACK_SIZE=65536"
        "-sNO_EXIT_RUNTIME=1"
        "SHELL:--preload-file ${SHADER_BIN}@/shaders"
        "SHELL:--preload-file ${CMAKE_CURRENT_SOURCE_DIR}/plugins/example_alpine_pack@/plugins/example_alpine_pack"
    )
    add_custom_command(TARGET strata POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/web/index.html
            ${CMAKE_BINARY_DIR}/index.html
        COMMENT "Copying web/index.html -> build-web/index.html"
    )
else()
    target_link_libraries(strata PRIVATE
        strata_imgui
        glfw
        ${CMAKE_DL_LIBS}
    )
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(strata PRIVATE -Wall -Wextra)
endif()

# Sample native plugin target (verifies C-ABI plugin SDK)
if(NOT EMSCRIPTEN)
    add_library(strata_sample_plugin SHARED plugins/sample_plugin/SamplePlugin.cpp)
    target_include_directories(strata_sample_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    set_target_properties(strata_sample_plugin PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    )
endif()
