float Script : STANDARDSGLOBAL <
    string ScriptOutput = "color";
    string ScriptClass = "scene";
    string ScriptOrder = "postprocess";
> = 0.8;

texture2D Scene : RENDERCOLORTARGET < string Format = "A8R8G8B8"; >;
texture2D HalfSize : RENDERCOLORTARGET < float2 ViewportRatio = { 0.5, 0.5 }; >;
texture2D FullPrecision : RENDERCOLORTARGET < string Format = "A16B16G16R16F"; >;
texture2D SingleSample : RENDERCOLORTARGET < bool AntiAlias = false; >;
sampler2D SceneSampler = sampler_state { Texture = <Scene>; };
float4 vs(float4 p : POSITION) : POSITION { return p; }
float4 ps(float2 uv : VPOS) : COLOR { return tex2D(SceneSampler, uv); }

technique T <
    string Script = "RenderColorTarget0=Scene;ScriptExternal=Color;RenderColorTarget0=;Pass=Draw;";
> {
    pass Draw < string Script = "Draw=Buffer;"; > {
        VertexShader = compile vs_3_0 vs();
        PixelShader = compile ps_3_0 ps();
    }
}
