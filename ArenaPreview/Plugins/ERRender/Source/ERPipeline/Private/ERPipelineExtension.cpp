#include "ERPipelineExtension.h"
#include "ERPipelinePrivate.h"

// Render layer entry: frame state and snapshot hand-over, view setup, the hooks that say when the stages run, scene-colour dumps.
// Stage order (fixed): after the base pass - ERPipelineLighting.cpp; before post processing - ERPipelineFog.cpp;
// tone-map replacement - ERPipelinePost.cpp.

using namespace ERPipelineDetail;

FERPipelineExtension::FERPipelineExtension(const FAutoRegister& AutoRegister, UWorld* InWorld)
	: FWorldSceneViewExtension(AutoRegister, InWorld)
{
}

void FERPipelineExtension::SetState(const FERFrameState& InState)
{
	FScopeLock Lock(&StateLock);
	State = InState;
}

void FERPipelineExtension::SetRegionData(TSharedPtr<FEREnvSnapshot, ESPMode::ThreadSafe> InData)
{
	ENQUEUE_RENDER_COMMAND(ERRenderSetRegionData)([this, InData](FRHICommandListImmediate& RHICmdList)
	{
		if (InData.IsValid() && !InData->bReady)
		{
			InData->InitRHI(RHICmdList);
		}
		if (RegionData != InData && (!RegionData.IsValid() || !InData.IsValid() || RegionData->RoomSignature != InData->RoomSignature
			|| RegionData->RoomRegions.Num() != InData->RoomRegions.Num() || RegionData->RoomSignature == 0))
		{
			// room indices are per snapshot: a cached (inherited) room of the previous snapshot would select the wrong room
			ViewRoom.Reset();
			for (TPair<uint32, FPostView>& PV : PostViews)
			{
				PV.Value.Room = INDEX_NONE;
			}
		}
		RegionData = InData;
	});
}




void FERPipelineExtension::SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView)
{
	FScopeLock Lock(&ViewLock);
	// game thread: the camera that picks the area atmosphere (scene captures, reflection captures do not count)
	if (InView.bIsSceneCapture || InView.bIsReflectionCapture || InView.bIsPlanarReflection || InView.bIsVirtualTexture)
	{
		return;
	}
	LastViewOrigin = InView.ViewMatrices.GetViewOrigin();
	bHaveViewOrigin = true;
}

bool FERPipelineExtension::GetLastViewOrigin(FVector& Out) const
{
	FScopeLock Lock(&ViewLock);
	Out = LastViewOrigin;
	return bHaveViewOrigin;
}

bool FERPipelineExtension::IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const
{
	FScopeLock Lock(&StateLock);
	return (State.bEnabled || !State.DumpRequest.IsEmpty()) && FWorldSceneViewExtension::IsActiveThisFrame_Internal(Context);
}

void FERPipelineExtension::EnqueueDump(FRDGBuilder& GraphBuilder, const FSceneView& View, FRDGTextureRef SceneColor, const FIntRect& ViewRect, const FERFrameState& S)
{
	TArray<FString> Parts;
	S.DumpRequest.ParseIntoArray(Parts, TEXT("|"));
	if (Parts.Num() != 3 || S.DumpRequest == LastDumpRequest)
	{
		return;
	}
	// match the output size (screenshots render at the screen percentage; the dump is at render resolution)
	if (View.UnscaledViewRect.Width() != FCString::Atoi(*Parts[1]) || View.UnscaledViewRect.Height() != FCString::Atoi(*Parts[2]))
	{
		return;
	}
	LastDumpRequest = S.DumpRequest;
	FPendingDump D;
	D.Readback = MakeUnique<FRHIGPUTextureReadback>(TEXT("ERRenderDump"));
	D.Path = Parts[0];
	D.Size = ViewRect.Size();
	const EPixelFormat Format = SceneColor->Desc.Format;
	D.BytesPerPixel = GPixelFormats[Format].BlockBytes;
	D.Meta = FString::Printf(TEXT("{\"format\": \"%s\", \"width\": %d, \"height\": %d, \"bytes_per_pixel\": %d, \"pre_exposure\": %.9g, \"K\": %.9g, \"debug_view\": %d, \"enabled\": %d, \"region_data\": %d, \"view_rect\": [%d, %d, %d, %d], \"scene_lum_scale\": %.9g, \"frame_dt\": %.6g, \"slot_a\": %d, \"slot_b\": %d, \"ratio\": %.6g}"),
		GPixelFormats[Format].Name, D.Size.X, D.Size.Y, D.BytesPerPixel, static_cast<const FViewInfo&>(View).PreExposure, S.K, S.DebugView, S.bEnabled ? 1 : 0,
		(RegionData.IsValid() && RegionData->bReady) ? 1 : 0, ViewRect.Min.X, ViewRect.Min.Y, ViewRect.Max.X, ViewRect.Max.Y,
		LastSceneLumScale.load(), View.Family ? View.Family->Time.GetDeltaRealTimeSeconds() : 0.0f, S.SlotA, S.SlotB, S.InterpRatio);
	AddEnqueueCopyPass(GraphBuilder, D.Readback.Get(), SceneColor, FResolveRect(ViewRect));
	PendingDumps.Add(MoveTemp(D));
}

void FERPipelineExtension::SubscribeToPostProcessingPass(EPostProcessingPass Pass, const FSceneView& InView, FPostProcessingPassDelegateArray& InOutPassCallbacks, bool bIsPassEnabled)
{
	if (Pass != EPostProcessingPass::ReplacingTonemapper || !bIsPassEnabled || !IsERView(InView))
	{
		return;
	}
	FScopeLock Lock(&StateLock);
	if (State.bEnabled && State.bReplaceTonemapper)
	{
		InOutPassCallbacks.Add(FPostProcessingPassDelegate::CreateRaw(this, &FERPipelineExtension::Tonemap_RenderThread));
	}
}

void FERPipelineExtension::PollDumps()
{
	for (int32 i = PendingDumps.Num() - 1; i >= 0; --i)
	{
		FPendingDump& D = PendingDumps[i];
		if (!D.Readback->IsReady())
		{
			continue;
		}
		int32 RowPitch = 0;
		const uint8* Src = (const uint8*)D.Readback->Lock(RowPitch);
		TArray<uint8> Bytes;
		Bytes.SetNumUninitialized(D.Size.X * D.Size.Y * D.BytesPerPixel);
		for (int32 y = 0; y < D.Size.Y; ++y)
		{
			FMemory::Memcpy(Bytes.GetData() + y * D.Size.X * D.BytesPerPixel, Src + y * RowPitch * D.BytesPerPixel, D.Size.X * D.BytesPerPixel);
		}
		D.Readback->Unlock();
		FFileHelper::SaveArrayToFile(Bytes, *(D.Path + TEXT(".bin")));
		FFileHelper::SaveStringToFile(D.Meta, *(D.Path + TEXT(".json")));
		PendingDumps.RemoveAt(i);
	}
}
