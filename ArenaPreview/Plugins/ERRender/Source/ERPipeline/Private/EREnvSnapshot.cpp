#include "EREnvSnapshot.h"
#include "HAL/PlatformTime.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Crc.h"
#include "Misc/ScopeLock.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Engine/Texture2D.h"
#include "TextureResource.h"
#include "RHICommandList.h"

DEFINE_LOG_CATEGORY_STATIC(LogERRegionData, Log, All);

int64 FERProbe::SlotBytes(int32 Slot) const
{
	if (Slot < 0 || Slot >= 7)
	{
		return 0;
	}
	return SlotAsset[Slot] ? SlotAsset[Slot]->GetPayloadNumBytes() : 0;
}

bool FERProbe::Read(int32 Slot, int64 Size, TArray<uint8>& Out) const
{
	if (!HasSlot(Slot) || Offset + Size > SlotBytes(Slot))
	{
		return false;
	}
	return SlotAsset[Slot]->ReadPayloadRange(Offset, Size, Out);
}

bool FERProbe::IsInMemory(int32 Slot) const
{
	return !HasSlot(Slot) || SlotAsset[Slot]->IsPayloadInMemory();
}

IBulkDataIORequest* FERProbe::StartRead(int32 Slot, int64 Size, uint8* Dest) const
{
	if (!HasSlot(Slot) || Offset + Size > SlotBytes(Slot))
	{
		return nullptr;
	}
	return SlotAsset[Slot]->StartPayloadRead(Offset, Size, Dest);
}

static TAutoConsoleVariable<int32> CVarERPerfUseIndex(TEXT("r.ERRender.Perf.UseIndex"), 1,
	TEXT("PF-004: 1 = grid lookups for rooms and fog-volume gates (identical results); 0 = the former full scans (A/B)."), ECVF_RenderThreadSafe);
bool ERRegionDataUseIndex() { return CVarERPerfUseIndex.GetValueOnAnyThread() != 0; }

static TAutoConsoleVariable<int32> CVarERPerfVerifyIndex(TEXT("r.ERRender.Perf.VerifyIndex"), 0,
	TEXT("PF-004: 1 = run the former full scans next to the grid lookups (rooms, fog-volume gates) and log any difference."), ECVF_RenderThreadSafe);

bool FERFogVolume::VerifyGate(const FVector& P, double AboveCm, bool bGrid) const
{
	if (CVarERPerfVerifyIndex.GetValueOnAnyThread() == 0 || !GateGrid.IsValid())
	{
		return bGrid;
	}
	bool bScan = false;
	for (const FBox& G : GateBoxes)
	{
		if (P.X >= G.Min.X && P.X <= G.Max.X && P.Y >= G.Min.Y && P.Y <= G.Max.Y && P.Z >= G.Min.Z && P.Z <= G.Max.Z + AboveCm) { bScan = true; break; }
	}
	if (bScan != bGrid)
	{
		UE_LOG(LogERRegionData, Error, TEXT("PF-004 VerifyIndex: gate mismatch at %s (grid %d scan %d)"), *P.ToString(), bGrid, bScan);
	}
	else
	{
		UE_LOG(LogERRegionData, Verbose, TEXT("PF-004 VerifyIndex: gate ok"));
	}
	return bGrid;
}

static int32 FindRoomScan(const TArray<FERRoomBox>& RoomBoxes, const FVector& P)
{
	int32 Best = INDEX_NONE;
	double BestFloor = -TNumericLimits<double>::Max();
	for (const FERRoomBox& Bx : RoomBoxes)
	{
		if (Bx.Bounds.IsInsideOrOn(P) && Bx.Bounds.Min.Z > BestFloor)
		{
			BestFloor = Bx.Bounds.Min.Z;
			Best = Bx.Region;
		}
	}
	return Best;
}

int32 FEREnvSnapshot::FindRoom(const FVector& P) const
{
	int32 Best = INDEX_NONE;
	double BestFloor = -TNumericLimits<double>::Max();
	if (!RoomGrid.IsValid() || !ERRegionDataUseIndex())
	{
		for (const FERRoomBox& Bx : RoomBoxes)
		{
			if (Bx.Bounds.IsInsideOrOn(P) && Bx.Bounds.Min.Z > BestFloor)
			{
				BestFloor = Bx.Bounds.Min.Z;
				Best = Bx.Region;
			}
		}
		return Best;
	}
	// PF-004: same rule as the scan above (highest floor; on equal floors the lowest box index wins), over the grid candidates
	int32 BestIndex = MAX_int32;
	RoomGrid->ForEach(P, [&](int32 i)
	{
		const FERRoomBox& Bx = RoomBoxes[i];
		if (Bx.Bounds.IsInsideOrOn(P) && (Bx.Bounds.Min.Z > BestFloor || (Bx.Bounds.Min.Z == BestFloor && i < BestIndex)))
		{
			BestFloor = Bx.Bounds.Min.Z;
			BestIndex = i;
			Best = Bx.Region;
		}
		return false;
	});
	if (CVarERPerfVerifyIndex.GetValueOnAnyThread() != 0)
	{
		static uint64 Checks = 0, Bad = 0;
		++Checks;
		const int32 Scan = FindRoomScan(RoomBoxes, P);
		if (Scan != Best)
		{
			++Bad;
			UE_LOG(LogERRegionData, Error, TEXT("PF-004 VerifyIndex: room mismatch at %s (grid %d scan %d)"), *P.ToString(), Best, Scan);
		}
		if ((Checks & 255) == 0)
		{
			UE_LOG(LogERRegionData, Log, TEXT("PF-004 VerifyIndex: %llu room lookups checked, %llu mismatches (last room %d)"), Checks, Bad, Best);
		}
	}
	return Best;
}

namespace ERRegionDataIndex
{
	uint32 HashBoxes(int32 Num, TFunctionRef<FBox(int32)> GetBox)
	{
		uint32 H = GetTypeHash(Num);
		for (int32 i = 0; i < Num; ++i)
		{
			const FBox B = GetBox(i);
			H = FCrc::MemCrc32(&B.Min, sizeof(FVector), H);
			H = FCrc::MemCrc32(&B.Max, sizeof(FVector), H);
		}
		return H;
	}
	// The last grids built, by box-list hash: a snapshot rebuild with unchanged rooms (designer drags a light or a fog volume, the
	// snapshot is rebuilt every frame of the drag) reuses them instead of re-gridding 276k boxes. Game thread only.
	struct FCacheEntry { uint32 Hash = 0; int32 Num = -1; TSharedPtr<const FERBoxGrid, ESPMode::ThreadSafe> Grid; };
	TSharedPtr<const FERBoxGrid, ESPMode::ThreadSafe> GetGrid(TArray<FCacheEntry>& Cache, int32 Num, TFunctionRef<FBox(int32)> GetBox)
	{
		const uint32 H = HashBoxes(Num, GetBox);
		for (const FCacheEntry& E : Cache)
		{
			if (E.Hash == H && E.Num == Num)
			{
				return E.Grid;
			}
		}
		TSharedPtr<FERBoxGrid, ESPMode::ThreadSafe> G = MakeShared<FERBoxGrid, ESPMode::ThreadSafe>();
		G->Build(Num, [&GetBox](int32 i) { return GetBox(i); });
		if (Cache.Num() >= 32)
		{
			Cache.RemoveAt(0);
		}
		Cache.Add({ H, Num, G });
		return G;
	}
}

void FEREnvSnapshot::BuildIndices()
{
	static FCriticalSection CacheLock;	// snapshots are built on the game thread; the lock only guards against a future async caller
	FScopeLock Lock(&CacheLock);
	static TArray<ERRegionDataIndex::FCacheEntry> RoomCache, GateCache;
	RoomGrid.Reset();
	if (RoomBoxes.Num() >= 64)
	{
		RoomGrid = ERRegionDataIndex::GetGrid(RoomCache, RoomBoxes.Num(), [this](int32 i) { return RoomBoxes[i].Bounds; });
	}
	// volumes of one level share the same gate list: one grid per distinct list
	TMap<const TArray<FBox>*, TSharedPtr<const FERBoxGrid, ESPMode::ThreadSafe>> Done;
	for (FERFogVolume& FV : FogVolumes)
	{
		FV.GateGrid.Reset();
		if (FV.GateBoxes.Num() < 64)
		{
			continue;
		}
		bool bFound = false;
		for (const TPair<const TArray<FBox>*, TSharedPtr<const FERBoxGrid, ESPMode::ThreadSafe>>& D : Done)
		{
			if (*D.Key == FV.GateBoxes)
			{
				FV.GateGrid = D.Value;
				bFound = true;
				break;
			}
		}
		if (!bFound)
		{
			const TArray<FBox>& Boxes = FV.GateBoxes;
			FV.GateGrid = ERRegionDataIndex::GetGrid(GateCache, Boxes.Num(), [&Boxes](int32 i) { return Boxes[i]; });
			Done.Add(&FV.GateBoxes, FV.GateGrid);
		}
	}
}

void FEREnvSnapshot::InitRHI(FRHICommandListImmediate& RHICmdList)
{
	GpuBytes = 0;
	const FRHITextureCreateDesc LutDesc = FRHITextureCreateDesc::Create2D(TEXT("ER_AmbientBrdfLut"), 256, 256, PF_G16R16)
		.SetFlags(ETextureCreateFlags::ShaderResource)
		.SetInitialState(ERHIAccess::SRVMask);
	BrdfLut = RHICmdList.CreateTexture(LutDesc);
	RHICmdList.UpdateTexture2D(BrdfLut, 0, FUpdateTextureRegion2D(0, 0, 0, 0, 256, 256), 256 * 4, LutBytes.GetData());
	LutBytes.Empty();
	if (GradingLutBytes.Num() == 16 * 16 * 16 * 12)
	{
		TArray<FVector4f> Rgba;
		Rgba.SetNumUninitialized(16 * 16 * 16);
		const float* F = (const float*)GradingLutBytes.GetData();
		for (int32 i = 0; i < 16 * 16 * 16; ++i)
		{
			Rgba[i] = FVector4f(F[i * 3], F[i * 3 + 1], F[i * 3 + 2], 1.0f);	// [b][g][r] = z,y,x with r fastest
		}
		const FRHITextureCreateDesc GDesc = FRHITextureCreateDesc::Create3D(TEXT("ER_GradingLut"), 16, 16, 16, PF_A32B32G32R32F)
			.SetFlags(ETextureCreateFlags::ShaderResource)
			.SetInitialState(ERHIAccess::SRVMask);
		GradingLut = RHICmdList.CreateTexture(GDesc);
		RHICmdList.UpdateTexture3D(GradingLut, 0, FUpdateTextureRegion3D(0, 0, 0, 0, 0, 0, 16, 16, 16), 16 * sizeof(FVector4f), 16 * 16 * sizeof(FVector4f), (const uint8*)Rgba.GetData());
		GradingLutBytes.Empty();
	}
	if (FVNoise.Num() == 512 && FVEdge.Num() == 64 && FVDither.Num() == 16)
	{
		TArray<FFloat16> H;
		for (float v : FVNoise) H.Add(FFloat16(v));
		FVNoiseTex = RHICmdList.CreateTexture(FRHITextureCreateDesc::Create3D(TEXT("ER_FVNoise"), 8, 8, 8, PF_R16F).SetFlags(ETextureCreateFlags::ShaderResource).SetInitialState(ERHIAccess::SRVMask));
		RHICmdList.UpdateTexture3D(FVNoiseTex, 0, FUpdateTextureRegion3D(0, 0, 0, 0, 0, 0, 8, 8, 8), 8 * 2, 64 * 2, (const uint8*)H.GetData());
		auto Make2D = [&](const TCHAR* Name, const TArray<float>& Src, int32 N) {
			TArray<FFloat16> H2; for (float v : Src) H2.Add(FFloat16(v));
			FTextureRHIRef T = RHICmdList.CreateTexture(FRHITextureCreateDesc::Create2D(Name, N, N, PF_R16F).SetFlags(ETextureCreateFlags::ShaderResource).SetInitialState(ERHIAccess::SRVMask));
			RHICmdList.UpdateTexture2D(T, 0, FUpdateTextureRegion2D(0, 0, 0, 0, N, N), N * 2, (const uint8*)H2.GetData());
			return T;
		};
		FVEdgeTex = Make2D(TEXT("ER_FVEdge"), FVEdge, 8);
		FVDitherTex = Make2D(TEXT("ER_FVDither"), FVDither, 4);
	}
	bReady = true;
	UE_LOG(LogERRegionData, Log, TEXT("ER region data ready: %d regions, %d probes (probe textures on demand)"), Regions.Num(), Probes.Num());
}

int32 FEREnvSnapshot::FindAtmosphereVolume(const FVector& P) const
{
	int32 Best = INDEX_NONE, BestPriority = TNumericLimits<int32>::Min();
	for (const FERAtmosphereBox& B : AtmosphereBoxes)
	{
		const FVector L = B.WorldToUnit.TransformPosition(P);
		if (FMath::Abs(L.X) <= 1 && FMath::Abs(L.Y) <= 1 && FMath::Abs(L.Z) <= 1 && B.Priority >= BestPriority)
		{
			BestPriority = B.Priority;
			Best = B.SubId;
		}
	}
	return Best;
}

int32 FEREnvSnapshot::NearestSlot(const FERProbe& P, int32 Slot) const
{
	for (int32 d = 0; d <= 3; ++d)
	{
		for (const int32 S : { (Slot + d) % 7, (Slot + 7 - d) % 7 })
		{
			if (P.HasSlot(S))
			{
				return S;
			}
		}
	}
	return INDEX_NONE;
}
