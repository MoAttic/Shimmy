/* SPDX-License-Identifier: MIT */
/* Runs the descriptor functions that shimmy_patch_sdl3_d3d12 wrote into the build tree on a fake Direct3D 12 device.
   The device refuses a descriptor past the end of its heap, and each draw refuses a table of a heap that is not set. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d3d12_fixture.h"

/* The sizes SDL3 gives its shader visible heaps. The handles of a heap start at its number times HEAP_SPAN. */
enum { VIEW_COUNT = 65536, SAMPLER_COUNT = 2048, HEAP_SPAN = 1 << 20, HEAPS = 256, ROOTS = 8 };

static D3D12DescriptorHeap heaps[HEAPS];
static Uint32 heaps_made;
static Uint32 heaps_set[2];
static Uint64 tables[ROOTS]; /* 0 when unset */
static int cases;

static void require(bool condition, const char *failure)
{
    if (!condition) {
        (void)fprintf(stderr, "test_sdl3_d3d12: %s\n", failure);
        exit(EXIT_FAILURE);
    }
}

D3D12DescriptorHeap *D3D12_INTERNAL_AcquireGPUDescriptorHeapFromPool(D3D12CommandBuffer *commandBuffer,
                                                                     D3D12_DESCRIPTOR_HEAP_TYPE type)
{
    (void)commandBuffer;
    require(heaps_made < HEAPS, "the fake device has no heap left");
    D3D12DescriptorHeap *heap = &heaps[heaps_made];
    heaps_made++;
    heap->object.number = heaps_made;
    heap->handle = &heap->object;
    heap->maxDescriptors = type == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER ? SAMPLER_COUNT : VIEW_COUNT;
    heap->currentDescriptorIndex = 0;
    heap->descriptorSize = 1;
    heap->descriptorHeapCPUStart.ptr = (Uint64)heaps_made * HEAP_SPAN;
    heap->descriptorHeapGPUStart.ptr = (Uint64)heaps_made * HEAP_SPAN;
    return heap;
}

void fixture_set_heaps(ID3D12DescriptorHeap *const *set)
{
    heaps_set[0] = set[0]->number;
    heaps_set[1] = set[1]->number;
    memset(tables, 0, sizeof tables); /* a table of a heap that is no longer set is undefined */
}

void fixture_copy_descriptor(D3D12_CPU_DESCRIPTOR_HANDLE to)
{
    Uint64 number = to.ptr / HEAP_SPAN;
    require(number >= 1 && number <= heaps_made, "a descriptor is written into no heap");
    require(to.ptr % HEAP_SPAN < heaps[number - 1].maxDescriptors,
            "a descriptor is written past the end of its heap");
}

void fixture_bind_table(Uint32 root, D3D12_GPU_DESCRIPTOR_HANDLE table)
{
    require(root < ROOTS, "a table is bound outside the root signature");
    tables[root] = table.ptr;
}

static D3D12GraphicsRootSignature roots = {
    .vertexSamplerRootIndex = 0,
    .vertexSamplerTextureRootIndex = 1,
    .vertexStorageTextureRootIndex = 2,
    .vertexStorageBufferRootIndex = 3,
    .fragmentSamplerRootIndex = 4,
    .fragmentSamplerTextureRootIndex = 5,
    .fragmentStorageTextureRootIndex = 6,
    .fragmentStorageBufferRootIndex = 7,
};

/* Stops unless a table of count descriptors lies whole in the heap of its kind that is set. */
static void require_table(Uint32 root, Uint32 count, D3D12_DESCRIPTOR_HEAP_TYPE type)
{
    if (count == 0) {
        return;
    }
    Uint64 table = tables[root];
    require(table / HEAP_SPAN == heaps_set[type], "a draw reads a table of a heap that is not set");
    require(table % HEAP_SPAN + count <= heaps[heaps_set[type] - 1].maxDescriptors,
            "a draw reads a table past the end of its heap");
}

/* Binds what a draw of the pipeline needs, as a render pass does, and checks every table the draw reads. */
static void draw(D3D12CommandBuffer *buffer, D3D12GraphicsPipeline *pipeline)
{
    if (buffer->currentGraphicsPipeline != pipeline) {
        buffer->currentGraphicsPipeline = pipeline;
        memset(tables, 0, sizeof tables); /* a new root signature unsets them */
        buffer->needVertexStorageBufferBind = true;
        buffer->needFragmentStorageBufferBind = true;
    }
    buffer->needFragmentSamplerBind = true; /* the images change with every draw */
    fixture_bind_graphics_resources(buffer);
    require_table(3, pipeline->header.num_vertex_storage_buffers, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    require_table(4, pipeline->header.num_fragment_samplers, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    require_table(5, pipeline->header.num_fragment_samplers, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    require_table(7, pipeline->header.num_fragment_storage_buffers, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
}

/* Draws with 1 sampler move the start of the later draws with 8 against the end of the sampler heap. */
static void cross_heap_end(Uint32 small_draws)
{
    static D3D12Renderer renderer;
    static D3D12GraphicsPipeline small = {.header = {.num_fragment_samplers = 1}, .rootSignature = &roots};
    static D3D12GraphicsPipeline large = {
        .header = {.num_vertex_storage_buffers = 1, .num_fragment_samplers = 8, .num_fragment_storage_buffers = 2},
        .rootSignature = &roots};
    D3D12CommandBuffer buffer = {.renderer = &renderer};
    for (Uint32 i = 0; i < MAX_TEXTURE_SAMPLERS_PER_STAGE; ++i) {
        buffer.fragmentSamplerDescriptorHandles[i].ptr = 1;
        buffer.fragmentSamplerTextureDescriptorHandles[i].ptr = 1;
        buffer.vertexStorageBufferDescriptorHandles[i].ptr = 1;
        buffer.fragmentStorageBufferDescriptorHandles[i].ptr = 1;
    }
    heaps_made = 0;
    for (Uint32 i = 0; i < small_draws; ++i) {
        draw(&buffer, &small);
    }
    for (Uint32 i = 0; i < 3u * SAMPLER_COUNT / 8u; ++i) {
        draw(&buffer, &large);
    }
    require(heaps_made >= 6, "the draws did not cross the end of the sampler heap");
    cases++;
}

int main(void)
{
    for (Uint32 small_draws = 1; small_draws <= 8; ++small_draws) {
        cross_heap_end(small_draws);
    }
    printf("test_sdl3_d3d12: %d cases passed\n", cases);
    return 0;
}
