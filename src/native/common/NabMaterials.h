// The materials layer's renderer-side inputs, shared by NabGpuDrv (GPU path) and SoftDrv (software path). Include after the Engine SDK
// headers. The data comes from the NabCompat native (744, see src/native/NabCompat): each listed texture's BumpMap is a DXT5nm normal map
// (tools/bcn.py: x in alpha, y in green, flat = (128, 130)) whose Specular / Diffuse / Alpha carry reflection strength, gloss/16 and
// 1 - metal. Shading follows the patched XOpenGLDrv (tools/patch_xopengl.py): relief and highlights from the level's static lights,
// weighted by brightness x (1 - d/R)^2, so the result does not depend on how many lights reach a surface.
#ifndef NAB_MATERIALS_H
#define NAB_MATERIALS_H

#include <vector>
#include <unordered_map>
#include "NabTexDecode.h"

struct FNabLight { FVector Pos; FLOAT Radius; FLOAT R, G, B, Lum; UBOOL Sun; };          // world space; Radius = the engine's reach
struct FNabLightSel { FVector Pos; FLOAT Radius, R, G, B, Lum, W; INT Index; };           // camera space, chosen for one surface

#if ENGINE_VERSION == 227
# define NAB_HSV(H, S, V) FPlane::GetHSV(H, S, V)
#else
# define NAB_HSV(H, S, V) FGetHSV(H, S, V)
#endif

// A normal map of the materials layer, by its package: NAB's NabNrm<K> (.) and Unreal Gold's NabNrm_<texture package>
// (tools/gen_materials.py). Other bump maps (a mapper's own) are drawn as the engine's XOpenGLDrv draws them.
static inline UBOOL NabIsMaterialMap(UObject* Bump)
{
	UObject* O = Bump; while (O && O->GetOuter()) O = O->GetOuter();
	return O && appStrnicmp(O->GetName(), TEXT("NabNrm"), 6) == 0;
}

// Material values carried on the normal map (see above).
struct FNabMaterial { FLOAT Spec, Gloss, Metal; };
static inline FNabMaterial NabMaterialOf(const UTexture* Bump)
{
	FNabMaterial M;
	M.Spec = Bump->Specular; M.Gloss = Max(Bump->Diffuse > 0.f ? Bump->Diffuse * 16.f : 16.f, 1.f); M.Metal = Clamp(1.f - (Bump->Alpha > 0.f ? Bump->Alpha : 1.f), 0.f, 1.f);
	return M;
}

// The level's static lights (as XOpenGLDrv collects them: light-emitting, non-movable), refreshed when the level changes.
class FNabLights
{
public:
	std::vector<FNabLight> L;

	void Invalidate() { Level = NULL; CamFrame = NULL; }

	void Refresh(FSceneNode* Frame)
	{
		ULevel* Lv = Frame->Level;
		if (!Lv) { L.clear(); Level = NULL; return; }
		if (Lv == Level && Lv->Actors.Num() == NumActors) return;
		Level = Lv; NumActors = Lv->Actors.Num(); CamFrame = NULL;
		std::vector<FNabLight> Old; Old.swap(L);
		for (INT i = 0; i < Lv->Actors.Num(); i++)
		{
			AActor* A = Lv->Actors(i);
			if (!A || A->bDeleteMe || A->LightType == LT_None || A->LightRadius == 0 || A->LightBrightness == 0) continue;
			if (!A->bStatic && A->bMovable) continue;
			const FPlane C = NAB_HSV(A->LightHue, A->LightSaturation, A->LightBrightness);
			FNabLight N; N.Pos = A->Location; N.Radius = A->WorldLightRadius(); N.R = C.X; N.G = C.Y; N.B = C.Z;
			N.Lum = (C.X + C.Y + C.Z) * (1.f / 3.f);
#if ENGINE_VERSION == 227
			N.Sun = A->LightEffect == LE_Sunlight;                                  // reaches everything, undimmed
#else
			N.Sun = 0;                                                              // UT 469 has no sunlight effect (227 only)
#endif
			if (N.Lum > 0.f) L.push_back(N);
		}
		// The surface light sets index L: keep them while the list is the same (actors spawning do not change the static lights).
		UBOOL Same = Old.size() == L.size();
		for (size_t i = 0; Same && i < L.size(); i++) Same = Old[i].Pos == L[i].Pos && Old[i].Radius == L[i].Radius && Old[i].Lum == L[i].Lum && Old[i].R == L[i].R && Old[i].G == L[i].G && Old[i].B == L[i].B;
		if (!Same) { SurfSel.clear(); SurfModel = NULL; }
	}

	// Up to Max lights for a surface with centre C and unit normal Nrm (camera space, facing the viewer), strongest first.
	INT Select(FSceneNode* Frame, DWORD FrameId, const FVector& C, const FVector& Nrm, INT Max, FNabLightSel* Out)
	{
		if (CamFrame != Frame || CamFrameId != FrameId)                              // the lights in this scene node's camera space, once per frame
		{
			CamFrame = Frame; CamFrameId = FrameId; Cam.resize(L.size());
			for (size_t i = 0; i < L.size(); i++) Cam[i] = L[i].Pos.TransformPointBy(Frame->Coords);
		}
		INT n = 0;
		for (size_t i = 0; i < L.size(); i++)
		{
			const FNabLight& Li = L[i]; const FVector D = Cam[i] - C; const FLOAT d = D.Size();
			if (d < 1.f || (!Li.Sun && d >= Li.Radius)) continue;
			const FLOAT Inc = (D | Nrm) / d; if (Inc <= 0.f) continue;
			const FLOAT Fall = Li.Sun ? 1.f : Square(1.f - d / Li.Radius), W = Li.Lum * Fall * Inc;
			INT k = n < Max ? n++ : Max;                                                    // insertion into the sorted top list
			if (k == Max) { if (W <= Out[Max - 1].W) continue; k = Max - 1; }
			while (k > 0 && Out[k - 1].W < W) { Out[k] = Out[k - 1]; k--; }
			FNabLightSel& S = Out[k]; S.Pos = Cam[i]; S.Radius = Li.Sun ? -1.f : Li.Radius; S.R = Li.R; S.G = Li.G; S.B = Li.B; S.Lum = Li.Lum; S.W = W; S.Index = (INT)i;
		}
		return n;
	}

	// Up to Max lights that can reach a sphere (camera-space centre C, radius Rad), strongest at its centre first; no facing test
	// (meshes: the executor weighs each light by the vertex normal per pixel).
	INT SelectSphere(FSceneNode* Frame, DWORD FrameId, const FVector& C, FLOAT Rad, INT MaxN, FNabLightSel* Out)
	{
		if (CamFrame != Frame || CamFrameId != FrameId)
		{
			CamFrame = Frame; CamFrameId = FrameId; Cam.resize(L.size());
			for (size_t i = 0; i < L.size(); i++) Cam[i] = L[i].Pos.TransformPointBy(Frame->Coords);
		}
		INT n = 0;
		for (size_t i = 0; i < L.size(); i++)
		{
			const FNabLight& Li = L[i]; const FLOAT d = (Cam[i] - C).Size();
			if (!Li.Sun && d - Rad >= Li.Radius) continue;
			const FLOAT dc = Max<FLOAT>(d - Rad, 0.f), Fall = Li.Sun ? 1.f : Square(1.f - dc / Li.Radius), W = Li.Lum * Fall;
			INT k = n < MaxN ? n++ : MaxN;
			if (k == MaxN) { if (W <= Out[MaxN - 1].W) continue; k = MaxN - 1; }
			while (k > 0 && Out[k - 1].W < W) { Out[k] = Out[k - 1]; k--; }
			FNabLightSel& S = Out[k]; S.Pos = Cam[i]; S.Radius = Li.Sun ? -1.f : Li.Radius; S.R = Li.R; S.G = Li.G; S.B = Li.B; S.Lum = Li.Lum; S.W = W; S.Index = (INT)i;
		}
		return n;
	}

	// Up to MaxN (<= SURF_MAX) lights for the BSP surface that node iNode of the level's model belongs to, chosen once per level in
	// world space over the surface's whole extent (all its nodes, unclipped): the lights that can reach its bounding sphere and lie in
	// front of its plane (either side for two-sided surfaces), strongest first, weighed as Select at the sphere's nearest point. The
	// set does not depend on the view, so the relief does not jump as the camera moves (Select's centre is that of the polygons left
	// after clipping, which moves with the view and reorders the lights). -1: no such surface, or a mover's (the caller uses Select).
	enum { SURF_MAX = 8 };
	INT SelectSurface(FSceneNode* Frame, DWORD FrameId, INT iNode, INT MaxN, FNabLightSel* Out)
	{
		ULevel* Lv = Frame->Level; UModel* M = Lv ? Lv->Model : NULL;
		if (!M || iNode < 0 || iNode >= M->Nodes.Num()) return -1;
		const INT iSurf = M->Nodes(iNode).iSurf; if (iSurf < 0 || iSurf >= M->Surfs.Num()) return -1;
		const FBspSurf& Sf = M->Surfs(iSurf); if (Sf.Actor && Sf.Actor->IsMovingBrush()) return -1;
		if (SurfModel != M || (INT)SurfSel.size() != M->Surfs.Num()) BuildSurfaces(M);
		FSurfSel& S = SurfSel[iSurf];
		if (S.N < 0)
		{
			S.N = 0; if (S.Rad < 0.f || Sf.vNormal < 0 || Sf.vNormal >= M->Vectors.Num() || Sf.pBase < 0 || Sf.pBase >= M->Points.Num()) return -1;
			const FVector Nw = M->Vectors(Sf.vNormal), P0 = M->Points(Sf.pBase); const UBOOL Two = (Sf.PolyFlags & PF_TwoSided) != 0;
			FLOAT W[SURF_MAX];
			for (size_t i = 0; i < L.size(); i++)
			{
				const FNabLight& Li = L[i]; FLOAT Pd = (Li.Pos - P0) | Nw; if (Two) Pd = Abs(Pd);
				if (Pd <= 0.f) continue;
				const FLOAT d = (Li.Pos - S.C).Size(), dc = Max(d - S.Rad, 0.f);
				if (!Li.Sun && dc >= Li.Radius) continue;
				const FLOAT Fall = Li.Sun ? 1.f : Square(1.f - dc / Li.Radius), Wi = Li.Lum * Fall * Min(Pd / Max(dc, 1.f), 1.f);
				INT k = S.N < SURF_MAX ? S.N++ : SURF_MAX;
				if (k == SURF_MAX) { if (Wi <= W[SURF_MAX - 1]) continue; k = SURF_MAX - 1; }
				while (k > 0 && W[k - 1] < Wi) { W[k] = W[k - 1]; S.Idx[k] = S.Idx[k - 1]; k--; }
				W[k] = Wi; S.Idx[k] = (INT)i;
			}
			for (INT k = 0; k < S.N; k++) S.W[k] = W[k];
		}
		if (CamFrame != Frame || CamFrameId != FrameId)
		{
			CamFrame = Frame; CamFrameId = FrameId; Cam.resize(L.size());
			for (size_t i = 0; i < L.size(); i++) Cam[i] = L[i].Pos.TransformPointBy(Frame->Coords);
		}
		const INT n = Min<INT>(S.N, MaxN);
		for (INT k = 0; k < n; k++)
		{
			const FNabLight& Li = L[S.Idx[k]]; FNabLightSel& O = Out[k];
			O.Pos = Cam[S.Idx[k]]; O.Radius = Li.Sun ? -1.f : Li.Radius; O.R = Li.R; O.G = Li.G; O.B = Li.B; O.Lum = Li.Lum; O.W = S.W[k]; O.Index = S.Idx[k];
		}
		return n;
	}
	// The BSP surface a facet draws (its first polygon's node), -1 if none.
	static INT SurfaceOf(FSceneNode* Frame, const FSurfaceFacet& Facet)
	{
		UModel* M = Frame->Level ? Frame->Level->Model : NULL; const FSavedPoly* P = Facet.Polys;
		if (!M || !P || P->iNode < 0 || P->iNode >= M->Nodes.Num()) return -1;
		return M->Nodes(P->iNode).iSurf;
	}

private:
	ULevel* Level = NULL; INT NumActors = -1;
	FSceneNode* CamFrame = NULL; DWORD CamFrameId = 0; std::vector<FVector> Cam;
	struct FSurfSel { FVector C; FLOAT Rad; INT N; INT Idx[SURF_MAX]; FLOAT W[SURF_MAX]; };       // N < 0: not chosen yet; Rad < 0: no nodes
	std::vector<FSurfSel> SurfSel; UModel* SurfModel = NULL;
	void BuildSurfaces(UModel* M)                       // each surface's bounding sphere from its nodes' vertices (world space)
	{
		SurfModel = M; SurfSel.assign(M->Surfs.Num(), FSurfSel());
		std::vector<FVector> Lo(M->Surfs.Num(), FVector(1e30f, 1e30f, 1e30f)), Hi(M->Surfs.Num(), FVector(-1e30f, -1e30f, -1e30f));
		for (INT p = 0; p < 2; p++)
		{
			for (INT n = 0; n < M->Nodes.Num(); n++)
			{
				const FBspNode& Nd = M->Nodes(n); const INT s = Nd.iSurf;
				if (s < 0 || s >= M->Surfs.Num() || Nd.NumVertices < 3 || Nd.iVertPool < 0 || Nd.iVertPool + Nd.NumVertices > M->Verts.Num()) continue;
				for (INT v = 0; v < Nd.NumVertices; v++)
				{
					const INT pv = M->Verts(Nd.iVertPool + v).pVertex; if (pv < 0 || pv >= M->Points.Num()) continue;
					const FVector& P = M->Points(pv);
					if (p == 0) { Lo[s].X = Min(Lo[s].X, P.X); Lo[s].Y = Min(Lo[s].Y, P.Y); Lo[s].Z = Min(Lo[s].Z, P.Z); Hi[s].X = Max(Hi[s].X, P.X); Hi[s].Y = Max(Hi[s].Y, P.Y); Hi[s].Z = Max(Hi[s].Z, P.Z); }
					else SurfSel[s].Rad = Max(SurfSel[s].Rad, (P - SurfSel[s].C).Size());
				}
			}
			if (p == 0) for (size_t s = 0; s < SurfSel.size(); s++) { SurfSel[s].N = -1; SurfSel[s].Rad = Lo[s].X <= Hi[s].X ? 0.f : -1.f; SurfSel[s].C = (Lo[s] + Hi[s]) * 0.5f; }
		}
	}
};

// A surface's centre and viewer-facing unit normal from its facet (camera space).
static inline UBOOL NabFacetFrame(const FSurfaceFacet& Facet, FVector& C, FVector& N)
{
	const FSavedPoly* P = Facet.Polys; if (!P || P->NumPts < 3) return 0;
	C = FVector(0, 0, 0); for (INT i = 0; i < P->NumPts; i++) C += P->Pts[i]->Point; C /= (FLOAT)P->NumPts;
	N = (P->Pts[1]->Point - P->Pts[0]->Point) ^ (P->Pts[2]->Point - P->Pts[0]->Point);
	const FLOAT S = N.Size(); if (S < 1e-6f) return 0;
	N /= S; if ((N | C) > 0.f) N = -N;                                                      // the camera is at the origin
	return 1;
}

#if ENGINE_VERSION != 227
// Decoded normal-map planes for the software path: per mip, x and y as signed bytes (-127..127, flat = 0). Decoded once per normal map
// from its DXT5 CompMips (the palettised fallback the engine would hand a P8-only device has 5-6-5-quantised normals).
struct FNabBumpPlanes { std::vector<INT> USize, VSize; std::vector<std::vector<SBYTE>> X, Y; };
class FNabBumpCache
{
public:
	~FNabBumpCache() { Clear(); }
	void Clear() { for (auto& E : Entries) delete E.second; Entries.clear(); }
	const FNabBumpPlanes* Get(UTexture* Bump)
	{
		auto It = Entries.find(Bump); if (It != Entries.end()) return It->second;
		FNabBumpPlanes* P = NULL;
		if (Bump->bHasComp && Bump->CompMips.Num() && (Bump->CompFormat == TEXF_BC3))
		{
			P = new FNabBumpPlanes;
			std::vector<DWORD> Tmp;
			for (INT m = 0; m < Bump->CompMips.Num(); m++)
			{
				FMipmap& M = Bump->CompMips(m); M.DataArray.Load();
				const INT w = M.USize, h = M.VSize; if (w < 1 || h < 1 || M.DataArray.Num() < ((w + 3) / 4) * ((h + 3) / 4) * 16) break;
				Tmp.resize((size_t)w * h); DecodeBC(&M.DataArray(0), &Tmp[0], w, h, TEXF_BC3);
				P->USize.push_back(w); P->VSize.push_back(h); P->X.emplace_back((size_t)w * h); P->Y.emplace_back((size_t)w * h);
				std::vector<SBYTE>& X = P->X.back(); std::vector<SBYTE>& Y = P->Y.back();
				for (size_t i = 0; i < Tmp.size(); i++)
				{
					const INT x = (INT)(Tmp[i] >> 24) - 128, y = (INT)((Tmp[i] >> 8) & 255) - 130;
					X[i] = (SBYTE)Clamp(x, -127, 127); Y[i] = (SBYTE)Clamp(y, -127, 127);
				}
			}
			if (P->X.empty()) { delete P; P = NULL; }
		}
		Entries[Bump] = P;
		return P;
	}
private:
	std::unordered_map<UTexture*, FNabBumpPlanes*> Entries;
};
#endif

#endif
