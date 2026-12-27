/* d3d12_gl.h -- the part of the D3D12 / DXGI C interface that
 * rsx_d3d12_backend.c uses, declared here so the same renderer source can run
 * on OpenGL 4.3 (d3d12_gl.c): on the Switch, and on Windows for testing.
 * Only the members the renderer reads or writes exist. Enum values are the
 * API's, because the renderer packs them into cache keys and casts back. */
#ifndef D3D12_GL_H
#define D3D12_GL_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Own names, so a Windows build can also link the system libraries. */
#define D3D12SerializeRootSignature d3d12gl_SerializeRootSignature
#define D3D12GetDebugInterface      d3d12gl_GetDebugInterface
#define CreateDXGIFactory1          d3d12gl_CreateDXGIFactory1
#define D3DCompile                  d3d12gl_Compile

#ifndef _WIN32
typedef int32_t HRESULT;
typedef uint8_t UINT8;
typedef uint64_t UINT64;
typedef float FLOAT;
typedef void* HWND;
typedef struct { LONG left, top, right, bottom; } RECT;
#define FAILED(hr) ((HRESULT)(hr) < 0)
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
#define S_OK 0
#endif
#ifndef E_FAIL
#define E_FAIL ((HRESULT)0x80004005)
#endif
#ifndef E_NOINTERFACE
#define E_NOINTERFACE ((HRESULT)0x80004002)
#endif
#ifndef UINT_MAX
#define UINT_MAX 0xFFFFFFFFu
#endif

typedef int GL_IID;
typedef const GL_IID* REFGLIID;
#define GL_DECL_IID(n, v) static const GL_IID IID_##n = v
GL_DECL_IID(ID3D12Resource, 1);        GL_DECL_IID(ID3D12DescriptorHeap, 2);
GL_DECL_IID(ID3D12PipelineState, 3);   GL_DECL_IID(ID3D12RootSignature, 4);
GL_DECL_IID(ID3D12Fence, 5);           GL_DECL_IID(ID3D12GraphicsCommandList, 6);
GL_DECL_IID(ID3D12CommandAllocator, 7);GL_DECL_IID(ID3D12CommandQueue, 8);
GL_DECL_IID(IDXGIFactory4, 9);         GL_DECL_IID(IDXGISwapChain3, 10);
/* never provided: QueryInterface and D3D12GetDebugInterface refuse these */
GL_DECL_IID(IDXGIFactory5, 100); GL_DECL_IID(ID3D12Debug, 101); GL_DECL_IID(ID3D12InfoQueue, 102);

/* ---- enums --------------------------------------------------------------- */
typedef enum { DXGI_FORMAT_UNKNOWN = 0, DXGI_FORMAT_R32G32B32A32_FLOAT = 2, DXGI_FORMAT_R32G32B32_FLOAT = 6,
    DXGI_FORMAT_R16G16B16A16_FLOAT = 10, DXGI_FORMAT_R32G32_FLOAT = 16, DXGI_FORMAT_R8G8B8A8_TYPELESS = 27,
    DXGI_FORMAT_R8G8B8A8_UNORM = 28, DXGI_FORMAT_R16G16_FLOAT = 34, DXGI_FORMAT_R16G16_UNORM = 35,
    DXGI_FORMAT_R32_FLOAT = 41, DXGI_FORMAT_R32_UINT = 42, DXGI_FORMAT_R24G8_TYPELESS = 44,
    DXGI_FORMAT_D24_UNORM_S8_UINT = 45, DXGI_FORMAT_R24_UNORM_X8_TYPELESS = 46, DXGI_FORMAT_X24_TYPELESS_G8_UINT = 47,
    DXGI_FORMAT_R8G8_UNORM = 49, DXGI_FORMAT_R16_FLOAT = 54, DXGI_FORMAT_R16_UNORM = 56, DXGI_FORMAT_R8_UNORM = 61,
    DXGI_FORMAT_BC1_UNORM = 71, DXGI_FORMAT_BC2_UNORM = 74, DXGI_FORMAT_BC3_UNORM = 77,
    DXGI_FORMAT_B8G8R8A8_UNORM = 87, DXGI_FORMAT_B8G8R8A8_TYPELESS = 90 } DXGI_FORMAT;
typedef enum { D3D12_BLEND_ZERO = 1, D3D12_BLEND_ONE, D3D12_BLEND_SRC_COLOR, D3D12_BLEND_INV_SRC_COLOR, D3D12_BLEND_SRC_ALPHA,
    D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_DEST_ALPHA, D3D12_BLEND_INV_DEST_ALPHA, D3D12_BLEND_DEST_COLOR,
    D3D12_BLEND_INV_DEST_COLOR, D3D12_BLEND_SRC_ALPHA_SAT, D3D12_BLEND_BLEND_FACTOR = 14, D3D12_BLEND_INV_BLEND_FACTOR } D3D12_BLEND;
typedef enum { D3D12_BLEND_OP_ADD = 1, D3D12_BLEND_OP_SUBTRACT, D3D12_BLEND_OP_REV_SUBTRACT, D3D12_BLEND_OP_MIN, D3D12_BLEND_OP_MAX } D3D12_BLEND_OP;
typedef enum { D3D12_COMPARISON_FUNC_NEVER = 1, D3D12_COMPARISON_FUNC_LESS, D3D12_COMPARISON_FUNC_EQUAL, D3D12_COMPARISON_FUNC_LESS_EQUAL,
    D3D12_COMPARISON_FUNC_GREATER, D3D12_COMPARISON_FUNC_NOT_EQUAL, D3D12_COMPARISON_FUNC_GREATER_EQUAL, D3D12_COMPARISON_FUNC_ALWAYS } D3D12_COMPARISON_FUNC;
typedef enum { D3D12_STENCIL_OP_KEEP = 1, D3D12_STENCIL_OP_ZERO, D3D12_STENCIL_OP_REPLACE, D3D12_STENCIL_OP_INCR_SAT, D3D12_STENCIL_OP_DECR_SAT,
    D3D12_STENCIL_OP_INVERT, D3D12_STENCIL_OP_INCR, D3D12_STENCIL_OP_DECR } D3D12_STENCIL_OP;
typedef enum { D3D12_CULL_MODE_NONE = 1, D3D12_CULL_MODE_FRONT, D3D12_CULL_MODE_BACK } D3D12_CULL_MODE;
typedef enum { D3D12_FILL_MODE_WIREFRAME = 2, D3D12_FILL_MODE_SOLID } D3D12_FILL_MODE;
typedef enum { D3D12_DEPTH_WRITE_MASK_ZERO, D3D12_DEPTH_WRITE_MASK_ALL } D3D12_DEPTH_WRITE_MASK;
typedef enum { D3D12_TEXTURE_ADDRESS_MODE_WRAP = 1, D3D12_TEXTURE_ADDRESS_MODE_MIRROR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
    D3D12_TEXTURE_ADDRESS_MODE_BORDER, D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE } D3D12_TEXTURE_ADDRESS_MODE;
typedef enum { D3D12_FILTER_MIN_MAG_MIP_POINT = 0, D3D12_FILTER_MIN_MAG_MIP_LINEAR = 0x15, D3D12_FILTER_ANISOTROPIC = 0x55 } D3D12_FILTER;
typedef enum { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, D3D12_DESCRIPTOR_HEAP_TYPE_DSV } D3D12_DESCRIPTOR_HEAP_TYPE;
typedef enum { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, D3D12_DESCRIPTOR_RANGE_TYPE_UAV, D3D12_DESCRIPTOR_RANGE_TYPE_CBV, D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER } D3D12_DESCRIPTOR_RANGE_TYPE;
typedef enum { D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, D3D12_ROOT_PARAMETER_TYPE_CBV } D3D12_ROOT_PARAMETER_TYPE;
typedef enum { D3D12_SHADER_VISIBILITY_ALL = 0, D3D12_SHADER_VISIBILITY_VERTEX = 1, D3D12_SHADER_VISIBILITY_PIXEL = 5 } D3D12_SHADER_VISIBILITY;
typedef enum { D3D12_RESOURCE_DIMENSION_UNKNOWN, D3D12_RESOURCE_DIMENSION_BUFFER, D3D12_RESOURCE_DIMENSION_TEXTURE1D, D3D12_RESOURCE_DIMENSION_TEXTURE2D } D3D12_RESOURCE_DIMENSION;
typedef enum { D3D12_HEAP_TYPE_DEFAULT = 1, D3D12_HEAP_TYPE_UPLOAD, D3D12_HEAP_TYPE_READBACK, D3D12_HEAP_TYPE_UPLOAD_CPU } D3D12_HEAP_TYPE;
typedef enum { D3D12_SRV_DIMENSION_BUFFER = 1, D3D12_SRV_DIMENSION_TEXTURE2D = 4, D3D12_SRV_DIMENSION_TEXTURECUBE = 9 } D3D12_SRV_DIMENSION;
typedef enum { D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT = 1, D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE, D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE } D3D12_PRIMITIVE_TOPOLOGY_TYPE;
typedef enum { D3D_PRIMITIVE_TOPOLOGY_UNDEFINED, D3D_PRIMITIVE_TOPOLOGY_POINTLIST, D3D_PRIMITIVE_TOPOLOGY_LINELIST, D3D_PRIMITIVE_TOPOLOGY_LINESTRIP,
    D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP } D3D_PRIMITIVE_TOPOLOGY;
typedef D3D_PRIMITIVE_TOPOLOGY D3D12_PRIMITIVE_TOPOLOGY;
typedef enum { D3D12_RESOURCE_STATE_PRESENT = 0, D3D12_RESOURCE_STATE_RENDER_TARGET = 4, D3D12_RESOURCE_STATE_DEPTH_WRITE = 0x10,
    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE = 0x80, D3D12_RESOURCE_STATE_COPY_DEST = 0x400, D3D12_RESOURCE_STATE_COPY_SOURCE = 0x800,
    D3D12_RESOURCE_STATE_GENERIC_READ = 0xAC3 } D3D12_RESOURCE_STATES;
typedef enum { D3D12_CLEAR_FLAG_DEPTH = 1, D3D12_CLEAR_FLAG_STENCIL = 2 } D3D12_CLEAR_FLAGS;
typedef enum { D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT } D3D12_TEXTURE_COPY_TYPE;
typedef enum { D3D12_TEXTURE_LAYOUT_UNKNOWN, D3D12_TEXTURE_LAYOUT_ROW_MAJOR } D3D12_TEXTURE_LAYOUT;
enum { D3D12_COMMAND_LIST_TYPE_DIRECT = 0, D3D12_FENCE_FLAG_NONE = 0, D3D12_HEAP_FLAG_NONE = 0, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE = 1,
    D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET = 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL = 2, D3D12_COLOR_WRITE_ENABLE_ALL = 15,
    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA = 0, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA = 1, D3D12_RESOURCE_BARRIER_TYPE_TRANSITION = 0, D3D12_RESOURCE_BARRIER_TYPE_UAV = 2, D3D_ROOT_SIGNATURE_VERSION_1 = 1,
    D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT = 1, D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS = 4,
    D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS = 8, D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS = 16,
    DXGI_USAGE_RENDER_TARGET_OUTPUT = 0x20, DXGI_SWAP_EFFECT_FLIP_DISCARD = 4, DXGI_SCALING_STRETCH = 0, DXGI_MWA_NO_ALT_ENTER = 2,
    DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING = 2048, DXGI_PRESENT_ALLOW_TEARING = 512, DXGI_FEATURE_PRESENT_ALLOW_TEARING = 0,
    DXGI_GPU_PREFERENCE_MINIMUM_POWER = 1, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE = 2 };
#define D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES 0xFFFFFFFFu
#define D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND 0xFFFFFFFFu
#define D3D12_FLOAT32_MAX 3.402823466e+38f
#define D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING 0x1688u

/* ---- structs -------------------------------------------------------------- */
typedef struct { SIZE_T ptr; } D3D12_CPU_DESCRIPTOR_HANDLE;
typedef struct { UINT64 ptr; } D3D12_GPU_DESCRIPTOR_HANDLE;
typedef UINT64 D3D12_GPU_VIRTUAL_ADDRESS;
typedef struct { UINT Count, Quality; } DXGI_SAMPLE_DESC;
typedef struct { int Type; } D3D12_COMMAND_QUEUE_DESC;
typedef struct { D3D12_DESCRIPTOR_HEAP_TYPE Type; UINT NumDescriptors; int Flags; } D3D12_DESCRIPTOR_HEAP_DESC;
typedef struct { D3D12_HEAP_TYPE Type; } D3D12_HEAP_PROPERTIES;
typedef struct { D3D12_RESOURCE_DIMENSION Dimension; UINT64 Alignment, Width; UINT Height; USHORT DepthOrArraySize, MipLevels;
    DXGI_FORMAT Format; DXGI_SAMPLE_DESC SampleDesc; D3D12_TEXTURE_LAYOUT Layout; int Flags; } D3D12_RESOURCE_DESC;
typedef struct { DXGI_FORMAT Format; float Color[4]; struct { float Depth; UINT8 Stencil; } DepthStencil; } D3D12_CLEAR_VALUE;
typedef struct { SIZE_T Begin, End; } D3D12_RANGE;
typedef struct { UINT left, top, front, right, bottom, back; } D3D12_BOX;
typedef RECT D3D12_RECT;
typedef struct { float TopLeftX, TopLeftY, Width, Height, MinDepth, MaxDepth; } D3D12_VIEWPORT;
typedef struct { DXGI_FORMAT Format; int ViewDimension; } D3D12_DEPTH_STENCIL_VIEW_DESC;
enum { D3D12_DSV_DIMENSION_TEXTURE2D = 3 };
typedef struct { DXGI_FORMAT Format; D3D12_SRV_DIMENSION ViewDimension; UINT Shader4ComponentMapping;
    struct { UINT64 FirstElement; UINT NumElements, StructureByteStride; } Buffer;
    struct { UINT MostDetailedMip, MipLevels, PlaneSlice; float ResourceMinLODClamp; } Texture2D;
    struct { UINT MostDetailedMip, MipLevels; float ResourceMinLODClamp; } TextureCube; } D3D12_SHADER_RESOURCE_VIEW_DESC;
typedef struct { D3D12_FILTER Filter; D3D12_TEXTURE_ADDRESS_MODE AddressU, AddressV, AddressW; float MipLODBias; UINT MaxAnisotropy;
    D3D12_COMPARISON_FUNC ComparisonFunc; float BorderColor[4]; float MinLOD, MaxLOD; } D3D12_SAMPLER_DESC;
typedef struct { D3D12_FILTER Filter; D3D12_TEXTURE_ADDRESS_MODE AddressU, AddressV, AddressW; float MipLODBias; UINT MaxAnisotropy;
    D3D12_COMPARISON_FUNC ComparisonFunc; int BorderColor; float MinLOD, MaxLOD; UINT ShaderRegister, RegisterSpace;
    D3D12_SHADER_VISIBILITY ShaderVisibility; } D3D12_STATIC_SAMPLER_DESC;
typedef struct { D3D12_DESCRIPTOR_RANGE_TYPE RangeType; UINT NumDescriptors, BaseShaderRegister, RegisterSpace, OffsetInDescriptorsFromTableStart; } D3D12_DESCRIPTOR_RANGE;
typedef struct { D3D12_ROOT_PARAMETER_TYPE ParameterType;
    struct { UINT NumDescriptorRanges; const D3D12_DESCRIPTOR_RANGE* pDescriptorRanges; } DescriptorTable;
    struct { UINT ShaderRegister, RegisterSpace, Num32BitValues; } Constants;
    struct { UINT ShaderRegister, RegisterSpace; } Descriptor; D3D12_SHADER_VISIBILITY ShaderVisibility; } D3D12_ROOT_PARAMETER;
typedef struct { UINT NumParameters; const D3D12_ROOT_PARAMETER* pParameters; UINT NumStaticSamplers;
    const D3D12_STATIC_SAMPLER_DESC* pStaticSamplers; int Flags; } D3D12_ROOT_SIGNATURE_DESC;
typedef struct { const char* SemanticName; UINT SemanticIndex; DXGI_FORMAT Format; UINT InputSlot, AlignedByteOffset; int InputSlotClass; UINT InstanceDataStepRate; } D3D12_INPUT_ELEMENT_DESC;
typedef struct { const void* pShaderBytecode; SIZE_T BytecodeLength; } D3D12_SHADER_BYTECODE;
typedef struct { BOOL BlendEnable, LogicOpEnable; D3D12_BLEND SrcBlend, DestBlend; D3D12_BLEND_OP BlendOp; D3D12_BLEND SrcBlendAlpha, DestBlendAlpha;
    D3D12_BLEND_OP BlendOpAlpha; int LogicOp; UINT8 RenderTargetWriteMask; } D3D12_RENDER_TARGET_BLEND_DESC;
typedef struct { D3D12_STENCIL_OP StencilFailOp, StencilDepthFailOp, StencilPassOp; D3D12_COMPARISON_FUNC StencilFunc; } D3D12_DEPTH_STENCILOP_DESC;
typedef struct { BOOL DepthEnable; D3D12_DEPTH_WRITE_MASK DepthWriteMask; D3D12_COMPARISON_FUNC DepthFunc; BOOL StencilEnable;
    UINT8 StencilReadMask, StencilWriteMask; D3D12_DEPTH_STENCILOP_DESC FrontFace, BackFace; } D3D12_DEPTH_STENCIL_DESC;
typedef struct { D3D12_FILL_MODE FillMode; D3D12_CULL_MODE CullMode; BOOL FrontCounterClockwise; INT DepthBias; float DepthBiasClamp, SlopeScaledDepthBias; BOOL DepthClipEnable; } D3D12_RASTERIZER_DESC;
typedef struct { struct ID3D12RootSignature* pRootSignature; D3D12_SHADER_BYTECODE VS, PS;
    struct { BOOL AlphaToCoverageEnable, IndependentBlendEnable; D3D12_RENDER_TARGET_BLEND_DESC RenderTarget[8]; } BlendState;
    UINT SampleMask; D3D12_RASTERIZER_DESC RasterizerState; D3D12_DEPTH_STENCIL_DESC DepthStencilState;
    struct { const D3D12_INPUT_ELEMENT_DESC* pInputElementDescs; UINT NumElements; } InputLayout;
    D3D12_PRIMITIVE_TOPOLOGY_TYPE PrimitiveTopologyType; UINT NumRenderTargets; DXGI_FORMAT RTVFormats[8], DSVFormat; DXGI_SAMPLE_DESC SampleDesc; } D3D12_GRAPHICS_PIPELINE_STATE_DESC;
typedef struct { D3D12_GPU_VIRTUAL_ADDRESS BufferLocation; UINT SizeInBytes, StrideInBytes; } D3D12_VERTEX_BUFFER_VIEW;
typedef struct { D3D12_GPU_VIRTUAL_ADDRESS BufferLocation; UINT SizeInBytes; DXGI_FORMAT Format; } D3D12_INDEX_BUFFER_VIEW;
typedef struct { int Type; int Flags; struct { struct ID3D12Resource* pResource; UINT Subresource; D3D12_RESOURCE_STATES StateBefore, StateAfter; } Transition; } D3D12_RESOURCE_BARRIER;
typedef struct { struct ID3D12Resource* pResource; D3D12_TEXTURE_COPY_TYPE Type;
    struct { UINT64 Offset; struct { DXGI_FORMAT Format; UINT Width, Height, Depth, RowPitch; } Footprint; } PlacedFootprint; UINT SubresourceIndex; } D3D12_TEXTURE_COPY_LOCATION;
typedef struct { int Category, Severity, ID; const char* pDescription; SIZE_T DescriptionByteLength; } D3D12_MESSAGE;
typedef struct { UINT Width, Height; DXGI_FORMAT Format; BOOL Stereo; DXGI_SAMPLE_DESC SampleDesc; UINT BufferUsage, BufferCount; int Scaling, SwapEffect, AlphaMode; UINT Flags; } DXGI_SWAP_CHAIN_DESC1;

/* ---- interfaces ----------------------------------------------------------- */
#define GL_IFACE(n) typedef struct n n; typedef struct n##Vtbl n##Vtbl; struct n { const n##Vtbl* lpVtbl; }
GL_IFACE(GLUnknown); GL_IFACE(ID3D12Object); GL_IFACE(ID3D12Device); GL_IFACE(ID3D12Resource); GL_IFACE(ID3D12DescriptorHeap);
GL_IFACE(ID3D12PipelineState); GL_IFACE(ID3D12RootSignature); GL_IFACE(ID3D12Fence); GL_IFACE(ID3D12GraphicsCommandList);
GL_IFACE(ID3D12CommandAllocator); GL_IFACE(ID3D12CommandQueue); GL_IFACE(IDXGIFactory4); GL_IFACE(IDXGISwapChain3);
GL_IFACE(ID3DBlob); GL_IFACE(IDXGIFactory5); GL_IFACE(ID3D12Debug); GL_IFACE(ID3D12InfoQueue);
typedef IDXGISwapChain3 IDXGISwapChain1;
typedef ID3D12GraphicsCommandList ID3D12CommandList;
#define IUnknown GLUnknown
#define M(t, ret, name, ...) ret (*name)(t* self, ##__VA_ARGS__)
/* Release and SetName lead every table, so any object works as ID3D12Object. */
#define BASE(t) M(t, ULONG, Release); M(t, HRESULT, SetName, LPCWSTR)
struct GLUnknownVtbl { BASE(GLUnknown); };
struct ID3D12ObjectVtbl { BASE(ID3D12Object); };
struct ID3D12PipelineStateVtbl { BASE(ID3D12PipelineState); };
struct ID3D12RootSignatureVtbl { BASE(ID3D12RootSignature); };
struct ID3D12CommandAllocatorVtbl { BASE(ID3D12CommandAllocator); M(ID3D12CommandAllocator, HRESULT, Reset); };
struct ID3DBlobVtbl { BASE(ID3DBlob); M(ID3DBlob, void*, GetBufferPointer); M(ID3DBlob, SIZE_T, GetBufferSize); };
struct ID3D12ResourceVtbl { BASE(ID3D12Resource); M(ID3D12Resource, HRESULT, Map, UINT, const D3D12_RANGE*, void**);
    M(ID3D12Resource, void, Unmap, UINT, const D3D12_RANGE*); M(ID3D12Resource, D3D12_GPU_VIRTUAL_ADDRESS, GetGPUVirtualAddress); };
struct ID3D12DescriptorHeapVtbl { BASE(ID3D12DescriptorHeap);
    M(ID3D12DescriptorHeap, D3D12_CPU_DESCRIPTOR_HANDLE*, GetCPUDescriptorHandleForHeapStart, D3D12_CPU_DESCRIPTOR_HANDLE*);
    M(ID3D12DescriptorHeap, D3D12_GPU_DESCRIPTOR_HANDLE*, GetGPUDescriptorHandleForHeapStart, D3D12_GPU_DESCRIPTOR_HANDLE*); };
struct ID3D12FenceVtbl { BASE(ID3D12Fence); M(ID3D12Fence, UINT64, GetCompletedValue); M(ID3D12Fence, HRESULT, SetEventOnCompletion, UINT64, HANDLE); };
struct ID3D12CommandQueueVtbl { BASE(ID3D12CommandQueue); M(ID3D12CommandQueue, HRESULT, Signal, ID3D12Fence*, UINT64);
    M(ID3D12CommandQueue, void, ExecuteCommandLists, UINT, ID3D12CommandList* const*); };
struct ID3D12DeviceVtbl { BASE(ID3D12Device); M(ID3D12Device, HRESULT, QueryInterface, REFGLIID, void**);
    M(ID3D12Device, HRESULT, CreateCommandQueue, const D3D12_COMMAND_QUEUE_DESC*, REFGLIID, void**);
    M(ID3D12Device, HRESULT, CreateCommandAllocator, int, REFGLIID, void**);
    M(ID3D12Device, HRESULT, CreateCommandList, UINT, int, ID3D12CommandAllocator*, ID3D12PipelineState*, REFGLIID, void**);
    M(ID3D12Device, HRESULT, CreateCommittedResource, const D3D12_HEAP_PROPERTIES*, int, const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFGLIID, void**);
    M(ID3D12Device, HRESULT, CreateDescriptorHeap, const D3D12_DESCRIPTOR_HEAP_DESC*, REFGLIID, void**);
    M(ID3D12Device, UINT, GetDescriptorHandleIncrementSize, D3D12_DESCRIPTOR_HEAP_TYPE);
    M(ID3D12Device, HRESULT, CreateFence, UINT64, int, REFGLIID, void**);
    M(ID3D12Device, HRESULT, CreateRootSignature, UINT, const void*, SIZE_T, REFGLIID, void**);
    M(ID3D12Device, HRESULT, CreateGraphicsPipelineState, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFGLIID, void**);
    M(ID3D12Device, void, CreateShaderResourceView, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
    M(ID3D12Device, void, CreateRenderTargetView, ID3D12Resource*, const void*, D3D12_CPU_DESCRIPTOR_HANDLE);
    M(ID3D12Device, void, CreateDepthStencilView, ID3D12Resource*, const D3D12_DEPTH_STENCIL_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
    M(ID3D12Device, void, CreateSampler, const D3D12_SAMPLER_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
    M(ID3D12Device, HRESULT, GetDeviceRemovedReason); };
#define CL ID3D12GraphicsCommandList
struct ID3D12GraphicsCommandListVtbl { BASE(CL); M(CL, HRESULT, Close); M(CL, HRESULT, Reset, ID3D12CommandAllocator*, ID3D12PipelineState*);
    M(CL, void, ResourceBarrier, UINT, const D3D12_RESOURCE_BARRIER*);
    M(CL, void, CopyResource, ID3D12Resource*, ID3D12Resource*);
    M(CL, void, CopyTextureRegion, const D3D12_TEXTURE_COPY_LOCATION*, UINT, UINT, UINT, const D3D12_TEXTURE_COPY_LOCATION*, const D3D12_BOX*);
    M(CL, void, OMSetRenderTargets, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, BOOL, const D3D12_CPU_DESCRIPTOR_HANDLE*);
    M(CL, void, OMSetStencilRef, UINT); M(CL, void, OMSetBlendFactor, const float*);
    M(CL, void, ClearRenderTargetView, D3D12_CPU_DESCRIPTOR_HANDLE, const float*, UINT, const D3D12_RECT*);
    M(CL, void, ClearDepthStencilView, D3D12_CPU_DESCRIPTOR_HANDLE, int, float, UINT8, UINT, const D3D12_RECT*);
    M(CL, void, RSSetViewports, UINT, const D3D12_VIEWPORT*); M(CL, void, RSSetScissorRects, UINT, const D3D12_RECT*);
    M(CL, void, SetGraphicsRootSignature, ID3D12RootSignature*); M(CL, void, SetPipelineState, ID3D12PipelineState*);
    M(CL, void, SetDescriptorHeaps, UINT, ID3D12DescriptorHeap* const*);
    M(CL, void, SetGraphicsRootDescriptorTable, UINT, D3D12_GPU_DESCRIPTOR_HANDLE);
    M(CL, void, SetGraphicsRootConstantBufferView, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
    M(CL, void, SetGraphicsRoot32BitConstants, UINT, UINT, const void*, UINT);
    M(CL, void, IASetPrimitiveTopology, D3D12_PRIMITIVE_TOPOLOGY); M(CL, void, IASetVertexBuffers, UINT, UINT, const D3D12_VERTEX_BUFFER_VIEW*);
    M(CL, void, IASetIndexBuffer, const D3D12_INDEX_BUFFER_VIEW*);
    M(CL, void, DrawInstanced, UINT, UINT, UINT, UINT); M(CL, void, DrawIndexedInstanced, UINT, UINT, UINT, INT, UINT); };
#undef CL
struct IDXGISwapChain3Vtbl { BASE(IDXGISwapChain3); M(IDXGISwapChain3, HRESULT, QueryInterface, REFGLIID, void**);
    M(IDXGISwapChain3, UINT, GetCurrentBackBufferIndex); M(IDXGISwapChain3, HRESULT, GetBuffer, UINT, REFGLIID, void**);
    M(IDXGISwapChain3, HRESULT, Present, UINT, UINT); };
struct IDXGIFactory4Vtbl { BASE(IDXGIFactory4); M(IDXGIFactory4, HRESULT, QueryInterface, REFGLIID, void**);
    M(IDXGIFactory4, HRESULT, CreateSwapChainForHwnd, GLUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const void*, void*, IDXGISwapChain1**);
    M(IDXGIFactory4, HRESULT, MakeWindowAssociation, HWND, UINT); };
struct IDXGIFactory5Vtbl { BASE(IDXGIFactory5); M(IDXGIFactory5, HRESULT, CheckFeatureSupport, int, void*, UINT); };
struct ID3D12DebugVtbl { BASE(ID3D12Debug); M(ID3D12Debug, void, EnableDebugLayer); };
struct ID3D12InfoQueueVtbl { BASE(ID3D12InfoQueue); M(ID3D12InfoQueue, UINT64, GetNumStoredMessages); M(ID3D12InfoQueue, void, ClearStoredMessages);
    M(ID3D12InfoQueue, HRESULT, GetMessage, UINT64, D3D12_MESSAGE*, SIZE_T*); };
#undef M
#undef BASE

HRESULT CreateDXGIFactory1(REFGLIID, void**);
HRESULT D3D12GetDebugInterface(REFGLIID, void**);
HRESULT D3D12SerializeRootSignature(const D3D12_ROOT_SIGNATURE_DESC*, int, ID3DBlob**, ID3DBlob**);
HRESULT D3DCompile(const void* src, SIZE_T len, const char* name, const void* defs, void* inc, const char* entry, const char* target,
                   UINT f1, UINT f2, ID3DBlob** out, ID3DBlob** err);
/* The context is made on the window here (a D3D12 device needs none). */
HRESULT d3d12_gl_create_device(HWND hwnd, ID3D12Device** out);

/* hlsl_glsl.cpp: HLSL (shader model 5) -> GLSL 4.30 text whose leading "//@"
 * lines carry the register map d3d12_gl.c binds by. malloc'd; NULL and a
 * malloc'd message in *err on failure. ps: 0 = vertex, 1 = pixel. */
char* hlsl_to_glsl(const char* src, size_t len, int ps, char** err);

/* Not D3D12: n indexed draws with the state set now, each with its own mesh and first instance. `r` must stay as it is
 * until the frame has been drawn. (The layout is glMultiDrawElementsIndirect's.) */
typedef struct { UINT n, one, first; INT base; UINT inst; } RsxRunDraw;
void d3d12_gl_draw_run(ID3D12GraphicsCommandList* cl, const RsxRunDraw* r, UINT n);
#ifdef __cplusplus
}
#endif
#endif
