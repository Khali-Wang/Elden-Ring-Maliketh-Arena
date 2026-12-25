#pragma once

#include "CoreMinimal.h"
#include "RHIResources.h"
#include "UObject/ObjectKey.h"

/**
 * Payload of one probe slot, read on demand (any thread). Implemented by the probe slot asset of the data layer; the pipeline
 * only sees bytes.
 */
class IERProbePayload
{
public:
	virtual ~IERProbePayload() = default;
	virtual int64 GetPayloadNumBytes() const = 0;
	/** Copy [Offset, Offset + Size) of the payload into Out. */
	virtual bool ReadPayloadRange(int64 Offset, int64 Size, TArray<uint8>& Out) const = 0;
	/** 2026-11-25: true when ReadPayloadRange is a memory copy (no disk access). */
	virtual bool IsPayloadInMemory() const { return true; }
	/**
	 * 2026-11-25 (region-enter hitch): start a non-blocking read of [Offset, Offset + Size) into Dest; the caller keeps Dest alive
	 * until the request reports completion and then deletes the request. nullptr = in memory already, or the read could not start.
	 */
	virtual class IBulkDataIORequest* StartPayloadRead(int64 Offset, int64 Size, uint8* Dest) const { return nullptr; }
};

/** One ER envmap region box (GXEnvMapRegion[Box][DiffSpc][Lerp]); game-space constants as in CB_ENVMAP_REGION. */
struct FERRegion
{
	int32 Id = 0;
	int32 ProbeIndex = INDEX_NONE;	// into FEREnvSnapshot::Probes
	FMatrix InvWorld;				// game world (m, Y up, row-vector) -> box local [-1,1]^3
	FVector3f Extents;				// half extents (m)
	float InvFade = 1.0f;
	float FadeRate = 1.0f;
	float SpecColorScale = 1.0f;
	float DiffuseColorScale = 1.0f;
	FIntVector IvDims;
	FVector4f ShLum[7];				// ivShLuminance per envmap time slot
	float MipNum = 4.0f;
	FVector CornersUE[8];			// box corners, UE world cm (for culling)
	FString MapGroup;				// m10_00_00_00 / m34_10_00_00 / overworld (ER streams whole groups on and off)
	FString OwnerGroup;				// SOW 2026-11-21: legacy-dungeon level instance the box lives in ("" = region LI); map presence skips it
	int32 DrawOrder = 0;
};

/**
 * A probe's payload: per envmap slot a byte range (cube BC6H 128^2 x6 5 mips, then BC7 volumes X Y Z W) inside the payload of
 * a UERProbeSlot asset (kept alive by the level). GPU textures are created on demand and cached by the scene view extension
 * (key = asset + offset).
 */
struct ERPIPELINE_API FERProbe
{
	int32 Probe = 0;
	FIntVector IvDims;
	const IERProbePayload* SlotAsset[7] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };	// asset payloads (PF-002: read per probe)
	FObjectKey Source[7];	// owning probe-slot asset (index + serial: never reused in a session)
	int64 Offset = 0;
	int64 SlotBytes(int32 Slot) const;
	bool HasSlot(int32 Slot) const { return Slot >= 0 && Slot < 7 && SlotBytes(Slot) > Offset; }
	/** This probe's bytes of one slot (cube + 4 volumes); reads only that range for lazy assets. Any thread. */
	bool Read(int32 Slot, int64 Size, TArray<uint8>& Out) const;
	/** 2026-11-25: Read is a memory copy for this slot (no disk access). */
	bool IsInMemory(int32 Slot) const;
	/** 2026-11-25: non-blocking version of Read (see IERProbePayload::StartPayloadRead). */
	class IBulkDataIORequest* StartRead(int32 Slot, int64 Size, uint8* Dest) const;
};

/** ER local light (u2/lights: BTL + asset SFX, noon set). Maths in metres; positions UE world cm. */
struct FERLocalLight
{
	FVector PositionUE;
	float InvR2 = 0;		// 1/m^2
	float Size = 0;			// 1/m
	FVector3f Diff;
	FVector3f Spec;
	/** LD-004 ER fog colour (GXVolumetricFog CB_LOCAL_LIGHT.Color.rgb), same units / x1/S as Diff; zero = no fog in-scatter. */
	FVector3f Fog = FVector3f::ZeroVector;
	FVector2f Trans;
	bool bCompensated = false;	// SFX: colours x 1/S each frame
	bool bSpot = false;
	FVector3f Axis, Right, Up;
	FVector2f SpotScale;
	uint32 Mask[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };	// group mask (asset DrawGroups|DisplayGroups); all zero = no group test (BTL)
	bool bHasMask = false;
	bool bShadow = false;	// ER shadowed spot (fireplaces): static depth capture from the light
	double MaxDist = 0;		// cm, 0 = unlimited
	FVector DistOrigin;		// UE cm
	FString MapGroup;		// SOW 2026-11-21: owning legacy dungeon (State.DisabledMapGroups skips it); "" = overworld
};

/** ER room culling (u2/lights/groups): collision regions with a display-group mask and their floor-column boxes. */
struct FERRoomRegion
{
	uint32 Mask[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	bool bInherit = false;
	int32 SubId = -1;		// post-region key (GPARAM SubID or a generated id for a room atmosphere; -1: base)
};
struct FERRoomBox
{
	int32 Region = INDEX_NONE;
	FBox Bounds;
};

/** PF-004: r.ERRender.Perf.UseIndex (0 = former full scans, for A/B). */
ERPIPELINE_API bool ERRegionDataUseIndex();

/**
 * PF-004 (2026-11-20): XY grid over a box list for point queries (the overworld has 276k room boxes; a linear scan cost ~0.85 ms per
 * call on the render thread). Visits only the boxes whose XY range covers the point's cell (plus oversized / invalid boxes, always),
 * in ascending index order per list; callers keep their exact tie rule on the index, so results are identical to the full scan.
 */
struct FERBoxGrid
{
	static constexpr double CellCm = 2500.0;
	static constexpr int64 MaxCellsPerBox = 4096;
	TMap<FIntPoint, TArray<int32>> Cells;
	TArray<int32> Always;
	bool bBuilt = false;

	static FIntPoint CellOf(double X, double Y)
	{
		return FIntPoint((int32)FMath::FloorToDouble(X / CellCm), (int32)FMath::FloorToDouble(Y / CellCm));
	}
	template <typename TGetBox>
	void Build(int32 Num, TGetBox&& GetBox)
	{
		Cells.Reset();
		Always.Reset();
		for (int32 i = 0; i < Num; ++i)
		{
			const FBox B = GetBox(i);
			const bool bFinite = FMath::IsFinite(B.Min.X) && FMath::IsFinite(B.Min.Y) && FMath::IsFinite(B.Max.X) && FMath::IsFinite(B.Max.Y)
				&& FMath::Abs(B.Min.X) < 1e9 && FMath::Abs(B.Min.Y) < 1e9 && FMath::Abs(B.Max.X) < 1e9 && FMath::Abs(B.Max.Y) < 1e9;
			if (!bFinite || B.Min.X > B.Max.X || B.Min.Y > B.Max.Y)
			{
				Always.Add(i);	// invalid / degenerate: keep the exact full-scan behaviour for it
				continue;
			}
			const FIntPoint C0 = CellOf(B.Min.X, B.Min.Y), C1 = CellOf(B.Max.X, B.Max.Y);
			if (int64(C1.X - C0.X + 1) * int64(C1.Y - C0.Y + 1) > MaxCellsPerBox)
			{
				Always.Add(i);
				continue;
			}
			for (int32 y = C0.Y; y <= C1.Y; ++y)
			{
				for (int32 x = C0.X; x <= C1.X; ++x)
				{
					Cells.FindOrAdd(FIntPoint(x, y)).Add(i);
				}
			}
		}
		bBuilt = true;
	}
	/** Fn(int32 Index) -> bool (true = stop). Candidates are the always-list then the point's cell, each ascending. */
	template <typename TFn>
	void ForEach(const FVector& P, TFn&& Fn) const
	{
		for (const int32 i : Always)
		{
			if (Fn(i)) return;
		}
		if (FMath::IsFinite(P.X) && FMath::IsFinite(P.Y) && FMath::Abs(P.X) < 1e9 && FMath::Abs(P.Y) < 1e9)
		{
			if (const TArray<int32>* L = Cells.Find(CellOf(P.X, P.Y)))
			{
				for (const int32 i : *L)
				{
					if (Fn(i)) return;
				}
			}
		}
	}
};

/** Hand-placed atmosphere volume: camera inside -> post-region SubId (highest Priority wins, before rooms). */
struct FERAtmosphereBox
{
	FMatrix WorldToUnit;	// UE world -> unit box
	int32 SubId = -1;
	int32 Priority = 0;
};

/** ER local fog volume (u2/fogvolumes), packed as FV_STRIDE float4 in ERFogVolume.usf order (game metres). */
struct ERPIPELINE_API FERFogVolume
{
	FVector4f Data[14];	// [13].z = MaxInjectingDepth (m, > 0 = injected, WE-002), [13].w = InvFadeHeightMap
	// injected volumes: ceiling height map. The texture's stable FTextureReference, NOT its FTextureResource: a DDC build / UpdateResource
	// replaces the resource and a cached FTextureResource* dangles (RHI access violation in the ERFog pass, 2026-10-07).
	class FTextureReference* HeightMap = nullptr;
	FMatrix InvWorld;		// game -> box local (double, CPU tests)
	FVector CenterER;
	FVector CornersUE[8];
	FString MapGroup;		// SOW 2026-11-21: owning legacy dungeon (State.DisabledMapGroups skips it); "" = overworld
	// EM-001 F1: volumes of a legacy-dungeon LI apply only while the camera is in (or above) one of that LI's rooms (ER: the m13
	// volumes exist only in map m13). Empty = always eligible (overworld regions).
	TArray<FBox> GateBoxes;
	/** PF-004: XY grid over GateBoxes (shared by the volumes of one level); null = scan GateBoxes. */
	TSharedPtr<const FERBoxGrid, ESPMode::ThreadSafe> GateGrid;
	/** True if P is inside (or up to AboveCm above) one of the gate boxes: same test as the full scan. */
	bool IsInGate(const FVector& P, double AboveCm) const
	{
		auto In = [&P, AboveCm](const FBox& G)
		{
			return P.X >= G.Min.X && P.X <= G.Max.X && P.Y >= G.Min.Y && P.Y <= G.Max.Y && P.Z >= G.Min.Z && P.Z <= G.Max.Z + AboveCm;
		};
		if (!GateGrid.IsValid() || !ERRegionDataUseIndex())
		{
			for (const FBox& G : GateBoxes)
			{
				if (In(G)) return true;
			}
			return false;
		}
		bool bIn = false;
		GateGrid->ForEach(P, [&](int32 i) { bIn = In(GateBoxes[i]); return bIn; });
		return VerifyGate(P, AboveCm, bIn);
	}
	/** r.ERRender.Perf.VerifyIndex: compares with the full scan and logs a mismatch; returns bGrid. */
	bool VerifyGate(const FVector& P, double AboveCm, bool bGrid) const;
};

/**
 * Render snapshot of the ER environment: plain data the passes draw from. Built by the data layer
 * (FERSnapshotBuilder::BuildFromWorld) from the level's local environment actors.
 */
class ERPIPELINE_API FEREnvSnapshot
{
public:
	/** Render thread: create the global textures (BRDF LUT, grading LUT, fog-volume tables). Probe textures are lazy. */
	void InitRHI(FRHICommandListImmediate& RHICmdList);

	TArray<FERRegion> Regions;		// draw order
	TArray<FERProbe> Probes;
	TArray<FERLocalLight> Lights;
	TArray<FERFogVolume> FogVolumes;
	TArray<float> FVNoise, FVEdge, FVDither;	// 8^3, 8x8, 4x4
	FTextureRHIRef FVNoiseTex, FVEdgeTex, FVDitherTex;
	TArray<FERRoomRegion> RoomRegions;
	TArray<FERRoomBox> RoomBoxes;
	TArray<FERAtmosphereBox> AtmosphereBoxes;
	/** Identity of the room set (keys + order): per-view room caches survive snapshot rebuilds when it is unchanged. */
	uint32 RoomSignature = 0;
	/** Any local light with a time window (the snapshot then follows the time of day). */
	bool bLightWindows = false;
	/** PF-004: XY grid over RoomBoxes (built by BuildIndices before the snapshot is handed to the render thread; immutable). */
	TSharedPtr<const FERBoxGrid, ESPMode::ThreadSafe> RoomGrid;
	/** PF-004: build the lookup grids; call once after RoomBoxes / FogVolumes are filled. */
	void BuildIndices();
	/** Region index of the box containing P (higher floor wins), INDEX_NONE if none. */
	int32 FindRoom(const FVector& P) const;
	/** SubId of the highest-priority atmosphere volume containing P, or INDEX_NONE. */
	int32 FindAtmosphereVolume(const FVector& P) const;
	/** Nearest slot (cyclic distance) that probe P has, or INDEX_NONE. */
	int32 NearestSlot(const FERProbe& P, int32 Slot) const;
	TArray<uint8> LutBytes;			// R16G16_UNORM 256x256, u = |NoV|, v = gloss
	FTextureRHIRef BrdfLut;
	TArray<uint8> GradingLutBytes;	// float32 [b][g][r][rgb], 16^3 (u2/post lut_*.bin); optional
	FTextureRHIRef GradingLut;
	bool bReady = false;			// render thread only
	bool bFromActors = false;
	int64 GpuBytes = 0;
};
