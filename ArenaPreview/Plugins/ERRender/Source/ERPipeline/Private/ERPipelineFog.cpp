#include "ERPipelinePrivate.h"

// Stage 2, before post processing: grass sun -> froxel fog -> local scatter -> fog (with fog volumes) -> fur blur -> last-frame copy for water.

using namespace ERPipelineDetail;

void FERPipelineExtension::PrePostProcessPass_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View, const FPostProcessingInputs& Inputs)
{
	FERFrameState S;
	{
		FScopeLock Lock(&StateLock);
		S = State;
	}
	PollDumps();
	if (!Inputs.SceneTextures || !IsERView(View))
	{
		return;
	}
	Inputs.Validate();
	GlowTransBuilder = nullptr;
	GlowTrans = nullptr;
	FogTBuilder = nullptr;
	FogT = nullptr;
	if (S.bEnabled && S.bGlow && S.bGlowProxies)
	{
		// Glow v2: the ER glow proxies render into the After Motion Blur translucency; the engine composites it into scene colour
		// after motion blur, the tone map pass below removes it again and uses it as the GLOW source
		const FTranslucencyPassResources& TR = Inputs.TranslucencyViewResourcesMap.Get(ETranslucencyPass::TPT_TranslucencyAfterMotionBlur);
		if (TR.IsValid() && TR.ColorTexture.IsValid())
		{
			GlowTrans = TR.GetColorForRead(GraphBuilder);
			GlowTransRect = TR.ViewRect;
			GlowTransBuilder = &GraphBuilder;
		}
	}
	FRDGTextureRef SceneColor = (*Inputs.SceneTextures)->SceneColorTexture;
	if (!SceneColor)
	{
		return;
	}
	const FIntRect ViewRect = UE::FXRenderingUtils::GetRawViewRectUnsafe(View);
	if (!S.bEnabled)
	{
		if (!S.DumpRequest.IsEmpty())
		{
			EnqueueDump(GraphBuilder, View, SceneColor, ViewRect, S);
		}
		return;
	}
	if (S.DebugView != 0 || CVarERLightingAfterBasePass.GetValueOnRenderThread() == 0)	// debug views replace scene colour: run where they are visible
	{
		AddLightingPasses(GraphBuilder, View, SceneColor, ViewRect, S);
	}
	FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(View.GetFeatureLevel());
	FSceneTextureShaderParameters SceneTextures = CreateSceneTextureShaderParameters(GraphBuilder, View, ESceneTextureSetupMode::All);
	if (S.DebugView == 0 && SunBaseBuilder == &GraphBuilder && SunBase && SunBase->Desc.Extent == SceneColor->Desc.Extent
		&& (CVarERGrassSun.GetValueOnRenderThread() != 0 || CVarERSunAO.GetValueOnRenderThread() != 0))
	{
		// EM-001 11-21 grass sun: UE's sun on grass = scene colour - SunBase; ERSSAO.usf GrassSunPS rescales it to ER's wrap lobe
		RDG_EVENT_SCOPE(GraphBuilder, "ERGrassSun");
		FRDGTextureRef Copy = GraphBuilder.CreateTexture(SceneColor->Desc, TEXT("ER.GrassSunSceneCopy"));
		AddCopyTexturePass(GraphBuilder, SceneColor, Copy);
		FERGrassSunParameters* P = GraphBuilder.AllocParameters<FERGrassSunParameters>();
		P->View = View.ViewUniformBuffer;
		P->SceneTextures = SceneTextures;
		P->SunBaseTexture = SunBase;
		P->SceneColorCopyTexture = Copy;
		P->ERSSAOTexture = (SunAO && SunAO->Desc.Extent == SceneColor->Desc.Extent) ? SunAO : GSystemTextures.GetWhiteDummy(GraphBuilder);
		P->bUseSSAO = (S.bUseSSAO && SunAO) ? 1 : 0;
		P->bSunAOAll = CVarERSunAO.GetValueOnRenderThread() != 0 ? 1 : 0;
		P->bGrassSun = CVarERGrassSun.GetValueOnRenderThread() != 0 ? 1 : 0;
		P->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ELoad);
		FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("GrassSun"), TShaderMapRef<FERGrassSunPS>(ShaderMap), P, ViewRect);
	}
	SunBaseBuilder = nullptr;
	SunBase = nullptr;
	SunAO = nullptr;
	const FEREnvSnapshot* Data = (S.bUseRegionData && RegionData.IsValid() && RegionData->bReady) ? RegionData.Get() : nullptr;

	const bool bFogDebug = (S.DebugView >= 10 && S.DebugView <= 12) || S.DebugView == 15;	// 15: FogLocalLights
	const bool bFogDebugPerPixel = CVarERFogPerPixel.GetValueOnRenderThread() != 0;
	if ((S.bFog && (S.DebugView == 0 || bFogDebug)))
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_Fog);
		FERFogPS::FParameters* F = GraphBuilder.AllocParameters<FERFogPS::FParameters>();
		F->View = View.ViewUniformBuffer;
		F->SceneTextures = SceneTextures;
		F->FogG = S.FogG; F->FogA = S.FogA; F->FogB = S.FogB; F->FogStart = S.FogStart; F->FogFar = S.FogFar; F->FogEnd = S.FogEnd;
		F->FogAmb = S.FogAmb; F->FogDir = S.FogDir; F->FogOpp = S.FogOpp; F->FogSunDirGame = S.FogSunDirGame;
		F->K = S.K;
		F->NumSteps = S.FogShadowSteps;
		F->DebugView = S.DebugView;
		// Erdtree pixels (glow stencil) stay unfogged as in the ER overworld (WE-001), unless bGlowStencilFog (LD-004 dungeons)
		F->GlowStencil = (S.bGlow && !S.bGlowStencilFog) ? S.GlowStencil : 0;
		F->WaterStencil = CVarERWaterStencil.GetValueOnRenderThread();	// EM-001: distant sea, custom depth
		FRHITexture* ShadowTex = (S.FogShadowResource && S.FogShadowResource->GetRenderTargetTexture()) ? S.FogShadowResource->GetRenderTargetTexture() : nullptr;
		F->bShadow = ShadowTex ? 1 : 0;
		F->TranslatedWorldToShadow = FMatrix44f(FTranslationMatrix(-View.ViewMatrices.GetPreViewTranslation()) * S.WorldToShadow);
		F->ShadowBias = S.FogShadowBias;
		F->ShadowDepth = ShadowTex ? ShadowTex : GBlackTexture->TextureRHI.GetReference();
		F->ShadowSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		F->FogAmbStart = S.FogAmbStart >= 0 ? S.FogAmbStart : S.FogStart;
		{
			// injected volumes (MaxInjectingDepth > 0 with a height map) whose box comes within their injecting depth: nearest 4
			const FVector CamUE = View.ViewMatrices.GetViewOrigin();
			F->CamER = FVector3f(CamUE.X / 100.0, CamUE.Z / 100.0, -CamUE.Y / 100.0);
			F->TimeS = CVarERFogTime.GetValueOnRenderThread() >= 0.0f ? CVarERFogTime.GetValueOnRenderThread() : (View.Family ? (float)FMath::Fmod(View.Family->Time.GetWorldTimeSeconds(), 3600.0) : 0.0f);
			TArray<TPair<double, int32>, TInlineAllocator<8>> Inj;
			if (Data && S.bFogVolumes && Data->FVNoiseTex.IsValid())
			{
				TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_FogInjected);
				for (int32 k = 0; k < Data->FogVolumes.Num(); ++k)
				{
					const FERFogVolume& FV = Data->FogVolumes[k];
					if (!FV.MapGroup.IsEmpty() && S.DisabledMapGroups.Contains(FV.MapGroup)) continue;	// SOW map presence
					if (FV.Data[13].Z <= 0 || !FV.HeightMap || !FV.HeightMap->TextureReferenceRHI)
					{
						continue;
					}
					// EM-001 F1 (dungeon volume only inside, or up to 300 m above, one of its rooms) is off by default since 2026-11-25:
					// it switched the whole dungeon's fog off when the camera left the room boxes' footprint by a few centimetres (three
					// camera pairs 0.7-3.6 m apart, Work/EnvBug20261125). Map presence above already keeps dungeon volumes out of the overworld.
					if (FV.GateBoxes.Num() > 0 && CVarERFogRoomGate.GetValueOnRenderThread() != 0)
					{
						if (!FV.IsInGate(CamUE, 30000.0)) continue;	// PF-004: grid lookup, same test as the former full scan
					}
					FBox Bx(FV.CornersUE, 8);
					const double D = FMath::Sqrt(Bx.ComputeSquaredDistanceToPoint(CamUE)) / 100.0;
					if (D <= FV.Data[13].Z)
					{
						Inj.Add({ D, k });
					}
				}
				Inj.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
			}
			F->NumInj = FMath::Min(Inj.Num(), 8);	// LD-004: ER injects all volumes within their injecting depth (m16 main-1: 7)
			FRHITexture* HM[8];
			for (FRHITexture*& H : HM)
			{
				H = GBlackTexture->TextureRHI;
			}
			for (int32 i = 0; i < F->NumInj; ++i)
			{
				const FERFogVolume& FV = Data->FogVolumes[Inj[i].Value];
				for (int32 r = 0; r < 14; ++r)
				{
					F->InjData[i * 14 + r] = FV.Data[r];
				}
				HM[i] = FV.HeightMap->TextureReferenceRHI.GetReference();
			}
			F->InjHM0 = HM[0]; F->InjHM1 = HM[1]; F->InjHM2 = HM[2]; F->InjHM3 = HM[3];
			F->InjHM4 = HM[4]; F->InjHM5 = HM[5]; F->InjHM6 = HM[6]; F->InjHM7 = HM[7];
			F->NoiseTexture = (Data && Data->FVNoiseTex.IsValid()) ? Data->FVNoiseTex.GetReference() : GBlackVolumeTexture->TextureRHI.GetReference();
			F->EdgeTexture = (Data && Data->FVEdgeTex.IsValid()) ? Data->FVEdgeTex.GetReference() : GWhiteTexture->TextureRHI.GetReference();
			F->WrapLinear = TStaticSamplerState<SF_Trilinear, AM_Wrap, AM_Wrap, AM_Wrap>::GetRHI();
			F->ClampLinear = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		}
		F->bFroxel = 0;
		F->FroxelTexture = GSystemTextures.GetBlackDummy(GraphBuilder);
		F->NumFogLights = 0;
		F->bFogLocal = 0;
		F->FogLocalG = CVarERFogLocalG.GetValueOnRenderThread();
		F->ExposureTexture = LastExposure.IsValid() ? GraphBuilder.RegisterExternalTexture(LastExposure) : GSystemTextures.GetBlackDummy(GraphBuilder);
		F->bHasExposure = LastExposure.IsValid() ? 1 : 0;
		F->FallbackS = 10.0f;
		F->FogLocalSource = GSystemTextures.GetBlackDummy(GraphBuilder);
		F->FogLocalTexture = GSystemTextures.GetBlackDummy(GraphBuilder);
		// PF-002 R2-7: the froxel grid only exists for injected fog volumes (the guard had lost its braces and covered only the line
		// above, so the 144x88x37 grid ran every frame even with none in range; r.ERRender.FogPerPixel was ineffective too)
		if ((F->NumInj > 0 || CVarERPerfFroxelAlways.GetValueOnRenderThread() != 0) && !bFogDebugPerPixel)
		{
			// ER integrates the injected fog per froxel (g_InScatterTex 144 x 88 x 38) and interpolates it per pixel: same here, so the
			// density noise is as soft as ER's (per-pixel evaluation turned it into grain, LD-004 2026-10-08)
			const FIntPoint FroxelSize(144, 88 * 37);
			FRDGTextureRef Froxel = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(FroxelSize, PF_FloatRGBA, FClearValueBinding::Black,
				TexCreate_RenderTargetable | TexCreate_ShaderResource | TexCreate_UAV), TEXT("ER.FogFroxels"));
			FERFogPS::FParameters* Fx = GraphBuilder.AllocParameters<FERFogPS::FParameters>();
			*Fx = *F;
			Fx->RenderTargets = FRenderTargetBindingSlots();
			if (CVarERPerfFroxelCS.GetValueOnRenderThread() != 0)
			{
				// PF-002: one march per froxel column instead of one per froxel (same values, ~1/18 of the ALU)
				FERFogFroxelCS::FParameters* C = GraphBuilder.AllocParameters<FERFogFroxelCS::FParameters>();
				C->View = F->View;
				C->FogG = F->FogG; C->FogA = F->FogA; C->FogB = F->FogB; C->FogStart = F->FogStart;
				C->FogAmb = F->FogAmb; C->FogDir = F->FogDir; C->FogOpp = F->FogOpp; C->FogSunDirGame = F->FogSunDirGame;
				C->bShadow = F->bShadow; C->TranslatedWorldToShadow = F->TranslatedWorldToShadow; C->ShadowBias = F->ShadowBias;
				C->ShadowDepth = F->ShadowDepth; C->ShadowSampler = F->ShadowSampler;
				C->FogAmbStart = F->FogAmbStart; C->NumInj = F->NumInj;
				for (int32 i = 0; i < 8 * 14; ++i)
				{
					C->InjData[i] = F->InjData[i];
				}
				C->CamER = F->CamER; C->TimeS = F->TimeS;
				C->NoiseTexture = F->NoiseTexture; C->EdgeTexture = F->EdgeTexture;
				C->InjHM0 = F->InjHM0; C->InjHM1 = F->InjHM1; C->InjHM2 = F->InjHM2; C->InjHM3 = F->InjHM3;
				C->InjHM4 = F->InjHM4; C->InjHM5 = F->InjHM5; C->InjHM6 = F->InjHM6; C->InjHM7 = F->InjHM7;
				C->WrapLinear = F->WrapLinear; C->ClampLinear = F->ClampLinear;
				C->FroxelOut = GraphBuilder.CreateUAV(Froxel);
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ERFogFroxels"), TShaderMapRef<FERFogFroxelCS>(ShaderMap), C,
					FIntVector(FMath::DivideAndRoundUp(144, 8), FMath::DivideAndRoundUp(88, 8), 1));
			}
			else
			{
				Fx->RenderTargets[0] = FRenderTargetBinding(Froxel, ERenderTargetLoadAction::ENoAction);
				FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERFogFroxels"), TShaderMapRef<FERFogFroxelPS>(ShaderMap), Fx,
					FIntRect(FIntPoint::ZeroValue, FroxelSize));
			}
			FRDGTextureRef FroxelB = GraphBuilder.CreateTexture(Froxel->Desc, TEXT("ER.FogFroxelsBlur"));
			FERFogPS::FParameters* Fb = GraphBuilder.AllocParameters<FERFogPS::FParameters>();
			*Fb = *Fx;
			Fb->FroxelTexture = Froxel;
			Fb->RenderTargets[0] = FRenderTargetBinding(FroxelB, ERenderTargetLoadAction::ENoAction);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERFogFroxelBlur"), TShaderMapRef<FERFogFroxelBlurPS>(ShaderMap), Fb,
				FIntRect(FIntPoint::ZeroValue, FroxelSize));
			F->FroxelTexture = FroxelB;
			F->bFroxel = 1;
		}
		if (Data && S.bLocalLights && CVarERFogLocalLights.GetValueOnRenderThread() != 0)
		{
			// LD-004 ER local lights in the fog: the lights the surface pass shows (room mask, max distance, range) that have a fog
			// colour and touch the frustum, nearest first, at most r.ERRender.FogLocalMax (ER: 40)
			const FVector Cam = View.ViewMatrices.GetViewOrigin();
			const FVector PVT = View.ViewMatrices.GetPreViewTranslation();
			const uint32 RoomKey = View.State ? View.GetViewKey() : 0;
			const int32* RoomPtr = ViewRoom.Find(RoomKey);
			const FERRoomRegion* RoomRegion = (RoomPtr && Data->RoomRegions.IsValidIndex(*RoomPtr)) ? &Data->RoomRegions[*RoomPtr] : nullptr;
			const double MaxDistCm = S.LocalLightMaxDistance * 100.0;
			TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_FogLights);
			TArray<TPair<double, int32>, TInlineAllocator<64>> FogL;
			for (int32 i = 0; i < Data->Lights.Num(); ++i)
			{
				const FERLocalLight& L = Data->Lights[i];
				if (!L.MapGroup.IsEmpty() && S.DisabledMapGroups.Contains(L.MapGroup)) continue;	// SOW map presence
				if (L.Fog.IsNearlyZero() || L.InvR2 <= 0)
				{
					continue;
				}
				if (RoomRegion && L.bHasMask)
				{
					bool bAny = false;
					for (int32 w = 0; w < 8; ++w)
					{
						bAny |= (L.Mask[w] & RoomRegion->Mask[w]) != 0;
					}
					if (!bAny)
					{
						continue;
					}
				}
				if (L.MaxDist > 0 && FVector::Dist(Cam, L.DistOrigin) > L.MaxDist)
				{
					continue;
				}
				const double R = 100.0 / FMath::Sqrt(L.InvR2);	// cm
				const double D = FVector::Dist(L.PositionUE, Cam);
				if (D - R > MaxDistCm || !View.ViewFrustum.IntersectSphere(L.PositionUE, R))
				{
					continue;
				}
				FogL.Add({ D, i });
			}
			FogL.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
			const int32 N = FMath::Min(FogL.Num(), FMath::Clamp(CVarERFogLocalMax.GetValueOnRenderThread(), 0, 48));
			for (int32 n = 0; n < N; ++n)
			{
				const FERLocalLight& L = Data->Lights[FogL[n].Value];
				const float Flags = (L.bCompensated ? 1.0f : 0.0f) + (L.bSpot ? 2.0f : 0.0f);
				F->FogLightData[n * 5 + 0] = FVector4f(FVector3f(L.PositionUE + PVT), L.InvR2);
				F->FogLightData[n * 5 + 1] = FVector4f(L.Fog, L.Size);
				F->FogLightData[n * 5 + 2] = FVector4f(L.Axis, Flags);
				F->FogLightData[n * 5 + 3] = FVector4f(L.Right * L.SpotScale.X, 0.0f);
				F->FogLightData[n * 5 + 4] = FVector4f(L.Up * L.SpotScale.Y, 0.0f);
			}
			F->NumFogLights = N;
			if (N > 0)
			{
				RDG_EVENT_SCOPE(GraphBuilder, "ERFogLocalLights");
				const FIntPoint SrcSize(144, 88 * 36);
				const FIntPoint AccSize(144, 88 * 37);
				FRDGTextureRef Src = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(SrcSize, PF_A32B32G32R32F, FClearValueBinding::Black,
					TexCreate_RenderTargetable | TexCreate_ShaderResource), TEXT("ER.FogLocalSource"));
				FERFogPS::FParameters* Ps = GraphBuilder.AllocParameters<FERFogPS::FParameters>();
				*Ps = *F;
				Ps->RenderTargets = FRenderTargetBindingSlots();
				Ps->RenderTargets[0] = FRenderTargetBinding(Src, ERenderTargetLoadAction::ENoAction);
				FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERFogLocalSource"),
					TShaderMapRef<FERFogLocalSourcePS>(ShaderMap), Ps, FIntRect(FIntPoint::ZeroValue, SrcSize));
				FRDGTextureRef Acc = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(AccSize, PF_FloatRGBA, FClearValueBinding::Black,
					TexCreate_RenderTargetable | TexCreate_ShaderResource), TEXT("ER.FogLocal"));
				FERFogPS::FParameters* Pi = GraphBuilder.AllocParameters<FERFogPS::FParameters>();
				*Pi = *Ps;
				Pi->FogLocalSource = Src;
				Pi->RenderTargets[0] = FRenderTargetBinding(Acc, ERenderTargetLoadAction::ENoAction);
				FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERFogLocalIntegrate"),
					TShaderMapRef<FERFogLocalIntegratePS>(ShaderMap), Pi, FIntRect(FIntPoint::ZeroValue, AccSize));
				F->FogLocalTexture = Acc;
				F->bFogLocal = 1;
			}
		}
		F->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ELoad);
		const bool bWriteT = S.bGlowStencilFog && S.bGlow && !bFogDebug;
		if (bWriteT)
		{
			FogT = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(SceneColor->Desc.Extent, PF_R16F, FClearValueBinding::White,
				TexCreate_RenderTargetable | TexCreate_ShaderResource), TEXT("ER.FogT"));
			AddClearRenderTargetPass(GraphBuilder, FogT, FLinearColor::White);
			FogTRect = ViewRect;
			FogTBuilder = &GraphBuilder;
			F->RenderTargets[1] = FRenderTargetBinding(FogT, ERenderTargetLoadAction::ELoad);
		}
		FERFogPS::FPermutationDomain FogPerm;
		FogPerm.Set<FERFogPS::FWriteT>(bWriteT);
		FRHIBlendState* FogBlend = bFogDebug ? TStaticBlendState<>::GetRHI()
			: (bWriteT ? TStaticBlendState<CW_RGB, BO_Add, BF_One, BF_SourceAlpha, BO_Add, BF_Zero, BF_One, CW_RED, BO_Add, BF_One, BF_Zero>::GetRHI()
				: TStaticBlendState<CW_RGB, BO_Add, BF_One, BF_SourceAlpha>::GetRHI());
		FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERFog"), TShaderMapRef<FERFogPS>(ShaderMap, FogPerm), F, ViewRect, FogBlend);
	}
	if (Data && S.bFog && S.bFogVolumes && S.DebugView == 0 && Data->FogVolumes.Num() > 0 && Data->FVNoiseTex.IsValid())
	{
		RDG_EVENT_SCOPE(GraphBuilder, "ERFogVolumes");
		TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_FogVolumes);
		const FVector CamUE = View.ViewMatrices.GetViewOrigin();
		const FVector FwdUE = View.GetViewDirection();
		const FVector CamER(CamUE.X / 100.0, CamUE.Z / 100.0, -CamUE.Y / 100.0);
		const FVector FwdER(FwdUE.X, FwdUE.Z, -FwdUE.Y);
		const FMatrix ViewProj = View.ViewMatrices.GetWorldToClip();
		// visible volumes, back to front by view z of the centre (ER sort)
		TArray<TPair<double, int32>, TInlineAllocator<8>> Order;
		for (int32 k = 0; k < Data->FogVolumes.Num(); ++k)
		{
			const FERFogVolume& FV = Data->FogVolumes[k];
			if (!FV.MapGroup.IsEmpty() && S.DisabledMapGroups.Contains(FV.MapGroup)) continue;	// SOW map presence
			if (FV.Data[13].Z > 0)
			{
				continue;	// injected into ERFog (WE-002), not ray-marched
			}
			FERRegion B;
			for (int32 c = 0; c < 8; ++c) B.CornersUE[c] = FV.CornersUE[c];
			if (ProjectBox(B, ViewProj, ViewRect).Area() <= 0) continue;
			Order.Add({ FVector::DotProduct(FV.CenterER - CamER, FwdER), k });
		}
		Order.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& Bb) { return A.Key > Bb.Key; });
		if (Order.Num() > 0)
		{
			const FIntPoint Half((ViewRect.Width() + 1) / 2, (ViewRect.Height() + 1) / 2);
			FRDGTextureRef HalfFog = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(Half, PF_FloatRGBA, FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource), TEXT("ER.FogVolumes.Half"));
			FRDGTextureRef HalfZ = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(Half, PF_R32_FLOAT, FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource), TEXT("ER.FogVolumes.HalfZ"));
			auto Make = [&]() {
				FERFogVolumeParameters* P = GraphBuilder.AllocParameters<FERFogVolumeParameters>();
				P->View = View.ViewUniformBuffer; P->SceneTextures = SceneTextures;
				P->NumVolumes = FMath::Min(Order.Num(), 4);
				for (int32 i = 0; i < P->NumVolumes; ++i)
				{
					const FERFogVolume& FV = Data->FogVolumes[Order[i].Value];
					const FVector L = FV.InvWorld.TransformPosition(CamER);
					const bool bInside = FMath::Abs(L.X) <= 1 && FMath::Abs(L.Y) <= 1 && FMath::Abs(L.Z) <= 1;
					for (int32 r = 0; r < 14; ++r) P->VolumeData[i * 14 + r] = FV.Data[r];
					// LD-004: ER lights a volume without Light Overwrite with the CURRENT row's fog colours and fog light each frame
					// (m15 upper/lower: same volumes, cyan vs warm); the import baked the base row at noon. Overwrite volumes
					// (injection = opposite = 0) keep their own fixed colour.
					if (S.bFogVolumesFollowArea && !(FVector3f(FV.Data[7]).IsNearlyZero() && FVector3f(FV.Data[8]).IsNearlyZero()))
					{
						P->VolumeData[i * 14 + 7] = FVector4f(S.FogDir, FV.Data[7].W);
						P->VolumeData[i * 14 + 8] = FVector4f(S.FogOpp, FV.Data[8].W);
						P->VolumeData[i * 14 + 9] = FVector4f(S.FogSunDirGame, FV.Data[9].W);
						P->VolumeData[i * 14 + 10] = FVector4f(S.FogAmb, FV.Data[10].W);
					}
					P->VolumeData[i * 14 + 13].Z = bInside ? 1.0f : 0.0f;
				}
				P->CamPosER = FVector3f(CamER); P->CamFwdER = FVector3f(FwdER);
				P->NearClipM = 0.1f;
				P->TimeS = CVarERFogTime.GetValueOnRenderThread() >= 0.0f ? CVarERFogTime.GetValueOnRenderThread() : (View.Family ? (float)FMath::Fmod(View.Family->Time.GetWorldTimeSeconds(), 3600.0) : 0.0f);
				P->K = S.K;
				P->HalfSize = FVector2f(Half.X, Half.Y); P->ViewMin = ViewRect.Min;
				P->NoiseTexture = Data->FVNoiseTex; P->EdgeTexture = Data->FVEdgeTex; P->DitherTexture = Data->FVDitherTex;
				P->WrapLinear = TStaticSamplerState<SF_Trilinear, AM_Wrap, AM_Wrap, AM_Wrap>::GetRHI();
				P->HalfFog = GSystemTextures.GetBlackDummy(GraphBuilder); P->HalfViewZ = GSystemTextures.GetBlackDummy(GraphBuilder);
				return P;
			};
			{
				FERFogVolumeParameters* P = Make();
				P->RenderTargets[0] = FRenderTargetBinding(HalfFog, ERenderTargetLoadAction::ENoAction);
				P->RenderTargets[1] = FRenderTargetBinding(HalfZ, ERenderTargetLoadAction::ENoAction);
				FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Half"), TShaderMapRef<FERFogVolumeHalfPS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Half));
			}
			{
				FERFogVolumeParameters* P = Make();
				P->HalfFog = HalfFog; P->HalfViewZ = HalfZ;
				P->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ELoad);
				FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Composite"), TShaderMapRef<FERFogVolumeCompositePS>(ShaderMap), P, ViewRect,
					TStaticBlendState<CW_RGB, BO_Add, BF_One, BF_SourceAlpha>::GetRHI());
			}
		}
	}
	if (S.bFurBlur && S.DebugView == 0 && ViewRect.Width() > 8 && ViewRect.Height() > 8)
	{
		// LD-004 ER FurBlur (motion-blur chain 1, furblur/README.md section 9 option A), before TSR like ER's chain 1 before TempAA
		RDG_EVENT_SCOPE(GraphBuilder, "ERFurBlur");
		const FIntPoint VS = ViewRect.Size();
		const FIntPoint Half((VS.X + 1) / 2, (VS.Y + 1) / 2), Tile((Half.X + 1) / 2, (Half.Y + 1) / 2);
		auto NewTex = [&](FIntPoint Sz, const TCHAR* Name) {
			return GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(Sz, PF_FloatRGBA, FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource), Name);
		};
		FRDGTextureRef Pack = NewTex(Half, TEXT("ER.Fur.Pack")), TileA = NewTex(Tile, TEXT("ER.Fur.TileA")), TileB = NewTex(Tile, TEXT("ER.Fur.TileB"));
		const FIntPoint Ext = SceneColor->Desc.Extent;
		auto Make = [&](FRDGTextureRef Target) {
			FERFurParameters* P = GraphBuilder.AllocParameters<FERFurParameters>();
			P->View = View.ViewUniformBuffer; P->SceneTextures = SceneTextures;
			P->SourceTexture = GSystemTextures.GetBlackDummy(GraphBuilder); P->PackTexture = GSystemTextures.GetBlackDummy(GraphBuilder);
			P->TileTexture = GSystemTextures.GetBlackDummy(GraphBuilder);
			P->PointSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
			P->LinearSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
			P->ViewMin = FVector2f(ViewRect.Min); P->ViewSize = FVector2f(VS);
			P->BufferInvSize = FVector2f(1.0f / Ext.X, 1.0f / Ext.Y);
			P->HalfSize = FVector2f(Half); P->TileSize = FVector2f(Tile);
			P->FurStencil = S.FurBlurStencil;
			P->PivotTW = FVector3f(S.FurBlurPivot + View.ViewMatrices.GetPreViewTranslation());
			P->FurLen = S.FurBlurLengthCm; P->FurWeights = S.FurBlurWeights;
			P->DilateAxis = FIntPoint(1, 0);
			P->RenderTargets[0] = FRenderTargetBinding(Target, ERenderTargetLoadAction::ENoAction);
			return P;
		};
		{
			FERFurParameters* P = Make(Pack);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Pack"), TShaderMapRef<FERFurPackPS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Half));
		}
		{
			FERFurParameters* P = Make(TileA); P->PackTexture = Pack;
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("DownSample"), TShaderMapRef<FERFurDownPS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Tile));
		}
		{
			FERFurParameters* P = Make(TileB); P->TileTexture = TileA; P->DilateAxis = FIntPoint(1, 0);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("DilateX"), TShaderMapRef<FERFurDilatePS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Tile));
		}
		{
			FERFurParameters* P = Make(TileA); P->TileTexture = TileB; P->DilateAxis = FIntPoint(0, 1);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("DilateY"), TShaderMapRef<FERFurDilatePS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Tile));
		}
		{
			FRDGTextureDesc Desc = SceneColor->Desc;
			Desc.Flags = TexCreate_ShaderResource | TexCreate_RenderTargetable;
			FRDGTextureRef Src = GraphBuilder.CreateTexture(Desc, TEXT("ER.Fur.SceneCopy"));
			AddCopyTexturePass(GraphBuilder, SceneColor, Src);
			FERFurParameters* P = Make(SceneColor); P->SourceTexture = Src; P->PackTexture = Pack; P->TileTexture = TileA;
			P->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ELoad);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Reconstruct"), TShaderMapRef<FERFurReconstructPS>(ShaderMap), P, ViewRect,
				TStaticBlendState<CW_RGB>::GetRHI());
		}
	}
	for (FTextureRenderTargetResource* PrevRes : { S.RLRPrevResource, S.InlandRLRPrevResource })	// sea, inland water (EM-001 11-19)
	if (PrevRes && S.DebugView == 0 && ViewRect.Width() > 8 && ViewRect.Height() > 8)
	{
		// EM-001 11-18: ER SampleColor1PS (frame end, after the water, volumetric fog and fog volumes): linear scene colour (pre-exposure
		// undone, UE units) scaled into RT_ER_RLRPrev; the water RLR ray march samples it next frame at the reprojected hit
		FRHITexture* PrevRHI = PrevRes->GetRenderTargetTexture();
		if (PrevRHI)
		{
			FRDGTextureRef PrevTex = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(PrevRHI, TEXT("ER.RLRPrev")));
			const FIntPoint TS = PrevTex->Desc.Extent, Ext = SceneColor->Desc.Extent;
			FERRLRPrevPS::FParameters* P = GraphBuilder.AllocParameters<FERRLRPrevPS::FParameters>();
			P->PrevSceneColor = SceneColor;
			P->PrevSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
			P->PrevUVMin = FVector2f(float(ViewRect.Min.X) / Ext.X, float(ViewRect.Min.Y) / Ext.Y);
			P->PrevUVSize = FVector2f(float(ViewRect.Width()) / Ext.X, float(ViewRect.Height()) / Ext.Y);
			P->PrevInvTarget = FVector2f(1.0f / TS.X, 1.0f / TS.Y);
			P->PrevInvPreExposure = 1.0f / FMath::Max(static_cast<const FViewInfo&>(View).PreExposure, 1e-6f);
			P->RenderTargets[0] = FRenderTargetBinding(PrevTex, ERenderTargetLoadAction::ENoAction);
			FGlobalShaderMap* PrevMap = GetGlobalShaderMap(View.GetFeatureLevel());
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, PrevMap, RDG_EVENT_NAME("ERRLRPrev"), TShaderMapRef<FERRLRPrevPS>(PrevMap), P, FIntRect(FIntPoint::ZeroValue, TS));
		}
	}
	if (!S.DumpRequest.IsEmpty())
	{
		EnqueueDump(GraphBuilder, View, SceneColor, ViewRect, S);
	}
}
