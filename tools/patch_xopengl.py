#!/usr/bin/env python3
"""Apply NAB RePumped's modifications to a COPY of the OldUnreal XOpenGLDrv sources (the SDK is third-party and not vendored).

  patch_xopengl.py [--light-sets] [--apple] <copy of sdk/XOpenGLDrv>

--light-sets (DS9 The Fallen; scripts/build-xopengl.sh LIGHT_SETS=1): see EDITS_SETS.
--apple (the macOS build, scripts/build-xopengl.sh PLATFORM=macos): see apple_glsl().

Changes (each anchor must match exactly once, so an SDK update that moves them fails loudly instead of silently diverging):
  * BumpIntensity (float, default 1.0, config): strength of the bump relief (see the shader edits below).
  * Bump mapping as mean-zero relief modulation instead of additive light (complex-surface and mesh shaders): the stock additive
    term washes textures out near lights and amplifies faint baked light (green glow) on every surface in a light's radius.
  * DXT5nm normal maps (x in alpha, y in green, see tools/bcn.py) and per-material reflections (SpecularIntensity, default 1.0, config).
"""
import os, re, sys

EDITS = {
    "Inc/XOpenGL.h": [("\tBITFIELD BumpMaps;\n", "\tBITFIELD BumpMaps;\n\tFLOAT BumpIntensity;       // NAB RePumped: scales the bump-map lighting term only (1.0 = stock)\n"
                                            "\tFLOAT SpecularIntensity;   // NAB RePumped: scales the per-material reflections (0 = off)\n")],
    "Src/XOpenGL.cpp": [
        ('\tnew(GetClass(), TEXT("BumpMaps"), RF_Public)UBoolProperty(CPP_PROPERTY(BumpMaps), TEXT("Options"), CPF_Config);\n',
         '\tnew(GetClass(), TEXT("BumpMaps"), RF_Public)UBoolProperty(CPP_PROPERTY(BumpMaps), TEXT("Options"), CPF_Config);\n'
         '\tnew(GetClass(), TEXT("BumpIntensity"), RF_Public)UFloatProperty(CPP_PROPERTY(BumpIntensity), TEXT("Options"), CPF_Config);\n'
         '\tnew(GetClass(), TEXT("SpecularIntensity"), RF_Public)UFloatProperty(CPP_PROPERTY(SpecularIntensity), TEXT("Options"), CPF_Config);\n'),
        ("\tBumpMaps = 1;\n", "\tBumpMaps = 1;\n\tBumpIntensity = 1.0f;\n\tSpecularIntensity = 1.0f;\n"),
        ('\tdebugf(NAME_DevLoad, TEXT("BumpMaps %i"), BumpMaps);\n', '\tdebugf(NAME_DevLoad, TEXT("BumpMaps %i"), BumpMaps);\n\tdebugf(NAME_DevLoad, TEXT("BumpIntensity %f"), BumpIntensity);\n'),
    ],
    # Stale camera frame in the light shaders: the per-frame UpdateCoords call is compiled only for ENGINE_VERSION==227, so on 469 the
    # frame-coords uniform (camera origin/axes used to place every light relative to the viewer) is refreshed only when the projection
    # changes. Lights then sit relative to an OLD camera and visibly follow the player (the driver's own "lights jumping around" TODO).
    "Src/XOpenGL.cpp#frame": [
        ("#if ENGINE_VERSION==227\n\telse if (BumpMaps) // stijn: TODO: We need this to prevent lights from jumping around. This indicates there's some problem in Render!\n\t\tUpdateCoords(Frame);\n#endif\n",
         "\telse if (BumpMaps || UseHWLighting) // NAB RePumped: not only for 227: otherwise the light shaders use a stale camera frame (lights follow the player)\n\t\tUpdateCoords(Frame);\n")],
    # Live bump strength: `set XOpenGLDrv.XOpenGLRenderDevice BumpIntensity <x>` changes the live device's BumpIntensity (SDLDrv forwards only GETRES
    # to the render device, so a driver console command never arrives). The value is compiled into the shaders as BUMP_INTENSITY, so every
    # frame compare it with the value the shaders were built with and, on a change, drop the cached complex-surface and mesh programs;
    # they are rebuilt lazily on next use.
    "Src/XOpenGL.cpp#poll": [
        ("\tcheck(LockCount == 0);\n\t++LockCount;\n",
         "\tcheck(LockCount == 0);\n\t++LockCount;\n"
         "\t{\n\t\tstatic FLOAT BuiltBump = -1.0f, BuiltSpec = -1.0f;\n"
         "\t\tBumpIntensity = Clamp(BumpIntensity, 0.0f, 3.0f);\n"
         "\t\tSpecularIntensity = Clamp(SpecularIntensity, 0.0f, 3.0f);\n"
         "\t\tif (BuiltBump < 0.0f)\n\t\t\tBuiltBump = BumpIntensity, BuiltSpec = SpecularIntensity;\n"
         "\t\telse if (Abs(BumpIntensity - BuiltBump) > 0.0001f || Abs(SpecularIntensity - BuiltSpec) > 0.0001f)\n\t\t{\n"
         "\t\t\tBuiltBump = BumpIntensity; BuiltSpec = SpecularIntensity;\n"
         "\t\t\tSetProgram(No_Prog);\n"
         "\t\t\tShaders[Complex_Prog]->DeleteShaders();\n"
         "\t\t\tShaders[Gouraud_Prog]->DeleteShaders();\n"
         "\t\t}\n\t}\n")],
    # Bump light reach: the 469 branch used LightRadius*10 units, far less than the light's real reach in the baked lighting
    # (WorldLightRadius() = 25*(LightRadius+1)), so maps with small light radii got almost no relief. Use the real reach.
    "Src/XOpenGL.cpp#reach": [
        ("LightData->LightData5[i] = glm::vec4(Actor->LightRadius * 10, 1.0, 0.0, 0.0);",
         "LightData->LightData5[i] = glm::vec4(Actor->WorldLightRadius(), 1.0, 0.0, 0.0);")],
    "Src/ShaderProgram.cpp": [
        ('\tOut << "#define OPT_HWLighting " << (GL->UseHWLighting ? 1 : 0) << END_LINE;\n',
         '\tOut << "#define OPT_HWLighting " << (GL->UseHWLighting ? 1 : 0) << END_LINE;\n'
         '\tOut << "#define BUMP_INTENSITY (" << appRound(GL->BumpIntensity * 1000.f) << ".0/1000.0)" << END_LINE;\n'
         '\tOut << "#define SPEC_INTENSITY (" << appRound(GL->SpecularIntensity * 1000.f) << ".0/1000.0)" << END_LINE;\n'
         '\tOut << "#define BUMP_FLAT_XY vec2(128.0, 130.0)" << END_LINE;\n'),
        # GetTexelLod: reads a bump map's local average normal (mip level 3 = 8x8 texels) so a constant offset introduced somewhere in
        # the texture load path (a flat map was measured coming out tilted by ~(+0.03,+0.013)) cancels exactly in flat areas. A global
        # mean is not good enough: the offset adds up over every light in range, so even 0.003 dims a light-rich arena by ~10%.
        ("  return texture(sampler2D(BindlessTexHandle), TexCoords);\n}\n",
         "  return texture(sampler2D(BindlessTexHandle), TexCoords);\n}\nvec4 GetTexelLod(uvec2 BindlessTexHandle, sampler2D BoundSampler, vec2 TexCoords, float Lod)\n{\n  return textureLod(sampler2D(BindlessTexHandle), TexCoords, Lod);\n}\n"),
        ("  return texture(BoundSampler, TexCoords);\n}\n",
         "  return texture(BoundSampler, TexCoords);\n}\nvec4 GetTexelLod(uvec2 BindlessTexHandle, sampler2D BoundSampler, vec2 TexCoords, float Lod)\n{\n  return textureLod(BoundSampler, TexCoords, Lod);\n}\n")],
    # Bump mapping as relief modulation instead of additive light. Stock: TotalColor += clamp(sum_i (0.1+diff_i)*TotalColor*atten_i, 0, 1)
    # BEFORE the lightmap multiply, so near any light the unlit texture gains up to +1.0 whatever its brightness (washed-out textures)
    # and faint baked light (e.g. a green light's ambient) is amplified on every surface within the light's radius, occlusion ignored
    # (green glow). New: scale the base colour by how much the bump normal changes the diffuse term relative to the flat surface
    # (mean-zero: the baked lighting is kept, bump only adds relief). Light colour is irrelevant to the result.
    "Src/DrawComplex_GLSL.cpp": [
        ("      TotalBumpColor += (ambient + diffuse + specular) * attenuation;\n",
         "      TotalBumpColor += vec3((diff - max(TangentlightDir.z, 0.0)) * min(attenuation, 1.0));\n"),
        ("    TotalColor += vec4(clamp(TotalBumpColor, 0.0, 1.0), 1.0);\n",
         "    TotalColor.rgb *= clamp(1.0 + TotalBumpColor.x * BUMP_INTENSITY, 0.4, 1.6);\n"),
        # decode the DXT5nm normal map (tools/bcn.py: x in alpha, y in green, flat stored as exactly (128,130)) so that flat is exactly
        # zero, and rebuild z from x and y: the bump term is "diffuse with the map minus diffuse of a flat surface", so a flat map
        # must decode to exactly (0,0,1) or every light in range adds a constant bias (the old palettised maps needed a calibrated
        # (132,130) reference here: UCC quantised their palette to 5-6-5 levels)
        ("vec3 TextureNormal = normalize(GetTexel(GetTexHandles(vDrawID, 2).zw, Texture5, texCoords).rgb * 2.0 - 1.0);",
         "vec2 BumpXY = (GetTexel(GetTexHandles(vDrawID, 2).zw, Texture5, texCoords).ag * 255.0 - BUMP_FLAT_XY) / 127.0; "
         "if (dot(BumpXY, BumpXY) < 0.0001) BumpXY = vec2(0.0); "
         "vec3 TextureNormal = vec3(BumpXY, sqrt(max(1.0 - dot(BumpXY, BumpXY), 0.0)));")],
    "Src/DrawGouraud_GLSL.cpp": [
        ("      TotalBumpColor += (ambient + diffuse + specular) * attenuation;\n",
         "      TotalBumpColor += vec3((diff - max(TangentlightDir.z, 0.0)) * min(attenuation, 1.0));\n"),
        ("    TotalColor += vec4(clamp(TotalBumpColor, 0.0, 1.0), 1.0);\n",
         "    TotalColor.rgb *= clamp(1.0 + TotalBumpColor.x * BUMP_INTENSITY, 0.4, 1.6);\n"),
        ("vec3 TextureNormal = GetTexel(GetTexHandles(DrawID, 2).zw, Texture5, In.TexCoords).rgb * 2.0 - 1.0;",
         "vec2 BumpXY = (GetTexel(GetTexHandles(DrawID, 2).zw, Texture5, In.TexCoords).ag * 255.0 - BUMP_FLAT_XY) / 127.0; "
         "if (dot(BumpXY, BumpXY) < 0.0001) BumpXY = vec2(0.0); "
         "vec3 TextureNormal = vec3(BumpXY, sqrt(max(1.0 - dot(BumpXY, BumpXY), 0.0)));")],
}


# Relief and per-material reflections, normalised over the lights (complex surfaces). Each static light in reach gets a weight
# w = brightness x smooth (1-d/R)^2 falloff (sunlight: brightness). Relief = sum w*(N.L - Nflat.L) / sum w*Nflat.L: the relative
# change of the diffuse light the normal map makes (mean-zero, so no darkening or washout), independent of how MANY lights are in
# reach: the earlier plain sum over PM-Amateur's banks of lights exaggerated a subtle printed pattern ~10x into crumpled streaks.
# Reflections: Blinn-Phong lobes averaged with the same weights (x incidence) and multiplied by the baked lightmap, so a highlight
# shows where a dominant light reflects, colour and strength follow the light baked there, shadows stay dark, and broad lobes add
# almost nothing. Parameters (tools/material_maps.py, set on the normal map by the NabCompat native from NabMaterials.txt):
# Specular = strength, Diffuse = gloss/16, Alpha = 1-metal. Tinted by the surface colour for metals; dark texels (seams, crevices)
# reflect less unless metallic. SPEC_INTENSITY = SpecularIntensity, BUMP_INTENSITY = BumpIntensity (both live).
EDITS["Src/DrawComplex_GLSL.cpp"] += [
    ("    vec3 BumpColor;\n    vec3 TotalBumpColor = vec3(0.0, 0.0, 0.0);\n",
     "    vec3 BumpColor;\n    vec3 TotalBumpColor = vec3(0.0, 0.0, 0.0);\n"
     "    vec4 NabMat = GetBumpMapInfo(vDrawID);\n"
     "    float NabSpecK = NabMat.y * SPEC_INTENSITY;\n"
     "    float NabGloss = max(NabMat.x * 16.0, 1.0);\n"
     "    float NabMetal = clamp(1.0 - NabMat.z, 0.0, 1.0);\n"
     "    float NabSpecL = 0.0;\n"),
    ("      TotalBumpColor += vec3((diff - max(TangentlightDir.z, 0.0)) * min(attenuation, 1.0));\n",
     "      float NabWl = dot(CurrentLightColor, vec3(0.3333)) * (bSunlight ? 1.0 : pow(max(1.0 - dist / NormalLightRadius, 0.0), 2.0));\n"
     "      float NabFlat = max(TangentlightDir.z, 0.0);\n"
     "      TotalBumpColor += vec3(NabWl * (diff - NabFlat), NabWl * NabFlat, NabWl);\n"
     "#if !OPT_Unlit\n"
     "      if (NabSpecK > 0.0)\n"
     "        NabSpecL += NabWl * NabFlat * pow(max(dot(TextureNormal, normalize(TangentlightDir + TangentViewDir)), 0.0), NabGloss) * diff;\n"
     "#endif\n"),
    ("    TotalColor.rgb *= clamp(1.0 + TotalBumpColor.x * BUMP_INTENSITY, 0.4, 1.6);\n  }\n#endif\n",
     "    float NabRelief = TotalBumpColor.x / max(max(TotalBumpColor.y, 0.5 * TotalBumpColor.z), 0.0001);\n"
     "    {\n"
     "      float NabLum = dot(TotalColor.rgb, vec3(0.299, 0.587, 0.114));\n"
     "      vec3 NabTint = mix(vec3(1.0), TotalColor.rgb / max(max(TotalColor.r, max(TotalColor.g, TotalColor.b)), 0.05), NabMetal);\n"
     "      float NabMask = mix(clamp(0.35 + 1.3 * NabLum, 0.0, 1.2), 1.0, NabMetal);\n"
     "      NabSpec = vec3(NabSpecK * NabSpecL / max(TotalBumpColor.y, 0.0001)) * NabTint * NabMask;\n"
     "    }\n"
     "    TotalColor.rgb *= clamp(1.0 + NabRelief * BUMP_INTENSITY, 0.4, 1.6);\n  }\n#endif\n"),
    ("#if OPT_BumpMap\n  {\n    float MinLight = 0.05f;\n",
     "  vec3 NabSpec = vec3(0.0);\n#if OPT_BumpMap\n  {\n    float MinLight = 0.05f;\n"),
    ("#if !OPT_Modulated\n    TotalColor = TotalColor * LightColor;\n#endif\n",
     "#if !OPT_Modulated\n    TotalColor = TotalColor * LightColor;\n"
     "    TotalColor.rgb += NabSpec * LightColor.rgb;\n#endif\n"),
]


# Debug aid: NAB_XGL_DEBUG_NORMAL=normal|mult|xy|terms shows bumped surfaces as: the decoded normal (flat = 0.5,0.5,1.0), the final
# relief multiplier (1.0 = grey 0.5), the amplified tilt, or the light-loop sums (complex: R = relief term, G = flat term, B = weight
# sum; meshes: R = bump term, G = sum diff, B = sum flat term).
if os.environ.get("NAB_XGL_FORCEFLAT"):     # debug: ignore the bump texture, use the flat normal
    EDITS["Src/DrawComplex_GLSL.cpp"].append(("    vec3 BumpColor;\n", "    TextureNormal = vec3(0.0, 0.0, 1.0);\n    vec3 BumpColor;\n"))
_dbg = os.environ.get("NAB_XGL_DEBUG_NORMAL", "")
if _dbg:
    for _f, _mult in (("Src/DrawComplex_GLSL.cpp", "NabRelief"), ("Src/DrawGouraud_GLSL.cpp", "TotalBumpColor.x")):
        _show = {"normal": "TextureNormal * 0.5 + 0.5",
                 "mult": f"vec3(clamp(1.0 + {_mult} * BUMP_INTENSITY, 0.4, 1.6) * 0.5)",
                 "xy": "vec3(BumpXY * 4.0 + 0.5, 0.0)",
                 "terms": "vec3(TotalBumpColor.x * 0.5 + 0.5, TotalBumpColor.y * 0.1, TotalBumpColor.z * 0.1)"}.get(_dbg, "TextureNormal * 0.5 + 0.5")
        if _f.endswith("Gouraud_GLSL.cpp"):
            EDITS[_f].append(("      TotalBumpColor += vec3((diff - max(TangentlightDir.z, 0.0)) * min(attenuation, 1.0));\n",
                              "      TotalBumpColor += vec3(diff - max(TangentlightDir.z, 0.0), diff, max(TangentlightDir.z, 0.0)) * min(attenuation, 1.0);\n"))
        EDITS[_f].append((f"    TotalColor.rgb *= clamp(1.0 + {_mult} * BUMP_INTENSITY, 0.4, 1.6);\n",
                          "    TotalColor.rgb = " + _show + "; LightColor = vec4(1.0);\n"))


# --light-sets: each surface and mesh batch carries its own lights (at most 8, chosen on the CPU as NabGpuDrv does: src/native/common/
# NabMaterials.h), instead of a loop over all of the level's static lights in every pixel. The stock loop also ran past its buffer:
# NumLights was not limited to MAX_LIGHTS (512); DS9's levels have 700 lights and more, which cost 14 ms a frame at 1080p on a
# Radeon 890M and left out the lights beyond the 512th. With it, meshes get their maps on 469 too (the driver's own mesh bump maps
# are compiled for 227 only): tangents from screen derivatives, turned onto the vertex normal, relief and reflections, as in
# NabGpuExec's material().
PARAMS = "\t\tglm::vec4 NabLights[8];         // NAB: the lights of this draw (camera space, radius; radius < 0: sunlight)\n\t\tglm::vec4 NabLightW[2];        // NAB: their brightness\n"
EDITS_SETS = {
    "Inc/XOpenGL.h": [
        ("\t\tglm::uvec4 TexHandles[4];  // Holds up to 8 glm::uint64 texture handles\n", "\t\tglm::uvec4 TexHandles[4];  // Holds up to 8 glm::uint64 texture handles\n" + PARAMS),
        ('static_assert(sizeof(DrawComplexParameters) == 0x150,', 'static_assert(sizeof(DrawComplexParameters) == 0x1F0,'),
        ("\t\tglm::int32 Padding2;\n\t\tglm::uvec4 TexHandles[4];       // Holds up to 4 glm::uint64 texture handles\n",
         "\t\tglm::int32 Padding2;\n\t\tglm::uvec4 TexHandles[4];       // Holds up to 4 glm::uint64 texture handles\n" + PARAMS),
        # distance fog of the zone (src/native/common/NabDistFog.h): the driver's 227 fog, set per scene node
        ("\tglm::int32 DistanceFogMode = -1;\n", "\tglm::int32 DistanceFogMode = -1;\n"
         "\tconst FSceneNode* NabFogFrame = NULL; FLOAT NabFogDist = 0.f;      // NAB: the scene node the fog was looked up for\n"
         "\tvoid NabUpdateFog(const FSceneNode* Frame);\n\tvoid NabLockFog(FPlane& ScreenClear, DWORD& RenderLockFlags);\n")],
    "Src/XOpenGL.cpp": [("\tNumLights = 0;\n", "\tNumLights = 0;\n\t{ extern void NabLightSetsInvalidate(); NabLightSetsInvalidate(); }\n"),
                        ("\tNumLights = LightList.Num();\n", "\tNumLights = Min<INT>(LightList.Num(), MAX_LIGHTS);\n"),
                        ("\tbFogEnabled = false;\n\n\tunguard;\n", "\tbFogEnabled = false;\n\tNabFogFrame = NULL;      // NAB: look the zone's fog up again\n\n\tunguard;\n"),
                        ("\t// Clear the Z buffer if needed.\n\tglClearColor(ScreenClear.X,", "\tNabLockFog(ScreenClear, RenderLockFlags);\n\n\t// Clear the Z buffer if needed.\n\tglClearColor(ScreenClear.X,")],
    "Src/DrawTile.cpp": [
        ("\tglm::vec4 DrawColor = HitTesting() ? FPlaneToVec4(HitColor) : FPlaneToVec4(Color);\n\tbool CanBuffer = false;\n\tDrawTileParameters* DrawCallParams = nullptr;\n",
         "\tNabUpdateFog(Frame);      // NAB: sprites and coronas fade towards black in the zone's distance fog\n"
         "\tif (NabFogDist > 0.f && Z > 1.f && !(PolyFlags & PF_Modulated)) { const FLOAT V = Clamp(1.f - Z / NabFogDist, 0.f, 1.f); Color.X *= V; Color.Y *= V; Color.Z *= V; }\n"
         "\tglm::vec4 DrawColor = HitTesting() ? FPlaneToVec4(HitColor) : FPlaneToVec4(Color);\n\tbool CanBuffer = false;\n\tDrawTileParameters* DrawCallParams = nullptr;\n")],
    "Src/DrawComplex.cpp": [
        ('#include "XOpenGL.h"\n', '#include "XOpenGL.h"\n#include "NabMaterials.h"\n#include "NabDistFog.h"\n\n' + r"""
void UXOpenGLRenderDevice::NabUpdateFog(const FSceneNode* Frame)
{
	if (Frame == NabFogFrame) return;
	NabFogFrame = Frame; FNabDistFog F; NabDistFog(Frame->Level, Frame->ZoneNumber, F);
	NabFogDist = F.Dist; DistanceFogMode = F.Dist > 0.f ? 0 : -1;
	DistanceFogColor = glm::vec4(F.R, F.G, F.B, 1.f); DistanceFogValues = glm::vec4(0.f, F.Dist, 0.f, 0.f);
}
void UXOpenGLRenderDevice::NabLockFog(FPlane& ScreenClear, DWORD& RenderLockFlags)
{
	NabFogFrame = NULL; NabFogDist = 0.f; DistanceFogMode = -1;
	if (!Viewport || !Viewport->Actor || !Viewport->Actor->XLevel) return;
	FNabDistFog F; const AActor* Eye = Viewport->Actor->ViewTarget ? Viewport->Actor->ViewTarget : (AActor*)Viewport->Actor;
	if (NabDistFog(Viewport->Actor->XLevel, Eye->Region.ZoneNumber, F) && F.Clear) { ScreenClear = FPlane(F.R, F.G, F.B, 0.f); RenderLockFlags |= LOCKR_ClearScreen; }
}
// NAB: the lights of one draw (see tools/patch_xopengl.py, EDITS_SETS)
static FNabLights GNabLights;
void NabLightSetsInvalidate() { GNabLights.Invalidate(); }
static DWORD NabFrameId(const FSceneNode* Frame)                  // another number whenever the scene node's camera is another one
{
	static DWORD Id = 0; static const FSceneNode* Last = NULL; static FCoords C;
	if (Frame != Last || !(C.Origin == Frame->Coords.Origin) || !(C.XAxis == Frame->Coords.XAxis) || !(C.YAxis == Frame->Coords.YAxis) || !(C.ZAxis == Frame->Coords.ZAxis))
		{ Last = Frame; C = Frame->Coords; Id++; }
	return Id;
}
static INT NabStore(const FNabLightSel* S, INT N, glm::vec4* Lights, glm::vec4* W)
{
	for (INT i = 0; i < N; i++) { Lights[i] = glm::vec4(S[i].Pos.X, S[i].Pos.Y, S[i].Pos.Z, S[i].Radius); W[i >> 2][i & 3] = S[i].Lum; }
	return N;
}
INT NabMeshLightSet(const FSceneNode* InFrame, FVector C, FLOAT Rad, glm::vec4* Lights, glm::vec4* W)
{
	FSceneNode* Frame = const_cast<FSceneNode*>(InFrame); GNabLights.Refresh(Frame);
	FNabLightSel S[6]; INT N = GNabLights.SelectSphere(Frame, NabFrameId(Frame), C, Rad, 5, S);
	if (N > 4)                                                    // the four strongest; those near the cut fade out, so a change of order does not pop
	{
		const FLOAT Cut = Max<FLOAT>(S[4].W, 1e-6f);
		for (INT i = 0; i < 4; i++) S[i].Lum *= Clamp((S[i].W / Cut - 1.f) * 2.f, 0.f, 1.f);
		N = 4;
	}
	return NabStore(S, N, Lights, W);
}
static INT NabSurfaceLightSet(FSceneNode* Frame, FSurfaceFacet& Facet, glm::vec4* Lights, glm::vec4* W)
{
	GNabLights.Refresh(Frame);
	if (!Facet.Polys) return 0;
	FNabLightSel S[8]; const DWORD Id = NabFrameId(Frame);
	INT N = GNabLights.SelectSurface(Frame, Id, Facet.Polys->iNode, 8, S);
	if (N < 0)                                                    // a mover: around the polygons drawn
	{
		FVector C(0, 0, 0); INT K = 0;
		for (FSavedPoly* P = Facet.Polys; P; P = P->Next) for (INT i = 0; i < P->NumPts; i++) { C += FVector(P->Pts[i]->Point.X, P->Pts[i]->Point.Y, P->Pts[i]->Point.Z); K++; }
		FVector Nrm = Facet.MapCoords.ZAxis;
		if (!K || !Nrm.Normalize()) return 0;
		C *= 1.f / K; if ((C | Nrm) > 0.f) Nrm *= -1.f;
		N = GNabLights.Select(Frame, Id, C, Nrm, 8, S);
	}
	return NabStore(S, N, Lights, W);
}
"""),
        ("\tOptions |= ShaderOptions::OPT_DiffuseTexture;\n\n#if ENGINE_VERSION==227\n\tOptions |= ShaderOptions::OPT_DistanceFog;\n",
         "\tOptions |= ShaderOptions::OPT_DiffuseTexture;\n\n\tNabUpdateFog(Frame);\n\tif (DistanceFogMode >= 0)\n\t\tOptions |= ShaderOptions::OPT_DistanceFog;\n#if ENGINE_VERSION==227\n\tOptions |= ShaderOptions::OPT_DistanceFog;\n"),
        ("\tDrawCallParams->DistanceFogMode = DistanceFogMode;\t\n", "\tDrawCallParams->DistanceFogMode = DistanceFogMode;\t\n"
         "\tDrawCallParams->Padding0 = (Options & ShaderOptions::OPT_BumpMap) ? NabSurfaceLightSet(Frame, Facet, DrawCallParams->NabLights, DrawCallParams->NabLightW) : 0;\n")],
    "Src/DrawComplex_GLSL.cpp": [('    {"uvec4", "TexHandles", 4},\n', '    {"uvec4", "TexHandles", 4},\n    {"vec4", "NabLights", 8},\n    {"vec4", "NabLightW", 2},\n'),
        # D3DDrv's rules (NabDistFog.h): no fog on modulated polygons, alpha-blended ones to black (their alpha kept)
        ("    DistanceFogParams.FogColor = vec4(0.5, 0.5, 0.5, 0.0);\n# elif OPT_Translucent && !OPT_EnvironmentMap\n",
         "    DistanceFogParams.FogColor = TotalColor;\n# elif OPT_AlphaBlended\n    DistanceFogParams.FogColor = vec4(0.0, 0.0, 0.0, TotalColor.a);\n# elif OPT_Translucent && !OPT_EnvironmentMap\n")],
    "Src/DrawGouraud.cpp": [
        ('#include "XOpenGL.h"\n', '#include "XOpenGL.h"\n\nextern INT NabMeshLightSet(const FSceneNode* Frame, FVector C, FLOAT Rad, glm::vec4* Lights, glm::vec4* W);      // DrawComplex.cpp\n'
         'static FVector GNabBatchC(0, 0, 0); static FLOAT GNabBatchR = 0.f;      // NAB: the bounding sphere of the triangles being drawn (camera space)\n'
         'static UBOOL NabMeshBump(FTextureInfo& Info, DWORD PolyFlags)\n{\n'
         '\treturn Info.Texture && Info.Texture->BumpMap && GNabBatchR > 0.f && !(PolyFlags & (PF_Translucent | PF_Modulated | PF_Environment | PF_Unlit | PF_Highlighted | PF_AlphaBlend));\n}\n'),
        ("#if ENGINE_VERSION==227\n\tOptions |= ShaderOptions::OPT_DistanceFog;\n\tif (Info.Texture && Info.Texture->BumpMap && BumpMaps)\n",
         "\tNabUpdateFog(Frame);\n\tif (DistanceFogMode >= 0)\n\t\tOptions |= ShaderOptions::OPT_DistanceFog;\n\tif (BumpMaps && Frame->Mirror >= 0.f && NabMeshBump(Info, PolyFlags))\n\t\tOptions |= ShaderOptions::OPT_BumpMap;\n#if ENGINE_VERSION==227\n\tOptions |= ShaderOptions::OPT_DistanceFog;\n\tif (Info.Texture && Info.Texture->BumpMap && BumpMaps)\n"),
        ("\tDrawCallParams->MiscInfo = glm::vec4(0.f, 0.f, 0.f, 0.f);\n",
         "\tDrawCallParams->MiscInfo = glm::vec4(0.f, 0.f, 0.f, 0.f);\n\tDrawCallParams->Padding0 = 0;\n"
         "\tif (BumpMaps && Frame->Mirror >= 0.f && NabMeshBump(Info, PolyFlags))\n\t{\n"
         "\t\tSetTextureHelper(this, BumpMapIndex, Info.Texture->BumpMap, Frame, Shader->BumpMapInfo, DrawCallParams->TexHandles);\n"
         "\t\tconst UTexture* Bump = Info.Texture->BumpMap;\n"
         "\t\tDrawCallParams->MiscInfo = glm::vec4(Bump->Specular, Max(Bump->Diffuse > 0.f ? Bump->Diffuse * 16.f : 16.f, 1.f), Clamp(1.f - (Bump->Alpha > 0.f ? Bump->Alpha : 1.f), 0.f, 1.f), 0.f);\n"
         "\t\tDrawCallParams->Padding0 = NabMeshLightSet(Frame, GNabBatchC, GNabBatchR, DrawCallParams->NabLights, DrawCallParams->NabLightW);\n\t}\n"),
        ("#else\n\tDrawCallParams->DistanceFogMode = -1;\n#endif", "#else\n\tDrawCallParams->DistanceFogColor = DistanceFogColor;\n\tDrawCallParams->DistanceFogInfo  = DistanceFogValues;\n\tDrawCallParams->DistanceFogMode = DistanceFogMode;\n#endif"),
        ("\tINT StartOffset = 0;\n\tINT i = 0;\n",
         "\tINT StartOffset = 0;\n\tINT i = 0;\n\n"
         "\t// NAB: the batch's bounding sphere, for its lights\n\tGNabBatchR = 0.f;\n\tif (BumpMaps && Info.Texture && Info.Texture->BumpMap && NumPts > 0)\n\t{\n"
         "\t\tFVector Mn = Pts[0].Point, Mx = Pts[0].Point;\n"
         "\t\tfor (INT k = 1; k < NumPts; k++) { const FVector P = Pts[k].Point; Mn.X = Min(Mn.X, P.X); Mn.Y = Min(Mn.Y, P.Y); Mn.Z = Min(Mn.Z, P.Z); Mx.X = Max(Mx.X, P.X); Mx.Y = Max(Mx.Y, P.Y); Mx.Z = Max(Mx.Z, P.Z); }\n"
         "\t\tGNabBatchC = (Mn + Mx) * 0.5f; GNabBatchR = Max((Mx - Mn).Size() * 0.5f, 1.f);\n\t}\n"),
        ("\t// stijn: push the remaining triangles\n\tif (i - StartOffset > 0)\n\t\tDrawGouraudPolyList(const_cast<FSceneNode*>(Frame), const_cast<FTextureInfo&>(Info), Pts + StartOffset, i - StartOffset, PolyFlags, nullptr);\n",
         "\t// stijn: push the remaining triangles\n\tif (i - StartOffset > 0)\n\t\tDrawGouraudPolyList(const_cast<FSceneNode*>(Frame), const_cast<FTextureInfo&>(Info), Pts + StartOffset, i - StartOffset, PolyFlags, nullptr);\n\tGNabBatchR = 0.f;\n")],
    "Src/DrawGouraud_GLSL.cpp": [('    {"uvec4", "TexHandles", 4},\n', '    {"uvec4", "TexHandles", 4},\n    {"vec4", "NabLights", 8},\n    {"vec4", "NabLightW", 2},\n'),
        ("    DistanceFogParams.FogColor = vec4(0.5, 0.5, 0.5, 0.0);\n# elif OPT_Translucent && !OPT_Environment\n",
         "    DistanceFogParams.FogColor = TotalColor;\n# elif OPT_AlphaBlended\n    DistanceFogParams.FogColor = vec4(0.0, 0.0, 0.0, TotalColor.a);\n# elif OPT_Translucent && !OPT_Environment\n")],
}
# shader text between two anchors (exclusive of the second), replaced whole
BLOCKS_SETS = {
    "Src/DrawComplex_GLSL.cpp": [("    for (int i = 0; i < NumLights; ++i)\n    {\n      vec3 CurrentLightColor = vec3(LightData1[i].x", "    float NabRelief = ", r"""    int NabCount = int(GetPadding0(vDrawID));
    for (int i = 0; i < NabCount; ++i)
    {
      vec4 NabL = GetNabLights(vDrawID, i);
      float dist = distance(vCoords, NabL.xyz);
      if (NabL.w > 0.0 && dist >= NabL.w)
        continue;
      vec3 TangentlightDir = normalize(vTBNMat * NabL.xyz - vTangentFragPos);
      float diff = max(dot(TangentlightDir, TextureNormal), 0.0);
      float NabFall = NabL.w > 0.0 ? 1.0 - dist / NabL.w : 1.0;
      float NabWl = GetNabLightW(vDrawID, i >> 2)[i & 3] * NabFall * NabFall;
      float NabFlat = max(TangentlightDir.z, 0.0);
      TotalBumpColor += vec3(NabWl * (diff - NabFlat), NabWl * NabFlat, NabWl);
#if !OPT_Unlit
      if (NabSpecK > 0.0)
        NabSpecL += NabWl * NabFlat * pow(max(dot(TextureNormal, normalize(TangentlightDir + TangentViewDir)), 0.0), NabGloss) * diff;
#endif
    }
""")],
    "Src/DrawGouraud_GLSL.cpp": [("#if OPT_BumpMap\n  {       \n    float MinLight = 0.05f;\n", "#if OPT_DistanceFog\n  int DistanceFogMode", r"""#if OPT_BumpMap
  {
    vec2 NabXY = (GetTexel(GetTexHandles(DrawID, 2).zw, Texture5, In.TexCoords).ag * 255.0 - BUMP_FLAT_XY) / 127.0;
    if (dot(NabXY, NabXY) < 0.0001) NabXY = vec2(0.0);
    vec3 NabTn = vec3(NabXY, sqrt(max(1.0 - dot(NabXY, NabXY), 0.0)));
    vec3 NabP1 = dFdx(In.Coords), NabP2 = dFdy(In.Coords); vec2 NabU1 = dFdx(In.TexCoords), NabU2 = dFdy(In.TexCoords);
    vec3 NabN = normalize(cross(NabP1, NabP2)); if (dot(NabN, In.Coords) > 0.0) NabN = -NabN;
    vec3 NabQ2 = cross(NabP2, NabN), NabQ1 = cross(NabN, NabP1);
    vec3 NabT = NabQ2 * NabU1.x + NabQ1 * NabU2.x, NabB = NabQ2 * NabU1.y + NabQ1 * NabU2.y;
    if (dot(In.Normals.xyz, In.Normals.xyz) > 0.01)
    {
      vec3 NabNv = normalize(In.Normals.xyz); if (dot(NabNv, NabN) < 0.0) NabNv = -NabNv;
      NabN = NabNv; NabT -= NabN * dot(NabN, NabT); NabB -= NabN * dot(NabN, NabB);
    }
    float NabIm = inversesqrt(max(max(dot(NabT, NabT), dot(NabB, NabB)), 1e-30));
    vec3 Nabn = normalize(NabT * (NabIm * NabTn.x) + NabB * (NabIm * NabTn.y) + NabN * NabTn.z);
    vec3 NabV = normalize(-In.Coords), NabMat = GetMiscInfo(DrawID).xyz;
    float NabRel = 0.0, NabFl = 0.0, NabWs = 0.0, NabSp = 0.0;
    int NabCount = int(GetPadding0(DrawID));
    for (int i = 0; i < NabCount; ++i)
    {
      vec4 NabL = GetNabLights(DrawID, i);
      vec3 NabLv = NabL.xyz - In.Coords; float NabD = length(NabLv);
      if (NabL.w > 0.0 && NabD >= NabL.w)
        continue;
      vec3 NabLd = NabLv / max(NabD, 0.001);
      float NabFall = NabL.w > 0.0 ? 1.0 - NabD / NabL.w : 1.0, NabW = GetNabLightW(DrawID, i >> 2)[i & 3] * NabFall * NabFall;
      float NabDf = max(dot(Nabn, NabLd), 0.0), NabF = max(dot(NabN, NabLd), 0.0);
      NabRel += NabW * (NabDf - NabF); NabFl += NabW * NabF; NabWs += NabW;
      if (NabMat.x > 0.0)
        NabSp += NabW * NabF * pow(max(dot(Nabn, normalize(NabLd + NabV)), 0.0), NabMat.y) * NabDf;
    }
    float NabRelief = NabRel / max(max(NabFl, 0.5 * NabWs), 0.0001);
    float NabLum = dot(Color.rgb, vec3(0.299, 0.587, 0.114));
    vec3 NabTint = mix(vec3(1.0), Color.rgb / max(max(Color.r, max(Color.g, Color.b)), 0.05), NabMat.z);
    float NabMask = mix(clamp(0.35 + 1.3 * NabLum, 0.0, 1.2), 1.0, NabMat.z);
    vec3 NabSpec = vec3(NabMat.x * SPEC_INTENSITY * NabSp / max(NabFl, 0.0001)) * NabTint * NabMask;
    TotalColor.rgb = TotalColor.rgb * clamp(1.0 + NabRelief * BUMP_INTENSITY, 0.4, 1.6) + NabSpec * LightColor.rgb * (1.0 - In.FogColor.a);
  }
#endif

""")],
}


# Texture coordinates taken at a covered sample (centroid). With multisampling a pixel on a polygon's edge is shaded at its
# centre even when the centre lies outside the polygon: the coordinates are then extrapolated past the surface's edge, and a
# texture that repeats is read on its other side (GL_REPEAT). A picture cut into several surfaces showed a thin line at every
# join and along its outer border (DS9 The Fallen: Bajor behind the shuttle, in the original textures too, with 4x MSAA; the
# user, 2026-11-30), and light maps read their neighbour in the atlas (coloured specks along far floor edges).
EDITS["Src/DrawComplex_GLSL.cpp#centroid"] = [
    ("out vec3 vCoords;\nout vec2 vTexCoords;\n\n#if OPT_LightMap\nout vec2 vLightMapCoords;\n",
     "out vec3 vCoords;\ncentroid out vec2 vTexCoords;\n\n#if OPT_LightMap\ncentroid out vec2 vLightMapCoords;\n"),
    ("in vec3 vCoords;\nin vec2 vTexCoords;\n\n#if OPT_LightMap\nin vec2 vLightMapCoords;\n",
     "in vec3 vCoords;\ncentroid in vec2 vTexCoords;\n\n#if OPT_LightMap\ncentroid in vec2 vLightMapCoords;\n"),
]

# Meshes: the same, for the texture's own coordinates only. A second, centroid copy of the coordinates samples the diffuse
# texture; the plain copy stays for everything that takes screen derivatives of them (the materials' tangents: with centroid
# coordinates those would be wrong on every pixel of every triangle edge inside a mesh).
EDITS["Src/DrawGouraud_GLSL.cpp#centroid"] = [
    ("  vec2 TexCoords;\n  vec3 Coords;\n", "  vec2 TexCoords;\n  centroid vec2 TexCoordsC;\n  vec3 Coords;\n"),
    ("  Out.TexCoords = TexCoords * GetDiffuseInfo(DrawID).xy;\n", "  Out.TexCoords = TexCoords * GetDiffuseInfo(DrawID).xy;\n  Out.TexCoordsC = Out.TexCoords;\n"),
    ("    Out.TexCoords = In[i].TexCoords;\n", "    Out.TexCoords = In[i].TexCoords;\n    Out.TexCoordsC = In[i].TexCoordsC;\n"),
    ("  vec4 Color = GetTexel(GetTexHandles(DrawID, 0).xy, Texture0, In.TexCoords);", "  vec4 Color = GetTexel(GetTexHandles(DrawID, 0).xy, Texture0, In.TexCoordsC);"),
]

def apple_glsl(root):
    """macOS's GLSL compiler (OpenGL 4.1 on Metal) refuses a bare `centroid` on a member of an interface block ("'centroid',
    'sample' and 'patch' must be directly followed by 'in', 'out' or 'varying'"); the mesh shaders' blocks share one member text
    (InterfaceBlockData) for in and out blocks, so the member gets a macro that each block defines first: `centroid out` in the
    vertex shader's and the geometry shader's out block, `centroid in` in the others. Linux and Windows drivers take the bare
    form, so their sources stay as they are."""
    p = os.path.join(root, "Src/DrawGouraud_GLSL.cpp"); s = open(p, encoding="latin-1", newline="").read(); crlf = "\r\n" in s
    s = s.replace("\r\n", "\n")
    old = "  centroid vec2 TexCoordsC;\n"
    if s.count(old) != 1: sys.exit(f"DrawGouraud_GLSL.cpp: the centroid member found {s.count(old)} times (expected 1)")
    s = s.replace(old, "  UX_CENTROID vec2 TexCoordsC;\n")
    use = "    Out << InterfaceBlockData;\n"; out = []; i = 0; n = 0
    while True:
        j = s.find(use, i)
        if j < 0: out.append(s[i:]); break
        heads = [m for m in re.finditer(r"\n(in|out) (VertexData|GeometryData)\n", s[:j])]
        if not heads: sys.exit("DrawGouraud_GLSL.cpp: an interface block without its in/out line")
        d = heads[-1].group(1)
        out.append(s[i:j] + '    Out << "#undef UX_CENTROID\\n#define UX_CENTROID centroid %s\\n";\n' % d + use); i = j + len(use); n += 1
    if n != 4: sys.exit(f"DrawGouraud_GLSL.cpp: {n} interface blocks (expected 4)")
    s = "".join(out)
    open(p, "w", encoding="latin-1", newline="").write(s.replace("\n", "\r\n") if crlf else s)


def main(a):
    sets = "--light-sets" in a; a = [x for x in a if x != "--light-sets"]
    apple = "--apple" in a; a = [x for x in a if x != "--apple"]
    if len(a) != 1: print(__doc__); return 2
    root = a[0]
    todo = list(EDITS.items()) + (list(EDITS_SETS.items()) if sets else [])
    for rel, edits in todo:
        p = os.path.join(root, rel.split('#')[0]); s = open(p, encoding="latin-1", newline="").read()
        crlf = "\r\n" in s
        for old, new in edits:
            if crlf: old, new = old.replace("\n", "\r\n"), new.replace("\n", "\r\n")
            if new in s and old not in s: continue                     # already applied
            if s.count(old) != 1: sys.exit(f"{rel}: anchor found {s.count(old)} times (expected 1):\n{old[:100]}")
            s = s.replace(old, new)
        open(p, "w", encoding="latin-1", newline="").write(s)
    # no materials in mirrored views: they made what a mirror shows brighter than the game draws it
    p = os.path.join(root, "Src/DrawComplex.cpp"); s = open(p, encoding="latin-1", newline="").read()
    old = "if (BumpMaps && Surface.Texture && Surface.Texture->Texture && Surface.Texture->Texture->BumpMap)"
    if s.count(old.replace("BumpMaps &&", "BumpMaps && Frame->Mirror >= 0.f &&")) != 2 and s.count(old) != 2: sys.exit(f"DrawComplex.cpp: {s.count(old)} places decide on bump maps (expected 2)")
    open(p, "w", encoding="latin-1", newline="").write(s.replace(old, old.replace("BumpMaps &&", "BumpMaps && Frame->Mirror >= 0.f &&")))
    for rel, blocks in (BLOCKS_SETS.items() if sets else ()):
        p = os.path.join(root, rel); s = open(p, encoding="latin-1", newline="").read(); crlf = "\r\n" in s; s = s.replace("\r\n", "\n")
        for first, last, new in blocks:
            if s.count(first) != 1: sys.exit(f"{rel}: block start found {s.count(first)} times:\n{first[:100]}")
            i = s.index(first); j = s.index(last, i); s = s[:i] + new + s[j:]
        open(p, "w", encoding="latin-1", newline="").write(s.replace("\n", "\r\n") if crlf else s)
    if apple: apple_glsl(root)
    print("patched", root, "(light sets)" if sets else "", "(macOS GLSL)" if apple else ""); return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
