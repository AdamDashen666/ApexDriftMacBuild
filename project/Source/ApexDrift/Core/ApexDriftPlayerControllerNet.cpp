// 局域网联机：PlayerController 这一侧（按房间阶段摆车、开赛、冲线、傀儡车、命令行自动化测试）。
// 网络和房间规则在 Net/ApexNetSession，协议见 Tools/net/LAN_PROTOCOL.md。
#include "Core/ApexDriftPlayerController.h"
#include "Core/ApexDriftSaveGame.h"
#include "Core/ApexGameInstance.h"
#include "Core/ApexMapRegistry.h"
#include "Net/ApexNetSession.h"
#include "Vehicle/ApexCarRegistry.h"
#include "Vehicle/ApexDriftVehiclePawn.h"
#include "Track/ApexTrackSplineActor.h"
#include "Track/ApexWeatherManager.h"
#include "Track/ApexSkidmarkManager.h"
#include "Track/ApexPropField.h"
#include "Gameplay/ApexDriftScoreComponent.h"
#include "Audio/ApexVehicleAudioComponent.h"
#include "UI/ApexMenuWidgets.h"
#include "UI/ApexLanScreen.h"
#include "UnrealClient.h"
#include "ChaosWheeledVehicleMovementComponent.h"
#include "Components/SplineComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "EngineUtils.h"

namespace ApexNetPC
{
	int32 MapIndexOf(const FString& Id)
	{
		const TArray<FApexMapInfo>& Maps = FApexMapRegistry::GetMaps();
		for (int32 i = 0; i < Maps.Num(); ++i)
		{
			if (Maps[i].Id.ToString() == Id) return i;
		}
		return INDEX_NONE;
	}

	int32 CarIndexOf(const FString& Id)
	{
		for (int32 i = 0; i < FApexCarRegistry::Num(); ++i)
		{
			if (FApexCarRegistry::Get(i).Id.ToString() == Id) return i;
		}
		return 0;
	}

	bool bCmdDone = false;   // 命令行开房 / 加入只做一次（换图后新的 PlayerController 不再重复）
}

// =========================================================================
// 对外接口
// =========================================================================

bool AApexDriftPlayerController::IsNetSession() const
{
	const UApexNetSession* N = UApexNetSession::Get(this);
	return N && N->IsActive();
}

bool AApexDriftPlayerController::IsNetHost() const
{
	const UApexNetSession* N = UApexNetSession::Get(this);
	return N && N->IsActive() && N->IsHost();
}

bool AApexDriftPlayerController::IsNetWaitingLoad() const
{
	const UApexNetSession* N = UApexNetSession::Get(this);
	return N && N->IsActive() && N->GetRoom().Phase == EApexNetPhase::Loading;
}

FString AApexDriftPlayerController::GetNetPlayerName() const
{
	if (SaveData && !SaveData->NetPlayerName.IsEmpty()) return SaveData->NetPlayerName;
	return TEXT("车手");
}

void AApexDriftPlayerController::SetNetPlayerName(const FString& Name)
{
	if (!SaveData) return;
	FString S = Name.TrimStartAndEnd();
	if (S.Len() > 16) S = S.Left(16);
	if (S.IsEmpty()) return;
	SaveData->NetPlayerName = S;
	SaveData->SaveToDisk();
}

void AApexDriftPlayerController::OpenLan()
{
	PlayMenuClickSound();
	if (SaveData && SaveData->NetPlayerName.IsEmpty())
	{
		// 第一次进联机：起个带数字的名字，同一房间里好区分（可在联机界面改）
		SaveData->NetPlayerName = FString::Printf(TEXT("车手%03d"), FMath::RandRange(100, 999));
		SaveData->SaveToDisk();
	}
	if (UApexNetSession* N = UApexNetSession::Get(this))
	{
		if (!N->IsActive()) N->StartBrowse();
	}
	bLanOpen = true;
	UpdateWidgetVisibility();
}

void AApexDriftPlayerController::CloseLan()
{
	PlayMenuClickSound();
	if (UApexNetSession* N = UApexNetSession::Get(this))
	{
		if (N->IsActive() || N->IsJoining()) N->Leave();
		N->StopBrowse();
	}
	NetDestroyPuppets();
	bLanOpen = false;
	UpdateWidgetVisibility();
}

void AApexDriftPlayerController::NetLeave()
{
	UApexNetSession* N = UApexNetSession::Get(this);
	if (N) N->Leave();
	NetDestroyPuppets();
	bNetWasActive = false;
	bNetPlaced = bNetRunBegun = bNetFinished = bNetTraveling = false;
	NetRaceId = -1;
	if (CurrentGameState != EApexGameState::MainMenu) ReturnToMainMenu();
	if (N) N->StartBrowse();
	bLanOpen = true;
	UpdateWidgetVisibility();
}

void AApexDriftPlayerController::NetHostEndRound()
{
	if (UApexNetSession* N = UApexNetSession::Get(this))
	{
		if (N->IsHost()) N->HostReturnToLobby();
	}
}

int32 AApexDriftPlayerController::GetNetRank() const
{
	const UApexNetSession* N = UApexNetSession::Get(this);
	if (!N || !N->IsActive() || !N->GetRoom().IsRace()) return 0;
	const FApexNetPlayer* Me = N->GetRoom().FindSlot(N->GetLocalSlot());
	return Me ? Me->Rank : 0;
}

int32 AApexDriftPlayerController::GetNetCount() const
{
	const UApexNetSession* N = UApexNetSession::Get(this);
	return (N && N->IsActive()) ? N->GetRoom().Players.Num() : 0;
}

// =========================================================================
// 每帧
// =========================================================================

void AApexDriftPlayerController::TickNet(float Dt)
{
	NetTags.Reset();
	NetMinimap.Reset();
	UApexNetSession* N = UApexNetSession::Get(this);
	if (!N) return;

	FString Reason;
	if (N->TakeEndReason(Reason))
	{
		// 房主关房 / 掉线 / 被踢 / 加入失败：回联机列表并提示
		NetDestroyPuppets();
		bNetWasActive = false;
		bNetPlaced = bNetRunBegun = bNetFinished = bNetTraveling = false;
		NetRaceId = -1;
		if (CurrentGameState != EApexGameState::MainMenu) ReturnToMainMenu();
		bLanOpen = true;
		if (LanWidget) LanWidget->ShowMessage(Reason);
		N->StartBrowse();
		UpdateWidgetVisibility();
		return;
	}
	if (!N->IsActive())
	{
		if (Puppets.Num() > 0) NetDestroyPuppets();
		bNetWasActive = false;
		return;
	}
	if (!bNetWasActive)
	{
		bNetWasActive = true;
		NetPhaseSeen = 255;
		NetRaceId = -1;
		bLanOpen = true;
		UpdateWidgetVisibility();
	}
	if (SaveData)
	{
		N->SetLocalProfile(GetNetPlayerName(), FApexCarRegistry::Get(SaveData->VehicleIndex).Id.ToString(), SaveData->PaintPresetIndex);
	}

	const FApexNetRoom& R = N->GetRoom();
	const double T = UApexNetSession::Now();
	const EApexNetPhase Phase = R.Phase;

	// 新的一局（房主每次点开始，局号加一）：重新摆车、重新上报加载
	if (Phase != EApexNetPhase::Lobby && N->GetRaceId() != NetRaceId)
	{
		NetRaceId = N->GetRaceId();
		bNetPlaced = bNetRunBegun = bNetFinished = false;
		N->ClearRaceResult();
		N->SetLoaded(FString());
	}

	if (Phase == EApexNetPhase::Lobby)
	{
		if (NetPhaseSeen != uint8(EApexNetPhase::Lobby) && NetPhaseSeen != 255)
		{
			NetEnterRoom();
		}
		bNetTraveling = false;
	}
	else
	{
		const int32 MapIdx = ApexNetPC::MapIndexOf(R.Map);
		if (MapIdx == INDEX_NONE)
		{
			N->Leave();
			if (LanWidget) LanWidget->ShowMessage(TEXT("房间用的地图这一版没有"));
			return;
		}
		if (MapIdx != CurrentMapIndex)
		{
			if (!bNetTraveling)
			{
				bNetTraveling = true;
				N->SetLoaded(FString());
				NetDestroyPuppets();
				if (SaveData)
				{
					SaveData->MapIndex = MapIdx;
					SaveData->SaveToDisk();
				}
				if (UApexGameInstance* GI = GetGameInstance<UApexGameInstance>())
				{
					GI->bPendingAutoStart = false;
					GI->TravelToMap(MapIdx);
				}
			}
			NetPhaseSeen = uint8(Phase);
			return;
		}
		bNetTraveling = false;
		if (!bNetPlaced)
		{
			if (WeatherManager && WeatherManager->CurrentWeatherIndex != R.Weather)
			{
				WeatherManager->ApplyWeatherIndex(FMath::Clamp(R.Weather, 0, 2));
				if (VehiclePawn) VehiclePawn->SetHeadlightsEnabled(AApexWeatherManager::GetSetup(WeatherManager->MapId, R.Weather).TrackLights > 0.3f);
			}
			if (CurrentGameState != EApexGameState::MainMenu) ReturnToMainMenu();
			NetPlaceAtSlot(N->GetLocalSlot());
			bNetPlaced = true;
			N->SetLoaded(R.Map);
			bLanOpen = true;
			UpdateWidgetVisibility();
		}
		switch (Phase)
		{
		case EApexNetPhase::Countdown:
		case EApexNetPhase::Race:
			if (!bNetRunBegun) NetBeginRun(true);
			if (CurrentGameState == EApexGameState::Countdown || CurrentGameState == EApexGameState::Paused)
			{
				if (CountdownTimer > 0.0f) CountdownTimer = FMath::Max(0.0f, float(N->GetGoTime() - T));
			}
			break;
		case EApexNetPhase::Free:
			if (!bNetRunBegun) NetBeginRun(false);
			break;
		case EApexNetPhase::Results:
			if (bNetRunBegun && !bNetFinished)
			{
				// 没跑完就结算了（第一名冲线 60 秒后）：停车、看排名
				bNetFinished = true;
				if (CurrentGameState == EApexGameState::Paused) UGameplayStatics::SetGamePaused(GetWorld(), false);
				CurrentGameState = EApexGameState::Finished;
				if (VehiclePawn) VehiclePawn->SetControlsLocked(true);
				bLanOpen = true;
				UpdateWidgetVisibility();
			}
			break;
		default:
			break;
		}
	}
	NetPhaseSeen = uint8(Phase);

	// 本地车上报
	const bool bLocalGhost = CurrentGameState == EApexGameState::Countdown || CurrentGameState == EApexGameState::Paused
		|| CurrentGameState == EApexGameState::MainMenu || T < NetGhostUntil || bNetFinished;
	if (VehiclePawn && bNetPlaced && Phase != EApexNetPhase::Lobby)
	{
		FApexNetCarState S;
		VehiclePawn->FillNetState(S);
		const bool bRace = R.IsRace() && bNetRunBegun && VehiclePawn->DriftScoreComp;
		S.Lap = bRace ? VehiclePawn->DriftScoreComp->GetCurrentLap() : 0;
		S.RaceDist = bRace ? VehiclePawn->DriftScoreComp->GetRaceProgressM() : 0.0f;
		if (bLocalGhost) S.Flags |= ApexNet::FGhost;
		if (bNetFinished) S.Flags |= ApexNet::FFinished;
		N->SubmitLocalCar(S);
	}
	NetUpdatePuppets(Dt, Phase != EApexNetPhase::Lobby && bNetPlaced, bLocalGhost);
	if (N->bLog) NetWriteTrace();
}

void AApexDriftPlayerController::NetEnterRoom()
{
	// 一局结束（房主返回房间）：车回展示位，界面回房间
	bNetRunBegun = bNetPlaced = bNetFinished = false;
	NetDestroyPuppets();
	if (CurrentGameState == EApexGameState::Paused) UGameplayStatics::SetGamePaused(GetWorld(), false);
	ReturnToMainMenu();
	if (UApexNetSession* N = UApexNetSession::Get(this))
	{
		N->SetReady(false);
		N->SetLoaded(FString());
	}
	bLanOpen = true;
	UpdateWidgetVisibility();
}

FTransform AApexDriftPlayerController::NetGridTransform(int32 Slot) const
{
	Slot = FMath::Clamp(Slot, 0, ApexNet::MaxPlayers - 1);
	FTransform Base = StartGridTransform;
	if (!bHasStartGrid && TrackActor && TrackActor->TrackSpline)
	{
		FVector Dir = TrackActor->TrackSpline->GetDirectionAtDistanceAlongSpline(0.0f, ESplineCoordinateSpace::World);
		Dir.Z = 0.0f;
		Base = FTransform(Dir.GetSafeNormal().Rotation(), TrackActor->TrackSpline->GetLocationAtDistanceAlongSpline(0.0f, ESplineCoordinateSpace::World));
	}
	FVector Loc;
	FRotator Rot;
	if (!IsFreeRoamMap() && TrackActor && TrackActor->TrackSpline)
	{
		// 赛道：沿样条从发车点往回排，两列错开
		USplineComponent* Sp = TrackActor->TrackSpline;
		const float Len = FMath::Max(1000.0f, Sp->GetSplineLength());
		FTransform Dummy;
		float D0 = 0.0f, Lat = 0.0f;
		TrackActor->FindClosestTrackTransform(Base.GetLocation(), Dummy, D0, Lat);
		const int32 Row = Slot / 2;
		const float Side = (Slot % 2 == 0) ? -1.0f : 1.0f;
		const float Back = (6.0f + Row * 8.0f + (Slot % 2) * 4.0f) * 100.0f;
		const float D = FMath::Fmod(D0 - Back + Len * 4.0f, Len);
		FVector Dir = Sp->GetDirectionAtDistanceAlongSpline(D, ESplineCoordinateSpace::World);
		Dir.Z = 0.0f;
		Dir = Dir.GetSafeNormal();
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Dir);
		Loc = Sp->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World) + Right * (Side * 240.0f);
		Rot = Dir.Rotation();
	}
	else
	{
		// 自由场地：发车点前方横排四个、后面再一排
		const FVector Fwd = Base.GetRotation().GetForwardVector().GetSafeNormal2D();
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Fwd);
		Loc = Base.GetLocation() + Right * (((Slot % 4) - 1.5f) * 500.0f) - Fwd * ((Slot / 4) * 900.0f);
		Rot = Fwd.Rotation();
	}
	float Z = 0.0f;
	FVector Nrm = FVector::UpVector;
	if (AApexTrackSplineActor::TraceGroundHeight(const_cast<AApexDriftPlayerController*>(this), Loc.X, Loc.Y, Z, Nrm))
	{
		Loc.Z = Z + 55.0f;
	}
	else
	{
		Loc.Z = Base.GetLocation().Z;
	}
	return FTransform(Rot, Loc);
}

void AApexDriftPlayerController::NetPlaceAtSlot(int32 Slot)
{
	if (!VehiclePawn) return;
	const FTransform Xf = NetGridTransform(Slot);
	VehiclePawn->SetActorTransform(Xf, false, nullptr, ETeleportType::TeleportPhysics);
	if (USkeletalMeshComponent* M = VehiclePawn->GetMesh())
	{
		M->SetPhysicsLinearVelocity(FVector::ZeroVector);
		M->SetPhysicsAngularVelocityInDegrees(FVector::ZeroVector);
	}
	if (UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(VehiclePawn->GetVehicleMovement()))
	{
		Move->ResetVehicleState();
	}
	VehiclePawn->ResetHandlingState();
	for (TActorIterator<AApexSkidmarkManager> It(GetWorld()); It; ++It) (*It)->ClearAllSkidmarks();
	for (TActorIterator<AApexPropField> It(GetWorld()); It; ++It) (*It)->ResetAll();
	NetGhostUntil = UApexNetSession::Now() + 3.0;
}

void AApexDriftPlayerController::NetBeginRun(bool bRace)
{
	UApexNetSession* N = UApexNetSession::Get(this);
	bNetRunBegun = true;
	bNetFinished = false;
	bInSettingsOverlay = false;
	bLanOpen = false;
	UGameplayStatics::SetGamePaused(GetWorld(), false);
	CurrentMode = bRace ? EApexGameModeType::Circuit3Laps : EApexGameModeType::FreeDrift;
	bAutoSession = bAutoPending = bAutoWasRunning = false;
	if (VehiclePawn)
	{
		VehiclePawn->SetShowroomOrbitMode(false);
		VehiclePawn->SetPausedState(false);
		if (VehiclePawn->DriftScoreComp) VehiclePawn->DriftScoreComp->ResetSession(CurrentMode, TrackActor);
	}
	const double T = UApexNetSession::Now();
	CountdownTimer = bRace && N ? FMath::Max(0.0f, float(N->GetGoTime() - T)) : 0.0f;
	LastCountdownBeep = 4;
	if (CountdownTimer > 0.0f)
	{
		CurrentGameState = EApexGameState::Countdown;
		if (VehiclePawn) VehiclePawn->SetControlsLocked(true);
	}
	else
	{
		CurrentGameState = EApexGameState::Playing;
		if (VehiclePawn) VehiclePawn->SetControlsLocked(false);
		NetGhostUntil = T + 3.0;
	}
	UpdateWidgetVisibility();
}

void AApexDriftPlayerController::NetLocalFinished()
{
	UApexNetSession* N = UApexNetSession::Get(this);
	bNetFinished = true;
	CurrentGameState = EApexGameState::Finished;
	if (VehiclePawn)
	{
		VehiclePawn->SetControlsLocked(true);
		CommitSessionRecord();
		if (N && VehiclePawn->DriftScoreComp)
		{
			// 名次按真实经过的时间（暂停也算在内），不用本地计时
			const int32 FinishMs = FMath::Max(0, FMath::RoundToInt((UApexNetSession::Now() - N->GetGoTime()) * 1000.0));
			const float Best = VehiclePawn->DriftScoreComp->GetBestLapTime();
			N->SetFinish(FinishMs, Best > 0.0f ? FMath::RoundToInt(Best * 1000.0f) : -1, VehiclePawn->DriftScoreComp->GetTotalScore());
		}
	}
	bLanOpen = true;
	UpdateWidgetVisibility();
}

// =========================================================================
// 傀儡车
// =========================================================================

void AApexDriftPlayerController::NetDestroyPuppets()
{
	for (auto& KV : Puppets)
	{
		if (IsValid(KV.Value)) KV.Value->Destroy();
	}
	Puppets.Reset();
}

void AApexDriftPlayerController::NetUpdatePuppets(float Dt, bool bShow, bool bLocalGhost)
{
	UApexNetSession* N = UApexNetSession::Get(this);
	if (!N) return;
	const FApexNetRoom& R = N->GetRoom();
	TSet<int32> Want;
	if (bShow)
	{
		for (const FApexNetPlayer& P : R.Players)
		{
			if (P.Slot != N->GetLocalSlot() && P.Loaded == R.Map) Want.Add(P.Slot);
		}
	}
	for (auto It = Puppets.CreateIterator(); It; ++It)
	{
		if (!Want.Contains(It.Key()) || !IsValid(It.Value()))
		{
			if (IsValid(It.Value())) It.Value()->Destroy();
			It.RemoveCurrent();
		}
	}
	if (Want.Num() == 0) return;

	FVector CamLoc = VehiclePawn ? VehiclePawn->GetActorLocation() : FVector::ZeroVector;
	if (PlayerCameraManager) CamLoc = PlayerCameraManager->GetCameraLocation();
	const float Wet = WeatherManager ? WeatherManager->VisualWetness : 0.0f;
	const double T = UApexNetSession::Now();
	for (int32 Slot : Want)
	{
		FApexNetSample S;
		const bool bHave = N->SampleRemote(Slot, T, S);
		TObjectPtr<AApexDriftVehiclePawn>* Found = Puppets.Find(Slot);
		AApexDriftVehiclePawn* Pp = Found ? Found->Get() : nullptr;
		if (!bHave)
		{
			if (Pp) Pp->SetActorHiddenInGame(true);
			continue;
		}
		const FApexNetPlayer* P = R.FindSlot(Slot);
		if (!Pp)
		{
			const FTransform Xf(S.Rot, S.Pos * 100.0);
			Pp = GetWorld()->SpawnActorDeferred<AApexDriftVehiclePawn>(AApexDriftVehiclePawn::StaticClass(), Xf, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
			if (!Pp) continue;
			Pp->bNetPuppet = true;
			Pp->PuppetSlot = Slot;
			if (Pp->VehicleAudioComp) Pp->VehicleAudioComp->bSpatial = true;
			UGameplayStatics::FinishSpawningActor(Pp, Xf);
			Puppets.Add(Slot, Pp);
			if (SaveData && Pp->VehicleAudioComp)
			{
				Pp->VehicleAudioComp->ApplyVolumeSettings(SaveData->MasterVolume, SaveData->EngineVolume * 0.8f, SaveData->TireVolume * 0.8f, SaveData->SfxVolume);
			}
		}
		if (P)
		{
			const int32 CarIdx = ApexNetPC::CarIndexOf(P->Car);
			if (Pp->GetCarIndex() != CarIdx) Pp->SetCar(CarIdx);
			if (Pp->GetPaintPresetIndex() != P->Paint) Pp->ApplyPaintPreset(P->Paint);
		}
		Pp->SetActorHiddenInGame(false);
		const bool bGhost = S.Latest.Has(ApexNet::FGhost);
		Pp->ApplyPuppetFrame(S, Dt, !bLocalGhost && !bGhost, CamLoc, Wet);
		FNetTag Tag;
		Tag.Name = P ? P->Name : FString::Printf(TEXT("玩家 %d"), Slot + 1);
		Tag.WorldPos = Pp->GetActorLocation() + FVector(0.0f, 0.0f, 175.0f);
		Tag.Slot = Slot;
		Tag.bGhost = bGhost;
		NetTags.Add(Tag);
		if (TrackActor) NetMinimap.Add(TrackActor->ProjectWorldToMinimap(Pp->GetActorLocation()));
	}
}

// =========================================================================
// 命令行自动化（测试用）：-ApexNetHost / -ApexNetJoin / -ApexNetAutoStart / -ApexNetBot / -ApexNetLog / -ApexNetQuitAfter
// =========================================================================

void AApexDriftPlayerController::TickVerifyLan()
{
	// -ApexVerifyLan：按界面按钮走一遍联机（需要旁边跑一个 Python 客户端加入），每步截图到 Saved/VerificationShots/lan_*.png
	UApexNetSession* N = UApexNetSession::Get(this);
	if (!N || !LanWidget) return;
	static int32 Step = 0;
	static double StepT = 0.0;
	const double Now = FPlatformTime::Seconds();
	if (StepT == 0.0) StepT = Now;
	const double E = Now - StepT;
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("VerificationShots");
	auto Shot = [&](const TCHAR* Name) { FScreenshotRequest::RequestScreenshot(Dir / Name, true, false); N->LogLine(FString::Printf(TEXT("shot %s"), Name)); };
	auto Next = [&]() { ++Step; StepT = Now; };
	SApexScreen* Scr = LanWidget->GetScreen();
	switch (Step)
	{
	case 0: if (E > 6.0 && CurrentGameState == EApexGameState::MainMenu) { Shot(TEXT("lan_00_menu.png")); Next(); } break;
	case 1: if (E > 1.0) { OpenLan(); Next(); } break;
	case 2: if (E > 3.5) { Shot(TEXT("lan_01_browse.png")); Next(); } break;
	case 3: if (E > 1.0 && Scr) { Scr->DebugActivate(SApexLanScreen::IdName); Next(); } break;
	case 4: if (E > 1.0) { Shot(TEXT("lan_02_name.png")); Next(); } break;
	case 5: if (E > 1.0 && Scr) { Scr->DebugActivate(SApexLanScreen::IdTextCancel); Next(); } break;
	case 6: if (E > 0.5 && Scr) { Scr->DebugActivate(SApexLanScreen::IdCreate); Next(); } break;
	case 7: if (E > 0.5 && Scr) { Scr->DebugActivate(SApexLanScreen::IdCMap0 + 2); Next(); } break;
	case 8: if (E > 1.2) { Shot(TEXT("lan_03_create.png")); Next(); } break;
	case 9: if (E > 0.5 && Scr) { Scr->DebugActivate(SApexLanScreen::IdCConfirm); Next(); } break;
	case 10: if (N->IsHost() && N->GetRoom().Players.Num() >= 2 && E > 2.0) { Shot(TEXT("lan_04_room.png")); Next(); } else if (E > 40.0) { Shot(TEXT("lan_04_room_alone.png")); Next(); } break;
	case 11: if (E > 1.0) { if (!N->HostStart()) { Step = 99; break; } Next(); } break;
	case 12: if (CurrentGameState == EApexGameState::MainMenu && N->GetRoom().Phase == EApexNetPhase::Loading && E > 0.3) { Shot(TEXT("lan_05_loading.png")); Next(); } else if (N->GetRoom().Phase != EApexNetPhase::Loading && E > 2.0) Next(); break;
	case 13: if (CurrentGameState == EApexGameState::Countdown && CountdownTimer < 2.5f) { Shot(TEXT("lan_06_countdown.png")); Next(); } else if (E > 60.0) Step = 99; break;
	case 14: if (CurrentGameState == EApexGameState::Playing && E > 7.0) { Shot(TEXT("lan_07_race.png")); Next(); } break;
	case 15: if (E > 1.0) { PauseGame(); Next(); } break;
	case 16: if (E > 1.0) { Shot(TEXT("lan_08_pause.png")); Next(); } break;
	case 17: if (E > 1.0) { ResumeGame(); NetLocalFinished(); Next(); } break;
	case 18: if (E > 1.5) { Shot(TEXT("lan_09_finished.png")); Next(); } break;
	case 19: if (N->GetRoom().Phase == EApexNetPhase::Results && E > 1.5) { Shot(TEXT("lan_10_results.png")); Next(); } else if (E > 90.0) Next(); break;
	case 20: if (E > 1.0) { N->HostReturnToLobby(); Next(); } break;
	case 21: if (E > 3.0) { Shot(TEXT("lan_11_back_to_room.png")); Next(); } break;
	case 22: if (E > 1.0) { NetLeave(); Next(); } break;
	case 23: if (E > 3.0) { Shot(TEXT("lan_12_after_leave.png")); Next(); } break;
	case 24: if (E > 2.0) { N->LogLine(TEXT("verify lan done")); FPlatformMisc::RequestExit(false); Next(); } break;
	case 99: N->LogLine(TEXT("verify lan FAILED (stuck)")); FPlatformMisc::RequestExit(false); Step = 100; break;
	default: break;
	}
}

void AApexDriftPlayerController::TickNetAutomation(float Dt)
{
	UApexNetSession* N = UApexNetSession::Get(this);
	if (!N) return;
	static const bool bVerifyLan = FParse::Param(FCommandLine::Get(), TEXT("ApexVerifyLan"));
	if (bVerifyLan)
	{
		N->bLog = true;
		TickVerifyLan();
	}
	const TCHAR* Cmd = FCommandLine::Get();
	static bool bInit = false;
	static bool bHostCmd = false, bJoinCmd = false;
	static FString JoinTarget, HostName, HostMode, HostMap;
	static int32 AutoStart = 0, Rounds = 1, RoundsDone = 0;
	static double QuitAfter = 0.0, StartT = 0.0, ResultsT = 0.0, LobbyT = 0.0, FreeSecs = 0.0, FreeT = 0.0;
	if (!bInit)
	{
		bInit = true;
		StartT = UApexNetSession::Now();
		bHostCmd = FParse::Param(Cmd, TEXT("ApexNetHost")) || FParse::Value(Cmd, TEXT("ApexNetHost="), HostName);
		bJoinCmd = FParse::Value(Cmd, TEXT("ApexNetJoin="), JoinTarget);
		FParse::Value(Cmd, TEXT("ApexNetMode="), HostMode);
		FParse::Value(Cmd, TEXT("ApexNetMap="), HostMap);
		FParse::Value(Cmd, TEXT("ApexNetAutoStart="), AutoStart);
		FParse::Value(Cmd, TEXT("ApexNetRounds="), Rounds);
		FParse::Value(Cmd, TEXT("ApexNetQuitAfter="), QuitAfter);
		FParse::Value(Cmd, TEXT("ApexNetFreeSecs="), FreeSecs);
		FParse::Value(Cmd, TEXT("ApexNetDelay="), N->RenderDelay);
		N->bLog = FParse::Param(Cmd, TEXT("ApexNetLog"));
		FString Name;
		if (FParse::Value(Cmd, TEXT("ApexNetName="), Name)) SetNetPlayerName(Name);
		if (bHostCmd || bJoinCmd)
		{
			// 联机测试时限帧：-nullrhi 下每秒几千帧，物理和真实时钟对不上
			if (GEngine) GEngine->SetMaxFPS(60.0f);
		}
	}
	bNetBot = FParse::Param(Cmd, TEXT("ApexNetBot")) && IsNetSession();
	if (bNetBot) FParse::Value(Cmd, TEXT("ApexNetBotSpeed="), NetBotSpeed);   // 换图后 PlayerController 是新的，每次都读
	const double T = UApexNetSession::Now();

	if (!ApexNetPC::bCmdDone && CurrentGameState == EApexGameState::MainMenu && GetWorld()->GetTimeSeconds() > 2.0f)
	{
		if (bHostCmd)
		{
			ApexNetPC::bCmdDone = true;
			OpenLan();
			const FString Map = HostMap.IsEmpty() ? FApexMapRegistry::GetMaps()[CurrentMapIndex].Id.ToString() : HostMap;
			N->SetLocalProfile(GetNetPlayerName(), SaveData ? FApexCarRegistry::Get(SaveData->VehicleIndex).Id.ToString() : TEXT("HeroCar"), SaveData ? SaveData->PaintPresetIndex : 0);
			N->HostRoom(HostName, Map, HostMode.IsEmpty() ? TEXT("race") : HostMode, 0);
		}
		else if (bJoinCmd)
		{
			static bool bOpened = false;
			if (!bOpened)
			{
				bOpened = true;
				OpenLan();
				if (JoinTarget != TEXT("auto")) N->AddManualTarget(JoinTarget);
			}
			if (N->GetRooms().Num() > 0)
			{
				const FApexNetRoomInfo* Pick = &N->GetRooms()[0];
				ApexNetPC::bCmdDone = true;
				N->SetLocalProfile(GetNetPlayerName(), SaveData ? FApexCarRegistry::Get(SaveData->VehicleIndex).Id.ToString() : TEXT("HeroCar"), SaveData ? SaveData->PaintPresetIndex : 0);
				N->JoinRoom(*Pick);
			}
		}
	}

	if (N->IsActive() && N->IsHost() && AutoStart > 0)
	{
		const FApexNetRoom& R = N->GetRoom();
		if (R.Phase == EApexNetPhase::Lobby)
		{
			if (LobbyT == 0.0) LobbyT = T;
			if (RoundsDone < Rounds && R.Players.Num() >= AutoStart && T - LobbyT > 3.0)
			{
				N->HostStart();
				LobbyT = 0.0;
			}
		}
		else
		{
			LobbyT = 0.0;
		}
		if (R.Phase == EApexNetPhase::Free && FreeSecs > 0.0)
		{
			// 自由驾驶测试：开了 FreeSecs 秒就结束这一局
			if (FreeT == 0.0) FreeT = T;
			if (T - FreeT > FreeSecs)
			{
				++RoundsDone;
				FreeT = 0.0;
				N->HostReturnToLobby();
			}
		}
		if (R.Phase == EApexNetPhase::Results)
		{
			if (ResultsT == 0.0) ResultsT = T;
			if (T - ResultsT > 5.0)
			{
				++RoundsDone;
				ResultsT = 0.0;
				N->HostReturnToLobby();
			}
		}
	}
	if (QuitAfter > 0.0)
	{
		// 测试结束：做完要求的局数（房主）/ 房主回到房间且自己比过（客户端），或超时
		const bool bHostDone = N->IsHost() && RoundsDone >= Rounds && N->GetRoom().Phase == EApexNetPhase::Lobby;
		static bool bRaced = false;
		if (N->IsActive() && (N->GetRoom().Phase == EApexNetPhase::Results || N->GetRoom().Phase == EApexNetPhase::Free)) bRaced = true;
		const bool bClientDone = !N->IsHost() && bRaced && N->IsActive() && N->GetRoom().Phase == EApexNetPhase::Lobby;
		static double DoneT = 0.0;
		if ((bHostDone || bClientDone) && DoneT == 0.0) DoneT = T;
		if ((DoneT > 0.0 && T - DoneT > 3.0) || T - StartT > QuitAfter)
		{
			N->LogLine(FString::Printf(TEXT("quit done=%d elapsed=%.1f"), DoneT > 0.0 ? 1 : 0, T - StartT));
			N->Leave();
			if (NetTrace.Num() > 0) NetWriteTrace();
			FPlatformMisc::RequestExit(false);
			QuitAfter = 0.0;
		}
	}
}

void AApexDriftPlayerController::TickNetBot(float Dt)
{
	// 简单的跟线机器人：纯跟踪转向 + 按前方曲率限速（和跑分机器人同一思路）
	if (!VehiclePawn || !TrackActor || !TrackActor->TrackSpline) return;
	bExternalDrive = true;
	if (CurrentGameState != EApexGameState::Playing)
	{
		return;
	}
	const FApexDriftTelemetry& Tel = VehiclePawn->GetTelemetry();
	USplineComponent* Sp = TrackActor->TrackSpline;
	const float Len = FMath::Max(1000.0f, Sp->GetSplineLength());
	FTransform Xf;
	float Dist = 0.0f, Lat = 0.0f;
	TrackActor->FindClosestTrackTransform(VehiclePawn->GetActorLocation(), Xf, Dist, Lat);
	auto DirAt = [&](float Ahead)
	{
		FVector V = Sp->GetDirectionAtDistanceAlongSpline(FMath::Fmod(Dist + Ahead + Len, Len), ESplineCoordinateSpace::World);
		V.Z = 0.0f;
		return V.GetSafeNormal();
	};
	float AllowedCms = 1e6f;
	for (float A = 300.0f; A < 30000.0f; A += 900.0f)
	{
		const float C = FMath::Acos(FMath::Clamp(FVector::DotProduct(DirAt(A), DirAt(A + 1200.0f)), -1.0f, 1.0f)) / 1200.0f;
		const float Vc2 = (C > 1e-6f) ? 1100.0f / C : 1e12f;
		AllowedCms = FMath::Min(AllowedCms, FMath::Sqrt(Vc2 + 2.0f * 1000.0f * FMath::Max(0.0f, A - 600.0f)));
	}
	const float TargetKmh = FMath::Min(NetBotSpeed, AllowedCms * 0.036f);
	const float SpeedCms = FMath::Max(Tel.SpeedKmh / 0.036f, 100.0f);
	const float LookAhead = FMath::Clamp(SpeedCms * 0.55f, 900.0f, 4200.0f);
	// 槽号决定走线偏左 / 偏右，几辆车不总挤在同一条线上
	const UApexNetSession* N = UApexNetSession::Get(this);
	static const bool bSameLane = FParse::Param(FCommandLine::Get(), TEXT("ApexNetBotSameLane"));   // 碰撞测试：都走中线
	float LaneOff = (N && !bSameLane) ? ((N->GetLocalSlot() % 2 == 0) ? -180.0f : 180.0f) : 0.0f;
	FParse::Value(FCommandLine::Get(), TEXT("ApexNetBotLane="), LaneOff);   // 碰撞测试：指定走线（厘米，向右为正）
	const FVector Dir = DirAt(LookAhead);
	const FVector Right = FVector::CrossProduct(FVector::UpVector, Dir);
	const FVector Target = Sp->GetLocationAtDistanceAlongSpline(FMath::Fmod(Dist + LookAhead, Len), ESplineCoordinateSpace::World) + Right * LaneOff;
	const FVector ToT = (Target - VehiclePawn->GetActorLocation()).GetSafeNormal2D();
	const FVector Ref = VehiclePawn->GetActorForwardVector().GetSafeNormal2D();
	const float Err = FMath::RadiansToDegrees(FMath::Atan2(FVector::CrossProduct(Ref, ToT).Z, FVector::DotProduct(Ref, ToT)));
	const float Steer = FMath::Clamp(Err / FMath::Lerp(14.0f, 9.0f, FMath::Clamp((Tel.SpeedKmh - 110.0f) / 150.0f, 0.0f, 1.0f)), -1.0f, 1.0f);
	// 碰撞测试：-ApexNetBotWait= 开局先等几秒；-ApexNetBotStopAfter= 开出这么多米后刹停不动
	static float WaitS = 0.0f, StopAfterM = 0.0f;
	static bool bArgs = false;
	if (!bArgs)
	{
		bArgs = true;
		FParse::Value(FCommandLine::Get(), TEXT("ApexNetBotWait="), WaitS);
		FParse::Value(FCommandLine::Get(), TEXT("ApexNetBotStopAfter="), StopAfterM);
	}
	static double Travel = 0.0;
	if (PlayingTime < 0.2f) Travel = 0.0;
	Travel += Tel.SpeedKmh / 3.6f * Dt;
	if (PlayingTime < WaitS || (StopAfterM > 0.0f && Travel > StopAfterM))
	{
		VehiclePawn->SetThrottleInput(0.0f);
		VehiclePawn->SetBrakeInput(1.0f);
		VehiclePawn->SetSteeringInput(0.0f);
		VehiclePawn->SetHandbrakeInput(Tel.SpeedKmh < 3.0f);
		return;
	}
	VehiclePawn->SetThrottleInput(FMath::Clamp((TargetKmh - Tel.SpeedKmh) * 0.09f + 0.22f, 0.0f, 1.0f));
	VehiclePawn->SetBrakeInput(FMath::Clamp((Tel.SpeedKmh - TargetKmh - 6.0f) * 0.045f, 0.0f, 1.0f));
	VehiclePawn->SetSteeringInput(Steer);
	VehiclePawn->SetHandbrakeInput(false);
	// 卡住（撞停 / 翻车）：复位
	static double StuckT = 0.0;
	if (Tel.SpeedKmh < 8.0f) { StuckT += Dt; } else { StuckT = 0.0; }
	if (StuckT > 4.0)
	{
		StuckT = 0.0;
		VehiclePawn->ResetToTrack();
		NetGhostUntil = UApexNetSession::Now() + 3.0;
	}
}

void AApexDriftPlayerController::NetWriteTrace()
{
	// -ApexNetLog：每 0.1 秒记一行自己和每辆傀儡车的位置（同一台电脑上几个实例的时钟相同，可离线对比误差）
	UApexNetSession* N = UApexNetSession::Get(this);
	const double T = UApexNetSession::Now();
	if (N && N->IsActive() && T - NetTraceT >= 0.1 && VehiclePawn)
	{
		NetTraceT = T;
		const FVector P = VehiclePawn->GetActorLocation() * 0.01;
		int32 Bumps = VehiclePawn->NetPuppetHits;
		for (const auto& KV : Puppets) if (IsValid(KV.Value)) Bumps += KV.Value->NetBumps;
		FString Line = FString::Printf(TEXT("%.3f self %d %s %.3f %.3f %.3f v=%.1f st=%d hits=%d"), T, N->GetLocalSlot(), ApexNet::PhaseName(N->GetRoom().Phase), P.X, P.Y, P.Z, VehiclePawn->GetVelocity().Size() * 0.036, int32(CurrentGameState), Bumps);
		for (const auto& KV : Puppets)
		{
			if (!IsValid(KV.Value)) continue;
			const FVector Q = KV.Value->GetActorLocation() * 0.01;
			Line += FString::Printf(TEXT(" | pup %d %.3f %.3f %.3f"), KV.Key, Q.X, Q.Y, Q.Z);
		}
		NetTrace.Add(Line);
	}
	if (NetTrace.Num() >= 50 || (NetTrace.Num() > 0 && !(N && N->IsActive())))
	{
		const FString Dir = FPaths::ProjectSavedDir() / TEXT("Bench");
		IFileManager::Get().MakeDirectory(*Dir, true);
		FFileHelper::SaveStringToFile(FString::Join(NetTrace, TEXT("\n")) + TEXT("\n"), *(Dir / FString::Printf(TEXT("nettrace_%u.txt"), FPlatformProcess::GetCurrentProcessId())),
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
		NetTrace.Reset();
	}
}
