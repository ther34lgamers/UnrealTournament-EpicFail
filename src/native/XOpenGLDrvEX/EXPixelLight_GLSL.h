// XOpenGLDrvEX: the mesh fragment shader's per-pixel lighting (EXPixelLight.h; docs/RENDERERS.md). Put into the shader right
// after "LightColor = In.LightColor" by tools/patch_xopenglex.py: LightColor comes in as the zone's ambient light (the hook left the
// lights out) and goes out as the pixel's light, so fog, detail textures and the materials' relief and reflections follow as before.
//
// Per light, the engine's own formula with the soft curve of docs/MESHLIGHT.md, D the way to the light, d its length, c = N.D / d - m
// (m: 227's MinLightDot, the zone's LightNormalMinAng, in the light colour's alpha; 0 on 469):
//     diffuse   = (1 - F) x K(W) x max( 0, (c + 1 + W)^2 - 1.5 ) + F x K(50) x ((c + 51)^2 - 1.5)
//                 W = PixelWrap, F = PixelFill, K(x) = 2.5 / ((2 + x)^2 - 1.5); W 0 and F 0: the engine's curve
//     highlight = s > 0 ? min( s^2 x 6 / (|P|^2 d^2), 1 ) : 0,  s = (D - 2 (N.D) N) . P     (the light mirrored in the pixel's plane)
//                 227 (flag 2): s = (L - 2 (N.L) N - P) . P, L the light's place (its Light mirrors the place in the plane through the eye);
//                 flag 1 (227's two-sided polygons): |N.D| in c
//                 the engine's term peaks at 6 where the mirrored light meets the eye; per vertex that peak is averaged over the triangles,
//                 per pixel it showed whole, as a shine on faces (Jadzia in CM01a_SW): capped at 1 per light
//     light    += colour x (1 - d / radius) x (diffuse + PixelHighlight x highlight)
// Ambient: x (1 + PixelHemisphere x N.up): more from above, less from below, the same on average.
// Indirect light (PixelIndirect, I): light bounced off the surroundings, in the colour of the lights reaching the pixel (each light's
// colour x its falloff, summed; none in reach: the nearest light's; no lights: the ambient's). A soft floor on brightness Y (luminance)
// below 2 I: adds tint x I x (1 - Y / 2I)^2, the tint being that colour scaled to luminance 1 (at most 2 per channel). An unlit pixel
// gets I, one at I gets 1.25 I, from 2 I on nothing changes: only the dark parts are lifted, the shading keeps a gradient, and every
// hue lifts the same brightness. (The first form took the nearest light's hue per channel: a dim deep-blue fill light nearest to
// Sisko in CM06_SW_Capture lifted almost nothing but blue, while the Vorta beside a white light was lifted plainly.)
// Above 0.75 the light is eased towards 1 (0.75 + 0.25 (1 - exp(-4 (L - 0.75))), the same slope at 0.75) instead of cut off at 1:
// cut off, the light on a face lit by several lights went flat where it passed 1, a burned patch with a sharp edge that read as shine
// (Jadzia in CM05_Kira: three white lights and a red one close by); per vertex the engine's cut is smeared over the triangles.
// EXParams: x wrap, y hemisphere, z highlight, w fill. EXUp: the world's up in camera space, w indirect. EXLights: xyz camera space, w 1/radius.
// Padding1: the number of lights; Padding2: flags (1 two-sided, 2 227's highlight).
#ifndef EX_PIXEL_LIGHT_GLSL_H
#define EX_PIXEL_LIGHT_GLSL_H
#if ENGINE_VERSION==227
#define EX_GLSL_INDEX "#define EX_I(x) uint(x)\n"     // 227's parameter accessors take a uint index, 469's an int
#else
#define EX_GLSL_INDEX "#define EX_I(x) (x)\n"
#endif
static const char* EXPixelLightGLSL = EX_GLSL_INDEX R"(
#if OPT_PixelLit
  {
    vec3 ExN = In.Normals.xyz;
    float ExNN = dot(ExN, ExN);
    if (ExNN > 0.01)
      ExN *= inversesqrt(ExNN);
    else
    {
      ExN = normalize(cross(dFdx(In.Coords), dFdy(In.Coords)));
      if (dot(ExN, In.Coords) > 0.0) ExN = -ExN;
    }
    vec4 ExP = GetEXParams(DrawID);
    float ExK = (1.0 - ExP.w) * 2.5 / ((2.0 + ExP.x) * (2.0 + ExP.x) - 1.5);
    float ExKF = ExP.w * 2.5 / (52.0 * 52.0 - 1.5);
    vec4 ExUp = GetEXUp(DrawID);
    vec3 ExLit = In.LightColor.rgb * (1.0 + ExP.y * dot(ExN, ExUp.xyz));
    float ExNearD = 1e30;
    vec3 ExNearC = vec3(0.0), ExReachC = vec3(0.0);
    float ExPP = max(dot(In.Coords, In.Coords), 0.0001);
    int ExCount = int(GetPadding1(DrawID)), ExFlags = int(GetPadding2(DrawID));
    for (int i = 0; i < ExCount; ++i)
    {
      vec4 ExL = GetEXLights(DrawID, EX_I(i));
      vec3 ExD = ExL.xyz - In.Coords;
      float ExDD = max(dot(ExD, ExD), 0.0001), Exd = sqrt(ExDD);
      float ExFall = 1.0 - Exd * ExL.w;
      if (Exd < ExNearD)
      {
        ExNearD = Exd;
        ExNearC = GetEXLightC(DrawID, EX_I(i)).rgb;
      }
      if (ExFall <= 0.0)
        continue;
      ExReachC += GetEXLightC(DrawID, EX_I(i)).rgb * ExFall;
      float ExND = dot(ExN, ExD);
      float ExC = ((ExFlags & 1) != 0 ? abs(ExND) : ExND) / Exd - GetEXLightC(DrawID, EX_I(i)).a, ExA = ExC + 1.0 + ExP.x;      // .a: the zone's MinLightDot (227; 469: 0)
      float ExV = ExK * max(ExA * ExA - 1.5, 0.0) + ExKF * ((ExC + 51.0) * (ExC + 51.0) - 1.5);
      float ExS = (ExFlags & 2) != 0 ? dot(ExL.xyz - 2.0 * dot(ExN, ExL.xyz) * ExN - In.Coords, In.Coords) : dot(ExD - 2.0 * ExND * ExN, In.Coords);
      if (ExS > 0.0)
        ExV += ExP.z * min(ExS * ExS * 6.0 / (ExPP * ExDD), 1.0);
      ExLit += GetEXLightC(DrawID, EX_I(i)).rgb * (ExFall * ExV);
    }
    const vec3 ExW3 = vec3(0.299, 0.587, 0.114);
    vec3 ExH = dot(ExReachC, ExW3) > 0.0001 ? ExReachC : (dot(ExNearC, ExW3) > 0.0001 ? ExNearC : In.LightColor.rgb);
    float ExHY = dot(ExH, ExW3);
    if (ExHY > 0.0001 && ExUp.w > 0.0)
    {
      float ExT = max(1.0 - dot(ExLit, ExW3) / (2.0 * ExUp.w), 0.0);
      ExLit += clamp(ExH / ExHY, 0.0, 2.0) * (ExUp.w * ExT * ExT);
    }
    vec3 ExOver = max(ExLit - vec3(0.75), vec3(0.0));
    LightColor.rgb = min(ExLit, vec3(0.75)) + 0.25 * (vec3(1.0) - exp(-ExOver * 4.0));
  }
#endif
)";
#endif
