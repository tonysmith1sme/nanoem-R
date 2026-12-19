texture2D diffuseTexture : MATERIALTEXTURE;
sampler diffuseSampler = sampler_state {
    Texture = <diffuseTexture>;
    MinFilter = LINEAR;
    MagFilter = LINEAR;
};

float4 MainVS(float4 position : POSITION) : POSITION
{
    return position;
}

float4 MainPS() : COLOR
{
    return tex2D(diffuseSampler, float2(0.5, 0.5));
}

technique T < string MMDPass = "object"; > {
    pass P {
        VertexShader = compile vs_3_0 MainVS();
        PixelShader = compile ps_3_0 MainPS();
    }
}
