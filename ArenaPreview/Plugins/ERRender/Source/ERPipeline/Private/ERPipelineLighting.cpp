#include "ERPipelinePrivate.h"

// Stage 1, after the base pass: SSAO -> region probes -> water IBL / SH -> ambient composite -> local lights.

using namespace ERPipelineDetail;

void FERPipelineExtension::PostRenderBasePassDeferred_RenderThread(FRDGBuilder& GraphBuilder, FSceneView& InView, const FRenderTargetBindingSlots& RenderTargets,
	TRDGUniformBufferRef<FSceneTextureUniformParameters> SceneTexturesUB)
{
	FERFrameState S;
	{
		FScopeLock Lock(&StateLock);
		S = State;
	}
	if (!S.bEnabled || S.DebugView != 0 || !IsERView(InView) || CVarERLightingAfterBasePass.GetValueOnRenderThread() == 0)
	{
		return;
	}
	FRDGTextureRef SceneColor = RenderTargets[0].GetTexture();
	if (!SceneColor)
	{
		return;
	}
	AddLightingPasses(GraphBuilder, InView, SceneColor, UE::FXRenderingUtils::GetRawViewRectUnsafe(InView), S);
	// grass sun: keep scene colour as it is before UE's lights (ER ambient + local lights) for the PrePostProcess correction
	SunBaseBuilder = nullptr;
	SunBase = nullptr;
	if (CVarERGrassSun.GetValueOnRenderThread() != 0 || CVarERSunAO.GetValueOnRenderThread() != 0)
	{
		SunBase = GraphBuilder.CreateTexture(SceneColor->Desc, TEXT("ER.GrassSunBase"));
		AddCopyTexturePass(GraphBuilder, SceneColor, SunBase);
		SunBaseBuilder = &GraphBuilder;
	}
}

void FERPipelineExtension::AddLightingPasses(FRDGBuilder& GraphBuilder, const FSceneView& View, FRDGTextureRef SceneColor, const FIntRect& ViewRect, const FERFrameState& S)
{
	RDG_EVENT_SCOPE(GraphBuilder, "ERRender Ambient");
	TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_PrePostProcess);
	EvictProbeTextures();
	PumpProbeReads();	// 2026-11-25: finished probe reads -> GPU, within the per-frame budget
	// disk reads for the probes this view asks for and does not find (envmap boxes, prefetch, water IBL): started when the view is done,
	// draws first, nearest first; the pointers in ProbeWants are only valid inside this call
	ON_SCOPE_EXIT { StartProbeReads(); };
	SunAO = nullptr;

	FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(View.GetFeatureLevel());
	FSceneTextureShaderParameters SceneTextures = CreateSceneTextureShaderParameters(GraphBuilder, View, ESceneTextureSetupMode::All);
	const FEREnvSnapshot* Data = (S.bUseRegionData && RegionData.IsValid() && RegionData->bReady) ? RegionData.Get() : nullptr;

	FRDGTextureRef ERSSAO = nullptr;
	if (S.bUseSSAO && S.bERSSAO)
	{
		RDG_EVENT_SCOPE(GraphBuilder, "ERSSAO");
		const FIntPoint Full = ViewRect.Size();
		const FIntPoint Half((Full.X + 1) / 2, (Full.Y + 1) / 2);
		FRDGTextureRef HalfDepth = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(Half, PF_R32_FLOAT, FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource), TEXT("ER.SSAO.HalfDepth"));
		FRDGTextureRef AO = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(Half, PF_G32R32F, FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource), TEXT("ER.SSAO.Half"));
		ERSSAO = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(SceneColor->Desc.Extent, PF_R16F, FClearValueBinding::White, TexCreate_RenderTargetable | TexCreate_ShaderResource), TEXT("ER.SSAO"));
		auto Make = [&](FRDGTextureRef Target) {
			FERSSAOParameters* P = GraphBuilder.AllocParameters<FERSSAOParameters>();
			P->View = View.ViewUniformBuffer; P->SceneTextures = SceneTextures;
			P->HalfSize = FVector2f(Half.X, Half.Y); P->FullSize = FVector2f(Full.X, Full.Y); P->ViewMin = ViewRect.Min;
			P->ResolutionScale = S.bSSAOResolutionScale ? Half.Y / 450.0f : 1.0f;
			P->FrameIndex = View.Family ? View.Family->FrameNumber : 0;
			P->HalfDepthTexture = HalfDepth; P->AOTexture = AO; P->ERSSAOTexture = GSystemTextures.GetWhiteDummy(GraphBuilder);
			P->HistoryTexture = GSystemTextures.GetBlackDummy(GraphBuilder); P->bHistoryValid = 0;
			P->HistorySampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
			P->RenderTargets[0] = FRenderTargetBinding(Target, ERenderTargetLoadAction::ENoAction);
			return P;
		};
		{
			FERSSAOParameters* P = Make(HalfDepth); P->HalfDepthTexture = GSystemTextures.GetBlackDummy(GraphBuilder); P->AOTexture = GSystemTextures.GetBlackDummy(GraphBuilder);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("HalfDepth"), TShaderMapRef<FERHalfDepthPS>(ShaderMap), P, FIntRect(FIntPoint(0, 0), Half));
		}
		{
			FERSSAOParameters* P = Make(AO); P->AOTexture = GSystemTextures.GetBlackDummy(GraphBuilder);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("AO"), TShaderMapRef<FERSSAOPS>(ShaderMap), P, FIntRect(FIntPoint(0, 0), Half));
		}
		// P2 temporal with a per-view history (keyed by the view state)
		FRDGTextureRef Temporal = GraphBuilder.CreateTexture(AO->Desc, TEXT("ER.SSAO.Temporal"));
		{
			const uint32 Key = View.State ? View.GetViewKey() : 0;
			FSSAOHistory& H = SSAOHistory.FindOrAdd(Key);
			FERSSAOParameters* P = Make(Temporal);
			const bool bValid = Key != 0 && H.RT.IsValid() && H.Size == Half && !View.bCameraCut;
			P->HistoryTexture = bValid ? GraphBuilder.RegisterExternalTexture(H.RT) : GSystemTextures.GetBlackDummy(GraphBuilder);
			P->bHistoryValid = bValid ? 1 : 0;
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Temporal"), TShaderMapRef<FERSSAOTemporalPS>(ShaderMap), P, FIntRect(FIntPoint(0, 0), Half));
			if (Key != 0)
			{
				GraphBuilder.QueueTextureExtraction(Temporal, &H.RT);
				H.Size = Half;
			}
		}
		{
			FERSSAOParameters* P = Make(ERSSAO); P->HalfDepthTexture = GSystemTextures.GetBlackDummy(GraphBuilder); P->AOTexture = Temporal;
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Upsample"), TShaderMapRef<FERSSAOUpsamplePS>(ShaderMap), P, ViewRect);
		}
		if (S.DebugView == 0)
		{
			FERSSAOParameters* P = Make(SceneColor);
			P->HalfDepthTexture = GSystemTextures.GetBlackDummy(GraphBuilder); P->AOTexture = GSystemTextures.GetBlackDummy(GraphBuilder); P->ERSSAOTexture = ERSSAO;
			P->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ELoad);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("AODirect"), TShaderMapRef<FERAODirectPS>(ShaderMap), P, ViewRect,
				TStaticBlendState<CW_RGB, BO_Add, BF_Zero, BF_SourceColor>::GetRHI());
		}
	}
	FRDGTextureRef SSAOBind = ERSSAO ? ERSSAO : GSystemTextures.GetWhiteDummy(GraphBuilder);
	SunAO = ERSSAO;

	FRDGTextureRef SpecRT = nullptr;
	FRDGTextureRef IrrRT = nullptr;
	if (Data)
	{
		const FRDGTextureDesc Desc = FRDGTextureDesc::Create2D(SceneColor->Desc.Extent, PF_FloatRGBA, FClearValueBinding::Transparent,
			TexCreate_RenderTargetable | TexCreate_ShaderResource);
		SpecRT = GraphBuilder.CreateTexture(Desc, TEXT("ER.RegionSpecular"));
		IrrRT = GraphBuilder.CreateTexture(Desc, TEXT("ER.RegionIrradiance"));
		AddClearRenderTargetPass(GraphBuilder, SpecRT);
		AddClearRenderTargetPass(GraphBuilder, IrrRT);

		TShaderMapRef<FERRegionPS> RegionShader(ShaderMap);
		const FMatrix ViewProj = View.ViewMatrices.GetWorldToClip();
		// translated world -> UE world -> game world; the box's InvWorld is applied per region.
		const FMatrix TWToGame = FTranslationMatrix(-View.ViewMatrices.GetPreViewTranslation()) * UEToGameMatrix();
		// RGB: painter's over (ER blend SrcAlpha/InvSrcAlpha); A: coverage = a + A(1-a).
		FRHIBlendState* Blend = TStaticBlendState<
			CW_RGBA, BO_Add, BF_SourceAlpha, BF_InverseSourceAlpha, BO_Add, BF_One, BF_InverseSourceAlpha,
			CW_RGBA, BO_Add, BF_SourceAlpha, BF_InverseSourceAlpha, BO_Add, BF_One, BF_InverseSourceAlpha>::GetRHI();
		FRHISamplerState* Trilinear = TStaticSamplerState<SF_Trilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();

		TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_Regions);
		int32 NumTested = 0, NumDrawn = 0;
		const double RegionMaxDistCm = FMath::Max(0.0f, CVarERPerfRegionMaxDist.GetValueOnRenderThread()) * 100.0;
		const FVector CamForRegions = View.ViewMatrices.GetViewOrigin();
		ON_SCOPE_EXIT
		{
			TRACE_COUNTER_SET(ERRT_RegionsTotal, Data->Regions.Num());
			TRACE_COUNTER_SET(ERRT_RegionsTested, NumTested);
			TRACE_COUNTER_SET(ERRT_RegionsDrawn, NumDrawn);
			static uint64 LastLog = 0;
			if (CVarERPerfLog.GetValueOnRenderThread() != 0 && GFrameCounterRenderThread > LastLog + 120)
			{
				LastLog = GFrameCounterRenderThread;
				UE_LOG(LogTemp, Log, TEXT("ERRT stats: regions %d drawn %d, probe cache %d entries %.0f MB, uploads %d (prefetch %d)"),
					Data->Regions.Num(), NumDrawn, ProbeCache.Num(), ProbeCacheBytes / 1048576.0, ProbeUploads, ProbeUploadsPrefetch);
			}
		};
		// 2026-11-25 (region-enter hitch): boxes of a disabled map group near the camera are prefetch candidates. Entering that
		// dungeon's region enables hundreds of boxes at once and every probe was uploaded in that one frame (Stormveil 254 probes,
		// 111 ms on the render thread). The prefetch below uploads them ahead within a per-frame budget; draws are unchanged.
		const float PrefetchMs = CVarERPerfProbePrefetchMs.GetValueOnRenderThread();
		const double PrefetchDistCm = (PrefetchMs > 0.0f && ProbePrefetchFrame != GFrameCounterRenderThread)
			? (CVarERPerfProbePrefetchDist.GetValueOnRenderThread() < 0.0f ? RegionMaxDistCm : FMath::Max(0.0f, CVarERPerfProbePrefetchDist.GetValueOnRenderThread()) * 100.0) : 0.0;
		TArray<TPair<double, const FERRegion*>, TInlineAllocator<64>> PrefetchCands;
		for (const FERRegion& Reg : Data->Regions)
		{
			++NumTested;
			if (S.DisabledMapGroups.Contains(Reg.MapGroup) || (!Reg.OwnerGroup.IsEmpty() && S.DisabledMapGroups.Contains(Reg.OwnerGroup)))
			{
				if (PrefetchDistCm > 0.0 && Data->Probes.IsValidIndex(Reg.ProbeIndex))
				{
					const double D2 = FBox(Reg.CornersUE, 8).ComputeSquaredDistanceToPoint(CamForRegions);
					if (D2 <= PrefetchDistCm * PrefetchDistCm)
					{
						PrefetchCands.Emplace(D2, &Reg);
					}
				}
				continue;
			}
			double RegDist2 = 0.0;	// 2026-11-25: also the order in which missing probes are read and uploaded (nearest first)
			if (RegionMaxDistCm > 0.0)	// PF-002 A/B: ER only has the envmap boxes of the tiles around the player loaded
			{
				const FBox Bx(Reg.CornersUE, 8);
				RegDist2 = Bx.ComputeSquaredDistanceToPoint(CamForRegions);
				if (RegDist2 > RegionMaxDistCm * RegionMaxDistCm)
				{
					continue;
				}
			}
			const FIntRect Rect = ProjectBox(Reg, ViewProj, ViewRect);
			if (Rect.Area() <= 0)
			{
				continue;
			}
			const FERProbe& P = Data->Probes[Reg.ProbeIndex];
			FERRegionPS::FParameters* Params = GraphBuilder.AllocParameters<FERRegionPS::FParameters>();
			Params->View = View.ViewUniformBuffer;
			Params->SceneTextures = SceneTextures;
			Params->TranslatedWorldToLocal = FMatrix44f(TWToGame * Reg.InvWorld);
			Params->InvWorld = FMatrix44f(Reg.InvWorld);
			Params->Extents = Reg.Extents;
			Params->InvFade = Reg.InvFade;
			Params->FadeRate = Reg.FadeRate;
			Params->IvDims = FVector3f(Reg.IvDims.X, Reg.IvDims.Y, Reg.IvDims.Z);
			Params->Jacobian = FVector3f(1.0f - 2.0f / Reg.IvDims.X, 1.0f - 2.0f / Reg.IvDims.Y, 1.0f - 2.0f / Reg.IvDims.Z);
			const int32 SA = Data->NearestSlot(P, S.SlotA), SB = Data->NearestSlot(P, S.SlotB);
			// copy by value: GetProbeTextures returns a pointer into ProbeCache, and creating slot B's textures can grow the map and
			// leave slot A's pointer dangling (garbage FRHITexture* -> RHI-thread access violation in "ERRender Ambient", 2026-10-07)
			// 2026-11-25: both slots are asked for before the box is skipped, so a missing pair is read together (async probes)
			FProbeTextures* P0 = SA != INDEX_NONE ? GetProbeTextures(P, SA, false, RegDist2) : nullptr;
			const FProbeTextures Tex0 = P0 ? *P0 : FProbeTextures();
			FProbeTextures* P1 = SB != INDEX_NONE ? GetProbeTextures(P, SB, false, RegDist2) : nullptr;
			if (!P0 || !P1)
			{
				continue;	// not there (yet): the box is not drawn this frame
			}
			const FProbeTextures Tex1 = *P1;
			const FProbeTextures* T0 = &Tex0;
			const FProbeTextures* T1 = &Tex1;
			Params->ShLum0 = Reg.ShLum[SA];
			Params->ShLum1 = Reg.ShLum[SB];
			Params->InterpRatio = S.InterpRatio;
			Params->SpecColorScale = Reg.SpecColorScale;
			Params->DiffuseColorScale = Reg.DiffuseColorScale;
			Params->MipNum = Reg.MipNum;
			Params->SunGlossScale = S.SunGlossScale;
			Params->Iv0X = T0->Iv[0]; Params->Iv0Y = T0->Iv[1]; Params->Iv0Z = T0->Iv[2]; Params->Iv0W = T0->Iv[3];
			Params->Iv1X = T1->Iv[0]; Params->Iv1Y = T1->Iv[1]; Params->Iv1Z = T1->Iv[2]; Params->Iv1W = T1->Iv[3];
			Params->IvSampler = Trilinear;
			Params->Cube0 = T0->Cube;
			Params->Cube1 = T1->Cube;
			Params->CubeSampler = Trilinear;
			Params->RenderTargets[0] = FRenderTargetBinding(SpecRT, ERenderTargetLoadAction::ELoad);
			Params->RenderTargets[1] = FRenderTargetBinding(IrrRT, ERenderTargetLoadAction::ELoad);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERRegion %d", Reg.Id), RegionShader, Params, Rect, Blend);
			++NumDrawn;
		}
		if (PrefetchDistCm > 0.0)
		{
			// one pass per render frame (not per view), nearest boxes first, within the time budget; never past 7/8 of the cache budget
			// (room is made from stale entries only, below) so a prefetch cannot evict probes the draws are using (prefetched entries are also evicted first: EvictProbeTextures)
			ProbePrefetchFrame = GFrameCounterRenderThread;
			TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_ProbePrefetch);
			PrefetchCands.Sort([](const TPair<double, const FERRegion*>& A, const TPair<double, const FERRegion*>& B) { return A.Key < B.Key; });
			const double Start = FPlatformTime::Seconds();
			const double Limit = PrefetchMs / 1000.0;
			const int64 CacheBudget = ProbeCacheBudgetBytes();
			const int64 Cap = CacheBudget > 0 ? CacheBudget - CacheBudget / 8 : TNumericLimits<int64>::Max();
			// v3: first mark every cached candidate (cheap lookups), so the room-making below never frees what we are about to need
			int32 NumMissing = 0;
			for (const TPair<double, const FERRegion*>& C : PrefetchCands)
			{
				const FERProbe& P = Data->Probes[C.Value->ProbeIndex];
				for (const int32 Slot : { Data->NearestSlot(P, S.SlotA), Data->NearestSlot(P, S.SlotB) })
				{
					if (Slot != INDEX_NONE && !TouchProbeCandidate(P, Slot))
					{
						++NumMissing;
					}
				}
			}
			bool bFreed = NumMissing == 0;
			for (const TPair<double, const FERRegion*>& C : PrefetchCands)
			{
				if (FPlatformTime::Seconds() - Start >= Limit)
				{
					break;
				}
				if (ProbeCacheBytes >= Cap)
				{
					// v2 (2026-11-25): a warm cache sits between 7/8 and the full budget, which stopped v1 for good after a few dungeons.
					// Make room once per frame from ordinary entries no draw has bound for 300 frames (~5 s: not in use), oldest first;
					// probes in use and earlier prefetches are never freed here.
					if (bFreed)
					{
						break;
					}
					bFreed = true;
					FreeStaleProbes(Cap - CacheBudget / 16, 300);
					if (ProbeCacheBytes >= Cap)
					{
						break;
					}
				}
				const FERProbe& P = Data->Probes[C.Value->ProbeIndex];
				for (const int32 Slot : { Data->NearestSlot(P, S.SlotA), Data->NearestSlot(P, S.SlotB) })	// the slots a draw would bind now
				{
					if (Slot != INDEX_NONE && !IsProbeCached(P, Slot))
					{
						GetProbeTextures(P, Slot, true, C.Key);
					}
				}
			}
		}

		// EM-001 W1: water IBL cube = probe of the last (painter's order) envmap box containing the camera, else the nearest box
		FTextureRenderTargetResource* WaterRes = S.WaterIBLResource;
		// 11-17: a 2D strip of the 6 cube faces (W = 6 H). The earlier cube target never passed the IsTextureCube check (the fill
		// never ran: water sampled the green clear colour), and binding cube faces as RTV slices asserts in D3D12.
		FRHITexture* WaterRHI = WaterRes ? WaterRes->GetRenderTargetTexture() : nullptr;
		static double LastWaterRHILog = 0.0;
		if (FPlatformTime::Seconds() - LastWaterRHILog > 5.0)
		{
			LastWaterRHILog = FPlatformTime::Seconds();
			UE_LOG(LogTemp, Log, TEXT("ERRender WaterIBL: resource %d rhi %d width %d dim %d flags rt %d sh %d"), WaterRes != nullptr, WaterRHI != nullptr,
				WaterRHI ? WaterRHI->GetDesc().Extent.X : -1, WaterRHI ? (int32)WaterRHI->GetDesc().Dimension : -1,
				WaterRHI ? (int32)EnumHasAnyFlags(WaterRHI->GetDesc().Flags, TexCreate_RenderTargetable) : -1, S.WaterSHResource != nullptr);
		}
		if (WaterRHI && WaterRHI->GetDesc().Dimension == ETextureDimension::Texture2D && WaterRHI->GetDesc().Extent.X == 6 * WaterRHI->GetDesc().Extent.Y)
		{
			const FVector CamUE = View.ViewMatrices.GetViewOrigin();
			const FVector CamGame(CamUE.X / 100.0, CamUE.Z / 100.0, -CamUE.Y / 100.0);
			const FERRegion* Best = nullptr;
			double BestDist = TNumericLimits<double>::Max();
			for (const FERRegion& Reg : Data->Regions)
			{
				if (S.DisabledMapGroups.Contains(Reg.MapGroup) || (!Reg.OwnerGroup.IsEmpty() && S.DisabledMapGroups.Contains(Reg.OwnerGroup))
					|| !Data->Probes.IsValidIndex(Reg.ProbeIndex)) continue;
				const FVector L = Reg.InvWorld.TransformPosition(CamGame);
				if (FMath::Abs(L.X) <= 1 && FMath::Abs(L.Y) <= 1 && FMath::Abs(L.Z) <= 1)
				{
					Best = &Reg;	// later boxes paint over earlier ones
					BestDist = 0;
					continue;
				}
				if (BestDist > 0)
				{
					const double D = FBox(Reg.CornersUE, 8).ComputeSquaredDistanceToPoint(CamUE);
					if (D < BestDist) { BestDist = D; Best = &Reg; }
				}
			}
			// EM-001 11-19: inland water (lakes, rivers, swamps; strictly separate from the sea) uses its own targets, filled from the
			// camera box's probe itself (the lake lies inside the region envmap boxes)
			const FERRegion* BestInland = Best;
			// ER's water IBL is the map-wide envmap (GILM0000; frame 20261117: water colour matches it, the local ground probes are too
			// brown): use the probe 0 of the camera box's map group when there is one
			if (Best && CVarERWaterIBLMapProbe.GetValueOnRenderThread() != 0)
			{
				for (const FERRegion& Reg : Data->Regions)
				{
					if (Reg.MapGroup == Best->MapGroup && Data->Probes.IsValidIndex(Reg.ProbeIndex) && Data->Probes[Reg.ProbeIndex].Probe == 0)
					{
						Best = &Reg;
						break;
					}
				}
			}
			auto FillWater = [&](const FERRegion* WBest, FRHITexture* WRHI, FTextureRenderTargetResource* SHRes, const TCHAR* IBLName, const TCHAR* SHName)
			{
			if (WBest && WRHI && WRHI->GetDesc().Dimension == ETextureDimension::Texture2D && WRHI->GetDesc().Extent.X == 6 * WRHI->GetDesc().Extent.Y)
			{
				const FERProbe& P = Data->Probes[WBest->ProbeIndex];
				const int32 SA = Data->NearestSlot(P, S.SlotA), SB = Data->NearestSlot(P, S.SlotB);
				static double LastWaterLog = 0.0;
				if (FPlatformTime::Seconds() - LastWaterLog > 5.0)
				{
					LastWaterLog = FPlatformTime::Seconds();
					UE_LOG(LogTemp, Log, TEXT("ERRender WaterIBL: region %d group %s probe %d slots %d/%d (state %d/%d) ivdims %d"), WBest->Id, *WBest->MapGroup,
						P.Probe, SA, SB, S.SlotA, S.SlotB, WBest->IvDims.X);
				}
				FProbeTextures* P0 = SA != INDEX_NONE ? GetProbeTextures(P, SA) : nullptr;
				FRHITexture* Cube0 = P0 ? P0->Cube.GetReference() : nullptr;	// copy before slot B may grow the cache
				FProbeTextures* P1 = SB != INDEX_NONE ? GetProbeTextures(P, SB) : nullptr;
				FRHITexture* Cube1 = P1 ? P1->Cube.GetReference() : nullptr;
				if (Cube0 && Cube1)
				{
					FRDGTextureRef WaterCube = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(WRHI, IBLName));
					const int32 Size = WRHI->GetDesc().Extent.Y;	// face size; face f = columns [f Size, (f + 1) Size)
					TShaderMapRef<FERWaterIBLPS> WaterShader(ShaderMap);
					for (int32 Face = 0; Face < 6; ++Face)
					{
						FERWaterIBLPS::FParameters* WP = GraphBuilder.AllocParameters<FERWaterIBLPS::FParameters>();
						WP->FaceIndex = Face;
						WP->FaceSize = (float)Size;
						WP->InterpRatio = S.InterpRatio;
						WP->SpecColorScale = 1.0f;	// raw probe radiance; the water material applies FC_EnvMapColorScale (ER_WaterIBLScale)
						WP->Lod = CVarERWaterIBLLod.GetValueOnRenderThread();
						WP->Cube0 = Cube0;
						WP->Cube1 = Cube1;
						WP->CubeSampler = Trilinear;
						WP->RenderTargets[0] = FRenderTargetBinding(WaterCube, ERenderTargetLoadAction::ELoad);
						FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERWaterIBL face %d", Face), WaterShader, WP,
							FIntRect(Face * Size, 0, (Face + 1) * Size, Size));
					}
				}
				// EM-001 11-17: the water's irradiance volume set, sampled at the camera inside this probe's box (clamped)
				FRHITexture* SHRHI = SHRes ? SHRes->GetRenderTargetTexture() : nullptr;
				FProbeTextures* Q0 = SA != INDEX_NONE ? GetProbeTextures(P, SA) : nullptr;
				const FProbeTextures I0 = Q0 ? *Q0 : FProbeTextures();	// copy: slot B can grow the cache
				FProbeTextures* Q1 = SB != INDEX_NONE ? GetProbeTextures(P, SB) : nullptr;
				const FProbeTextures I1 = Q1 ? *Q1 : FProbeTextures();
				if (SHRHI && Q0 && Q1 && I0.Iv[3] && I1.Iv[3] && WBest->IvDims.X > 0)
				{
					FVector L = WBest->InvWorld.TransformPosition(CamGame);
					L = FVector(FMath::Clamp(L.X, -1.0, 1.0), FMath::Clamp(L.Y, -1.0, 1.0), FMath::Clamp(L.Z, -1.0, 1.0));
					const FVector3f Jac(1.0f - 2.0f / WBest->IvDims.X, 1.0f - 2.0f / WBest->IvDims.Y, 1.0f - 2.0f / WBest->IvDims.Z);
					FRDGTextureRef SHTex = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(SHRHI, SHName));
					TShaderMapRef<FERWaterSHPS> SHShader(ShaderMap);
					FERWaterSHPS::FParameters* HP = GraphBuilder.AllocParameters<FERWaterSHPS::FParameters>();
					HP->UVW = (FVector3f((L + FVector(1.0)) * 0.5) - FVector3f(0.5f)) * Jac + FVector3f(0.5f);
					HP->InterpRatio = S.InterpRatio;
					HP->Iv0X = I0.Iv[0]; HP->Iv0Y = I0.Iv[1]; HP->Iv0Z = I0.Iv[2]; HP->Iv0W = I0.Iv[3];
					HP->Iv1X = I1.Iv[0]; HP->Iv1Y = I1.Iv[1]; HP->Iv1Z = I1.Iv[2]; HP->Iv1W = I1.Iv[3];
					HP->IvSampler = Trilinear;
					HP->RenderTargets[0] = FRenderTargetBinding(SHTex, ERenderTargetLoadAction::ENoAction);
					FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERWaterSH"), SHShader, HP, FIntRect(0, 0, 4, 1));
				}
			}
			};
			FillWater(Best, WaterRHI, S.WaterSHResource, TEXT("ER.WaterIBL"), TEXT("ER.WaterSH"));	// sea (SEA masters)
			FRHITexture* InlandRHI = S.InlandIBLResource ? S.InlandIBLResource->GetRenderTargetTexture() : nullptr;
			FillWater(BestInland, InlandRHI, S.InlandSHResource, TEXT("ER.InlandIBL"), TEXT("ER.InlandSH"));	// inland water masters
		}
	}

	TShaderMapRef<FERAmbientPS> PixelShader(ShaderMap);
	FERAmbientPS::FParameters* Params = GraphBuilder.AllocParameters<FERAmbientPS::FParameters>();
	Params->View = View.ViewUniformBuffer;
	Params->SceneTextures = SceneTextures;
	Params->FallbackIrradiance = FVector4f(S.FallbackIrradiance.R, S.FallbackIrradiance.G, S.FallbackIrradiance.B, 1.0f);
	Params->K = S.K;
	Params->DiffuseScale = S.AmbientDiffuseScale;
	Params->SpecularScale = S.AmbientSpecularScale;
	Params->SunGlossScale = S.SunGlossScale;
	Params->DebugView = S.DebugView;
	Params->bHasRegions = Data ? 1 : 0;
	Params->bUseSSAO = S.bUseSSAO ? 1 : 0;
	Params->bERSSAO = ERSSAO ? 1 : 0;
	Params->ERSSAOTexture = SSAOBind;
	// Unused when no regions are loaded: bind scene colour's size-compatible dummies.
	Params->RegionSpec = SpecRT ? SpecRT : GSystemTextures.GetBlackDummy(GraphBuilder);
	Params->RegionIrr = IrrRT ? IrrRT : GSystemTextures.GetBlackDummy(GraphBuilder);
	Params->BrdfLut = Data ? Data->BrdfLut.GetReference() : GBlackTexture->TextureRHI.GetReference();
	Params->LutSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
	Params->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ELoad);

	// Debug views replace scene colour; the normal path adds ambient on top of UE's direct lighting.
	FRHIBlendState* Blend = S.DebugView != 0
		? TStaticBlendState<>::GetRHI()
		: TStaticBlendState<CW_RGB, BO_Add, BF_One, BF_One>::GetRHI();
	FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERAmbient"), PixelShader, Params, ViewRect, Blend);

	if (Data && S.bLocalLights && S.DebugView == 0 && Data->Lights.Num() > 0)
	{
		RDG_EVENT_SCOPE(GraphBuilder, "ERLocalLights");
		TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_LocalLights);
		const FMatrix ViewProj = View.ViewMatrices.GetWorldToClip();
		const FVector Cam = View.ViewMatrices.GetViewOrigin();
		const FVector PVT = View.ViewMatrices.GetPreViewTranslation();
		FRDGTextureRef PrevExposure = LastExposure.IsValid() ? GraphBuilder.RegisterExternalTexture(LastExposure) : GSystemTextures.GetBlackDummy(GraphBuilder);
		TShaderMapRef<FERLocalLightPS> LightShader(ShaderMap);
		FRHIBlendState* Add = TStaticBlendState<CW_RGB, BO_Add, BF_One, BF_One>::GetRHI();
		const double MaxDist = S.LocalLightMaxDistance * 100.0;
		// ER room: display groups of the collision under the camera (u2/lights/groups)
		const uint32 RoomKey = View.State ? View.GetViewKey() : 0;
		int32& Room = ViewRoom.FindOrAdd(RoomKey, INDEX_NONE);
		int32 Found;
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_FindRoom);
			Found = Data->FindRoom(Cam);
		}
		if (Found != INDEX_NONE && !Data->RoomRegions[Found].bInherit)
		{
			Room = Found;
		}
		const FERRoomRegion* RoomRegion = Data->RoomRegions.IsValidIndex(Room) ? &Data->RoomRegions[Room] : nullptr;
		for (const FERLocalLight& L : Data->Lights)
		{
			if (!L.MapGroup.IsEmpty() && S.DisabledMapGroups.Contains(L.MapGroup)) continue;	// SOW map presence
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
			if (FVector::Dist(L.PositionUE, Cam) - R > MaxDist)
			{
				continue;
			}
			FERRegion Bounds;
			for (int32 c = 0; c < 8; ++c)
			{
				Bounds.CornersUE[c] = L.PositionUE + FVector((c & 1) ? R : -R, (c & 2) ? R : -R, (c & 4) ? R : -R);
			}
			const FIntRect Rect = ProjectBox(Bounds, ViewProj, ViewRect);
			if (Rect.Area() <= 0)
			{
				continue;
			}
			FERLocalLightPS::FParameters* P = GraphBuilder.AllocParameters<FERLocalLightPS::FParameters>();
			P->View = View.ViewUniformBuffer;
			P->SceneTextures = SceneTextures;
			P->LightPosTW = FVector3f(L.PositionUE + PVT);
			P->InvR2 = L.InvR2; P->Size = L.Size; P->DiffColor = L.Diff; P->SpecColor = L.Spec; P->Trans = L.Trans;
			P->bSpot = L.bSpot ? 1 : 0; P->SpotAxis = L.Axis; P->SpotRight = L.Right; P->SpotUp = L.Up; P->SpotScale = L.SpotScale;
			P->bCompensated = L.bCompensated ? 1 : 0;
			P->K = S.K; P->SunGlossScale = S.SunGlossScale; P->bUseSSAO = S.bUseSSAO ? 1 : 0;
			P->bERSSAO = ERSSAO ? 1 : 0; P->ERSSAOTexture = SSAOBind;
			P->ExposureTexture = PrevExposure; P->bHasExposure = LastExposure.IsValid() ? 1 : 0; P->FallbackS = 10.0f;
			const int32 LightIndex = int32(&L - Data->Lights.GetData());
			const FERFrameState::FSpotShadow* Sh = S.SpotShadows.FindByPredicate([LightIndex](const FERFrameState::FSpotShadow& X) { return X.LightIndex == LightIndex; });
			FRHITexture* ShTex = (Sh && Sh->Resource) ? Sh->Resource->GetRenderTargetTexture() : nullptr;
			P->bShadow = ShTex ? 1 : 0;
			P->ShadowDepth = ShTex ? ShTex : GBlackTexture->TextureRHI.GetReference();
			P->ShadowSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
			if (Sh)
			{
				P->ShadowPosTW = FVector3f(Sh->Pos + PVT); P->ShadowF = FVector3f(Sh->F); P->ShadowR = FVector3f(Sh->R); P->ShadowU = FVector3f(Sh->U);
				P->ShadowTanHalf = Sh->TanHalf;
			}
			P->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ELoad);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERLocalLight"), LightShader, P, Rect, Add);
		}
	}
}
