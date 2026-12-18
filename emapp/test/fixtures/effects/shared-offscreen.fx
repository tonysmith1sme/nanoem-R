shared texture s_normalMapRenderTarget : OFFSCREENRENDERTARGET <
    string DefaultEffect = "self = hide; * = main.fx;";
    float4 ClearColor = { 0, 0, 0, 1 };
>;
sampler2D s_map = sampler_state { Texture = <s_normalMapRenderTarget>; };

float4 vs_main(float4 position : POSITION) : POSITION { return position; }
float4 ps_main() : COLOR { return tex2D(s_map, float2(0.5, 0.5)); }

technique Main {
    pass P {
        VertexShader = compile vs_3_0 vs_main();
        PixelShader = compile ps_3_0 ps_main();
    }
}
