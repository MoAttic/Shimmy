/* SPDX-License-Identifier: MIT */
/* The parts of Direct3D 12 and of the SDL3 driver that its descriptor functions read, over a fake device. The device
   in test_sdl3_d3d12.c sees every heap that is set, every descriptor that is copied and every table that is bound. */
#ifndef SHIMMY_TEST_D3D12_FIXTURE_H
#define SHIMMY_TEST_D3D12_FIXTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint32_t Uint32;
typedef uint64_t Uint64;

#define MAX_TEXTURE_SAMPLERS_PER_STAGE 16
#define MAX_UNIFORM_BUFFERS_PER_STAGE 4
#define MAX_VERTEX_BUFFERS 16

typedef enum D3D12_DESCRIPTOR_HEAP_TYPE {
    D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
    D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER
} D3D12_DESCRIPTOR_HEAP_TYPE;

typedef struct D3D12_CPU_DESCRIPTOR_HANDLE {
    Uint64 ptr;
} D3D12_CPU_DESCRIPTOR_HANDLE;

typedef struct D3D12_GPU_DESCRIPTOR_HANDLE {
    Uint64 ptr;
} D3D12_GPU_DESCRIPTOR_HANDLE;

typedef struct D3D12_VERTEX_BUFFER_VIEW {
    Uint64 BufferLocation;
    Uint32 SizeInBytes;
    Uint32 StrideInBytes;
} D3D12_VERTEX_BUFFER_VIEW;

typedef struct ID3D12DescriptorHeap {
    Uint32 number;
} ID3D12DescriptorHeap;

typedef struct D3D12DescriptorHeap {
    ID3D12DescriptorHeap *handle;
    Uint32 maxDescriptors;
    Uint32 currentDescriptorIndex;
    Uint32 descriptorSize;
    D3D12_CPU_DESCRIPTOR_HANDLE descriptorHeapCPUStart;
    D3D12_GPU_DESCRIPTOR_HANDLE descriptorHeapGPUStart;
    ID3D12DescriptorHeap object;
} D3D12DescriptorHeap;

typedef struct D3D12BufferContainer {
    Uint32 size;
} D3D12BufferContainer;

typedef struct D3D12Buffer {
    D3D12BufferContainer *container;
    Uint64 virtualAddress;
} D3D12Buffer;

typedef struct D3D12UniformBuffer {
    D3D12Buffer *buffer;
    Uint32 drawOffset;
} D3D12UniformBuffer;

typedef struct D3D12GraphicsRootSignature {
    Uint32 vertexSamplerRootIndex;
    Uint32 vertexSamplerTextureRootIndex;
    Uint32 vertexStorageTextureRootIndex;
    Uint32 vertexStorageBufferRootIndex;
    Uint32 fragmentSamplerRootIndex;
    Uint32 fragmentSamplerTextureRootIndex;
    Uint32 fragmentStorageTextureRootIndex;
    Uint32 fragmentStorageBufferRootIndex;
    Uint32 vertexUniformBufferRootIndex[MAX_UNIFORM_BUFFERS_PER_STAGE];
    Uint32 fragmentUniformBufferRootIndex[MAX_UNIFORM_BUFFERS_PER_STAGE];
} D3D12GraphicsRootSignature;

typedef struct D3D12GraphicsPipeline {
    struct {
        Uint32 num_vertex_samplers;
        Uint32 num_vertex_storage_textures;
        Uint32 num_vertex_storage_buffers;
        Uint32 num_vertex_uniform_buffers;
        Uint32 num_fragment_samplers;
        Uint32 num_fragment_storage_textures;
        Uint32 num_fragment_storage_buffers;
        Uint32 num_fragment_uniform_buffers;
    } header;
    D3D12GraphicsRootSignature *rootSignature;
    Uint32 vertexStrides[MAX_VERTEX_BUFFERS];
} D3D12GraphicsPipeline;

typedef struct D3D12Renderer {
    int device;
} D3D12Renderer;

typedef D3D12_CPU_DESCRIPTOR_HANDLE StageHandles[MAX_TEXTURE_SAMPLERS_PER_STAGE];

typedef struct D3D12CommandBuffer {
    D3D12Renderer *renderer;
    int graphicsCommandList;
    D3D12DescriptorHeap *gpuDescriptorHeaps[2];
    D3D12GraphicsPipeline *currentGraphicsPipeline;
    bool needVertexBufferBind;
    bool needVertexSamplerBind;
    bool needVertexStorageTextureBind;
    bool needVertexStorageBufferBind;
    bool needVertexUniformBufferBind[MAX_UNIFORM_BUFFERS_PER_STAGE];
    bool needFragmentSamplerBind;
    bool needFragmentStorageTextureBind;
    bool needFragmentStorageBufferBind;
    bool needFragmentUniformBufferBind[MAX_UNIFORM_BUFFERS_PER_STAGE];
    Uint32 vertexBufferCount;
    D3D12Buffer *vertexBuffers[MAX_VERTEX_BUFFERS];
    Uint32 vertexBufferOffsets[MAX_VERTEX_BUFFERS];
    StageHandles vertexSamplerDescriptorHandles;
    StageHandles vertexSamplerTextureDescriptorHandles;
    StageHandles vertexStorageTextureDescriptorHandles;
    StageHandles vertexStorageBufferDescriptorHandles;
    StageHandles fragmentSamplerDescriptorHandles;
    StageHandles fragmentSamplerTextureDescriptorHandles;
    StageHandles fragmentStorageTextureDescriptorHandles;
    StageHandles fragmentStorageBufferDescriptorHandles;
    D3D12UniformBuffer *vertexUniformBuffers[MAX_UNIFORM_BUFFERS_PER_STAGE];
    D3D12UniformBuffer *fragmentUniformBuffers[MAX_UNIFORM_BUFFERS_PER_STAGE];
} D3D12CommandBuffer;

/* The fake device. */
D3D12DescriptorHeap *D3D12_INTERNAL_AcquireGPUDescriptorHeapFromPool(D3D12CommandBuffer *commandBuffer,
                                                                     D3D12_DESCRIPTOR_HEAP_TYPE type);
void fixture_set_heaps(ID3D12DescriptorHeap *const *heaps);
void fixture_copy_descriptor(D3D12_CPU_DESCRIPTOR_HANDLE to);
void fixture_bind_table(Uint32 root, D3D12_GPU_DESCRIPTOR_HANDLE table);

#define ID3D12GraphicsCommandList_SetDescriptorHeaps(list, count, heaps) fixture_set_heaps(heaps)
#define ID3D12Device_CopyDescriptorsSimple(device, count, to, from, type) ((void)(from), fixture_copy_descriptor(to))
#define ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, root, table) fixture_bind_table(root, table)
#define ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(list, root, address) ((void)(address))
#define ID3D12GraphicsCommandList_IASetVertexBuffers(list, first, count, views) ((void)(views))

/* Binds what a draw needs, as SDL3 does before each draw. */
void fixture_bind_graphics_resources(D3D12CommandBuffer *commandBuffer);

#endif
