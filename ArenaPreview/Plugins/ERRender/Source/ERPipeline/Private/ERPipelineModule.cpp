#include "Modules/ModuleManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "ShaderCore.h"

class FERPipelineModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		const FString ShaderDir = FPaths::Combine(IPluginManager::Get().FindPlugin(TEXT("ERRender"))->GetBaseDir(), TEXT("Shaders"));
		AddShaderSourceDirectoryMapping(TEXT("/ERRenderShaders"), ShaderDir);
	}
};

IMPLEMENT_MODULE(FERPipelineModule, ERPipeline)
