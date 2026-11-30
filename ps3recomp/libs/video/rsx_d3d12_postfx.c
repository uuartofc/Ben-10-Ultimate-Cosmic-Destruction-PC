#ifdef _WIN32

#include "rsx_d3d12_postfx.h"
#include <d3dcompiler.h>
#include <stdio.h>
#include <string.h>

/* Full-screen triangle, with no vertex buffer. */
static const char vertex_shader[] =
    "float4 main(uint id : SV_VertexID) : SV_Position {\n"
    "    float2 uv = float2((id << 1) & 2, id & 2);\n"
    "    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);\n"
    "}\n";

#define FRAME_SHADER_INPUTS \
    "Texture2D<float4> image : register(t0);\n" \
    "Texture2D<float> sceneDepth : register(t2);\n" \
    "SamplerState bilinear : register(s0);\n" \
    "cbuffer Frame : register(b0) { float2 texel; float2 lightTexel; float strength; float depthAvailable; };\n" \
    "float luma(float3 color) { return dot(color, float3(0.2126, 0.7152, 0.0722)); }\n" \
    "float depthAt(float2 uv) {\n" \
    "    return sceneDepth.Load(int3(clamp(uv, 0, 1 - texel * 0.51) / texel, 0));\n" \
    "}\n"

#define SKY_LIGHT \
    "float skylight(float2 uv) {\n" \
    "    float depth = depthAt(uv);\n" \
    "    if (depth < 0.996) return 0;\n" \
    "    float3 color = image.SampleLevel(bilinear, uv, 0).rgb;\n" \
    "    float chroma = max(color.r, max(color.g, color.b)) - min(color.r, min(color.g, color.b));\n" \
    "    return smoothstep(0.65, 0.91, luma(color)) * (1 - smoothstep(0.22, 0.65, chroma))\n" \
    "         * smoothstep(0.996, 0.9995, depth);\n" \
    "}\n"

/* The source position and intensity are shared by every lighting pixel. */
static const char light_source_shader[] = FRAME_SHADER_INPUTS SKY_LIGHT
    "float4 main(float4 position : SV_Position) : SV_Target {\n"
    "    float2 source = 0; float total = 0;\n"
    "    [unroll] for (int y = 0; y < 3; ++y) {\n"
    "        [unroll] for (int x = 0; x < 5; ++x) {\n"
    "            float2 probe = float2(0.1 + x * 0.2, 0.08 + y * 0.17);\n"
    "            float score = skylight(probe);\n"
    "            score *= score; source += score * probe; total += score;\n"
    "        }\n"
    "    }\n"
    "    return total < 0.5 ? 0 : float4(source / total, saturate(total), 0);\n"
    "}\n";

/* The reduced-resolution target stores bright color in RGB and contact
 * shading in alpha. Combining them keeps the full-resolution pass cheap. */
static const char lighting_shader[] = FRAME_SHADER_INPUTS SKY_LIGHT
    "Texture2D<float4> lightSource : register(t3);\n"
    "float3 highlights(float2 uv) {\n"
    "    float3 color = image.SampleLevel(bilinear, uv, 0).rgb;\n"
    "    float peak = max(color.r, max(color.g, color.b));\n"
    "    return color * smoothstep(0.71, 0.94, lerp(luma(color), peak, 0.75));\n"
    "}\n"
    "float occlusion(float2 uv, float z, float2 offset) {\n"
    "    float difference = (z - depthAt(uv + offset * texel)) / max(1.0 - z, 0.002);\n"
    "    return smoothstep(0.012, 0.075, difference) * (1 - smoothstep(0.24, 0.65, difference));\n"
    "}\n"
    "float3 lightShafts(float2 uv) {\n"
    "    float3 light = lightSource.Load(int3(0, 0, 0)).xyz;\n"
    "    if (light.z == 0) return 0;\n"
    "    float2 source = light.xy;\n"
    "    float2 ray = (source - uv) * 0.12;\n"
    "    float illumination = 0; float decay = 1;\n"
    "    [unroll] for (int i = 1; i <= 7; ++i) {\n"
    "        illumination += skylight(uv + ray * i) * decay;\n"
    "        decay *= 0.83;\n"
    "    }\n"
    "    float distanceFade = 1 - smoothstep(0.25, 0.76, length(source - uv));\n"
    "    return float3(1, 0.91, 0.75) * (illumination * distanceFade * light.z * 0.05);\n"
    "}\n"
    "float4 main(float4 position : SV_Position) : SV_Target {\n"
    "    float2 uv = position.xy * lightTexel;\n"
    "    float2 footprint = lightTexel * 0.27;\n"
    "    float3 glow = (highlights(uv + footprint) + highlights(uv - footprint)\n"
    "        + highlights(uv + float2(footprint.x, -footprint.y))\n"
    "        + highlights(uv + float2(-footprint.x, footprint.y))) * 0.25;\n"
    "    float contact = 0;\n"
    "    if (depthAvailable > 0) {\n"
    "        glow += lightShafts(uv);\n"
    "        float z = depthAt(uv);\n"
    "        if (z > 0.02 && z < 0.99999) {\n"
    "            contact = (occlusion(uv,z,float2(-4,0)) + occlusion(uv,z,float2(4,0))\n"
    "                     + occlusion(uv,z,float2(0,-4)) + occlusion(uv,z,float2(0,4))\n"
    "                     + occlusion(uv,z,float2(-6,-6)) + occlusion(uv,z,float2(6,6))\n"
    "                     + occlusion(uv,z,float2(6,-6)) + occlusion(uv,z,float2(-6,6))) * 0.125;\n"
    "        }\n"
    "    }\n"
    "    return float4(glow, contact);\n"
    "}\n";

/* Use FXAA's luma edge search on the composited image. Flat areas bypass
 * the edge search and continue to the optional color and lighting pass. */
static const char pixel_shader[] = FRAME_SHADER_INPUTS
    "Texture2D<float4> lighting : register(t1);\n"
    "float readLuma(float2 uv) { return luma(image.SampleLevel(bilinear, uv, 0).rgb); }\n"
    "float3 antialias(float2 uv, float3 center, out float detail) {\n"
    "    detail = 0;\n"
    "#if AA_MODE > 0 || STYLE\n"
    "    float m = luma(center);\n"
    "    float n = readLuma(uv - float2(0, texel.y));\n"
    "    float s = readLuma(uv + float2(0, texel.y));\n"
    "    float w = readLuma(uv - float2(texel.x, 0));\n"
    "    float e = readLuma(uv + float2(texel.x, 0));\n"
    "    float highest = max(m, max(max(n, s), max(w, e)));\n"
    "    float lowest = min(m, min(min(n, s), min(w, e)));\n"
    "    float range = highest - lowest;\n"
    "#if STYLE\n"
    "    float localContrast = m - (n + s + w + e) * 0.25;\n"
    "    detail = clamp(localContrast * 0.35, -0.022, 0.022) * (1 - smoothstep(0.11, 0.30, range));\n"
    "#endif\n"
    "#endif\n"
    "#if AA_MODE > 0\n"
    "#if AA_MODE == 2\n"
    "#define SEARCH_STEPS 6\n"
    "    if (range < max(0.035, highest * 0.12)) return center;\n"
    "    static const float distances[6] = {1, 2, 3.5, 5.5, 8.5, 12};\n"
    "    static const float subpixelStrength = 0.65;\n"
    "#else\n"
    "#define SEARCH_STEPS 3\n"
    "    if (range < max(0.06, highest * 0.17)) return center;\n"
    "    static const float distances[3] = {1, 2, 4};\n"
    "    static const float subpixelStrength = 0.45;\n"
    "#endif\n"
    "    float nw = readLuma(uv - texel);\n"
    "    float ne = readLuma(uv + float2(texel.x, -texel.y));\n"
    "    float sw = readLuma(uv + float2(-texel.x, texel.y));\n"
    "    float se = readLuma(uv + texel);\n"
    "    float horizontal = 2 * abs(n + s - 2 * m) + abs(nw + sw - 2 * w) + abs(ne + se - 2 * e);\n"
    "    float vertical = 2 * abs(w + e - 2 * m) + abs(nw + ne - 2 * n) + abs(sw + se - 2 * s);\n"
    "    bool acrossY = horizontal >= vertical;\n"
    "    float previous = acrossY ? n : w;\n"
    "    float next = acrossY ? s : e;\n"
    "    bool towardPrevious = abs(previous - m) >= abs(next - m);\n"
    "    float neighbor = towardPrevious ? previous : next;\n"
    "    float2 normal = (acrossY ? float2(0, texel.y) : float2(texel.x, 0)) * (towardPrevious ? -1 : 1);\n"
    "    float2 tangent = acrossY ? float2(texel.x, 0) : float2(0, texel.y);\n"
    "    float2 edge = uv + normal * 0.5;\n"
    "    float midpoint = 0.5 * (m + neighbor);\n"
    "    float gradient = abs(neighbor - m) * 0.25;\n"
    "    float left = 0, right = 0, leftDelta = 0, rightDelta = 0;\n"
    "    [unroll] for (int i = 0; i < SEARCH_STEPS; ++i) {\n"
    "        if (i == 0 || abs(leftDelta) < gradient) {\n"
    "            left = distances[i]; leftDelta = readLuma(edge - tangent * left) - midpoint;\n"
    "        }\n"
    "        if (i == 0 || abs(rightDelta) < gradient) {\n"
    "            right = distances[i]; rightDelta = readLuma(edge + tangent * right) - midpoint;\n"
    "        }\n"
    "    }\n"
    "    float nearest = left <= right ? leftDelta : rightDelta;\n"
    "    float edgeBlend = (nearest < 0) != (m < midpoint) ? 0.5 - min(left, right) / (left + right) : 0;\n"
    "    float average = (2 * (n + s + w + e) + nw + ne + sw + se) / 12;\n"
    "    float subpixel = smoothstep(0, 1, saturate(abs(average - m) / range));\n"
    "    float blend = max(edgeBlend, subpixel * subpixel * subpixelStrength);\n"
    "    return image.SampleLevel(bilinear, uv + normal * blend, 0).rgb;\n"
    "#else\n"
    "    return center;\n"
    "#endif\n"
    "}\n"
    "float3 defocus(float2 uv, float h, float3 sharpColor) {\n"
    "    float fade = smoothstep(0.984, 0.9995, h);\n"
    "    if (fade < 0.04 || h >= 0.99999) return sharpColor;\n"
    "    float2 offset = texel * (0.8 + 1.7 * fade);\n"
    "    float depthTolerance = max((1 - h) * 0.15, 0.00045);\n"
    "    float3 sum = sharpColor; float weight = 1;\n"
    "    [unroll] for (int y = -1; y <= 1; y += 2) {\n"
    "        [unroll] for (int x = -1; x <= 1; x += 2) {\n"
    "            float2 sampleUV = uv + offset * float2(x, y);\n"
    "            float amount = 1 - smoothstep(depthTolerance, depthTolerance * 2, abs(depthAt(sampleUV) - h));\n"
    "            sum += image.SampleLevel(bilinear, sampleUV, 0).rgb * amount; weight += amount;\n"
    "        }\n"
    "    }\n"
    "    return lerp(sharpColor, sum / weight, fade * strength * 0.53);\n"
    "}\n"
    "float4 main(float4 position : SV_Position) : SV_Target {\n"
    "    float2 uv = position.xy * texel;\n"
    "    float4 center = image.SampleLevel(bilinear, uv, 0);\n"
    "    float detail;\n"
    "    float3 color = antialias(uv, center.rgb, detail);\n"
    "#if STYLE\n"
    "    float z = depthAvailable > 0 ? depthAt(uv) : 1;\n"
    "    if (depthAvailable > 0) color = defocus(uv, z, color);\n"
    "    float4 light = lighting.SampleLevel(bilinear, uv, 0);\n"
    "    float2 radius = lightTexel * 1.65;\n"
    "    float3 glow = light.rgb * 0.4 + 0.15 * (\n"
    "        lighting.SampleLevel(bilinear, uv + float2(radius.x, 0), 0).rgb\n"
    "        + lighting.SampleLevel(bilinear, uv - float2(radius.x, 0), 0).rgb\n"
    "        + lighting.SampleLevel(bilinear, uv + float2(0, radius.y), 0).rgb\n"
    "        + lighting.SampleLevel(bilinear, uv - float2(0, radius.y), 0).rgb);\n"
    "    float gray = luma(color);\n"
    "    float curve = (gray - 0.43) * gray * (1 - gray) * 0.52;\n"
    "    float3 shadows = float3(-0.008, 0.005, 0.016) * gray * (1 - smoothstep(0.06, 0.48, gray));\n"
    "    float3 warmth = float3(0.02, 0.007, -0.013) * smoothstep(0.34, 0.86, gray) * (1 - gray);\n"
    "    color = saturate(color + strength * (curve + (color - gray) * 0.09 + shadows + warmth));\n"
    "    float contact = light.a * (1 - smoothstep(0.6, 0.94, gray));\n"
    "    if (depthAvailable > 0 && z > 0.02 && z < 0.99999) {\n"
    "        float nearSurface = 1 - smoothstep(0.986, 0.9998, z);\n"
    "        float shadowDetail = smoothstep(0.018, 0.088, gray) * (1 - smoothstep(0.16, 0.38, gray));\n"
    "        color *= 1 + strength * (detail * nearSurface / max(gray, 0.12) - contact * 0.45);\n"
    "        color += strength * nearSurface * shadowDetail * 0.018;\n"
    "    }\n"
    "    color += (1 - color) * glow * (strength * 0.58);\n"
    "#endif\n"
    "    return float4(color, center.a);\n"
    "}\n";

/* Approximate a separable cubic reconstruction with five bilinear taps.
 * The local color bounds constrain ringing around text and silhouettes. */
static const char upscale_shader[] = FRAME_SHADER_INPUTS
    "float4 main(float4 position : SV_Position) : SV_Target {\n"
    "    float2 uv = position.xy * lightTexel;\n"
    "    float2 source = uv / texel - 0.5;\n"
    "    float2 base = floor(source);\n"
    "    float2 f = source - base;\n"
    "    float2 negative = -0.5 * f * (1 - f) * (1 - f);\n"
    "    float2 positive = -0.5 * f * f * (1 - f);\n"
    "    float2 middle = 1 - negative - positive;\n"
    "    float2 w2 = f * (0.5 + f * (2 - 1.5 * f));\n"
    "    float2 center = (base + 0.5 + w2 / middle) * texel;\n"
    "    float2 low = (base - 0.5) * texel;\n"
    "    float2 high = (base + 2.5) * texel;\n"
    "    float3 n = image.SampleLevel(bilinear, float2(center.x, low.y), 0).rgb;\n"
    "    float3 w = image.SampleLevel(bilinear, float2(low.x, center.y), 0).rgb;\n"
    "    float4 m = image.SampleLevel(bilinear, center, 0);\n"
    "    float3 e = image.SampleLevel(bilinear, float2(high.x, center.y), 0).rgb;\n"
    "    float3 s = image.SampleLevel(bilinear, float2(center.x, high.y), 0).rgb;\n"
    "    float2 sides = negative + positive;\n"
    "    float3 filtered = (middle.x * (negative.y * n + middle.y * m.rgb + positive.y * s)\n"
    "                     + middle.y * (negative.x * w + positive.x * e)) / (1 - sides.x * sides.y);\n"
    "    float3 bottom = min(m.rgb, min(min(n, s), min(w, e)));\n"
    "    float3 top = max(m.rgb, max(max(n, s), max(w, e)));\n"
    "    float4 linearColor = image.SampleLevel(bilinear, uv, 0);\n"
    "    float contrast = luma(top - bottom);\n"
    "    float3 color = lerp(linearColor.rgb, clamp(filtered, bottom, top), lerp(0.72, 0.94, saturate(contrast * 2)));\n"
    "    return float4(color, linearColor.a);\n"
    "}\n";

/* Both 1.5x and 2x cover at most two texels per axis. Use half-texel
 * coordinates to compute the exact footprint without extra texture loads. */
static const char resolve_shader[] = FRAME_SHADER_INPUTS
    "float4 sampleLinear(uint2 pixel) {\n"
    "    float4 color = image.Load(int3(pixel, 0));\n"
    "    return float4(color.rgb * color.rgb, color.a);\n"
    "}\n"
    "float4 main(float4 position : SV_Position) : SV_Target {\n"
    "    uint2 span = uint2(round(2 * lightTexel / texel));\n"
    "    uint2 first = uint2(position.xy) * span;\n"
    "    uint2 base = first >> 1;\n"
    "    float2 weight = 1 - float2(2 - (first & 1)) / float2(span);\n"
    "    float4 top = lerp(sampleLinear(base), sampleLinear(base + uint2(1, 0)), weight.x);\n"
    "    float4 bottom = lerp(sampleLinear(base + uint2(0, 1)), sampleLinear(base + 1), weight.x);\n"
    "    float4 color = lerp(top, bottom, weight.y);\n"
    "    return float4(sqrt(max(0, color.rgb)), color.a);\n"
    "}\n";

void rsx_d3d12_postfx_release(rsx_d3d12_postfx* fx)
{
    if (fx->scene) fx->scene->lpVtbl->Release(fx->scene);
    if (fx->light_source) fx->light_source->lpVtbl->Release(fx->light_source);
    if (fx->lighting) fx->lighting->lpVtbl->Release(fx->lighting);
    if (fx->color) fx->color->lpVtbl->Release(fx->color);
    if (fx->lighting_rtv) fx->lighting_rtv->lpVtbl->Release(fx->lighting_rtv);
    if (fx->upscale_heap) fx->upscale_heap->lpVtbl->Release(fx->upscale_heap);
    if (fx->heap) fx->heap->lpVtbl->Release(fx->heap);
    if (fx->lighting_pipeline) fx->lighting_pipeline->lpVtbl->Release(fx->lighting_pipeline);
    if (fx->light_source_pipeline) fx->light_source_pipeline->lpVtbl->Release(fx->light_source_pipeline);
    if (fx->upscale_pipeline) fx->upscale_pipeline->lpVtbl->Release(fx->upscale_pipeline);
    if (fx->pipeline) fx->pipeline->lpVtbl->Release(fx->pipeline);
    if (fx->root) fx->root->lpVtbl->Release(fx->root);
    memset(fx, 0, sizeof(*fx));
}

static HRESULT create_root_signature(ID3D12Device* device, ID3D12RootSignature** signature)
{
    D3D12_DESCRIPTOR_RANGE range = {0};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 4;
    D3D12_ROOT_PARAMETER params[2] = {0};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable.NumDescriptorRanges = 1;
    params[0].DescriptorTable.pDescriptorRanges = &range;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants.Num32BitValues = 6;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC sampler = {0};
    sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxAnisotropy = 1;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC root = {0};
    root.NumParameters = 2;
    root.pParameters = params;
    root.NumStaticSamplers = 1;
    root.pStaticSamplers = &sampler;

    ID3DBlob* serialized = NULL;
    HRESULT hr = D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, NULL);
    if (FAILED(hr)) return hr;
    hr = device->lpVtbl->CreateRootSignature(device, 0, serialized->lpVtbl->GetBufferPointer(serialized),
             serialized->lpVtbl->GetBufferSize(serialized), &IID_ID3D12RootSignature, (void**)signature);
    serialized->lpVtbl->Release(serialized);
    return hr;
}

static HRESULT create_pipeline(ID3D12Device* device, ID3D12RootSignature* root, ID3DBlob* vs,
    const char* shader, size_t length, const char* name, const D3D_SHADER_MACRO* macros,
    DXGI_FORMAT format, ID3D12PipelineState** out)
{
    ID3DBlob* ps = NULL;
    ID3DBlob* errors = NULL;
    HRESULT hr = D3DCompile(shader, length, name, macros, NULL,
                            "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &errors);
    if (errors) {
        if (FAILED(hr)) fprintf(stderr, "[postfx] %s\n", (const char*)errors->lpVtbl->GetBufferPointer(errors));
        errors->lpVtbl->Release(errors);
    }
    if (FAILED(hr)) return hr;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline = {0};
    pipeline.pRootSignature = root;
    pipeline.VS = (D3D12_SHADER_BYTECODE){vs->lpVtbl->GetBufferPointer(vs), vs->lpVtbl->GetBufferSize(vs)};
    pipeline.PS = (D3D12_SHADER_BYTECODE){ps->lpVtbl->GetBufferPointer(ps), ps->lpVtbl->GetBufferSize(ps)};
    pipeline.SampleMask = UINT_MAX;
    pipeline.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pipeline.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pipeline.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pipeline.RasterizerState.DepthClipEnable = TRUE;
    pipeline.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    pipeline.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipeline.NumRenderTargets = 1;
    pipeline.RTVFormats[0] = format;
    pipeline.SampleDesc.Count = 1;
    hr = device->lpVtbl->CreateGraphicsPipelineState(device, &pipeline,
             &IID_ID3D12PipelineState, (void**)out);
    ps->lpVtbl->Release(ps);
    return hr;
}

static HRESULT create_texture(ID3D12Device* device, UINT width, UINT height,
                              DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, ID3D12Resource** texture)
{
    D3D12_HEAP_PROPERTIES properties = {0};
    properties.Type = D3D12_HEAP_TYPE_DEFAULT;
    properties.CreationNodeMask = properties.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC color = {0};
    color.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    color.Width = width;
    color.Height = height;
    color.DepthOrArraySize = 1;
    color.MipLevels = 1;
    color.Format = format;
    color.SampleDesc.Count = 1;
    color.Flags = flags;
    return device->lpVtbl->CreateCommittedResource(device, &properties, D3D12_HEAP_FLAG_NONE,
           &color, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, NULL, &IID_ID3D12Resource, (void**)texture);
}

static void write_view(ID3D12Device* device, ID3D12DescriptorHeap* heap, UINT stride,
                       UINT index, ID3D12Resource* texture, DXGI_FORMAT format)
{
    D3D12_CPU_DESCRIPTOR_HANDLE handle;
    heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap, &handle);
    handle.ptr += (SIZE_T)index * stride;
    D3D12_SHADER_RESOURCE_VIEW_DESC view = {0};
    view.Format = format;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    device->lpVtbl->CreateShaderResourceView(device, texture, &view, handle);
}

HRESULT rsx_d3d12_postfx_init(rsx_d3d12_postfx* fx, ID3D12Device* device,
                            UINT width, UINT height, int aa_quality, int style,
                            UINT output_width, UINT output_height)
{
    static const char* aa_modes[] = {"0", "1", "2"};
    const D3D_SHADER_MACRO macros[] = {{"AA_MODE", aa_modes[aa_quality]},
                                      {"STYLE", style ? "1" : "0"}, {NULL, NULL}};
    fx->width = width;
    fx->height = height;
    fx->output_width = output_width;
    fx->output_height = output_height;
    fx->lighting_width = (width + 3) / 4;
    fx->lighting_height = (height + 3) / 4;
    fx->style_strength = style == 2 ? 1.0f : (style == 1 ? 0.57f : 0.0f);

    ID3DBlob* vs = NULL;
    HRESULT hr = create_root_signature(device, &fx->root);
    if (FAILED(hr)) goto done;
    hr = D3DCompile(vertex_shader, sizeof vertex_shader - 1, "postfx_vs", NULL, NULL,
                    "main", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, NULL);
    if (FAILED(hr)) goto done;
    D3D12_DESCRIPTOR_HEAP_DESC heap = {0};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap.NumDescriptors = 4;
    heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    fx->descriptor_stride = device->lpVtbl->GetDescriptorHandleIncrementSize(device, heap.Type);
    const DXGI_FORMAT color_format = DXGI_FORMAT_R8G8B8A8_UNORM;
    const DXGI_FORMAT source_format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (aa_quality || style) {
        hr = create_pipeline(device, fx->root, vs, pixel_shader, sizeof pixel_shader - 1,
                            "postfx_composite", macros, color_format, &fx->pipeline);
        if (FAILED(hr)) goto done;
        hr = device->lpVtbl->CreateDescriptorHeap(device, &heap, &IID_ID3D12DescriptorHeap, (void**)&fx->heap);
        if (FAILED(hr)) goto done;
        if (!style) {
            hr = create_texture(device, width, height, color_format, D3D12_RESOURCE_FLAG_NONE, &fx->color);
            if (FAILED(hr)) goto done;
        }
    }

    if (style) {
        hr = create_pipeline(device, fx->root, vs, light_source_shader, sizeof light_source_shader - 1,
                            "postfx_light_source", NULL, source_format, &fx->light_source_pipeline);
        if (FAILED(hr)) goto done;
        hr = create_pipeline(device, fx->root, vs, lighting_shader, sizeof lighting_shader - 1,
                             "postfx_lighting", NULL, color_format, &fx->lighting_pipeline);
        if (FAILED(hr)) goto done;
        hr = create_texture(device, fx->lighting_width, fx->lighting_height, color_format,
                            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, &fx->lighting);
        if (FAILED(hr)) goto done;
        hr = create_texture(device, 1, 1, source_format,
                            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, &fx->light_source);
        if (FAILED(hr)) goto done;
        hr = create_texture(device, width, height, color_format,
                            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, &fx->scene);
        if (FAILED(hr)) goto done;
        D3D12_DESCRIPTOR_HEAP_DESC rtv_heap = {0};
        rtv_heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtv_heap.NumDescriptors = 3;
        hr = device->lpVtbl->CreateDescriptorHeap(device, &rtv_heap,
                    &IID_ID3D12DescriptorHeap, (void**)&fx->lighting_rtv);
        if (FAILED(hr)) goto done;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv;
        fx->lighting_rtv->lpVtbl->GetCPUDescriptorHandleForHeapStart(fx->lighting_rtv, &rtv);
        device->lpVtbl->CreateRenderTargetView(device, fx->lighting, NULL, rtv);
        const UINT rtv_stride = device->lpVtbl->GetDescriptorHandleIncrementSize(device, rtv_heap.Type);
        fx->light_source_rtv.ptr = rtv.ptr + rtv_stride;
        fx->scene_rtv.ptr = rtv.ptr + 2u * rtv_stride;
        device->lpVtbl->CreateRenderTargetView(device, fx->light_source, NULL, fx->light_source_rtv);
        device->lpVtbl->CreateRenderTargetView(device, fx->scene, NULL, fx->scene_rtv);
    }

    if (fx->heap) {
        write_view(device, fx->heap, fx->descriptor_stride, 0, fx->color, DXGI_FORMAT_R8G8B8A8_UNORM);
        fx->bound_color = fx->color;
        write_view(device, fx->heap, fx->descriptor_stride, 1, fx->lighting, DXGI_FORMAT_R8G8B8A8_UNORM);
        write_view(device, fx->heap, fx->descriptor_stride, 2, NULL, DXGI_FORMAT_R24_UNORM_X8_TYPELESS);
        write_view(device, fx->heap, fx->descriptor_stride, 3, fx->light_source, source_format);
    }
    if (width != output_width || height != output_height) {
        const int resolve = width > output_width && height > output_height;
        hr = create_pipeline(device, fx->root, vs, resolve ? resolve_shader : upscale_shader,
                             resolve ? sizeof resolve_shader - 1 : sizeof upscale_shader - 1,
                             resolve ? "resolve_ssaa" : "upscale_spatial", NULL, color_format, &fx->upscale_pipeline);
        if (FAILED(hr)) goto done;
        hr = device->lpVtbl->CreateDescriptorHeap(device, &heap, &IID_ID3D12DescriptorHeap, (void**)&fx->upscale_heap);
        if (FAILED(hr)) goto done;
        for (UINT index = 0; index < heap.NumDescriptors; ++index)
            write_view(device, fx->upscale_heap, fx->descriptor_stride, index, NULL, DXGI_FORMAT_R8G8B8A8_UNORM);
    }

done:
    if (vs) vs->lpVtbl->Release(vs);
    if (FAILED(hr)) rsx_d3d12_postfx_release(fx);
    return hr;
}

static D3D12_RESOURCE_BARRIER transition(ID3D12Resource* resource,
    D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER barrier = {0};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = (D3D12_RESOURCE_TRANSITION_BARRIER){
        resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    return barrier;
}

static void draw_fullscreen(ID3D12GraphicsCommandList* cmd, ID3D12PipelineState* pipeline,
                            UINT width, UINT height, D3D12_CPU_DESCRIPTOR_HANDLE target)
{
    const D3D12_VIEWPORT viewport = {0, 0, (float)width, (float)height, 0, 1};
    const D3D12_RECT bounds = {0, 0, (LONG)width, (LONG)height};
    cmd->lpVtbl->SetPipelineState(cmd, pipeline);
    cmd->lpVtbl->OMSetRenderTargets(cmd, 1, &target, FALSE, NULL);
    cmd->lpVtbl->RSSetViewports(cmd, 1, &viewport);
    cmd->lpVtbl->RSSetScissorRects(cmd, 1, &bounds);
    cmd->lpVtbl->IASetPrimitiveTopology(cmd, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->lpVtbl->DrawInstanced(cmd, 3, 1, 0, 0);
}

static void apply_from_source(rsx_d3d12_postfx* fx, ID3D12Device* device,
                              ID3D12GraphicsCommandList* cmd, ID3D12Resource* color,
                              D3D12_CPU_DESCRIPTOR_HANDLE rtv, ID3D12Resource* depth)
{
    if (fx->bound_color != color) {
        write_view(device, fx->heap, fx->descriptor_stride, 0, color, DXGI_FORMAT_R8G8B8A8_UNORM);
        fx->bound_color = color;
    }
    if (fx->bound_depth != depth) {
        /* The renderer has completed submissions using the previous descriptor. */
        write_view(device, fx->heap, fx->descriptor_stride, 2, depth, DXGI_FORMAT_R24_UNORM_X8_TYPELESS);
        fx->bound_depth = depth;
    }

    D3D12_RESOURCE_BARRIER ready[2];
    UINT ready_count = 0;
    if (depth)
        ready[ready_count++] = transition(depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (fx->lighting)
        ready[ready_count++] = transition(fx->lighting, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (ready_count) cmd->lpVtbl->ResourceBarrier(cmd, ready_count, ready);

    const float constants[] = {
        1.0f / (float)fx->width, 1.0f / (float)fx->height,
        1.0f / (float)fx->lighting_width, 1.0f / (float)fx->lighting_height,
        fx->style_strength, depth ? 1.0f : 0.0f
    };
    D3D12_GPU_DESCRIPTOR_HANDLE source;
    ID3D12DescriptorHeap* heaps[] = {fx->heap};
    fx->heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(fx->heap, &source);
    cmd->lpVtbl->SetDescriptorHeaps(cmd, 1, heaps);
    cmd->lpVtbl->SetGraphicsRootSignature(cmd, fx->root);
    cmd->lpVtbl->SetGraphicsRootDescriptorTable(cmd, 0, source);
    cmd->lpVtbl->SetGraphicsRoot32BitConstants(cmd, 1, 6, constants, 0);

    if (fx->lighting) {
        if (depth) {
            D3D12_RESOURCE_BARRIER source_state = transition(fx->light_source,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
            cmd->lpVtbl->ResourceBarrier(cmd, 1, &source_state);
            draw_fullscreen(cmd, fx->light_source_pipeline, 1, 1, fx->light_source_rtv);
            source_state = transition(fx->light_source,
                D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            cmd->lpVtbl->ResourceBarrier(cmd, 1, &source_state);
        }
        D3D12_CPU_DESCRIPTOR_HANDLE lighting_target;
        fx->lighting_rtv->lpVtbl->GetCPUDescriptorHandleForHeapStart(fx->lighting_rtv, &lighting_target);
        draw_fullscreen(cmd, fx->lighting_pipeline, fx->lighting_width, fx->lighting_height, lighting_target);
        D3D12_RESOURCE_BARRIER ready_lighting = transition(fx->lighting,
            D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmd->lpVtbl->ResourceBarrier(cmd, 1, &ready_lighting);
    }

    draw_fullscreen(cmd, fx->pipeline, fx->width, fx->height, rtv);
    if (depth) {
        D3D12_RESOURCE_BARRIER restore = transition(depth, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        cmd->lpVtbl->ResourceBarrier(cmd, 1, &restore);
    }
}

void rsx_d3d12_postfx_apply(rsx_d3d12_postfx* fx, ID3D12Device* device,
                          ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
                          D3D12_CPU_DESCRIPTOR_HANDLE rtv)
{
    D3D12_RESOURCE_BARRIER copy[] = {
        transition(target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE),
        transition(fx->color, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)
    };
    cmd->lpVtbl->OMSetRenderTargets(cmd, 0, NULL, FALSE, NULL);
    cmd->lpVtbl->ResourceBarrier(cmd, 2, copy);
    cmd->lpVtbl->CopyResource(cmd, fx->color, target);
    copy[0] = transition(target, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    copy[1] = transition(fx->color, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    cmd->lpVtbl->ResourceBarrier(cmd, 2, copy);
    apply_from_source(fx, device, cmd, fx->color, rtv, NULL);
}

ID3D12Resource* rsx_d3d12_postfx_scene(rsx_d3d12_postfx* fx, ID3D12Device* device,
                                     ID3D12GraphicsCommandList* cmd, ID3D12Resource* source,
                                     ID3D12Resource* depth)
{
    cmd->lpVtbl->OMSetRenderTargets(cmd, 0, NULL, FALSE, NULL);
    D3D12_RESOURCE_BARRIER scene = transition(fx->scene,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmd->lpVtbl->ResourceBarrier(cmd, 1, &scene);
    apply_from_source(fx, device, cmd, source, fx->scene_rtv, depth);
    cmd->lpVtbl->OMSetRenderTargets(cmd, 0, NULL, FALSE, NULL);
    scene = transition(fx->scene, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    cmd->lpVtbl->ResourceBarrier(cmd, 1, &scene);
    return fx->scene;
}

void rsx_d3d12_postfx_scale_output(rsx_d3d12_postfx* fx, ID3D12Device* device,
                            ID3D12GraphicsCommandList* cmd, ID3D12Resource* source,
                            ID3D12Resource* target, D3D12_CPU_DESCRIPTOR_HANDLE rtv)
{
    if (fx->upscale_source != source) {
        write_view(device, fx->upscale_heap, fx->descriptor_stride, 0, source, DXGI_FORMAT_R8G8B8A8_UNORM);
        fx->upscale_source = source;
    }
    D3D12_RESOURCE_BARRIER draw[] = {
        transition(source, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
        transition(target, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET)
    };
    cmd->lpVtbl->OMSetRenderTargets(cmd, 0, NULL, FALSE, NULL);
    cmd->lpVtbl->ResourceBarrier(cmd, 2, draw);
    const float constants[] = {
        1.0f / (float)fx->width, 1.0f / (float)fx->height,
        1.0f / (float)fx->output_width, 1.0f / (float)fx->output_height, 0, 0
    };
    D3D12_GPU_DESCRIPTOR_HANDLE texture;
    fx->upscale_heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(fx->upscale_heap, &texture);
    ID3D12DescriptorHeap* heaps[] = {fx->upscale_heap};
    cmd->lpVtbl->SetDescriptorHeaps(cmd, 1, heaps);
    cmd->lpVtbl->SetGraphicsRootSignature(cmd, fx->root);
    cmd->lpVtbl->SetGraphicsRootDescriptorTable(cmd, 0, texture);
    cmd->lpVtbl->SetGraphicsRoot32BitConstants(cmd, 1, 6, constants, 0);
    draw_fullscreen(cmd, fx->upscale_pipeline, fx->output_width, fx->output_height, rtv);

    draw[0] = transition(source, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    draw[1] = transition(target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    cmd->lpVtbl->ResourceBarrier(cmd, 2, draw);
}

#endif
