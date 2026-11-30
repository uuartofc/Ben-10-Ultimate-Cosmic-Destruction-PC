#ifndef RSX_D3D12_ZETA_H
#define RSX_D3D12_ZETA_H

#define RSX_D3D12_ZETA_CAPACITY 16u
#define RSX_D3D12_ZETA_PACK_VIEWS 3u

typedef struct {
    u32 offset, pitch, dma, format;
    u32 width, height;
    u32 raster_width, raster_height;
    ID3D12Resource* resource;
    D3D12_CPU_DESCRIPTOR_HANDLE dsv;
    ID3D12Resource* packed;
    int initialized;
    int packed_current;
    int pack_failed;
} RsxD3D12ZetaSurface;

typedef struct {
    RsxD3D12ZetaSurface surfaces[RSX_D3D12_ZETA_CAPACITY];
    UINT surface_count;
    ID3D12DescriptorHeap* dsv_heap;
    UINT dsv_stride;
    ID3D12DescriptorHeap* pack_heap;
    UINT pack_stride;
    ID3D12RootSignature* pack_root;
    ID3D12PipelineState* pack_pso;
    int pack_setup_failed;
} RsxD3D12ZetaStore;

static void rsx_d3d12_zeta_release(RsxD3D12ZetaStore* store)
{
    for (UINT i = 0; i < store->surface_count; ++i) {
        RsxD3D12ZetaSurface* surface = &store->surfaces[i];
        if (surface->packed) surface->packed->lpVtbl->Release(surface->packed);
        if (surface->resource) surface->resource->lpVtbl->Release(surface->resource);
    }
    if (store->pack_pso) store->pack_pso->lpVtbl->Release(store->pack_pso);
    if (store->pack_root) store->pack_root->lpVtbl->Release(store->pack_root);
    if (store->pack_heap) store->pack_heap->lpVtbl->Release(store->pack_heap);
    if (store->dsv_heap) store->dsv_heap->lpVtbl->Release(store->dsv_heap);
    memset(store, 0, sizeof(*store));
}

static HRESULT rsx_d3d12_zeta_texture(ID3D12Device* device, UINT width, UINT height,
    DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state,
    const D3D12_CLEAR_VALUE* clear, ID3D12Resource** resource)
{
    D3D12_HEAP_PROPERTIES heap = {0};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC desc = {0};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;

    return device->lpVtbl->CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE,
        &desc, state, clear, &IID_ID3D12Resource, (void**)resource);
}

static RsxD3D12ZetaSurface* rsx_d3d12_zeta_get(RsxD3D12ZetaStore* store, ID3D12Device* device,
    u32 offset, u32 pitch, u32 dma, u32 format, u32 width, u32 height,
    u32 raster_width, u32 raster_height)
{
    /* A Z24S8 texture has one 32-bit guest word per physical sample. */
    if (!offset || format != 2u || !width || !height || pitch / 4u < width ||
        raster_width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        raster_height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        return NULL;

    for (UINT i = 0; i < store->surface_count; ++i) {
        RsxD3D12ZetaSurface* surface = &store->surfaces[i];
        if (surface->offset == offset && surface->pitch == pitch && surface->dma == dma &&
            surface->format == format && surface->width == width && surface->height == height)
            return surface->resource ? surface : NULL;
    }
    if (store->surface_count == RSX_D3D12_ZETA_CAPACITY)
        return NULL;

    if (!store->dsv_heap) {
        D3D12_DESCRIPTOR_HEAP_DESC desc = {0};
        desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        desc.NumDescriptors = RSX_D3D12_ZETA_CAPACITY;
        if (FAILED(device->lpVtbl->CreateDescriptorHeap(device, &desc,
                &IID_ID3D12DescriptorHeap, (void**)&store->dsv_heap)))
            return NULL;
        store->dsv_stride = device->lpVtbl->GetDescriptorHandleIncrementSize(device, desc.Type);
    }

    /* Slots and their descriptors stay live until the backend drains its queue. */
    const UINT index = store->surface_count++;
    RsxD3D12ZetaSurface* surface = &store->surfaces[index];
    surface->offset = offset;
    surface->pitch = pitch;
    surface->dma = dma;
    surface->format = format;
    surface->width = width;
    surface->height = height;
    surface->raster_width = raster_width;
    surface->raster_height = raster_height;

    D3D12_CLEAR_VALUE clear = {0};
    clear.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    clear.DepthStencil.Depth = 1.0f;
    if (FAILED(rsx_d3d12_zeta_texture(device, raster_width, raster_height, DXGI_FORMAT_R24G8_TYPELESS,
            D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE,
            &clear, &surface->resource)))
        return NULL;

    D3D12_DEPTH_STENCIL_VIEW_DESC view = {0};
    view.Format = clear.Format;
    view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    store->dsv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(store->dsv_heap, &surface->dsv);
    surface->dsv.ptr += (SIZE_T)index * store->dsv_stride;
    device->lpVtbl->CreateDepthStencilView(device, surface->resource, &view, surface->dsv);
    return surface;
}

static RsxD3D12ZetaSurface* rsx_d3d12_zeta_find_alias(RsxD3D12ZetaStore* store,
    u32 offset, u32 pitch, u32 dma, u32 width, u32 height)
{
    RsxD3D12ZetaSurface* horizontal_2x = NULL;
    if (!offset || !width || !height || pitch / 4u < width)
        return NULL;

    for (UINT i = 0; i < store->surface_count; ++i) {
        RsxD3D12ZetaSurface* surface = &store->surfaces[i];
        if (!surface->resource || surface->offset != offset || surface->pitch != pitch ||
            surface->dma != dma || surface->height != height)
            continue;
        if (surface->width == width)
            return surface;
        if (width == 2u * surface->width)
            horizontal_2x = surface;
    }
    return horizontal_2x;
}

static int rsx_d3d12_zeta_pack_pipeline(RsxD3D12ZetaStore* store, ID3D12Device* device)
{
    if (store->pack_pso) return 1;
    if (store->pack_setup_failed) return 0;

    static const char shader[] =
        "Texture2D<float> depth : register(t0);\n"
        "Texture2D<uint> stencil : register(t1);\n"
        "RWTexture2D<float4> packed : register(u0);\n"
        "[numthreads(8, 8, 1)]\n"
        "void main(uint3 id : SV_DispatchThreadID) {\n"
        "    uint width, height;\n"
        "    packed.GetDimensions(width, height);\n"
        "    if (id.x >= width || id.y >= height) return;\n"
        "    uint depthWidth, depthHeight; depth.GetDimensions(depthWidth, depthHeight);\n"
        "    uint2 inputPixel = id.xy;\n"
        "    [branch] if (depthWidth != width || depthHeight != height) {\n"
        "        uint2 extent = uint2(depthWidth, depthHeight);\n"
        "        inputPixel = ((id.xy * 2 + 1) * extent) / (2 * uint2(width, height));\n"
        "    }\n"
        "    const int3 texel = int3(inputPixel, 0);\n"
        "    precise float scaled = saturate(depth.Load(texel)) * 16777215.0f;\n"
        "    uint z = (uint)scaled;\n"
        "    z += (uint)(scaled - (float)z >= 0.5f);\n"
        "    packed[id.xy] = float4((z >> 8) & 255, z & 255, stencil.Load(texel), z >> 16) / 255.0f;\n"
        "}\n";

    D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {0};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap_desc.NumDescriptors = RSX_D3D12_ZETA_CAPACITY * RSX_D3D12_ZETA_PACK_VIEWS;
    heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    HRESULT hr = device->lpVtbl->CreateDescriptorHeap(device, &heap_desc,
        &IID_ID3D12DescriptorHeap, (void**)&store->pack_heap);
    if (FAILED(hr)) goto fail;
    store->pack_stride = device->lpVtbl->GetDescriptorHandleIncrementSize(device, heap_desc.Type);

    D3D12_DESCRIPTOR_RANGE ranges[2] = {0};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = 2;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = 1;
    ranges[1].OffsetInDescriptorsFromTableStart = 2;

    D3D12_ROOT_PARAMETER param = {0};
    param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    param.DescriptorTable.NumDescriptorRanges = 2;
    param.DescriptorTable.pDescriptorRanges = ranges;
    param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC root_desc = {0};
    root_desc.NumParameters = 1;
    root_desc.pParameters = &param;
    ID3DBlob* signature = NULL;
    hr = D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, NULL);
    if (SUCCEEDED(hr)) {
        hr = device->lpVtbl->CreateRootSignature(device, 0,
            signature->lpVtbl->GetBufferPointer(signature), signature->lpVtbl->GetBufferSize(signature),
            &IID_ID3D12RootSignature, (void**)&store->pack_root);
    }
    if (signature) signature->lpVtbl->Release(signature);
    if (FAILED(hr)) goto fail;

    ID3DBlob* code = NULL;
    ID3DBlob* diagnostics = NULL;
    hr = D3DCompile(shader, sizeof(shader) - 1, "rsx_zeta_pack", NULL, NULL,
        "main", "cs_5_0", 0, 0, &code, &diagnostics);
    if (diagnostics) {
        if (FAILED(hr)) fprintf(stderr, "[RSX zeta] %s\n",
            (const char*)diagnostics->lpVtbl->GetBufferPointer(diagnostics));
        diagnostics->lpVtbl->Release(diagnostics);
    }
    if (SUCCEEDED(hr)) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline = {0};
        pipeline.pRootSignature = store->pack_root;
        pipeline.CS.pShaderBytecode = code->lpVtbl->GetBufferPointer(code);
        pipeline.CS.BytecodeLength = code->lpVtbl->GetBufferSize(code);
        hr = device->lpVtbl->CreateComputePipelineState(device, &pipeline,
            &IID_ID3D12PipelineState, (void**)&store->pack_pso);
    }
    if (code) code->lpVtbl->Release(code);
    if (SUCCEEDED(hr)) return 1;

fail:
    store->pack_setup_failed = 1;
    fprintf(stderr, "[RSX zeta] could not create packing pipeline (0x%08lX)\n", (unsigned long)hr);
    return 0;
}

static int rsx_d3d12_zeta_pack_views(RsxD3D12ZetaStore* store, ID3D12Device* device,
    RsxD3D12ZetaSurface* surface, UINT first_view)
{
    if (surface->packed) return 1;
    if (surface->pack_failed) return 0;

    const HRESULT hr = rsx_d3d12_zeta_texture(device, surface->width, surface->height,
        DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, NULL, &surface->packed);
    if (FAILED(hr)) {
        surface->pack_failed = 1;
        return 0;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE handle;
    store->pack_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(store->pack_heap, &handle);
    handle.ptr += (SIZE_T)first_view * store->pack_stride;
    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {0};
    srv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    device->lpVtbl->CreateShaderResourceView(device, surface->resource, &srv, handle);

    handle.ptr += store->pack_stride;
    srv.Format = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    srv.Texture2D.PlaneSlice = 1;
    srv.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
        D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1,
        D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_0,
        D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_0,
        D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
    device->lpVtbl->CreateShaderResourceView(device, surface->resource, &srv, handle);

    handle.ptr += store->pack_stride;
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav = {0};
    uav.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    device->lpVtbl->CreateUnorderedAccessView(device, surface->packed, NULL, &uav, handle);
    return 1;
}

static void rsx_d3d12_zeta_modified(RsxD3D12ZetaSurface* surface)
{
    if (surface) surface->packed_current = 0;
}

static ID3D12Resource* rsx_d3d12_zeta_pack(RsxD3D12ZetaStore* store, ID3D12Device* device,
    ID3D12GraphicsCommandList* list, RsxD3D12ZetaSurface* surface, int* commands_recorded)
{
    if (commands_recorded) *commands_recorded = 0;
    if (!surface || !surface->initialized) return NULL;
    if (surface->packed_current) return surface->packed;
    if (!rsx_d3d12_zeta_pack_pipeline(store, device)) return NULL;

    const UINT index = (UINT)(surface - store->surfaces);
    const UINT first_view = index * RSX_D3D12_ZETA_PACK_VIEWS;
    if (!rsx_d3d12_zeta_pack_views(store, device, surface, first_view)) return NULL;

    D3D12_RESOURCE_BARRIER barriers[2] = {0};
    barriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barriers[0].Transition.pResource = surface->resource;
    barriers[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barriers[1].Transition.pResource = surface->packed;
    barriers[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barriers[1].Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    list->lpVtbl->ResourceBarrier(list, 2, barriers);

    list->lpVtbl->SetDescriptorHeaps(list, 1, &store->pack_heap);
    list->lpVtbl->SetComputeRootSignature(list, store->pack_root);
    list->lpVtbl->SetPipelineState(list, store->pack_pso);
    D3D12_GPU_DESCRIPTOR_HANDLE table;
    store->pack_heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(store->pack_heap, &table);
    table.ptr += (UINT64)first_view * store->pack_stride;
    list->lpVtbl->SetComputeRootDescriptorTable(list, 0, table);
    list->lpVtbl->Dispatch(list, (surface->width + 7) / 8, (surface->height + 7) / 8, 1);

    barriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    barriers[1].Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    list->lpVtbl->ResourceBarrier(list, 2, barriers);
    surface->packed_current = 1;
    if (commands_recorded) *commands_recorded = 1;
    return surface->packed;
}

#endif
