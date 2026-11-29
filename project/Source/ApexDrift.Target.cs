using UnrealBuildTool;
using System.Collections.Generic;

public class ApexDriftTarget : TargetRules
{
	public ApexDriftTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.V8;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_9;
		ExtraModuleNames.Add("ApexDrift");

		// Mac 版的 Shipping 也写日志（~/Library/Logs/ApexDrift/ApexDrift.log）：没有 Mac 真机，
		// 玩家那边闪退时只能靠这份日志看 Metal 的具体报错。Mac 是在构建机上用源码引擎编的，可以用独立构建环境。
		if (Target.Platform == UnrealTargetPlatform.Mac)
		{
			BuildEnvironment = TargetBuildEnvironment.Unique;
			bUseLoggingInShipping = true;
		}
	}
}
