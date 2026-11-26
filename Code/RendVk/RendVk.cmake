# rend-rewrite: the Vulkan draw layer's additions to the renderer image (bf2_renddx9_static).
# Included twice from the root CMakeLists.txt when BF2_REND_VK is ON:
#   - with BF2_REND_VK_STAGE "sources", before the library exists, to edit its source list;
#   - with BF2_REND_VK_STAGE "target", after add_library, to configure the target.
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

else()
    message(FATAL_ERROR "RendVk.cmake: unknown BF2_REND_VK_STAGE '${BF2_REND_VK_STAGE}'")
endif()
