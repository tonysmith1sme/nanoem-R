texture2D Source : RENDERCOLORTARGET <
    int Width = 2;
    int Height = 2;
    string Format = "A32B32G32R32F";
>;
float4 firstValue[1][4] : TEXTUREVALUE < string TextureName = "Source"; >;
float4 anotherValue[2][2] : TEXTUREVALUE < string ResourceName = "Source"; >;
float4 singleValue : TEXTUREVALUE < string TextureName = "Source"; >;

float4 MainVS(float4 p : POSITION) : POSITION { return p; }
float4 MainPS() : COLOR0 { return firstValue[0][3] + anotherValue[1][1] + singleValue; }
technique T <
    string Script = "Pass=P;RenderColorTarget0=Source;Clear=Color;Pass=P;RenderColorTarget0=;Pass=P;";
> {
    pass P {
        VertexShader = compile vs_3_0 MainVS();
        PixelShader = compile ps_3_0 MainPS();
    }
}
