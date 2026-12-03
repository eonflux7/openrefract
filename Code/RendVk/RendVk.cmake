# rend-rewrite: the Vulkan draw layer's additions to the renderer image (bf2_renddx9_static).
# Included three times from the root CMakeLists.txt when BF2_REND_VK is ON:
#   - with BF2_REND_VK_STAGE "sources", before the library exists, to edit its source list;
#   - with BF2_REND_VK_STAGE "target", after add_library, to configure the target;
#   - with BF2_REND_VK_STAGE "client", after the DXVK checks, to define bf2_rendvk_gfx,
#     bf2_rendvk_forward and the shader pack (bf2_rendvk_shaders).
# Design and progress: docs/rend-rewrite/.

set(BF2_REND_VK_DIR "${CMAKE_CURRENT_LIST_DIR}")

if(BF2_REND_VK_STAGE STREQUAL "sources")
    # Draw files of the D3D9 renderer that this flavour replaces, relative to Code/BF2. A geometry
    # renderer joins this list when its draw half is ported; its replacement goes below.
    set(BF2_REND_VK_REPLACED
        # M3.7: the engine adapter (Adapter/Drawer.cpp) is created in the ObjectDrawer's place.
        Geom/ObjectDrawer.cpp
        # M4.6: the terrain (Adapter/Terrain.cpp, Import/TerrainFile.cpp).
        Geom/Terrain.cpp Geom/TerrainDraw.cpp Geom/QuadPatch.cpp Geom/SurroundingPatch.cpp
        Geom/RaQuadPatchAdapter.cpp Geom/TerrainEditable.cpp Geom/TerrainEditableGetSets.cpp
        Geom/QuadPatchEditable.cpp Geom/SurroundingPatchEditable.cpp Geom/TerrainLightSampling.cpp
        Geom/TerrainCullerConsole.cpp
        # M5.5: the overgrowth (Adapter/Overgrowth.cpp); its console rows stay.
        Geom/Overgrowth/OverGrowth.cpp Geom/Overgrowth/OverGrowthLoad.cpp Geom/Overgrowth/OverGrowthCells.cpp
        Geom/Overgrowth/OverGrowthCellRender.cpp Geom/Overgrowth/OverGrowthRender.cpp
        # M5.6: the undergrowth (Adapter/Undergrowth.cpp); its console rows stay.
        Geom/UndergrowthSystem.cpp Geom/UndergrowthSystemLoad.cpp Geom/UndergrowthSystemRender.cpp
        # M5.7: the compiled road's mesh (Adapter/Roads.cpp); its tables are RoadCompiledShared.inc.
        Geom/RoadCompiled.cpp
        # M5.13: the decals' D3D9 draw (Adapter/Decals.cpp keeps the renderer's constructor), and the
        # road renderers (Adapter/RoadRenderers.cpp; their shared bodies are the *RendererShared.inc).
        Geom/DecalSystem/DecalRenderer.cpp Geom/RoadCompiledRenderer.cpp Geom/RoadEditableRenderer.cpp
        # M6.10: post-production's D3D9 draw (Adapter/PostProduction.cpp builds the object, from
        # RendDX9/PostProductionFrameWorkShared.inc, and hands the TV and the tinnitus to Post/).
        RendDX9/PostProductionFrameWork.cpp
        # M6.14: the device side (Adapter/RendererInit.cpp, Adapter/RendererDraw.cpp and
        # Adapter/Renderer.cpp open, begin, clear and present the screen; the rest of each unit is its
        # RendDX9/*Shared.inc).
        RendDX9/RendDX9Init.cpp RendDX9/RendDX9Draw.cpp RendDX9/BF2Render.cpp
        # M6.17: the draw layer's entry points (decision 12). Adapter/Effects.cpp answers the shader
        # and effect managers with name-only effects, Adapter/Buffers.cpp the buffer manager with CPU
        # buffers, Adapter/RaShaders.cpp the Ra shaders with none; the shared bodies are
        # ShaderParameterShared.inc, ResourceTrackerShared.inc and Ra/RaParameterBlocksShared.inc.
        RendDX9/ShaderManager.cpp RendDX9/Effect.cpp RendDX9/DiceEffect.cpp RendDX9/FXParameter.cpp
        RendDX9/BufferManager.cpp RendDX9/Ra/EffectManager.cpp RendDX9/Ra/RaShader.cpp
        RendDX9/Ra/RaShaderPermutator.cpp
        # M6.17: lightmap generation is the editor's (decision 9); Adapter/Lightmaps.cpp answers the
        # engine's few calls into it.
        Geom/LightmapGeneration/LightmapGeneration.cpp Geom/LightmapGeneration/MeshLightSampling.cpp
        Geom/LightmapGeneration/LightmapGenerationConsole.cpp Geom/StaticMeshLightmapGeneration.cpp)

    set(BF2_REND_VK_SOURCES
        "${BF2_REND_VK_DIR}/RendVk.cpp"
        "${BF2_REND_VK_DIR}/Draw2D/Draw2D.cpp"
        "${BF2_REND_VK_DIR}/Scene/Scene.cpp"
        "${BF2_REND_VK_DIR}/Scene/AntiAliasing.cpp"
        "${BF2_REND_VK_DIR}/Scene/DepthViews.cpp"
        "${BF2_REND_VK_DIR}/Shadow/Shadow.cpp"
        "${BF2_REND_VK_DIR}/Lights/Lights.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Lights.cpp"
        "${BF2_REND_VK_DIR}/Fog/Fog.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Fog.cpp"
        "${BF2_REND_VK_DIR}/Adapter/VideoOptions.cpp"
        "${BF2_REND_VK_DIR}/Scene/SceneLight.cpp"
        "${BF2_REND_VK_DIR}/Texture/Texture.cpp"
        "${BF2_REND_VK_DIR}/Texture/Compose.cpp"
        "${BF2_REND_VK_DIR}/Texture/Coverage.cpp"
        "${BF2_REND_VK_DIR}/Texture/ImageFile.cpp"
        "${BF2_REND_VK_DIR}/Wind/Wind.cpp"
        "${BF2_REND_VK_DIR}/Mesh/Mesh.cpp"
        "${BF2_REND_VK_DIR}/Mesh/StaticMeshScene.cpp"
        "${BF2_REND_VK_DIR}/Mesh/BundledMeshScene.cpp"
        "${BF2_REND_VK_DIR}/Mesh/SkinnedMeshScene.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Drawer.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Census.cpp"
        "${BF2_REND_VK_DIR}/Adapter/SceneWalk.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Terrain.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Overgrowth.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Undergrowth.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Roads.cpp"
        "${BF2_REND_VK_DIR}/Adapter/RoadRenderers.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Decals.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Particles.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Flare.cpp"
        "${BF2_REND_VK_DIR}/Adapter/PostProduction.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Renderer.cpp"
        "${BF2_REND_VK_DIR}/Adapter/RendererInit.cpp"
        "${BF2_REND_VK_DIR}/Adapter/RendererDraw.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Effects.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Buffers.cpp"
        "${BF2_REND_VK_DIR}/Adapter/RaShaders.cpp"
        "${BF2_REND_VK_DIR}/Adapter/Lightmaps.cpp"
        "${BF2_REND_VK_DIR}/Post/Post.cpp"
        "${BF2_REND_VK_DIR}/Import/StaticMesh.cpp"
        "${BF2_REND_VK_DIR}/Import/BundledMesh.cpp"
        "${BF2_REND_VK_DIR}/Import/SkinnedMesh.cpp"
        "${BF2_REND_VK_DIR}/Import/ObjectNormals.cpp"
        "${BF2_REND_VK_DIR}/Import/Terrain.cpp"
        "${BF2_REND_VK_DIR}/Import/TerrainHeights.cpp"
        "${BF2_REND_VK_DIR}/Import/TerrainMaps.cpp"
        "${BF2_REND_VK_DIR}/Import/TerrainFile.cpp"
        "${BF2_REND_VK_DIR}/Heightfield/Heightfield.cpp"
        "${BF2_REND_VK_DIR}/Ground/Ground.cpp"
        "${BF2_REND_VK_DIR}/GpuScene/GpuScene.cpp"
        "${BF2_REND_VK_DIR}/Lod/Lod.cpp"
        "${BF2_REND_VK_DIR}/Impostor/Impostor.cpp"
        "${BF2_REND_VK_DIR}/Material/Material.cpp"
        "${BF2_REND_VK_DIR}/Material/Standard.cpp"
        "${BF2_REND_VK_DIR}/Material/Foliage.cpp"
        "${BF2_REND_VK_DIR}/Material/Check.cpp"
        "${BF2_REND_VK_DIR}/Material/TerrainSurface.cpp"
        "${BF2_REND_VK_DIR}/Material/TerrainCheck.cpp"
        "${BF2_REND_VK_DIR}/Light/Environment.cpp"
        "${BF2_REND_VK_DIR}/Light/Check.cpp"
        "${BF2_REND_VK_DIR}/Scene/Spheres.cpp"
        "${BF2_REND_VK_DIR}/Sky/Sky.cpp"
        "${BF2_REND_VK_DIR}/Scatter/Scatter.cpp"
        "${BF2_REND_VK_DIR}/Overlay/Overlay.cpp"
        "${BF2_REND_VK_DIR}/Froxel/Froxel.cpp"
        "${BF2_REND_VK_DIR}/Decal/Decal.cpp"
        "${BF2_REND_VK_DIR}/Glare/Glare.cpp"
        "${BF2_REND_VK_DIR}/Particle/Particle.cpp"
        "${BF2_REND_VK_DIR}/Water/Water.cpp"
        "${BF2_REND_VK_DIR}/Import/Water.cpp"
        "${BF2_REND_VK_DIR}/Scene/ParticleTest.cpp")

    foreach(rel IN LISTS BF2_REND_VK_REPLACED)
        list(FIND BF2_RENDDX9_STATIC_SOURCES "${BF2_ROOT}/${rel}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR "BF2_REND_VK replaces ${rel}, which the renderer image does not build")
        endif()
        list(REMOVE_ITEM BF2_RENDDX9_STATIC_SOURCES "${BF2_ROOT}/${rel}")
    endforeach()
    list(APPEND BF2_RENDDX9_STATIC_SOURCES ${BF2_REND_VK_SOURCES})

    # M5.2: the modules that give a material model its function in the GPU scene's one blended
    # pipeline (Shaders/blended.slang; gpuscene::addBlendedModel), each defining <module>Texcoords
    # and <module>Surface. A model's function is its module's index here: the client stage
    # generates the shader's switch (blendedmodels.slang) from this list, and GpuScene.cpp gets the
    # same names in the same order.
    set(BF2_REND_VK_BLENDED_MODELS standardblended staticlayersblended foliageblended)
    set(blended_names)
    foreach(module IN LISTS BF2_REND_VK_BLENDED_MODELS)
        list(APPEND blended_names "\"${module}\"")
    endforeach()
    list(JOIN blended_names "," blended_define)
    set_property(SOURCE "${BF2_REND_VK_DIR}/GpuScene/GpuScene.cpp" APPEND PROPERTY
                 COMPILE_DEFINITIONS "BF2_REND_VK_BLENDED_MODELS=${blended_define}")

elseif(BF2_REND_VK_STAGE STREQUAL "target")
    find_package(Vulkan 1.3 REQUIRED)
    target_compile_definitions(bf2_renddx9_static PRIVATE BF2_REND_VK=1)
    target_include_directories(bf2_renddx9_static PRIVATE ${Vulkan_INCLUDE_DIRS})
    # meshoptimizer, vendored and pinned (External/meshoptimizer/README.md): the simplifier behind
    # the generated levels of detail (Lod/Lod.cpp), built on its own and without warnings.
    add_library(bf2_rendvk_meshopt STATIC EXCLUDE_FROM_ALL
        "${BF2_REND_VK_DIR}/External/meshoptimizer/allocator.cpp"
        "${BF2_REND_VK_DIR}/External/meshoptimizer/simplifier.cpp"
        "${BF2_REND_VK_DIR}/External/meshoptimizer/vcacheoptimizer.cpp")
    target_compile_options(bf2_rendvk_meshopt PRIVATE -w)
    set_target_properties(bf2_rendvk_meshopt PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(bf2_renddx9_static PUBLIC bf2_rendvk_meshopt)
    # M6.16: Swiff's image files (Texture/ImageFile.cpp) are decoded with the system's libpng and
    # libjpeg.
    find_package(PNG REQUIRED)
    find_package(JPEG REQUIRED)
    target_link_libraries(bf2_renddx9_static PRIVATE PNG::PNG JPEG::JPEG)

elseif(BF2_REND_VK_STAGE STREQUAL "client")
    # The forwarding layer (Platform/Gfx/D3D9Forward) built a second time, with the D3D9-off
    # stand-in in place of the DXVK loader (Native/Loader.cpp). bf2_client links this one; the
    # DXVK checks keep linking bf2_dxvk_forward.
    if(NOT TARGET bf2_dxvk_forward)
        message(FATAL_ERROR "BF2_REND_VK needs the DXVK forwarding layer (Code/Tests/linux_vulkan)")
    endif()
    # The graphics layer: Vulkan, SDL and VMA only, no D3D or engine headers (Gfx/Device.h).
    find_package(Vulkan 1.3 REQUIRED)
    add_library(bf2_rendvk_gfx STATIC EXCLUDE_FROM_ALL
        "${BF2_REND_VK_DIR}/Gfx/Bindless.cpp"
        "${BF2_REND_VK_DIR}/Gfx/Check.cpp"
        "${BF2_REND_VK_DIR}/Gfx/Device.cpp"
        "${BF2_REND_VK_DIR}/Gfx/Frame.cpp"
        "${BF2_REND_VK_DIR}/Gfx/Pipelines.cpp"
        "${BF2_REND_VK_DIR}/Gfx/Pool.cpp"
        "${BF2_REND_VK_DIR}/Gfx/Resources.cpp"
        "${BF2_REND_VK_DIR}/Gfx/Transient.cpp"
        "${BF2_REND_VK_DIR}/Gfx/ShaderPack.cpp"
        "${BF2_REND_VK_DIR}/Gfx/Timing.cpp"
        "${BF2_REND_VK_DIR}/Gfx/Vma.cpp"
        # M6.14: the screen (Screen/Screen.h) owns the device; it needs nothing but the layer and SDL.
        "${BF2_REND_VK_DIR}/Screen/Screen.cpp")
    target_compile_features(bf2_rendvk_gfx PRIVATE cxx_std_17)
    # VMA, vendored and pinned (External/vma/README.md). A system include, so its header does not
    # warn in our files; its implementation TU (Gfx/Vma.cpp) is compiled without warnings.
    target_include_directories(bf2_rendvk_gfx SYSTEM PRIVATE "${BF2_REND_VK_DIR}/External/vma")
    target_compile_definitions(bf2_rendvk_gfx PRIVATE VMA_STATIC_VULKAN_FUNCTIONS=1 VMA_DYNAMIC_VULKAN_FUNCTIONS=0)
    set_source_files_properties("${BF2_REND_VK_DIR}/Gfx/Vma.cpp" PROPERTIES COMPILE_OPTIONS "-w")
    # Vulkan structs are written as `VkFooInfo info{VK_STRUCTURE_TYPE_FOO_INFO};`, which zeroes the
    # rest on purpose.
    target_compile_options(bf2_rendvk_gfx PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    # Validation layers default on except in release builds; BF2_REND_VK_VALIDATION=0|1 at run
    # time overrides this.
    target_compile_definitions(bf2_rendvk_gfx PRIVATE
        "BF2_REND_VK_VALIDATION_DEFAULT=$<IF:$<CONFIG:Release,MinSizeRel>,0,1>")
    target_link_libraries(bf2_rendvk_gfx PUBLIC Vulkan::Vulkan SDL3::SDL3)

    set(BF2_REND_VK_FORWARD "${BF2_ROOT}/Platform/Gfx/D3D9Forward")
    add_library(bf2_rendvk_forward STATIC EXCLUDE_FROM_ALL
        "${BF2_REND_VK_FORWARD}/GeneratedNative/ForwardWrappers.cpp"
        "${BF2_REND_VK_FORWARD}/GeneratedNative/ForwardFunctions.cpp"
        "${BF2_REND_VK_DIR}/D3D9Off/D3D9Off.cpp"
        "${BF2_REND_VK_DIR}/D3D9Off/Census.cpp")
    target_include_directories(bf2_rendvk_forward PRIVATE
        "${BF2_REND_VK_FORWARD}/Native" "${BF2_REND_VK_FORWARD}/GeneratedNative" "${BF2_DXVK_INCLUDE}")
    target_compile_features(bf2_rendvk_forward PRIVATE cxx_std_14)
    target_compile_definitions(bf2_rendvk_forward PRIVATE
        DEDICATED=0 BF2_IMAGE_RENDDX9=1 BF2_GFX_FORWARD_TU=1 BF2_GFX_DXVK=1)
    target_compile_options(bf2_rendvk_forward PRIVATE
        "-include${CMAKE_CURRENT_SOURCE_DIR}/Code/BF2/Core/BuildConfig.h" -fno-strict-aliasing -Wall -Wextra)
    target_link_libraries(bf2_rendvk_forward PUBLIC SDL3::SDL3 bf2_rendvk_gfx ${CMAKE_DL_LIBS})

    # The shader pack (Gfx/ShaderPack.h): each Shaders/*.slang compiled by the pinned slangc into
    # one SPIR-V module, packed into rendvk/shaders.pak beside the client binary.
    set(BF2_SLANG_VERSION "2026.22.1")
    set(BF2_SLANG_ROOT "" CACHE PATH "Slang ${BF2_SLANG_VERSION} release directory (holds bin/slangc)")
    find_program(BF2_SLANGC slangc HINTS "${BF2_SLANG_ROOT}/bin" NO_CACHE)
    if(NOT BF2_SLANGC)
        message(FATAL_ERROR "BF2_REND_VK needs slangc ${BF2_SLANG_VERSION}: set BF2_SLANG_ROOT to the "
                            "extracted official release (docs/rend-rewrite/README.md)")
    endif()
    execute_process(COMMAND "${BF2_SLANGC}" -version OUTPUT_VARIABLE slangc_version
                    ERROR_VARIABLE slangc_version OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_STRIP_TRAILING_WHITESPACE)
    if(NOT slangc_version STREQUAL BF2_SLANG_VERSION)
        message(FATAL_ERROR "${BF2_SLANGC} is version '${slangc_version}'; the pin is ${BF2_SLANG_VERSION}")
    endif()
    message(STATUS "rend-vk: slangc ${slangc_version} (${BF2_SLANGC})")

    # Shaders with entry points, each compiled into one module. Modules they import (such as
    # bindless.slang) are found through -I and tracked by the depfile, and so are the headers shared
    # with C++ that material.slang and lighting.slang include (Material/Blocks.h, Light/Blocks.h), through -I on Code/RendVk.
    set(BF2_REND_VK_SHADERS check ui scene standardscene staticlayersscene sky materialcheck
        terrainsurfacecheck environment cull lightcheck spheres heightfieldpasses compose groundpasses grounddraw
        sort blended foliagescene coverage scatter overlaywrite froxelbin decalcull particlesim watersim waterscene
        impostorscene impostormip temporal smaa sharpen depthview lightatlas locallightcheck glarevis glare post)
    set(shader_dir "${CMAKE_CURRENT_BINARY_DIR}/rendvk_shaders")

    # The blended pipeline's switch over the models' functions (sources stage,
    # BF2_REND_VK_BLENDED_MODELS), generated into its own directory on -I.
    set(blended_dir "${shader_dir}/generated")
    set(blended_imports "")
    set(blended_texcoords "")
    set(blended_surfaces "")
    set(index 0)
    foreach(module IN LISTS BF2_REND_VK_BLENDED_MODELS)
        string(APPEND blended_imports "import ${module};\n")
        string(APPEND blended_texcoords "    case ${index}: return ${module}Texcoords(push, d, g, vertex);\n")
        string(APPEND blended_surfaces "    case ${index}: return ${module}Surface(push, d, p, t);\n")
        math(EXPR index "${index} + 1")
    endforeach()
    file(CONFIGURE OUTPUT "${blended_dir}/blendedmodels.slang" CONTENT [=[
// Generated by Code/RendVk/RendVk.cmake from BF2_REND_VK_BLENDED_MODELS: the one blended pipeline's
// switch over the material models' blended functions (Shaders/blended.slang). Do not edit.
module blendedmodels;

import bindless;
import material;
import meshscene;
@blended_imports@
public BlendedTexcoords blendedTexcoords(uint model, MeshPush push, MeshDraw d, MeshGeometry g, uint vertex)
{
    switch (model)
    {
@blended_texcoords@    default:
        BlendedTexcoords none;
        none.uv01 = float4(0.0, 0.0, 0.0, 0.0);
        none.uv23 = float4(0.0, 0.0, 0.0, 0.0);
        return none;
    }
}

public SurfaceInputs blendedSurface(uint model, MeshPush push, MeshDraw d, SurfacePoint p, BlendedTexcoords t)
{
    switch (model)
    {
@blended_surfaces@    default:
        SurfaceInputs none;
        none.baseColour = float3(0.0, 0.0, 0.0);
        none.alpha = 0.0;
        none.normal = p.normal;
        none.roughness = 1.0;
        none.metalness = 0.0;
        none.occlusion = 1.0;
        none.transmission = float3(0.0, 0.0, 0.0);
        none.reflectance = kDielectricF0;
        none.clipped = true;
        return none;
    }
}
]=] @ONLY)
    get_target_property(client_dir bf2_client RUNTIME_OUTPUT_DIRECTORY)
    set(shader_pack "${client_dir}/rendvk/shaders.pak")
    set(pack_args)
    set(spirv_files)
    # Warning 41012 ("profile implicitly upgraded") is off: Slang reports the capabilities of
    # every possible lowering of an intrinsic such as Texture2D.Sample (sparse residency, min-lod,
    # derivative control), not those it emits. spirv-val and the validation layer's shader checks
    # see the capabilities a module really declares.
    #
    # The modules in BF2_REND_VK_WRITABLE_BUFFERS import the bindless table and also declare its
    # buffer binding writable (a RWByteAddressBuffer array at binding 5, the same descriptors), to
    # write results through it from compute. Vulkan allows the aliasing, which is of one descriptor
    # type; for them alone warning 39001 ("explicit binding overlap") is off.
    set(BF2_REND_VK_WRITABLE_BUFFERS heightfieldpasses compose groundpasses grounddraw coverage scatter froxelbin
        decalcull particlesim watersim locallightcheck cull glarevis)
    foreach(name IN LISTS BF2_REND_VK_SHADERS)
        set(src "${BF2_REND_VK_DIR}/Shaders/${name}.slang")
        set(spv "${shader_dir}/${name}.spv")
        set(disabled 41012)
        if(name IN_LIST BF2_REND_VK_WRITABLE_BUFFERS)
            set(disabled 41012,39001)
        endif()
        add_custom_command(OUTPUT "${spv}"
            COMMAND "${BF2_SLANGC}" "${src}" -target spirv -profile spirv_1_6 -fvk-use-entrypoint-name
                    -warnings-as-errors all -warnings-disable ${disabled} -I "${BF2_REND_VK_DIR}/Shaders" -I "${BF2_REND_VK_DIR}"
                    -I "${blended_dir}" -depfile "${spv}.d" -o "${spv}"
            DEPENDS "${src}" "${BF2_SLANGC}"
            DEPFILE "${spv}.d"
            COMMENT "slangc ${name}.slang"
            VERBATIM)
        list(APPEND pack_args "${name}=${spv}")
        list(APPEND spirv_files "${spv}")
    endforeach()
    add_custom_command(OUTPUT "${shader_pack}"
        COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/rendvk/pack_shaders.py"
                --compiler "${slangc_version}" --output "${shader_pack}" ${pack_args}
        DEPENDS ${spirv_files} "${CMAKE_CURRENT_SOURCE_DIR}/tools/rendvk/pack_shaders.py"
        COMMENT "rend-vk shader pack"
        VERBATIM)
    add_custom_target(bf2_rendvk_shaders DEPENDS "${shader_pack}")
    add_dependencies(bf2_client bf2_rendvk_shaders)

else()
    message(FATAL_ERROR "RendVk.cmake: unknown BF2_REND_VK_STAGE '${BF2_REND_VK_STAGE}'")
endif()
