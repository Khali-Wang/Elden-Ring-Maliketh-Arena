using System.IO;
using UnrealBuildTool;

// Render layer: the scene view extension and its passes. Depends on the engine only; knows no actor, asset or time of day.
public class ERPipeline : ModuleRules
{
	public ERPipeline(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "RenderCore", "RHI" });
		PrivateDependencyModuleNames.AddRange(new string[] { "Renderer", "Projects" });
		// FPostProcessingInputs lives in Renderer/Internal (same include used by Epic's ColorCorrectRegions plugin).
		PrivateIncludePaths.Add(Path.Combine(EngineDirectory, "Source/Runtime/Renderer/Internal"));
		PrivateIncludePaths.Add(Path.Combine(EngineDirectory, "Source/Runtime/Renderer/Private"));
	}
}
