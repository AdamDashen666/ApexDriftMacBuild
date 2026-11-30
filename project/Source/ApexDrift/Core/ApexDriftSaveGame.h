#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "InputCoreTypes.h"
#include "Core/ApexDriftTypes.h"
#include "ApexDriftSaveGame.generated.h"

UCLASS()
class APEXDRIFT_API UApexDriftSaveGame : public USaveGame
{
	GENERATED_BODY()

public:
	static const FString DefaultSlotName;

	/** 每张地图（FApexMapInfo::Id）的最好成绩 */
	UPROPERTY()
	TMap<FName, FApexMapRecord> MapRecords;

	UPROPERTY(BlueprintReadWrite, Category = "Records")
	int32 BestSingleDrift = 0;

	UPROPERTY(BlueprintReadWrite, Category = "Records")
	float PeakDriftAngleDeg = 0.0f;

	UPROPERTY(BlueprintReadWrite, Category = "Records")
	float BestComboMultiplier = 1.0f;

	UPROPERTY(BlueprintReadWrite, Category = "Customization")
	int32 PaintPresetIndex = 0;

	/** 上次选择的车（FApexCarRegistry 序号） */
	UPROPERTY(BlueprintReadWrite, Category = "Customization")
	int32 VehicleIndex = 0;

	/** 每辆车自己的漆色（FApexCarInfo::Id） */
	UPROPERTY()
	TMap<FName, int32> CarPaint;

	/** 上次选择的地图（FApexMapRegistry 序号） */
	UPROPERTY(BlueprintReadWrite, Category = "Customization")
	int32 MapIndex = 0;

	/** 上次选择的模式 */
	UPROPERTY(BlueprintReadWrite, Category = "Customization")
	EApexGameModeType LastMode = EApexGameModeType::FreeDrift;

	/** 每张地图选择的天气序号 0..2 */
	UPROPERTY()
	TMap<FName, int32> MapWeather;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	EApexGraphicsTier GraphicsTier = EApexGraphicsTier::Balanced;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	EApexTSRMode TSRMode = EApexTSRMode::AutoDynamic;

	/** 超分技术：0 = TSR（引擎自带），1 = NVIDIA DLSS（要 RTX 显卡 + DX12，不可用时自动退回 TSR） */
	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	int32 UpscalerIndex = 1;

	/** 动态分辨率的目标帧率：0=120 1=144 2=165 3=240 */
	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	int32 FrameTargetIndex = 1;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	int32 ResolutionIndex = 2; // 0: 1280x720, 1: 1920x1080, 2: 2560x1440, 3: 3840x2160

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	int32 WindowModeIndex = 1; // 0: Fullscreen, 1: Borderless, 2: Windowed

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	bool bVSyncEnabled = false;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	bool bShowFps = false;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	bool bMotionBlur = true;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	EApexHandlingAssist HandlingAssist = EApexHandlingAssist::Balanced;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	bool bManualTransmission = false;

	/** 拟真档的牵引力控制：不让油门把后轮踩空（只限油门，从不转车头）；车滑起来时也限，只有拉手刹时放开 */
	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	bool bTractionControl = true;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	float MasterVolume = 0.90f;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	float EngineVolume = 0.95f;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	float TireVolume = 0.85f;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	float SfxVolume = 0.85f;

	UPROPERTY(BlueprintReadWrite, Category = "Settings")
	float BaseCameraFOV = 82.0f;

	/** 键盘改键：动作名（ApexKeys::FInfo::Id）→ 键；只存改过的 */
	UPROPERTY()
	TMap<FName, FKey> KeyBinds;

	/** 局域网联机显示的名字（空 = 第一次进联机时自动起一个） */
	UPROPERTY()
	FString NetPlayerName;

	/** Mac：第一次启动时已经把画质换成“流畅（接近移动版）”+ MetalFX（之后玩家怎么改都不再动） */
	UPROPERTY()
	int32 MacFastPresetVersion = 0;

	int32 GetWeatherForMap(FName MapId) const
	{
		const int32* V = MapWeather.Find(MapId);
		return V ? FMath::Clamp(*V, 0, 2) : 0;
	}

	static UApexDriftSaveGame* LoadOrCreate();
	void SaveToDisk();
};
