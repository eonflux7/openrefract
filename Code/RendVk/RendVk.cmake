# rend-rewrite: the Vulkan draw layer's additions to the renderer image (bf2_renddx9_static).
# Included three times from the root CMakeLists.txt when BF2_REND_VK is ON:
#   - with BF2_REND_VK_STAGE "sources", before the library exists, to edit its source list;
#   - with BF2_REND_VK_STAGE "target", after add_library, to configure the target;
#   - with BF2_REND_VK_STAGE "client", after the DXVK checks, to define bf2_rendvk_gfx and
#     bf2_rendvk_forward.
# Design and progress: docs/rend-rewrite/.

set(BF2_REND_VK_DIR "${CMAKE_CURRENT_LIST_DIR}")

if(BF2_REND_VK_STAGE STREQUAL "sources")
    # Draw files of the D3D9 renderer that this flavour replaces, relative to Code/BF2. A geometry
    # renderer joins this list when its draw half is ported; its replacement goes below.
    set(BF2_REND_VK_REPLACED)

    set(BF2_REND_VK_SOURCES
        "${BF2_REND_VK_DIR}/RendVk.cpp")

    foreach(rel IN LISTS BF2_REND_VK_REPLACED)
        list(FIND BF2_RENDDX9_STATIC_SOURCES "${BF2_ROOT}/${rel}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR "BF2_REND_VK replaces ${rel}, which the renderer image does not build")
        endif()
        list(REMOVE_ITEM BF2_RENDDX9_STATIC_SOURCES "${BF2_ROOT}/${rel}")
    endforeach()
    list(APPEND BF2_RENDDX9_STATIC_SOURCES ${BF2_REND_VK_SOURCES})

elseif(BF2_REND_VK_STAGE STREQUAL "target")
    find_package(Vulkan 1.3 REQUIRED)
    target_compile_definitions(bf2_renddx9_static PRIVATE BF2_REND_VK=1)
    target_include_directories(bf2_renddx9_static PRIVATE ${Vulkan_INCLUDE_DIRS})

elseif(BF2_REND_VK_STAGE STREQUAL "client")
    # The forwarding layer (Platform/Gfx/D3D9Forward) built a second time, with the D3D9-off
    # stand-in in place of the DXVK loader (Native/Loader.cpp). bf2_client links this one; the
    # DXVK checks keep linking bf2_dxvk_forward.
    if(NOT TARGET bf2_dxvk_forward)
        message(FATAL_ERROR "BF2_REND_VK needs the DXVK forwarding layer (Code/Tests/linux_vulkan)")
    endif()
    # The graphics layer: Vulkan and SDL only, no D3D or engine headers (Gfx/Device.h).
    find_package(Vulkan 1.3 REQUIRED)
    add_library(bf2_rendvk_gfx STATIC EXCLUDE_FROM_ALL
        "${BF2_REND_VK_DIR}/Gfx/Device.cpp")
    target_compile_features(bf2_rendvk_gfx PRIVATE cxx_std_17)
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
        "${BF2_REND_VK_DIR}/D3D9Off/D3D9Off.cpp")
    target_include_directories(bf2_rendvk_forward PRIVATE
        "${BF2_REND_VK_FORWARD}/Native" "${BF2_REND_VK_FORWARD}/GeneratedNative" "${BF2_DXVK_INCLUDE}")
    target_compile_features(bf2_rendvk_forward PRIVATE cxx_std_14)
    target_compile_definitions(bf2_rendvk_forward PRIVATE
        DEDICATED=0 BF2_IMAGE_RENDDX9=1 BF2_GFX_FORWARD_TU=1 BF2_GFX_DXVK=1)
    target_compile_options(bf2_rendvk_forward PRIVATE
        "-include${CMAKE_CURRENT_SOURCE_DIR}/Code/BF2/Core/BuildConfig.h" -fno-strict-aliasing -Wall -Wextra)
    target_link_libraries(bf2_rendvk_forward PUBLIC SDL3::SDL3 bf2_rendvk_gfx)

else()
    message(FATAL_ERROR "RendVk.cmake: unknown BF2_REND_VK_STAGE '${BF2_REND_VK_STAGE}'")
endif()
