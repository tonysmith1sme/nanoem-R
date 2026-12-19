texture2D Source : RENDERCOLORTARGET <
    int Width = 2;
    int Height = 1;
    string Format = "A32B32G32R32F";
>;
float4 firstValue : TEXTUREVALUE < string TextureName = "Source"; >;
float4 anotherValue : TEXTUREVALUE < string ResourceName = "Source"; >;

float4 MainVS(float4 p : POSITION) : POSITION { return p; }
float4 MainPS() : COLOR0 { return firstValue + anotherValue; }
technique T {
    pass P {
        VertexShader = compile vs_3_0 MainVS();
        PixelShader = compile ps_3_0 MainPS();
    }
}
