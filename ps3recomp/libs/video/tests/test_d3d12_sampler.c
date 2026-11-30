#include "../rsx_d3d12_sampler.h"
#include <assert.h>
#include <stdio.h>

static void test_filters(void)
{
    const D3D12_FILTER expected[] = {
        D3D12_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT,
        D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT,
        D3D12_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT,
        D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT,
        D3D12_FILTER_MIN_POINT_MAG_MIP_LINEAR,
        D3D12_FILTER_MIN_MAG_MIP_LINEAR,
        D3D12_FILTER_MIN_MAG_MIP_LINEAR,
    };
    for (u32 min_filter = 1; min_filter <= 7; min_filter++) {
        const u32 filter = (2u << 24) | (min_filter << 16);
        D3D12_SAMPLER_DESC desc = rsx_d3d12_sampler_desc(filter, 0, 0, 0, 8, 1);
        assert(desc.Filter == expected[min_filter - 1u]);
    }

    D3D12_SAMPLER_DESC desc = rsx_d3d12_sampler_desc(0x01020000u, 0, 7u << 4, 0, 1, 1);
    assert(desc.Filter == D3D12_FILTER_MIN_LINEAR_MAG_MIP_POINT);
    assert(desc.MaxAnisotropy == 1);
    desc = rsx_d3d12_sampler_desc(0x02060000u, 0, 6u << 4, 0, 8, 8);
    assert(desc.Filter == D3D12_FILTER_ANISOTROPIC);
    assert(desc.MaxAnisotropy == 12);

    desc = rsx_d3d12_sampler_desc(0x02060000u, 0, 0, 0, 2, 8);
    assert(desc.Filter == D3D12_FILTER_ANISOTROPIC && desc.MaxAnisotropy == 8);
    desc = rsx_d3d12_sampler_desc(0x02060000u, 0, 0, 0, 1, 8);
    assert(desc.Filter == D3D12_FILTER_MIN_MAG_MIP_LINEAR && desc.MaxAnisotropy == 1);
    desc = rsx_d3d12_sampler_desc(0x01010000u, 0, 0, 0, 2, 8);
    assert(desc.Filter == D3D12_FILTER_MIN_MAG_MIP_POINT && desc.MaxAnisotropy == 1);

    desc = rsx_d3d12_sampler_desc(0x02040000u, 0, 0, 0, 4, 8);
    assert(desc.Filter == D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT);
    desc = rsx_d3d12_sampler_desc(0x02040000u, 0, 0xFFFu << 7, 0, 4, 16);
    assert(desc.Filter == D3D12_FILTER_ANISOTROPIC && desc.MaxAnisotropy == 16 && desc.MaxLOD == 3.0f);
    desc = rsx_d3d12_sampler_desc(0x02040000u, 0, 0, 0, 1, 16);
    assert(desc.Filter == D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT && desc.MaxAnisotropy == 1);
    desc = rsx_d3d12_sampler_desc(0x02050000u, 0, 0, 0, 4, 16);
    assert(desc.Filter == D3D12_FILTER_MIN_POINT_MAG_MIP_LINEAR && desc.MaxAnisotropy == 1);
}

static void test_addressing(void)
{
    const u32 address = (6u << 16) | (4u << 8) | 2u;
    D3D12_SAMPLER_DESC desc = rsx_d3d12_sampler_desc(0x02060000u, address, 0, 0x80402010u, 8, 1);
    assert(desc.AddressU == D3D12_TEXTURE_ADDRESS_MODE_MIRROR);
    assert(desc.AddressV == D3D12_TEXTURE_ADDRESS_MODE_BORDER);
    assert(desc.AddressW == D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE);
    assert(desc.BorderColor[0] == 64.0f / 255.0f);
    assert(desc.BorderColor[1] == 32.0f / 255.0f);
    assert(desc.BorderColor[2] == 16.0f / 255.0f);
    assert(desc.BorderColor[3] == 128.0f / 255.0f);
}

static void test_lod(void)
{
    const u32 filter = 0x02061EC0u;
    const u32 limits = (0x180u << 19) | (0x380u << 7);
    D3D12_SAMPLER_DESC desc = rsx_d3d12_sampler_desc(filter, 0, limits, 0, 8, 1);
    assert(desc.MipLODBias == -1.25f);
    assert(desc.MinLOD == 1.5f);
    assert(desc.MaxLOD == 3.5f);

    desc = rsx_d3d12_sampler_desc(filter, 0, limits, 0, 3, 1);
    assert(desc.MaxLOD == 2.0f);
    desc = rsx_d3d12_sampler_desc(filter, 0, limits, 0, 1, 1);
    assert(desc.MinLOD == 0.0f && desc.MaxLOD == 0.0f);
    desc = rsx_d3d12_sampler_desc(0x02020080u, 0, limits, 0, 8, 1);
    assert(desc.MipLODBias == 0.5f);
    assert(desc.MinLOD == 0.0f && desc.MaxLOD == 0.0f);
}

int main(void)
{
    test_filters();
    test_addressing();
    test_lod();
    assert(rsx_d3d12_sampler_default(0).AddressU == D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
    assert(rsx_d3d12_sampler_default(1).Filter == D3D12_FILTER_MIN_MAG_MIP_LINEAR);
    puts("D3D12 sampler translation tests passed");
    return 0;
}
