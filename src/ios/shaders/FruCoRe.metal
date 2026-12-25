// FruCoRe's shaders written again in Metal Shading Language, for the iOS port of Unreal Tournament 469e.
//
// OldUnreal's macOS build ships only default.metallib, compiled for macOS (target air64-apple-macosx10.13.0, 12 functions, no
// source), which Metal on iOS does not load (docs/re/M04-frucore.md, F8). This file is the same 12 functions, read from
// that library's AIR (LLVM IR, build/ut/re/air/*.ll): the same function names, argument slots ([[buffer(n)]], [[texture(n)]]),
// function constants (names and indices: FruCoRe sets them with setConstantValue:type:atIndex:), structure layouts (the IR's
// air.struct_type_info), vertex outputs and fixed samplers, and the same arithmetic in the same order. Nothing was added: FruCoRe
// draws no bump maps, and neither does this file.
//
// The iOS shim (src/ios/shim) hands FruCoRe a library compiled from this source at run time
// (newLibraryWithSource:options:error:). tools/shader_check.py compiles this file as C++ against a small emulation of
// MSL and compares every function with the original IR compiled for x86-64 (I03-shaders.md).
//
// The fixed samplers are 64-bit constants in the IR (__air_sampler_state). Decoded (low bits: s, t, r address 3 bits each from
// bit 0, then mag and min filter 2 bits each from bit 9; MSL's order clamp_to_zero 0, clamp_to_edge 1, repeat 2; nearest 0,
// linear 1): 0x807bff0000080a92 = repeat, linear; 0x807bff0000080a49 = clamp_to_edge, linear; 0x807bff0000080049 =
// clamp_to_edge, nearest (MSL's default sampler). The high bits are equal in all five, so they hold defaults.
#include <metal_stdlib>
using namespace metal;

// ---------------------------------------------------------------- function constants (FruCoRe's ShaderOptions bits)
constant bool HasDetailTexture [[function_constant(1)]];
constant bool HasMacroTexture  [[function_constant(2)]];
constant bool HasLightMap      [[function_constant(4)]];
constant bool HasFogMap        [[function_constant(8)]];
constant bool ShouldRenderFog  [[function_constant(16)]];
constant bool IsModulated      [[function_constant(32)]];
constant bool IsMasked         [[function_constant(64)]];
constant bool IsAlphaBlended   [[function_constant(128)]];
constant bool NoSmooth         [[function_constant(4096)]];

// ---------------------------------------------------------------- buffers (layouts from air.struct_type_info)
struct GlobalUniforms                 // 128 bytes
{
	float4x4 ProjectionMatrix;        // 0
	float ViewportWidth;              // 64
	float ViewportHeight;             // 68
	float ViewportOriginX;            // 72
	float ViewportOriginY;            // 76
	float zNear;                      // 80
	float zFar;                       // 84
	float LODBias;                    // 88
	float Brightness;                 // 92
	float Gamma;                      // 96
	float LightMapFactor;             // 100
	float LightColorIntensity;        // 104
	bool HitTesting;                  // 108
	uint RendMap;                     // 112
	uint DetailMax;                   // 116
};

struct ComplexVertex { float4 Point; };                           // 16
struct ComplexInstanceData                                          // 160
{
	float4 SurfaceXAxis, SurfaceYAxis, DiffuseUV, LightMapUV, FogMapUV, DetailUV, MacroUV, DiffuseInfo, MacroInfo, DrawColor;
};
struct GouraudVertex { float4 Point, Normal, UV, LightColor, FogColor; };   // 80
struct GouraudInstanceData { float4 DiffuseInfo, DetailMacroInfo, HitColor; };   // 48
struct TileVertex { float4 Point, UV; };                           // 32
struct TileInstanceData { float4 DrawColor, HitColor; float UMult, VMult, UPan, VPan; };   // 48
struct SimpleTriangleVertex { float4 Point; };                    // 16
struct SimpleTriangleInstanceData { float4 DrawColor; };          // 16

// ---------------------------------------------------------------- vertex outputs
struct ComplexVertexOutput
{
	float4 Position [[position]];
	float4 DrawColor;
	float2 DiffuseUV, DiffuseInfo, LightMapUV, FogMapUV, DetailUV, MacroUV;
};
struct GouraudVertexOutput
{
	float4 Position [[position]];
	float4 DrawColor, LightColor, FogColor;
	float2 DiffuseUV, DiffuseInfo, DetailUV, MacroUV;
};
struct TileVertexOutput { float4 Position [[position]]; float4 DrawColor; float2 UV; };
struct SimpleTriangleVertexOutput { float4 Position [[position]]; float4 DrawColor; };
struct PostprocessVertexOutput { float4 Position [[position]]; float2 UV; };

// ---------------------------------------------------------------- samplers and helpers
constexpr sampler TextureSampler(address::repeat, filter::linear);           // 0x807bff0000080a92
constexpr sampler TileNoSmoothSampler(address::clamp_to_edge, filter::nearest);   // 0x807bff0000080049
constexpr sampler GammaSampler(address::clamp_to_edge, filter::linear);      // 0x807bff0000080a49
constexpr sampler ComposeSampler(address::clamp_to_edge, filter::nearest);   // 0x807bff0000080049

constant float2 FullscreenQuad[6] = { float2(-1.0, -1.0), float2(-1.0, 1.0), float2(1.0, 1.0),
                                      float2(-1.0, -1.0), float2(1.0, 1.0), float2(1.0, -1.0) };

// Masked: alpha below 0.5 is cut, the rest is premultiplied. Alpha blended: alpha below 0.01 is cut.
static float4 MaskOrCut(float4 Color)
{
	if (IsMasked)
	{
		if (Color.a < 0.5)
			discard_fragment();
		else
			Color.rgb *= Color.a;
	}
	else if (IsAlphaBlended && Color.a < 0.01)
		discard_fragment();
	return Color;
}

// RGB <-> HSV (the branch-free pair by Sam Hocevar; the IR has its selects term for term)
static float3 rgb2hsv(float3 c)
{
	float4 K = float4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
	float4 p = c.g < c.b ? float4(c.bg, K.wz) : float4(c.gb, K.xy);
	float4 q = c.r < p.x ? float4(p.xyw, c.r) : float4(c.r, p.yzx);
	float d = q.x - min(q.w, q.y);
	float e = 1.0e-10;
	return float3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}
static float3 hsv2rgb(float3 c)
{
	float4 K = float4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
	float3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
	return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}
// A detail or macro texel's effect: its red, less 0.1, is added to the value of its own HSV colour.
static float3 DetailShift(float4 Texel)
{
	float3 hsv = rgb2hsv(Texel.rgb);
	hsv.z += Texel.r - 0.1;
	return hsv2rgb(hsv);
}
// Up to DetailMax layers, each 4.223 times finer, faded out with the distance (Position.z / 512 against 0.65).
static float4 ApplyDetail(float4 Color, float4 Position, float2 DetailUV, texture2d<float> DetailTexture, float LODBias, uint DetailMax)
{
	float NearZ = Position.z / 512.0;
	float DetailScale = 1.0;
	for (uint i = 0; i < DetailMax; ++i)
	{
		if (i > 0)
		{
			NearZ *= 4.223;
			DetailScale *= 4.223;
		}
		float bNear = clamp(0.65 - NearZ, 0.0, 1.0);
		if (bNear > 0.0)
		{
			float4 DetailTexColor = DetailTexture.sample(TextureSampler, DetailUV * DetailScale, bias(LODBias));
			float4 Shift = mix(float4(1.0), float4(DetailShift(DetailTexColor), 0.0), bNear);
			Color.rgb = (Shift * Color).rgb;
		}
	}
	return Color;
}

// ---------------------------------------------------------------- DrawComplexSurface (BSP surfaces)
vertex ComplexVertexOutput DrawComplexVertex(uint VertexID [[vertex_id]], uint InstanceID [[instance_id]],
	const device GlobalUniforms& Uniforms [[buffer(0)]],
	const device ComplexInstanceData* Data [[buffer(5)]],
	const device ComplexVertex* Vertices [[buffer(6)]])
{
	ComplexVertexOutput Out;
	float4 Point = Vertices[VertexID].Point;
	const device ComplexInstanceData& D = Data[InstanceID];
	float2 TexCoord = float2(dot(D.SurfaceXAxis.xyz, Point.xyz) - D.SurfaceXAxis.w, dot(D.SurfaceYAxis.xyz, Point.xyz) - D.SurfaceYAxis.w);
	Out.LightMapUV = HasLightMap ? (TexCoord - D.LightMapUV.zw) * D.LightMapUV.xy : float2(0.0);
	Out.FogMapUV = HasFogMap ? (TexCoord - D.FogMapUV.zw) * D.FogMapUV.xy : float2(0.0);
	Out.DetailUV = HasDetailTexture ? (TexCoord - D.DetailUV.zw) * D.DetailUV.xy : float2(0.0);
	Out.MacroUV = HasMacroTexture ? (TexCoord - D.MacroUV.zw) * D.MacroUV.xy : float2(0.0);
	Out.DiffuseUV = (TexCoord - D.DiffuseUV.zw) * D.DiffuseUV.xy;
	Out.Position = Uniforms.ProjectionMatrix * float4(Point.xyz, 1.0);
	Out.DiffuseInfo = D.DiffuseInfo.xz;
	Out.DrawColor = D.DrawColor;
	return Out;
}

fragment float4 DrawComplexFragment(ComplexVertexOutput In [[stage_in]],
	texture2d<float> DiffuseTexture [[texture(0)]],
	texture2d<float> LightMap [[texture(1), function_constant(HasLightMap)]],
	texture2d<float> FogMap [[texture(2), function_constant(HasFogMap)]],
	texture2d<float> DetailTexture [[texture(3), function_constant(HasDetailTexture)]],
	texture2d<float> MacroTexture [[texture(4), function_constant(HasMacroTexture)]],
	const device GlobalUniforms& Uniforms [[buffer(0)]])
{
	float4 Color = MaskOrCut(DiffuseTexture.sample(TextureSampler, In.DiffuseUV, bias(Uniforms.LODBias)));

	float4 LightColor = float4(1.0);
	if (HasLightMap)
		LightColor = float4(LightMap.sample(TextureSampler, In.LightMapUV, bias(Uniforms.LODBias)).bgr * Uniforms.LightMapFactor, 1.0);

	if (HasDetailTexture && Uniforms.DetailMax != 0)
		Color = ApplyDetail(Color, In.Position, In.DetailUV, DetailTexture, Uniforms.LODBias, Uniforms.DetailMax);

	if (HasMacroTexture)
	{
		float4 MacroColor = MaskOrCut(MacroTexture.sample(TextureSampler, In.MacroUV, bias(Uniforms.LODBias)));
		Color = float4(DetailShift(MacroColor), 1.0) * Color;
	}

	float4 FogColor = float4(0.0);
	if (HasFogMap)
	{
		FogColor = FogMap.sample(TextureSampler, In.FogMapUV, bias(Uniforms.LODBias));
		FogColor.rgb *= 2.0;
	}

	float4 TotalColor = float4(Uniforms.Brightness * Color.rgb, Color.a);
	if (!IsModulated)
		TotalColor *= float4(Uniforms.Brightness * LightColor.rgb, LightColor.a);
	return TotalColor + float4(Uniforms.Brightness * FogColor.rgb, FogColor.a);
}

// ---------------------------------------------------------------- DrawGouraudPolygon (meshes)
vertex GouraudVertexOutput DrawGouraudVertex(uint VertexID [[vertex_id]], uint InstanceID [[instance_id]],
	const device GlobalUniforms& Uniforms [[buffer(0)]],
	const device GouraudInstanceData* Data [[buffer(3)]],
	const device GouraudVertex* Vertices [[buffer(4)]])
{
	GouraudVertexOutput Out;
	const device GouraudVertex& V = Vertices[VertexID];
	const device GouraudInstanceData& D = Data[InstanceID];
	Out.Position = Uniforms.ProjectionMatrix * V.Point;
	Out.DrawColor = float4(0.0);                        // (the original leaves it unwritten; the fragment function does not read it)
	Out.LightColor = Uniforms.LightColorIntensity * V.LightColor;
	Out.FogColor = V.FogColor;
	Out.DiffuseUV = (D.DiffuseInfo * V.UV).xy;
	Out.DiffuseInfo = D.DiffuseInfo.zw;
	Out.DetailUV = (D.DetailMacroInfo * V.UV).xy;
	Out.MacroUV = D.DetailMacroInfo.zw * V.UV.xy;
	return Out;
}

fragment float4 DrawGouraudFragment(GouraudVertexOutput In [[stage_in]],
	texture2d<float> DiffuseTexture [[texture(0)]],
	texture2d<float> DetailTexture [[texture(3), function_constant(HasDetailTexture)]],
	texture2d<float> MacroTexture [[texture(4), function_constant(HasMacroTexture)]],
	const device GlobalUniforms& Uniforms [[buffer(0)]])
{
	float4 Color = DiffuseTexture.sample(TextureSampler, In.DiffuseUV, bias(Uniforms.LODBias));
	if (IsMasked)
	{
		if (Color.a < 0.5)
			discard_fragment();
		else
			Color.rgb *= Color.a;
	}
	else if (IsAlphaBlended)
	{
		Color.a *= In.LightColor.a;
		if (Color.a < 0.01)
			discard_fragment();
	}

	bool Unlit;                                          // modulated (or fog over modulated): no brightness at the end
	if (ShouldRenderFog)
	{
		if (IsModulated)
		{
			Color.rgb = 0.5 - (1.0 - In.FogColor.a) * (1.0 - In.FogColor.rgb) * (0.5 - Color.rgb);
			Unlit = true;
		}
		else
		{
			Color *= In.LightColor;
			Color.rgb = Color.rgb * (1.0 - In.FogColor.a) + In.FogColor.rgb;
			Unlit = false;
		}
	}
	else
	{
		if (!IsModulated)
			Color *= float4(In.LightColor.rgb, 1.0);
		Unlit = IsModulated;
	}

	if (HasDetailTexture && Uniforms.DetailMax != 0)
		Color = ApplyDetail(Color, In.Position, In.DetailUV, DetailTexture, Uniforms.LODBias, Uniforms.DetailMax);

	if (HasMacroTexture)
	{
		float4 MacroColor = MacroTexture.sample(TextureSampler, In.MacroUV, bias(Uniforms.LODBias));
		Color = float4(DetailShift(MacroColor), 1.0) * Color;
	}

	if (!Unlit)
		Color.rgb *= Uniforms.Brightness;
	return Color;
}

// ---------------------------------------------------------------- DrawTile (HUD, menus, sprites)
vertex TileVertexOutput DrawTileVertex(uint VertexID [[vertex_id]], uint InstanceID [[instance_id]],
	const device GlobalUniforms& Uniforms [[buffer(0)]],
	const device TileInstanceData* Data [[buffer(1)]],
	const device TileVertex* Vertices [[buffer(2)]])
{
	TileVertexOutput Out;
	float4 Point = Vertices[VertexID].Point;
	float4 Projected = Uniforms.ProjectionMatrix * Point;
	Out.Position = float4(Point.x * 2.0 / Uniforms.ViewportWidth - 1.0, 1.0 - Point.y * 2.0 / Uniforms.ViewportHeight,
	                      Projected.z / Projected.w, 1.0);
	float4 UV = Vertices[VertexID].UV;
	Out.UV = float2(UV.x * Data[InstanceID].UMult, Data[InstanceID].VMult * UV.y);
	Out.DrawColor = Data[InstanceID].DrawColor;
	return Out;
}

fragment float4 DrawTileFragment(TileVertexOutput In [[stage_in]],
	texture2d<float> tex [[texture(0)]],
	const device GlobalUniforms& Uniforms [[buffer(0)]])
{
	float4 Color = NoSmooth ? tex.sample(TileNoSmoothSampler, In.UV, bias(Uniforms.LODBias))
	                        : tex.sample(TextureSampler, In.UV, bias(Uniforms.LODBias));
	Color = MaskOrCut(Color) * In.DrawColor;
	if (!IsModulated)
		Color.rgb = Uniforms.Brightness * Color.rgb;
	return Color;
}

// ---------------------------------------------------------------- DrawSimpleTriangle (lines, points, flat polygons)
vertex SimpleTriangleVertexOutput DrawSimpleTriangleVertex(uint VertexID [[vertex_id]], uint InstanceID [[instance_id]],
	const device GlobalUniforms& Uniforms [[buffer(0)]],
	const device SimpleTriangleInstanceData* Data [[buffer(7)]],
	const device SimpleTriangleVertex* Vertices [[buffer(8)]])
{
	SimpleTriangleVertexOutput Out;
	float4 Point = Vertices[VertexID].Point;
	float4 Projected = Uniforms.ProjectionMatrix * float4(Point.xyz, 1.0);
	Out.Position = float4(Point.x * 2.0 / Uniforms.ViewportWidth - 1.0, 1.0 - Point.y * 2.0 / Uniforms.ViewportHeight,
	                      Projected.z / Projected.w, 1.0);
	Out.DrawColor = Data[InstanceID].DrawColor;
	return Out;
}

fragment float4 DrawSimpleTriangleFragment(SimpleTriangleVertexOutput In [[stage_in]],
	const device GlobalUniforms& Uniforms [[buffer(0)]])
{
	return float4(Uniforms.Brightness * In.DrawColor.rgb, In.DrawColor.a);
}

// ---------------------------------------------------------------- post-processing (full-screen quad: gamma, MSAA resolve copy)
vertex PostprocessVertexOutput GammaCorrectVertex(uint VertexID [[vertex_id]])
{
	PostprocessVertexOutput Out;
	float2 Q = FullscreenQuad[VertexID];
	Out.Position = float4(Q.x, -Q.y, 0.0, 1.0);
	Out.UV = Q * 0.5 + 0.5;
	return Out;
}

fragment float4 GammaCorrectFragment(PostprocessVertexOutput In [[stage_in]],
	texture2d<float> tex [[texture(0)]],
	const device GlobalUniforms& Uniforms [[buffer(0)]])
{
	float4 Color = tex.sample(GammaSampler, In.UV);
	return float4(pow(Color.rgb, float3(1.0 / Uniforms.Gamma)), 1.0);
}

vertex PostprocessVertexOutput MSAAComposeVertex(uint VertexID [[vertex_id]])
{
	PostprocessVertexOutput Out;
	float2 Q = FullscreenQuad[VertexID];
	Out.Position = float4(Q.x, -Q.y, 0.0, 1.0);
	Out.UV = Q * 0.5 + 0.5;
	return Out;
}

fragment float4 MSAAComposeFragment(PostprocessVertexOutput In [[stage_in]],
	texture2d<float> tex [[texture(0)]])
{
	return float4(tex.sample(ComposeSampler, In.UV).rgb, 1.0);
}
