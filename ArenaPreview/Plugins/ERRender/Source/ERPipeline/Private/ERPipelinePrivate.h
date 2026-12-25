#pragma once

// Shared by the ERPipeline*.cpp files only: console variables, shader declarations and three helpers. The single definitions
// (console variables, trace counters, IMPLEMENT_GLOBAL_SHADER) are in ERPipelineShaders.cpp.

#include "ERPipelineExtension.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "ProfilingDebugging/CountersTrace.h"
#include "Misc/ScopeExit.h"
#include "EREnvSnapshot.h"
#include "FXRenderingUtils.h"
#include "GlobalShader.h"
#include "PixelShaderUtils.h"
#include "RenderGraphUtils.h"
#include "PostProcess/PostProcessInputs.h"
#include "RenderGraphBuilder.h"
#include "RenderingThread.h"
#include "SceneRenderTargetParameters.h"
#include "SceneTexturesConfig.h"
#include "SceneView.h"
#include "ScreenPass.h"
#include "ShaderParameterStruct.h"
#include "RHIGPUReadback.h"
#include "RHIStats.h"
#include "DynamicRHI.h"
#include "SceneRendering.h"
#include "UnrealClient.h"
#include "PostProcess/PostProcessMaterialInputs.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "SystemTextures.h"
#include "TextureResource.h"
#include "RenderTargetPool.h"
#include "RenderUtils.h"

TRACE_DECLARE_INT_COUNTER_EXTERN(ERRT_RegionsTotal);
TRACE_DECLARE_INT_COUNTER_EXTERN(ERRT_RegionsTested);
TRACE_DECLARE_INT_COUNTER_EXTERN(ERRT_RegionsDrawn);

extern TAutoConsoleVariable<float> CVarERPerfRegionMaxDist;
extern TAutoConsoleVariable<int32> CVarERPerfLog;
extern TAutoConsoleVariable<int32> CVarERPerfProbeCacheMB;
extern TAutoConsoleVariable<float> CVarERPerfProbePrefetchDist;
extern TAutoConsoleVariable<float> CVarERPerfProbePrefetchMs;
extern TAutoConsoleVariable<int32> CVarERPerfProbeAsync;
extern TAutoConsoleVariable<float> CVarERPerfProbeUploadMs;
extern TAutoConsoleVariable<int32> CVarERPerfProbeReadsInFlight;
extern TAutoConsoleVariable<int32> CVarERFogLocalLights;
extern TAutoConsoleVariable<int32> CVarERPerfFroxelAlways;
extern TAutoConsoleVariable<int32> CVarERLightingAfterBasePass;
extern TAutoConsoleVariable<int32> CVarERGrassSun;
extern TAutoConsoleVariable<int32> CVarERSunAO;
extern TAutoConsoleVariable<int32> CVarERWaterStencil;
extern TAutoConsoleVariable<int32> CVarERWaterIBLMapProbe;
extern TAutoConsoleVariable<float> CVarERWaterIBLLod;
extern TAutoConsoleVariable<int32> CVarERPerfFroxelCS;
extern TAutoConsoleVariable<int32> CVarERFogLocalMax;
extern TAutoConsoleVariable<float> CVarERFogLocalG;
extern TAutoConsoleVariable<float> CVarERFogTime;
extern TAutoConsoleVariable<int32> CVarERFogPerPixel;
extern TAutoConsoleVariable<int32> CVarERFogRoomGate;
/** One ER envmap region box: painter's "over" into RT0 specular / RT1 irradiance. */
class FERRegionPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERRegionPS);
	SHADER_USE_PARAMETER_STRUCT(FERRegionPS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
		SHADER_PARAMETER(FMatrix44f, TranslatedWorldToLocal)
		SHADER_PARAMETER(FMatrix44f, InvWorld)
		SHADER_PARAMETER(FVector3f, Extents)
		SHADER_PARAMETER(float, InvFade)
		SHADER_PARAMETER(float, FadeRate)
		SHADER_PARAMETER(FVector3f, IvDims)
		SHADER_PARAMETER(FVector3f, Jacobian)
		SHADER_PARAMETER(FVector4f, ShLum0)
		SHADER_PARAMETER(FVector4f, ShLum1)
		SHADER_PARAMETER(float, InterpRatio)
		SHADER_PARAMETER(float, SpecColorScale)
		SHADER_PARAMETER(float, DiffuseColorScale)
		SHADER_PARAMETER(float, MipNum)
		SHADER_PARAMETER(float, SunGlossScale)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv0X)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv0Y)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv0Z)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv0W)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv1X)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv1Y)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv1Z)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv1W)
		SHADER_PARAMETER_SAMPLER(SamplerState, IvSampler)
		SHADER_PARAMETER_TEXTURE(TextureCube, Cube0)
		SHADER_PARAMETER_TEXTURE(TextureCube, Cube1)
		SHADER_PARAMETER_SAMPLER(SamplerState, CubeSampler)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};


/** EM-001 W1: one face of the water IBL cube = the camera region's envmap probe, time-slot blended (ERWaterIBL.usf). */
class FERWaterIBLPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERWaterIBLPS);
	SHADER_USE_PARAMETER_STRUCT(FERWaterIBLPS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(int32, FaceIndex)
		SHADER_PARAMETER(float, FaceSize)
		SHADER_PARAMETER(float, InterpRatio)
		SHADER_PARAMETER(float, SpecColorScale)
		SHADER_PARAMETER(float, Lod)
		SHADER_PARAMETER_TEXTURE(TextureCube, Cube0)
		SHADER_PARAMETER_TEXTURE(TextureCube, Cube1)
		SHADER_PARAMETER_SAMPLER(SamplerState, CubeSampler)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};


/** EM-001 11-17: the water's L1 irradiance set (4 texels X Y Z W) from the same probe's irradiance volume (ERWaterIBL.usf). */
class FERWaterSHPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERWaterSHPS);
	SHADER_USE_PARAMETER_STRUCT(FERWaterSHPS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(FVector3f, UVW)
		SHADER_PARAMETER(float, InterpRatio)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv0X)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv0Y)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv0Z)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv0W)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv1X)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv1Y)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv1Z)
		SHADER_PARAMETER_TEXTURE(Texture3D, Iv1W)
		SHADER_PARAMETER_SAMPLER(SamplerState, IvSampler)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};


/** EM-001 11-18: ER g_PrevFrameTexture - the fogged scene colour scaled into RT_ER_RLRPrev for next frame's water RLR (ERWaterIBL.usf). */
class FERRLRPrevPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERRLRPrevPS);
	SHADER_USE_PARAMETER_STRUCT(FERRLRPrevPS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, PrevSceneColor)
		SHADER_PARAMETER_SAMPLER(SamplerState, PrevSampler)
		SHADER_PARAMETER(FVector2f, PrevUVMin)
		SHADER_PARAMETER(FVector2f, PrevUVSize)
		SHADER_PARAMETER(FVector2f, PrevInvTarget)
		SHADER_PARAMETER(float, PrevInvPreExposure)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};


/** ER ambient composite: SceneColor += K*(Irr*AO*albedo + Spec*AO*EnvBRDF). Additive blend. */
class FERAmbientPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERAmbientPS);
	SHADER_USE_PARAMETER_STRUCT(FERAmbientPS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
		SHADER_PARAMETER(FVector4f, FallbackIrradiance)
		SHADER_PARAMETER(float, K)
		SHADER_PARAMETER(float, DiffuseScale)
		SHADER_PARAMETER(float, SpecularScale)
		SHADER_PARAMETER(float, SunGlossScale)
		SHADER_PARAMETER(int32, DebugView)
		SHADER_PARAMETER(int32, bHasRegions)
		SHADER_PARAMETER(int32, bUseSSAO)
		SHADER_PARAMETER(int32, bERSSAO)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ERSSAOTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, RegionSpec)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, RegionIrr)
		SHADER_PARAMETER_TEXTURE(Texture2D, BrdfLut)
		SHADER_PARAMETER_SAMPLER(SamplerState, LutSampler)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};


/** ER SSAO port (u2/ssao): half depth, AO, upsample, AO on direct light. */
BEGIN_SHADER_PARAMETER_STRUCT(FERSSAOParameters, )
	SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
	SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
	SHADER_PARAMETER(FVector2f, HalfSize)
	SHADER_PARAMETER(FVector2f, FullSize)
	SHADER_PARAMETER(FIntPoint, ViewMin)
	SHADER_PARAMETER(float, ResolutionScale)
	SHADER_PARAMETER(uint32, FrameIndex)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, HalfDepthTexture)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, AOTexture)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ERSSAOTexture)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, HistoryTexture)
	SHADER_PARAMETER_SAMPLER(SamplerState, HistorySampler)
	SHADER_PARAMETER(int32, bHistoryValid)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

#define ER_SSAO_SHADER(Name, Entry) \
class Name : public FGlobalShader \
{ \
public: \
	DECLARE_GLOBAL_SHADER(Name); \
	SHADER_USE_PARAMETER_STRUCT(Name, FGlobalShader); \
	using FParameters = FERSSAOParameters; \
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); } \
};

ER_SSAO_SHADER(FERHalfDepthPS, "HalfDepthPS")
ER_SSAO_SHADER(FERSSAOPS, "AOPS")
ER_SSAO_SHADER(FERSSAOUpsamplePS, "UpsamplePS")
ER_SSAO_SHADER(FERSSAOTemporalPS, "TemporalPS")
ER_SSAO_SHADER(FERAODirectPS, "AODirectPS")

BEGIN_SHADER_PARAMETER_STRUCT(FERGrassSunParameters, )
	SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
	SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SunBaseTexture)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorCopyTexture)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ERSSAOTexture)
	SHADER_PARAMETER(int32, bUseSSAO)
	SHADER_PARAMETER(int32, bSunAOAll)
	SHADER_PARAMETER(int32, bGrassSun)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

class FERGrassSunPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERGrassSunPS);
	SHADER_USE_PARAMETER_STRUCT(FERGrassSunPS, FGlobalShader);
	using FParameters = FERGrassSunParameters;
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

BEGIN_SHADER_PARAMETER_STRUCT(FERFogVolumeParameters, )
	SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
	SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
	SHADER_PARAMETER_ARRAY(FVector4f, VolumeData, [4 * 14])
	SHADER_PARAMETER(int32, NumVolumes)
	SHADER_PARAMETER(FVector3f, CamPosER)
	SHADER_PARAMETER(FVector3f, CamFwdER)
	SHADER_PARAMETER(float, NearClipM)
	SHADER_PARAMETER(float, TimeS)
	SHADER_PARAMETER(float, K)
	SHADER_PARAMETER(FVector2f, HalfSize)
	SHADER_PARAMETER(FIntPoint, ViewMin)
	SHADER_PARAMETER_TEXTURE(Texture3D, NoiseTexture)
	SHADER_PARAMETER_TEXTURE(Texture2D, EdgeTexture)
	SHADER_PARAMETER_TEXTURE(Texture2D, DitherTexture)
	SHADER_PARAMETER_SAMPLER(SamplerState, WrapLinear)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, HalfFog)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, HalfViewZ)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

#define ER_FV_SHADER(Name, Entry) \
class Name : public FGlobalShader \
{ \
public: \
	DECLARE_GLOBAL_SHADER(Name); \
	SHADER_USE_PARAMETER_STRUCT(Name, FGlobalShader); \
	using FParameters = FERFogVolumeParameters; \
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); } \
};

ER_FV_SHADER(FERFogVolumeHalfPS, "HalfPS")
ER_FV_SHADER(FERFogVolumeCompositePS, "CompositePS")

/** ER local light: one scissored additive pass per visible light. */
class FERLocalLightPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERLocalLightPS);
	SHADER_USE_PARAMETER_STRUCT(FERLocalLightPS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
		SHADER_PARAMETER(FVector3f, LightPosTW)
		SHADER_PARAMETER(float, InvR2)
		SHADER_PARAMETER(float, Size)
		SHADER_PARAMETER(FVector3f, DiffColor)
		SHADER_PARAMETER(FVector3f, SpecColor)
		SHADER_PARAMETER(FVector2f, Trans)
		SHADER_PARAMETER(int32, bSpot)
		SHADER_PARAMETER(FVector3f, SpotAxis)
		SHADER_PARAMETER(FVector3f, SpotRight)
		SHADER_PARAMETER(FVector3f, SpotUp)
		SHADER_PARAMETER(FVector2f, SpotScale)
		SHADER_PARAMETER(int32, bCompensated)
		SHADER_PARAMETER(float, K)
		SHADER_PARAMETER(float, SunGlossScale)
		SHADER_PARAMETER(int32, bUseSSAO)
		SHADER_PARAMETER(int32, bERSSAO)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ERSSAOTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ExposureTexture)
		SHADER_PARAMETER(float, FallbackS)
		SHADER_PARAMETER(int32, bHasExposure)
		SHADER_PARAMETER(int32, bShadow)
		SHADER_PARAMETER_TEXTURE(Texture2D, ShadowDepth)
		SHADER_PARAMETER_SAMPLER(SamplerState, ShadowSampler)
		SHADER_PARAMETER(FVector3f, ShadowPosTW)
		SHADER_PARAMETER(FVector3f, ShadowF)
		SHADER_PARAMETER(FVector3f, ShadowR)
		SHADER_PARAMETER(FVector3f, ShadowU)
		SHADER_PARAMETER(float, ShadowTanHalf)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

/** ER volumetric fog (u2/fog): SceneColor = SceneColor*T + K*L via blend One/SrcAlpha. */
class FERFogPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERFogPS);
	SHADER_USE_PARAMETER_STRUCT(FERFogPS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
		SHADER_PARAMETER(float, FogG)
		SHADER_PARAMETER(float, FogA)
		SHADER_PARAMETER(float, FogB)
		SHADER_PARAMETER(float, FogStart)
		SHADER_PARAMETER(float, FogFar)
		SHADER_PARAMETER(float, FogEnd)
		SHADER_PARAMETER(FVector3f, FogAmb)
		SHADER_PARAMETER(FVector3f, FogDir)
		SHADER_PARAMETER(FVector3f, FogOpp)
		SHADER_PARAMETER(FVector3f, FogSunDirGame)
		SHADER_PARAMETER(float, K)
		SHADER_PARAMETER(int32, NumSteps)
		SHADER_PARAMETER(int32, bShadow)
		SHADER_PARAMETER(int32, DebugView)
		SHADER_PARAMETER(int32, WaterStencil)
		SHADER_PARAMETER(int32, GlowStencil)
		SHADER_PARAMETER(FMatrix44f, TranslatedWorldToShadow)
		SHADER_PARAMETER(float, ShadowBias)
		SHADER_PARAMETER_TEXTURE(Texture2D, ShadowDepth)
		SHADER_PARAMETER_SAMPLER(SamplerState, ShadowSampler)
		// WE-002: ambient gate start + injected overworld fog volumes (WA001/fogvol-inject)
		SHADER_PARAMETER(float, FogAmbStart)
		SHADER_PARAMETER(int32, NumInj)
		SHADER_PARAMETER_ARRAY(FVector4f, InjData, [8 * 14])
		SHADER_PARAMETER(FVector3f, CamER)
		SHADER_PARAMETER(float, TimeS)
		SHADER_PARAMETER_TEXTURE(Texture3D, NoiseTexture)
		SHADER_PARAMETER_TEXTURE(Texture2D, EdgeTexture)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM0)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM1)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM2)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM3)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM4)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM5)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM6)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM7)
		SHADER_PARAMETER_SAMPLER(SamplerState, WrapLinear)
		SHADER_PARAMETER_SAMPLER(SamplerState, ClampLinear)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, FroxelTexture)	// LD-004: ER froxel grid of the injected fog (144 x 88 x 37 atlas)
		SHADER_PARAMETER(int32, bFroxel)
		// LD-004: ER local lights in the fog (fogcheck/locallights)
		SHADER_PARAMETER(int32, NumFogLights)
		SHADER_PARAMETER_ARRAY(FVector4f, FogLightData, [48 * 5])
		SHADER_PARAMETER(float, FogLocalG)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ExposureTexture)
		SHADER_PARAMETER(int32, bHasExposure)
		SHADER_PARAMETER(float, FallbackS)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, FogLocalSource)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, FogLocalTexture)
		SHADER_PARAMETER(int32, bFogLocal)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
	class FWriteT : SHADER_PERMUTATION_BOOL("ER_FOG_WRITE_T");	// LD-004: also write T to SV_Target1 (bGlowStencilFog)
	using FPermutationDomain = TShaderPermutationDomain<FWriteT>;
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

/** LD-004: injected-volume fog integrated per ER froxel (144 x 88 columns, slices 0..36) into an atlas, interpolated by ERFog. */
class FERFogFroxelPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERFogFroxelPS);
	SHADER_USE_PARAMETER_STRUCT(FERFogFroxelPS, FGlobalShader);
	using FParameters = FERFogPS::FParameters;
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};
/** PF-002 (2026-10-15): the froxel atlas in one march per column (FroxelCS in ERFog.usf); same values as FERFogFroxelPS. */
class FERFogFroxelCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERFogFroxelCS);
	SHADER_USE_PARAMETER_STRUCT(FERFogFroxelCS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER(float, FogG)
		SHADER_PARAMETER(float, FogA)
		SHADER_PARAMETER(float, FogB)
		SHADER_PARAMETER(float, FogStart)
		SHADER_PARAMETER(FVector3f, FogAmb)
		SHADER_PARAMETER(FVector3f, FogDir)
		SHADER_PARAMETER(FVector3f, FogOpp)
		SHADER_PARAMETER(FVector3f, FogSunDirGame)
		SHADER_PARAMETER(int32, bShadow)
		SHADER_PARAMETER(FMatrix44f, TranslatedWorldToShadow)
		SHADER_PARAMETER(float, ShadowBias)
		SHADER_PARAMETER_TEXTURE(Texture2D, ShadowDepth)
		SHADER_PARAMETER_SAMPLER(SamplerState, ShadowSampler)
		SHADER_PARAMETER(float, FogAmbStart)
		SHADER_PARAMETER(int32, NumInj)
		SHADER_PARAMETER_ARRAY(FVector4f, InjData, [8 * 14])
		SHADER_PARAMETER(FVector3f, CamER)
		SHADER_PARAMETER(float, TimeS)
		SHADER_PARAMETER_TEXTURE(Texture3D, NoiseTexture)
		SHADER_PARAMETER_TEXTURE(Texture2D, EdgeTexture)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM0)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM1)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM2)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM3)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM4)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM5)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM6)
		SHADER_PARAMETER_TEXTURE(Texture2D, InjHM7)
		SHADER_PARAMETER_SAMPLER(SamplerState, WrapLinear)
		SHADER_PARAMETER_SAMPLER(SamplerState, ClampLinear)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, FroxelOut)
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};
/** LD-004: ER local lights in the volumetric fog: per-froxel source (GXVolumetricFog_WriteLocalLight*) and its solve. */
class FERFogLocalSourcePS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERFogLocalSourcePS);
	SHADER_USE_PARAMETER_STRUCT(FERFogLocalSourcePS, FGlobalShader);
	using FParameters = FERFogPS::FParameters;
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};
class FERFogLocalIntegratePS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERFogLocalIntegratePS);
	SHADER_USE_PARAMETER_STRUCT(FERFogLocalIntegratePS, FGlobalShader);
	using FParameters = FERFogPS::FParameters;
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};
class FERFogFroxelBlurPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERFogFroxelBlurPS);
	SHADER_USE_PARAMETER_STRUCT(FERFogFroxelBlurPS, FGlobalShader);
	using FParameters = FERFogPS::FParameters;
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

/** ER post chain (u2/post): metering, exposure, tone map. */
class FERMeterPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERMeterPS);
	SHADER_USE_PARAMETER_STRUCT(FERMeterPS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, SceneColorSampler)
		SHADER_PARAMETER_STRUCT(FScreenPassTextureViewportParameters, Input)
		SHADER_PARAMETER(float, InvK)
		SHADER_PARAMETER(FVector2f, CenterWeight)
		SHADER_PARAMETER_ARRAY(FVector4f, TapOffsets, [16])
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

class FERExposurePS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERExposurePS);
	SHADER_USE_PARAMETER_STRUCT(FERExposurePS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, MeterTexture)
		SHADER_PARAMETER(float, MiddleGray)
		SHADER_PARAMETER(float, ExposureBase)
		SHADER_PARAMETER(float, ExposureK)
		SHADER_PARAMETER(float, AdaptMin)
		SHADER_PARAMETER(float, AdaptMax)
		SHADER_PARAMETER(float, FixedSceneLumScale)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, PrevAdaptTexture)
		SHADER_PARAMETER(int32, bHasPrevAdapt)
		SHADER_PARAMETER(float, AdaptDt)
		SHADER_PARAMETER(float, LightAdaptSpeed)
		SHADER_PARAMETER(float, DarkAdaptSpeed)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

class FERTonemapPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FERTonemapPS);
	SHADER_USE_PARAMETER_STRUCT(FERTonemapPS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, SceneColorSampler)
		SHADER_PARAMETER_STRUCT(FScreenPassTextureViewportParameters, Input)
		SHADER_PARAMETER(float, InvK)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ExposureTexture)
		SHADER_PARAMETER_TEXTURE(Texture3D, LutTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, LutSampler)
		SHADER_PARAMETER(float, ReinhardContrast)
		SHADER_PARAMETER(FVector4f, ColorMatrix0)
		SHADER_PARAMETER(FVector4f, ColorMatrix1)
		SHADER_PARAMETER(FVector4f, ColorMatrix2)
		SHADER_PARAMETER(FVector4f, VignetteParam)
		SHADER_PARAMETER(FVector4f, ChromaticRG)
		SHADER_PARAMETER(FVector2f, ChromaticB)
		SHADER_PARAMETER(float, DisplayGamma)
		SHADER_PARAMETER(int32, bApplyLut)
		SHADER_PARAMETER(int32, bGlow)
		SHADER_PARAMETER(int32, DebugView)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, GlowTexture)
		SHADER_PARAMETER(int32, bBloom)
		SHADER_PARAMETER(float, BloomWeight)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, BloomTexture)
		SHADER_PARAMETER(int32, bShafts)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ShaftTexture)
		SHADER_PARAMETER(FVector4f, Veil)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

// ER bloom chain (LD-004 bloom/README.md): bright pass, 7-tap Gaussian per level (5 levels), up-composite
BEGIN_SHADER_PARAMETER_STRUCT(FERBloomParameters, )
	SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorTexture)
	SHADER_PARAMETER_SAMPLER(SamplerState, LinearSampler)
	SHADER_PARAMETER_STRUCT(FScreenPassTextureViewportParameters, Input)
	SHADER_PARAMETER(float, InvK)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ExposureTexture)
	SHADER_PARAMETER(float, BrightThreshold)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SourceTexture)
	SHADER_PARAMETER(FVector2f, SourceInvSize)
	SHADER_PARAMETER(FVector2f, TargetInvSize)
	SHADER_PARAMETER(FVector2f, BlurDir)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, CoarseTexture)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()
#define ER_BLOOM_SHADER(Name, Entry) 	class Name : public FGlobalShader 	{ 	public: 		DECLARE_GLOBAL_SHADER(Name); 		SHADER_USE_PARAMETER_STRUCT(Name, FGlobalShader); 		using FParameters = FERBloomParameters; 		static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); } 	};
ER_BLOOM_SHADER(FERBloomBrightPS, "BrightPS")
ER_BLOOM_SHADER(FERBloomGaussPS, "GaussPS")
ER_BLOOM_SHADER(FERBloomDownPS, "DownPS")
ER_BLOOM_SHADER(FERBloomUpPS, "UpPS")
#undef ER_BLOOM_SHADER

// ER screen-space light shafts (LD-004 bloom/README.md section 2)
BEGIN_SHADER_PARAMETER_STRUCT(FERShaftParameters, )
	SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
	SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorTexture)
	SHADER_PARAMETER_SAMPLER(SamplerState, LinearSampler)
	SHADER_PARAMETER_SAMPLER(SamplerState, PointSampler)
	SHADER_PARAMETER_STRUCT(FScreenPassTextureViewportParameters, Input)
	SHADER_PARAMETER(float, InvK)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ExposureTexture)
	SHADER_PARAMETER(FVector3f, ShaftDir)
	SHADER_PARAMETER(float, MaskDepthCm)
	SHADER_PARAMETER(float, SizeW)
	SHADER_PARAMETER(float, CenterPower)
	SHADER_PARAMETER(FVector3f, AddColor)
	SHADER_PARAMETER(float, ExposureRate)
	SHADER_PARAMETER(FVector3f, MulColor)
	SHADER_PARAMETER(float, ColorSaturate)
	SHADER_PARAMETER(float, ColorThreshold)
	SHADER_PARAMETER(float, FadeBegin)
	SHADER_PARAMETER(float, FadeEnd)
	SHADER_PARAMETER(FVector2f, TargetInvSize)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SourceTexture)
	SHADER_PARAMETER(float, BlurZ)
	SHADER_PARAMETER(float, BlurW)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()
#define ER_SHAFT_SHADER(Name, Entry) 	class Name : public FGlobalShader 	{ 	public: 		DECLARE_GLOBAL_SHADER(Name); 		SHADER_USE_PARAMETER_STRUCT(Name, FGlobalShader); 		using FParameters = FERShaftParameters; 		static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); } 	};
ER_SHAFT_SHADER(FERShaftDetectPS, "DetectPS")
ER_SHAFT_SHADER(FERShaftBlurPS, "BlurPS")
#undef ER_SHAFT_SHADER

BEGIN_SHADER_PARAMETER_STRUCT(FERFurParameters, )
	SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
	SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SourceTexture)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, PackTexture)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, TileTexture)
	SHADER_PARAMETER_SAMPLER(SamplerState, PointSampler)
	SHADER_PARAMETER_SAMPLER(SamplerState, LinearSampler)
	SHADER_PARAMETER(FVector2f, ViewMin)
	SHADER_PARAMETER(FVector2f, ViewSize)
	SHADER_PARAMETER(FVector2f, BufferInvSize)
	SHADER_PARAMETER(FVector2f, HalfSize)
	SHADER_PARAMETER(FVector2f, TileSize)
	SHADER_PARAMETER(int32, FurStencil)
	SHADER_PARAMETER(FVector3f, PivotTW)
	SHADER_PARAMETER(float, FurLen)
	SHADER_PARAMETER(FVector3f, FurWeights)
	SHADER_PARAMETER(FIntPoint, DilateAxis)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

#define ER_FUR_SHADER(Name, Entry) \
class Name : public FGlobalShader \
{ \
public: \
	DECLARE_GLOBAL_SHADER(Name); \
	SHADER_USE_PARAMETER_STRUCT(Name, FGlobalShader); \
	using FParameters = FERFurParameters; \
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); } \
};
ER_FUR_SHADER(FERFurPackPS, "PackPS")
ER_FUR_SHADER(FERFurDownPS, "DownPS")
ER_FUR_SHADER(FERFurDilatePS, "DilatePS")
ER_FUR_SHADER(FERFurReconstructPS, "ReconstructPS")
#undef ER_FUR_SHADER

BEGIN_SHADER_PARAMETER_STRUCT(FERGlowParameters, )
	SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
	SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorTexture)
	SHADER_PARAMETER_SAMPLER(SamplerState, LinearSampler)
	SHADER_PARAMETER_STRUCT(FScreenPassTextureViewportParameters, Input)
	SHADER_PARAMETER(float, InvK)
	SHADER_PARAMETER(float, GlowGain)
	SHADER_PARAMETER(int32, GlowStencil)
	SHADER_PARAMETER(FVector2f, RenderToBuffer)
	SHADER_PARAMETER(FIntPoint, RenderViewMin)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SourceTexture)
	SHADER_PARAMETER(FVector2f, SourceInvSize)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, CoarseTexture)
	SHADER_PARAMETER(FVector2f, CoarseInvSize)
	SHADER_PARAMETER(float, UpScale)
	SHADER_PARAMETER(float, FinalScale)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, TransTexture)
	SHADER_PARAMETER(FVector4f, TransUV)	// view uv -> translucency texture uv: uv * xy + zw
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, FogTTexture)	// LD-004: fog transmittance (white = none)
	SHADER_PARAMETER(FVector4f, FogTUV)	// view uv -> FogTTexture uv: uv * xy + zw
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

#define ER_GLOW_SHADER(Name, Entry) \
class Name : public FGlobalShader \
{ \
public: \
	DECLARE_GLOBAL_SHADER(Name); \
	SHADER_USE_PARAMETER_STRUCT(Name, FGlobalShader); \
	using FParameters = FERGlowParameters; \
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); } \
};

ER_GLOW_SHADER(FERGlowSourcePS, "GlowSourcePS")
ER_GLOW_SHADER(FERGlowSourceTransPS, "GlowSourceTransPS")
ER_GLOW_SHADER(FERUncompositePS, "UncompositePS")
ER_GLOW_SHADER(FERGlowDownPS, "DownPS")
ER_GLOW_SHADER(FERGlowUpPS, "UpPS")

namespace ERPipelineDetail
{
	/** UE world (cm, Z up) -> game world (m, Y up) as a row-vector matrix: game = (x, z, -y) / 100. */
	inline FMatrix UEToGameMatrix()
	{
		FMatrix M = FMatrix::Identity;
		M.M[0][0] = 0.01; M.M[0][1] = 0.0;   M.M[0][2] = 0.0;
		M.M[1][0] = 0.0;  M.M[1][1] = 0.0;   M.M[1][2] = -0.01;
		M.M[2][0] = 0.0;  M.M[2][1] = 0.01;  M.M[2][2] = 0.0;
		return M;
	}

	/** Screen rect of a box (UE world corners); empty when off-screen; full rect when it straddles the near plane. */
	inline FIntRect ProjectBox(const FERRegion& Reg, const FMatrix& ViewProj, const FIntRect& ViewRect)
	{
		FVector2D Min(1e30, 1e30), Max(-1e30, -1e30);
		int32 Behind = 0;
		int32 OutL = 0, OutR = 0, OutB = 0, OutT = 0;
		for (const FVector& C : Reg.CornersUE)
		{
			const FVector4 Clip = ViewProj.TransformFVector4(FVector4(C, 1.0));
			if (Clip.W <= 1e-3)
			{
				++Behind;
				continue;
			}
			const FVector2D Ndc(Clip.X / Clip.W, Clip.Y / Clip.W);
			OutL += Ndc.X < -1; OutR += Ndc.X > 1; OutB += Ndc.Y < -1; OutT += Ndc.Y > 1;
			Min = FVector2D::Min(Min, Ndc);
			Max = FVector2D::Max(Max, Ndc);
		}
		if (Behind == 8)
		{
			return FIntRect();
		}
		if (Behind > 0)
		{
			return ViewRect;
		}
		if (OutL == 8 || OutR == 8 || OutB == 8 || OutT == 8)
		{
			return FIntRect();
		}
		const FVector2D Size(ViewRect.Width(), ViewRect.Height());
		FIntRect R(
			ViewRect.Min.X + FMath::FloorToInt((FMath::Clamp(Min.X, -1.0, 1.0) * 0.5 + 0.5) * Size.X),
			ViewRect.Min.Y + FMath::FloorToInt((0.5 - FMath::Clamp(Max.Y, -1.0, 1.0) * 0.5) * Size.Y),
			ViewRect.Min.X + FMath::CeilToInt((FMath::Clamp(Max.X, -1.0, 1.0) * 0.5 + 0.5) * Size.X),
			ViewRect.Min.Y + FMath::CeilToInt((0.5 - FMath::Clamp(Min.Y, -1.0, 1.0) * 0.5) * Size.Y));
		R.Clip(ViewRect);
		return R;
	}
	/** ER replaces lighting and post only in lit views; debug view modes (collision, wireframe, unlit, buffer
	 * visualisation, complexity, ...) keep UE's own rendering. */
	inline bool IsERView(const FSceneView& View)
	{
		if (!View.Family)
		{
			return false;
		}
		const FEngineShowFlags& F = View.Family->EngineShowFlags;
		return F.Lighting && F.PostProcessing && F.Tonemapper && !F.VisualizeBuffer && !F.Wireframe && !F.CollisionPawn
			&& !F.CollisionVisibility && !F.ShaderComplexity && !F.LightComplexity && !F.LightMapDensity && !F.LODColoration
			&& !F.QuadOverdraw && !F.VertexColors && !F.LightingOnlyOverride && !F.ReflectionOverride && !F.VisualizeNanite
			&& !F.VisualizeLumen && !F.PathTracing;
	}
}
