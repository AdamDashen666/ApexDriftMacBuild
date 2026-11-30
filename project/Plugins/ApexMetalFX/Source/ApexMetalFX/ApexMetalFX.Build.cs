using System.IO;
using UnrealBuildTool;

public class ApexMetalFX : ModuleRules
{
	public ApexMetalFX(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PrivateDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"Projects",
			"RenderCore",
			"Renderer",
			"RHI"
		});

		// MetalFX 是系统框架（macOS 13 起），不需要第三方 SDK。
		// 要拿到 UE 自己的 Metal 命令缓冲（把 MetalFX 编进去），得包含 MetalRHI 的私有头：
		// FMetalRHICommandContext（Public/MetalRHIContext.h）会连带包含一串 Private 下的头。
		// Mac 游戏目标是单体链接，用到的 MetalRHI 非导出函数链接时能找到。
		if (Target.Platform == UnrealTargetPlatform.Mac)
		{
			bRequiresPlatformSDK = true;
			PrivateDependencyModuleNames.AddRange(new string[] {
				"MetalRHI",
				"RHICore",
				"ApplicationCore",
				"Slate",
				"SlateCore"
			});
			string MetalRHIDir = Path.Combine(EngineDirectory, "Source", "Runtime", "Apple", "MetalRHI");
			PrivateIncludePaths.Add(Path.Combine(MetalRHIDir, "Private"));
			PrivateIncludePaths.Add(Path.Combine(MetalRHIDir, "Public"));
			// 和 MetalRHI 自己一样的第三方依赖（头文件里的结构体布局要和 MetalRHI 编译时一致）
			AddEngineThirdPartyPrivateStaticDependencies(Target, "MetalCPP", "MetalShaderConverter");
			PublicWeakFrameworks.Add("Metal");
			PublicWeakFrameworks.Add("MetalFX");
			PrivateDefinitions.Add("APEX_WITH_METALFX=1");
		}
		else
		{
			PrivateDefinitions.Add("APEX_WITH_METALFX=0");
		}
	}
}
