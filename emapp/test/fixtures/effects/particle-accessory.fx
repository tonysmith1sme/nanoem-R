float4 VS(float4 position : POSITION) : POSITION
{
    return position;
}

float4 PS() : COLOR
{
    return float4(1, 1, 1, 0.5);
}

technique Particles < string MMDPass = "object"; string Subset = "0,1,3"; >
{
    pass Draw
    {
        ZWriteEnable = false;
        SrcBlend = SrcAlpha;
        DestBlend = One;
        VertexShader = compile vs_3_0 VS();
        PixelShader = compile ps_3_0 PS();
    }
}

technique Solid < string MMDPass = "object"; string Subset = "2"; >
{
    pass Draw
    {
        VertexShader = compile vs_3_0 VS();
        PixelShader = compile ps_3_0 PS();
    }
}

technique OpaqueWithShadow < string MMDPass = "object_ss"; string Subset = "3"; >
{
    pass Draw
    {
        ZWriteEnable = false;
        SrcBlend = One;
        DestBlend = Zero;
        VertexShader = compile vs_3_0 VS();
        PixelShader = compile ps_3_0 PS();
    }
}

technique CustomShadow < string MMDPass = "shadow"; string Subset = "1"; >
{
    pass Draw
    {
        VertexShader = compile vs_3_0 VS();
        PixelShader = compile ps_3_0 PS();
    }
}

technique NoShadowMap < string MMDPass = "zplot"; > {}
