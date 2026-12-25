#include "ERPipelinePrivate.h"

// The definitions that must exist exactly once for the render layer.

TRACE_DECLARE_INT_COUNTER(ERRT_RegionsTotal, TEXT("ERRender/RegionsTotal"));
TRACE_DECLARE_INT_COUNTER(ERRT_RegionsTested, TEXT("ERRender/RegionsTested"));
TRACE_DECLARE_INT_COUNTER(ERRT_RegionsDrawn, TEXT("ERRender/RegionsDrawn"));

TAutoConsoleVariable<float> CVarERPerfRegionMaxDist(TEXT("r.ERRender.Perf.RegionMaxDist"), 1000.0f, TEXT("PF-002 (2026-10-15): skip envmap boxes farther than this from the camera (m); 0 = draw all (pre-2026-10-15). ER only has the envmap of the tiles around the player loaded; 600-1000 m was A/B-identical at three views (lake, church, Limgrave) while the full overworld drew 500-1,568 boxes per frame"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERPerfLog(TEXT("r.ERRender.Perf.Log"), 0, TEXT("PF-002: log region / probe cache stats every 120 frames"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERPerfProbeCacheMB(TEXT("r.ERRender.Perf.ProbeCacheMB"), -1,
	TEXT("PF-002: probe texture cache budget in MB, least recently used evicted first (0 = pre-2026-10-15: drop probes unused for 300 frames). ")
	TEXT("PF-004 V1: -1 = by GPU memory: 2048 with >= 20 GB dedicated video memory, else 1024 (a still overworld view binds ~430 MB)"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERFogLocalLights(TEXT("r.ERRender.FogLocalLights"), 1,
	TEXT("LD-004: ER local lights in the volumetric fog (GXVolumetricFog_WriteLocalLight*). 0 = off"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<float> CVarERPerfProbePrefetchDist(TEXT("r.ERRender.Perf.ProbePrefetchDist"), -1.0f,
	TEXT("2026-11-25 (region-enter hitch): envmap boxes of a disabled map group (a dungeon outside its region) within this distance (m) of the camera ")
	TEXT("get their probe textures uploaded ahead, so entering the region does not upload hundreds of probes in one frame. What is drawn is unchanged. ")
	TEXT("-1 (v2 default) = r.ERRender.Perf.RegionMaxDist, the distance the draws use once the region is entered (v1 300 m left most of them out)"),
	ECVF_RenderThreadSafe);
TAutoConsoleVariable<float> CVarERPerfProbePrefetchMs(TEXT("r.ERRender.Perf.ProbePrefetchMs"), 2.0f,
	TEXT("2026-11-25: render-thread budget per frame (ms) of the probe prefetch; 0 = no prefetch (pre-2026-11-25 behaviour)"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERPerfProbeAsync(TEXT("r.ERRender.Perf.ProbeAsync"), 1,
	TEXT("2026-11-25 (region-enter hitch): 1 = a probe that is not cached is read from disk without blocking and uploaded within ")
	TEXT("r.ERRender.Perf.ProbeUploadMs per frame; its box is skipped until then (local lighting fills in nearest first). ")
	TEXT("0 = read and upload on the spot in the frame that asks (pre-2026-11-25: hundreds of probes in the frame a dungeon region is entered)"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<float> CVarERPerfProbeUploadMs(TEXT("r.ERRender.Perf.ProbeUploadMs"), 3.0f,
	TEXT("2026-11-25: render-thread budget per frame (ms) for creating the textures of probes whose read has finished (at least one per frame)"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERPerfProbeReadsInFlight(TEXT("r.ERRender.Perf.ProbeReadsInFlight"), 48,
	TEXT("2026-11-25: most probe reads in flight or waiting for upload at once (each holds ~1.3 MB of system memory until uploaded)"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERPerfFroxelAlways(TEXT("r.ERRender.Perf.FroxelAlways"), 0,
	TEXT("PF-002: 1 = build the fog froxel grid every frame even without injected fog volumes (pre-PF-002 behaviour)"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERLightingAfterBasePass(TEXT("r.ERRender.LightingAfterBasePass"), 1,
	TEXT("EM-001 11-18: 1 = ER lighting (SSAO, regions, ambient, local lights) right after the base pass, before translucency (ER order); "
	     "0 = old PrePostProcess placement (after translucency)."), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERGrassSun(TEXT("r.ERRender.GrassSun"), 1,
	TEXT("EM-001 11-21: 1 = UE's sun on procedural grass (Specular marker 126/255) reshaped to ER's wrap lobe max(N.L + w, 0) / (1 + 2w); 0 = UE SubsurfaceBxDF as is"),
	ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERSunAO(TEXT("r.ERRender.SunAO"), 0,
	TEXT("EM-001 11-21: 1 = UE's sun on every opaque lit pixel is weighted by ER's ao = min(SSAO, matAO) (foliage: matAO), as ER does (DDirLightShadowed1 lerp(1, ao, FC_SsaoWeight)); "
	     "0 (default) = only procedural grass (r.ERRender.GrassSun). AODirect runs before UE's lights since 11-18 and no longer reaches the sun. "
	     "NOTE: 1 also scales translucency drawn over opaque pixels (water) by the opaque pixel's AO; not for use before that is handled."),
	ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERWaterStencil(TEXT("r.ERRender.WaterStencil"), 9,
	TEXT("EM-001: custom stencil of the distant sea (aeg097_000, custom depth): ERFog fogs those pixels at the sea depth; 0 = off"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERWaterIBLMapProbe(TEXT("r.ERRender.WaterIBLMapProbe"), 1,
	TEXT("EM-001: 1 = water IBL from the map-wide envmap probe (GILM0000) of the camera's map group; 0 = the camera's envmap box"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<float> CVarERWaterIBLLod(TEXT("r.ERRender.WaterIBLLod"), 0.0f,
	TEXT("EM-001 W1: mip of the region probe cube copied into the water IBL target (0 = sharpest, 4 = roughest)"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERPerfFroxelCS(TEXT("r.ERRender.Perf.FroxelCS"), 1,
	TEXT("PF-002: 1 = fog froxel grid by one compute march per column (same values, ~1/18 of the work); 0 = per-froxel pixel shader (pre-2026-10-15)"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERFogLocalMax(TEXT("r.ERRender.FogLocalMax"), 40,
	TEXT("LD-004: max fog-writing local lights per view (ER frame m16 9001: 40; <= 48)"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<float> CVarERFogLocalG(TEXT("r.ERRender.FogLocalG"), 0.2f,
	TEXT("LD-004: GPARAM VolumetricFog ScatteringG of the local-light fog phase"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<float> CVarERFogTime(TEXT("r.ERRender.FogTime"), -1.0f,
	TEXT("LD-004 diagnostics: >= 0 pins the fog-volume noise clock (s) to match a game frame (ER g_globalTime); -1 = world time"), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERFogPerPixel(TEXT("r.ERRender.FogPerPixel"), 0,
	TEXT("LD-004: 1 = evaluate the injected fog per pixel instead of on ER's 144x88 froxel grid (comparison only)."), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarERFogRoomGate(TEXT("r.ERRender.FogRoomGate"), 0,
	TEXT("0 (default, 2026-11-25): the injected fog volumes of a legacy dungeon are limited by map presence only (DisabledMapGroups). ")
	TEXT("1 = former EM-001 F1 rule as well: only while the camera is inside (or up to 300 m above) one of that dungeon's room boxes - ")
	TEXT("a hard switch that made the dungeon fog vanish over a step of less than a metre (comparison only)."), ECVF_RenderThreadSafe);

IMPLEMENT_GLOBAL_SHADER(FERRegionPS, "/ERRenderShaders/Private/ERRegion.usf", "MainPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERWaterIBLPS, "/ERRenderShaders/Private/ERWaterIBL.usf", "MainPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERWaterSHPS, "/ERRenderShaders/Private/ERWaterIBL.usf", "MainSHPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERRLRPrevPS, "/ERRenderShaders/Private/ERWaterIBL.usf", "MainPrevPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERAmbientPS, "/ERRenderShaders/Private/ERAmbient.usf", "MainPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERGrassSunPS, "/ERRenderShaders/Private/ERSSAO.usf", "GrassSunPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERLocalLightPS, "/ERRenderShaders/Private/ERLocalLight.usf", "MainPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFogPS, "/ERRenderShaders/Private/ERFog.usf", "MainPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFogFroxelPS, "/ERRenderShaders/Private/ERFog.usf", "FroxelPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFogFroxelCS, "/ERRenderShaders/Private/ERFog.usf", "FroxelCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FERFogLocalSourcePS, "/ERRenderShaders/Private/ERFog.usf", "FogLocalSourcePS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFogLocalIntegratePS, "/ERRenderShaders/Private/ERFog.usf", "FogLocalIntegratePS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFogFroxelBlurPS, "/ERRenderShaders/Private/ERFog.usf", "FroxelBlurPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERMeterPS, "/ERRenderShaders/Private/ERTonemap.usf", "MeterPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERExposurePS, "/ERRenderShaders/Private/ERTonemap.usf", "ExposurePS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERTonemapPS, "/ERRenderShaders/Private/ERTonemap.usf", "TonemapPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERHalfDepthPS, "/ERRenderShaders/Private/ERSSAO.usf", "HalfDepthPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERSSAOPS, "/ERRenderShaders/Private/ERSSAO.usf", "AOPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERSSAOUpsamplePS, "/ERRenderShaders/Private/ERSSAO.usf", "UpsamplePS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERSSAOTemporalPS, "/ERRenderShaders/Private/ERSSAO.usf", "TemporalPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERAODirectPS, "/ERRenderShaders/Private/ERSSAO.usf", "AODirectPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFogVolumeHalfPS, "/ERRenderShaders/Private/ERFogVolume.usf", "HalfPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFogVolumeCompositePS, "/ERRenderShaders/Private/ERFogVolume.usf", "CompositePS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERBloomBrightPS, "/ERRenderShaders/Private/ERBloom.usf", "BrightPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERBloomGaussPS, "/ERRenderShaders/Private/ERBloom.usf", "GaussPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERBloomDownPS, "/ERRenderShaders/Private/ERBloom.usf", "DownPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERBloomUpPS, "/ERRenderShaders/Private/ERBloom.usf", "UpPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERShaftDetectPS, "/ERRenderShaders/Private/ERShaft.usf", "DetectPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERShaftBlurPS, "/ERRenderShaders/Private/ERShaft.usf", "BlurPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFurPackPS, "/ERRenderShaders/Private/ERFurBlur.usf", "PackPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFurDownPS, "/ERRenderShaders/Private/ERFurBlur.usf", "DownPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFurDilatePS, "/ERRenderShaders/Private/ERFurBlur.usf", "DilatePS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERFurReconstructPS, "/ERRenderShaders/Private/ERFurBlur.usf", "ReconstructPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERGlowSourcePS, "/ERRenderShaders/Private/ERGlow.usf", "GlowSourcePS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERGlowSourceTransPS, "/ERRenderShaders/Private/ERGlow.usf", "GlowSourceTransPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERUncompositePS, "/ERRenderShaders/Private/ERGlow.usf", "UncompositePS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERGlowDownPS, "/ERRenderShaders/Private/ERGlow.usf", "DownPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FERGlowUpPS, "/ERRenderShaders/Private/ERGlow.usf", "UpPS", SF_Pixel);
