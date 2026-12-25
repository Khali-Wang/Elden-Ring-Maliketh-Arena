#include "ERPipelinePrivate.h"
#include "Serialization/BulkData.h"

// GPU cache of probe textures: created on demand from the snapshot payloads, evicted least recently used.

using namespace ERPipelineDetail;

bool FERPipelineExtension::IsProbeCached(const FERProbe& P, int32 Slot) const
{
	if (!P.HasSlot(Slot))
	{
		return true;	// nothing to upload
	}
	return ProbeCache.Contains(TTuple<FObjectKey, const void*, int64>(P.Source[Slot], static_cast<const void*>(P.SlotAsset[Slot]), P.Offset));
}

bool FERPipelineExtension::TouchProbeCandidate(const FERProbe& P, int32 Slot)
{
	if (!P.HasSlot(Slot))
	{
		return true;
	}
	FProbeTextures* Found = ProbeCache.Find(TTuple<FObjectKey, const void*, int64>(P.Source[Slot], static_cast<const void*>(P.SlotAsset[Slot]), P.Offset));
	if (Found)
	{
		Found->KeepFrame = GFrameCounterRenderThread;
	}
	return Found != nullptr;
}

FERPipelineExtension::FProbeTextures* FERPipelineExtension::UploadProbe(const FProbeKey& Key, int32 Probe, int32 Slot, const FIntVector& D, const uint8* Src, bool bPrefetch)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_ProbeUpload);
	++ProbeUploads;
	ProbeUploadsPrefetch += bPrefetch ? 1 : 0;
	constexpr int32 PCubeSize = 128, PCubeMips = 5;
	int64 CubeBytes = 0;
	const uint32 RowPitch = (D.X / 4) * 16;
	const uint32 SlicePitch = RowPitch * (D.Y / 4);
	const int64 IvBytes = int64(SlicePitch) * D.Z;
	FRHICommandListImmediate& RHICmdList = FRHICommandListImmediate::Get();
	FProbeTextures T;
	const FString Name = FString::Printf(TEXT("ER_GILM%04d_s%02d"), Probe, Slot);
	T.Cube = RHICmdList.CreateTexture(FRHITextureCreateDesc::CreateCube(*Name, PCubeSize, PF_BC6H).SetNumMips(PCubeMips)
		.SetFlags(ETextureCreateFlags::ShaderResource).SetInitialState(ERHIAccess::SRVMask));
	for (int32 Face = 0; Face < 6; ++Face)
	{
		for (int32 Mip = 0; Mip < PCubeMips; ++Mip)
		{
			const int32 Blocks = FMath::Max(1, (PCubeSize >> Mip) / 4);
			const int32 Row = Blocks * 16;
			uint32 DestStride = 0;
			uint8* Dest = (uint8*)RHICmdList.LockTextureCubeFace(T.Cube, Face, 0, Mip, RLM_WriteOnly, DestStride, false);
			for (int32 r = 0; r < Blocks; ++r)
			{
				FMemory::Memcpy(Dest + r * DestStride, Src + r * Row, Row);
			}
			RHICmdList.UnlockTextureCubeFace(T.Cube, Face, 0, Mip, false);
			Src += Blocks * Row;
			CubeBytes += Blocks * Row;
		}
	}
	for (int32 a = 0; a < 4; ++a)
	{
		const FString VolName = FString::Printf(TEXT("ER_GIIV%04d_s%02d_%c"), Probe, Slot, TEXT("XYZW")[a]);
		T.Iv[a] = RHICmdList.CreateTexture(FRHITextureCreateDesc::Create3D(*VolName, D.X, D.Y, D.Z, PF_BC7)
			.SetFlags(ETextureCreateFlags::ShaderResource).SetInitialState(ERHIAccess::SRVMask));
		RHICmdList.UpdateTexture3D(T.Iv[a], 0, FUpdateTextureRegion3D(0, 0, 0, 0, 0, 0, D.X, D.Y, D.Z), RowPitch, SlicePitch, Src);
		Src += IvBytes;
	}
	T.Bytes = CubeBytes + 4 * IvBytes;
	T.LastFrame = GFrameCounterRenderThread;
	T.bPrefetched = bPrefetch;
	T.KeepFrame = bPrefetch ? GFrameCounterRenderThread : 0;
	ProbeCacheBytes += T.Bytes;
	return &ProbeCache.Add(Key, MoveTemp(T));
}

FERPipelineExtension::FProbeTextures* FERPipelineExtension::GetProbeTextures(const FERProbe& P, int32 Slot, bool bPrefetch, double Dist2)
{
	if (!P.HasSlot(Slot))
	{
		return nullptr;
	}
	const void* Owner = static_cast<const void*>(P.SlotAsset[Slot]);
	const FProbeKey Key(P.Source[Slot], Owner, P.Offset);
	if (FProbeTextures* Found = ProbeCache.Find(Key))
	{
		if (!bPrefetch)
		{
			Found->LastFrame = GFrameCounterRenderThread;
			Found->bPrefetched = false;	// used by a draw: from now on an ordinary LRU entry
		}
		return Found;
	}
	constexpr int32 PCubeSize = 128, PCubeMips = 5;
	int64 CubeBytes = 0;
	for (int32 Mip = 0; Mip < PCubeMips; ++Mip)
	{
		const int32 Blocks = FMath::Max(1, (PCubeSize >> Mip) / 4);
		CubeBytes += Blocks * Blocks * 16;
	}
	CubeBytes *= 6;
	const FIntVector D = P.IvDims;
	const int64 IvBytes = int64((D.X / 4) * 16) * (D.Y / 4) * D.Z;
	const int64 Total = CubeBytes + 4 * IvBytes;
	if (CVarERPerfProbeAsync.GetValueOnRenderThread() != 0 && !P.IsInMemory(Slot))
	{
		// 2026-11-25 (region-enter hitch): never read from disk here. Entering a dungeon region enabled hundreds of boxes in one
		// frame and each probe was read (blocking) and uploaded on the spot: 95-322 probes, 74-344 ms on the render thread, and
		// the frame after stalled as long again (RHI thread / visibility tasks). Now the box is skipped until its probe is in.
		const uint64 Now = GFrameCounterRenderThread;
		if (FProbeRead* R = ProbeReads.Find(Key))
		{
			R->LastAskFrame = Now;
			R->Dist2 = Dist2;
			if (!bPrefetch)
			{
				R->LastDrawFrame = Now;
			}
			return nullptr;
		}
		FProbeWant& W = ProbeWants.AddDefaulted_GetRef();
		W.Key = Key;
		W.P = &P;
		W.Slot = Slot;
		W.Size = Total;
		W.Dist2 = Dist2;
		W.bPrefetch = bPrefetch;
		return nullptr;
	}
	// PF-002: only this probe's range is read (lazy slot assets never load the whole 7-slot payload)
	TArray<uint8> Bytes;
	if (!P.Read(Slot, Total, Bytes))
	{
		return nullptr;
	}
	return UploadProbe(Key, P.Probe, Slot, D, Bytes.GetData(), bPrefetch);
}

static void ERDeleteProbeRequest(IBulkDataIORequest*& Request, bool bCancel)
{
	if (Request)
	{
		if (bCancel)
		{
			Request->Cancel();
			Request->WaitCompletion(5.0f);	// the request writes into our buffer: never free that while the read can still land
		}
		delete Request;
		Request = nullptr;
	}
}

void FERPipelineExtension::StartProbeReads()
{
	if (ProbeWants.Num() == 0)
	{
		return;
	}
	TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_ProbeReadStart);
	// draws before prefetch, nearest box first
	ProbeWants.Sort([](const FProbeWant& A, const FProbeWant& B) { return A.bPrefetch != B.bPrefetch ? !A.bPrefetch : A.Dist2 < B.Dist2; });
	const int32 MaxInFlight = FMath::Max(1, CVarERPerfProbeReadsInFlight.GetValueOnRenderThread());
	const uint64 Now = GFrameCounterRenderThread;
	const double Start = FPlatformTime::Seconds();
	int32 Started = 0;
	for (const FProbeWant& W : ProbeWants)
	{
		if (FProbeRead* Existing = ProbeReads.Find(W.Key))	// two boxes (or two views) asked for the same probe this frame
		{
			Existing->LastAskFrame = Now;
			if (!W.bPrefetch)
			{
				Existing->LastDrawFrame = Now;
			}
			continue;
		}
		// opening the read is not free (a file handle per request): at most ~1 ms of starts per frame, and a bounded number in flight
		// (each holds its bytes in memory, ~1.3 MB, until uploaded)
		// the prefetch may hold only half of the slots, so a draw never waits behind a full queue of prefetch reads
		if (ProbeReads.Num() >= (W.bPrefetch ? FMath::Max(1, MaxInFlight / 2) : MaxInFlight) || (Started > 0 && FPlatformTime::Seconds() - Start >= 0.001))
		{
			break;
		}
		FProbeRead R;
		R.Buffer.SetNumUninitialized(W.Size);
		R.Request = W.P->StartRead(W.Slot, W.Size, R.Buffer.GetData());
		if (!R.Request)
		{
			continue;	// could not start (or loaded meanwhile: the next ask takes the in-memory path)
		}
		R.Probe = W.P->Probe;
		R.Slot = W.Slot;
		R.IvDims = W.P->IvDims;
		R.Dist2 = W.Dist2;
		R.LastAskFrame = Now;
		R.LastDrawFrame = W.bPrefetch ? 0 : Now;
		ProbeReads.Add(W.Key, MoveTemp(R));	// the TArray move keeps the heap block the request writes into
		++Started;
	}
	ProbeWants.Reset();
}

void FERPipelineExtension::PumpProbeReads()
{
	const uint64 Now = GFrameCounterRenderThread;
	if (ProbePumpFrame == Now)
	{
		return;	// once per render frame, not per view
	}
	ProbePumpFrame = Now;
	ProbeWants.Reset();	// wants of a view that never reached StartProbeReads hold pointers of that frame only
	if (ProbeReads.Num() == 0)
	{
		return;
	}
	TRACE_CPUPROFILER_EVENT_SCOPE(ERRT_ProbePump);
	TArray<TPair<double, FProbeKey>, TInlineAllocator<64>> Ready;
	for (auto It = ProbeReads.CreateIterator(); It; ++It)
	{
		FProbeRead& R = It.Value();
		const bool bStale = R.LastAskFrame + 600 < Now;	// the camera went elsewhere
		if (!R.Request->PollCompletion())
		{
			if (bStale && !R.bCancelled)
			{
				R.Request->Cancel();
				R.bCancelled = true;
			}
			continue;
		}
		if (!R.bDone)
		{
			R.bDone = true;
			R.bOk = !R.bCancelled && R.Request->GetReadResults() != nullptr && R.Request->GetSize() == R.Buffer.Num();
		}
		if (!R.bOk || bStale)
		{
			ERDeleteProbeRequest(R.Request, false);
			It.RemoveCurrent();
			continue;
		}
		const bool bDraw = R.LastDrawFrame != 0 && R.LastDrawFrame + 2 >= Now;
		Ready.Emplace((bDraw ? 0.0 : 1.0e30) + R.Dist2, It.Key());
	}
	if (Ready.Num() == 0)
	{
		return;
	}
	Ready.Sort([](const TPair<double, FProbeKey>& A, const TPair<double, FProbeKey>& B) { return A.Key < B.Key; });
	const double Limit = FMath::Max(0.1f, CVarERPerfProbeUploadMs.GetValueOnRenderThread()) / 1000.0;
	const double Start = FPlatformTime::Seconds();
	int32 Uploaded = 0;
	for (const TPair<double, FProbeKey>& E : Ready)
	{
		if (Uploaded > 0 && FPlatformTime::Seconds() - Start >= Limit)
		{
			break;	// the rest stays buffered for the next frames
		}
		FProbeRead R;
		if (!ProbeReads.RemoveAndCopyValue(E.Value, R))
		{
			continue;
		}
		if (!ProbeCache.Contains(E.Value))
		{
			UploadProbe(E.Value, R.Probe, R.Slot, R.IvDims, R.Buffer.GetData(), E.Key >= 1.0e30);
		}
		ERDeleteProbeRequest(R.Request, false);
		++Uploaded;
	}
}

FERPipelineExtension::~FERPipelineExtension()
{
	for (auto& E : ProbeReads)
	{
		ERDeleteProbeRequest(E.Value.Request, true);
	}
	ProbeReads.Reset();
}

void FERPipelineExtension::EvictProbeTextures()
{
	// PF-002 (2026-10-15): the old rule dropped every probe unused for 300 frames, so boxes that panned out of view and back were read
	// and uploaded again (6,096 uploads, 2.9 ms/frame, spikes to 42 ms in a 25 s overworld flight). Now: least recently used first,
	// only while the cache is over r.ERRender.Perf.ProbeCacheMB; r.ERRender.Perf.ProbeCacheMB 0 restores the 300-frame rule.
	const uint64 Now = GFrameCounterRenderThread;
	const int64 Budget = ProbeCacheBudgetBytes();
	if (Budget == 0)
	{
		for (auto It = ProbeCache.CreateIterator(); It; ++It)
		{
			if (Now > It.Value().LastFrame + 300)
			{
				ProbeCacheBytes -= It.Value().Bytes;
				It.RemoveCurrent();
			}
		}
		return;
	}
	if (ProbeCacheBytes <= Budget || Now < NextProbeEvictFrame)
	{
		return;
	}
	NextProbeEvictFrame = Now + 30;
	TArray<TPair<uint64, TTuple<FObjectKey, const void*, int64>>> Order;
	Order.Reserve(ProbeCache.Num());
	for (const auto& E : ProbeCache)
	{
		if (E.Value.LastFrame + 2 < Now)	// never what this or the previous frame bound
		{
			Order.Add({ E.Value.LastFrame, E.Key });
		}
	}
	// 2026-11-25: prefetched entries no draw has used yet go first (oldest first), then the ordinary LRU order
	Order.Sort([this](const auto& A, const auto& B)
	{
		const FProbeTextures* TA = ProbeCache.Find(A.Value);
		const FProbeTextures* TB = ProbeCache.Find(B.Value);
		// v3: prefetched entries first (unchanged), then ordinary entries, ordinary entries that are current prefetch candidates
		// (boxes of the dungeon the camera is next to, e.g. just left) last, so leaving and re-entering does not upload them again
		const uint64 N = GFrameCounterRenderThread;
		const int32 CA = (TA && TA->bPrefetched) ? 0 : (TA && TA->KeepFrame + 2 >= N) ? 2 : 1;
		const int32 CB = (TB && TB->bPrefetched) ? 0 : (TB && TB->KeepFrame + 2 >= N) ? 2 : 1;
		return CA != CB ? CA < CB : A.Key < B.Key;
	});
	const int64 Target = Budget - Budget / 8;	// hysteresis: drop to 7/8 of the budget
	for (const auto& O : Order)
	{
		if (ProbeCacheBytes <= Target)
		{
			break;
		}
		if (const FProbeTextures* T = ProbeCache.Find(O.Value))
		{
			ProbeCacheBytes -= T->Bytes;
			ProbeCache.Remove(O.Value);
		}
	}
}

void FERPipelineExtension::FreeStaleProbes(int64 TargetBytes, uint64 MinAgeFrames)
{
	const uint64 Now = GFrameCounterRenderThread;
	TArray<TPair<uint64, TTuple<FObjectKey, const void*, int64>>> Order;
	for (const auto& E : ProbeCache)
	{
		if (!E.Value.bPrefetched && E.Value.LastFrame + MinAgeFrames < Now && E.Value.KeepFrame + 2 < Now)	// v3: never a current candidate
		{
			Order.Add({ E.Value.LastFrame, E.Key });
		}
	}
	Order.Sort([](const auto& A, const auto& B) { return A.Key < B.Key; });
	for (const auto& O : Order)
	{
		if (ProbeCacheBytes <= TargetBytes)
		{
			break;
		}
		if (const FProbeTextures* T = ProbeCache.Find(O.Value))
		{
			ProbeCacheBytes -= T->Bytes;
			ProbeCache.Remove(O.Value);
		}
	}
}

int64 FERPipelineExtension::ProbeCacheBudgetBytes() const
{
	int32 BudgetMB = CVarERPerfProbeCacheMB.GetValueOnRenderThread();
	if (BudgetMB < 0)
	{
		static const int32 AutoMB = []()
		{
			FTextureMemoryStats Stats;
			RHIGetTextureMemoryStats(Stats);
			return Stats.DedicatedVideoMemory >= (int64(20) << 30) ? 2048 : 1024;
		}();
		BudgetMB = AutoMB;
	}
	return int64(BudgetMB) << 20;
}
