#pragma once

#include "CoreMinimal.h"

/**
 * Everything the render passes need for one frame, filled on the game thread (ERDriver) and copied to the render thread.
 * The pipeline reads nothing else: it does not know time of day, actors or assets.
 */
struct FERFrameState
{
	bool bEnabled = false;
	float K = 9094.568f;
	float InterpRatio = 0.375f;
	/** ER envmap time slots blended by InterpRatio (TOD schedule); mapped onto the slots loaded in the region package. */
	int32 SlotA = 1, SlotB = 2;
	/** Colour-grading LUT from the atmosphere profile (16^3 RGB, [b][g][r]); overrides the package LUT when set. */
	TSharedPtr<const TArray<FVector3f>, ESPMode::ThreadSafe> GradingLut;
	uint32 GradingLutSerial = 0;
	float AmbientDiffuseScale = 1.0f;
	float AmbientSpecularScale = 1.0f;
	FLinearColor FallbackIrradiance = FLinearColor(0.2f, 0.2f, 0.2f, 1.0f);
	int32 DebugView = 0;
	bool bUseRegionData = true;
	bool bUseSSAO = true;
	bool bERSSAO = true;
	bool bSSAOResolutionScale = true;
	float SunGlossScale = 0.7f;
	TArray<FString> DisabledMapGroups;
	/** 2026-11-22 (user: cloud transition): cloud veil over the final image while SOW map presence swaps a view-exclusive dungeon in or out (rgb display-encoded, a = cover). */
	FLinearColor PresenceVeil = FLinearColor(0, 0, 0, 0);
	bool bLocalLights = true;
	float LocalLightMaxDistance = 150.0f;
	/** Linear SceneColor dump request "path|width|height" (r.ERRender.Dump); written after the ER passes. */
	FString DumpRequest;
	// post
	bool bReplaceTonemapper = false;
	float FixedSceneLumScale = 0, Exposure = 3.44375f, ExposureK = 0.717f, AdaptMin = -0.83f, AdaptMax = 0.4f, MiddleGray = -6.4f;
	float CenterWeight = 7, ReinhardContrast = 1.6f, VignettePower = 0.442f, VignetteRange = 1.2f, VignetteShape = 0.2f, DisplayGamma = 0.8461538f;
	FVector2f LateralDispersion = FVector2f(0.001f, 0.0003f);
	bool bApplyGradingLut = true;
	bool bGlow = true;
	bool bBloom = true;
	int32 GlowStencil = 7;
	float GlowGain = 0.5f;
	float GlowProxyGain = 0.2f;
	float ColorH = 0, ColorS = 1, ColorV = 1;	// GPARAM ColorH/S/V -> colour matrix before the tone curve (WE-003)
	FLinearColor ColorScale = FLinearColor::White;	// GPARAM ColorScale: per-channel gain on the matrix rows
	bool bGlowProxies = false;	// Glow v2: source = After Motion Blur translucency (ER glow proxies)
	struct FPostRegion { FBox Bounds; int32 SubId; float Exposure, AdaptMin, AdaptMax, ReinhardContrast; };
	TArray<FPostRegion> PostRegions;
	// fog
	bool bFog = false;
	bool bFogVolumesFollowArea = false;	// LD-004: unlit-override fog volumes take the current area row's fog colours / light (ER per frame)
	bool bGlowStencilFog = false;	// LD-004: Erdtree fogged, GLOW source x fog T (dungeons whose ER tree draws before the composite)
	// LD-004 ER FurBlur (motion-blur chain 1) on custom stencil FurBlurStencil
	bool bFurBlur = false;
	int32 FurBlurStencil = 40;
	FVector FurBlurPivot = FVector::ZeroVector;
	float FurBlurLengthCm = 600.0f;
	FVector3f FurBlurWeights = FVector3f(0.738f, 0.641f, 0.182f);
	bool bFogVolumes = true;
	float FogG = 1e-5f, FogA = 0.06f, FogB = 0.002f, FogStart = 3, FogFar = 300, FogShadowBias = 50;
	float FogAmbStart = -1;	// ambient in-scatter gate start (m); < 0 = FogStart (WE-002: ER g_HeightFogParam.z, 3 m)
	float FogEnd = -1;	// EM-001: analytic height-fog tail end (m, GPARAM FogEndDepth); <= FogFar = no tail
	FVector3f FogAmb, FogDir, FogOpp, FogSunDirGame;
	// ER screen-space light shafts (GPARAM LightShaft, LD-004 bloom/README.md section 2)
	bool bLightShafts = true;
	float ShaftEnable = 0;
	FVector3f ShaftDirUE = FVector3f(0, 0, 1);	// toward the shaft light, UE world
	float ShaftMaskDepthCm = 100000, ShaftSizeAngle = 0.20943952f, ShaftCenterPower = 8, ShaftExposureRate = 1;
	FLinearColor ShaftAdd = FLinearColor::Black, ShaftMul = FLinearColor::Black;	// rgb x W
	float ShaftSaturate = 0, ShaftThreshold = 0, ShaftBlurRange = 10, ShaftBlurFallOff = 3;
	int32 ShaftBlurCount = 3;
	float ShaftFadeBegin = 2.0943952f, ShaftFadeEnd = 3.1415927f;
	int32 FogShadowSteps = 16;
	FMatrix WorldToShadow = FMatrix::Identity;	// UE world cm -> (u, v, depth cm)
	class FTextureRenderTargetResource* FogShadowResource = nullptr;	// valid while the capture's target lives
	// EM-001 W1: cube the ER water materials sample as their IBL (g_IBLTexture): the camera's envmap region probe, time-slot blended
	class FTextureRenderTargetResource* WaterIBLResource = nullptr;
	// EM-001 11-17: 4x1 float target, the ER water materials' irradiance volume L1 set (texels X Y Z W, ER radiance)
	class FTextureRenderTargetResource* WaterSHResource = nullptr;
	// EM-001 11-18: half-resolution RGBA16F target = ER g_PrevFrameTexture (fogged scene colour of the last frame) for the water RLR
	class FTextureRenderTargetResource* RLRPrevResource = nullptr;
	// EM-001 11-19: inland water (lakes, rivers, swamps) own targets, strictly separate from the sea ones: probe IBL strip, L1 SH, last frame
	class FTextureRenderTargetResource* InlandIBLResource = nullptr;
	class FTextureRenderTargetResource* InlandSHResource = nullptr;
	class FTextureRenderTargetResource* InlandRLRPrevResource = nullptr;
	struct FSpotShadow { int32 LightIndex = INDEX_NONE; class FTextureRenderTargetResource* Resource = nullptr; FVector Pos; FVector F, R, U; float TanHalf = 1; };
	TArray<FSpotShadow> SpotShadows;
};
