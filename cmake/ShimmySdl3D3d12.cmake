# SPDX-License-Identifier: MIT
# Build tree fix for the Direct3D 12 GPU driver of a pinned SDL3 that a port builds from source. Pure CMake:
# no Python, no shell.
#
#   shimmy_patch_sdl3_d3d12(TARGET <sdl_target> SOURCE_DIR <sdl_source_dir> [BINARY_DIR <dir>])
#       SDL3 writes the descriptor tables of a draw one after the other into a shader visible heap and takes new
#       heaps only when the heap in use is exactly full. A table that starts below the end and is longer than the
#       room left is written past the end: an access violation in D3D12Core. The sampler heap holds 2048, so a
#       command buffer that mixes draws of 1 and of 8 samplers reaches it. New heaps between two tables of one
#       draw also leave the first table in a heap that is no longer set. The patched translation unit takes room
#       for all tables of a draw before it writes the first one, binds every table again when it takes new
#       heaps, and never starts a write that does not fit.
#       Only the build tree copy changes, at <dir>/shimmy-sdl3/SDL_gpu_d3d12.c. The SDL sources stay untouched,
#       so a shared or read only FetchContent cache works. <dir> defaults to the target's BINARY_DIR. Does
#       nothing when <sdl_target> is not a target or does not compile src/gpu/d3d12/SDL_gpu_d3d12.c (Linux,
#       Android, an SDL3 without SDL_GPU). Stops the configure when the pinned SDL changed the code, so a new
#       pin gets a reviewed patch.

include_guard(GLOBAL)

# Replaces the one occurrence of old in the text of code_var.
function(_shimmy_d3d12_replace code_var old new)
    string(FIND "${${code_var}}" "${old}" first_match)
    string(FIND "${${code_var}}" "${old}" last_match REVERSE)
    if(first_match EQUAL -1 OR NOT first_match EQUAL last_match)
        message(FATAL_ERROR "shimmy_patch_sdl3_d3d12: the pinned SDL3 D3D12 descriptor code changed. "
            "Fix: update the descriptor heap patch in Shimmy for this SDL3 pin. Missing or repeated:\n${old}")
    endif()
    string(REPLACE "${old}" "${new}" patched "${${code_var}}")
    set(${code_var} "${patched}" PARENT_SCOPE)
endfunction()

function(shimmy_patch_sdl3_d3d12)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "TARGET;SOURCE_DIR;BINARY_DIR" "")
    if(NOT arg_TARGET OR NOT arg_SOURCE_DIR OR arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "shimmy_patch_sdl3_d3d12 takes TARGET, SOURCE_DIR and BINARY_DIR, got: ${ARGN}")
    endif()
    if(NOT TARGET ${arg_TARGET})
        return()
    endif()
    get_target_property(sdl_target ${arg_TARGET} ALIASED_TARGET)
    if(NOT sdl_target)
        set(sdl_target ${arg_TARGET})
    endif()
    get_filename_component(source_dir "${arg_SOURCE_DIR}" ABSOLUTE)
    set(d3d12_dir "${source_dir}/src/gpu/d3d12")
    set(original "${d3d12_dir}/SDL_gpu_d3d12.c")

    get_target_property(sources ${sdl_target} SOURCES)
    get_target_property(target_source_dir ${sdl_target} SOURCE_DIR)
    set(place -1)
    set(index 0)
    foreach(entry IN LISTS sources)
        if(NOT entry MATCHES "^\\$<")
            get_filename_component(entry "${entry}" ABSOLUTE BASE_DIR "${target_source_dir}")
            if(entry STREQUAL original)
                set(place ${index})
                break()
            endif()
        endif()
        math(EXPR index "${index} + 1")
    endforeach()
    if(place EQUAL -1)
        return()
    endif()

    if(arg_BINARY_DIR)
        get_filename_component(binary_dir "${arg_BINARY_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    else()
        get_target_property(binary_dir ${sdl_target} BINARY_DIR)
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
    file(READ "${original}" code)

    _shimmy_d3d12_replace(code
        "currentDescriptorIndex >= commandBuffer->gpuDescriptorHeaps[heapType]->maxDescriptors) {"
        "currentDescriptorIndex + resourceHandleCount > commandBuffer->gpuDescriptorHeaps[heapType]->maxDescriptors) {")
    set(bind_graphics "static void D3D12_INTERNAL_BindGraphicsResources(")
    set(reserve [=[
/* Shimmy patch: takes new heaps when the tables of one draw do not all fit in the heaps in use. A table is only valid
 * while its heap is set, so new heaps bind every table again. */
static void D3D12_INTERNAL_ReserveGraphicsDescriptors(D3D12CommandBuffer *commandBuffer)
{
    D3D12GraphicsPipeline *pipeline = commandBuffer->currentGraphicsPipeline;
    Uint32 samplers = pipeline->header.num_vertex_samplers + pipeline->header.num_fragment_samplers;
    Uint32 views = samplers +
                   pipeline->header.num_vertex_storage_textures + pipeline->header.num_vertex_storage_buffers +
                   pipeline->header.num_fragment_storage_textures + pipeline->header.num_fragment_storage_buffers;
    D3D12DescriptorHeap *viewHeap = commandBuffer->gpuDescriptorHeaps[D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV];
    D3D12DescriptorHeap *samplerHeap = commandBuffer->gpuDescriptorHeaps[D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER];

    if (viewHeap->currentDescriptorIndex + views <= viewHeap->maxDescriptors &&
        samplerHeap->currentDescriptorIndex + samplers <= samplerHeap->maxDescriptors) {
        return;
    }

    D3D12_INTERNAL_SetGPUDescriptorHeaps(commandBuffer);
    commandBuffer->needVertexSamplerBind = true;
    commandBuffer->needVertexStorageTextureBind = true;
    commandBuffer->needVertexStorageBufferBind = true;
    commandBuffer->needFragmentSamplerBind = true;
    commandBuffer->needFragmentStorageTextureBind = true;
    commandBuffer->needFragmentStorageBufferBind = true;
}

]=])
    _shimmy_d3d12_replace(code "${bind_graphics}" "${reserve}${bind_graphics}")
    set(before_tables [=[
    D3D12_GPU_DESCRIPTOR_HANDLE gpuDescriptorHandle;
    D3D12_VERTEX_BUFFER_VIEW vertexBufferViews[MAX_VERTEX_BUFFERS];
]=])
    _shimmy_d3d12_replace(code "${before_tables}"
        "${before_tables}\n    D3D12_INTERNAL_ReserveGraphicsDescriptors(commandBuffer);\n")

    set(patched_source "${binary_dir}/shimmy-sdl3/SDL_gpu_d3d12.c")
    file(CONFIGURE OUTPUT "${patched_source}" CONTENT "@code@" @ONLY)
    # The relative includes of the original file resolve from its own folder.
    set_property(SOURCE "${patched_source}" TARGET_DIRECTORY ${sdl_target} PROPERTY INCLUDE_DIRECTORIES "${d3d12_dir}")
    list(REMOVE_AT sources ${place})
    list(INSERT sources ${place} "${patched_source}")
    set_property(TARGET ${sdl_target} PROPERTY SOURCES "${sources}")
endfunction()
