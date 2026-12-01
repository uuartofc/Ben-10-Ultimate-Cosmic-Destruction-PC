#ifndef PS3RECOMP_RSX_D3D12_POSTFX_H
#define PS3RECOMP_RSX_D3D12_POSTFX_H

#include <d3d12.h>

typedef struct {
    ID3D12RootSignature* root;
    ID3D12PipelineState* pipeline;
    ID3D12PipelineState* lighting_pipeline;
    ID3D12PipelineState* light_source_pipeline;
    ID3D12PipelineState* upscale_pipeline;
    ID3D12DescriptorHeap* heap;
    ID3D12DescriptorHeap* lighting_rtv;
    ID3D12DescriptorHeap* upscale_heap;
    ID3D12Resource* color;
    ID3D12Resource* lighting;
    ID3D12Resource* light_source;
    ID3D12Resource* scene;
    D3D12_CPU_DESCRIPTOR_HANDLE light_source_rtv;
    D3D12_CPU_DESCRIPTOR_HANDLE scene_rtv;
    ID3D12Resource* bound_color;
    ID3D12Resource* bound_depth;
    ID3D12Resource* upscale_source;
    ID3D12RootSignature* prompt_root;
    ID3D12PipelineState* prompt_pipeline;
    ID3D12DescriptorHeap* prompt_heap;
    ID3D12Resource* prompt_texture;
    ID3D12Resource* prompt_upload;
    int prompt_init_attempted;
    UINT descriptor_stride;
    UINT width, height;
    UINT lighting_width, lighting_height;
    UINT output_width, output_height;
    float style_strength;
} rsx_d3d12_postfx;

HRESULT rsx_d3d12_postfx_init(rsx_d3d12_postfx* fx, ID3D12Device* device,
                            UINT width, UINT height, int aa_quality, int style,
                            UINT output_width, UINT output_height);
void rsx_d3d12_postfx_apply(rsx_d3d12_postfx* fx, ID3D12Device* device,
                          ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
                          D3D12_CPU_DESCRIPTOR_HANDLE rtv);
ID3D12Resource* rsx_d3d12_postfx_scene(rsx_d3d12_postfx* fx, ID3D12Device* device,
                                     ID3D12GraphicsCommandList* cmd, ID3D12Resource* source,
                                     ID3D12Resource* depth);
void rsx_d3d12_postfx_scale_output(rsx_d3d12_postfx* fx, ID3D12Device* device,
                            ID3D12GraphicsCommandList* cmd, ID3D12Resource* source,
                            ID3D12Resource* target, D3D12_CPU_DESCRIPTOR_HANDLE rtv);
void rsx_d3d12_postfx_release(rsx_d3d12_postfx* fx);
void rsx_d3d12_postfx_prompt(rsx_d3d12_postfx* fx, ID3D12Device* device,
                           ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                           UINT width, UINT height, UINT symbol);

#endif
