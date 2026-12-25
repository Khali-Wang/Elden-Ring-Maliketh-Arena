#pragma once

#include "CoreMinimal.h"
#include "SceneViewExtension.h"
#include <atomic>

#include "ERFrameState.h"

class FRHIGPUTextureReadback;

class FEREnvSnapshot;

class ERPIPELINE_API FERPipelineExtension : public FWorldSceneViewExtension
{
public:
	FERPipelineExtension(const FAutoRegister& AutoRegister, UWorld* InWorld);
	/** 2026-11-25: cancels unfinished probe reads (bounded wait). */
	virtual ~FERPipelineExtension();

	void SetState(const FERFrameState& InState);

	/** Game thread: hand over a loaded package; it is uploaded on the render thread. */
	void SetRegionData(TSharedPtr<FEREnvSnapshot, ESPMode::ThreadSafe> InData);

	/** Latest ER SceneLumScale read back from the GPU (0 until available); game thread reads it for MPC InvSceneExposure. */
	float GetLastSceneLumScale() const { return LastSceneLumScale.load(); }

	virtual void SetupViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override;

	/** Game thread: origin of the last rendered main view (not scene captures); false before the first view. */
	bool GetLastViewOrigin(FVector& Out) const;

	virtual void BeginRenderViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual void PrePostProcessPass_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View, const FPostProcessingInputs& Inputs) override;
	virtual void PostRenderBasePassDeferred_RenderThread(FRDGBuilder& GraphBuilder, FSceneView& InView, const FRenderTargetBindingSlots& RenderTargets,
		TRDGUniformBufferRef<FSceneTextureUniformParameters> SceneTextures) override;
	virtual void SubscribeToPostProcessingPass(EPostProcessingPass Pass, const FSceneView& InView, FPostProcessingPassDelegateArray& InOutPassCallbacks, bool bIsPassEnabled) override;

protected:
	virtual bool IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const override;

private:
	mutable FCriticalSection StateLock;
	mutable FCriticalSection ViewLock;
	FVector LastViewOrigin = FVector::ZeroVector;
	bool bHaveViewOrigin = false;
	FERFrameState State;
	TSharedPtr<FEREnvSnapshot, ESPMode::ThreadSafe> RegionData;	// render thread

	/** Render thread: pending SceneColor readbacks written to disk once ready. */
	struct FPendingDump
	{
		TUniquePtr<FRHIGPUTextureReadback> Readback;
		FString Path;
		FString Meta;
		FIntPoint Size;
		int32 BytesPerPixel = 0;
	};
	TArray<FPendingDump> PendingDumps;
	FString LastDumpRequest;
	TRefCountPtr<IPooledRenderTarget> LastExposure;
	/** Glow v2: this frame's After Motion Blur translucency (ER glow proxies), taken in PrePostProcessPass for the tone map pass. */
	FRDGBuilder* GlowTransBuilder = nullptr;
	FRDGTextureRef GlowTrans = nullptr;
	FIntRect GlowTransRect;
	/** LD-004 bGlowStencilFog: this frame's fog transmittance (R16F, scene-texture extent), written by ERFog, read by the glow source. */
	FRDGBuilder* FogTBuilder = nullptr;
	FRDGTextureRef FogT = nullptr;
	FIntRect FogTRect;
	/** EM-001 grass sun: scene colour after the ER lighting passes, before UE's lights (PostRenderBasePassDeferred), so that
	 *  PrePostProcessPass can isolate UE's sun on grass pixels (scene colour - this) and reshape it to ER's wrap lobe. */
	FRDGBuilder* SunBaseBuilder = nullptr;
	FRDGTextureRef SunBase = nullptr;
	/** This frame's ER SSAO (full res) for the grass sun: ER multiplies the sun by ao = min(SSAO, matAO) too. */
	FRDGTextureRef SunAO = nullptr;
	/** Render thread: GPU textures of probe payloads, keyed by (payload buffer, offset); evicted when unused for a while. */
	struct FProbeTextures
	{
		FTextureRHIRef Cube;
		FTextureRHIRef Iv[4];
		uint64 LastFrame = 0;
		int64 Bytes = 0;
		bool bPrefetched = false;	// 2026-11-25: uploaded ahead by the prefetch and not yet used by a draw (evicted first)
		uint64 KeepFrame = 0;		// 2026-11-25 v3: last frame this entry was a prefetch candidate (a box near the camera of a disabled map group)
	};
	// key: owning slot asset, byte-array address, offset. The address alone is not unique: after a level switch a new probe slot can
	// be allocated where a garbage-collected one was, and the cache would return the other region's textures (WE-001 2026-10-06).
	TMap<TTuple<FObjectKey, const void*, int64>, FProbeTextures> ProbeCache;
	int64 ProbeCacheBytes = 0;
	uint64 NextProbeEvictFrame = 0;
	int32 ProbeUploads = 0;
	int32 ProbeUploadsPrefetch = 0;	// of ProbeUploads: uploaded by the prefetch (the rest: on demand by a draw)
	uint64 ProbePrefetchFrame = 0;		// render frame of the last prefetch pass (one pass per frame, not per view)
	/**
	 * bPrefetch: called by the prefetch (no draw uses it yet): a new entry is marked bPrefetched, a hit does not count as a use.
	 * 2026-11-25 (region-enter hitch, r.ERRender.Perf.ProbeAsync 1): a probe that is not cached and not in memory is no longer read
	 * and uploaded here. It is queued (ProbeWants), read from disk without blocking (ProbeReads) and uploaded within a per-frame
	 * budget (PumpProbeReads); until then this returns nullptr and the caller skips the box for that frame. Dist2 = squared distance
	 * of the asking box to the camera (nearest first).
	 */
	FProbeTextures* GetProbeTextures(const struct FERProbe& P, int32 Slot, bool bPrefetch = false, double Dist2 = 0.0);
	typedef TTuple<FObjectKey, const void*, int64> FProbeKey;
	/** A probe some box asked for this frame that is neither cached nor being read. */
	struct FProbeWant
	{
		FProbeKey Key;
		const struct FERProbe* P = nullptr;	// valid this frame only
		int32 Slot = 0;
		int64 Size = 0;
		double Dist2 = 0.0;
		bool bPrefetch = false;
	};
	TArray<FProbeWant> ProbeWants;
	/** A probe read in flight or finished and waiting for its upload. The request writes into Buffer; both live until completion. */
	struct FProbeRead
	{
		class IBulkDataIORequest* Request = nullptr;	// owned (deleted in ERProbeCache.cpp)
		TArray<uint8> Buffer;
		int32 Probe = 0;
		int32 Slot = 0;
		FIntVector IvDims = FIntVector::ZeroValue;
		double Dist2 = 0.0;
		uint64 LastAskFrame = 0;	// last frame a draw or the prefetch asked for it
		uint64 LastDrawFrame = 0;	// last frame a draw asked for it (0 = prefetch only)
		bool bDone = false;			// completion seen (GetReadResults is called once)
		bool bOk = false;
		bool bCancelled = false;
	};
	TMap<FProbeKey, FProbeRead> ProbeReads;
	uint64 ProbePumpFrame = 0;
	/** Creates the GPU textures of a probe from its bytes (cube, then 4 volumes) and adds the cache entry. */
	FProbeTextures* UploadProbe(const FProbeKey& Key, int32 Probe, int32 Slot, const FIntVector& IvDims, const uint8* Src, bool bPrefetch);
	/** Starts reads for this frame's wants: draws before prefetch, nearest first, up to r.ERRender.Perf.ProbeReadsInFlight. */
	void StartProbeReads();
	/** Once per render frame: uploads finished reads within r.ERRender.Perf.ProbeUploadMs, drops reads nobody asked for in 600 frames. */
	void PumpProbeReads();
	bool IsProbeCached(const struct FERProbe& P, int32 Slot) const;
	/** v3: true if cached; a cached entry is marked as a current prefetch candidate (KeepFrame), so making room never frees it. */
	bool TouchProbeCandidate(const struct FERProbe& P, int32 Slot);
	int64 ProbeCacheBudgetBytes() const;
	/** 2026-11-25 prefetch v2: frees ordinary (drawn, not prefetched) entries no draw bound for MinAgeFrames, oldest first, down to TargetBytes. */
	void FreeStaleProbes(int64 TargetBytes, uint64 MinAgeFrames);
	void EvictProbeTextures();
	/** EM-001 11-18: ERSSAO, regions (+ water IBL/SH), ambient composite, local lights into SceneColor. */
	void AddLightingPasses(FRDGBuilder& GraphBuilder, const FSceneView& View, FRDGTextureRef SceneColor, const FIntRect& ViewRect, const struct FERFrameState& S);
	FTextureRHIRef ProfileLut;			// render thread: texture of State.GradingLut
	uint32 ProfileLutSerial = 0;
	TUniquePtr<FRHIGPUTextureReadback> ExposureReadback;	// render thread
	std::atomic<float> LastSceneLumScale{ 0.0f };
	struct FSSAOHistory { TRefCountPtr<IPooledRenderTarget> RT; FIntPoint Size = FIntPoint::ZeroValue; };
	TMap<uint32, FSSAOHistory> SSAOHistory;	// render thread, per view state
	TMap<uint32, int32> ViewRoom;			// render thread: last ER room region per view (inherit / no box keeps it)
	/** Per-view ER post state (render thread): adapted luminance history, current room, GPARAM SubID parameter blend. */
	struct FPostView
	{
		TRefCountPtr<IPooledRenderTarget> Adapt;
		int32 Room = INDEX_NONE;
		FVector4f Current = FVector4f(0, 0, 0, 0), From = FVector4f(0, 0, 0, 0), Target = FVector4f(0, 0, 0, 0);	// Exposure, AdaptMin, AdaptMax, Contrast
		float Blend = 1;
		bool bInit = false;
	};
	TMap<uint32, FPostView> PostViews;	// previous frame ER SceneLumScale (for exposure-compensated SFX lights)
	FScreenPassTexture Tonemap_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View, const FPostProcessMaterialInputs& Inputs);
	void EnqueueDump(FRDGBuilder& GraphBuilder, const FSceneView& View, FRDGTextureRef SceneColor, const FIntRect& ViewRect, const FERFrameState& S);
public:
	/** Render thread: write finished readbacks. */
	void PollDumps();
};
