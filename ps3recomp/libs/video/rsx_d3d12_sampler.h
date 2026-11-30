#ifndef PS3RECOMP_RSX_D3D12_SAMPLER_H
#define PS3RECOMP_RSX_D3D12_SAMPLER_H

#include <d3d12.h>
#include "ps3emu/ps3types.h"

static inline D3D12_TEXTURE_ADDRESS_MODE rsx_d3d12_sampler_address(u32 mode)
{
    switch (mode & 0xFu) {
    case 1: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    case 2: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
    case 4: return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    case 6:
    case 7:
    case 8:
        /* Mirror-once followed by border requires a coordinate transform in
         * the shader. MIRROR_ONCE is the nearest native address mode. */
        return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
    default: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    }
}

static inline D3D12_SAMPLER_DESC rsx_d3d12_sampler_default(u32 unit)
{
    D3D12_SAMPLER_DESC desc = {0};
    desc.Filter = unit ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
    desc.AddressU = desc.AddressV = desc.AddressW =
        unit ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    desc.MaxAnisotropy = 1;
    desc.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    desc.MaxLOD = D3D12_FLOAT32_MAX;
    return desc;
}

/* Convert the raw NV4097 fragment texture registers. mips is the number of
 * levels exposed by the associated SRV. Ordinary HLSL Sample operations use
 * a standard sampler. Depth comparisons need a comparison shader and view. */
static inline D3D12_SAMPLER_DESC rsx_d3d12_sampler_desc(
    u32 filter, u32 address, u32 control0, u32 border_color, u32 mips, u32 min_anisotropy)
{
    D3D12_SAMPLER_DESC desc = {0};
    const u32 min_filter = (filter >> 16) & 7u;
    const u32 mag_filter = (filter >> 24) & 7u;
    const int min_linear = min_filter == 2u || min_filter == 4u || min_filter >= 6u;
    const int mag_linear = mag_filter == 2u || mag_filter == 4u;
    const int mip_linear = min_filter >= 5u;
    const int has_mips = min_filter >= 3u && mips > 1u;
    /* Convolution modes use the closest hardware filter available in D3D12. */
    desc.Filter = D3D12_ENCODE_BASIC_FILTER(
        min_linear ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT,
        mag_linear ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT,
        mip_linear ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT,
        D3D12_FILTER_REDUCTION_TYPE_STANDARD);

    static const u32 aniso_levels[] = {1, 2, 4, 6, 8, 10, 12, 16};
    u32 max_aniso = aniso_levels[(control0 >> 4) & 7u];
    /* At maximum quality also blend mip levels for textures using linear
     * minification and nearest-mip selection. Single-level surfaces and
     * textures that request point sampling retain their guest filter. */
    if (has_mips && mag_filter == 2u &&
        (min_filter == 6u || (min_filter == 4u && min_anisotropy == 16u)) &&
        max_aniso < min_anisotropy)
        max_aniso = min_anisotropy;
    desc.MaxAnisotropy = 1;
    if (max_aniso > 1u && min_linear && mag_linear) {
        desc.Filter = D3D12_FILTER_ANISOTROPIC;
        desc.MaxAnisotropy = max_aniso;
    }

    desc.AddressU = rsx_d3d12_sampler_address(address);
    desc.AddressV = rsx_d3d12_sampler_address(address >> 8);
    desc.AddressW = rsx_d3d12_sampler_address(address >> 16);
    desc.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;

    /* SET_TEXTURE_FILTER bias is signed 13-bit fixed point with 8 fraction bits.
     * CONTROL0 limits use unsigned 4.8 fixed point. */
    const int raw_bias = (int)(filter & 0x1FFFu);
    desc.MipLODBias = (float)(raw_bias < 0x1000 ? raw_bias : raw_bias - 0x2000) / 256.0f;
    if (has_mips) {
        const float last_mip = (float)(mips - 1u);
        desc.MinLOD = (float)((control0 >> 19) & 0xFFFu) / 256.0f;
        desc.MaxLOD = (float)((control0 >> 7) & 0xFFFu) / 256.0f;
        if (desc.MinLOD > last_mip) desc.MinLOD = last_mip;
        if (desc.MaxLOD > last_mip) desc.MaxLOD = last_mip;
        if (desc.MaxLOD < desc.MinLOD) desc.MaxLOD = desc.MinLOD;
    }

    if (desc.AddressU == D3D12_TEXTURE_ADDRESS_MODE_BORDER ||
        desc.AddressV == D3D12_TEXTURE_ADDRESS_MODE_BORDER ||
        desc.AddressW == D3D12_TEXTURE_ADDRESS_MODE_BORDER) {
        desc.BorderColor[0] = (float)((border_color >> 16) & 0xFFu) / 255.0f;
        desc.BorderColor[1] = (float)((border_color >> 8) & 0xFFu) / 255.0f;
        desc.BorderColor[2] = (float)(border_color & 0xFFu) / 255.0f;
        desc.BorderColor[3] = (float)(border_color >> 24) / 255.0f;
    }
    return desc;
}

#endif
