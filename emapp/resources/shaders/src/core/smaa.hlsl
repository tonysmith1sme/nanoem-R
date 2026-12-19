/**
 * Copyright (C) 2013 Jorge Jimenez (jorge@iryoku.com)
 * Copyright (C) 2013 Jose I. Echevarria (joseignacioechevarria@gmail.com)
 * Copyright (C) 2013 Belen Masia (bmasia@unizar.es)
 * Copyright (C) 2013 Fernando Navarro (fernandn@microsoft.com)
 * Copyright (C) 2013 Diego Gutierrez (diegog@unizar.es)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 * of the Software, and to permit persons to whom the Software is furnished to
 * do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software. As clarification, there
 * is no requirement that the copyright notice and permission be included in
 * binary distributions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
/*
 * SMAA 1x High adapted from the ray-mmd SMAA extension.
 * The same licenses apply to smaa_area.bin (RG8, first 160x80 subtexture
 * for zero subsample offsets) and smaa_search.bin (R8, 64x16).
 *
 * MIT License
 *
 * Copyright (C) 2016-2017 Rui. All rights reserved.
 *
 * https://github.com/MikuMikuShaders
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included
 * in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * BRIAN PAUL BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
 * AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */

#include "nanoem/io.hlsl"

cbuffer smaa_parameters_t : register(b0) {
    float4 u_metrics; // inverse source size, source size
    float4 u_pass;    // stage, output width and height, unused
};

#define ViewportSize u_metrics.zw
#define ViewportOffset2 u_metrics.xy

GLSLANG_ANNOTATION([[vk::binding(0, VK_DESCRIPTOR_SET_TEXTURE)]])
Texture2D u_source : register(t0);
GLSLANG_ANNOTATION([[vk::binding(0, VK_DESCRIPTOR_SET_SAMPLER)]])
SamplerState u_sourceSampler : register(s0);
GLSLANG_ANNOTATION([[vk::binding(1, VK_DESCRIPTOR_SET_TEXTURE)]])
Texture2D u_aux : register(t1);
GLSLANG_ANNOTATION([[vk::binding(1, VK_DESCRIPTOR_SET_SAMPLER)]])
SamplerState u_auxSampler : register(s1);
GLSLANG_ANNOTATION([[vk::binding(2, VK_DESCRIPTOR_SET_TEXTURE)]])
Texture2D u_search : register(t2);
GLSLANG_ANNOTATION([[vk::binding(2, VK_DESCRIPTOR_SET_SAMPLER)]])
SamplerState u_searchSampler : register(s2);

vs_output_t
nanoemVSMain(vs_input_t input)
{
    vs_output_t output = (vs_output_t) 0;
    output.position = float4(input.position, 1);
    output.texcoord0 = input.texcoord0;
    return output;
}

float4 readSource(float2 uv) { return u_source.SampleLevel(u_sourceSampler, uv, 0); }
float4 readAux(float2 uv) { return u_aux.SampleLevel(u_auxSampler, uv, 0); }
float4 readSearch(float2 uv) { return u_search.SampleLevel(u_searchSampler, uv, 0); }

#define SMAA_THRESHOLD 0.1
#define SMAA_MAX_SEARCH_STEPS 16
#define SMAA_MAX_SEARCH_STEPS_DIAG 8
#define SMAA_CORNER_ROUNDING 25
#define SMAA_AREATEX_MAX_DISTANCE 16
#define SMAA_AREATEX_MAX_DISTANCE_DIAG 20
#define SMAA_AREATEX_PIXEL_SIZE (1.0 / float2(160.0, 80.0))
#define SMAA_SEARCHTEX_SIZE float2(66.0, 33.0)
#define SMAA_SEARCHTEX_PACKED_SIZE float2(64.0, 16.0)
#define SMAA_CORNER_ROUNDING_NORM (float(SMAA_CORNER_ROUNDING) / 100.0)

float SMAASearchLength(float2 e, float offset)
{
    float2 scale = SMAA_SEARCHTEX_SIZE * float2(0.5, -1.0);
    scale += float2(-1.0,  1.0);
    scale *= 1.0 / SMAA_SEARCHTEX_PACKED_SIZE;

    float2 bias = SMAA_SEARCHTEX_SIZE * float2(offset, 1.0);
    bias  += float2( 0.5, -0.5);
    bias *= 1.0 / SMAA_SEARCHTEX_PACKED_SIZE;

    return readSearch(mad(scale, e, bias)).r;
}

float SMAASearchXLeft(float2 texcoord, float end)
{
    float2 e = float2(0.0, 1.0);

    [loop] for (int i = 0; i < SMAA_MAX_SEARCH_STEPS; i++)
    {
        e = readSource(texcoord).rg;
        texcoord -= ViewportOffset2 * float2(2.0, 0.0);
        if (!(texcoord.x > end && e.g > 0.8281 && e.r == 0.0)) break;
    }

    float offset = mad(-(255.0 / 127.0), SMAASearchLength(e, 0.0), 3.25);
    return mad(ViewportOffset2.x, offset, texcoord.x);
}

float SMAASearchXRight(float2 texcoord, float end)
{
    float2 e = float2(0.0, 1.0);

    [loop] for (int i = 0; i < SMAA_MAX_SEARCH_STEPS; i++)
    {
        e = readSource(texcoord).rg;
        texcoord += ViewportOffset2 * float2(2.0, 0.0);
        if (!(texcoord.x < end &&  e.g > 0.8281 && e.r == 0.0)) break;
    }

    float offset = mad(-(255.0 / 127.0), SMAASearchLength(e, 0.5), 3.25);
    return mad(-ViewportOffset2.x, offset, texcoord.x);
}

float SMAASearchYUp(float2 texcoord, float end)
{
    float2 e = float2(1.0, 0.0);

    [loop] for (int i = 0; i < SMAA_MAX_SEARCH_STEPS; i++)
    {
        e = readSource(texcoord).rg;
        texcoord -= ViewportOffset2 * float2(0.0, 2.0);
        if (!(texcoord.y > end && e.r > 0.8281 && e.g == 0.0)) break;
    }

    float offset = mad(-(255.0 / 127.0), SMAASearchLength(e.gr, 0.0), 3.25);
    return mad(ViewportOffset2.y, offset, texcoord.y);
}

float SMAASearchYDown(float2 texcoord, float end)
{
    float2 e = float2(1.0, 0.0);

    [loop] for (int i = 0; i < SMAA_MAX_SEARCH_STEPS; i++)
    {
        e = readSource(texcoord).rg;
        texcoord += ViewportOffset2 * float2(0.0, 2.0);
        if (!(texcoord.y < end && e.r > 0.8281 && e.g == 0.0)) break;
    }

    float offset = mad(-(255.0 / 127.0), SMAASearchLength(e.gr, 0.5), 3.25);
    return mad(-ViewportOffset2.y, offset, texcoord.y);
}

float2 SMAAArea(float2 dist, float e1, float e2)
{
    float2 texcoord = mad(float2(SMAA_AREATEX_MAX_DISTANCE, SMAA_AREATEX_MAX_DISTANCE), round(4.0 * float2(e1, e2)), dist);
    texcoord = mad(SMAA_AREATEX_PIXEL_SIZE, texcoord, 0.5 * SMAA_AREATEX_PIXEL_SIZE);

    return readAux(texcoord).rg;
}

void SMAAMovc(bool2 cond, inout float2 variable, float2 value)
{
    [flatten] if (cond.x) variable.x = value.x;
    [flatten] if (cond.y) variable.y = value.y;
}

#if SMAA_MAX_SEARCH_STEPS_DIAG

float2 SMAAAreaDiag(float2 dist, float2 e)
{
    float2 texcoord = mad(float2(SMAA_AREATEX_MAX_DISTANCE_DIAG, SMAA_AREATEX_MAX_DISTANCE_DIAG), e, dist);
    texcoord = mad(SMAA_AREATEX_PIXEL_SIZE, texcoord, 0.5 * SMAA_AREATEX_PIXEL_SIZE);
    texcoord.x += 0.5;

    return readAux(texcoord).rg;
}

float2 SMAADecodeDiagBilinearAccess(float2 e)
{
    e.r = e.r * abs(5.0 * e.r - 5.0 * 0.75);
    return round(e);
}

float4 SMAADecodeDiagBilinearAccess(float4 e)
{
    e.rb = e.rb * abs(5.0 * e.rb - 5.0 * 0.75);
    return round(e);
}

float2 SMAASearchDiag1(float2 texcoord, float2 dir, out float2 e)
{
    e = 0.0;
    float4 coord = float4(texcoord, -1.0, 1.0);
    float3 t = float3(ViewportOffset2.xy, 1.0);

    [loop] for (int i = 0; i < SMAA_MAX_SEARCH_STEPS_DIAG; i++)
    {
        if (!(coord.z < float(SMAA_MAX_SEARCH_STEPS_DIAG - 1) && coord.w > 0.9)) break;
        coord.xyz = mad(t, float3(dir, 1.0), coord.xyz);
        e = readSource(coord.xy).rg;
        coord.w = dot(e, float2(0.5, 0.5));
    }

    return coord.zw;
}

float2 SMAASearchDiag2(float2 texcoord, float2 dir, out float2 e)
{
    e = 0.0;
    float4 coord = float4(texcoord, -1.0, 1.0);
    coord.x += 0.25 * ViewportOffset2.x;
    float3 t = float3(ViewportOffset2.xy, 1.0);

    [loop] for (int i = 0; i < SMAA_MAX_SEARCH_STEPS_DIAG; i++)
    {
        if (!(coord.z < float(SMAA_MAX_SEARCH_STEPS_DIAG - 1) && coord.w > 0.9)) break;
        coord.xyz = mad(t, float3(dir, 1.0), coord.xyz);
        e = readSource(coord.xy).rg;
        e = SMAADecodeDiagBilinearAccess(e);
        coord.w = dot(e, float2(0.5, 0.5));
    }

    return coord.zw;
}

float2 SMAACalculateDiagWeights(float2 texcoord, float2 e)
{
    float2 weights = float2(0.0, 0.0);

    float4 d;
    float2 end;
    if (e.r > 0.0)
    {
        d.xz = SMAASearchDiag1(texcoord, float2(-1.0,  1.0), end);
        d.x += float(end.y > 0.9);
    }
    else
    {
        d.xz = float2(0.0, 0.0);
    }

    d.yw = SMAASearchDiag1(texcoord, float2(1.0, -1.0), end);

    [branch]
    if (d.x + d.y > 2.0)
    {
        float4 coords = mad(float4(-d.x + 0.25, d.x, d.y, -d.y - 0.25), ViewportOffset2.xyxy, texcoord.xyxy);

        float4 c;
        c.xy = readSource(coords.xy + float2(-ViewportOffset2.x,  0)).rg;
        c.zw = readSource(coords.zw + float2( ViewportOffset2.x,  0)).rg;
        c.yxwz = SMAADecodeDiagBilinearAccess(c.xyzw);

        float2 cc = mad(float2(2.0, 2.0), c.xz, c.yw);
        SMAAMovc(bool2(step(0.9, d.zw)), cc, float2(0.0, 0.0));

        weights += SMAAAreaDiag(d.xy, cc);
    }

    d.xz = SMAASearchDiag2(texcoord, float2(-1.0, -1.0), end);
    if (readSource(texcoord + float2(1, 0) * ViewportOffset2).r > 0.0)
    {
        d.yw = SMAASearchDiag2(texcoord, float2(1.0, 1.0), end);
        d.y += float(end.y > 0.9);
    }
    else
    {
        d.yw = float2(0.0, 0.0);
    }

    [branch]
    if (d.x + d.y > 2.0)
    {
        float4 coords = mad(float4(-d.x, -d.x, d.y, d.y), ViewportOffset2.xyxy, texcoord.xyxy);
        float4 c;
        c.x  = readSource(coords.xy + float2(-1,  0) * ViewportOffset2).g;
        c.y  = readSource(coords.xy + float2( 0, -1) * ViewportOffset2).r;
        c.zw = readSource(coords.zw + float2( 1,  0) * ViewportOffset2).gr;

        float2 cc = mad(float2(2.0, 2.0), c.xz, c.yw);
        SMAAMovc(bool2(step(0.9, d.zw)), cc, float2(0.0, 0.0));

        weights += SMAAAreaDiag(d.xy, cc).gr;
    }

    return weights;
}
#endif

void SMAADetectHorizontalCornerPattern(inout float2 weights, float4 texcoord, float2 d)
{
#if SMAA_CORNER_ROUNDING
    float2 leftRight = step(d.xy, d.yx);
    float2 rounding = (1.0 - SMAA_CORNER_ROUNDING_NORM) * leftRight;

    rounding /= leftRight.x + leftRight.y;

    float2 factor = float2(1.0, 1.0);
    factor.x -= rounding.x * readSource(texcoord.xy + float2(0,  1) * ViewportOffset2).r;
    factor.x -= rounding.y * readSource(texcoord.zw + float2(1,  1) * ViewportOffset2).r;
    factor.y -= rounding.x * readSource(texcoord.xy + float2(0, -2) * ViewportOffset2).r;
    factor.y -= rounding.y * readSource(texcoord.zw + float2(1, -2) * ViewportOffset2).r;

    weights *= saturate(factor);
#endif
}

void SMAADetectVerticalCornerPattern(inout float2 weights, float4 texcoord, float2 d)
{
#if SMAA_CORNER_ROUNDING
    float2 leftRight = step(d.xy, d.yx);
    float2 rounding = (1.0 - SMAA_CORNER_ROUNDING_NORM) * leftRight;

    rounding /= leftRight.x + leftRight.y;

    float2 factor = float2(1.0, 1.0);
    factor.x -= rounding.x * readSource(texcoord.xy + float2( 1, 0) * ViewportOffset2).g;
    factor.x -= rounding.y * readSource(texcoord.zw + float2( 1, 1) * ViewportOffset2).g;
    factor.y -= rounding.x * readSource(texcoord.xy + float2(-2, 0) * ViewportOffset2).g;
    factor.y -= rounding.y * readSource(texcoord.zw + float2(-2, 1) * ViewportOffset2).g;

    weights *= saturate(factor);
#endif
}


float luma(float2 uv)
{
    return dot(readSource(uv).rgb, float3(0.2126, 0.7152, 0.0722));
}

float4 detectEdges(float2 uv)
{
    float2 dx = float2(u_metrics.x, 0.0);
    float2 dy = float2(0.0, u_metrics.y);
    float center = luma(uv);
    float2 previous = float2(luma(uv - dx), luma(uv - dy));
    float2 delta = abs(center - previous);
    float2 edges = step(SMAA_THRESHOLD, delta);
    if (!any(edges))
        return 0.0;
    float2 peak = max(delta, abs(center - float2(luma(uv + dx), luma(uv + dy))));
    peak = max(peak, abs(previous - float2(luma(uv - 2.0 * dx), luma(uv - 2.0 * dy))));
    return float4(edges * step(0.5 * max(peak.x, peak.y), delta), 0.0, 0.0);
}

float4 calculateWeights(float2 uv)
{
    float4 coord0 = float4(uv, uv * ViewportSize);
    float4 coord1 = uv.xyxy + u_metrics.xyxy * float4(-0.25, -0.125, 1.25, -0.125);
    float4 coord2 = uv.xyxy + u_metrics.xyxy * float4(-0.125, -0.25, -0.125, 1.25);
    float4 coord3 = float4(coord1.xz, coord2.yw) + u_metrics.xxyy * float4(-2, 2, -2, 2) * SMAA_MAX_SEARCH_STEPS;
    float4 weights = 0;
    float4 offset[3] = { coord1, coord2, coord3 };
    float2 edge = readSource(coord0.xy).rg;

    if (!any(edge)) return 0.0;

    [branch]
    if (edge.g > 0.0)
    {
#if SMAA_MAX_SEARCH_STEPS_DIAG
        weights.rg = SMAACalculateDiagWeights(coord0.xy, edge);

        [branch]
        if ((weights.r + weights.g) == 0.0)
        {
#endif

        float3 coords;
        coords.x = SMAASearchXLeft(offset[0].xy, offset[2].x);
        coords.y = offset[1].y;
        coords.z = SMAASearchXRight(offset[0].zw, offset[2].y);

        float2 d = coords.xz;
        d = abs(round(mad(ViewportSize.xx, d, -coord0.zz)));

        float e1 = readSource(coords.xy).r;
        float e2 = readSource(coords.zy + float2(ViewportOffset2.x, 0)).r;

        weights.rg = SMAAArea(sqrt(d), e1, e2);

        coords.y = coord0.y;
        SMAADetectHorizontalCornerPattern(weights.rg, coords.xyzy, d);

#if SMAA_MAX_SEARCH_STEPS_DIAG
        }
        else
        {
            edge.r = 0.0;
        }
#endif
    }

    [branch]
    if (edge.r > 0.0)
    {
        float3 coords;
        coords.y = SMAASearchYUp(offset[1].xy, offset[2].z);
        coords.x = offset[0].x;
        coords.z = SMAASearchYDown(offset[1].zw, offset[2].w);

        float2 d = coords.yz;
        d = abs(round(mad(ViewportSize.yy, d, -coord0.ww)));

        float e1 = readSource(coords.xy).g;
        float e2 = readSource(coords.xz + float2(0, ViewportOffset2.y)).g;

        weights.ba = SMAAArea(sqrt(d), e1, e2);

        coords.x = coord0.x;
        SMAADetectVerticalCornerPattern(weights.ba, coords.xyxz, d);
    }

    return weights;
}


float4 blendNeighbors(float2 uv)
{
    // The weight texture is bound in place of the area table in this pass.
    float4 a = float4(readAux(uv + float2(u_metrics.x, 0)).a,
        readAux(uv + float2(0, u_metrics.y)).g, readAux(uv).zx);
    bool horizontal = max(a.x, a.z) > max(a.y, a.w);
    float2 direction = horizontal ? float2(u_metrics.x, 0) : float2(0, u_metrics.y);
    float2 weights = horizontal ? a.xz : a.yw;
    float total = weights.x + weights.y;
    // A flat pixel has zero offsets. Both taps then address the center.
    float4 color = lerp(readSource(uv - direction * weights.y), readSource(uv + direction * weights.x),
        weights.x / max(total, 1e-5));

    // Recover fine texture contrast without sharpening silhouettes or undoing SMAA coverage.
    float2 dx = float2(u_metrics.x, 0.0);
    float2 dy = float2(0.0, u_metrics.y);
    float4 neighbors = float4(luma(uv - dx), luma(uv + dx), luma(uv - dy), luma(uv + dy));
    float center = dot(color.rgb, float3(0.2126, 0.7152, 0.0722));
    float2 lo = min(neighbors.xy, neighbors.zw);
    float2 hi = max(neighbors.xy, neighbors.zw);
    float contrast = max(center, max(hi.x, hi.y)) - min(center, min(lo.x, lo.y));
    float gain = 0.55 * (1.0 - smoothstep(0.12, 0.45, contrast)) * saturate(1.0 - total);
    float detail = clamp((center - dot(neighbors, float4(0.25, 0.25, 0.25, 0.25))) * gain, -0.035, 0.035);
    color.rgb += (saturate(color.rgb + detail) - saturate(color.rgb)) * saturate(color.a);
    return color;
}

// A 1.5x output footprint overlaps at most three source texels per axis.
// Combine the first two using linear filtering and blend the optional third.
// Derive the actual ratio per axis to include the last row/column on odd sizes.
float4 downsample(float2 uv)
{
    float2 outputSize = u_pass.yz;
    float2 ratio = u_metrics.zw / outputSize;
    float2 start = floor(uv * outputSize) * ratio;
    float2 first = 1.0 - frac(start);
    float2 third = max(ratio - first - 1.0, 0.0);
    float2 origin = floor(start) + 0.5;
    float2 a = (origin + 1.0 - first / (ratio - third)) * u_metrics.xy;
    float2 b = (origin + 2.0) * u_metrics.xy;
    float2 t = third / ratio;
    float4 color = readSource(a);
    [branch] if (any(t > 0.0)) {
        color = lerp(lerp(color, readSource(float2(b.x, a.y)), t.x),
            lerp(readSource(float2(a.x, b.y)), readSource(b), t.x), t.y);
    }
    return color;
}

float4
nanoemPSMain(ps_input_t input) : SV_TARGET0
{
    float2 uv = input.texcoord0;
    [branch] if (u_pass.x == 0.0)
        return detectEdges(uv);
    [branch] if (u_pass.x == 1.0)
        return calculateWeights(uv);
    [branch] if (u_pass.x == 2.0)
        return blendNeighbors(uv);
    return downsample(uv);
}
