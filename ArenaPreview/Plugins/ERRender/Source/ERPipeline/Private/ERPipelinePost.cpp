#include "ERPipelinePrivate.h"

// Stage 3, replaces the tone mapper: un-composite -> meter -> exposure -> glow / bloom -> light shafts -> tone map.

using namespace ERPipelineDetail;

FScreenPassTexture FERPipelineExtension::Tonemap_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View, const FPostProcessMaterialInputs& Inputs)
{
	FERFrameState S;
	{
		FScopeLock Lock(&StateLock);
		S = State;
	}
	const FScreenPassTexture SceneColorIn = FScreenPassTexture::CopyFromSlice(GraphBuilder, Inputs.GetInput(EPostProcessMaterialInput::SceneColor));
	RDG_EVENT_SCOPE(GraphBuilder, "ERRender Tonemap");
	TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_Tonemap);
	FRDGTextureRef Trans = (GlowTransBuilder == &GraphBuilder && S.bGlow && S.bGlowProxies) ? GlowTrans : nullptr;
	FVector4f TransUV(0, 0, 0, 0);
	FRDGTextureRef FogTex = (FogTBuilder == &GraphBuilder && S.bGlowStencilFog) ? FogT : nullptr;
	FVector4f FogTUV(1, 1, 0, 0);
	if (FogTex)
	{
		const FIntPoint Ext = FogTex->Desc.Extent;
		FogTUV = FVector4f((float)FogTRect.Width() / Ext.X, (float)FogTRect.Height() / Ext.Y, (float)FogTRect.Min.X / Ext.X, (float)FogTRect.Min.Y / Ext.Y);
	}
	FScreenPassTexture SceneColor = SceneColorIn;
	if (Trans)
	{
		// scene colour without the glow proxies: (composite - rgb) / a (additive proxies keep a = 1)
		const FIntPoint Ext = Trans->Desc.Extent;
		TransUV = FVector4f((float)GlowTransRect.Width() / Ext.X, (float)GlowTransRect.Height() / Ext.Y, (float)GlowTransRect.Min.X / Ext.X, (float)GlowTransRect.Min.Y / Ext.Y);
		FRDGTextureDesc Desc = SceneColorIn.Texture->Desc;
		Desc.Flags |= TexCreate_RenderTargetable | TexCreate_ShaderResource;
		FRDGTextureRef Clean = GraphBuilder.CreateTexture(Desc, TEXT("ER.SceneColorNoGlowProxies"));
		FGlobalShaderMap* SM = GetGlobalShaderMap(View.GetFeatureLevel());
		FERGlowParameters* P = GraphBuilder.AllocParameters<FERGlowParameters>();
		P->View = View.ViewUniformBuffer;
		P->SceneColorTexture = SceneColorIn.Texture; P->LinearSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		P->Input = GetScreenPassTextureViewportParameters(FScreenPassTextureViewport(SceneColorIn));
		P->SourceTexture = GSystemTextures.GetBlackDummy(GraphBuilder); P->CoarseTexture = GSystemTextures.GetBlackDummy(GraphBuilder);
		P->TransTexture = Trans; P->TransUV = TransUV;
		P->FogTTexture = GSystemTextures.GetWhiteDummy(GraphBuilder); P->FogTUV = FVector4f(1, 1, 0, 0);
		P->RenderTargets[0] = FRenderTargetBinding(Clean, ERenderTargetLoadAction::ENoAction);
		FPixelShaderUtils::AddFullscreenPass(GraphBuilder, SM, RDG_EVENT_NAME("ERUncomposite"), TShaderMapRef<FERUncompositePS>(SM), P, SceneColorIn.ViewRect);
		SceneColor = FScreenPassTexture(Clean, SceneColorIn.ViewRect);
	}
	// High-res screenshots (calibration) render isolated frames: use converged exposure and the target SubID parameters
	// (no history); live viewports and the game adapt over time like ER.
	const uint32 PostKey = (View.State && !GIsHighResScreenshot) ? View.GetViewKey() : 0;
	FPostView& PV = PostViews.FindOrAdd(PostKey);
	const float Dt = View.Family ? FMath::Clamp(View.Family->Time.GetDeltaRealTimeSeconds(), 0.0f, 0.25f) : 0.0f;
	{
		// ER: GPARAM SubID of the collision under the player (room lookup, previous room kept when none / inherit),
		// parameters cross-faded over FadeTime (1 s)
		const FEREnvSnapshot* RD = (RegionData.IsValid() && RegionData->bReady) ? RegionData.Get() : nullptr;
		if (RD)
		{
			const int32 Found = RD->FindRoom(View.ViewMatrices.GetViewOrigin());
			if (Found != INDEX_NONE && !RD->RoomRegions[Found].bInherit)
			{
				PV.Room = Found;
			}
		}
		int32 SubId = (RD && RD->RoomRegions.IsValidIndex(PV.Room)) ? RD->RoomRegions[PV.Room].SubId : -1;
		if (RD)
		{
			const int32 VolumeSubId = RD->FindAtmosphereVolume(View.ViewMatrices.GetViewOrigin());
			if (VolumeSubId != INDEX_NONE)
			{
				SubId = VolumeSubId;
			}
		}
		FVector4f Target(S.Exposure, S.AdaptMin, S.AdaptMax, S.ReinhardContrast);
		if (const FERFrameState::FPostRegion* R = S.PostRegions.FindByPredicate([SubId](const FERFrameState::FPostRegion& X) { return X.SubId == SubId; }))
		{
			Target = FVector4f(R->Exposure, R->AdaptMin, R->AdaptMax, R->ReinhardContrast);
		}
		if (!PV.bInit || PostKey == 0)
		{
			PV.Current = PV.From = PV.Target = Target; PV.Blend = 1; PV.bInit = true;
		}
		else if (!(Target == PV.Target))
		{
			PV.From = PV.Current; PV.Target = Target; PV.Blend = 0;
		}
		PV.Blend = FMath::Min(1.0f, PV.Blend + Dt / 1.0f);
		PV.Current = PV.From + (PV.Target - PV.From) * PV.Blend;
		S.Exposure = PV.Current.X; S.AdaptMin = PV.Current.Y; S.AdaptMax = PV.Current.Z; S.ReinhardContrast = PV.Current.W;
	}
	FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(View.GetFeatureLevel());
	const FScreenPassTextureViewportParameters InputViewport = GetScreenPassTextureViewportParameters(FScreenPassTextureViewport(SceneColor));
	FRHISamplerState* Bilinear = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();

	FRDGTextureRef Meter = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(FIntPoint(64, 64), PF_G32R32F, FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource), TEXT("ER.Meter"));
	{
		FERMeterPS::FParameters* P = GraphBuilder.AllocParameters<FERMeterPS::FParameters>();
		P->View = View.ViewUniformBuffer;
		P->SceneColorTexture = SceneColor.Texture;
		P->SceneColorSampler = Bilinear;
		P->Input = InputViewport;
		P->InvK = 1.0f / S.K;
		const float InvAspect = (float)SceneColor.ViewRect.Height() / FMath::Max(1, SceneColor.ViewRect.Width());
		P->CenterWeight = FVector2f(S.CenterWeight, S.CenterWeight * InvAspect);
		for (int32 i = 0; i < 16; ++i)
		{
			P->TapOffsets[i] = FVector4f(((i % 4) - 1.5f) / 256.0f, ((i / 4) - 1.5f) / 256.0f, 0, 0);
		}
		P->RenderTargets[0] = FRenderTargetBinding(Meter, ERenderTargetLoadAction::ENoAction);
		FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERMeter"), TShaderMapRef<FERMeterPS>(ShaderMap), P, FIntRect(0, 0, 64, 64));
	}
	FRDGTextureRef Exposure = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(FIntPoint(1, 1), PF_A32B32G32R32F, FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource), TEXT("ER.Exposure"));
	{
		FERExposurePS::FParameters* P = GraphBuilder.AllocParameters<FERExposurePS::FParameters>();
		P->MeterTexture = Meter;
		P->MiddleGray = S.MiddleGray;
		P->ExposureBase = S.Exposure;
		P->ExposureK = S.ExposureK;
		P->AdaptMin = S.AdaptMin;
		P->AdaptMax = S.AdaptMax;
		P->FixedSceneLumScale = S.FixedSceneLumScale;
		const bool bPrev = PostKey != 0 && PV.Adapt.IsValid();
		P->PrevAdaptTexture = bPrev ? GraphBuilder.RegisterExternalTexture(PV.Adapt) : GSystemTextures.GetBlackDummy(GraphBuilder);
		P->bHasPrevAdapt = bPrev ? 1 : 0;
		P->AdaptDt = Dt; P->LightAdaptSpeed = 0.2f; P->DarkAdaptSpeed = 0.2f;
		P->RenderTargets[0] = FRenderTargetBinding(Exposure, ERenderTargetLoadAction::ENoAction);
		FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERExposure"), TShaderMapRef<FERExposurePS>(ShaderMap), P, FIntRect(0, 0, 1, 1));
	}
	GraphBuilder.QueueTextureExtraction(Exposure, &LastExposure);
	if (PostKey != 0)
	{
		GraphBuilder.QueueTextureExtraction(Exposure, &PV.Adapt);
	}
	// CPU feedback of S (for exposure-compensated emissive materials, e.g. the Erdtree): poll, then re-arm
	if (!ExposureReadback.IsValid())
	{
		ExposureReadback = MakeUnique<FRHIGPUTextureReadback>(TEXT("ERExposureReadback"));
		AddEnqueueCopyPass(GraphBuilder, ExposureReadback.Get(), Exposure);
	}
	else if (ExposureReadback->IsReady())
	{
		int32 Pitch = 0;
		const FLinearColor* Px = (const FLinearColor*)ExposureReadback->Lock(Pitch);
		if (Px && FMath::IsFinite(Px->R) && Px->R > 0)
		{
			LastSceneLumScale.store(Px->R);
		}
		ExposureReadback->Unlock();
		AddEnqueueCopyPass(GraphBuilder, ExposureReadback.Get(), Exposure);
	}

	FRDGTextureRef Glow = nullptr;
	if (S.bGlow)
	{
		RDG_EVENT_SCOPE(GraphBuilder, "ERGlow");
		const FViewInfo& VI = static_cast<const FViewInfo&>(View);
		const FIntPoint Out = SceneColor.ViewRect.Size();
		TArray<FRDGTextureRef, TInlineAllocator<8>> Levels;
		TArray<FIntPoint, TInlineAllocator<8>> Sizes;
		FIntPoint Size((Out.X + 1) / 2, (Out.Y + 1) / 2);
		auto Make = [&](FRDGTextureRef Target) {
			FERGlowParameters* P = GraphBuilder.AllocParameters<FERGlowParameters>();
			P->View = View.ViewUniformBuffer; P->SceneTextures = Inputs.SceneTextures;
			P->SceneColorTexture = SceneColor.Texture; P->LinearSampler = Bilinear; P->Input = InputViewport;
			P->InvK = 1.0f / S.K; P->GlowGain = S.GlowGain; P->GlowStencil = S.GlowStencil;
			P->RenderToBuffer = FVector2f(VI.ViewRect.Width(), VI.ViewRect.Height()); P->RenderViewMin = VI.ViewRect.Min;
			P->SourceTexture = GSystemTextures.GetBlackDummy(GraphBuilder); P->CoarseTexture = GSystemTextures.GetBlackDummy(GraphBuilder);
			P->UpScale = 1.2f; P->FinalScale = 1.0f;
			P->TransTexture = Trans ? Trans : GSystemTextures.GetBlackDummy(GraphBuilder); P->TransUV = TransUV;
			P->FogTTexture = FogTex ? FogTex : GSystemTextures.GetWhiteDummy(GraphBuilder); P->FogTUV = FogTUV;
			P->RenderTargets[0] = FRenderTargetBinding(Target, ERenderTargetLoadAction::ENoAction);
			return P;
		};
		auto NewTex = [&](FIntPoint Sz, const TCHAR* Name) {
			return GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(Sz, PF_FloatRGBA, FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource), Name);
		};
		{
			FRDGTextureRef L0 = NewTex(Size, TEXT("ER.Glow.L0"));
			FERGlowParameters* P = Make(L0); P->SourceInvSize = FVector2f(1.0f / Size.X, 1.0f / Size.Y);
			if (Trans)	// v2: ER GLOW = proxy emission (GlowW x E) in ER units
			{
				P->GlowGain = S.GlowProxyGain;
				FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("SourceProxies"), TShaderMapRef<FERGlowSourceTransPS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Size));
			}
			else
			{
				FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Source"), TShaderMapRef<FERGlowSourcePS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Size));
			}
			Levels.Add(L0); Sizes.Add(Size);
		}
		for (int32 l = 1; l < 7; ++l)
		{
			const FIntPoint Prev = Sizes.Last();
			const FIntPoint Sz(FMath::Max(1, (Prev.X + 1) / 2), FMath::Max(1, (Prev.Y + 1) / 2));
			FRDGTextureRef T = NewTex(Sz, TEXT("ER.Glow.Down"));
			FERGlowParameters* P = Make(T); P->SourceTexture = Levels.Last(); P->SourceInvSize = FVector2f(1.0f / Prev.X, 1.0f / Prev.Y);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Down"), TShaderMapRef<FERGlowDownPS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Sz));
			Levels.Add(T); Sizes.Add(Sz);
		}
		FRDGTextureRef Acc = Levels.Last();
		FIntPoint AccSize = Sizes.Last();
		for (int32 l = Levels.Num() - 2; l >= 0; --l)
		{
			FRDGTextureRef T = NewTex(Sizes[l], TEXT("ER.Glow.Up"));
			FERGlowParameters* P = Make(T); P->SourceTexture = Levels[l]; P->SourceInvSize = FVector2f(1.0f / Sizes[l].X, 1.0f / Sizes[l].Y);
			P->CoarseTexture = Acc; P->CoarseInvSize = FVector2f(1.0f / AccSize.X, 1.0f / AccSize.Y);
			P->FinalScale = l == 0 ? 0.38711962f : 1.0f;
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Up"), TShaderMapRef<FERGlowUpPS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Sizes[l]));
			Acc = T; AccSize = Sizes[l];
		}
		Glow = Acc;
	}

	FRDGTextureRef Bloom = nullptr;
	if (S.bBloom)
	{
		// ER: base = half of 1600x900 (800x450), 5 levels ceil-halved, kernels in level texels. Fixed base height 450 keeps the
		// screen-space size of ER's 1600x900 frames at any UE resolution (bloom/README.md section 5, option B).
		RDG_EVENT_SCOPE(GraphBuilder, "ERBloom");
		const FIntPoint Out = SceneColor.ViewRect.Size();
		const float Aspect = (float)Out.X / FMath::Max(1, Out.Y);
		FIntPoint Size(FMath::Max(1, FMath::RoundToInt(450.0f * Aspect)), 450);
		auto NewTex = [&](FIntPoint Sz, const TCHAR* Name) {
			return GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(Sz, PF_FloatRGBA, FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource), Name);
		};
		auto Make = [&](FRDGTextureRef Target, FIntPoint TargetSize) {
			FERBloomParameters* P = GraphBuilder.AllocParameters<FERBloomParameters>();
			P->View = View.ViewUniformBuffer;
			P->SceneColorTexture = SceneColor.Texture; P->LinearSampler = Bilinear; P->Input = InputViewport;
			P->InvK = 1.0f / S.K; P->ExposureTexture = Exposure; P->BrightThreshold = 1.0f;
			P->SourceTexture = GSystemTextures.GetBlackDummy(GraphBuilder); P->CoarseTexture = GSystemTextures.GetBlackDummy(GraphBuilder);
			P->SourceInvSize = FVector2f(1.0f / TargetSize.X, 1.0f / TargetSize.Y); P->TargetInvSize = P->SourceInvSize;
			P->BlurDir = FVector2f(1, 0);
			P->RenderTargets[0] = FRenderTargetBinding(Target, ERenderTargetLoadAction::ENoAction);
			return P;
		};
		auto Blur = [&](FRDGTextureRef Src, FIntPoint Sz) {
			FRDGTextureRef Tmp = NewTex(Sz, TEXT("ER.Bloom.BlurX"));
			FERBloomParameters* PX = Make(Tmp, Sz); PX->SourceTexture = Src; PX->BlurDir = FVector2f(1, 0);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("GaussX %dx%d", Sz.X, Sz.Y), TShaderMapRef<FERBloomGaussPS>(ShaderMap), PX, FIntRect(FIntPoint::ZeroValue, Sz));
			FRDGTextureRef Dst = NewTex(Sz, TEXT("ER.Bloom.Level"));
			FERBloomParameters* PY = Make(Dst, Sz); PY->SourceTexture = Tmp; PY->BlurDir = FVector2f(0, 1);
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("GaussY %dx%d", Sz.X, Sz.Y), TShaderMapRef<FERBloomGaussPS>(ShaderMap), PY, FIntRect(FIntPoint::ZeroValue, Sz));
			return Dst;
		};
		TArray<FRDGTextureRef, TInlineAllocator<5>> Levels;
		TArray<FIntPoint, TInlineAllocator<5>> Sizes;
		{
			FRDGTextureRef Bright = NewTex(Size, TEXT("ER.Bloom.Bright"));
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("BrightPass"), TShaderMapRef<FERBloomBrightPS>(ShaderMap), Make(Bright, Size), FIntRect(FIntPoint::ZeroValue, Size));
			Levels.Add(Blur(Bright, Size)); Sizes.Add(Size);
		}
		for (int32 l = 1; l < 5; ++l)
		{
			const FIntPoint Prev = Sizes.Last();
			const FIntPoint Sz(FMath::Max(1, (Prev.X + 1) / 2), FMath::Max(1, (Prev.Y + 1) / 2));
			FRDGTextureRef Down = NewTex(Sz, TEXT("ER.Bloom.Down"));
			FERBloomParameters* P = Make(Down, Sz); P->SourceTexture = Levels.Last();
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Down %dx%d", Sz.X, Sz.Y), TShaderMapRef<FERBloomDownPS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Sz));
			Levels.Add(Blur(Down, Sz)); Sizes.Add(Sz);
		}
		FRDGTextureRef Acc = Levels.Last();
		for (int32 l = Levels.Num() - 2; l >= 0; --l)
		{
			FRDGTextureRef T = NewTex(Sizes[l], TEXT("ER.Bloom.Up"));
			FERBloomParameters* P = Make(T, Sizes[l]); P->SourceTexture = Levels[l]; P->CoarseTexture = Acc;
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Up %dx%d", Sizes[l].X, Sizes[l].Y), TShaderMapRef<FERBloomUpPS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Sizes[l]));
			Acc = T;
		}
		Bloom = Acc;
	}

	FRDGTextureRef Shafts = nullptr;
	if (S.bLightShafts && S.ShaftEnable > 0.5f && S.ShaftBlurCount > 0)
	{
		// ER: half-resolution sky mask x light-direction weight x AddColor, then ShaftBlurCount radial blurs toward the light
		RDG_EVENT_SCOPE(GraphBuilder, "ERLightShafts");
		const FIntPoint Out = SceneColor.ViewRect.Size();
		const FIntPoint Sz(FMath::Max(1, (Out.X + 1) / 2), FMath::Max(1, (Out.Y + 1) / 2));
		auto NewTex = [&](const TCHAR* Name) {
			return GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(Sz, PF_FloatRGBA, FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource), Name);
		};
		auto Make = [&](FRDGTextureRef Target) {
			FERShaftParameters* P = GraphBuilder.AllocParameters<FERShaftParameters>();
			P->View = View.ViewUniformBuffer; P->SceneTextures = Inputs.SceneTextures;
			P->SceneColorTexture = SceneColor.Texture; P->LinearSampler = TStaticSamplerState<SF_Bilinear, AM_Border, AM_Border, AM_Clamp>::GetRHI();
			P->PointSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
			P->Input = InputViewport; P->InvK = 1.0f / S.K; P->ExposureTexture = Exposure;
			P->ShaftDir = S.ShaftDirUE; P->MaskDepthCm = S.ShaftMaskDepthCm;
			P->SizeW = 1.0f / FMath::Max(1.0f - FMath::Cos(S.ShaftSizeAngle), 1e-5f); P->CenterPower = S.ShaftCenterPower;
			P->AddColor = FVector3f(S.ShaftAdd.R, S.ShaftAdd.G, S.ShaftAdd.B); P->ExposureRate = S.ShaftExposureRate;
			P->MulColor = FVector3f(S.ShaftMul.R, S.ShaftMul.G, S.ShaftMul.B);
			P->ColorSaturate = S.ShaftSaturate; P->ColorThreshold = S.ShaftThreshold;
			P->FadeBegin = S.ShaftFadeBegin; P->FadeEnd = S.ShaftFadeEnd;
			P->TargetInvSize = FVector2f(1.0f / Sz.X, 1.0f / Sz.Y);
			P->SourceTexture = GSystemTextures.GetBlackDummy(GraphBuilder); P->BlurZ = 0; P->BlurW = 0;
			P->RenderTargets[0] = FRenderTargetBinding(Target, ERenderTargetLoadAction::ENoAction);
			return P;
		};
		FRDGTextureRef Cur = NewTex(TEXT("ER.Shaft.Sky"));
		FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("DetectSky"), TShaderMapRef<FERShaftDetectPS>(ShaderMap), Make(Cur), FIntRect(FIntPoint::ZeroValue, Sz));
		for (int32 k = 0; k < S.ShaftBlurCount; ++k)
		{
			FRDGTextureRef Next = NewTex(TEXT("ER.Shaft.Blur"));
			FERShaftParameters* P = Make(Next);
			const float D = FMath::Pow(8.0f, (float)k);
			P->SourceTexture = Cur; P->BlurZ = FMath::Log2(S.ShaftBlurRange) / D; P->BlurW = -S.ShaftBlurFallOff / D;
			FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("Blur%d", k), TShaderMapRef<FERShaftBlurPS>(ShaderMap), P, FIntRect(FIntPoint::ZeroValue, Sz));
			Cur = Next;
		}
		Shafts = Cur;
	}

	FScreenPassRenderTarget Output = Inputs.OverrideOutput;
	if (!Output.IsValid())
	{
		Output = FScreenPassRenderTarget::CreateFromInput(GraphBuilder, SceneColor, View.GetOverwriteLoadAction(), TEXT("ER.Tonemap"));
	}
	const FEREnvSnapshot* Data = (RegionData.IsValid() && RegionData->bReady) ? RegionData.Get() : nullptr;
	FERTonemapPS::FParameters* P = GraphBuilder.AllocParameters<FERTonemapPS::FParameters>();
	P->View = View.ViewUniformBuffer;
	P->SceneColorTexture = SceneColor.Texture;
	P->SceneColorSampler = Bilinear;
	P->Input = InputViewport;
	P->InvK = 1.0f / S.K;
	P->ExposureTexture = Exposure;
	if (S.GradingLut.IsValid() && S.GradingLut->Num() == 16 * 16 * 16 && S.GradingLutSerial != ProfileLutSerial)
	{
		// atmosphere profile LUT (UTODColorLut): upload once per change
		TArray<FVector4f> Rgba;
		Rgba.SetNumUninitialized(16 * 16 * 16);
		for (int32 i = 0; i < Rgba.Num(); ++i)
		{
			const FVector3f& V = (*S.GradingLut)[i];
			Rgba[i] = FVector4f(V.X, V.Y, V.Z, 1.0f);
		}
		FRHICommandListImmediate& RHICmdList = FRHICommandListImmediate::Get();
		ProfileLut = RHICmdList.CreateTexture(FRHITextureCreateDesc::Create3D(TEXT("ER_ProfileGradingLut"), 16, 16, 16, PF_A32B32G32R32F)
			.SetFlags(ETextureCreateFlags::ShaderResource).SetInitialState(ERHIAccess::SRVMask));
		RHICmdList.UpdateTexture3D(ProfileLut, 0, FUpdateTextureRegion3D(0, 0, 0, 0, 0, 0, 16, 16, 16), 16 * sizeof(FVector4f), 16 * 16 * sizeof(FVector4f), (const uint8*)Rgba.GetData());
		ProfileLutSerial = S.GradingLutSerial;
	}
	FRHITexture* LutRHI = (S.GradingLut.IsValid() && ProfileLut.IsValid()) ? ProfileLut.GetReference() : (Data && Data->GradingLut.IsValid() ? Data->GradingLut.GetReference() : nullptr);
	const bool bLut = S.bApplyGradingLut && LutRHI != nullptr;
	P->LutTexture = bLut ? LutRHI : GBlackVolumeTexture->TextureRHI.GetReference();
	P->LutSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
	P->bApplyLut = bLut ? 1 : 0;
	P->bGlow = Glow ? 1 : 0;
	P->DebugView = S.DebugView;
	P->GlowTexture = Glow ? Glow : GSystemTextures.GetBlackDummy(GraphBuilder);
	P->bBloom = Bloom ? 1 : 0;
	P->BloomWeight = 0.05f;	// ER g_vBloomFinalColor (every captured frame)
	P->BloomTexture = Bloom ? Bloom : GSystemTextures.GetBlackDummy(GraphBuilder);
	P->bShafts = Shafts ? 1 : 0;
	P->ShaftTexture = Shafts ? Shafts : GSystemTextures.GetBlackDummy(GraphBuilder);
	P->ReinhardContrast = S.ReinhardContrast;
	{	// ER g_mtxColorMultiplyer from GPARAM ColorH/S/V: V * saturation(S, Rec.709 luma) * hue rotation about the grey axis.
		// Fitted on the Altus / Caelid noon frames (H 0.375, V 1.125): -0.6853 deg per H unit, max entry error 0.003 (WE-003).
		const float Th = FMath::DegreesToRadians(-0.6853f * S.ColorH), Cs = FMath::Cos(Th), Sn = FMath::Sin(Th);
		const float K = (1 - Cs) / 3.0f, Q = Sn * UE_INV_SQRT_3;
		const FMatrix44f Rot(FPlane4f(Cs + K, K - Q, K + Q, 0), FPlane4f(K + Q, Cs + K, K - Q, 0), FPlane4f(K - Q, K + Q, Cs + K, 0), FPlane4f(0, 0, 0, 1));
		const FVector3f Lw(0.2126f, 0.7152f, 0.0722f);
		const float Sa = S.ColorS;
		const FMatrix44f Sat(FPlane4f(Lw.X * (1 - Sa) + Sa, Lw.Y * (1 - Sa), Lw.Z * (1 - Sa), 0), FPlane4f(Lw.X * (1 - Sa), Lw.Y * (1 - Sa) + Sa, Lw.Z * (1 - Sa), 0),
			FPlane4f(Lw.X * (1 - Sa), Lw.Y * (1 - Sa), Lw.Z * (1 - Sa) + Sa, 0), FPlane4f(0, 0, 0, 1));
		FMatrix44f Mx = FMatrix44f::Identity;	// rows: out.c = dot(row c, in)
		for (int32 r = 0; r < 3; ++r)
			for (int32 c = 0; c < 3; ++c)
				Mx.M[r][c] = S.ColorV * (Sat.M[r][0] * Rot.M[0][c] + Sat.M[r][1] * Rot.M[1][c] + Sat.M[r][2] * Rot.M[2][c]);
		const FLinearColor& Sc = S.ColorScale;	// weather 83 frame68775: matrix = diag(0.82, 0.937, 1.0) with H 0, S 1, V 1
		P->ColorMatrix0 = FVector4f(Mx.M[0][0], Mx.M[0][1], Mx.M[0][2], 0) * Sc.R;
		P->ColorMatrix1 = FVector4f(Mx.M[1][0], Mx.M[1][1], Mx.M[1][2], 0) * Sc.G;
		P->ColorMatrix2 = FVector4f(Mx.M[2][0], Mx.M[2][1], Mx.M[2][2], 0) * Sc.B;
	}
	const float Aspect = (float)SceneColor.ViewRect.Width() / FMath::Max(1, SceneColor.ViewRect.Height());
	P->VignetteParam = FVector4f(Aspect / (1.0f + S.VignetteShape), 1.0f + S.VignetteShape, S.VignettePower / S.VignetteRange, -1.0f / 3.0f);
	// er_post.json post_oetf: captured RG = (0, 0, -0.0005, -0.00015), B = (-0.001, -0.0003) for dispersion (0.001, 0.0003)
	P->ChromaticRG = FVector4f(0, 0, -0.5f * S.LateralDispersion.X, -0.5f * S.LateralDispersion.Y);
	P->ChromaticB = FVector2f(-S.LateralDispersion.X, -S.LateralDispersion.Y);
	P->DisplayGamma = S.DisplayGamma;
	P->Veil = FVector4f(S.PresenceVeil.R, S.PresenceVeil.G, S.PresenceVeil.B, S.PresenceVeil.A);
	P->RenderTargets[0] = Output.GetRenderTargetBinding();
	FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("ERTonemap"), TShaderMapRef<FERTonemapPS>(ShaderMap), P, Output.ViewRect);
	return MoveTemp(Output);
}

/**
 * EM-001 11-18: ER lighting (ERSSAO, envmap regions + water IBL/SH fill, ambient composite, local lights) right after the base pass,
 * i.e. before UE's translucency. ER composites its lighting (GXLightComposite) before the forward water / translucent draws, which
 * cover it; run after translucency (PrePostProcess, the 10-01 layout) the composite added the lit seabed / terrain behind every
 * alpha-blended surface on top of it (seabed blocks showed through the sea). All passes add to scene colour, so opaque pixels are
 * unchanged by the move; fog, glow and the tone map stay in PrePostProcess (ER fogs after the water).
 */
