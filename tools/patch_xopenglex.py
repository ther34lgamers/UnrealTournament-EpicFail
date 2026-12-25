#!/usr/bin/env python3
"""Make XOpenGLDrvEX out of a patched COPY of OldUnreal's XOpenGLDrv sources (scripts/build-xopenglex.sh; docs/RENDERERS.md).

  patch_xopenglex.py 469|227 <copy of sdk/XOpenGLDrv, after tools/patch_xopengl.py --light-sets (469) or tools/patch_xopengl227.py (227)>

XOpenGLDrvEX is this repository's fork of XOpenGLDrv: the same driver under its own package name (XOpenGLDrvEX.XOpenGLRenderDevice,
XOpenGLDrvEX.so/.dll), so a game can carry it beside its XOpenGLDrv and pick it in its ini. The SDK's sources are third-party and not
vendored: the fork is this tool's edits and the files of src/native/XOpenGLDrvEX, which the edits only call.

  * Both engines: the package's name; the settings start from XOpenGLDrv's ini section when the fork has none (EXConfig.h).
  * Both engines: per-pixel lighting of meshes (src/native/XOpenGLDrvEX/EXPixelLight.h, EXPixelLight_GLSL.h): options PixelLighting,
    PixelWrap, PixelFill, PixelHemisphere, PixelHighlight, PixelIndirect; the shader option OPT_PixelLit; each lit mesh draw's lights
    in its parameters. 227's XOpenGLDrv is built differently (EDITS_227).
  * 227: relief and reflections as 469's XOpenGLDrv draws them (see RELIEF below); BumpIntensity (config, live, 0 to 3, default 1)
    is the relief's strength (the menus' Relief); a change
    of it alone skips XOpenGL's full reset (src/native/XOpenGLDrvEX/EXRelief.h). 469's XOpenGLDrv has it from tools/patch_xopengl.py.

Each anchor must match exactly once (an SDK or patch_xopengl.py change that moves one fails loudly).
"""
import glob
import os
import sys

NAME = "XOpenGLDrvEX"
RENAMES = [                                        # (old, new, in how many places at least)
    ("IMPLEMENT_PACKAGE(XOpenGLDrv)", f"IMPLEMENT_PACKAGE({NAME})", 1),
    ("CLASS_Config, XOpenGLDrv)", f"CLASS_Config, {NAME})", 1),
    ('TEXT("XOpenGLDrv.XOpenGLRenderDevice")', f'TEXT("{NAME}.XOpenGLRenderDevice")', 0),
]

PROP = '\tnew(GetClass(), TEXT("SpecularIntensity"), RF_Public)UFloatProperty(CPP_PROPERTY(SpecularIntensity), TEXT("Options"), CPF_Config);\n'
# the options, both engines
MEMBERS = ("\tBITFIELD PixelLighting;     // EX: meshes lit per pixel (EXPixelLight.h)\n"
           "\tFLOAT PixelWrap;            // EX: how far a light reaches round a form (0 = the engine's curve)\n"
           "\tFLOAT PixelFill;            // EX: the share of each light that every side gets\n"
           "\tFLOAT PixelHemisphere;      // EX: the ambient light from above against from below (0 = flat)\n"
           "\tFLOAT PixelHighlight;       // EX: the engine's mesh highlight (1 = the engine's)\n"
           "\tFLOAT PixelIndirect;        // EX: indirect light: the darkest a lit mesh gets, in the colour of the lights reaching it (0 = off)\n")
PROPS = ('\tnew(GetClass(), TEXT("PixelLighting"), RF_Public)UBoolProperty(CPP_PROPERTY(PixelLighting), TEXT("Options"), CPF_Config);\n'
         + "".join(f'\tnew(GetClass(), TEXT("{n}"), RF_Public)UFloatProperty(CPP_PROPERTY({n}), TEXT("Options"), CPF_Config);\n' for n in ("PixelWrap", "PixelFill", "PixelHemisphere", "PixelHighlight", "PixelIndirect")))
DEFAULTS = "\tPixelLighting = 1;\n\tPixelWrap = 0.8f;\n\tPixelFill = 0.15f;\n\tPixelHemisphere = 0.175f;\n\tPixelHighlight = 0.3f;\n\tPixelIndirect = 0.15f;\n"
LOCK = ("\t{\n\t\textern void EXPixelLightFrame(UBOOL On);      // DrawGouraud.cpp (EXPixelLight.h)\n"
        "\t\tPixelWrap = Clamp(PixelWrap, 0.0f, 1.0f); PixelFill = Clamp(PixelFill, 0.0f, 0.5f); PixelHemisphere = Clamp(PixelHemisphere, 0.0f, 0.5f); PixelHighlight = Clamp(PixelHighlight, 0.0f, 2.0f); PixelIndirect = Clamp(PixelIndirect, 0.0f, 1.0f);\n"
        "\t\tEXPixelLightFrame(PixelLighting);\n\t}\n")
EDITS_469 = {
    "Inc/XOpenGL.h": [
        ("\tFLOAT SpecularIntensity;", MEMBERS + "\tFLOAT SpecularIntensity;"),
        ("\t\t\tOPT_Selected\t\t\t= 0x040000\n", "\t\t\tOPT_Selected\t\t\t= 0x040000,\n\t\t\tOPT_PixelLit\t\t\t= 0x080000  // EX: lights per pixel\n"),
        ("\t\tglm::vec4 NabLightW[2];        // NAB: their brightness\n\t};\n\tstatic const ShaderProgram::DrawCallParameterInfo DrawGouraudParametersInfo[];",
         "\t\tglm::vec4 NabLightW[2];        // NAB: their brightness\n"
         "\t\tglm::vec4 EXLights[8];         // EX: the actor's lights (camera space, 1/radius); their number in Padding1\n"
         "\t\tglm::vec4 EXLightC[8];         // EX: their colours\n"
         "\t\tglm::vec4 EXUp;                // EX: the world's up in camera space\n"
         "\t\tglm::vec4 EXParams;            // EX: wrap, hemisphere, highlight, fill\n"
         "\t};\n\tstatic const ShaderProgram::DrawCallParameterInfo DrawGouraudParametersInfo[];"),
    ],
    "Src/XOpenGL.cpp": [
        (PROP, PROP + PROPS),
        ("\tBumpIntensity = 1.0f;\n", "\tBumpIntensity = 1.0f;\n" + DEFAULTS),
        ("\tcheck(LockCount == 0);\n\t++LockCount;\n", "\tcheck(LockCount == 0);\n\t++LockCount;\n" + LOCK),
    ],
    "Src/ShaderProgram.cpp": [("\tADD_OPTION(OPT_Selected)\n", "\tADD_OPTION(OPT_Selected)\n\tADD_OPTION(OPT_PixelLit)\n")],
    "Src/DrawGouraud.cpp": [
        ('#include "XOpenGL.h"\n', '#include "XOpenGL.h"\n#include "EXPixelLight.h"\n'),
        ("\tNabUpdateFog(Frame);\n\tif (DistanceFogMode >= 0)\n\t\tOptions |= ShaderOptions::OPT_DistanceFog;\n\tif (BumpMaps && Frame->Mirror >= 0.f && NabMeshBump(Info, PolyFlags))\n",
         "\tNabUpdateFog(Frame);\n\tif (DistanceFogMode >= 0)\n\t\tOptions |= ShaderOptions::OPT_DistanceFog;\n"
         "\tconst UBOOL EXLit = EXPixelLitNow() && !HitTesting();      // EX: this mesh's vertices carry the ambient light only\n"
         "\tif (EXLit)\n\t\tOptions |= ShaderOptions::OPT_PixelLit;\n"
         "\tif (BumpMaps && Frame->Mirror >= 0.f && NabMeshBump(Info, PolyFlags))\n"),
        ("\tDrawCallParams->MiscInfo = glm::vec4(0.f, 0.f, 0.f, 0.f);\n\tDrawCallParams->Padding0 = 0;\n",
         "\tDrawCallParams->MiscInfo = glm::vec4(0.f, 0.f, 0.f, 0.f);\n\tDrawCallParams->Padding0 = 0;\n"
         "\tDrawCallParams->Padding1 = 0;\n\tDrawCallParams->Padding2 = 0;\n"
         "\tif (EXLit)\n\t{\n"
         "\t\tDrawCallParams->Padding2 = EXDrawFlags(PolyFlags);\n"
         "\t\tDrawCallParams->Padding1 = EXGatherLights(GNabBatchC, GNabBatchR, (FLOAT(*)[4])DrawCallParams->EXLights, (FLOAT(*)[4])DrawCallParams->EXLightC);\n"
         "\t\tDrawCallParams->EXUp = glm::vec4(Frame->Coords.XAxis.Z, Frame->Coords.YAxis.Z, Frame->Coords.ZAxis.Z, PixelIndirect);\n"
         "\t\tDrawCallParams->EXParams = glm::vec4(PixelWrap, PixelHemisphere, EXHighlight(PixelHighlight), PixelFill);\n\t}\n"
         "\tEXTraceDraw(EXLit, DrawCallParams->Padding1, Info.Texture, PolyFlags);\n"),
        # the batch's bounding sphere for every pixel-lit mesh, not only for those with a material
        ("\tif (BumpMaps && Info.Texture && Info.Texture->BumpMap && NumPts > 0)\n\t{\n\t\tFVector Mn = Pts[0].Point,",
         "\tif (((BumpMaps && Info.Texture && Info.Texture->BumpMap) || EXPixelLitNow()) && NumPts > 0)\n\t{\n\t\tFVector Mn = Pts[0].Point,"),
    ],
    "Src/DrawGouraud_GLSL.cpp": [
        ('#include "XOpenGL.h"\n', '#include "XOpenGL.h"\n#include "EXPixelLight_GLSL.h"\n'),
        ('    {"vec4", "NabLightW", 2},\n', '    {"vec4", "NabLightW", 2},\n    {"vec4", "EXLights", 8},\n    {"vec4", "EXLightC", 8},\n    {"vec4", "EXUp", 0},\n    {"vec4", "EXParams", 0},\n'),
        ("#else\n  LightColor = In.LightColor;\n#endif\n", "#else\n  LightColor = In.LightColor;\n#endif\n)\";\n    Out << EXPixelLightGLSL;\n    Out << R\"(\n"),
    ],
}
# 227 (227k's XOpenGLDrv, after tools/patch_xopengl227.py): the same lighting, in 227's own structure. Its gouraud shader is
# specialised per draw (ShaderCompilationOptions; OPT_PixelLit a per-draw option like OPT_HasBumpMap), its normals go up only in a
# pass that needs them (bNeedNormalsThisPass: also with PixelLighting), the lights' count is the parameters' Padding1 (227's Dummy0),
# and the lights are gathered around the actor's lit vertices (EXActorSphere). 227's shader cache gets a file of its own and a salt
# from the fork's shader code, so neither XOpenGLDrv's cache nor an older fork's is loaded.
# 227: relief and reflections as XOpenGLDrv's on 469 (tools/patch_xopengl.py: "Relief and per-material reflections, normalised over
# the lights"), in 227's own light loops. 227 added its bump lighting on top of the surface (ambient + diffuse + highlight of every
# light in NormalLightRadius), so the relief was faint at the reach the materials set (Unreal Gold and KHG: 40% of each light's
# radius) and the surfaces washed out at a longer one. Here every light within its whole radius (WorldLightRadius) gets a weight
# w = its brightness x a smooth (1 - d/R)^2 falloff (sunlight: its brightness); relief = sum w (N.L - Nflat.L) / max(sum w Nflat.L,
# sum w / 2): the relative change of the diffuse light the normal map makes, which multiplies the surface's colour (0.4 to 1.6), so
# the brightness stays. BumpIntensity (the menus' Relief) scales it; 0 = flat. Reflections: Blinn-Phong lobes with the material's
# gloss (the normal map's Diffuse x 16), strength (Specular) and metal (1 - Alpha), weighted the same way and lit by the surface's
# light (the light map, a mesh's light), tinted by the colour for metals. BumpIntensity is a uniform in FrameState, uploaded when it
# changes as the gamma is, so a change shows at once and no shader is rebuilt. The shader cache key has the word "relief469":
# change it when this GLSL changes. Meshes get their normal map's material in EXMat (the draw's parameters).
# The normal: the materials' maps (NabNrm, docs/MATERIALS.md) hold x in alpha and y in green, exactly as 469 reads them
# (flat = 128/130), and an approximate full normal in red/green/blue for 227's stock decode; their red is x again, so where red and
# alpha agree the exact pair is used, as on 469. Other normal maps (alpha unrelated to red) keep 227's rgb * 2 - 1.
EX_NORMAL = ("vec4 EXNrm = %s; vec3 TextureNormal = normalize(EXNrm.rgb * 2.0 - 1.0); "
             "if (abs(EXNrm.a - EXNrm.r) < 0.08) { vec2 EXXY = (EXNrm.ag * 255.0 - vec2(128.0, 130.0)) / 127.0; "
             "TextureNormal = vec3(EXXY, sqrt(max(1.0 - dot(EXXY, EXXY), 0.0))); } // EX")
EX_REACH = ("        NormalLightRadius = LightData2[i].w * 64.0;\n",
            "        NormalLightRadius = LightData2[i].w * 64.0;\n"
            "      NormalLightRadius = max(NormalLightRadius, LightData4[i].x); // EX: the light's whole reach (WorldLightRadius)\n")
EX_DECL = ("    vec3 BumpColor;\n    vec3 TotalBumpColor = vec3(0.0, 0.0, 0.0);\n",
           "    vec3 BumpColor;\n    vec3 TotalBumpColor = vec3(0.0, 0.0, 0.0);\n"
           "    vec4 EXMat = @MAT@;   // EX: Diffuse (gloss / 16), Specular, Alpha (1 - metal)\n"
           "    float EXSpecK = EXMat.y, EXGloss = max(EXMat.x * 16.0, 1.0), EXMetal = clamp(1.0 - EXMat.z, 0.0, 1.0), EXSpecL = 0.0;\n")
EX_SUM = ("      TotalBumpColor += (ambient + diffuse + specular) * attenuation;\n",
          "      float EXW = dot(CurrentLightColor, vec3(0.3333)) * (bSunlight ? 1.0 : pow(max(1.0 - dist / NormalLightRadius, 0.0), 2.0)); // EX\n"
          "      float EXFlat = max(TangentlightDir.z, 0.0);\n"
          "      TotalBumpColor += vec3(EXW * (diff - EXFlat), EXW * EXFlat, EXW);\n"
          "#if !OPT_IsUnlit\n"
          "      if (EXSpecK > 0.0)\n"
          "        EXSpecL += EXW * EXFlat * pow(max(dot(TextureNormal, halfwayDir), 0.0), EXGloss) * diff;\n"
          "#endif\n")
EX_APPLY = ("    TotalColor += vec4(clamp(TotalBumpColor, 0.0, 1.0), 1.0);\n",
            "    {\n"
            "      float EXRelief = TotalBumpColor.x / max(max(TotalBumpColor.y, 0.5 * TotalBumpColor.z), 0.0001);\n"
            "      float EXLum = dot(@BASE@.rgb, vec3(0.299, 0.587, 0.114));\n"
            "      vec3 EXTint = mix(vec3(1.0), @BASE@.rgb / max(max(@BASE@.r, max(@BASE@.g, @BASE@.b)), 0.05), EXMetal);\n"
            "      float EXMask = mix(clamp(0.35 + 1.3 * EXLum, 0.0, 1.2), 1.0, EXMetal);\n"
            "      EXSpec = vec3(EXSpecK * EXSpecL / max(TotalBumpColor.y, 0.0001)) * EXTint * EXMask;\n"
            "      TotalColor.rgb *= clamp(1.0 + EXRelief * BumpIntensity, 0.4, 1.6);\n"
            "@AFTER@"
            "    }\n")


def ex_shader(mat, base, after):
    return [EX_REACH, (EX_DECL[0], EX_DECL[1].replace("@MAT@", mat)), EX_SUM,
            (EX_APPLY[0], EX_APPLY[1].replace("@BASE@", base).replace("@AFTER@", after))]
EDITS_227 = {
    "Inc/XOpenGL.h": [
        ("\tBITFIELD BumpMaps;\n", "\tBITFIELD BumpMaps;\n" + MEMBERS + "\tFLOAT BumpIntensity;        // EX: the relief's strength (1 = stock)\n"),
        ("\tUBOOL StoredOneXBlending;\n", "\tUBOOL StoredOneXBlending;\n\tFLOAT StoredBumpIntensity;      // EX\n"),
        ("\t\tglm::float32 YScale;", "\t\tglm::float32 BumpIntensity;\t// EX: the relief (std140: three floats of padding after it)\n\t\tglm::float32 EXPad0, EXPad1, EXPad2;\n\t\tglm::float32 YScale;"),
        ("\t\t\tOPT_RuntimeTextureLayers = 0x20000000\n", "\t\t\tOPT_RuntimeTextureLayers = 0x20000000,\n\t\t\tOPT_PixelLit = 0x40000000           // EX: lights per pixel\n"),
        ("\t\tglm::uint32 DrawFlags;\n\t\tglm::uint32 Dummy0;\n\t\tglm::uint32 Dummy1;\n\t\tglm::uint32 Dummy2;\n\t};\n\tstatic const ShaderProgram::DrawCallParameterInfo DrawGouraudParametersInfo[];\n\tstatic_assert(sizeof(DrawGouraudParameters) == 112,",
         "\t\tglm::uint32 DrawFlags;\n\t\tglm::uint32 Padding1;          // EX: the number of EXLights (227's Dummy0)\n\t\tglm::uint32 Padding2;          // EX: flags (EXDrawFlags; 227's Dummy1)\n\t\tglm::uint32 Dummy2;\n"
         "\t\tglm::vec4 EXLights[8];         // EX: the actor's lights (camera space, 1/radius)\n"
         "\t\tglm::vec4 EXLightC[8];         // EX: their colours, w MinLightDot\n"
         "\t\tglm::vec4 EXUp;                // EX: the world's up in camera space, w indirect\n"
         "\t\tglm::vec4 EXParams;            // EX: wrap, hemisphere, highlight, fill\n"
         "\t\tglm::vec4 EXMat;               // EX: the normal map's material: Diffuse (gloss / 16), Specular, Alpha (1 - metal)\n"
         "\t};\n\tstatic const ShaderProgram::DrawCallParameterInfo DrawGouraudParametersInfo[];\n\tstatic_assert(sizeof(DrawGouraudParameters) == 112 + 304,"),
    ],
    "Src/XOpenGL.cpp": [
        ('\tnew(GetClass(), TEXT("BumpMaps"), RF_Public)UBoolProperty(CPP_PROPERTY(BumpMaps), TEXT("Options"), CPF_Config);\n',
         '\tnew(GetClass(), TEXT("BumpMaps"), RF_Public)UBoolProperty(CPP_PROPERTY(BumpMaps), TEXT("Options"), CPF_Config);\n' + PROPS
         + '\tnew(GetClass(), TEXT("BumpIntensity"), RF_Public)UFloatProperty(CPP_PROPERTY(BumpIntensity), TEXT("Options"), CPF_Config);\n'),
        ("\tBumpMaps = 1;\n\tGammaMultiplier", "\tBumpMaps = 1;\n" + DEFAULTS + "\tBumpIntensity = 1.0f;\n\tGammaMultiplier"),
        ('#include "EXConfig.h"\n', '#include "EXConfig.h"\n#include "EXRelief.h"\n'),
        ('\tdebugf(NAME_DevGraphics, TEXT("XOpenGL: PostEditChange"));\n',
         '\tdebugf(NAME_DevGraphics, TEXT("XOpenGL: PostEditChange"));\n'
         '\tif (EXOnlyReliefChanged(this))      // EX: the relief alone: no shaders recompiled, no textures dropped (EXRelief.h)\n\t\treturn;\n'),
        ("StoredOneXBlending != OneXBlending || StoredActorXBlending != ActorXBlending\n",
         "StoredOneXBlending != OneXBlending || StoredActorXBlending != ActorXBlending || StoredBumpIntensity != BumpIntensity\n"),
        ("\tFrameState->LightMapIntensity = OneXBlending ? 2.f : 4.f;\n",
         "\tFrameState->LightMapIntensity = OneXBlending ? 2.f : 4.f;\n"
         "\tBumpIntensity = Clamp(BumpIntensity, 0.0f, 3.0f); StoredBumpIntensity = BumpIntensity;      // EX\n"
         "\tFrameState->BumpIntensity = BumpIntensity; FrameState->EXPad0 = FrameState->EXPad1 = FrameState->EXPad2 = 0.f;\n"),
        ("\tcheck(LockCount == 0);\n\t++LockCount;\n", "\tcheck(LockCount == 0);\n\t++LockCount;\n" + LOCK),
        ("GouraudShader->bNeedNormalsThisPass = BumpMaps || (GIsEditor", "GouraudShader->bNeedNormalsThisPass = BumpMaps || PixelLighting || (GIsEditor"),
        ("\t\tEXPixelLightFrame(PixelLighting);\n\t}\n",      # (after LOCK) the options' first copy, so even the first change of the relief is free
         "\t\tEXPixelLightFrame(PixelLighting);\n\t}\n\t{\n\t\tstatic UBOOL EXReliefBase = 0;\n\t\tif (!EXReliefBase)\n\t\t\tEXReliefBase = 1, EXOnlyReliefChanged(this);\n\t}\n"),
    ],
    "Src/ShaderProgram.cpp": [
        ("    ADD_OPTION(OPT_RuntimeTextureLayers)\n", "    ADD_OPTION(OPT_RuntimeTextureLayers)\n    ADD_OPTION(OPT_PixelLit)\n"),
        ('#include "XOpenGL.h"\n', '#include "XOpenGL.h"\n#include "EXPixelLight_GLSL.h"\n'
         'static INT EXShaderSalt() { DWORD H = 2166136261u; for (const char* C = EXPixelLightGLSL; *C; C++) H = (H ^ (BYTE)*C) * 16777619u; return (INT)(H & 0x7fffffff); }\n'),
        ('FString::Printf(TEXT(" v%d"), ShaderCacheLayoutVersion);', 'FString::Printf(TEXT(" v%d EX %d relief469"), ShaderCacheLayoutVersion, EXShaderSalt());'),
        ("  float LightColorIntensity;\n  float YScale;\n", "  float LightColorIntensity;\n  float BumpIntensity;\n  float EXPad0;\n  float EXPad1;\n  float EXPad2;\n  float YScale;\n"),
        ('CreateFileWriter(TEXT("XOpenGLShaderCache.dat"))', 'CreateFileWriter(TEXT("XOpenGLDrvEXShaderCache.dat"))'),
        ('CreateFileReader(TEXT("XOpenGLShaderCache.dat"))', 'CreateFileReader(TEXT("XOpenGLDrvEXShaderCache.dat"))'),
    ],
    "Src/DrawGouraud.cpp": [
        ("\tif (Info.Texture && Info.Texture->BumpMap && BumpMaps && !NabPlainView(Frame, Info.Texture->BumpMap))\n\t{\n"
         "\t\tSetTextureHelper(this, BumpMapIndex, Info.Texture->BumpMap, Frame, Shader->BumpMapInfo, DrawCallParams->TexHandles, DrawFlags, ShaderDrawFlags::DF_BumpMap);\n",
         "\tDrawCallParams->EXMat = glm::vec4(0.f, 0.f, 0.f, 0.f);\n"
         "\tif (Info.Texture && Info.Texture->BumpMap && BumpMaps && !NabPlainView(Frame, Info.Texture->BumpMap))\n\t{\n"
         "\t\tSetTextureHelper(this, BumpMapIndex, Info.Texture->BumpMap, Frame, Shader->BumpMapInfo, DrawCallParams->TexHandles, DrawFlags, ShaderDrawFlags::DF_BumpMap);\n"
         "\t\tconst UTexture* EXB = Info.Texture->BumpMap;      // EX: its material, as DrawComplex's BumpMapInfo\n"
         "\t\tDrawCallParams->EXMat = glm::vec4(EXB->Diffuse > 0.f ? EXB->Diffuse : 1.f, EXB->Specular, EXB->Alpha > 0.f ? EXB->Alpha : 1.f, 0.f);\n"),
        ('#include "XOpenGL.h"\n', '#include "XOpenGL.h"\n#include "EXPixelLight.h"\n'),
        ("\tDWORD NextPolyFlags = GetPolyFlagsAndDrawFlags(PolyFlags, DrawFlags, FALSE);\n",
         "\tDWORD NextPolyFlags = GetPolyFlagsAndDrawFlags(PolyFlags, DrawFlags, FALSE);\n"
         "\t// EX: this mesh's vertices carry the ambient light only (not the polygons 227's Light leaves alone or lights its own way)\n"
         "\tconst UBOOL EXLit = EXPixelLitNow() && !HitTesting() && !(PolyFlags & (PF_Unlit | PF_Modulated | PF_AlphaBlend | PF_OccluderPoly));\n"),
        ("\t\tShaderCompilationOptions::OPT_IsTranslucent | ShaderCompilationOptions::OPT_IsUnlit;\n",
         "\t\tShaderCompilationOptions::OPT_IsTranslucent | ShaderCompilationOptions::OPT_IsUnlit | ShaderCompilationOptions::OPT_PixelLit;\n"),
        ("\t\t(HasBumpMapPtr ? ShaderCompilationOptions::OPT_HasBumpMap : 0);\n",
         "\t\t(HasBumpMapPtr ? ShaderCompilationOptions::OPT_HasBumpMap : 0) |\n\t\t(EXLit ? ShaderCompilationOptions::OPT_PixelLit : 0);\n"),
        ("\t\tif (DrawFlags & ShaderDrawFlags::DF_Unlit)\n\t\t\tRequiredOptions.SetOption(ShaderCompilationOptions::OPT_IsUnlit);\n",
         "\t\tif (DrawFlags & ShaderDrawFlags::DF_Unlit)\n\t\t\tRequiredOptions.SetOption(ShaderCompilationOptions::OPT_IsUnlit);\n"
         "\t\tif (EXLit)\n\t\t\tRequiredOptions.SetOption(ShaderCompilationOptions::OPT_PixelLit);\n"),
        ("\tDrawCallParams->DrawFlags = DrawFlags;\n",
         "\tDrawCallParams->DrawFlags = DrawFlags;\n"
         "\tDrawCallParams->Padding1 = 0;\n\tDrawCallParams->Padding2 = 0;\n"
         "\tif (EXLit)\n\t{\n"
         "\t\tDrawCallParams->Padding2 = EXDrawFlags(PolyFlags);\n"
         "\t\tFVector EXC(0.f, 0.f, 0.f); FLOAT EXR = 0.f; EXActorSphere(EXC, EXR);\n"
         "\t\tDrawCallParams->Padding1 = EXGatherLights(EXC, EXR, (FLOAT(*)[4])DrawCallParams->EXLights, (FLOAT(*)[4])DrawCallParams->EXLightC);\n"
         "\t\tDrawCallParams->EXUp = glm::vec4(Frame->Coords.XAxis.Z, Frame->Coords.YAxis.Z, Frame->Coords.ZAxis.Z, PixelIndirect);\n"
         "\t\tDrawCallParams->EXParams = glm::vec4(PixelWrap, PixelHemisphere, EXHighlight(PixelHighlight), PixelFill);\n\t}\n"
         "\tEXTraceDraw(EXLit, DrawCallParams->Padding1, Info.Texture, PolyFlags);\n"),
    ],
    "Src/DrawGouraud_GLSL.cpp": [
        ('#include "XOpenGL.h"\n', '#include "XOpenGL.h"\n#include "EXPixelLight_GLSL.h"\n'),
        ('    {"uint", "DrawFlags", 0},\n    {"uint", "Dummy0", 0},\n    {"uint", "Dummy1", 0},\n    {"uint", "Dummy2", 0},\n',
         '    {"uint", "DrawFlags", 0},\n    {"uint", "Padding1", 0},\n    {"uint", "Padding2", 0},\n    {"uint", "Dummy2", 0},\n'
         '    {"vec4", "EXLights", 8},\n    {"vec4", "EXLightC", 8},\n    {"vec4", "EXUp", 0},\n    {"vec4", "EXParams", 0},\n    {"vec4", "EXMat", 0},\n'),
        ("#else\n  LightColor = In.LightColor;\n#endif\n", "#else\n  LightColor = In.LightColor;\n#endif\n)\";\n    Out << EXPixelLightGLSL;\n    Out << R\"(\n"),
        ("    vec3 TextureNormal = GetTexel(GetTexHandleHelper(DrawID, BumpMapIndex), TMUBumpMap, In.TexCoords).rgb * 2.0 - 1.0;\n",
         "    " + EX_NORMAL % "GetTexel(GetTexHandleHelper(DrawID, BumpMapIndex), TMUBumpMap, In.TexCoords)" + "\n"),
        ("  vec4 TotalColor = vec4(0.0, 0.0, 0.0, 0.0);\n", "  vec4 TotalColor = vec4(0.0, 0.0, 0.0, 0.0);\n  vec3 EXSpec = vec3(0.0); // EX\n"),
    ] + ex_shader("GetEXMat(DrawID)", "Color", "      TotalColor.rgb += EXSpec * LightColor.rgb * (1.0 - In.FogColor.a);\n"),
    "Src/DrawComplex_GLSL.cpp": [
        ("    vec3 TextureNormal = normalize(GetTexel(GetTexHandleHelper(vDrawID, BumpMapIndex), TMUBumpMap, texCoords).rgb * 2.0 - 1.0);",
         "    " + EX_NORMAL % "GetTexel(GetTexHandleHelper(vDrawID, BumpMapIndex), TMUBumpMap, texCoords)"),
        ("\t// BumpMap (Normal Map)\n", "  vec3 EXSpec = vec3(0.0); // EX\n\t// BumpMap (Normal Map)\n"),
        ("#if !OPT_IsModulated\n  TotalColor = TotalColor * LightColor;\n#endif\n",
         "#if !OPT_IsModulated\n  TotalColor = TotalColor * LightColor;\n  TotalColor.rgb += EXSpec * LightColor.rgb; // EX: the reflections, lit by the light map\n#endif\n"),
    ] + ex_shader("GetBumpMapInfo(vDrawID)", "TotalColor", ""),
}
# Both engines: the fork starts from the game's XOpenGLDrv settings when it has none of its own (src/native/XOpenGLDrvEX/EXConfig.h)
COMMON = {
    "Src/XOpenGL.cpp": [
        ('#include "XOpenGL.h"\n', '#include "XOpenGL.h"\n#include "EXConfig.h"\n'),
        ("\tguard(UXOpenGLRenderDevice::Init);\n", "\tguard(UXOpenGLRenderDevice::Init);\n\tEXInheritConfig(this);\n"),
    ],
}
EDITS = {"469": EDITS_469, "227": EDITS_227}


def main(a):
    if len(a) != 2 or a[0] not in EDITS:
        print(__doc__)
        return 2
    engine, root = a
    files = sorted(glob.glob(os.path.join(root, "Src", "*.cpp")) + glob.glob(os.path.join(root, "Inc", "XOpenGL*.h")))
    text = {p: open(p, encoding="latin-1", newline="").read() for p in files}
    for old, new, least in RENAMES:
        n = 0
        for p in files:
            n += text[p].count(old)
            text[p] = text[p].replace(old, new)
        if n < least:
            sys.exit(f"rename: {old!r} found {n} times (expected at least {least})")
    todo = {}
    for table in (COMMON, EDITS[engine]):
        for rel, edits in table.items():
            todo.setdefault(rel, []).extend(edits)
    for rel, edits in todo.items():
        p = os.path.join(root, rel)
        s = text[p]
        crlf = "\r\n" in s
        for old, new in edits:
            if crlf:
                old, new = old.replace("\n", "\r\n"), new.replace("\n", "\r\n")
            if s.count(old) != 1:
                sys.exit(f"{rel}: anchor found {s.count(old)} times (expected 1):\n{old[:100]}")
            s = s.replace(old, new)
        text[p] = s
    for p in files:
        open(p, "w", encoding="latin-1", newline="").write(text[p])
    print("patched", root, f"({NAME}, {engine})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
