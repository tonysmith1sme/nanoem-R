float4 VS(float4 position : POSITION) : POSITION { return position; }
float4 PS() : COLOR0 { return 1; }

technique PostEffect < string Script = "Pass=Composite;"; > {
    pass Composite < string Script = "Draw=Buffer;"; > {
        VertexShader = compile vs_3_0 VS();
        PixelShader = compile ps_3_0 PS();
    }
    pass Placeholder < string Script = "Draw=Geometry;"; > {}
    pass WithState { AlphaBlendEnable = false; }
}

technique Explicit < string Script = "Pass=Required;"; > {
    pass Required {}
}

technique Implicit {
    pass Automatic {}
}
