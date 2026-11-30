#include "Core/ApexDriftSaveGame.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

const FString UApexDriftSaveGame::DefaultSlotName = TEXT("ApexDriftProfile_v2");

// Mac 用 UE 的完整画面在苹果芯片上太吃力（2026-11-30 用户反馈“超级卡”）：第一次启动时换成
// “流畅（接近移动版）”档 + MetalFX + 动态分辨率，只做一次，之后玩家自己改的都保留
static void ApplyMacFastPreset(UApexDriftSaveGame* Profile)
{
#if PLATFORM_MAC
	if (Profile && Profile->MacFastPresetVersion < 1)
	{
		Profile->GraphicsTier = EApexGraphicsTier::Performance;
		Profile->UpscalerIndex = 1;
		Profile->TSRMode = EApexTSRMode::AutoDynamic;
		Profile->MacFastPresetVersion = 1;
		Profile->SaveToDisk();
	}
#endif
}

UApexDriftSaveGame* UApexDriftSaveGame::LoadOrCreate()
{
	if (UGameplayStatics::DoesSaveGameExist(DefaultSlotName, 0))
	{
		if (UApexDriftSaveGame* Loaded = Cast<UApexDriftSaveGame>(UGameplayStatics::LoadGameFromSlot(DefaultSlotName, 0)))
		{
			ApplyMacFastPreset(Loaded);
			return Loaded;
		}
	}
	UApexDriftSaveGame* Fresh = Cast<UApexDriftSaveGame>(UGameplayStatics::CreateSaveGameObject(UApexDriftSaveGame::StaticClass()));
	if (Fresh)
	{
		ApplyMacFastPreset(Fresh);
		Fresh->SaveToDisk();
	}
	return Fresh;
}

void UApexDriftSaveGame::SaveToDisk()
{
	// 跑分（-ApexBench）是自动驾驶的测试，不能把成绩、上次地图等写进玩家存档
	static const bool bBench = FParse::Param(FCommandLine::Get(), TEXT("ApexBench"));
	if (bBench)
	{
		return;
	}
	UGameplayStatics::SaveGameToSlot(this, DefaultSlotName, 0);
}
