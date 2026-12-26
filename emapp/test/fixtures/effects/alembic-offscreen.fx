texture MaterialMap : OFFSCREENRENDERTARGET <
    string DefaultEffect = "self = hide; model_alembic.pmx = hide; *.pmd = hide; *.PMX = main.fx; * = hide;";
>;
texture DepthMap : OFFSCREENRENDERTARGET <
    string DefaultEffect = "*.pm* = main.fx; * = hide;";
>;
texture ShadowMap : OFFSCREENRENDERTARGET <
    string DefaultEffect = "*.pm? = main.fx; * = hide;";
>;
texture LegacyMap : OFFSCREENRENDERTARGET <
    string DefaultEffect = "*.pmd = main.fx; * = hide;";
>;
texture ExcludedMap : OFFSCREENRENDERTARGET <
    string DefaultEffect = "*.pmx = main.fx; *.abc = hide; * = none;";
>;
texture Lights : OFFSCREENRENDERTARGET <
    string DefaultEffect = "*alembic*.pmx = main.fx; * = hide;";
>;
sampler2D materialSampler = sampler_state { Texture = <MaterialMap>; };
sampler2D depthSampler = sampler_state { Texture = <DepthMap>; };
sampler2D shadowSampler = sampler_state { Texture = <ShadowMap>; };
sampler2D legacySampler = sampler_state { Texture = <LegacyMap>; };
sampler2D excludedSampler = sampler_state { Texture = <ExcludedMap>; };
sampler2D lightSampler = sampler_state { Texture = <Lights>; };
float4 vs(float4 p : POSITION) : POSITION { return p; }
float4 ps(float2 uv : VPOS) : COLOR {
    return tex2D(materialSampler, uv) + tex2D(depthSampler, uv) + tex2D(shadowSampler, uv)
        + tex2D(legacySampler, uv) + tex2D(excludedSampler, uv) + tex2D(lightSampler, uv);
}
technique Main {
    pass Draw {
        VertexShader = compile vs_3_0 vs();
        PixelShader = compile ps_3_0 ps();
    }
}
