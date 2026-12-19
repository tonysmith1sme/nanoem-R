texture Mask : OFFSCREENRENDERTARGET <
    string Format = "A8";
    float4 ClearColor = { 1, 1, 1, 0 };
>;
texture Luminance : OFFSCREENRENDERTARGET < string Format = "L8"; >;
texture Combined : OFFSCREENRENDERTARGET < string Format = "D3DFMT_A8L8"; >;
sampler2D maskSampler = sampler_state { Texture = <Mask>; };
sampler2D luminanceSampler = sampler_state { Texture = <Luminance>; };
sampler2D combinedSampler = sampler_state { Texture = <Combined>; };
float4 vs(float4 p : POSITION) : POSITION { return p; }
float4 ps(float2 uv : VPOS) : COLOR {
    return tex2D(maskSampler, uv).a * tex2D(luminanceSampler, uv).r * tex2D(combinedSampler, uv).a;
}
technique Main {
    pass Draw {
        VertexShader = compile vs_3_0 vs();
        PixelShader = compile ps_3_0 ps();
    }
}
